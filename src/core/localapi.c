#include "localapi.h"

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "format.h"
#include "http.h"
#include "i18n.h"
#include "ipnbus.h"
#include "json.h"

static bool copy_bounded(char *dst, size_t size, const char *src, size_t n)
{
    if (n >= size)
        return false;
    memcpy(dst, src, n);
    dst[n] = '\0';
    return true;
}

static bool parse_port(const char *s, char out[6])
{
    size_t n = strlen(s);
    unsigned long value = 0;

    if (n == 0 || n > 5)
        return false;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9')
            return false;
        value = value * 10 + (unsigned long)(s[i] - '0');
    }
    if (value < 1 || value > 65535)
        return false;
    memcpy(out, s, n + 1);
    return true;
}

bool ts_localapi_addr_parse(const char *spec, ts_localapi_addr *out)
{
    memset(out, 0, sizeof *out);
    if (spec == NULL || spec[0] == '\0')
        spec = TS_LOCALAPI_DEFAULT_SOCKET;

    if (spec[0] == '/' || strncmp(spec, "unix:", 5) == 0) {
        const char *path = spec[0] == '/' ? spec : spec + 5;
        out->kind = TS_ADDR_UNIX;
        return path[0] != '\0' && copy_bounded(out->path, sizeof out->path, path, strlen(path));
    }

    if (strncmp(spec, "tcp:", 4) == 0) {
        const char *rest = spec + 4, *host, *port;
        size_t host_len;
        bool bracketed = rest[0] == '[';
        unsigned char scratch[sizeof(struct in6_addr)];

        if (bracketed) {
            const char *close = strchr(rest, ']');
            if (close == NULL || close[1] != ':')
                return false;
            host = rest + 1;
            host_len = (size_t)(close - host);
            port = close + 2;
        } else {
            const char *colon = strrchr(rest, ':');
            if (colon == NULL)
                return false;
            host = rest;
            host_len = (size_t)(colon - rest);
            port = colon + 1;
        }
        if (!copy_bounded(out->host, sizeof out->host, host, host_len))
            return false;
        if (bracketed ? inet_pton(AF_INET6, out->host, scratch) != 1
                      : inet_pton(AF_INET, out->host, scratch) != 1)
            return false;
        out->kind = TS_ADDR_TCP;
        return parse_port(port, out->port);
    }
    return false;
}

/* As ts_localapi_addr_format, giving what snprintf gave. */
static int format_addr(const ts_localapi_addr *addr, char *buf, size_t size)
{
    if (addr->kind == TS_ADDR_UNIX)
        return snprintf(buf, size, "%s", addr->path);
    if (strchr(addr->host, ':') != NULL)
        return snprintf(buf, size, "[%s]:%s", addr->host, addr->port);
    return snprintf(buf, size, "%s:%s", addr->host, addr->port);
}

void ts_localapi_addr_format(const ts_localapi_addr *addr, char *buf, size_t size)
{
    if (size > 0 && format_addr(addr, buf, size) < 0)
        buf[0] = '\0';
}

static int64_t now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/*
 * Waits until fd is ready, or cancel_fd, unless -1, is readable: 1 when ready,
 * 0 at the deadline, -1 on error, -2 when cancelled.
 */
static int wait_io(int fd, short events, int cancel_fd, int64_t deadline)
{
    for (;;) {
        struct pollfd pfd[2] = {{.fd = fd, .events = events, .revents = 0},
                                {.fd = cancel_fd, .events = POLLIN, .revents = 0}};
        int64_t left = deadline - now_ms();
        int r;

        if (left <= 0)
            return 0;
        r = poll(pfd, cancel_fd >= 0 ? 2 : 1, left > INT_MAX ? INT_MAX : (int)left);
        if (r > 0 && cancel_fd >= 0 && (pfd[1].revents & POLLIN) != 0)
            return -2;
        if (r > 0)
            return 1;
        if (r == 0)
            return 0;
        if (errno != EINTR)
            return -1;
    }
}

/* When a wait starting now ends: idle_ms from now, if more than 0, else at the deadline. */
static int64_t wait_deadline(int64_t deadline, int idle_ms)
{
    return idle_ms > 0 ? now_ms() + idle_ms : deadline;
}

