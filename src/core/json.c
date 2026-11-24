#include "json.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *src;
    size_t len;
    size_t pos;
    ts_json_token *tokens; /* NULL when only counting */
    size_t cap;
    size_t n; /* tokens emitted or counted so far */
} parser;

typedef struct {
    size_t token;
    bool is_object;
} frame;

static bool is_digit(char c)
{
    return c >= '0' && c <= '9';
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

static void skip_ws(parser *p)
{
    while (p->pos < p->len) {
        char c = p->src[p->pos];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r')
            break;
        p->pos++;
    }
}

static ts_json_error emit(parser *p, ts_json_type type, size_t start, size_t end, size_t *index)
{
    if (p->tokens != NULL) {
        if (p->n >= p->cap)
            return TS_JSON_ERR_NOMEM;
        ts_json_token *t = &p->tokens[p->n];
        t->type = type;
        t->start = start;
        t->end = end;
        t->count = 0;
        t->next = p->n + 1;
    }
    *index = p->n;
    p->n++;
    return TS_JSON_OK;
}

static void add_child(parser *p, size_t container)
{
    if (p->tokens != NULL)
        p->tokens[container].count++;
}

static void close_container(parser *p, size_t container)
{
    if (p->tokens != NULL) {
        p->tokens[container].end = p->pos + 1;
        p->tokens[container].next = p->n;
    }
}

/* Length of the well-formed UTF-8 sequence at s[0, n), or 0 (RFC 3629). */
static size_t utf8_sequence_length(const unsigned char *s, size_t n)
{
    unsigned char c = s[0];
    unsigned char lo = 0x80, hi = 0xBF;
    size_t len;

    if (c < 0x80)
        return 1;
    if (c >= 0xC2 && c <= 0xDF) {
        len = 2;
    } else if (c >= 0xE0 && c <= 0xEF) {
        len = 3;
        if (c == 0xE0)
            lo = 0xA0; /* overlong */
        else if (c == 0xED)
            hi = 0x9F; /* surrogates */
    } else if (c >= 0xF0 && c <= 0xF4) {
        len = 4;
        if (c == 0xF0)
            lo = 0x90; /* overlong */
        else if (c == 0xF4)
            hi = 0x8F; /* above U+10FFFF */
    } else {
        return 0;
    }
    if (n < len || s[1] < lo || s[1] > hi)
        return 0;
    for (size_t i = 2; i < len; i++) {
        if ((s[i] & 0xC0) != 0x80)
            return 0;
    }
    return len;
}

/* At an opening quote: scans to just past the closing quote. */
static ts_json_error scan_string(parser *p, size_t *start, size_t *end)
{
    p->pos++;
    *start = p->pos;
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->src[p->pos];
        if (c == '"') {
            *end = p->pos;
            p->pos++;
            return TS_JSON_OK;
        }
        if (c == '\\') {
            if (p->len - p->pos < 2)
                return TS_JSON_ERR_SYNTAX;
            char e = p->src[p->pos + 1];
            if (e == 'u') {
                if (p->len - p->pos < 6)
                    return TS_JSON_ERR_SYNTAX;
                for (size_t i = 2; i < 6; i++) {
                    if (hex_value(p->src[p->pos + i]) < 0)
                        return TS_JSON_ERR_SYNTAX;
                }
                p->pos += 6;
            } else if (e == '"' || e == '\\' || e == '/' || e == 'b' || e == 'f' || e == 'n' ||
                       e == 'r' || e == 't') {
                p->pos += 2;
            } else {
                return TS_JSON_ERR_SYNTAX;
            }
        } else if (c < 0x20) {
            return TS_JSON_ERR_SYNTAX;
        } else {
            size_t n = utf8_sequence_length((const unsigned char *)p->src + p->pos, p->len - p->pos);
            if (n == 0)
                return TS_JSON_ERR_SYNTAX;
            p->pos += n;
        }
    }
    return TS_JSON_ERR_SYNTAX;
}

