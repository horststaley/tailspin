/* Requests to tailscaled's LocalAPI over its Unix socket, or over TCP for tests. */
#ifndef TAILSPIN_LOCALAPI_H
#define TAILSPIN_LOCALAPI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* Where tailscaled listens on Linux unless started with --socket. */
#define TS_LOCALAPI_DEFAULT_SOCKET "/var/run/tailscale/tailscaled.sock"

/* Responses larger than this are refused. */
#define TS_LOCALAPI_MAX_RESPONSE (64u * 1024u * 1024u)

#define TS_LOCALAPI_TIMEOUT_MS 10000

typedef enum {
    TS_ADDR_UNIX,
    TS_ADDR_TCP,
} ts_addr_kind;

typedef struct {
    ts_addr_kind kind;
    char path[108]; /* TS_ADDR_UNIX: fits sockaddr_un.sun_path */
    char host[46];  /* TS_ADDR_TCP: a numeric IPv4 or IPv6 address */
    char port[6];   /* TS_ADDR_TCP: 1..65535 */
} ts_localapi_addr;

/*
 * Parses where to reach tailscaled: NULL or "" for the default socket, a path
 * starting with '/', "unix:PATH", or "tcp:HOST:PORT" with a numeric host
 * ("tcp:[::1]:PORT" for IPv6).
 */
bool ts_localapi_addr_parse(const char *spec, ts_localapi_addr *out);

/*
 * The address as people read it: the socket path, HOST:PORT, or [HOST]:PORT for an IPv6 host; ""
 * if snprintf fails.
 */
void ts_localapi_addr_format(const ts_localapi_addr *addr, char *buf, size_t size);

typedef enum {
    TS_LOCALAPI_OK = 0,     /* a response arrived; see status */
    TS_LOCALAPI_ERR_SOCKET, /* the socket couldn't be made or connected; see sys_errno */
    TS_LOCALAPI_ERR_IO,     /* sending or receiving failed; see sys_errno */
    TS_LOCALAPI_ERR_TIMEOUT,
    TS_LOCALAPI_ERR_TOO_LARGE,
    TS_LOCALAPI_ERR_PROTOCOL, /* not a whole HTTP response, or its ETag held a NUL */
    TS_LOCALAPI_ERR_REQUEST,  /* the request couldn't be built */
    TS_LOCALAPI_ERR_NOMEM,
    TS_LOCALAPI_ERR_CANCELLED, /* a stream's cancel_fd said to stop */
    TS_LOCALAPI_ERR_READ,      /* a stream's body couldn't be read: sys_errno, 0 if it ended early */
    TS_LOCALAPI_ERR_WRITE,     /* a stream's response couldn't be written: sys_errno */
} ts_localapi_error;

typedef struct {
    ts_localapi_error error;
    int sys_errno;
    int status;      /* HTTP status when error is TS_LOCALAPI_OK */
    char *body;      /* NUL-terminated, malloc'd; NULL unless error is TS_LOCALAPI_OK */
    size_t body_len; /* excluding the NUL */
    char *etag;      /* the answer's ETag header, malloc'd; NULL without one */
} ts_localapi_response;

/*
 * Sends one request and waits up to timeout_ms for the whole response.
 * body may be NULL. Returns resp->error. Free resp with
 * ts_localapi_response_free whatever the result.
 */
ts_localapi_error ts_localapi_request(const ts_localapi_addr *addr, const char *method,
                                      const char *path, const char *body, size_t body_len,
                                      int timeout_ms, size_t max_response,
                                      ts_localapi_response *resp);

/*
 * As ts_localapi_request, with an If-Match header of if_match, an ETag an answer gave, unless it's
 * NULL: tailscaled 1.50 and newer then refuse to change its serve configuration with 412 once it
 * differs from the one that ETag tags. One it can't hold, as one holding spaces, can't be sent.
 */
ts_localapi_error ts_localapi_request_if_match(const ts_localapi_addr *addr, const char *method,
                                               const char *path, const char *if_match,
                                               const char *body, size_t body_len, int timeout_ms,
                                               size_t max_response, ts_localapi_response *resp);