/* Sets resp's error after a wait that didn't find the socket ready. */
static void wait_failed(ts_localapi_response *resp, int ready)
{
    resp->error = ready == 0    ? TS_LOCALAPI_ERR_TIMEOUT
                  : ready == -2 ? TS_LOCALAPI_ERR_CANCELLED
                                : TS_LOCALAPI_ERR_IO;
    resp->sys_errno = ready == -1 ? errno : 0;
}

static int fail_socket(ts_localapi_response *resp, ts_localapi_error error, int err, int fd)
{
    resp->error = error;
    resp->sys_errno = err;
    if (fd >= 0)
        close(fd);
    return -1;
}

static int open_socket(const ts_localapi_addr *addr, int64_t deadline, int cancel_fd,
                       ts_localapi_response *resp)
{
    struct sockaddr_storage storage;
    socklen_t storage_len;
    int fd, err = 0;
    socklen_t err_len = sizeof err;

    /* Each address is built as its own type and its bytes copied into the storage, of which only
     * its own ss_family is read back: no object is read or written as another struct type, which
     * strict aliasing makes undefined. */
    memset(&storage, 0, sizeof storage);
    if (addr->kind == TS_ADDR_UNIX) {
        struct sockaddr_un su = {.sun_family = AF_UNIX};
        size_t n = strlen(addr->path);
        if (n >= sizeof su.sun_path)
            return fail_socket(resp, TS_LOCALAPI_ERR_SOCKET, ENAMETOOLONG, -1);
        memcpy(su.sun_path, addr->path, n + 1);
        memcpy(&storage, &su, sizeof su);
        storage_len = (socklen_t)sizeof su;
    } else {
        uint16_t port = htons((uint16_t)strtoul(addr->port, NULL, 10));
        struct sockaddr_in sin = {.sin_family = AF_INET, .sin_port = port};
        struct sockaddr_in6 sin6 = {.sin6_family = AF_INET6, .sin6_port = port};
        if (inet_pton(AF_INET, addr->host, &sin.sin_addr) == 1) {
            memcpy(&storage, &sin, sizeof sin);
            storage_len = (socklen_t)sizeof sin;
        } else if (inet_pton(AF_INET6, addr->host, &sin6.sin6_addr) == 1) {
            memcpy(&storage, &sin6, sizeof sin6);
            storage_len = (socklen_t)sizeof sin6;
        } else {
            return fail_socket(resp, TS_LOCALAPI_ERR_SOCKET, EINVAL, -1);
        }
    }

    fd = socket(storage.ss_family, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
        return fail_socket(resp, TS_LOCALAPI_ERR_SOCKET, errno, -1);
    if (connect(fd, (struct sockaddr *)&storage, storage_len) == 0)
        return fd;
    if (errno != EINPROGRESS)
        return fail_socket(resp, TS_LOCALAPI_ERR_SOCKET, errno, fd);
    switch (wait_io(fd, POLLOUT, cancel_fd, deadline)) {
    case 0:
        return fail_socket(resp, TS_LOCALAPI_ERR_TIMEOUT, 0, fd);
    case -1:
        return fail_socket(resp, TS_LOCALAPI_ERR_SOCKET, errno, fd);
    case -2:
        return fail_socket(resp, TS_LOCALAPI_ERR_CANCELLED, 0, fd);
    default:
        break;
    }
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) != 0)
        return fail_socket(resp, TS_LOCALAPI_ERR_SOCKET, errno, fd);
    if (err != 0)
        return fail_socket(resp, TS_LOCALAPI_ERR_SOCKET, err, fd);
    return fd;
}

/*
 * Sends len bytes, waiting each time the socket is full till the deadline, or,
 * when idle_ms is more than 0, that long; a wait stops, cancelled, once
 * cancel_fd, unless -1, is readable.
 */