static ts_json_error scan_number(parser *p)
{
    size_t i = p->pos;

    if (i < p->len && p->src[i] == '-')
        i++;
    if (i >= p->len)
        return TS_JSON_ERR_SYNTAX;
    if (p->src[i] == '0') {
        i++;
    } else if (p->src[i] >= '1' && p->src[i] <= '9') {
        while (i < p->len && is_digit(p->src[i]))
            i++;
    } else {
        return TS_JSON_ERR_SYNTAX;
    }
    if (i < p->len && p->src[i] == '.') {
        i++;
        if (i >= p->len || !is_digit(p->src[i]))
            return TS_JSON_ERR_SYNTAX;
        while (i < p->len && is_digit(p->src[i]))
            i++;
    }
    if (i < p->len && (p->src[i] == 'e' || p->src[i] == 'E')) {
        i++;
        if (i < p->len && (p->src[i] == '+' || p->src[i] == '-'))
            i++;
        if (i >= p->len || !is_digit(p->src[i]))
            return TS_JSON_ERR_SYNTAX;
        while (i < p->len && is_digit(p->src[i]))
            i++;
    }
    p->pos = i;
    return TS_JSON_OK;
}

static ts_json_error scan_literal(parser *p, const char *word)
{
    size_t n = strlen(word);
    if (p->len - p->pos < n || memcmp(p->src + p->pos, word, n) != 0)
        return TS_JSON_ERR_SYNTAX;
    p->pos += n;
    return TS_JSON_OK;
}

/* An object member's key and colon; the value follows. */
static ts_json_error scan_key(parser *p, size_t object)
{
    size_t start, end, index;
    ts_json_error err;

    if (p->pos >= p->len || p->src[p->pos] != '"')
        return TS_JSON_ERR_SYNTAX;
    err = scan_string(p, &start, &end);
    if (err != TS_JSON_OK)
        return err;
    err = emit(p, TS_JSON_STRING, start, end, &index);
    if (err != TS_JSON_OK)
        return err;
    add_child(p, object);
    skip_ws(p);
    if (p->pos >= p->len || p->src[p->pos] != ':')
        return TS_JSON_ERR_SYNTAX;
    p->pos++;
    return TS_JSON_OK;
}

/* A scalar value at p->pos. */
static ts_json_error scan_scalar(parser *p)
{
    size_t start = p->pos, end, index;
    ts_json_type type;
    ts_json_error err;
    char c = p->src[p->pos];

    if (c == '"') {
        err = scan_string(p, &start, &end);
        type = TS_JSON_STRING;
    } else if (c == 't') {
        err = scan_literal(p, "true");
        type = TS_JSON_TRUE;
        end = p->pos;
    } else if (c == 'f') {
        err = scan_literal(p, "false");
        type = TS_JSON_FALSE;
        end = p->pos;
    } else if (c == 'n') {
        err = scan_literal(p, "null");
        type = TS_JSON_NULL;
        end = p->pos;
    } else if (c == '-' || is_digit(c)) {
        err = scan_number(p);
        type = TS_JSON_NUMBER;
        end = p->pos;
    } else {
        return TS_JSON_ERR_SYNTAX;
    }
    if (err != TS_JSON_OK)
        return err;
    return emit(p, type, start, end, &index);
}

