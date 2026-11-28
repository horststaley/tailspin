#include "drive.h"

#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "strbuf.h"

/* The name a folder's share gets when the folder's own leaves neither a letter nor a digit. */
#define FALLBACK_NAME "folder"

/* Room for the number a name's base takes after it, " (N)", and its NUL, N a size_t: at most
 * three digits for each of its bytes. */
#define NUMBER_ROOM (3 * sizeof(size_t) + 4)

static void share_clear(ts_drive_share *s)
{
    free(s->name);
    free(s->path);
    free(s->as);
    memset(s, 0, sizeof *s);
}

void ts_drive_shares_clear(ts_drive_shares *shares)
{
    for (size_t i = 0; i < shares->n_shares; i++)
        share_clear(&shares->shares[i]);
    free(shares->shares);
    memset(shares, 0, sizeof *shares);
}

/* What reading a share's field came to. */
typedef enum {
    FIELD_OK,
    FIELD_MALFORMED,
    FIELD_NOMEM,
} field_result;

/* A string field of the share at obj, malloc'd into *out: "" if it's missing, as tailscaled leaves
 * out one that's empty. */
static field_result string_field(const ts_json_doc *doc, size_t obj, const char *key, char **out)
{
    size_t v = ts_json_object_get(doc, obj, key);

    if (v == TS_JSON_NONE) {
        *out = strdup("");
        return *out != NULL ? FIELD_OK : FIELD_NOMEM;
    }
    if (ts_json_type_at(doc, v) != TS_JSON_STRING || ts_json_string_holds_nul(doc, v))
        return FIELD_MALFORMED;
    *out = ts_json_get_string(doc, v);
    return *out != NULL ? FIELD_OK : FIELD_NOMEM;
}

bool ts_drive_shares_parse(const char *json, size_t len, ts_drive_shares *out)
{
    ts_json_doc doc;
    ts_json_type type;
    size_t count, element;
    field_result r = FIELD_OK;

    memset(out, 0, sizeof *out);
    if (ts_json_parse(&doc, json, len) != TS_JSON_OK)
        return false;
    type = ts_json_type_at(&doc, 0);
    if (type != TS_JSON_ARRAY && type != TS_JSON_NULL) {
        ts_json_free(&doc);
        return false;
    }
    count = ts_json_count(&doc, 0);
    if (count > 0) {
        out->shares = calloc(count, sizeof *out->shares);
        if (out->shares == NULL)
            r = FIELD_NOMEM;
    }
    element = ts_json_first(&doc, 0);
    for (size_t i = 0; r == FIELD_OK && i < count && element != TS_JSON_NONE; i++) {
        ts_drive_share *s = &out->shares[out->n_shares];

        if (ts_json_type_at(&doc, element) != TS_JSON_OBJECT) {
            r = FIELD_MALFORMED;
            break;
        }
        out->n_shares++; /* counted at once, so that clearing frees what's read of it */
        r = string_field(&doc, element, "name", &s->name);
        if (r == FIELD_OK)
            r = string_field(&doc, element, "path", &s->path);
        if (r == FIELD_OK)
            r = string_field(&doc, element, "who", &s->as);
        if (r == FIELD_OK && s->name[0] == '\0')
            r = FIELD_MALFORMED;
        element = ts_json_skip(&doc, element);
    }
    ts_json_free(&doc);
    if (r != FIELD_OK) {
        ts_drive_shares_clear(out);
        return false;
    }
    return true;
}

const ts_drive_share *ts_drive_shares_find(const ts_drive_shares *shares, const char *name)
{
    for (size_t i = 0; shares != NULL && name != NULL && i < shares->n_shares; i++) {
        if (strcmp(shares->shares[i].name, name) == 0)
            return &shares->shares[i];
    }
    return NULL;
}

/* The spaces Go's strings.TrimSpace trims, of ASCII. */
static bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}

/* A character tailscaled takes in a share's name, in lower case. */
static bool name_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '(' || c == ')' ||
           c == ' ';
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

ts_drive_name_check ts_drive_name_normalize(const char *text, char *out)
{
    size_t start = 0, end = strlen(text), n = 0;

    out[0] = '\0';
    while (start < end && is_space(text[start]))
        start++;
    while (end > start && is_space(text[end - 1]))
        end--;
    if (start == end)
        return TS_DRIVE_NAME_EMPTY;
    for (size_t i = start; i < end; i++) {
        char c = lower(text[i]);

        if (!name_char(c)) {
            out[0] = '\0';
            return TS_DRIVE_NAME_INVALID;
        }
        out[n++] = c;
    }
    out[n] = '\0';
    return TS_DRIVE_NAME_OK;
}

