/* The HTTP/1.1 subset tailscaled's LocalAPI needs: one request per connection. */
#ifndef TAILSPIN_HTTP_H
#define TAILSPIN_HTTP_H

#include <stddef.h>
#include <stdint.h>

/* The Host header tailscaled expects on LocalAPI requests. */
#define TS_HTTP_LOCALAPI_HOST "local-tailscaled.sock"

typedef enum {
    TS_HTTP_OK = 0,
    TS_HTTP_ERR_MALFORMED, /* not a valid HTTP/1.x response */
    TS_HTTP_ERR_TRUNCATED, /* the response ended early */
} ts_http_error;

typedef struct {
    int status;      /* 100..599 */
    size_t body_off; /* the body is buf[body_off, body_off + body_len) */
    size_t body_len;
    /* The last ETag header's value, without the spaces around it: buf[etag_off, etag_off +
     * etag_len), etag_len being 0 without one. */
    size_t etag_off;
    size_t etag_len;
} ts_http_response;

/* How a response's body ends. */
typedef enum {
    TS_HTTP_BODY_NONE,    /* there's none: 1xx, 204, 304 */
    TS_HTTP_BODY_LENGTH,  /* after content_length bytes */
    TS_HTTP_BODY_CHUNKED, /* with its last chunk */
    TS_HTTP_BODY_CLOSE,   /* when the server closes the connection */
} ts_http_framing;

typedef struct {
    int status;            /* 100..599 */
    size_t body_off;       /* where the body starts, after the blank line */
    ts_http_framing framing;
    uint64_t content_length; /* for TS_HTTP_BODY_LENGTH: 64 bits on a 32-bit system too */
    /* The last ETag header's value, as in ts_http_response. */
    size_t etag_off;
    size_t etag_len;
} ts_http_head;

/*
 * Builds a request with "Connection: close" and, when body is not NULL, a
 * JSON body. Returns a malloc'd buffer of *len bytes, or NULL if the method
 * or path contains characters a request line can't hold, or on no memory.
 */
char *ts_http_build_request(const char *method, const char *path, const char *body,
                            size_t body_len, size_t *len);

/*
 * As ts_http_build_request, with an If-Match header of if_match, an entity tag as a response's ETag
 * gave it, when it's not NULL: tailscaled then refuses, with 412, a change to what it tags once
 * that has changed. NULL, too, if if_match is empty or holds anything but visible ASCII.
 */
char *ts_http_build_conditional_request(const char *method, const char *path, const char *if_match,
                                        const char *body, size_t body_len, size_t *len);

/*
 * Builds the head of a request whose body, length bytes of
 * application/octet-stream, the caller sends after it. NULL as
 * ts_http_build_request.
 */
char *ts_http_build_upload_head(const char *method, const char *path, uint64_t length,
                                size_t *len);

/*
 * Parses a response's status line and headers at the start of buf: TRUNCATED
 * until buf holds the blank line that ends them.
 */
ts_http_error ts_http_parse_head(const char *buf, size_t len, ts_http_head *head);

/*
 * Parses a complete response: the bytes the server sent before closing the
 * connection. A chunked body is decoded in place, so buf is modified.
 */
ts_http_error ts_http_parse_response(char *buf, size_t len, ts_http_response *resp);

#endif