ts_json_error ts_json_tokenize(const char *src, size_t len, ts_json_token *tokens, size_t cap,
                               size_t *ntokens)
{
    parser p = {src, len, 0, tokens, cap, 0};
    frame stack[TS_JSON_MAX_DEPTH];
    size_t depth = 0;
    bool want_value = true;
    ts_json_error err;

    *ntokens = 0;
    for (;;) {
        skip_ws(&p);
        if (want_value) {
            if (p.pos >= len)
                return TS_JSON_ERR_SYNTAX;
            char c = src[p.pos];
            if (c == '{' || c == '[') {
                bool is_object = c == '{';
                size_t index;
                if (depth == TS_JSON_MAX_DEPTH)
                    return TS_JSON_ERR_DEPTH;
                err = emit(&p, is_object ? TS_JSON_OBJECT : TS_JSON_ARRAY, p.pos, p.pos, &index);
                if (err != TS_JSON_OK)
                    return err;
                stack[depth].token = index;
                stack[depth].is_object = is_object;
                depth++;
                p.pos++;
                skip_ws(&p);
                if (p.pos < len && src[p.pos] == (is_object ? '}' : ']')) {
                    depth--;
                    close_container(&p, index);
                    p.pos++;
                    want_value = false;
                } else if (is_object) {
                    err = scan_key(&p, index);
                    if (err != TS_JSON_OK)
                        return err;
                } else {
                    add_child(&p, index);
                }
                continue;
            }
            err = scan_scalar(&p);
            if (err != TS_JSON_OK)
                return err;
            want_value = false;
            continue;
        }

        if (depth == 0) {
            if (p.pos != len)
                return TS_JSON_ERR_SYNTAX;
            break;
        }
        if (p.pos >= len)
            return TS_JSON_ERR_SYNTAX;
        frame *top = &stack[depth - 1];
        char c = src[p.pos];
        if (c == ',') {
            p.pos++;
            if (top->is_object) {
                skip_ws(&p);
                err = scan_key(&p, top->token);
                if (err != TS_JSON_OK)
                    return err;
            } else {
                add_child(&p, top->token);
            }
            want_value = true;
        } else if (c == (top->is_object ? '}' : ']')) {
            close_container(&p, top->token);
            depth--;
            p.pos++;
        } else {
            return TS_JSON_ERR_SYNTAX;
        }
    }
    *ntokens = p.n;
    return TS_JSON_OK;
}

ts_json_error ts_json_parse(ts_json_doc *doc, const char *src, size_t len)
{
    size_t n = 0;
    ts_json_error err;
    ts_json_token *tokens;

    memset(doc, 0, sizeof *doc);
    err = ts_json_tokenize(src, len, NULL, 0, &n);
    if (err != TS_JSON_OK)
        return err;
    tokens = calloc(n, sizeof *tokens);
    if (tokens == NULL)
        return TS_JSON_ERR_NOMEM;
    err = ts_json_tokenize(src, len, tokens, n, &n);
    if (err != TS_JSON_OK) {
        free(tokens);
        return err;
    }
    doc->src = src;
    doc->len = len;
    doc->tokens = tokens;
    doc->ntokens = n;
    return TS_JSON_OK;
}

void ts_json_free(ts_json_doc *doc)
{
    free(doc->tokens);
    memset(doc, 0, sizeof *doc);
}

ts_json_type ts_json_type_at(const ts_json_doc *doc, size_t i)
{
    if (i >= doc->ntokens)
        return TS_JSON_NULL;
    return doc->tokens[i].type;
}

size_t ts_json_first(const ts_json_doc *doc, size_t container)
{
    ts_json_type type = ts_json_type_at(doc, container);

    if (container >= doc->ntokens || (type != TS_JSON_ARRAY && type != TS_JSON_OBJECT) ||
        doc->tokens[container].count == 0)
        return TS_JSON_NONE;
    return container + 1;
}

size_t ts_json_skip(const ts_json_doc *doc, size_t i)
{
    if (i >= doc->ntokens)
        return TS_JSON_NONE;
    return doc->tokens[i].next;
}

size_t ts_json_count(const ts_json_doc *doc, size_t i)
{
    ts_json_type type = ts_json_type_at(doc, i);

    if (i >= doc->ntokens || (type != TS_JSON_ARRAY && type != TS_JSON_OBJECT))
        return 0;
    return doc->tokens[i].count;
}

