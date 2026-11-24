#include "http.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "strbuf.h"

static bool is_tchar(char c)
{
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
        return true;
    return c != '\0' && strchr("!#$%&'*+-.^_`|~", c) != NULL;
}

static bool valid_method(const char *method)
{
    if (method[0] == '\0')
        return false;
    for (const char *p = method; *p != '\0'; p++) {
        if (!is_tchar(*p))
            return false;
    }
    return true;
}

/* Whether s is visible ASCII alone. */
static bool visible_ascii(const char *s)
{
    for (const char *p = s; *p != '\0'; p++) {
        if (*p < 0x21 || *p > 0x7E)
            return false;
    }
    return true;
}

/* Origin-form request target: '/' then visible ASCII only. */
static bool valid_path(const char *path)
{
    return path[0] == '/' && visible_ascii(path);
}

/* An entity tag a request can send back: visible ASCII, at least one character of it. */
static bool valid_tag(const char *tag)
{
    return tag[0] != '\0' && visible_ascii(tag);
}

/* Appends a request's head: its body, if has_length, is length bytes of content_type, or none;
 * with if_match, it asks for the change only while what it changes has that entity tag. */
static bool append_head(ts_strbuf *b, const char *method, const char *path, const char *if_match,
                        const char *content_type, bool has_length, uint64_t length)
{
    char number[32];

    if (!valid_method(method) || !valid_path(path) || (if_match != NULL && !valid_tag(if_match)))
        return false;
    ts_strbuf_append_str(b, method);
    ts_strbuf_append_str(b, " ");
    ts_strbuf_append_str(b, path);
    ts_strbuf_append_str(b, " HTTP/1.1\r\n"
                            "Host: " TS_HTTP_LOCALAPI_HOST "\r\n"
                            "User-Agent: tailspin\r\n"
                            "Connection: close\r\n");
    if (if_match != NULL) {
        ts_strbuf_append_str(b, "If-Match: ");
        ts_strbuf_append_str(b, if_match);
        ts_strbuf_append_str(b, "\r\n");
    }
    if (content_type != NULL) {
        ts_strbuf_append_str(b, "Content-Type: ");
        ts_strbuf_append_str(b, content_type);
        ts_strbuf_append_str(b, "\r\n");
    }
    if (has_length) {
        snprintf(number, sizeof number, "%llu", (unsigned long long)length);
        ts_strbuf_append_str(b, "Content-Length: ");
        ts_strbuf_append_str(b, number);
        ts_strbuf_append_str(b, "\r\n");
    }
    ts_strbuf_append_str(b, "\r\n");
    return true;
}

char *ts_http_build_request(const char *method, const char *path, const char *body,
                            size_t body_len, size_t *len)
{
    return ts_http_build_conditional_request(method, path, NULL, body, body_len, len);
}

char *ts_http_build_conditional_request(const char *method, const char *path, const char *if_match,
                                        const char *body, size_t body_len, size_t *len)
{
    ts_strbuf b;
    bool has_payload = body != NULL || strcmp(method, "POST") == 0 ||
                       strcmp(method, "PUT") == 0 || strcmp(method, "PATCH") == 0;

    ts_strbuf_init(&b);
    if (!append_head(&b, method, path, if_match, body != NULL ? "application/json" : NULL,
                     has_payload, body != NULL ? body_len : 0)) {
        ts_strbuf_free(&b);
        return NULL;
    }
    if (body != NULL)
        ts_strbuf_append(&b, body, body_len);
    return ts_strbuf_finish(&b, len);
}