static bool send_all(int fd, const char *data, size_t len, int cancel_fd, int64_t deadline,
                     int idle_ms, ts_localapi_response *resp)
{
    size_t off = 0;

    while (off < len) {
        ssize_t n = send(fd, data + off, len - off, MSG_NOSIGNAL);
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            int ready = wait_io(fd, POLLOUT, cancel_fd, wait_deadline(deadline, idle_ms));
            if (ready > 0)
                continue;
            wait_failed(resp, ready);
            return false;
        }
        resp->error = TS_LOCALAPI_ERR_IO;
        resp->sys_errno = n < 0 ? errno : EPIPE;
        return false;
    }
    return true;
}

/* Reads what's there, waiting as send_all does each time nothing is: bytes read, 0 at the
 * end, -1 with resp set. */
static ssize_t recv_some(int fd, char *buf, size_t n, int cancel_fd, int64_t deadline,
                         int idle_ms, ts_localapi_response *resp)
{
    for (;;) {
        ssize_t got = recv(fd, buf, n, 0);
        int ready;

        if (got >= 0)
            return got;
        if (errno == EINTR)
            continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK) {
            resp->error = TS_LOCALAPI_ERR_IO;
            resp->sys_errno = errno;
            return -1;
        }
        ready = wait_io(fd, POLLIN, cancel_fd, wait_deadline(deadline, idle_ms));
        if (ready <= 0) {
            wait_failed(resp, ready);
            return -1;
        }
    }
}

/* Doubles a buffer of *cap bytes, and a spare one for a NUL, up to limit bytes. */
static bool grow_buffer(char **buf, size_t *cap, size_t limit, ts_localapi_response *resp)
{
    size_t grown;
    char *bigger;

    if (*cap >= limit) {
        resp->error = TS_LOCALAPI_ERR_TOO_LARGE;
        return false;
    }
    grown = *cap <= limit / 2 ? *cap * 2 : limit;
    bigger = realloc(*buf, grown + 1);
    if (bigger == NULL) {
        resp->error = TS_LOCALAPI_ERR_NOMEM;
        return false;
    }
    *buf = bigger;
    *cap = grown;
    return true;
}

/*
 * Reads until the server closes the connection, at most one byte past max, so
 * that a response too large shows. The buffer has a spare byte for a NUL.
 */
static char *receive_all(int fd, int64_t deadline, size_t max, size_t *out_len,
                         ts_localapi_response *resp)
{
    size_t limit = max < SIZE_MAX - 2 ? max + 1 : SIZE_MAX - 1;
    size_t cap = limit < 4096 ? limit : 4096;
    size_t len = 0;
    char *buf = malloc(cap + 1);

    if (buf == NULL) {
        resp->error = TS_LOCALAPI_ERR_NOMEM;
        return NULL;
    }
    for (;;) {
        ssize_t n;

        if (len == cap && !grow_buffer(&buf, &cap, limit, resp))
            break;
        n = recv_some(fd, buf + len, cap - len, -1, deadline, 0, resp);
        if (n < 0)
            break;
        if (n == 0) {
            *out_len = len;
            return buf;
        }
        len += (size_t)n;
    }
    free(buf);
    return NULL;
}

/*
 * Keeps the response in buf[0, len), at most max bytes, in resp, if it's
 * whole: then buf is resp->body.
 */
static bool keep_response(char *buf, size_t len, size_t max, ts_localapi_response *resp)
{
    ts_http_response parsed;

    if (len > max) {
        resp->error = TS_LOCALAPI_ERR_TOO_LARGE;
        return false;
    }
    if (ts_http_parse_response(buf, len, &parsed) != TS_HTTP_OK) {
        resp->error = TS_LOCALAPI_ERR_PROTOCOL;
        return false;
    }
    /* An ETag holding a NUL couldn't be sent back whole in If-Match: the answer isn't one. */
    if (memchr(buf + parsed.etag_off, '\0', parsed.etag_len) != NULL) {
        resp->error = TS_LOCALAPI_ERR_PROTOCOL;
        return false;
    }
    if (parsed.etag_len > 0) {
        resp->etag = strndup(buf + parsed.etag_off, parsed.etag_len);
        if (resp->etag == NULL) {
            resp->error = TS_LOCALAPI_ERR_NOMEM;
            return false;
        }
    }
    memmove(buf, buf + parsed.body_off, parsed.body_len);
    buf[parsed.body_len] = '\0';
    resp->error = TS_LOCALAPI_OK;
    resp->sys_errno = 0;
    resp->status = parsed.status;
    resp->body = buf;
    resp->body_len = parsed.body_len;
    return true;
}

