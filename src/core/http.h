/* The HTTP/1.1 subset tailscaled's LocalAPI needs: one request per connection. */
#ifndef TAILSPIN_HTTP_H
#define TAILSPIN_HTTP_H

#include <stddef.h>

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
} ts_http_response;

/*
 * Builds a request with "Connection: close" and, when body is not NULL, a
 * JSON body. Returns a malloc'd buffer of *len bytes, or NULL if the method
 * or path contains characters a request line can't hold, or on no memory.
 */
char *ts_http_build_request(const char *method, const char *path, const char *body,
                            size_t body_len, size_t *len);

/*
 * Parses a complete response: the bytes the server sent before closing the
 * connection. A chunked body is decoded in place, so buf is modified.
 */
ts_http_error ts_http_parse_response(char *buf, size_t len, ts_http_response *resp);

#endif
