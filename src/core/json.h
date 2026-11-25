/* A small, strict JSON (RFC 8259) tokenizer and accessors. */
#ifndef TAILSPIN_JSON_H
#define TAILSPIN_JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Token index meaning "no such value". */
#define TS_JSON_NONE SIZE_MAX

/* Arrays and objects nested deeper than this are rejected. */
#define TS_JSON_MAX_DEPTH 64

typedef enum {
    TS_JSON_NULL,
    TS_JSON_FALSE,
    TS_JSON_TRUE,
    TS_JSON_NUMBER,
    TS_JSON_STRING,
    TS_JSON_ARRAY,
    TS_JSON_OBJECT,
} ts_json_type;

typedef enum {
    TS_JSON_OK = 0,
    TS_JSON_ERR_SYNTAX,
    TS_JSON_ERR_DEPTH,
    TS_JSON_ERR_NOMEM,
} ts_json_error;

/*
 * One value. Tokens are stored in document order: an object's members follow
 * it as key, value, key, value, ...; an array's elements follow it.
 */
typedef struct {
    ts_json_type type;
    size_t start; /* first byte; for strings, the byte after the opening quote */
    size_t end;   /* one past the last byte; for strings, the closing quote */
    size_t count; /* elements of an array, members of an object, else 0 */
    size_t next;  /* index of the first token after this value and its contents */
} ts_json_token;

typedef struct {
    const char *src; /* borrowed: must outlive the document */
    size_t len;
    ts_json_token *tokens;
    size_t ntokens;
} ts_json_doc;

/*
 * Tokenizes src[0, len) as exactly one JSON value surrounded by optional
 * whitespace. With tokens == NULL it only validates and sets *ntokens to the
 * number of tokens needed. Otherwise it writes at most cap tokens and fails
 * with TS_JSON_ERR_NOMEM if more are needed. Strings must be valid UTF-8.
 */
ts_json_error ts_json_tokenize(const char *src, size_t len, ts_json_token *tokens,
                               size_t cap, size_t *ntokens);

/* Tokenizes src into a newly allocated token array; free it with ts_json_free. */
ts_json_error ts_json_parse(ts_json_doc *doc, const char *src, size_t len);
void ts_json_free(ts_json_doc *doc);

/* Type of token i, or TS_JSON_NULL if i is out of range. */
ts_json_type ts_json_type_at(const ts_json_doc *doc, size_t i);

/* Value of member `key` in object obj, or TS_JSON_NONE. */
size_t ts_json_object_get(const ts_json_doc *doc, size_t obj, const char *key);

/* First element of an array or first key of an object, or TS_JSON_NONE. */
size_t ts_json_first(const ts_json_doc *doc, size_t container);

/* Token after value i and its contents: the next array element, or after an
 * object member's value, the next key. TS_JSON_NONE if i is out of range. */
size_t ts_json_skip(const ts_json_doc *doc, size_t i);

/* Number of elements or members, or 0 if i is no array or object. */
size_t ts_json_count(const ts_json_doc *doc, size_t i);

bool ts_json_get_bool(const ts_json_doc *doc, size_t i, bool *out);

/* An integer number without fraction or exponent that fits in int64_t. */
bool ts_json_get_int64(const ts_json_doc *doc, size_t i, int64_t *out);

/* Unescaped, NUL-terminated copy of string token i (malloc'd). NULL if i is
 * no string, the string contains U+0000, or memory runs out. */
char *ts_json_get_string(const ts_json_doc *doc, size_t i);

/* Whether string token i, unescaped, equals s. */
bool ts_json_string_equals(const ts_json_doc *doc, size_t i, const char *s);

/* Whether string token i holds U+0000, for which ts_json_get_string gives NULL; false if i is no
 * string. It allocates nothing, so a copy of a string token that fails though this is false failed
 * for want of memory. */
bool ts_json_string_holds_nul(const ts_json_doc *doc, size_t i);

#endif