ts_localapi_error ts_localapi_request(const ts_localapi_addr *addr, const char *method,
                                      const char *path, const char *body, size_t body_len,
                                      int timeout_ms, size_t max_response,
                                      ts_localapi_response *resp)
{
    return ts_localapi_request_if_match(addr, method, path, NULL, body, body_len, timeout_ms,
                                        max_response, resp);
}

ts_localapi_error ts_localapi_request_if_match(const ts_localapi_addr *addr, const char *method,
                                               const char *path, const char *if_match,
                                               const char *body, size_t body_len, int timeout_ms,
                                               size_t max_response, ts_localapi_response *resp)
{
    int64_t deadline = now_ms() + (timeout_ms > 0 ? timeout_ms : 0);
    size_t request_len = 0, len = 0;
    char *request, *buf = NULL;
    int fd;

    memset(resp, 0, sizeof *resp);
    request =
        ts_http_build_conditional_request(method, path, if_match, body, body_len, &request_len);
    if (request == NULL) {
        resp->error = TS_LOCALAPI_ERR_REQUEST;
        return resp->error;
    }
    fd = open_socket(addr, deadline, -1, resp);
    if (fd >= 0) {
        if (send_all(fd, request, request_len, -1, deadline, 0, resp))
            buf = receive_all(fd, deadline, max_response, &len, resp);
        close(fd);
    }
    free(request);
    if (buf != NULL && !keep_response(buf, len, max_response, resp))
        free(buf);
    return resp->error;
}

/* How much of a streamed body moves at a time. */
#define STREAM_CHUNK (64 * 1024)

static bool is_cancelled(int cancel_fd)
{
    struct pollfd pfd = {.fd = cancel_fd, .events = POLLIN, .revents = 0};

    return cancel_fd >= 0 && poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN) != 0;
}

/* Sends the body s->read gives, body_len bytes of it. */
static bool send_body(int fd, const ts_localapi_stream *s, ts_localapi_response *resp)
{
    char *buf = malloc(STREAM_CHUNK);
    uint64_t sent = 0;
    bool ok = true;

    if (buf == NULL) {
        resp->error = TS_LOCALAPI_ERR_NOMEM;
        return false;
    }
    if (s->body_len == 0 && s->progress != NULL)
        s->progress(0, 0, s->progress_data); /* all of an empty body went with the head */
    while (ok && sent < s->body_len) {
        size_t want = s->body_len - sent < STREAM_CHUNK ? (size_t)(s->body_len - sent) : STREAM_CHUNK;
        ssize_t n;

        if (is_cancelled(s->cancel_fd)) {
            resp->error = TS_LOCALAPI_ERR_CANCELLED;
            ok = false;
            break;
        }
        n = s->read(s->read_data, buf, want);
        if (n <= 0 || (size_t)n > want) {
            resp->error = TS_LOCALAPI_ERR_READ;
            resp->sys_errno = n < 0 ? errno : 0; /* 0: the body ended early */
            ok = false;
            break;
        }
        ok = send_all(fd, buf, (size_t)n, s->cancel_fd, INT64_MAX, s->idle_timeout_ms, resp);
        if (ok) {
            sent += (uint64_t)n;
            if (s->progress != NULL)
                s->progress(sent, s->body_len, s->progress_data);
        }
    }
    free(buf);
    return ok;
}

static bool write_all(int fd, const char *data, size_t len, ts_localapi_response *resp)
{
    while (len > 0) {
        ssize_t n = write(fd, data, len);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            resp->error = TS_LOCALAPI_ERR_WRITE;
            resp->sys_errno = n < 0 ? errno : EIO;
            return false;
        }
        data += n;
        len -= (size_t)n;
    }
    return true;
}

/*
 * Writes a 2xx response's body to s->response_fd: the data bytes already read
 * after the head, then the rest, up to its length or the connection's end.
 */