size_t ts_json_object_get(const ts_json_doc *doc, size_t obj, const char *key)
{
    size_t k;

    if (ts_json_type_at(doc, obj) != TS_JSON_OBJECT || obj >= doc->ntokens)
        return TS_JSON_NONE;
    k = obj + 1;
    for (size_t m = 0; m < doc->tokens[obj].count; m++) {
        if (k >= doc->ntokens - 1)
            return TS_JSON_NONE;
        if (ts_json_string_equals(doc, k, key))
            return k + 1;
        k = doc->tokens[k + 1].next;
    }
    return TS_JSON_NONE;
}

bool ts_json_get_bool(const ts_json_doc *doc, size_t i, bool *out)
{
    ts_json_type type = ts_json_type_at(doc, i);

    if (i >= doc->ntokens || (type != TS_JSON_TRUE && type != TS_JSON_FALSE))
        return false;
    *out = type == TS_JSON_TRUE;
    return true;
}

bool ts_json_get_int64(const ts_json_doc *doc, size_t i, int64_t *out)
{
    const ts_json_token *t;
    size_t p, end;
    bool negative = false;
    uint64_t limit, value = 0;

    if (i >= doc->ntokens || doc->tokens[i].type != TS_JSON_NUMBER)
        return false;
    t = &doc->tokens[i];
    p = t->start;
    end = t->end;
    if (end > doc->len || p >= end)
        return false;
    if (doc->src[p] == '-') {
        negative = true;
        p++;
    }
    if (p >= end)
        return false;
    limit = negative ? (uint64_t)INT64_MAX + 1u : (uint64_t)INT64_MAX;
    for (; p < end; p++) {
        char c = doc->src[p];
        if (!is_digit(c))
            return false;
        uint64_t digit = (uint64_t)(c - '0');
        if (value > (limit - digit) / 10u)
            return false;
        value = value * 10u + digit;
    }
    if (!negative)
        *out = (int64_t)value;
    else if (value == (uint64_t)INT64_MAX + 1u)
        *out = INT64_MIN;
    else
        *out = -(int64_t)value;
    return true;
}

static bool parse_hex4(const char *s, uint32_t *out)
{
    uint32_t v = 0;

    for (size_t i = 0; i < 4; i++) {
        int h = hex_value(s[i]);
        if (h < 0)
            return false;
        v = (v << 4) | (uint32_t)h;
    }
    *out = v;
    return true;
}

/*
 * Decodes one code point of string content src[*pos, end) and advances *pos
 * by at least one byte. Input the tokenizer would reject decodes as U+FFFD.
 */
static uint32_t decode_char(const char *src, size_t *pos, size_t end)
{
    const unsigned char *s = (const unsigned char *)src;
    size_t i = *pos;
    size_t n;
    uint32_t u, lo;

    if (s[i] == '\\' && end - i >= 2) {
        *pos = i + 2;
        switch (s[i + 1]) {
        case '"':
            return '"';
        case '\\':
            return '\\';
        case '/':
            return '/';
        case 'b':
            return 0x08;
        case 'f':
            return 0x0C;
        case 'n':
            return 0x0A;
        case 'r':
            return 0x0D;
        case 't':
            return 0x09;
        case 'u':
            if (end - i < 6 || !parse_hex4(src + i + 2, &u))
                break;
            *pos = i + 6;
            if (u >= 0xD800 && u <= 0xDBFF) {
                i = *pos;
                if (end - i >= 6 && s[i] == '\\' && s[i + 1] == 'u' && parse_hex4(src + i + 2, &lo) &&
                    lo >= 0xDC00 && lo <= 0xDFFF) {
                    *pos = i + 6;
                    return 0x10000u + ((u - 0xD800u) << 10) + (lo - 0xDC00u);
                }
                return 0xFFFD;
            }
            if (u >= 0xDC00 && u <= 0xDFFF)
                return 0xFFFD;
            return u;
        default:
            break;
        }
        *pos = i + 1;
        return 0xFFFD;
    }
    n = utf8_sequence_length(s + i, end - i);
    if (n == 0) {
        *pos = i + 1;
        return 0xFFFD;
    }
    *pos = i + n;
    switch (n) {
    case 1:
        return s[i];
    case 2:
        return ((uint32_t)(s[i] & 0x1F) << 6) | (uint32_t)(s[i + 1] & 0x3F);
    case 3:
        return ((uint32_t)(s[i] & 0x0F) << 12) | ((uint32_t)(s[i + 1] & 0x3F) << 6) |
               (uint32_t)(s[i + 2] & 0x3F);
    default:
        return ((uint32_t)(s[i] & 0x07) << 18) | ((uint32_t)(s[i + 1] & 0x3F) << 12) |
               ((uint32_t)(s[i + 2] & 0x3F) << 6) | (uint32_t)(s[i + 3] & 0x3F);
    }
}