void ts_localapi_response_free(ts_localapi_response *resp);

/* Reads up to n bytes of a request's body into buf: how many, 0 at its end, or -1 with errno set. */
typedef ssize_t (*ts_localapi_read_fn)(void *data, char *buf, size_t n);

/*
 * A request whose body or response may be larger than memory, as Taildrop's
 * files are, and may take as long as a peer takes to take one.
 */
typedef struct {
    ts_localapi_read_fn read; /* the body, body_len bytes of application/octet-stream; NULL: none */
    void *read_data;
    uint64_t body_len;
    int response_fd;     /* a 2xx response's body is written here; -1: kept in resp->body */
    /* The request stops once this is readable; -1: never. Unless -1, it stays open till the call
     * returns, and is made readable to stop it: one that only hangs up or fails, as a pipe whose
     * write end is closed does, stops nothing, and the call's waits then return at once. */
    int cancel_fd;
    int idle_timeout_ms; /* it stops when nothing moves for this long; 0 or less: never */
    /* How long to wait for the answer once the body is sent, as the receiver may
     * take a while to finish with it; 0 or less: as long as it takes. */
    int answer_timeout_ms;
    /* Bytes of the body sent, or of a 2xx response's body written, so far, of
     * total: body_len, or the response's Content-Length, 0 when it has none. */
    void (*progress)(uint64_t done, uint64_t total, void *data);
    void *progress_data;
} ts_localapi_stream;

/*
 * Sends one request as stream says, and reads its response: a 2xx one's body
 * to stream->response_fd unless it's -1, then with resp->body ""; any other
 * as ts_localapi_request reads one, at most max_response bytes. A response
 * with a length ends there, without waiting for the connection's end, and an
 * answer tailscaled gives before it reads the whole body still comes through,
 * though it then resets the connection. Returns resp->error. Free resp with
 * ts_localapi_response_free whatever the result.
 */
ts_localapi_error ts_localapi_request_stream(const ts_localapi_addr *addr, const char *method,
                                             const char *path, const ts_localapi_stream *stream,
                                             size_t max_response, ts_localapi_response *resp);

/* A ts_localapi_read_fn for a file descriptor: data points to the int. */
ssize_t ts_localapi_read_fd(void *data, char *buf, size_t n);

/*
 * Watches tailscaled's IPN bus (ipnbus.h): GETs path, such as TS_IPNBUS_PATH, and hands each
 * message to fn, a ts_ipnbus_message_fn, with data, on this thread, as it comes, till the stream
 * ends, fn returns false, or cancel_fd, unless -1, is readable, cancel_fd kept open as
 * ts_localapi_stream's is. Connecting, sending and the answer's head wait up to timeout_ms; the
 * stream may then be quiet as long as it lasts. Returns resp->error: TS_LOCALAPI_OK with
 * resp->status 200 once the stream ran, and ended or fn stopped it; with another status and
 * resp->body what tailscaled said, as it refused; TS_LOCALAPI_ERR_PROTOCOL for an answer that
 * isn't one it can read; else why tailscaled couldn't be reached, or the connection failed, or
 * TS_LOCALAPI_ERR_CANCELLED. Free resp with ts_localapi_response_free whatever the result.
 */
ts_localapi_error ts_localapi_watch(const ts_localapi_addr *addr, const char *path, int timeout_ms,
                                    int cancel_fd,
                                    bool (*fn)(const char *json, size_t len, void *data),
                                    void *data, ts_localapi_response *resp);

/* Whether the request reached tailscaled and it answered 2xx. */
bool ts_localapi_succeeded(const ts_localapi_response *resp);

/*
 * Describes a failed request for people: why tailscaled couldn't be reached,
 * or what it answered, in valid UTF-8, the socket's path and strerror's text
 * with each byte that begins no UTF-8 character as '?'; "" if an snprintf it
 * makes fails.
 * Not thread-safe: it uses strerror.
 */
void ts_localapi_describe_failure(const ts_localapi_addr *addr, const ts_localapi_response *resp,
                                  char *buf, size_t size);

#endif
