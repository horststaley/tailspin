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

#include "http.h"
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

void ts_localapi_addr_format(const ts_localapi_addr *addr, char *buf, size_t size)
{
    if (size == 0)
        return;
    if (addr->kind == TS_ADDR_UNIX)
        snprintf(buf, size, "%s", addr->path);
    else if (strchr(addr->host, ':') != NULL)
        snprintf(buf, size, "[%s]:%s", addr->host, addr->port);
    else
        snprintf(buf, size, "%s:%s", addr->host, addr->port);
}

static int64_t now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Waits until fd is ready: 1 when ready, 0 at the deadline, -1 on error. */
static int wait_ready(int fd, short events, int64_t deadline)
{
    for (;;) {
        struct pollfd pfd = {.fd = fd, .events = events, .revents = 0};
        int64_t left = deadline - now_ms();
        int r;

        if (left <= 0)
            return 0;
        r = poll(&pfd, 1, left > INT_MAX ? INT_MAX : (int)left);
        if (r > 0)
            return 1;
        if (r == 0)
            return 0;
        if (errno != EINTR)
            return -1;
    }
}

static int fail_socket(ts_localapi_response *resp, ts_localapi_error error, int err, int fd)
{
    resp->error = error;
    resp->sys_errno = err;
    if (fd >= 0)
        close(fd);
    return -1;
}

static int open_socket(const ts_localapi_addr *addr, int64_t deadline, ts_localapi_response *resp)
{
    struct sockaddr_storage storage;
    socklen_t storage_len;
    int fd, err = 0;
    socklen_t err_len = sizeof err;

    memset(&storage, 0, sizeof storage);
    if (addr->kind == TS_ADDR_UNIX) {
        struct sockaddr_un *su = (struct sockaddr_un *)&storage;
        size_t n = strlen(addr->path);
        if (n >= sizeof su->sun_path)
            return fail_socket(resp, TS_LOCALAPI_ERR_SOCKET, ENAMETOOLONG, -1);
        su->sun_family = AF_UNIX;
        memcpy(su->sun_path, addr->path, n + 1);
        storage_len = (socklen_t)sizeof *su;
    } else {
        unsigned long port = strtoul(addr->port, NULL, 10);
        struct sockaddr_in *sin = (struct sockaddr_in *)&storage;
        struct sockaddr_in6 *sin6 = (struct sockaddr_in6 *)&storage;
        if (inet_pton(AF_INET, addr->host, &sin->sin_addr) == 1) {
            sin->sin_family = AF_INET;
            sin->sin_port = htons((uint16_t)port);
            storage_len = (socklen_t)sizeof *sin;
        } else if (inet_pton(AF_INET6, addr->host, &sin6->sin6_addr) == 1) {
            sin6->sin6_family = AF_INET6;
            sin6->sin6_port = htons((uint16_t)port);
            storage_len = (socklen_t)sizeof *sin6;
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
    switch (wait_ready(fd, POLLOUT, deadline)) {
    case 0:
        return fail_socket(resp, TS_LOCALAPI_ERR_TIMEOUT, 0, fd);
    case -1:
        return fail_socket(resp, TS_LOCALAPI_ERR_SOCKET, errno, fd);
    default:
        break;
    }
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) != 0)
        return fail_socket(resp, TS_LOCALAPI_ERR_SOCKET, errno, fd);
    if (err != 0)
        return fail_socket(resp, TS_LOCALAPI_ERR_SOCKET, err, fd);
    return fd;
}

static bool send_all(int fd, const char *data, size_t len, int64_t deadline,
                     ts_localapi_response *resp)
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
            int ready = wait_ready(fd, POLLOUT, deadline);
            if (ready > 0)
                continue;
            resp->error = ready == 0 ? TS_LOCALAPI_ERR_TIMEOUT : TS_LOCALAPI_ERR_IO;
            resp->sys_errno = ready == 0 ? 0 : errno;
            return false;
        }
        resp->error = TS_LOCALAPI_ERR_IO;
        resp->sys_errno = n < 0 ? errno : EPIPE;
        return false;
    }
    return true;
}