static bool receive_body_to_fd(int fd, const ts_localapi_stream *s, const ts_http_head *head,
                               const char *data, size_t n, ts_localapi_response *resp)
{
    bool by_length = head->framing == TS_HTTP_BODY_LENGTH;
    uint64_t total = by_length ? head->content_length : 0, left = total, written = 0;
    char *buf;
    bool ok = true;

    if (head->framing == TS_HTTP_BODY_NONE)
        return true;
    if (head->framing == TS_HTTP_BODY_CHUNKED) { /* tailscaled sends files with a length */
        resp->error = TS_LOCALAPI_ERR_PROTOCOL;
        return false;
    }
    if (by_length && n > left)
        n = (size_t)left;
    if (!write_all(s->response_fd, data, n, resp))
        return false;
    written = n;
    left -= by_length ? n : 0;
    if (written > 0 && s->progress != NULL)
        s->progress(written, total, s->progress_data);
    buf = malloc(STREAM_CHUNK);
    if (buf == NULL) {
        resp->error = TS_LOCALAPI_ERR_NOMEM;
        return false;
    }
    while (!by_length || left > 0) {
        size_t want = by_length && left < STREAM_CHUNK ? (size_t)left : STREAM_CHUNK;
        ssize_t got;

        if (is_cancelled(s->cancel_fd)) {
            resp->error = TS_LOCALAPI_ERR_CANCELLED;
            ok = false;
            break;
        }
        got = recv_some(fd, buf, want, s->cancel_fd, INT64_MAX, s->idle_timeout_ms, resp);
        if (got < 0) {
            ok = false;
            break;
        }
        if (got == 0) {
            if (by_length) { /* it ended before its length */
                resp->error = TS_LOCALAPI_ERR_PROTOCOL;
                ok = false;
            }
            break;
        }
        if (!write_all(s->response_fd, buf, (size_t)got, resp)) {
            ok = false;
            break;
        }
        written += (uint64_t)got;
        if (by_length)
            left -= (uint64_t)got;
        if (s->progress != NULL)
            s->progress(written, total, s->progress_data);
    }
    free(buf);
    return ok;
}

/*
 * Reads the response: a 2xx one's body goes to s->response_fd, when it isn't
 * -1; any other, at most max bytes, into resp->body, as ts_localapi_request.
 *
 * tailscaled's server closes a connection whose request asked it to without
 * reading what's left of the body, as it does after a refusal it answers
 * first, and the system then resets the connection after the answer, over a
 * Unix socket too, instead of ending it. So an answer with a length ends at
 * its length, and a reset after the head ends one without, as the
 * connection's end would.
 */
static void stream_receive(int fd, const ts_localapi_stream *s, size_t max,
                           ts_localapi_response *resp)
{
    size_t limit = max < SIZE_MAX - 2 ? max + 1 : SIZE_MAX - 1;
    size_t cap = limit < 4096 ? limit : 4096, len = 0;
    char *buf = malloc(cap + 1);
    ts_http_head head;
    bool have_head = false;

    if (buf == NULL) {
        resp->error = TS_LOCALAPI_ERR_NOMEM;
        return;
    }
    for (;;) {
        ssize_t got;

        if (!have_head) {
            ts_http_error err = ts_http_parse_head(buf, len, &head);
            if (err == TS_HTTP_ERR_MALFORMED) {
                resp->error = TS_LOCALAPI_ERR_PROTOCOL;
                break;
            }
            have_head = err == TS_HTTP_OK;
            if (have_head && s->response_fd >= 0 && head.status >= 200 && head.status <= 299) {
                if (receive_body_to_fd(fd, s, &head, buf + head.body_off, len - head.body_off,
                                       resp)) {
                    buf[0] = '\0';
                    resp->error = TS_LOCALAPI_OK;
                    resp->status = head.status;
                    resp->body = buf;
                    return;
                }
                break;
            }
        }
        if (have_head && head.framing == TS_HTTP_BODY_NONE) {
            if (keep_response(buf, head.body_off, max, resp))
                return;
            break;
        }
        if (have_head && head.framing == TS_HTTP_BODY_LENGTH &&
            len - head.body_off >= head.content_length) {
            /* within buf, so it fits a size_t */
            if (keep_response(buf, head.body_off + (size_t)head.content_length, max, resp))
                return;
            break;
        }
        if (len == cap && !grow_buffer(&buf, &cap, limit, resp))
            break;
        /* Till the answer's head has come, the receiver may still be busy with the body. */
        got = recv_some(fd, buf + len, cap - len, s->cancel_fd, INT64_MAX,
                        have_head ? s->idle_timeout_ms : s->answer_timeout_ms, resp);
        if (got > 0) {
            len += (size_t)got;
            continue;
        }
        if (got < 0) {
            ts_localapi_response failed = *resp;

            if (!have_head || failed.error != TS_LOCALAPI_ERR_IO || failed.sys_errno != ECONNRESET)
                break;
            if (keep_response(buf, len, max, resp))
                return;
            *resp = failed; /* not a whole answer: the reset it is */
            break;
        }
        if (keep_response(buf, len, max, resp))
            return;
        break;
    }
    free(buf);
}