/* Writes " (number)" at out, and its NUL, in NUMBER_ROOM bytes at most. */
static void write_number(char *out, size_t number)
{
    char digits[3 * sizeof(size_t)];
    size_t n = 0;

    do {
        digits[n++] = (char)('0' + number % 10);
        number /= 10;
    } while (number > 0);
    *out++ = ' ';
    *out++ = '(';
    while (n > 0)
        *out++ = digits[--n];
    *out++ = ')';
    *out = '\0';
}

char *ts_drive_name_for_folder(const char *folder, const ts_drive_shares *taken)
{
    size_t len = strlen(folder), n = 0, start = 0;
    char *base = malloc(len + sizeof FALLBACK_NAME), *name;
    bool refused = false, named = false;

    if (base == NULL)
        return NULL;
    for (size_t i = 0; i < len; i++) {
        char c = lower(folder[i]);

        if (name_char(c)) {
            base[n++] = c;
            refused = false;
            named = named || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        } else if (!refused) {
            /* A run of characters tailscaled refuses, each byte of one in UTF-8 among them. */
            base[n++] = '_';
            refused = true;
        }
    }
    while (start < n && base[start] == ' ')
        start++;
    while (n > start && base[n - 1] == ' ')
        n--;
    if (named) {
        memmove(base, base + start, n - start);
        base[n - start] = '\0';
    } else {
        memcpy(base, FALLBACK_NAME, sizeof FALLBACK_NAME);
    }
    if (ts_drive_shares_find(taken, base) == NULL)
        return base;
    /* Of the names "BASE (2)" on, n_shares + 1 can't all be taken. The base is copied once, and
     * each number written after it. */
    n = strlen(base);
    name = malloc(n + NUMBER_ROOM);
    if (name != NULL)
        memcpy(name, base, n);
    for (size_t i = 2; name != NULL && i <= taken->n_shares + 2; i++) {
        write_number(name + n, i);
        if (ts_drive_shares_find(taken, name) == NULL) {
            free(base);
            return name;
        }
    }
    free(name);
    free(base);
    return NULL;
}

/* body as written, NUL-terminated, malloc'd; NULL if it isn't JSON, as with a string that isn't
 * UTF-8, or memory ran out. */
static char *checked_json(ts_strbuf *b)
{
    size_t len, ntokens;
    char *body = ts_strbuf_finish(b, &len);

    if (body != NULL && ts_json_tokenize(body, len, NULL, 0, &ntokens) != TS_JSON_OK) {
        free(body);
        return NULL;
    }
    return body;
}

char *ts_drive_share_body(const char *name, const char *path)
{
    ts_strbuf b;

    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, "{\"name\":");
    ts_strbuf_append_json_string(&b, name);
    ts_strbuf_append_str(&b, ",\"path\":");
    ts_strbuf_append_json_string(&b, path);
    ts_strbuf_append_str(&b, "}");
    return checked_json(&b);
}

char *ts_drive_rename_body(const char *from, const char *to)
{
    ts_strbuf b;

    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, "[");
    ts_strbuf_append_json_string(&b, from);
    ts_strbuf_append_str(&b, ",");
    ts_strbuf_append_json_string(&b, to);
    ts_strbuf_append_str(&b, "]");
    return checked_json(&b);
}

/* A byte a path's segment holds as it is: RFC 3986's unreserved characters. */
static bool unreserved(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
           c == '.' || c == '_' || c == '~';
}

char *ts_drive_folder_uri(const char *tailnet)
{
    static const char hex[] = "0123456789ABCDEF";
    /* A segment of dots alone would name a folder, or its parent, in the URI's stead. */
    bool dots = strspn(tailnet, ".") == strlen(tailnet);
    ts_strbuf b;

    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, TS_DRIVE_URI);
    for (const char *p = tailnet; *p != '\0'; p++) {
        unsigned char c = (unsigned char)*p;

        if (unreserved(*p) && !(dots && *p == '.')) {
            ts_strbuf_append(&b, p, 1);
        } else {
            char escaped[3] = {'%', hex[c >> 4], hex[c & 0x0F]};

            ts_strbuf_append(&b, escaped, sizeof escaped);
        }
    }
    if (tailnet[0] != '\0')
        ts_strbuf_append_str(&b, "/");
    return ts_strbuf_finish(&b, NULL);
}