char *ts_http_build_upload_head(const char *method, const char *path, uint64_t length,
                                size_t *len)
{
    ts_strbuf b;

    ts_strbuf_init(&b);
    if (!append_head(&b, method, path, NULL, "application/octet-stream", true, length)) {
        ts_strbuf_free(&b);
        return NULL;
    }
    return ts_strbuf_finish(&b, len);
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* Offset of the first CRLF in buf[from, len), or SIZE_MAX. */
static size_t find_crlf(const char *buf, size_t from, size_t len)
{
    for (size_t i = from; i < len && len - i >= 2; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n')
            return i;
    }
    return SIZE_MAX;
}

/* Whether s[0, n) equals the lowercase string `lower`, ignoring ASCII case. */
static bool equals_lower(const char *s, size_t n, const char *lower)
{
    size_t i;

    for (i = 0; i < n; i++) {
        char c = s[i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        if (lower[i] == '\0' || c != lower[i])
            return false;
    }
    return lower[i] == '\0';
}

/* A Content-Length, which a file saved to the disk may take past what a
 * 32-bit system's size_t holds. */
_Static_assert(sizeof(((ts_http_head *)0)->content_length) == 8, "a 64-bit Content-Length");

static bool parse_decimal(const char *s, size_t n, uint64_t *out)
{
    uint64_t value = 0;

    if (n == 0)
        return false;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9')
            return false;
        uint64_t digit = (uint64_t)(s[i] - '0');
        if (value > (UINT64_MAX - digit) / 10)
            return false;
        value = value * 10 + digit;
    }
    *out = value;
    return true;
}

/* Whether the last transfer coding in the list s[0, n) is "chunked". */
static bool last_coding_is_chunked(const char *s, size_t n)
{
    size_t start = n;

    while (start > 0 && s[start - 1] != ',')
        start--;
    while (start < n && (s[start] == ' ' || s[start] == '\t'))
        start++;
    return equals_lower(s + start, n - start, "chunked");
}

static ts_http_error decode_chunked(char *buf, size_t pos, size_t len, ts_http_response *resp)
{
    size_t in = pos, out = pos;

    for (;;) {
        size_t size = 0, digits = 0, line_end;
        int h;

        while (in < len && (h = hex_value(buf[in])) >= 0) {
            if (size > (SIZE_MAX - (size_t)h) / 16)
                return TS_HTTP_ERR_MALFORMED;
            size = size * 16 + (size_t)h;
            in++;
            digits++;
        }
        if (in >= len)
            return TS_HTTP_ERR_TRUNCATED;
        if (digits == 0)
            return TS_HTTP_ERR_MALFORMED;
        line_end = find_crlf(buf, in, len);
        if (line_end == SIZE_MAX)
            return TS_HTTP_ERR_TRUNCATED;
        /* Anything between the size and the CRLF is a chunk extension. */
        if (line_end != in && buf[in] != ';' && buf[in] != ' ' && buf[in] != '\t')
            return TS_HTTP_ERR_MALFORMED;
        in = line_end + 2;

        if (size == 0) {
            for (;;) {
                size_t trailer_end = find_crlf(buf, in, len);
                if (trailer_end == SIZE_MAX)
                    return TS_HTTP_ERR_TRUNCATED;
                if (trailer_end == in)
                    break;
                in = trailer_end + 2;
            }
            resp->body_off = pos;
            resp->body_len = out - pos;
            return TS_HTTP_OK;
        }
        if (len - in < size || len - in - size < 2)
            return TS_HTTP_ERR_TRUNCATED;
        if (buf[in + size] != '\r' || buf[in + size + 1] != '\n')
            return TS_HTTP_ERR_MALFORMED;
        memmove(buf + out, buf + in, size);
        out += size;
        in += size + 2;
    }
}

ts_http_error ts_http_parse_head(const char *buf, size_t len, ts_http_head *head)
{
    size_t line_end, pos, etag_off = 0, etag_len = 0;
    uint64_t content_length = 0;
    bool have_length = false, have_coding = false, chunked = false;
    int status;

    if (len >= 5 && memcmp(buf, "HTTP/", 5) != 0)
        return TS_HTTP_ERR_MALFORMED;
    line_end = find_crlf(buf, 0, len);
    if (line_end == SIZE_MAX)
        return TS_HTTP_ERR_TRUNCATED;
    /* "HTTP/1.x SP 3DIGIT" then optionally SP and a reason phrase. */
    if (line_end < 12 || memcmp(buf, "HTTP/1.", 7) != 0 || (buf[7] != '0' && buf[7] != '1') ||
        buf[8] != ' ' || buf[9] < '1' || buf[9] > '5' || buf[10] < '0' || buf[10] > '9' ||
        buf[11] < '0' || buf[11] > '9' || (line_end > 12 && buf[12] != ' '))
        return TS_HTTP_ERR_MALFORMED;
    status = (buf[9] - '0') * 100 + (buf[10] - '0') * 10 + (buf[11] - '0');

    pos = line_end + 2;
    for (;;) {
        const char *colon, *name, *value;
        size_t name_len, value_len;

        line_end = find_crlf(buf, pos, len);
        if (line_end == SIZE_MAX)
            return TS_HTTP_ERR_TRUNCATED;
        if (line_end == pos) {
            pos += 2;
            break;
        }
        name = buf + pos;
        colon = memchr(name, ':', line_end - pos);
        if (colon == NULL || colon == name)
            return TS_HTTP_ERR_MALFORMED;
        name_len = (size_t)(colon - name);
        for (size_t i = 0; i < name_len; i++) {
            if (!is_tchar(name[i]))
                return TS_HTTP_ERR_MALFORMED;
        }
        value = colon + 1;
        value_len = (size_t)(buf + line_end - value);
        while (value_len > 0 && (value[0] == ' ' || value[0] == '\t')) {
            value++;
            value_len--;
        }
        while (value_len > 0 && (value[value_len - 1] == ' ' || value[value_len - 1] == '\t'))
            value_len--;

        if (equals_lower(name, name_len, "content-length")) {
            uint64_t n;
            if (!parse_decimal(value, value_len, &n) || (have_length && n != content_length))
                return TS_HTTP_ERR_MALFORMED;
            content_length = n;
            have_length = true;
        } else if (equals_lower(name, name_len, "transfer-encoding")) {
            have_coding = true;
            chunked = last_coding_is_chunked(value, value_len);
        } else if (equals_lower(name, name_len, "etag")) {
            etag_off = (size_t)(value - buf);
            etag_len = value_len;
        }
        pos = line_end + 2;
    }

    head->status = status;
    head->body_off = pos;
    head->content_length = 0;
    head->etag_off = etag_off;
    head->etag_len = etag_len;
    if (status < 200 || status == 204 || status == 304)
        head->framing = TS_HTTP_BODY_NONE;
    else if (have_coding)
        head->framing = chunked ? TS_HTTP_BODY_CHUNKED : TS_HTTP_BODY_CLOSE;
    else if (have_length) {
        head->framing = TS_HTTP_BODY_LENGTH;
        head->content_length = content_length;
    } else {
        head->framing = TS_HTTP_BODY_CLOSE;
    }
    return TS_HTTP_OK;
}

ts_http_error ts_http_parse_response(char *buf, size_t len, ts_http_response *resp)
{
    ts_http_head head;
    ts_http_error err = ts_http_parse_head(buf, len, &head);

    if (err != TS_HTTP_OK)
        return err;
    resp->status = head.status;
    resp->body_off = head.body_off;
    resp->body_len = 0;
    resp->etag_off = head.etag_off;
    resp->etag_len = head.etag_len;
    switch (head.framing) {
    case TS_HTTP_BODY_NONE:
        return TS_HTTP_OK;
    case TS_HTTP_BODY_CHUNKED:
        return decode_chunked(buf, head.body_off, len, resp);
    case TS_HTTP_BODY_LENGTH:
        if (len - head.body_off < head.content_length)
            return TS_HTTP_ERR_TRUNCATED;
        resp->body_len = (size_t)head.content_length; /* within buf, so it fits */
        return TS_HTTP_OK;
    case TS_HTTP_BODY_CLOSE:
    default:
        resp->body_len = len - head.body_off;
        return TS_HTTP_OK;
    }
}
