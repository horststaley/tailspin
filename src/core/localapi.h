/* Requests to tailscaled's LocalAPI over its Unix socket, or over TCP for tests. */
#ifndef TAILSPIN_LOCALAPI_H
#define TAILSPIN_LOCALAPI_H

#include <stdbool.h>
#include <stddef.h>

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

/* The address as people read it: the socket path, or HOST:PORT. */
void ts_localapi_addr_format(const ts_localapi_addr *addr, char *buf, size_t size);

typedef enum {
    TS_LOCALAPI_OK = 0,     /* a response arrived; see status */
    TS_LOCALAPI_ERR_SOCKET, /* the socket couldn't be made or connected; see sys_errno */
    TS_LOCALAPI_ERR_IO,     /* sending or receiving failed; see sys_errno */
    TS_LOCALAPI_ERR_TIMEOUT,
    TS_LOCALAPI_ERR_TOO_LARGE,
    TS_LOCALAPI_ERR_PROTOCOL, /* the reply wasn't a complete HTTP response */
    TS_LOCALAPI_ERR_REQUEST,  /* the request couldn't be built */
    TS_LOCALAPI_ERR_NOMEM,
} ts_localapi_error;

typedef struct {
    ts_localapi_error error;
    int sys_errno;
    int status;      /* HTTP status when error is TS_LOCALAPI_OK */
    char *body;      /* NUL-terminated, malloc'd; NULL unless error is TS_LOCALAPI_OK */
    size_t body_len; /* excluding the NUL */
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

void ts_localapi_response_free(ts_localapi_response *resp);

/* Whether the request reached tailscaled and it answered 2xx. */
bool ts_localapi_succeeded(const ts_localapi_response *resp);

/*
 * Describes a failed request for people: why tailscaled couldn't be reached,
 * or what it answered. Not thread-safe: it uses strerror.
 */
void ts_localapi_describe_failure(const ts_localapi_addr *addr, const ts_localapi_response *resp,
                                  char *buf, size_t size);

#endif