ts_localapi_error ts_localapi_request_stream(const ts_localapi_addr *addr, const char *method,
                                             const char *path, const ts_localapi_stream *s,
                                             size_t max_response, ts_localapi_response *resp)
{
    size_t head_len = 0;
    char *head;
    int fd;

    memset(resp, 0, sizeof *resp);
    head = s->read != NULL ? ts_http_build_upload_head(method, path, s->body_len, &head_len)
                           : ts_http_build_request(method, path, NULL, 0, &head_len);
    if (head == NULL) {
        resp->error = TS_LOCALAPI_ERR_REQUEST;
        return resp->error;
    }
    fd = open_socket(addr, wait_deadline(INT64_MAX, s->idle_timeout_ms), s->cancel_fd, resp);
    if (fd >= 0) {
        bool sent =
            send_all(fd, head, head_len, s->cancel_fd, INT64_MAX, s->idle_timeout_ms, resp) &&
            (s->read == NULL || send_body(fd, s, resp));
        /* tailscaled may answer, a refusal, and close before it reads the whole body. */
        bool answered_early = !sent && resp->error == TS_LOCALAPI_ERR_IO &&
                              (resp->sys_errno == EPIPE || resp->sys_errno == ECONNRESET);

        if (sent || answered_early) {
            ts_localapi_response failed = *resp;

            memset(resp, 0, sizeof *resp);
            stream_receive(fd, s, max_response, resp);
            if (answered_early && resp->error != TS_LOCALAPI_OK) {
                ts_localapi_response_free(resp);
                *resp = failed;
            }
        }
        close(fd);
    }
    free(head);
    return resp->error;
}

ssize_t ts_localapi_read_fd(void *data, char *buf, size_t n)
{
    int fd = *(const int *)data;

    for (;;) {
        ssize_t got = read(fd, buf, n);
        if (got >= 0 || errno != EINTR)
            return got;
    }
}

/* Sets resp from how the stream's reader ended, whose refusal, if any, resp takes. */
static void watch_ended(ts_ipnbus_reader *reader, ts_ipnbus_result result,
                        ts_localapi_response *resp)
{
    switch (result) {
    case TS_IPNBUS_ENDED:
    case TS_IPNBUS_STOPPED:
    case TS_IPNBUS_REFUSED:
        resp->error = TS_LOCALAPI_OK;
        resp->sys_errno = 0;
        resp->status = reader->status;
        if (result == TS_IPNBUS_REFUSED) {
            resp->body = reader->refusal;
            resp->body_len = reader->refusal_len;
            reader->refusal = NULL;
        }
        break;
    case TS_IPNBUS_ERR_NOMEM:
        resp->error = TS_LOCALAPI_ERR_NOMEM;
        break;
    case TS_IPNBUS_ERR_MALFORMED:
    case TS_IPNBUS_ERR_TRUNCATED:
    case TS_IPNBUS_MORE:
    default:
        resp->error = TS_LOCALAPI_ERR_PROTOCOL;
        break;
    }
}