/* Encodes a code point below U+110000 as UTF-8; returns the length. */
static size_t utf8_encode(uint32_t cp, unsigned char out[4])
{
    if (cp < 0x80) {
        out[0] = (unsigned char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (unsigned char)(0xC0 | (cp >> 6));
        out[1] = (unsigned char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (unsigned char)(0xE0 | (cp >> 12));
        out[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (unsigned char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (unsigned char)(0xF0 | (cp >> 18));
    out[1] = (unsigned char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (unsigned char)(0x80 | (cp & 0x3F));
    return 4;
}

/* The string token i, if its bounds lie within the source. */
static const ts_json_token *string_token(const ts_json_doc *doc, size_t i)
{
    const ts_json_token *t;

    if (i >= doc->ntokens)
        return NULL;
    t = &doc->tokens[i];
    if (t->type != TS_JSON_STRING || t->start > t->end || t->end > doc->len)
        return NULL;
    return t;
}

char *ts_json_get_string(const ts_json_doc *doc, size_t i)
{
    const ts_json_token *t = string_token(doc, i);
    size_t pos, raw, n = 0;
    char *out;

    if (t == NULL)
        return NULL;
    raw = t->end - t->start;
    /* Each input byte decodes to at most three output bytes. */
    if (raw > (SIZE_MAX - 1) / 3)
        return NULL;
    out = malloc(raw * 3 + 1);
    if (out == NULL)
        return NULL;
    pos = t->start;
    while (pos < t->end) {
        unsigned char buf[4];
        uint32_t cp = decode_char(doc->src, &pos, t->end);
        if (cp == 0) {
            free(out);
            return NULL;
        }
        size_t len = utf8_encode(cp, buf);
        memcpy(out + n, buf, len);
        n += len;
    }
    out[n] = '\0';
    return out;
}

bool ts_json_string_holds_nul(const ts_json_doc *doc, size_t i)
{
    const ts_json_token *t = string_token(doc, i);
    size_t pos;

    if (t == NULL)
        return false;
    /* As ts_json_get_string decodes it; each character moves pos on. */
    for (pos = t->start; pos < t->end;) {
        if (decode_char(doc->src, &pos, t->end) == 0)
            return true;
    }
    return false;
}

bool ts_json_string_equals(const ts_json_doc *doc, size_t i, const char *s)
{
    const ts_json_token *t = string_token(doc, i);
    size_t pos, k = 0, slen;

    if (t == NULL)
        return false;
    slen = strlen(s);
    if (memchr(doc->src + t->start, '\\', t->end - t->start) == NULL)
        return t->end - t->start == slen && memcmp(doc->src + t->start, s, slen) == 0;
    pos = t->start;
    while (pos < t->end) {
        unsigned char buf[4];
        uint32_t cp = decode_char(doc->src, &pos, t->end);
        if (cp == 0)
            return false;
        size_t len = utf8_encode(cp, buf);
        if (slen - k < len || memcmp(s + k, buf, len) != 0)
            return false;
        k += len;
    }
    return k == slen;
}
