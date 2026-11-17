#include "fields.h"

#include <stdlib.h>
#include <string.h>

bool ts_field_string(const ts_json_doc *doc, size_t obj, const char *key, char **out)
{
    char *s = ts_json_get_string(doc, ts_json_object_get(doc, obj, key));

    if (s == NULL)
        s = strdup("");
    *out = s;
    return s != NULL;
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
        char *s;
        if (ts_json_type_at(doc, i) != TS_JSON_STRING)
            continue;
        s = ts_json_get_string(doc, i);
        if (s != NULL) /* NULL: the string holds U+0000, or memory ran out */
            strings[kept++] = s;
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

ts_time ts_field_time(const ts_json_doc *doc, size_t obj, const char *key)
{
    char *s = ts_json_get_string(doc, ts_json_object_get(doc, obj, key));
    ts_time t = TS_TIME_NONE;

    if (s != NULL && !ts_time_parse_rfc3339(s, &t))
        t = TS_TIME_NONE;
    free(s);
    return t;
}

void ts_strings_free(char **strings, size_t n)
{
    if (strings == NULL)
        return;
    for (size_t i = 0; i < n; i++)
        free(strings[i]);
    free(strings);
}