ts_localapi_error ts_localapi_watch(const ts_localapi_addr *addr, const char *path, int timeout_ms,
                                    int cancel_fd, ts_ipnbus_message_fn fn, void *data,
                                    ts_localapi_response *resp)
{
    int64_t deadline = now_ms() + (timeout_ms > 0 ? timeout_ms : 0);
    size_t request_len = 0;
    char *request, *buf;
    ts_ipnbus_reader reader;
    int fd;

    memset(resp, 0, sizeof *resp);
    request = ts_http_build_request("GET", path, NULL, 0, &request_len);
    buf = malloc(STREAM_CHUNK);
    if (request == NULL || buf == NULL) {
        resp->error = request == NULL ? TS_LOCALAPI_ERR_REQUEST : TS_LOCALAPI_ERR_NOMEM;
        free(request);
        free(buf);
        return resp->error;
    }
    ts_ipnbus_reader_init(&reader);
    fd = open_socket(addr, deadline, cancel_fd, resp);
    if (fd >= 0 && send_all(fd, request, request_len, cancel_fd, deadline, 0, resp)) {
        ts_ipnbus_result result = TS_IPNBUS_MORE;

        while (result == TS_IPNBUS_MORE) {
            /* The head within the timeout; then the stream may be quiet as long as it lasts. */
            ssize_t got = recv_some(fd, buf, STREAM_CHUNK, cancel_fd,
                                    reader.status == 0 ? deadline : INT64_MAX, 0, resp);

            if (got < 0)
                break;
            result = got == 0 ? ts_ipnbus_reader_close(&reader)
                              : ts_ipnbus_reader_feed(&reader, buf, (size_t)got, fn, data);
        }
        if (result != TS_IPNBUS_MORE)
            watch_ended(&reader, result, resp);
    }
    if (fd >= 0)
        close(fd);
    ts_ipnbus_reader_free(&reader);
    free(buf);
    free(request);
    return resp->error;
}

void ts_localapi_response_free(ts_localapi_response *resp)
{
    free(resp->body);
    free(resp->etag);
    memset(resp, 0, sizeof *resp);
}

bool ts_localapi_succeeded(const ts_localapi_response *resp)
{
    return resp->error == TS_LOCALAPI_OK && resp->status >= 200 && resp->status <= 299;
}

/*
 * The message of an error body, as ASCII: a JSON object's "error", or "Error"
 * as some LocalAPI handlers spell it, else the body's first line.
 */
static void error_detail(const char *body, size_t len, char *buf, size_t size)
{
    ts_json_doc doc;
    char *message = NULL;
    const char *text = body;
    size_t n = 0, text_len = len;

    if (size == 0)
        return;
    buf[0] = '\0';
    if (body == NULL)
        return;
    if (ts_json_parse(&doc, body, len) == TS_JSON_OK) {
        message = ts_json_get_string(&doc, ts_json_object_get(&doc, 0, "error"));
        if (message == NULL)
            message = ts_json_get_string(&doc, ts_json_object_get(&doc, 0, "Error"));
        ts_json_free(&doc);
        if (message != NULL) {
            text = message;
            text_len = strlen(message);
        }
    }
    while (text_len > 0 && (text[0] == ' ' || text[0] == '\t' || text[0] == '\r' || text[0] == '\n')) {
        text++;
        text_len--;
    }
    for (size_t i = 0; i < text_len && text[i] != '\n' && text[i] != '\r' && n + 1 < size; i++) {
        unsigned char c = (unsigned char)text[i];
        buf[n++] = c >= 0x20 && c < 0x7F ? (char)c : '?';
    }
    while (n > 0 && buf[n - 1] == ' ')
        n--;
    buf[n] = '\0';
    free(message);
}

/* Length of the well-formed UTF-8 sequence at s, which is NUL-terminated, or 0 (RFC 3629). */
static size_t utf8_sequence_length(const unsigned char *s)
{
    unsigned char lo = 0x80, hi = 0xBF;
    size_t len;

    if (s[0] < 0x80)
        return 1;
    if (s[0] >= 0xC2 && s[0] <= 0xDF) {
        len = 2;
    } else if (s[0] >= 0xE0 && s[0] <= 0xEF) {
        len = 3;
        if (s[0] == 0xE0)
            lo = 0xA0; /* overlong */
        else if (s[0] == 0xED)
            hi = 0x9F; /* surrogates */
    } else if (s[0] >= 0xF0 && s[0] <= 0xF4) {
        len = 4;
        if (s[0] == 0xF0)
            lo = 0x90; /* overlong */
        else if (s[0] == 0xF4)
            hi = 0x8F; /* above U+10FFFF */
    } else {
        return 0;
    }
    if (s[1] < lo || s[1] > hi)
        return 0;
    for (size_t i = 2; i < len; i++) {
        if (s[i] < 0x80 || s[i] > 0xBF)
            return 0;
    }
    return len;
}

