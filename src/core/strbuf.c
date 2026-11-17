#include "strbuf.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

void ts_strbuf_init(ts_strbuf *b)
{
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    b->failed = false;
}

/* Makes room for n more bytes plus a terminating NUL. */
static bool reserve(ts_strbuf *b, size_t n)
{
    size_t need, cap;
    char *data;

    if (b->failed)
        return false;
    if (n > SIZE_MAX - 1 - b->len) {
        b->failed = true;
        return false;
    }
    need = b->len + n + 1;
    if (need <= b->cap)
        return true;
    cap = b->cap > 0 ? b->cap : 64;
    while (cap < need) {
        if (cap > SIZE_MAX / 2) {
            cap = need;
            break;
        }
        cap *= 2;
    }
    data = realloc(b->data, cap);
    if (data == NULL) {
        b->failed = true;
        return false;
    }
    b->data = data;
    b->cap = cap;
    return true;
}

void ts_strbuf_append(ts_strbuf *b, const char *s, size_t n)
{
    if (!reserve(b, n))
        return;
    if (n > 0)
        memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

void ts_strbuf_append_str(ts_strbuf *b, const char *s)
{
    ts_strbuf_append(b, s, strlen(s));
}

void ts_strbuf_append_json_string(ts_strbuf *b, const char *s)
{
    static const char hex[] = "0123456789abcdef";

    ts_strbuf_append(b, "\"", 1);
    for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
        unsigned char c = *p;
        if (c == '"') {
            ts_strbuf_append(b, "\\\"", 2);
        } else if (c == '\\') {
            ts_strbuf_append(b, "\\\\", 2);
        } else if (c < 0x20 || c == 0x7F) {
            char esc[6] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 0x0F]};
            ts_strbuf_append(b, esc, sizeof esc);
        } else {
            char ch = (char)c;
            ts_strbuf_append(b, &ch, 1);
        }
    }
    ts_strbuf_append(b, "\"", 1);
}

char *ts_strbuf_finish(ts_strbuf *b, size_t *len)
{
    char *data;

    if (!reserve(b, 0)) {
        ts_strbuf_free(b);
        return NULL;
    }
    b->data[b->len] = '\0';
    data = b->data;
    if (len != NULL)
        *len = b->len;
    ts_strbuf_init(b);
    return data;
}

void ts_strbuf_free(ts_strbuf *b)
{
    free(b->data);
    ts_strbuf_init(b);
}
