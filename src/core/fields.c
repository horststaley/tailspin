#include "fields.h"

#include <stdlib.h>
#include <string.h>

/* A copy of token i, malloc'd, in *out; NULL if it's no string or holds U+0000, found before the
 * copy is tried, so that a copy that fails failed for want of memory: false then. */
static bool copy_string(const ts_json_doc *doc, size_t i, char **out)
{
    *out = NULL;
    if (ts_json_type_at(doc, i) != TS_JSON_STRING || ts_json_string_holds_nul(doc, i))
        return true;
    *out = ts_json_get_string(doc, i);
    return *out != NULL;
}

bool ts_field_string(const ts_json_doc *doc, size_t obj, const char *key, char **out)
{
    if (!copy_string(doc, ts_json_object_get(doc, obj, key), out))
        return false;
    if (*out == NULL)
        *out = strdup("");
    return *out != NULL;
}

bool ts_field_strings(const ts_json_doc *doc, size_t obj, const char *key, char ***out, size_t *n)
{
    size_t array = ts_json_object_get(doc, obj, key);
    size_t count = ts_json_type_at(doc, array) == TS_JSON_ARRAY ? ts_json_count(doc, array) : 0;
    size_t i = ts_json_first(doc, array), kept = 0;
    char **strings;

    *out = NULL;
    *n = 0;
    if (count == 0)
        return true;
    strings = calloc(count, sizeof *strings);
    if (strings == NULL)
        return false;
    for (size_t m = 0; m < count && i != TS_JSON_NONE; m++, i = ts_json_skip(doc, i)) {
        if (!copy_string(doc, i, &strings[kept])) {
            ts_strings_free(strings, kept);
            return false;
        }
        if (strings[kept] != NULL)
            kept++;
    }
    if (kept == 0) {
        free(strings);
        strings = NULL;
    }
    *out = strings;
    *n = kept;
    return true;
}

bool ts_field_bool(const ts_json_doc *doc, size_t obj, const char *key)
{
    bool value = false;

    ts_json_get_bool(doc, ts_json_object_get(doc, obj, key), &value);
    return value;
}

int64_t ts_field_int64(const ts_json_doc *doc, size_t obj, const char *key)
{
    int64_t value = 0;

    if (!ts_json_get_int64(doc, ts_json_object_get(doc, obj, key), &value))
        return 0;
    return value;
}

bool ts_field_time(const ts_json_doc *doc, size_t obj, const char *key, ts_time *out)
{
    char *s;

    *out = TS_TIME_NONE;
    if (!copy_string(doc, ts_json_object_get(doc, obj, key), &s))
        return false;
    if (s != NULL && !ts_time_parse_rfc3339(s, out))
        *out = TS_TIME_NONE;
    free(s);
    return true;
}

void ts_strings_free(char **strings, size_t n)
{
    if (strings == NULL)
        return;
    for (size_t i = 0; i < n; i++)
        free(strings[i]);
    free(strings);
}