/* Makes the NUL-terminated text valid UTF-8, each byte that begins no well-formed sequence a '?':
 * a socket's path may hold any bytes, and strerror speaks the locale's charset. */
static void make_utf8(char *text)
{
    unsigned char *s = (unsigned char *)text;

    while (*s != '\0') {
        size_t len = utf8_sequence_length(s);

        if (len == 0)
            *s++ = '?';
        else
            s += len;
    }
}

void ts_localapi_describe_failure(const ts_localapi_addr *addr, const ts_localapi_response *resp,
                                  char *buf, size_t size)
{
    char where[160];
    char detail[256];
    char why[256];
    const char *error_text;
    size_t why_len;
    int written;

    if (size == 0)
        return;
    if (format_addr(addr, where, sizeof where) < 0) {
        buf[0] = '\0';
        return;
    }
    make_utf8(where);
    error_text = strerror(resp->sys_errno);
    why_len = strnlen(error_text, sizeof why - 1);
    memcpy(why, error_text, why_len);
    why[why_len] = '\0';
    make_utf8(why);
    switch (resp->error) {
    case TS_LOCALAPI_OK:
        error_detail(resp->body, resp->body_len, detail, sizeof detail);
        if (detail[0] != '\0')
            written = snprintf(buf, size, _("tailscaled answered with status %d: %s"),
                               resp->status, detail);
        else
            written = snprintf(buf, size, _("tailscaled answered with status %d."), resp->status);
        break;
    case TS_LOCALAPI_ERR_SOCKET:
        if (resp->sys_errno == ENOENT)
            written = snprintf(buf, size,
                               _("There is no tailscaled socket at %s. Is tailscaled running?"),
                               where);
        else if (resp->sys_errno == ECONNREFUSED)
            written = snprintf(buf, size, _("Nothing is listening at %s. Is tailscaled running?"),
                               where);
        else
            written = snprintf(buf, size, _("Can't connect to tailscaled at %s: %s."), where, why);
        break;
    case TS_LOCALAPI_ERR_IO:
        written = snprintf(buf, size, _("The connection to tailscaled at %s failed: %s."), where,
                           why);
        break;
    case TS_LOCALAPI_ERR_TIMEOUT:
        written = snprintf(buf, size, _("tailscaled at %s didn't answer in time."), where);
        break;
    case TS_LOCALAPI_ERR_TOO_LARGE:
        written = snprintf(buf, size, _("tailscaled's answer was too large."));
        break;
    case TS_LOCALAPI_ERR_PROTOCOL:
        written = snprintf(buf, size, _("tailscaled's answer wasn't a valid HTTP response."));
        break;
    case TS_LOCALAPI_ERR_REQUEST:
        written = snprintf(buf, size, _("The request to tailscaled couldn't be built."));
        break;
    case TS_LOCALAPI_ERR_CANCELLED:
        written = snprintf(buf, size, _("Cancelled."));
        break;
    case TS_LOCALAPI_ERR_READ:
        if (resp->sys_errno == 0)
            written = snprintf(buf, size, _("The file changed while it was being sent."));
        else
            written = snprintf(buf, size, _("The file couldn't be read: %s."), why);
        break;
    case TS_LOCALAPI_ERR_WRITE:
        written = snprintf(buf, size, _("The file couldn't be written: %s."), why);
        break;
    case TS_LOCALAPI_ERR_NOMEM:
    default:
        written = snprintf(buf, size, _("Out of memory."));
        break;
    }
    if (written < 0)
        buf[0] = '\0';
    ts_format_trim(buf, size);
}