/* Reads until the server closes the connection. The buffer has a spare byte for a NUL. */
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

        if (len == cap) {
            size_t grown;
            char *bigger;
            if (cap >= limit) {
                resp->error = TS_LOCALAPI_ERR_TOO_LARGE;
                free(buf);
                return NULL;
            }
            grown = cap <= limit / 2 ? cap * 2 : limit;
            bigger = realloc(buf, grown + 1);
            if (bigger == NULL) {
                resp->error = TS_LOCALAPI_ERR_NOMEM;
                free(buf);
                return NULL;
            }
            buf = bigger;
            cap = grown;
        }
        n = recv(fd, buf + len, cap - len, 0);
        if (n > 0) {
            len += (size_t)n;
            continue;
        }
        if (n == 0)
            break;
        if (errno == EINTR)
            continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            int ready = wait_ready(fd, POLLIN, deadline);
            if (ready > 0)
                continue;
            resp->error = ready == 0 ? TS_LOCALAPI_ERR_TIMEOUT : TS_LOCALAPI_ERR_IO;
            resp->sys_errno = ready == 0 ? 0 : errno;
        } else {
            resp->error = TS_LOCALAPI_ERR_IO;
            resp->sys_errno = errno;
        }
        free(buf);
        return NULL;
    }
    if (len > max) {
        resp->error = TS_LOCALAPI_ERR_TOO_LARGE;
        free(buf);
        return NULL;
    }
    *out_len = len;
    return buf;
}

ts_localapi_error ts_localapi_request(const ts_localapi_addr *addr, const char *method,
                                      const char *path, const char *body, size_t body_len,
                                      int timeout_ms, size_t max_response,
                                      ts_localapi_response *resp)
{
    int64_t deadline = now_ms() + (timeout_ms > 0 ? timeout_ms : 0);
    size_t request_len = 0, len = 0;
    char *request, *buf = NULL;
    int fd;
    ts_http_response parsed;

    memset(resp, 0, sizeof *resp);
    request = ts_http_build_request(method, path, body, body_len, &request_len);
    if (request == NULL) {
        resp->error = TS_LOCALAPI_ERR_REQUEST;
        return resp->error;
    }
    fd = open_socket(addr, deadline, resp);
    if (fd >= 0) {
        if (send_all(fd, request, request_len, deadline, resp))
            buf = receive_all(fd, deadline, max_response, &len, resp);
        close(fd);
    }
    free(request);
    if (buf == NULL)
        return resp->error;

    if (ts_http_parse_response(buf, len, &parsed) != TS_HTTP_OK) {
        free(buf);
        resp->error = TS_LOCALAPI_ERR_PROTOCOL;
        return resp->error;
    }
    memmove(buf, buf + parsed.body_off, parsed.body_len);
    buf[parsed.body_len] = '\0';
    resp->error = TS_LOCALAPI_OK;
    resp->status = parsed.status;
    resp->body = buf;
    resp->body_len = parsed.body_len;
    return TS_LOCALAPI_OK;
}

void ts_localapi_response_free(ts_localapi_response *resp)
{
    free(resp->body);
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

void ts_localapi_describe_failure(const ts_localapi_addr *addr, const ts_localapi_response *resp,
                                  char *buf, size_t size)
{
    char where[160];
    char detail[256];

    if (size == 0)
        return;
    ts_localapi_addr_format(addr, where, sizeof where);
    switch (resp->error) {
    case TS_LOCALAPI_OK:
        error_detail(resp->body, resp->body_len, detail, sizeof detail);
        if (detail[0] != '\0')
            snprintf(buf, size, "tailscaled answered with status %d: %s", resp->status, detail);
        else
            snprintf(buf, size, "tailscaled answered with status %d.", resp->status);
        break;
    case TS_LOCALAPI_ERR_SOCKET:
        if (resp->sys_errno == ENOENT)
            snprintf(buf, size, "There is no tailscaled socket at %s. Is tailscaled running?", where);
        else if (resp->sys_errno == ECONNREFUSED)
            snprintf(buf, size, "Nothing is listening at %s. Is tailscaled running?", where);
        else
            snprintf(buf, size, "Can't connect to tailscaled at %s: %s.", where,
                     strerror(resp->sys_errno));
        break;
    case TS_LOCALAPI_ERR_IO:
        snprintf(buf, size, "The connection to tailscaled at %s failed: %s.", where,
                 strerror(resp->sys_errno));
        break;
    case TS_LOCALAPI_ERR_TIMEOUT:
        snprintf(buf, size, "tailscaled at %s didn't answer in time.", where);
        break;
    case TS_LOCALAPI_ERR_TOO_LARGE:
        snprintf(buf, size, "tailscaled's answer was too large.");
        break;
    case TS_LOCALAPI_ERR_PROTOCOL:
        snprintf(buf, size, "tailscaled's answer wasn't a valid HTTP response.");
        break;
    case TS_LOCALAPI_ERR_REQUEST:
        snprintf(buf, size, "The request to tailscaled couldn't be built.");
        break;
    case TS_LOCALAPI_ERR_NOMEM:
    default:
        snprintf(buf, size, "Out of memory.");
        break;
    }
}
