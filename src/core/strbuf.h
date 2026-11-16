/* A growable byte buffer whose failures are sticky, so appends need no checks. */
#ifndef TAILSPIN_STRBUF_H
#define TAILSPIN_STRBUF_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    bool failed;
} ts_strbuf;

void ts_strbuf_init(ts_strbuf *b);
void ts_strbuf_append(ts_strbuf *b, const char *s, size_t n);
void ts_strbuf_append_str(ts_strbuf *b, const char *s);

/* Appends s as a quoted JSON string. */
void ts_strbuf_append_json_string(ts_strbuf *b, const char *s);

/* Returns the NUL-terminated contents and hands them to the caller, or NULL
 * (and frees them) if an append failed. len may be NULL. */
char *ts_strbuf_finish(ts_strbuf *b, size_t *len);

void ts_strbuf_free(ts_strbuf *b);

#endif
