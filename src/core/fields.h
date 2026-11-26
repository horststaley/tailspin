/* Typed fields of a JSON object, with defaults when a field is missing or of another type. */
#ifndef TAILSPIN_FIELDS_H
#define TAILSPIN_FIELDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "format.h"
#include "json.h"

/* A malloc'd copy of a string field, "" if missing, of another type, or holding U+0000, which
 * Tailspin's strings can't. False, with *out NULL, only when memory runs out: a copy that failed
 * never reads as "". */
bool ts_field_string(const ts_json_doc *doc, size_t obj, const char *key, char **out);

/* A field's string elements, malloc'd; other elements, and strings holding U+0000,
 * are skipped. False, with *out NULL and *n 0, only when memory runs out, rather than
 * skip an element whose copy failed. */
bool ts_field_strings(const ts_json_doc *doc, size_t obj, const char *key, char ***out, size_t *n);

bool ts_field_bool(const ts_json_doc *doc, size_t obj, const char *key);
int64_t ts_field_int64(const ts_json_doc *doc, size_t obj, const char *key);

/* An RFC 3339 time field, in *out: TS_TIME_NONE if missing or unparsable. False, with *out
 * TS_TIME_NONE, only when memory runs out. */
bool ts_field_time(const ts_json_doc *doc, size_t obj, const char *key, ts_time *out);

void ts_strings_free(char **strings, size_t n);

#endif
