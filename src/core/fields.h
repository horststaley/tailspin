/* Typed fields of a JSON object, with defaults when a field is missing or of another type. */
#ifndef TAILSPIN_FIELDS_H
#define TAILSPIN_FIELDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "format.h"
#include "json.h"

/* A malloc'd copy of a string field, "" if missing. False only when memory runs out. */
bool ts_field_string(const ts_json_doc *doc, size_t obj, const char *key, char **out);

/* A field's string elements, malloc'd; other elements, and strings holding U+0000,
 * are skipped. False only when memory runs out. */
bool ts_field_strings(const ts_json_doc *doc, size_t obj, const char *key, char ***out, size_t *n);

bool ts_field_bool(const ts_json_doc *doc, size_t obj, const char *key);
int64_t ts_field_int64(const ts_json_doc *doc, size_t obj, const char *key);

/* An RFC 3339 time field, TS_TIME_NONE if missing or unparsable. */
ts_time ts_field_time(const ts_json_doc *doc, size_t obj, const char *key);

void ts_strings_free(char **strings, size_t n);

#endif
