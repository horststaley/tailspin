/* Unit tests of the core: run as `unit FIXTURES_DIR`. */
#define _XOPEN_SOURCE 700 /* nftw */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <math.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>

#include "check.h"
#include "core/format.h"
#include "core/http.h"
#include "core/ipnbus.h"
#include "core/derpmap.h"
#include "core/drive.h"
#include "core/fields.h"
#include "core/json.h"
#include "core/localapi.h"
#include "core/mullvad.h"
#include "core/netcheck.h"
#include "core/netrules.h"
#include "core/notices.h"
#include "core/ping.h"
#include "core/pins.h"
#include "core/policy.h"
#include "core/prefix.h"
#include "core/prefs.h"
#include "core/profiles.h"
#include "core/relay.h"
#include "core/serve.h"
#include "core/services.h"
#include "core/sidebar.h"
#include "core/ssh.h"
#include "core/status.h"
#include "core/strbuf.h"
#include "core/stun.h"
#include "core/suggest.h"
#include "core/taildrop.h"
#include "core/tar.h"
#include "core/traffic.h"
#include "core/watch.h"

static const char *fixtures;

static char *read_fixture(const char *name, size_t *len)
{
    char path[1024];
    FILE *f;
    char *data;
    long size;

    snprintf(path, sizeof path, "%s/%s", fixtures, name);
    f = fopen(path, "rb");
    if (f == NULL || fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 ||
        fseek(f, 0, SEEK_SET) != 0) {
        fprintf(stderr, "can't read %s\n", path);
        exit(2);
    }
    data = malloc((size_t)size + 1);
    if (data == NULL || fread(data, 1, (size_t)size, f) != (size_t)size)
        exit(2);
    data[size] = '\0';
    fclose(f);
    *len = (size_t)size;
    return data;
}

/* The status fixture, parsed; one that doesn't parse ends the run. */
static void load_status(ts_status *s)
{
    size_t len;
    char *json = read_fixture("status.json", &len);
    bool ok = ts_status_parse(json, len, s);

    free(json);
    if (!ok) {
        fprintf(stderr, "%s/status.json doesn't parse\n", fixtures);
        exit(1);
    }
}

static ts_json_error tokenize(const char *s, size_t *n)
{
    return ts_json_tokenize(s, strlen(s), NULL, 0, n);
}

static void test_json_valid(void)
{
    static const char *const valid[] = {
        "{}", "[]", "0", "-0", "12", "-1.5e-3", "1E+2", "\"\"", "true", "false", "null",
        " \t\r\n[ 1 , \"two\" , { \"three\" : [ ] } ] \n", "\"\\u00e9\\ud83d\\ude00\"",
        "\"caf\xc3\xa9 \xf0\x9f\x98\x80\"", "{\"a\":{\"b\":{\"c\":[[[]]]}}}",
        /* the lowest and highest character of each UTF-8 range, raw */
        "\"\xc2\x80\"", "\"\xdf\xbf\"", "\"\xe0\xa0\x80\"", "\"\xed\x9f\xbf\"", "\"\xee\x80\x80\"",
        "\"\xef\xbf\xbf\"", "\"\xf0\x90\x80\x80\"", "\"\xf4\x8f\xbf\xbf\"",
    };
    size_t n;

    for (size_t i = 0; i < sizeof valid / sizeof valid[0]; i++) {
        ts_json_error err = tokenize(valid[i], &n);
        if (err != TS_JSON_OK)
            fprintf(stderr, "valid JSON rejected: %s\n", valid[i]);
        CHECK(err == TS_JSON_OK);
    }
}

static void test_json_invalid(void)
{
    static const char *const invalid[] = {
        "", " ", "{", "}", "[1,]", "[,1]", "{\"a\":1,}", "{\"a\" 1}", "{1:2}", "{\"a\"}",
        "01", "1.", ".5", "-", "+1", "1e", "1e+", "--1", "tru", "nul", "falsey", "\"abc",
        "\"\\x\"", "\"\\u12\"", "\"\\u12g4\"", "\"a\x01\"", "\"\xff\"", "\"\xc0\xaf\"",
        "\"\xed\xa0\x80\"", "\"\xf4\x90\x80\x80\"", "\"\xe2\x82\"", "[1] 2", "[1]]", "{}}",
        "[\"a\":1]", "{\"a\":1 \"b\":2}", "\xef\xbb\xbf{}", "NaN", "[1 2]",
        /* overlong three- and four-byte forms, and a bad fourth byte */
        "\"\xe0\x80\xaf\"", "\"\xe0\x9f\xbf\"", "\"\xf0\x80\x80\xaf\"", "\"\xf0\x8f\xbf\xbf\"",
        "\"\xf0\x90\x80\x28\"",
    };
    /* Input that ends inside a multi-byte character, as exact-size copies so
     * that reading past the end would be caught. */
    static const char *const cut_off[] = {"\"\xe2", "\"\xe2\x82", "\"\xf0\x9f\x98"};
    size_t n;

    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; i++) {
        ts_json_error err = tokenize(invalid[i], &n);
        if (err != TS_JSON_ERR_SYNTAX)
            fprintf(stderr, "invalid JSON #%zu accepted or misreported: %s\n", i, invalid[i]);
        CHECK(err == TS_JSON_ERR_SYNTAX);
    }
    for (size_t i = 0; i < sizeof cut_off / sizeof cut_off[0]; i++) {
        size_t len = strlen(cut_off[i]);
        char *copy = malloc(len);
        memcpy(copy, cut_off[i], len);
        CHECK(ts_json_tokenize(copy, len, NULL, 0, &n) == TS_JSON_ERR_SYNTAX);
        free(copy);
    }
    /* A NUL byte inside the input is no whitespace. */
    CHECK(ts_json_tokenize("[1]\0", 4, NULL, 0, &n) == TS_JSON_ERR_SYNTAX);
}

static void test_json_depth(void)
{
    char deep[2 * (TS_JSON_MAX_DEPTH + 1) + 1];
    size_t n;

    memset(deep, '[', TS_JSON_MAX_DEPTH);
    memset(deep + TS_JSON_MAX_DEPTH, ']', TS_JSON_MAX_DEPTH);
    deep[2 * TS_JSON_MAX_DEPTH] = '\0';
    CHECK(tokenize(deep, &n) == TS_JSON_OK);
    CHECK(n == TS_JSON_MAX_DEPTH);

    memset(deep, '[', TS_JSON_MAX_DEPTH + 1);
    memset(deep + TS_JSON_MAX_DEPTH + 1, ']', TS_JSON_MAX_DEPTH + 1);
    deep[2 * (TS_JSON_MAX_DEPTH + 1)] = '\0';
    CHECK(tokenize(deep, &n) == TS_JSON_ERR_DEPTH);
}

static void test_json_tokens(void)
{
    const char *src = "{\"a\":[1,2,{\"b\":null}],\"c\":\"d\"}";
    ts_json_token tokens[10];
    size_t n = 0;

    CHECK(tokenize(src, &n) == TS_JSON_OK);
    CHECK(n == 10);
    CHECK(ts_json_tokenize(src, strlen(src), tokens, 9, &n) == TS_JSON_ERR_NOMEM);
    CHECK(ts_json_tokenize(src, strlen(src), tokens, 10, &n) == TS_JSON_OK);
    CHECK(n == 10);
    CHECK(tokens[0].type == TS_JSON_OBJECT && tokens[0].count == 2 && tokens[0].next == 10);
    CHECK(tokens[0].start == 0 && tokens[0].end == strlen(src));
    CHECK(tokens[1].type == TS_JSON_STRING && tokens[1].start == 2 && tokens[1].end == 3);
    CHECK(tokens[2].type == TS_JSON_ARRAY && tokens[2].count == 3 && tokens[2].next == 8);
    CHECK(tokens[3].type == TS_JSON_NUMBER && tokens[3].next == 4);
    CHECK(tokens[5].type == TS_JSON_OBJECT && tokens[5].count == 1 && tokens[5].next == 8);
    CHECK(tokens[7].type == TS_JSON_NULL);
    CHECK(tokens[9].type == TS_JSON_STRING && tokens[9].next == 10);
}

static void test_json_access(void)
{
    const char *src = "{\"num\":-42,\"big\":9223372036854775807,\"small\":-9223372036854775808,"
                      "\"over\":9223372036854775808,\"under\":-9223372036854775809,"
                      "\"frac\":1.5,\"exp\":1e3,\"yes\":true,\"no\":false,\"nil\":null,"
                      "\"esc\\u0061ped\":1,\"list\":[\"x\",2,\"y\"]}";
    ts_json_doc doc;
    int64_t v = 0;
    bool b = true;
    size_t list, item;

    CHECK(ts_json_parse(&doc, src, strlen(src)) == TS_JSON_OK);
    CHECK(ts_json_get_int64(&doc, ts_json_object_get(&doc, 0, "num"), &v) && v == -42);
    CHECK(ts_json_get_int64(&doc, ts_json_object_get(&doc, 0, "big"), &v) && v == INT64_MAX);
    CHECK(ts_json_get_int64(&doc, ts_json_object_get(&doc, 0, "small"), &v) && v == INT64_MIN);
    CHECK(!ts_json_get_int64(&doc, ts_json_object_get(&doc, 0, "over"), &v));
    CHECK(!ts_json_get_int64(&doc, ts_json_object_get(&doc, 0, "under"), &v));
    CHECK(!ts_json_get_int64(&doc, ts_json_object_get(&doc, 0, "frac"), &v));
    CHECK(!ts_json_get_int64(&doc, ts_json_object_get(&doc, 0, "exp"), &v));
    CHECK(!ts_json_get_int64(&doc, ts_json_object_get(&doc, 0, "yes"), &v));
    CHECK(ts_json_get_bool(&doc, ts_json_object_get(&doc, 0, "yes"), &b) && b);
    CHECK(ts_json_get_bool(&doc, ts_json_object_get(&doc, 0, "no"), &b) && !b);
    CHECK(!ts_json_get_bool(&doc, ts_json_object_get(&doc, 0, "nil"), &b));
    CHECK(ts_json_type_at(&doc, ts_json_object_get(&doc, 0, "nil")) == TS_JSON_NULL);
    CHECK(ts_json_object_get(&doc, 0, "escaped") != TS_JSON_NONE);
    CHECK(ts_json_object_get(&doc, 0, "missing") == TS_JSON_NONE);
    CHECK(ts_json_object_get(&doc, 0, "nu") == TS_JSON_NONE);
    CHECK(ts_json_object_get(&doc, 1, "num") == TS_JSON_NONE);
    CHECK(ts_json_object_get(&doc, TS_JSON_NONE, "num") == TS_JSON_NONE);
    CHECK(!ts_json_get_int64(&doc, TS_JSON_NONE, &v));
    CHECK(ts_json_get_string(&doc, TS_JSON_NONE) == NULL);

    list = ts_json_object_get(&doc, 0, "list");
    CHECK(ts_json_count(&doc, list) == 3);
    item = ts_json_first(&doc, list);
    CHECK(ts_json_string_equals(&doc, item, "x"));
    item = ts_json_skip(&doc, item);
    CHECK(ts_json_get_int64(&doc, item, &v) && v == 2);
    item = ts_json_skip(&doc, item);
    CHECK(ts_json_string_equals(&doc, item, "y"));
    CHECK(ts_json_first(&doc, ts_json_object_get(&doc, 0, "num")) == TS_JSON_NONE);
    ts_json_free(&doc);

    CHECK(ts_json_parse(&doc, "[]", 2) == TS_JSON_OK);
    CHECK(ts_json_first(&doc, 0) == TS_JSON_NONE && ts_json_count(&doc, 0) == 0);
    ts_json_free(&doc);
}

static void check_string(const char *json, const char *expected)
{
    ts_json_doc doc;
    char *s;

    CHECK(ts_json_parse(&doc, json, strlen(json)) == TS_JSON_OK);
    s = ts_json_get_string(&doc, 0);
    /* Memory aside, the copy fails exactly when the string holds U+0000. */
    CHECK(ts_json_string_holds_nul(&doc, 0) == (s == NULL));
    if (expected == NULL)
        CHECK(s == NULL);
    else
        CHECK_STR(s, expected);
    if (expected != NULL)
        CHECK(ts_json_string_equals(&doc, 0, expected));
    free(s);
    ts_json_free(&doc);
}

static void test_json_strings(void)
{
    ts_json_doc doc;

    check_string("\"plain\"", "plain");
    check_string("\"\"", "");
    check_string("\"a\\\"b\\\\c\\/d\\b\\f\\n\\r\\t\"", "a\"b\\c/d\b\f\n\r\t");
    check_string("\"\\u00e9\"", "\xc3\xa9");
    check_string("\"\\u20AC\"", "\xe2\x82\xac");
    check_string("\"\\ud83d\\ude00\"", "\xf0\x9f\x98\x80");
    check_string("\"\\ud83d\"", "\xef\xbf\xbd");
    check_string("\"\\ude00\"", "\xef\xbf\xbd");
    check_string("\"\\ud83dx\"", "\xef\xbf\xbdx");
    check_string("\"\\ud83d\\u0041\"", "\xef\xbf\xbd" "A");
    check_string("\"caf\xc3\xa9\"", "caf\xc3\xa9");
    check_string("\"Alex\xe2\x80\x99s iPhone\"", "Alex\xe2\x80\x99s iPhone");
    check_string("\"\xd0\x96\"", "\xd0\x96");
    check_string("\"\xed\x95\x9c\"", "\xed\x95\x9c");
    check_string("\"\\u0000\"", NULL);
    check_string("\"a\\u0000b\"", NULL);
    check_string("\"\\\\u0000\"", "\\u0000");
    check_string("\"\\\\\\u0000\"", NULL);
    check_string("\"\\ud83d\\u0000\"", NULL);

    CHECK(ts_json_parse(&doc, "\"ab\\u0063\"", 10) == TS_JSON_OK);
    CHECK(ts_json_string_equals(&doc, 0, "abc"));
    CHECK(!ts_json_string_equals(&doc, 0, "ab"));
    CHECK(!ts_json_string_equals(&doc, 0, "abcd"));
    CHECK(!ts_json_string_equals(&doc, 0, "abd"));
    ts_json_free(&doc);
    CHECK(ts_json_parse(&doc, "\"abc\"", 5) == TS_JSON_OK);
    CHECK(!ts_json_string_equals(&doc, 0, "ab"));
    CHECK(!ts_json_string_equals(&doc, 0, "abcd"));
    ts_json_free(&doc);
    CHECK(ts_json_parse(&doc, "1", 1) == TS_JSON_OK);
    CHECK(!ts_json_string_equals(&doc, 0, "1"));
    CHECK(ts_json_get_string(&doc, 0) == NULL);
    CHECK(!ts_json_string_holds_nul(&doc, 0));
    ts_json_free(&doc);
}

/* UTF-8 for a code point up to U+1FFFFF, written apart from the code under test. */
static size_t utf8_of(uint32_t cp, unsigned char out[4])
{
    if (cp < 0x80) {
        out[0] = (unsigned char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (unsigned char)(0xC0 | cp >> 6);
        out[1] = (unsigned char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (unsigned char)(0xE0 | cp >> 12);
        out[1] = (unsigned char)(0x80 | (cp >> 6 & 0x3F));
        out[2] = (unsigned char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (unsigned char)(0xF0 | cp >> 18);
    out[1] = (unsigned char)(0x80 | (cp >> 12 & 0x3F));
    out[2] = (unsigned char)(0x80 | (cp >> 6 & 0x3F));
    out[3] = (unsigned char)(0x80 | (cp & 0x3F));
    return 4;
}

/* Tokenizes the bytes as the content of a JSON string: -1 if refused, 0 if
 * accepted and decoded back to the same bytes, 1 if decoded differently. */
static int raw_string(const unsigned char *bytes, size_t n)
{
    char buf[8];
    ts_json_token token;
    ts_json_doc doc;
    size_t count;
    char *s;
    int result;

    buf[0] = '"';
    memcpy(buf + 1, bytes, n);
    buf[n + 1] = '"';
    if (ts_json_tokenize(buf, n + 2, &token, 1, &count) != TS_JSON_OK)
        return -1;
    doc.src = buf;
    doc.len = n + 2;
    doc.tokens = &token;
    doc.ntokens = 1;
    s = ts_json_get_string(&doc, 0);
    result = s != NULL && strlen(s) == n && memcmp(s, bytes, n) == 0 &&
                     ts_json_string_equals(&doc, 0, s)
                 ? 0
                 : 1;
    free(s);
    return result;
}

/* Every scalar value a JSON string may hold raw, and every class of bad UTF-8. */
static void test_utf8_exhaustive(void)
{
    unsigned char b[4];
    size_t wrong = 0, accepted = 0;

    for (uint32_t cp = 0x20; cp <= 0x10FFFF; cp++) {
        if (cp == '"' || cp == '\\' || (cp >= 0xD800 && cp <= 0xDFFF))
            continue;
        if (raw_string(b, utf8_of(cp, b)) != 0)
            wrong++;
    }
    CHECK(wrong == 0);

    for (uint32_t cp = 0xD800; cp <= 0xDFFF; cp++) /* surrogates */
        accepted += raw_string(b, utf8_of(cp, b)) != -1;
    for (uint32_t cp = 0x110000; cp <= 0x1FFFFF; cp++) /* past U+10FFFF */
        accepted += raw_string(b, utf8_of(cp, b)) != -1;
    for (uint32_t cp = 0; cp < 0x80; cp++) { /* overlong two-byte forms */
        b[0] = (unsigned char)(0xC0 | cp >> 6);
        b[1] = (unsigned char)(0x80 | (cp & 0x3F));
        accepted += raw_string(b, 2) != -1;
    }
    for (uint32_t cp = 0; cp < 0x800; cp++) { /* overlong three-byte forms */
        b[0] = 0xE0;
        b[1] = (unsigned char)(0x80 | cp >> 6);
        b[2] = (unsigned char)(0x80 | (cp & 0x3F));
        accepted += raw_string(b, 3) != -1;
    }
    for (uint32_t cp = 0; cp < 0x10000; cp++) { /* overlong four-byte forms */
        b[0] = 0xF0;
        b[1] = (unsigned char)(0x80 | cp >> 12);
        b[2] = (unsigned char)(0x80 | (cp >> 6 & 0x3F));
        b[3] = (unsigned char)(0x80 | (cp & 0x3F));
        accepted += raw_string(b, 4) != -1;
    }
    for (unsigned c = 0x80; c <= 0xBF; c++) { /* a continuation byte alone */
        b[0] = (unsigned char)c;
        accepted += raw_string(b, 1) != -1;
    }
    for (unsigned c = 0xF8; c <= 0xFF; c++) { /* bytes that never start a character */
        b[0] = (unsigned char)c;
        b[1] = b[2] = b[3] = 0x80;
        accepted += raw_string(b, 4) != -1;
    }
    for (unsigned c = 0xE0; c <= 0xF4; c++) { /* a bad third or fourth byte */
        static const unsigned char bad[] = {'A', 0xC3, 0xFF};
        size_t len = c < 0xF0 ? 3 : 4;
        for (size_t pos = 2; pos < len; pos++) {
            for (size_t k = 0; k < sizeof bad; k++) {
                b[0] = (unsigned char)c;
                b[1] = c == 0xE0 ? 0xA0 : c == 0xF0 ? 0x90 : 0x80;
                b[2] = b[3] = 0x80;
                b[pos] = bad[k];
                accepted += raw_string(b, len) != -1;
            }
        }
    }
    for (unsigned c = 0xC2; c <= 0xF4; c++) { /* a lead byte, then no continuation */
        b[0] = (unsigned char)c;
        b[1] = 'A';
        b[2] = b[3] = 0x80;
        accepted += raw_string(b, c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4) != -1;
    }
    CHECK(accepted == 0);
}

static void test_strbuf(void)
{
    ts_strbuf b;
    char *s;
    size_t len = 99;

    ts_strbuf_init(&b);
    s = ts_strbuf_finish(&b, &len);
    CHECK_STR(s, "");
    CHECK(len == 0);
    free(s);

    ts_strbuf_init(&b);
    ts_strbuf_append_json_string(&b, "q\"b\\n\n\x01\x7f\xc3\xa9");
    s = ts_strbuf_finish(&b, NULL);
    CHECK_STR(s, "\"q\\\"b\\\\n\\u000a\\u0001\\u007f\xc3\xa9\"");
    free(s);

    ts_strbuf_init(&b);
    for (int i = 0; i < 1000; i++)
        ts_strbuf_append_str(&b, "0123456789");
    s = ts_strbuf_finish(&b, &len);
    CHECK(s != NULL && len == 10000 && strlen(s) == 10000);
    free(s);
}

static void test_http_build(void)
{
    size_t len = 0;
    char *req;

    req = ts_http_build_request("GET", "/localapi/v0/status", NULL, 0, &len);
    CHECK_STR(req, "GET /localapi/v0/status HTTP/1.1\r\n"
                   "Host: local-tailscaled.sock\r\n"
                   "User-Agent: tailspin\r\n"
                   "Connection: close\r\n"
                   "\r\n");
    CHECK(req != NULL && len == strlen(req));
    free(req);

    req = ts_http_build_request("PATCH", "/localapi/v0/prefs", "{\"a\":1}", 7, &len);
    CHECK_STR(req, "PATCH /localapi/v0/prefs HTTP/1.1\r\n"
                   "Host: local-tailscaled.sock\r\n"
                   "User-Agent: tailspin\r\n"
                   "Connection: close\r\n"
                   "Content-Type: application/json\r\n"
                   "Content-Length: 7\r\n"
                   "\r\n"
                   "{\"a\":1}");
    free(req);

    req = ts_http_build_request("POST", "/localapi/v0/login-interactive", NULL, 0, &len);
    CHECK(req != NULL && strstr(req, "\r\nContent-Length: 0\r\n") != NULL);
    CHECK(req != NULL && strstr(req, "Content-Type") == NULL);
    free(req);

    CHECK(ts_http_build_request("GE T", "/", NULL, 0, &len) == NULL);
    CHECK(ts_http_build_request("", "/", NULL, 0, &len) == NULL);
    CHECK(ts_http_build_request("GET", "status", NULL, 0, &len) == NULL);
    CHECK(ts_http_build_request("GET", "/a b", NULL, 0, &len) == NULL);
    CHECK(ts_http_build_request("GET", "/a\r\nX: y", NULL, 0, &len) == NULL);
    CHECK(ts_http_build_request("GET", "/caf\xc3\xa9", NULL, 0, &len) == NULL);
    CHECK(ts_http_build_request("GET", "", NULL, 0, &len) == NULL);
}

/* Parses a copy of raw; on success returns the body (malloc'd). */
static ts_http_error parse(const char *raw, int *status, char **body)
{
    size_t len = strlen(raw);
    char *buf = malloc(len + 1);
    ts_http_response resp;
    ts_http_error err;

    memcpy(buf, raw, len + 1);
    err = ts_http_parse_response(buf, len, &resp);
    *body = NULL;
    if (err == TS_HTTP_OK) {
        *status = resp.status;
        *body = malloc(resp.body_len + 1);
        memcpy(*body, buf + resp.body_off, resp.body_len);
        (*body)[resp.body_len] = '\0';
    }
    free(buf);
    return err;
}

#define CHECK_PARSE(raw, want_status, want_body)                                               \
    do {                                                                                       \
        int status_ = 0;                                                                       \
        char *body_ = NULL;                                                                    \
        CHECK(parse((raw), &status_, &body_) == TS_HTTP_OK);                                   \
        CHECK(status_ == (want_status));                                                       \
        CHECK_STR(body_, (want_body));                                                         \
        free(body_);                                                                           \
    } while (0)

#define CHECK_PARSE_FAILS(raw, want_error)                                                     \
    do {                                                                                       \
        int status_ = 0;                                                                       \
        char *body_ = NULL;                                                                    \
        CHECK(parse((raw), &status_, &body_) == (want_error));                                 \
        free(body_);                                                                           \
    } while (0)

static void test_http_parse(void)
{
    CHECK_PARSE("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello", 200, "hello");
    CHECK_PARSE("HTTP/1.1 200 OK\r\ncontent-length:5\r\n\r\nhello, extra", 200, "hello");
    CHECK_PARSE("HTTP/1.0 404 Not Found\r\nCONTENT-LENGTH:  3 \r\n\r\nno\n", 404, "no\n");
    CHECK_PARSE("HTTP/1.1 200\r\n\r\nuntil the end", 200, "until the end");
    CHECK_PARSE("HTTP/1.1 200 \r\nX-Empty:\r\n\r\n", 200, "");
    CHECK_PARSE("HTTP/1.1 204 No Content\r\nContent-Length: 10\r\n\r\n", 204, "");
    CHECK_PARSE("HTTP/1.1 200 OK\r\nContent-Length: 2\r\nContent-Length: 2\r\n\r\nok", 200, "ok");
    CHECK_PARSE("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                "5\r\nhello\r\n7;name=value\r\n, world\r\nA\r\n0123456789\r\n0\r\n\r\n",
                200, "hello, world0123456789");
    CHECK_PARSE("HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip, Chunked\r\nContent-Length: 1\r\n\r\n"
                "3\r\nabc\r\n0\r\nTrailer: yes\r\n\r\n",
                200, "abc");
    CHECK_PARSE("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", 200, "");
    CHECK_PARSE("HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\n\r\nraw", 200, "raw");
    CHECK_PARSE("HTTP/1.1 500 Internal Server Error\r\nContent-Length: 4\r\n\r\nboom", 500, "boom");

    CHECK_PARSE_FAILS("", TS_HTTP_ERR_TRUNCATED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK", TS_HTTP_ERR_TRUNCATED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n", TS_HTTP_ERR_TRUNCATED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhell", TS_HTTP_ERR_TRUNCATED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhel",
                      TS_HTTP_ERR_TRUNCATED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n",
                      TS_HTTP_ERR_TRUNCATED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n",
                      TS_HTTP_ERR_TRUNCATED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5",
                      TS_HTTP_ERR_TRUNCATED);
    CHECK_PARSE_FAILS("this is not HTTP\r\n\r\n", TS_HTTP_ERR_MALFORMED);
    CHECK_PARSE_FAILS("HTTP/2 200 OK\r\n\r\n", TS_HTTP_ERR_MALFORMED);
    CHECK_PARSE_FAILS("HTTP/1.1 20 OK\r\n\r\n", TS_HTTP_ERR_MALFORMED);
    CHECK_PARSE_FAILS("HTTP/1.1 600 OK\r\n\r\n", TS_HTTP_ERR_MALFORMED);
    CHECK_PARSE_FAILS("HTTP/1.1 200OK\r\n\r\n", TS_HTTP_ERR_MALFORMED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\nNo colon here\r\n\r\n", TS_HTTP_ERR_MALFORMED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\n: no name\r\n\r\n", TS_HTTP_ERR_MALFORMED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\nX: a\r\n folded\r\n\r\n", TS_HTTP_ERR_MALFORMED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\nab",
                      TS_HTTP_ERR_MALFORMED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\n", TS_HTTP_ERR_MALFORMED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\nContent-Length: 99999999999999999999999\r\n\r\n",
                      TS_HTTP_ERR_MALFORMED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n",
                      TS_HTTP_ERR_MALFORMED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                      "fffffffffffffffffff\r\n",
                      TS_HTTP_ERR_MALFORMED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabcX\r\n0\r\n\r\n",
                      TS_HTTP_ERR_MALFORMED);
    CHECK_PARSE_FAILS("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3x\r\nabc\r\n0\r\n\r\n",
                      TS_HTTP_ERR_MALFORMED);
}

static void test_addr(void)
{
    ts_localapi_addr a;
    char text[200];
    char long_path[120];

    CHECK(ts_localapi_addr_parse(NULL, &a) && a.kind == TS_ADDR_UNIX);
    CHECK_STR(a.path, TS_LOCALAPI_DEFAULT_SOCKET);
    CHECK(ts_localapi_addr_parse("", &a) && a.kind == TS_ADDR_UNIX);
    CHECK_STR(a.path, TS_LOCALAPI_DEFAULT_SOCKET);
    CHECK(ts_localapi_addr_parse("/run/tailscale/tailscaled.sock", &a) && a.kind == TS_ADDR_UNIX);
    CHECK_STR(a.path, "/run/tailscale/tailscaled.sock");
    CHECK(ts_localapi_addr_parse("unix:relative.sock", &a) && a.kind == TS_ADDR_UNIX);
    CHECK_STR(a.path, "relative.sock");
    CHECK(!ts_localapi_addr_parse("unix:", &a));

    CHECK(ts_localapi_addr_parse("tcp:127.0.0.1:41112", &a) && a.kind == TS_ADDR_TCP);
    CHECK_STR(a.host, "127.0.0.1");
    CHECK_STR(a.port, "41112");
    ts_localapi_addr_format(&a, text, sizeof text);
    CHECK_STR(text, "127.0.0.1:41112");
    CHECK(ts_localapi_addr_parse("tcp:[::1]:8080", &a) && a.kind == TS_ADDR_TCP);
    CHECK_STR(a.host, "::1");
    ts_localapi_addr_format(&a, text, sizeof text);
    CHECK_STR(text, "[::1]:8080");
    CHECK(ts_localapi_addr_parse("tcp:127.0.0.1:65535", &a));
    CHECK(!ts_localapi_addr_parse("tcp:127.0.0.1:65536", &a));
    CHECK(!ts_localapi_addr_parse("tcp:127.0.0.1:0", &a));
    CHECK(!ts_localapi_addr_parse("tcp:127.0.0.1:", &a));
    CHECK(!ts_localapi_addr_parse("tcp:127.0.0.1:12a", &a));
    CHECK(!ts_localapi_addr_parse("tcp:127.0.0.1:+80", &a));
    CHECK(!ts_localapi_addr_parse("tcp:127.0.0.1", &a));
    CHECK(!ts_localapi_addr_parse("tcp:localhost:80", &a));
    CHECK(!ts_localapi_addr_parse("tcp:::1:80", &a));
    CHECK(!ts_localapi_addr_parse("tcp:[127.0.0.1]:80", &a));
    CHECK(!ts_localapi_addr_parse("tcp:[::1]80", &a));
    CHECK(!ts_localapi_addr_parse("http://127.0.0.1/", &a));
    CHECK(!ts_localapi_addr_parse("relative.sock", &a));

    memset(long_path, 'a', sizeof long_path);
    long_path[0] = '/';
    long_path[107] = '\0';
    CHECK(ts_localapi_addr_parse(long_path, &a));
    long_path[107] = 'a';
    long_path[108] = '\0';
    CHECK(!ts_localapi_addr_parse(long_path, &a));
    ts_localapi_addr_parse("/var/run/x.sock", &a);
    ts_localapi_addr_format(&a, text, sizeof text);
    CHECK_STR(text, "/var/run/x.sock");
}

static void test_describe_failure(void)
{
    ts_localapi_addr a;
    ts_localapi_response r;
    char text[512];
    char body[128];

    ts_localapi_addr_parse("/var/run/tailscale/tailscaled.sock", &a);
    memset(&r, 0, sizeof r);
    r.error = TS_LOCALAPI_ERR_SOCKET;
    r.sys_errno = ENOENT;
    ts_localapi_describe_failure(&a, &r, text, sizeof text);
    CHECK_STR(text, "There is no tailscaled socket at /var/run/tailscale/tailscaled.sock. "
                    "Is tailscaled running?");
    r.sys_errno = ECONNREFUSED;
    ts_localapi_describe_failure(&a, &r, text, sizeof text);
    CHECK(strstr(text, "Nothing is listening at /var/run/tailscale/tailscaled.sock") != NULL);
    r.sys_errno = EACCES;
    ts_localapi_describe_failure(&a, &r, text, sizeof text);
    CHECK(strstr(text, "Can't connect to tailscaled at /var/run/tailscale/tailscaled.sock: ") ==
          text);
    r.error = TS_LOCALAPI_ERR_TIMEOUT;
    ts_localapi_describe_failure(&a, &r, text, sizeof text);
    CHECK(strstr(text, "didn't answer in time") != NULL);

    r.error = TS_LOCALAPI_OK;
    r.status = 403;
    strcpy(body, "prefs write access denied\n");
    r.body = body;
    r.body_len = strlen(body);
    ts_localapi_describe_failure(&a, &r, text, sizeof text);
    CHECK_STR(text, "tailscaled answered with status 403: prefs write access denied");

    r.status = 500;
    strcpy(body, "{\"error\":\"something broke\"}");
    r.body_len = strlen(body);
    ts_localapi_describe_failure(&a, &r, text, sizeof text);
    CHECK_STR(text, "tailscaled answered with status 500: something broke");

    r.status = 400;
    strcpy(body, "{\"Error\":\"Cannot advertise an exit node and use an exit node at the same time.\"}");
    r.body_len = strlen(body);
    ts_localapi_describe_failure(&a, &r, text, sizeof text);
    CHECK_STR(text, "tailscaled answered with status 400: Cannot advertise an exit node and use an "
                    "exit node at the same time.");
    r.status = 500;

    strcpy(body, "  bad\x01\xc3\xa9 byte\nsecond line");
    r.body_len = strlen(body);
    ts_localapi_describe_failure(&a, &r, text, sizeof text);
    CHECK_STR(text, "tailscaled answered with status 500: bad??? byte");

    r.body = NULL;
    r.body_len = 0;
    r.status = 502;
    ts_localapi_describe_failure(&a, &r, text, sizeof text);
    CHECK_STR(text, "tailscaled answered with status 502.");

    ts_localapi_describe_failure(&a, &r, text, 8);
    CHECK(strlen(text) == 7);

    /* A socket's path may hold any bytes; the text is valid UTF-8 all the same. */
    CHECK(ts_localapi_addr_parse("/run/\xff\xc3\xa9\xe2\x82.sock", &a));
    r.error = TS_LOCALAPI_ERR_SOCKET;
    r.sys_errno = ENOENT;
    ts_localapi_describe_failure(&a, &r, text, sizeof text);
    CHECK_STR(text, "There is no tailscaled socket at /run/?\xc3\xa9??.sock. "
                    "Is tailscaled running?");
}

static void check_time(const char *s, ts_time want)
{
    ts_time t = 12345;
    bool ok = ts_time_parse_rfc3339(s, &t);

    if (!ok || t != want)
        fprintf(stderr, "parsing %s gave %d, %lld\n", s, ok, (long long)t);
    CHECK(ok && t == want);
}

static void test_time(void)
{
    ts_time t;
    static const char *const invalid[] = {
        "", "2024-01-01", "2024-01-01T00:00:00", "2024-01-01 00:00:00Z",
        "2024-1-01T00:00:00Z", "2023-02-29T00:00:00Z", "1900-02-29T00:00:00Z",
        "2024-13-01T00:00:00Z", "2024-00-01T00:00:00Z", "2024-04-31T00:00:00Z",
        "2024-01-00T00:00:00Z", "2024-01-01T24:00:00Z", "2024-01-01T00:60:00Z",
        "2024-01-01T00:00:61Z", "2024-01-01T00:00:00.Z", "2024-01-01T00:00:00+0100",
        "2024-01-01T00:00:00+24:00", "2024-01-01T00:00:00Z ", "2024-01-01T00:00:00ZZ",
        "x024-01-01T00:00:00Z", "2024-01-01T00:00:00+01:6x",
    };

    check_time("1970-01-01T00:00:00Z", 0);
    check_time("1969-12-31T23:59:59Z", -1);
    check_time("2000-03-01T00:00:00Z", 951868800);
    check_time("2024-02-29T12:34:56.789Z", 1709210096);
    check_time("2024-02-29t12:34:56z", 1709210096);
    check_time("2022-02-03T04:05:06+02:00", 1643853906);
    check_time("2024-01-01T00:30:00-01:30", 1704074400);
    check_time("2025-03-04T05:06:07.123456789Z", 1741064767);
    check_time("1600-02-29T00:00:00Z", -11670998400);
    check_time("9999-12-31T23:59:60Z", 253402300799);
    check_time("0001-01-01T00:00:00Z", TS_TIME_NONE);
    check_time("0001-01-01T00:00:00+01:00", TS_TIME_NONE);
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; i++) {
        bool ok = ts_time_parse_rfc3339(invalid[i], &t);
        if (ok)
            fprintf(stderr, "accepted invalid time: \"%s\"\n", invalid[i]);
        CHECK(!ok);
    }
}

static void check_bytes(int64_t n, const char *want)
{
    char text[32];

    ts_format_bytes(n, text, sizeof text);
    CHECK_STR(text, want);
}

static void check_ago(ts_time then, ts_time now, const char *want)
{
    char text[64];

    ts_format_ago(then, now, text, sizeof text);
    CHECK_STR(text, want);
}

static void check_rate(double rate, const char *want)
{
    char text[32];

    ts_format_rate(rate, text, sizeof text);
    CHECK_STR(text, want);
}

/* What ts_format_trim leaves of cut, a text as snprintf may have cut it short, in a buffer it fills. */
static void check_trim(const char *cut, const char *want)
{
    char buf[16];
    size_t size = strlen(cut) + 1;

    memcpy(buf, cut, size);
    ts_format_trim(buf, size);
    CHECK_STR(buf, want);
}

static void test_format(void)
{
    char untouched[] = "\xc3";

    /* A character the cut split goes; one whole stays, of one byte to four. */
    check_trim("", "");
    check_trim("abc", "abc");
    check_trim("a\xc3\xa9", "a\xc3\xa9");
    check_trim("a\xc3", "a");
    check_trim("\xe2\x82\xac", "\xe2\x82\xac");
    check_trim("x\xe2\x82", "x");
    check_trim("x\xe2", "x");
    check_trim("\xf0\x9f\x98\x80", "\xf0\x9f\x98\x80");
    check_trim("\xf0\x9f\x98", "");
    check_trim("\xe2\x82\xac\xf0\x9f", "\xe2\x82\xac");
    /* Other bytes that aren't UTF-8 stay as they are. */
    check_trim("a\x80\x80\x80\x80", "a\x80\x80\x80\x80");
    /* Nothing written, nothing read. */
    ts_format_trim(untouched, 0);
    CHECK_STR(untouched, "\xc3");

    check_bytes(-5, "0 B");
    check_bytes(0, "0 B");
    check_bytes(18, "18 B"); /* a received file's, in its notification as on this device's page */
    check_bytes(999, "999 B");
    check_bytes(1000, "1.0 kB");
    check_bytes(1049, "1.0 kB");
    check_bytes(1050, "1.1 kB");
    check_bytes(1500, "1.5 kB");
    check_bytes(999949, "999.9 kB");
    check_bytes(999950, "1.0 MB");
    check_bytes(123456789, "123.5 MB");
    check_bytes(5000000000LL, "5.0 GB");
    check_bytes(INT64_MAX, "9.2 EB");

    check_rate(0, "0 B/s");
    check_rate(0.49, "0 B/s");
    check_rate(0.5, "1 B/s");
    check_rate(-3, "0 B/s");
    check_rate(NAN, "0 B/s");
    check_rate(999.4, "999 B/s");
    check_rate(1500, "1.5 kB/s");
    check_rate(2.5e6, "2.5 MB/s");
    check_rate(1e300, "9.2 EB/s");

    check_ago(TS_TIME_NONE, 1000, "Never");
    check_ago(1000, 1000, "Just now");
    check_ago(2000, 1000, "Just now");
    check_ago(1000, 1059, "Just now");
    check_ago(1000, 1060, "1 minute ago");
    check_ago(1000, 1119, "1 minute ago");
    check_ago(1000, 1120, "2 minutes ago");
    check_ago(0, 3599, "59 minutes ago");
    check_ago(0, 3600, "1 hour ago");
    check_ago(0, 86399, "23 hours ago");
    check_ago(0, 86400, "1 day ago");
    check_ago(0, 3 * 86400 + 5, "3 days ago");
    check_ago(INT64_MIN + 1, INT64_MAX, "106751991167300 days ago");
}

static const ts_peer *peer(const ts_status *s, const char *id)
{
    const ts_peer *p = ts_status_find_peer(s, id);

    if (p == NULL) {
        fprintf(stderr, "no peer %s in the fixture\n", id);
        exit(1);
    }
    return p;
}

static void test_status_fixture(void)
{
    ts_status s;
    const ts_peer *p;

    load_status(&s);
    CHECK(s.backend_state == TS_BACKEND_RUNNING);
    CHECK_STR(s.backend_state_text, "Running");
    CHECK_STR(s.version, "1.90.6-tdeadbeef-gcafef00d");
    CHECK_STR(s.auth_url, "");
    CHECK_STR(s.tailnet, "example-tailnet.ts.net");
    CHECK_STR(s.magic_dns_suffix, "example-tailnet.ts.net");
    CHECK(s.magic_dns);
    CHECK(s.n_health == 0 && s.health == NULL);
    CHECK(s.have_self);
    CHECK_STR(s.self.id, "nSelf1CNTRL");
    CHECK_STR(s.self.name, "workstation");
    CHECK_STR(s.self.dns_name, "workstation.example-tailnet.ts.net");
    CHECK_STR(s.self.owner, "alex@example.com");
    CHECK_STR(s.self.owner_name, "Alex Example");
    CHECK(!s.self.tagged);
    CHECK(s.self.n_ips == 2);
    if (s.self.n_ips == 2) {
        CHECK_STR(s.self.ips[0], "100.100.1.1");
        CHECK_STR(s.self.ips[1], "fd7a:115c:a1e0::1");
    }
    CHECK(s.self.created == 1741064767);
    CHECK(s.self.last_seen == TS_TIME_NONE);
    CHECK(s.n_peers == 6);

    p = peer(&s, "nLaptop2CNTRL");
    CHECK_STR(p->name, "laptop");
    CHECK_STR(p->owner, "alex@example.com");
    CHECK_STR(p->owner_name, "Alex Example");
    CHECK(p->user_id == 1001 && !p->tagged);
    CHECK_STR(p->host_name, "Laptop");
    CHECK_STR(p->os, "macOS");
    CHECK_STR(p->cur_addr, "198.51.100.7:41641");
    CHECK(p->rx_bytes == 123456789 && p->tx_bytes == 9876543);
    CHECK(p->online && p->active && !p->exit_node && !p->exit_node_option);
    CHECK(p->created == 1731417255 && p->last_handshake == 1794736680);
    CHECK(p->n_routes == 0 && p->routes == NULL);

    p = peer(&s, "nExit3CNTRL");
    CHECK(p->exit_node && p->exit_node_option && p->online);
    CHECK_STR(p->relay, "ams");

    p = peer(&s, "nBackup4CNTRL");
    CHECK(!p->online && p->exit_node_option && !p->exit_node);
    CHECK(p->last_seen == 1794477600);
    CHECK(p->n_ips == 1);

    p = peer(&s, "nRouter5CNTRL");
    CHECK_STR(p->owner, "tagged-devices");
    CHECK_STR(p->owner_name, "Tagged Devices");
    CHECK(p->tagged);
    /* Its subnets, then the addresses of the services it hosts, which the control server routes
     * to it as it does subnets. */
    CHECK(p->n_routes == 8);
    if (p->n_routes == 8) {
        CHECK_STR(p->routes[0], "192.168.1.0/24");
        CHECK_STR(p->routes[1], "10.20.0.0/16");
        CHECK(!ts_route_is_tailscale_address(p->routes[0]) &&
              !ts_route_is_tailscale_address(p->routes[1]));
        for (size_t i = 2; i < 8; i++)
            CHECK(ts_route_is_tailscale_address(p->routes[i]));
    }
    CHECK(p->created == 1643853906);

    p = peer(&s, "nCafe7CNTRL");
    CHECK_STR(p->name, "Caf\xc3\xa9\xe2\x80\x99s <b>&amp; \"quoted\" \xe4\xb8\xad \xf0\x9f\x98\x80");
    CHECK_STR(p->dns_name, "");
    /* Its user isn't in the status's User map. */
    CHECK_STR(p->owner, "");
    CHECK_STR(p->owner_name, "");
    CHECK(p->user_id == 1003 && !p->tagged);

    CHECK(ts_status_find_peer(&s, "nSharee8CNTRL") == NULL);
    CHECK(ts_status_find_peer(&s, "nMullvad9CNTRL") == NULL);
    CHECK(ts_status_find_peer(&s, "nSelf1CNTRL") == NULL);
    CHECK(ts_status_find_peer(&s, "") == NULL);
    CHECK(ts_status_find_peer(&s, NULL) == NULL);
    ts_status_clear(&s);
    CHECK(s.peers == NULL && s.n_peers == 0 && s.version == NULL);
}

/* A list showing each node once shows a stable ID listed twice once: the first peer's; a Mullvad
 * node's unless a peer that isn't Mullvad's has its ID; and the Mullvad node in use, which peers
 * lists too, once. */
static void test_status_lists_first(void)
{
    ts_peer peers[] = {
        {.id = "n1", .name = "A", .dns_name = "a.example.ts.net", .exit_node_option = true},
        {.id = "n1", .name = "B", .dns_name = "b.example.ts.net", .exit_node_option = true},
        {.id = "m1", .name = "se-sto", .dns_name = "se-sto.mullvad.ts.net", .exit_node = true,
         .exit_node_option = true},
        {.id = "n2", .name = "C", .dns_name = "c.example.ts.net", .exit_node_option = true},
    };
    ts_peer mullvad[] = {
        {.id = "m1", .name = "se-sto", .dns_name = "se-sto.mullvad.ts.net", .exit_node = true,
         .exit_node_option = true},
        {.id = "m2", .name = "de-ber", .dns_name = "de-ber.mullvad.ts.net", .exit_node_option = true},
        {.id = "m2", .name = "de-fra", .dns_name = "de-fra.mullvad.ts.net", .exit_node_option = true},
        {.id = "n2", .name = "us-nyc", .dns_name = "us-nyc.mullvad.ts.net", .exit_node_option = true},
    };
    ts_status s = {.peers = peers, .n_peers = 4, .mullvad = mullvad, .n_mullvad = 4};

    CHECK(ts_status_lists_first(&s, &peers[0]) && !ts_status_lists_first(&s, &peers[1]));
    CHECK(ts_status_lists_first(&s, &peers[3]));
    /* The Mullvad node in use: first among the peers, as ts_status_find_peer gives it. */
    CHECK(ts_status_lists_first(&s, &peers[2]));
    /* The Mullvad node in use: in the Mullvad list, where it's listed first. */
    CHECK(ts_status_lists_first(&s, &mullvad[0]));
    CHECK(ts_status_lists_first(&s, &mullvad[1]) && !ts_status_lists_first(&s, &mullvad[2]));
    /* An ID both a peer and a Mullvad node have is the peer's. */
    CHECK(!ts_status_lists_first(&s, &mullvad[3]));

    /* The Mullvad node in use with an ID another Mullvad node listed before it has too: the one in
     * use, in both lists, as ts_status_find_peer gives it, and not the other. */
    {
        ts_peer in_use = {.id = "m1", .name = "de-ber", .dns_name = "de-ber.mullvad.ts.net",
                          .exit_node = true, .exit_node_option = true};
        ts_peer nodes[] = {
            {.id = "m1", .name = "se-sto", .dns_name = "se-sto.mullvad.ts.net",
             .exit_node_option = true},
            in_use,
        };
        ts_status t = {.peers = &in_use, .n_peers = 1, .mullvad = nodes, .n_mullvad = 2};

        CHECK(ts_status_lists_first(&t, &in_use));
        CHECK(!ts_status_lists_first(&t, &nodes[0]) && ts_status_lists_first(&t, &nodes[1]));
    }
}

static void check_connection(const ts_peer *p, const char *want)
{
    char text[160];

    ts_peer_describe_connection(p, text, sizeof text);
    CHECK_STR(text, want);
}

static void test_connection(void)
{
    ts_status s;
    ts_peer p;

    load_status(&s);
    check_connection(peer(&s, "nLaptop2CNTRL"), "Direct, 198.51.100.7:41641");
    check_connection(peer(&s, "nRouter5CNTRL"), "Through peer relay 203.0.113.9:7777:vni:3");
    check_connection(peer(&s, "nExit3CNTRL"), "Relayed through DERP ams");
    check_connection(peer(&s, "nPhone6CNTRL"), "Idle");
    CHECK_STR(peer(&s, "nRouter5CNTRL")->peer_relay, "203.0.113.9:7777:vni:3");
    CHECK_STR(peer(&s, "nLaptop2CNTRL")->peer_relay, "");

    memset(&p, 0, sizeof p);
    p.cur_addr = "";
    p.peer_relay = "";
    p.relay = "";
    p.active = true;
    check_connection(&p, "Active");
    p.online = false;
    p.relay = "fra";
    check_connection(&p, "Relayed through DERP fra");
    p.active = false;
    check_connection(&p, "Idle");
    ts_status_clear(&s);
}

static void test_route_approval(void)
{
    const char *allowed_only = "{\"Self\":{\"ID\":\"n1\",\"AllowedIPs\":[\"100.64.0.1/32\","
                               "\"10.1.0.0/16\"]}}";
    ts_status s;

    load_status(&s);
    CHECK(ts_peer_route_approved(peer(&s, "nRouter5CNTRL"), "192.168.1.0/24"));
    CHECK(ts_peer_route_approved(peer(&s, "nRouter5CNTRL"), "10.20.0.0/16"));
    CHECK(!ts_peer_route_approved(peer(&s, "nRouter5CNTRL"), "10.20.0.0/24"));
    CHECK(!ts_peer_route_approved(&s.self, "192.168.50.0/24"));
    CHECK(s.self.n_allowed_ips == 2);
    ts_status_clear(&s);

    CHECK(ts_status_parse(allowed_only, strlen(allowed_only), &s));
    CHECK(s.have_self && s.self.n_routes == 0);
    CHECK(ts_peer_route_approved(&s.self, "10.1.0.0/16"));
    CHECK(!ts_peer_route_approved(&s.self, "10.2.0.0/16"));
    ts_status_clear(&s);
}

static void test_status_variants(void)
{
    const char *mullvad = "{\"Peer\":{"
                          "\"a\":{\"ID\":\"m1\",\"DNSName\":\"se-sto-wg-001.mullvad.ts.net.\","
                          "\"ExitNodeOption\":true,\"Location\":{\"Country\":\"Sweden\","
                          "\"CountryCode\":\"SE\",\"City\":\"Stockholm\",\"CityCode\":\"STO\","
                          "\"Latitude\":59.3,\"Priority\":100}},"
                          "\"b\":{\"ID\":\"m2\",\"DNSName\":\"de-fra-wg-002.mullvad.ts.net.\","
                          "\"ExitNodeOption\":true,\"ExitNode\":true,"
                          "\"Location\":{\"City\":\"Frankfurt\"}},"
                          "\"c\":{\"ID\":\"m3\",\"DNSName\":\"mine.example-tailnet.ts.net.\","
                          "\"ExitNodeOption\":true},"
                          "\"d\":{\"ID\":\"m4\",\"DNSName\":\"us-nyc-wg-301.mullvad.ts.net.\"},"
                          "\"e\":{\"ID\":\"\",\"DNSName\":\"jp-tyo-wg-001.mullvad.ts.net.\","
                          "\"ExitNodeOption\":true}}}";
    ts_status s;
    const char *login = "{\"BackendState\":\"NeedsLogin\",\"AuthURL\":\"https://login.example.invalid/a/1\","
                        "\"Self\":null,\"Peer\":null,\"User\":null,\"CurrentTailnet\":null,"
                        "\"Health\":[\"not logged in\",7,\"\\u0000x\",\"second\"]}";
    const char *odd = "{\"BackendState\":\"Running\",\"Self\":{\"ID\":\"n1\"},"
                      "\"Peer\":{\"a\":1,\"b\":{\"ID\":\"n2\",\"HostName\":\"bee\",\"DNSName\":\"\"},"
                      "\"c\":{}},\"User\":{\"0\":{\"LoginName\":\"zero@example.com\"}}}";

    CHECK(ts_status_parse(mullvad, strlen(mullvad), &s));
    CHECK(s.n_peers == 3);
    CHECK(ts_status_find_peer(&s, "m1") == NULL);
    CHECK(ts_status_find_peer(&s, "m2") != NULL && ts_status_find_peer(&s, "m2")->exit_node);
    CHECK(ts_status_find_peer(&s, "m3") != NULL);
    /* Not offering to be an exit node, it isn't one of Mullvad's. */
    CHECK(ts_status_find_peer(&s, "m4") != NULL && !ts_peer_is_mullvad(ts_status_find_peer(&s, "m4")));
    /* Mullvad's, idle or in use, in the order tailscaled lists them; without an ID, not at all. */
    CHECK(s.n_mullvad == 2);
    if (s.n_mullvad == 2) {
        const ts_location *loc = &s.mullvad[0].location;

        CHECK_STR(s.mullvad[0].id, "m1");
        CHECK(!s.mullvad[0].exit_node && ts_peer_is_mullvad(&s.mullvad[0]));
        CHECK_STR(loc->country, "Sweden");
        CHECK_STR(loc->country_code, "SE");
        CHECK_STR(loc->city, "Stockholm");
        CHECK_STR(loc->city_code, "STO");
        CHECK(loc->priority == 100);
        CHECK_STR(s.mullvad[1].id, "m2");
        CHECK(s.mullvad[1].exit_node && s.mullvad[1].location.priority == 0);
        CHECK_STR(s.mullvad[1].location.city, "Frankfurt");
        CHECK_STR(s.mullvad[1].location.country, "");
        CHECK(s.mullvad[1].id != ts_status_find_peer(&s, "m2")->id); /* a copy of its own */
    }
    CHECK_STR(ts_status_find_peer(&s, "m3")->location.country, "");
    CHECK_STR(ts_status_find_peer(&s, "m3")->location.city_code, "");
    ts_status_clear(&s);
    CHECK(s.mullvad == NULL && s.n_mullvad == 0);

    CHECK(ts_status_parse("{}", 2, &s));
    CHECK(s.backend_state == TS_BACKEND_UNKNOWN && !s.have_self && s.n_peers == 0);
    CHECK_STR(s.backend_state_text, "");
    CHECK_STR(s.version, "");
    CHECK_STR(s.tailnet, "");
    ts_status_clear(&s);

    CHECK(ts_status_parse(login, strlen(login), &s));
    CHECK(s.backend_state == TS_BACKEND_NEEDS_LOGIN);
    CHECK_STR(s.auth_url, "https://login.example.invalid/a/1");
    CHECK(!s.have_self && s.n_peers == 0);
    CHECK(s.n_health == 2);
    if (s.n_health == 2) {
        CHECK_STR(s.health[0], "not logged in");
        CHECK_STR(s.health[1], "second");
    }
    ts_status_clear(&s);

    CHECK(ts_status_parse(odd, strlen(odd), &s));
    CHECK(s.have_self);
    CHECK_STR(s.self.name, "n1");
    CHECK_STR(s.self.owner, "zero@example.com");
    CHECK(s.n_peers == 1); /* "c" has no stable ID */
    if (s.n_peers == 1) {
        CHECK_STR(s.peers[0].name, "bee");
        CHECK(s.peers[0].created == TS_TIME_NONE);
    }
    ts_status_clear(&s);

    CHECK(!ts_status_parse("[]", 2, &s));
    CHECK(!ts_status_parse("{", 1, &s));
    CHECK(!ts_status_parse("", 0, &s));
    CHECK(s.version == NULL && s.peers == NULL);

    CHECK(ts_backend_state_from_string("Running") == TS_BACKEND_RUNNING);
    CHECK(ts_backend_state_from_string("Stopped") == TS_BACKEND_STOPPED);
    CHECK(ts_backend_state_from_string("Starting") == TS_BACKEND_STARTING);
    CHECK(ts_backend_state_from_string("NeedsLogin") == TS_BACKEND_NEEDS_LOGIN);
    CHECK(ts_backend_state_from_string("NeedsMachineAuth") == TS_BACKEND_NEEDS_MACHINE_AUTH);
    CHECK(ts_backend_state_from_string("NoState") == TS_BACKEND_NO_STATE);
    CHECK(ts_backend_state_from_string("running") == TS_BACKEND_UNKNOWN);
    CHECK(ts_backend_state_from_string("") == TS_BACKEND_UNKNOWN);
}

/* Each node's owner by login and display name, as the User map has them for its UserID, "" where it
 * has neither; and whether it's tagged: by its Tags, any of them, or by its owner being the control
 * server's tagged-devices user, by that very name. */
static void test_status_owners(void)
{
    const char *json =
        "{\"Self\":{\"ID\":\"n1\",\"UserID\":5,\"Tags\":[\"tag:server\"]},\"Peer\":{"
        "\"a\":{\"ID\":\"a\",\"UserID\":1},"
        "\"b\":{\"ID\":\"b\",\"UserID\":2},"
        "\"c\":{\"ID\":\"c\",\"UserID\":3,\"Tags\":[]},"
        "\"d\":{\"ID\":\"d\",\"UserID\":4,\"Tags\":\"tag:web\"},"
        "\"e\":{\"ID\":\"e\",\"UserID\":1,\"Tags\":[7]},"
        "\"f\":{\"ID\":\"f\",\"UserID\":6},"
        "\"g\":{\"ID\":\"g\",\"UserID\":7,\"Tags\":null},"
        "\"h\":{\"ID\":\"h\"},"
        "\"i\":{\"ID\":\"i\",\"UserID\":99999999999999999,"
        "\"DNSName\":\"se-sto-wg-001.mullvad.ts.net.\",\"ExitNodeOption\":true}},"
        "\"User\":{"
        "\"1\":{\"ID\":1,\"LoginName\":\"sam@example.com\",\"DisplayName\":\"Sam Rivera\"},"
        "\"2\":{\"ID\":2,\"LoginName\":\"tagged-devices\",\"DisplayName\":\"Tagged Devices\"},"
        "\"3\":{\"ID\":3,\"LoginName\":\"Tagged-Devices\",\"DisplayName\":7},"
        "\"4\":{\"ID\":4,\"LoginName\":\"jo@example.com\",\"DisplayName\":\"Jo\\u0000\"},"
        "\"5\":{\"ID\":5,\"LoginName\":\"admin@example.com\",\"DisplayName\":\"\"},"
        "\"7\":{\"ID\":7,\"DisplayName\":\"No Login\"},"
        "\"99999999999999999\":{\"LoginName\":\"m@example.com\",\"DisplayName\":\"M\"}}}";
    static const struct {
        const char *id, *owner, *owner_name;
        bool tagged;
    } want[] = {
        {"a", "sam@example.com", "Sam Rivera", false},
        {"b", "tagged-devices", "Tagged Devices", true},
        {"c", "Tagged-Devices", "", false},  /* no tag, and not the tagged-devices user */
        {"d", "jo@example.com", "", false},  /* Tags isn't a list; U+0000 in the name */
        {"e", "sam@example.com", "Sam Rivera", true}, /* tagged, but owned by a person */
        {"f", "", "", false},                /* a user the map doesn't have */
        {"g", "", "No Login", false},
        {"h", "", "", false},                /* no UserID */
    };
    ts_status s;

    CHECK(ts_status_parse(json, strlen(json), &s));
    CHECK(s.have_self && s.self.tagged && s.self.user_id == 5);
    CHECK_STR(s.self.owner, "admin@example.com");
    CHECK_STR(s.self.owner_name, "");
    CHECK(s.n_peers == 8);
    for (size_t i = 0; i < sizeof want / sizeof want[0]; i++) {
        const ts_peer *p = ts_status_find_peer(&s, want[i].id);

        CHECK(p != NULL);
        if (p == NULL)
            continue;
        CHECK_STR(p->owner, want[i].owner);
        CHECK_STR(p->owner_name, want[i].owner_name);
        CHECK(p->tagged == want[i].tagged);
    }
    /* One of Mullvad's exit nodes, listed apart, by a user ID past 32 bits. */
    CHECK(s.n_mullvad == 1);
    if (s.n_mullvad == 1) {
        CHECK_STR(s.mullvad[0].owner, "m@example.com");
        CHECK_STR(s.mullvad[0].owner_name, "M");
        CHECK(!s.mullvad[0].tagged);
    }
    ts_status_clear(&s);
    CHECK(s.peers == NULL && s.self.owner_name == NULL);
}

/* The About window's line for tailscaled: its version and state as it names them, what it leaves
 * out said so, a state Tailspin doesn't know by tailscaled's name, said so, and, unread, why. */
static void test_status_debug_line(void)
{
    const char *unknown = "{\"BackendState\":\"InUseOtherUser\",\"Version\":\"1.86.2\"}";
    ts_status s;
    char *line;

    memset(&s, 0, sizeof s);
    s.backend_state = TS_BACKEND_RUNNING;
    s.version = "1.104.7-t1234";
    s.backend_state_text = "Running";
    line = ts_status_debug_line(&s, NULL);
    CHECK_STR(line, "tailscaled 1.104.7-t1234, Running\n");
    free(line);
    /* With a status, the error of a read before it is past. */
    line = ts_status_debug_line(&s, "Permission denied.");
    CHECK_STR(line, "tailscaled 1.104.7-t1234, Running\n");
    free(line);
    s.version = "";
    line = ts_status_debug_line(&s, NULL);
    CHECK_STR(line, "tailscaled (no version given), Running\n");
    free(line);
    /* Each state Tailspin knows, by tailscaled's name for it, with nothing said after it. */
    {
        static char *const known[] = {"NoState", "NeedsLogin", "NeedsMachineAuth",
                                      "Stopped", "Starting",   "Running"};

        s.version = "1.104.7";
        for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) {
            char want[64];

            s.backend_state = ts_backend_state_from_string(known[i]);
            s.backend_state_text = known[i];
            snprintf(want, sizeof want, "tailscaled 1.104.7, %s\n", known[i]);
            line = ts_status_debug_line(&s, NULL);
            CHECK(s.backend_state != TS_BACKEND_UNKNOWN);
            CHECK_STR(line, want);
            free(line);
        }
    }
    s.backend_state = TS_BACKEND_UNKNOWN;
    s.backend_state_text = "";
    line = ts_status_debug_line(&s, NULL);
    CHECK_STR(line, "tailscaled 1.104.7, (no state given)\n");
    free(line);
    line = ts_status_debug_line(NULL, "There is no tailscaled socket at /run/x.sock.");
    CHECK_STR(line,
              "tailscaled: couldn't be read: There is no tailscaled socket at /run/x.sock.\n");
    free(line);
    line = ts_status_debug_line(NULL, NULL);
    CHECK_STR(line, "tailscaled: not read yet\n");
    free(line);

    /* A state Tailspin doesn't know keeps the name tailscaled gives it. */
    CHECK(ts_status_parse(unknown, strlen(unknown), &s));
    CHECK(s.backend_state == TS_BACKEND_UNKNOWN);
    CHECK_STR(s.backend_state_text, "InUseOtherUser");
    line = ts_status_debug_line(&s, NULL);
    CHECK_STR(line, "tailscaled 1.86.2, InUseOtherUser (a state Tailspin doesn't know)\n");
    free(line);
    ts_status_clear(&s);
}

/* What notifications tell of between two reads: connection changes Tailspin didn't make, a login
 * held needed again, and files received; nothing between two accounts. */
static void test_notices(void)
{
    ts_waiting_file one[] = {{"a.txt", 10}};
    ts_waiting_file two[] = {{"a.txt", 10}, {"b.pdf", 2048}, {"c.zip", 7}};
    ts_status bs, as;
    ts_prefs bp, ap;
    ts_reading before, after;
    ts_notices n;

    memset(&bs, 0, sizeof bs);
    memset(&as, 0, sizeof as);
    memset(&bp, 0, sizeof bp);
    memset(&ap, 0, sizeof ap);
    before = (ts_reading){"a1b2", &bs, &bp, true, one, 1};
    after = (ts_reading){"a1b2", &as, &ap, true, one, 1};

    /* Disconnected and connected, by someone else, Tailspin's own aside. */
    bs.backend_state = TS_BACKEND_RUNNING;
    bp.want_running = true;
    as.backend_state = TS_BACKEND_STOPPED;
    ts_notices_find(&before, &after, false, &n);
    CHECK(n.disconnected && !n.connected && !n.login_needed && n.n_received == 0);
    ts_notices_find(&before, &after, true, &n);
    CHECK(!n.disconnected && !n.connected);
    ts_notices_find(&after, &before, false, &n);
    CHECK(n.connected && !n.disconnected);
    /* Starting counts as connected; nothing changed, nothing to say. */
    as.backend_state = TS_BACKEND_STARTING;
    ap.want_running = true;
    ts_notices_find(&before, &after, false, &n);
    CHECK(!n.connected && !n.disconnected && !n.login_needed);
    /* Connected by another app, read while still starting. */
    bs.backend_state = TS_BACKEND_STOPPED;
    bp.want_running = false;
    ts_notices_find(&before, &after, false, &n);
    CHECK(n.connected && !n.disconnected);
    bs.backend_state = TS_BACKEND_RUNNING;
    bp.want_running = true;
    /* Not while tailscaled holds no login in either read, as a login or logout changes it. */
    as.backend_state = TS_BACKEND_NEEDS_LOGIN;
    ap.want_running = false;
    ts_notices_find(&before, &after, false, &n);
    CHECK(!n.connected && !n.disconnected);
    bs.backend_state = TS_BACKEND_NO_STATE;
    as.backend_state = TS_BACKEND_RUNNING;
    bp.want_running = false;
    ap.want_running = true;
    ts_notices_find(&before, &after, false, &n);
    CHECK(!n.connected && !n.disconnected);
    /* But NoState with a login held, as a connect through tailscaled's Start shows till its first
     * network map comes, counts: from Stopped, and then nothing more as it runs. */
    bp.node_id = "nSelf1CNTRL";
    ap.node_id = "nSelf1CNTRL";
    bs.backend_state = TS_BACKEND_STOPPED;
    as.backend_state = TS_BACKEND_NO_STATE;
    ts_notices_find(&before, &after, false, &n);
    CHECK(n.connected && !n.disconnected);
    bs.backend_state = TS_BACKEND_NO_STATE;
    bp.want_running = true;
    as.backend_state = TS_BACKEND_RUNNING;
    ts_notices_find(&before, &after, false, &n);
    CHECK(!n.connected && !n.disconnected);

    /* A login needed again: waiting for one in after, holding one in before, from any state. */
    bs.backend_state = TS_BACKEND_RUNNING;
    as.backend_state = TS_BACKEND_NEEDS_LOGIN;
    ap.want_running = true;
    bp.want_running = true;
    ts_notices_find(&before, &after, false, &n);
    CHECK(n.login_needed && !n.connected && !n.disconnected);
    /* Whoever made it show, as a connect from Tailspin may, for a key that expired while stopped. */
    ts_notices_find(&before, &after, true, &n);
    CHECK(n.login_needed);
    bs.backend_state = TS_BACKEND_NO_STATE;
    ts_notices_find(&before, &after, false, &n);
    CHECK(n.login_needed);
    /* Not for a logout that can't reach the control server, the prefs logged out, the account the
     * same: from NoState, or after a restart. */
    ap.logged_out = true;
    ts_notices_find(&before, &after, false, &n);
    CHECK(!n.login_needed);
    bp.logged_out = true;
    ts_notices_find(&before, &after, false, &n);
    CHECK(!n.login_needed);
    ap.logged_out = false;
    ts_notices_find(&before, &after, false, &n);
    CHECK(!n.login_needed);
    bp.logged_out = false;
    /* Not when it held none, or waited for one already. */
    bp.node_id = NULL;
    ts_notices_find(&before, &after, false, &n);
    CHECK(!n.login_needed);
    bs.backend_state = TS_BACKEND_NEEDS_LOGIN;
    bp.node_id = "nSelf1CNTRL";
    ts_notices_find(&before, &after, false, &n);
    CHECK(!n.login_needed);
    bs.backend_state = TS_BACKEND_STOPPED;
    as.backend_state = TS_BACKEND_STOPPED;
    ap.want_running = false;
    bp.want_running = false;
    ts_notices_find(&before, &after, false, &n);
    CHECK(!n.login_needed && !n.connected && !n.disconnected);

    /* Files received: those after lists and before didn't, Tailspin's changes or not. */
    after.files = two;
    after.n_files = 3;
    ts_notices_find(&before, &after, true, &n);
    CHECK(n.n_received == 2);
    ts_notices_find(&after, &before, false, &n);
    CHECK(n.n_received == 0);
    /* Only while both read them. */
    before.have_files = false;
    ts_notices_find(&before, &after, false, &n);
    CHECK(n.n_received == 0);
    before.have_files = true;
    after.have_files = false;
    ts_notices_find(&before, &after, false, &n);
    CHECK(n.n_received == 0);
    after.have_files = true;

    /* What the notification of them tells of: those received, in after's order... */
    {
        const char *told[] = {"c.zip", "a.txt", "gone.txt", "c.zip"};
        ts_waiting_file three[] = {{"c.zip", 7}, {"d.png", 5}, {"b.pdf", 2048}};
        ts_reading later = {"a1b2", &as, &ap, true, three, 3};
        size_t out[3];

        CHECK(ts_notices_told(NULL, 0, &before, &after, out) == 2 && out[0] == 1 && out[1] == 2);
        /* ...after those it told of till then that still wait, each once, in its order. */
        CHECK(ts_notices_told(told, 4, &after, &later, out) == 2 && out[0] == 0 && out[1] == 1);
        CHECK(ts_notices_told(told, 4, &before, &later, out) == 3 && out[0] == 0 && out[1] == 1 &&
              out[2] == 2);
        /* None without after's files; only those told of without before's. */
        later.have_files = false;
        CHECK(ts_notices_told(told, 4, &before, &later, out) == 0);
        later.have_files = true;
        before.have_files = false;
        CHECK(ts_notices_told(told, 4, &before, &later, out) == 1 && out[0] == 0);
        before.have_files = true;
    }

    /* Not while a logout leaves the prefs logged out, the account the same a moment. */
    as.backend_state = TS_BACKEND_STOPPED;
    ap.want_running = false;
    ap.logged_out = true;
    bs.backend_state = TS_BACKEND_RUNNING;
    bp.want_running = true;
    after.files = one;
    after.n_files = 1;
    ts_notices_find(&before, &after, false, &n);
    CHECK(!n.disconnected && !n.connected);
    ap.logged_out = false;
    ts_notices_find(&before, &after, false, &n);
    CHECK(n.disconnected);
    bp.logged_out = true;
    ts_notices_find(&after, &before, false, &n);
    CHECK(!n.connected);
    bp.logged_out = false;

    /* The account: the profile's while listed, else the node's, else none. */
    CHECK(strcmp(ts_notices_account("a1b2", &bp), "a1b2") == 0);
    CHECK(strcmp(ts_notices_account(NULL, &bp), "nSelf1CNTRL") == 0);
    bp.node_id = NULL;
    CHECK(strcmp(ts_notices_account(NULL, &bp), "") == 0);
    bp.node_id = "nSelf1CNTRL";

    /* Nothing between two accounts, as a switch from anywhere changes all of it. */
    after.account = "c3d4";
    bs.backend_state = TS_BACKEND_RUNNING;
    bp.want_running = true;
    ts_notices_find(&before, &after, false, &n);
    CHECK(!n.disconnected && !n.connected && !n.login_needed && n.n_received == 0);
    /* Nor the files the other account's folder holds, nor its login needed. */
    after.files = two;
    after.n_files = 3;
    ts_notices_find(&before, &after, false, &n);
    CHECK(n.n_received == 0);
    as.backend_state = TS_BACKEND_NEEDS_LOGIN;
    ts_notices_find(&before, &after, false, &n);
    CHECK(!n.login_needed);
}

static void test_logged_in(void)
{
    static const ts_backend_state states[] = {
        TS_BACKEND_UNKNOWN, TS_BACKEND_NO_STATE, TS_BACKEND_NEEDS_LOGIN,
        TS_BACKEND_NEEDS_MACHINE_AUTH, TS_BACKEND_STOPPED, TS_BACKEND_STARTING,
        TS_BACKEND_RUNNING,
    };
    ts_prefs p;

    memset(&p, 0, sizeof p);
    p.node_id = "";
    CHECK(ts_logged_in(TS_BACKEND_RUNNING, &p));
    CHECK(ts_logged_in(TS_BACKEND_STARTING, &p));
    CHECK(ts_logged_in(TS_BACKEND_STOPPED, &p));
    CHECK(ts_logged_in(TS_BACKEND_NEEDS_MACHINE_AUTH, &p));
    CHECK(!ts_logged_in(TS_BACKEND_NEEDS_LOGIN, &p));
    CHECK(!ts_logged_in(TS_BACKEND_NO_STATE, &p));
    CHECK(!ts_logged_in(TS_BACKEND_UNKNOWN, &p));
    /* A login the prefs keep counts in every state, NeedsLogin too. */
    p.node_id = "nSelf1CNTRL";
    for (size_t i = 0; i < sizeof states / sizeof states[0]; i++)
        CHECK(ts_logged_in(states[i], &p));
    p.node_id = NULL;
    CHECK(!ts_logged_in(TS_BACKEND_NEEDS_LOGIN, &p));

    /* Logged out: waiting for a login without one, as an expired key's login isn't. */
    CHECK(ts_logged_out(TS_BACKEND_NEEDS_LOGIN, &p));
    p.node_id = "";
    CHECK(ts_logged_out(TS_BACKEND_NEEDS_LOGIN, &p));
    for (size_t i = 0; i < sizeof states / sizeof states[0]; i++) {
        if (states[i] != TS_BACKEND_NEEDS_LOGIN)
            CHECK(!ts_logged_out(states[i], &p));
    }
    p.node_id = "nSelf1CNTRL";
    CHECK(!ts_logged_out(TS_BACKEND_NEEDS_LOGIN, &p));

    /* A login the prefs hold: its node's ID, not an empty one, nor none. */
    CHECK(ts_prefs_hold_login(&p));
    p.node_id = "";
    CHECK(!ts_prefs_hold_login(&p));
    p.node_id = NULL;
    CHECK(!ts_prefs_hold_login(&p));

    p.node_id = "nSelf1CNTRL";
    CHECK(ts_can_log_out(TS_BACKEND_RUNNING, &p));
    CHECK(ts_can_log_out(TS_BACKEND_STOPPED, &p));
    p.logged_out = true; /* a logout under way, or one that failed */
    CHECK(!ts_can_log_out(TS_BACKEND_STOPPED, &p));
    CHECK(!ts_can_log_out(TS_BACKEND_RUNNING, &p));
    /* restarted since, or a logout begun without a network map: they look alike */
    CHECK(!ts_can_log_out(TS_BACKEND_NEEDS_LOGIN, &p));
    p.logged_out = false;
    CHECK(ts_can_log_out(TS_BACKEND_NO_STATE, &p)); /* not yet in touch with the control server */
    p.node_id = ""; /* never logged in */
    CHECK(!ts_can_log_out(TS_BACKEND_NO_STATE, &p));
    CHECK(!ts_can_log_out(TS_BACKEND_NEEDS_LOGIN, &p));
}

static void check_switch_path(const char *id, const char *want)
{
    char *path = ts_profile_switch_path(id);

    CHECK_STR(path, want);
    free(path);
}

static void test_profiles(void)
{
    size_t len, n;
    char *json = read_fixture("profiles.json", &len);
    const char *text;
    ts_profile *profiles;
    ts_profile p;

    CHECK(ts_profiles_parse(json, len, &profiles, &n));
    CHECK(n == 2);
    if (n == 2) {
        CHECK_STR(profiles[0].id, "a1b2");
        CHECK_STR(profiles[0].name, "alex@example.com");
        CHECK_STR(profiles[0].tailnet, "Example Tailnet");
        CHECK_STR(profiles[1].id, "c3d4");
        CHECK_STR(profiles[1].name, "alex_w@work.example");
        CHECK_STR(profiles[1].tailnet, "work.example"); /* no display name: the domain */
    }
    ts_profiles_free(profiles, n);
    free(json);

    text = "[]";
    CHECK(ts_profiles_parse(text, strlen(text), &profiles, &n) && profiles == NULL && n == 0);
    text = "null";
    CHECK(ts_profiles_parse(text, strlen(text), &profiles, &n) && profiles == NULL && n == 0);
    /* Elements that aren't objects, and profiles without an ID, are left out. */
    text = "[1, \"x\", null, {\"Name\": \"no-id@example.com\"}, {\"ID\": \"e5\"}, []]";
    CHECK(ts_profiles_parse(text, strlen(text), &profiles, &n) && n == 1);
    if (n == 1) {
        CHECK_STR(profiles[0].id, "e5");
        CHECK_STR(profiles[0].name, "");
        CHECK_STR(profiles[0].tailnet, "");
    }
    ts_profiles_free(profiles, n);
    text = "{\"ID\": \"a1b2\"}";
    CHECK(!ts_profiles_parse(text, strlen(text), &profiles, &n) && profiles == NULL && n == 0);
    text = "[{\"ID\": \"a1b2\"";
    CHECK(!ts_profiles_parse(text, strlen(text), &profiles, &n) && profiles == NULL && n == 0);

    text = "{\"ID\": \"a1b2\", \"Name\": \"alex@example.com\", \"NetworkProfile\": "
           "{\"DomainName\": \"example.com\", \"DisplayName\": \"Example Tailnet\"}}";
    CHECK(ts_profile_parse(text, strlen(text), &p));
    CHECK_STR(p.id, "a1b2");
    CHECK_STR(p.name, "alex@example.com");
    CHECK_STR(p.tailnet, "Example Tailnet");
    ts_profile_clear(&p);
    /* The new profile tailscaled keeps until a login finishes, as it encodes it. */
    text = "{\"ID\": \"\", \"Name\": \"\", \"NetworkProfile\": {\"MagicDNSName\": \"\", "
           "\"DomainName\": \"\", \"DisplayName\": \"\"}, \"Key\": \"\", \"UserProfile\": "
           "{\"ID\": 0, \"LoginName\": \"\", \"DisplayName\": \"\", \"ProfilePicURL\": \"\"}, "
           "\"NodeID\": \"\", \"LocalUserID\": \"\", \"ControlURL\": \"\"}";
    CHECK(ts_profile_parse(text, strlen(text), &p));
    CHECK_STR(p.id, "");
    CHECK_STR(p.tailnet, "");
    ts_profile_clear(&p);
    text = "null";
    CHECK(ts_profile_parse(text, strlen(text), &p));
    CHECK_STR(p.id, "");
    ts_profile_clear(&p);
    text = "{\"ID\": 7, \"NetworkProfile\": null}"; /* fields of other types read as missing */
    CHECK(ts_profile_parse(text, strlen(text), &p));
    CHECK_STR(p.id, "");
    CHECK_STR(p.tailnet, "");
    ts_profile_clear(&p);
    text = "[]";
    CHECK(!ts_profile_parse(text, strlen(text), &p) && p.id == NULL);
    text = "{\"ID\": ";
    CHECK(!ts_profile_parse(text, strlen(text), &p) && p.id == NULL);

    check_switch_path("a1b2", "/localapi/v0/profiles/a1b2");
    check_switch_path("A-z_9", "/localapi/v0/profiles/A%2Dz%5F9");
    check_switch_path("a/b c", "/localapi/v0/profiles/a%2Fb%20c");
    check_switch_path("..", "/localapi/v0/profiles/%2E%2E");
    check_switch_path("caf\xc3\xa9", "/localapi/v0/profiles/caf%C3%A9");
    check_switch_path("", "/localapi/v0/profiles/");
}

static void check_valid_json(const char *s)
{
    size_t n;

    CHECK(s != NULL && ts_json_tokenize(s, strlen(s), NULL, 0, &n) == TS_JSON_OK);
}

static void check_edit(char *body, const char *want)
{
    CHECK_STR(body, want);
    check_valid_json(body);
    free(body);
}

static void test_prefs(void)
{
    size_t len;
    char *json = read_fixture("prefs.json", &len);
    const char *text;
    ts_prefs p;
    char *routes[3];

    CHECK(ts_prefs_parse(json, len, &p));
    CHECK(p.want_running && !p.route_all && p.corp_dns && !p.exit_node_allow_lan_access);
    CHECK(!p.logged_out);
    CHECK_STR(p.exit_node_id, "nExit3CNTRL");
    CHECK_STR(p.exit_node_ip, "");
    CHECK_STR(p.exit_node_prior, "");
    CHECK(ts_prefs_uses_exit_node(&p) && ts_prefs_can_toggle_exit_node(&p));
    CHECK_STR(p.operator_user, "alex");
    CHECK_STR(p.control_url, "https://controlplane.tailscale.com");
    CHECK_STR(ts_prefs_admin_console_url(&p), "https://login.tailscale.com/admin/machines");
    CHECK_STR(p.node_id, "nSelf1CNTRL");
    CHECK(p.n_advertise_routes == 1);
    if (p.n_advertise_routes == 1)
        CHECK_STR(p.advertise_routes[0], "192.168.50.0/24");
    CHECK(!ts_prefs_advertises_exit_node(&p));

    check_edit(ts_prefs_edit_advertise_exit_node(&p, true),
               "{\"AdvertiseRoutes\":[\"192.168.50.0/24\",\"0.0.0.0/0\",\"::/0\"],"
               "\"AdvertiseRoutesSet\":true}");
    check_edit(ts_prefs_edit_advertise_exit_node(&p, false),
               "{\"AdvertiseRoutes\":[\"192.168.50.0/24\"],\"AdvertiseRoutesSet\":true}");
    ts_prefs_clear(&p);
    free(json);

    routes[0] = "0.0.0.0/0";
    routes[1] = "10.0.0.0/8";
    routes[2] = "::/0";
    memset(&p, 0, sizeof p);
    p.advertise_routes = routes;
    p.n_advertise_routes = 3;
    CHECK(ts_prefs_advertises_exit_node(&p));
    check_edit(ts_prefs_edit_advertise_exit_node(&p, false),
               "{\"AdvertiseRoutes\":[\"10.0.0.0/8\"],\"AdvertiseRoutesSet\":true}");
    check_edit(ts_prefs_edit_advertise_exit_node(&p, true),
               "{\"AdvertiseRoutes\":[\"10.0.0.0/8\",\"0.0.0.0/0\",\"::/0\"],"
               "\"AdvertiseRoutesSet\":true}");
    p.n_advertise_routes = 2;
    CHECK(!ts_prefs_advertises_exit_node(&p));
    p.n_advertise_routes = 0;
    check_edit(ts_prefs_edit_advertise_exit_node(&p, false),
               "{\"AdvertiseRoutes\":[],\"AdvertiseRoutesSet\":true}");
    check_edit(ts_prefs_edit_advertise_exit_node(&p, true),
               "{\"AdvertiseRoutes\":[\"0.0.0.0/0\",\"::/0\"],\"AdvertiseRoutesSet\":true}");
    CHECK(ts_route_is_exit("0.0.0.0/0") && ts_route_is_exit("::/0"));
    CHECK(!ts_route_is_exit("0.0.0.0/1") && !ts_route_is_exit(""));

    check_edit(ts_prefs_edit_flag(TS_PREF_WANT_RUNNING, true),
               "{\"WantRunning\":true,\"WantRunningSet\":true}");
    check_edit(ts_prefs_edit_flag(TS_PREF_WANT_RUNNING, false),
               "{\"WantRunning\":false,\"WantRunningSet\":true}");
    check_edit(ts_prefs_edit_flag(TS_PREF_ROUTE_ALL, true),
               "{\"RouteAll\":true,\"RouteAllSet\":true}");
    check_edit(ts_prefs_edit_flag(TS_PREF_CORP_DNS, false),
               "{\"CorpDNS\":false,\"CorpDNSSet\":true}");
    check_edit(ts_prefs_edit_flag(TS_PREF_EXIT_NODE_ALLOW_LAN_ACCESS, true),
               "{\"ExitNodeAllowLANAccess\":true,\"ExitNodeAllowLANAccessSet\":true}");
    CHECK(ts_prefs_edit_flag((ts_pref_flag)99, true) == NULL);

    check_edit(ts_prefs_edit_exit_node("nExit3CNTRL"),
               "{\"ExitNodeID\":\"nExit3CNTRL\",\"ExitNodeIDSet\":true,\"ExitNodeIP\":\"\","
               "\"ExitNodeIPSet\":true}");
    check_edit(ts_prefs_edit_exit_node(NULL),
               "{\"ExitNodeID\":\"\",\"ExitNodeIDSet\":true,\"ExitNodeIP\":\"\","
               "\"ExitNodeIPSet\":true}");
    check_edit(ts_prefs_edit_exit_node("a\"b\\c\n"),
               "{\"ExitNodeID\":\"a\\\"b\\\\c\\u000a\",\"ExitNodeIDSet\":true,"
               "\"ExitNodeIP\":\"\",\"ExitNodeIPSet\":true}");

    CHECK(ts_prefs_parse("{}", 2, &p));
    CHECK(!p.want_running);
    CHECK_STR(p.exit_node_id, "");
    CHECK_STR(p.control_url, "");
    CHECK_STR(p.node_id, "");
    CHECK(p.n_advertise_routes == 0);
    ts_prefs_clear(&p);
    CHECK(!ts_prefs_parse("null", 4, &p));
    CHECK(p.exit_node_id == NULL && p.control_url == NULL && p.node_id == NULL);
    text = "{\"Config\":null}"; /* a new profile, never logged in or logged out */
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK_STR(p.node_id, "");
    ts_prefs_clear(&p);
    text = "{\"Config\":{\"NodeID\":\"n1\"},\"NodeID\":\"n2\"}";
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK_STR(p.node_id, "n1");
    ts_prefs_clear(&p);
    text = "{\"ControlURL\":\"https://hs.example.com\"}";
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK_STR(p.control_url, "https://hs.example.com");
    CHECK(ts_prefs_admin_console_url(&p) == NULL);
    ts_prefs_clear(&p);
    text = "{\"ControlURL\":1}"; /* a field of another type reads as missing */
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK_STR(p.control_url, "");
    ts_prefs_clear(&p);

    /* "Use Exit Node": off, with an exit node remembered, which it can turn back on */
    text = "{\"ExitNodeID\":\"\",\"InternalExitNodePrior\":\"nExit3CNTRL\"}";
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK_STR(p.exit_node_prior, "nExit3CNTRL");
    CHECK(!ts_prefs_uses_exit_node(&p) && ts_prefs_can_toggle_exit_node(&p));
    ts_prefs_clear(&p);
    /* off, and nothing remembered: nothing to turn on */
    CHECK(ts_prefs_parse("{}", 2, &p));
    CHECK_STR(p.exit_node_prior, "");
    CHECK(!ts_prefs_uses_exit_node(&p) && !ts_prefs_can_toggle_exit_node(&p));
    ts_prefs_clear(&p);
    memset(&p, 0, sizeof p); /* as after a failed parse */
    CHECK(!ts_prefs_uses_exit_node(&p) && !ts_prefs_can_toggle_exit_node(&p));
    CHECK(!ts_prefs_uses_auto_exit_node(&p));
    CHECK_STR(ts_prefs_use_exit_node_path(true),
              "/localapi/v0/set-use-exit-node-enabled?enabled=true");
    CHECK_STR(ts_prefs_use_exit_node_path(false),
              "/localapi/v0/set-use-exit-node-enabled?enabled=false");

    /* tailscaled choosing the exit node itself: the node it chose, or "auto:any" till it has */
    text = "{\"ExitNodeID\":\"nMullvad13CNTRL\",\"AutoExitNode\":\"any\"}";
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK_STR(p.auto_exit_node, "any");
    CHECK(ts_prefs_uses_auto_exit_node(&p) && ts_prefs_uses_exit_node(&p));
    ts_prefs_clear(&p);
    text = "{\"ExitNodeID\":\"auto:any\",\"AutoExitNode\":\"any\"}";
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK(ts_prefs_uses_auto_exit_node(&p) && ts_prefs_uses_exit_node(&p));
    ts_prefs_clear(&p);
    /* as an admin's policy sets it, before tailscaled has chosen one */
    text = "{\"ExitNodeID\":\"auto:any\"}";
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK_STR(p.auto_exit_node, "");
    CHECK(ts_prefs_uses_auto_exit_node(&p));
    ts_prefs_clear(&p);
    text = "{\"ExitNodeID\":\"auto:\",\"AutoExitNode\":7}";
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK_STR(p.auto_exit_node, "");
    CHECK(!ts_prefs_uses_auto_exit_node(&p));
    ts_prefs_clear(&p);
    /* off, and remembering it: Use Exit Node has it choose again */
    text = "{\"ExitNodeID\":\"\",\"InternalExitNodePrior\":\"auto:any\"}";
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK(!ts_prefs_uses_auto_exit_node(&p) && ts_prefs_can_toggle_exit_node(&p));
    CHECK(ts_prefs_remembers_auto_exit_node(&p));
    ts_prefs_clear(&p);
    /* a node remembered, or "auto:" alone, isn't its own choosing */
    text = "{\"ExitNodeID\":\"\",\"InternalExitNodePrior\":\"nExit3CNTRL\"}";
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK(!ts_prefs_remembers_auto_exit_node(&p));
    ts_prefs_clear(&p);
    text = "{\"ExitNodeID\":\"\",\"InternalExitNodePrior\":\"auto:\"}";
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK(!ts_prefs_remembers_auto_exit_node(&p));
    ts_prefs_clear(&p);
    memset(&p, 0, sizeof p); /* as after a failed parse */
    CHECK(!ts_prefs_remembers_auto_exit_node(&p));
    check_edit(ts_prefs_edit_auto_exit_node(), "{\"AutoExitNode\":\"any\",\"AutoExitNodeSet\":true}");
}

/* tailscaled's answer to GET /localapi/v0/suggest-exit-node, malformed ones too. */
static void test_suggestion(void)
{
    static const char *const malformed[] = {
        "",
        "null",
        "[]",
        "\"nMullvad13CNTRL\"",
        "{\"ID\":\"nMullvad13CNTRL\",\"Na",
        "{\"ID\":\"nMullvad13CNTRL\"} {}",
        "{\"ID\":\"n\xff\"}",
        "<html>500 Internal Server Error</html>",
    };
    ts_suggestion g;
    ts_status s;
    const char *text;

    /* As tailscaled 1.104 writes it: compact, the location left out when it has none. */
    text = "{\"ID\":\"nMullvad13CNTRL\",\"Name\":\"de-fra-wg-002.mullvad.ts.net.\","
           "\"Location\":{\"Country\":\"Germany\",\"CountryCode\":\"DE\",\"City\":\"Frankfurt\","
           "\"CityCode\":\"FRA\",\"Latitude\":50.1109,\"Longitude\":8.6821,\"Priority\":100}}\n";
    CHECK(ts_suggestion_parse(text, strlen(text), &g));
    CHECK_STR(g.id, "nMullvad13CNTRL");
    CHECK_STR(g.name, "de-fra-wg-002.mullvad.ts.net.");
    ts_suggestion_clear(&g);
    CHECK(g.id == NULL && g.name == NULL);
    text = "{\"ID\":\"nExit3CNTRL\",\"Name\":\"exit-amsterdam.example-tailnet.ts.net.\"}";
    CHECK(ts_suggestion_parse(text, strlen(text), &g));
    CHECK_STR(g.id, "nExit3CNTRL");
    ts_suggestion_clear(&g);
    /* None to recommend: as 1.104 and 1.66, with its location null, write it. */
    text = "{\"ID\":\"\",\"Name\":\"\"}\n";
    CHECK(ts_suggestion_parse(text, strlen(text), &g));
    CHECK_STR(g.id, "");
    CHECK_STR(g.name, "");
    ts_suggestion_clear(&g);
    text = "{\"ID\":\"\",\"Name\":\"\",\"Location\":null}";
    CHECK(ts_suggestion_parse(text, strlen(text), &g));
    CHECK_STR(g.id, "");
    ts_suggestion_clear(&g);
    /* Fields missing, null, of another type, or holding U+0000 read as "". */
    CHECK(ts_suggestion_parse("{}", 2, &g));
    CHECK_STR(g.id, "");
    CHECK_STR(g.name, "");
    ts_suggestion_clear(&g);
    text = "{\"ID\":null,\"Name\":5,\"Location\":\"Berlin\"}";
    CHECK(ts_suggestion_parse(text, strlen(text), &g));
    CHECK_STR(g.id, "");
    CHECK_STR(g.name, "");
    ts_suggestion_clear(&g);
    text = "{\"ID\":\"n\\u0000x\",\"Name\":[\"a\"]}";
    CHECK(ts_suggestion_parse(text, strlen(text), &g));
    CHECK_STR(g.id, "");
    ts_suggestion_clear(&g);
    /* Not a JSON object: no suggestion, and nothing to free. */
    for (size_t i = 0; i < sizeof malformed / sizeof malformed[0]; i++) {
        memset(&g, 0x5a, sizeof g);
        CHECK(!ts_suggestion_parse(malformed[i], strlen(malformed[i]), &g));
        CHECK(g.id == NULL && g.name == NULL);
    }

    /* Found among the peers, or among Mullvad's nodes the status lists apart, if it offers to be an
     * exit node. */
    load_status(&s);
    g.name = "";
    g.id = "nMullvad13CNTRL";
    CHECK(ts_suggestion_find(&g, &s) != NULL && ts_suggestion_find(&g, &s) >= s.mullvad &&
          ts_suggestion_find(&g, &s) < s.mullvad + s.n_mullvad);
    g.id = "nExit3CNTRL";
    CHECK(ts_suggestion_find(&g, &s) == ts_status_find_peer(&s, "nExit3CNTRL"));
    g.id = "nLaptop2CNTRL"; /* no exit node */
    CHECK(ts_suggestion_find(&g, &s) == NULL);
    g.id = "nBackup4CNTRL"; /* an exit node, but offline, as tailscaled before 1.86 may recommend */
    CHECK(ts_status_find_peer(&s, "nBackup4CNTRL") != NULL &&
          ts_status_find_peer(&s, "nBackup4CNTRL")->exit_node_option &&
          !ts_status_find_peer(&s, "nBackup4CNTRL")->online);
    CHECK(ts_suggestion_find(&g, &s) == NULL);
    g.id = "nSelf1CNTRL";
    CHECK(ts_suggestion_find(&g, &s) == NULL);
    g.id = "nosuch";
    CHECK(ts_suggestion_find(&g, &s) == NULL);
    g.id = "";
    CHECK(ts_suggestion_find(&g, &s) == NULL);
    g.id = NULL;
    CHECK(ts_suggestion_find(&g, &s) == NULL);
    ts_status_clear(&s);
}

/* The window asks which exit node tailscaled recommends when it hasn't, when tailscaled's state or
 * this device changes, and, while connected, once the exit node in use changes, once the node it
 * recommended goes offline, or, none recommended, once another comes online, and else once a
 * minute; disconnected or connecting, only as the state changes. */
static void test_suggestion_due(void)
{
    ts_suggestion_asked asked = {0};
    ts_suggestion g = {"nExit3CNTRL", "exit-amsterdam.example-tailnet.ts.net."}, none = {"", ""};
    ts_suggestion copy;
    ts_status s;
    ts_peer *recommended;
    const int64_t t = 1000000000;

    load_status(&s);
    CHECK(s.backend_state == TS_BACKEND_RUNNING);
    recommended = (ts_peer *)ts_status_find_peer(&s, "nExit3CNTRL");
    CHECK(recommended != NULL && recommended->online);
    if (recommended == NULL) {
        ts_status_clear(&s);
        return;
    }
    CHECK(ts_suggestion_due(&asked, &s, &g, t)); /* never asked */
    ts_suggestion_asked_set(&asked, &s, &g, t);
    CHECK(asked.asked && asked.recommended && asked.state == TS_BACKEND_RUNNING);
    CHECK_STR(asked.self_id, "nSelf1CNTRL");
    CHECK(!ts_suggestion_due(&asked, &s, &g, t));
    CHECK(!ts_suggestion_due(&asked, &s, &g, t + TS_SUGGEST_KEEP_US - 1));
    CHECK(ts_suggestion_due(&asked, &s, &g, t + TS_SUGGEST_KEEP_US));
    CHECK(ts_suggestion_due(&asked, &s, &g, t - 1)); /* the clock went back */
    /* Another exit node in use, or none, as when tailscaled moves Automatic to the one it
     * recommends now: at once, then not again. */
    CHECK_STR(asked.exit_node, "nExit3CNTRL");
    recommended->exit_node = false;
    CHECK(ts_suggestion_due(&asked, &s, &g, t + 1));
    ts_suggestion_asked_set(&asked, &s, &g, t);
    CHECK_STR(asked.exit_node, "");
    CHECK(!ts_suggestion_due(&asked, &s, &g, t + 1));
    recommended->exit_node = true;
    CHECK(ts_suggestion_due(&asked, &s, &g, t + 1));
    ts_suggestion_asked_set(&asked, &s, &g, t);
    CHECK(!ts_suggestion_due(&asked, &s, &g, t + 1));
    /* The node recommended goes offline: at once. */
    recommended->online = false;
    CHECK(ts_suggestion_due(&asked, &s, &g, t + 1));
    /* One recommended offline, as tailscaled before 1.86 may, counts as none, and waits its
     * minute. */
    ts_suggestion_asked_set(&asked, &s, &g, t);
    CHECK(!asked.recommended);
    CHECK(!ts_suggestion_due(&asked, &s, &g, t + 1));
    CHECK(ts_suggestion_due(&asked, &s, &g, t + TS_SUGGEST_KEEP_US));
    recommended->online = true;
    /* One gone from the tailnet: at once. */
    ts_suggestion_asked_set(&asked, &s, &g, t);
    g.id = "nGone7CNTRL";
    CHECK(ts_suggestion_due(&asked, &s, &g, t + 1));
    g.id = "nExit3CNTRL";
    /* None recommended: a minute too, unless another exit node comes online, which tailscaled
     * may recommend; one going offline changes nothing. */
    ts_suggestion_asked_set(&asked, &s, &none, t);
    CHECK(!asked.recommended);
    CHECK(!ts_suggestion_due(&asked, &s, &none, t + 1));
    CHECK(ts_suggestion_due(&asked, &s, &none, t + TS_SUGGEST_KEEP_US));
    recommended->online = false;
    CHECK(!ts_suggestion_due(&asked, &s, &none, t + 1));
    ts_suggestion_asked_set(&asked, &s, &none, t);
    CHECK(!ts_suggestion_due(&asked, &s, &none, t + 1));
    recommended->online = true;
    CHECK(ts_suggestion_due(&asked, &s, &none, t + 1));
    ts_suggestion_asked_set(&asked, &s, &none, t);
    /* Disconnected: at once, then not again till the state changes. */
    s.backend_state = TS_BACKEND_STOPPED;
    CHECK(ts_suggestion_due(&asked, &s, &none, t + 1));
    ts_suggestion_asked_set(&asked, &s, &none, t);
    CHECK(!ts_suggestion_due(&asked, &s, &none, t + 10 * TS_SUGGEST_KEEP_US));
    s.backend_state = TS_BACKEND_STARTING;
    CHECK(ts_suggestion_due(&asked, &s, &none, t + 1));
    ts_suggestion_asked_set(&asked, &s, &none, t);
    CHECK(!ts_suggestion_due(&asked, &s, &none, t + 10 * TS_SUGGEST_KEEP_US));
    s.backend_state = TS_BACKEND_RUNNING;
    CHECK(ts_suggestion_due(&asked, &s, &none, t + 1));
    /* Another device, as after a switch to another account: at once. */
    ts_suggestion_asked_set(&asked, &s, &none, t);
    free(s.self.id);
    s.self.id = strdup("nWork1CNTRL");
    CHECK(ts_suggestion_due(&asked, &s, &none, t + 1));
    /* Before tailscaled knows this device, its ID is "". */
    s.have_self = false;
    ts_suggestion_asked_set(&asked, &s, &none, t);
    CHECK_STR(asked.self_id, "");
    CHECK(!ts_suggestion_due(&asked, &s, &none, t + 1));
    s.have_self = true;
    CHECK(ts_suggestion_due(&asked, &s, &none, t + 1));
    ts_suggestion_asked_clear(&asked);
    CHECK(!asked.asked && asked.self_id == NULL && asked.exit_node == NULL);
    CHECK(ts_suggestion_due(&asked, &s, &none, t));
    ts_status_clear(&s);

    /* A copy has its own strings, "" for none. */
    CHECK(ts_suggestion_copy(&g, &copy));
    CHECK(copy.id != g.id && copy.name != g.name);
    CHECK_STR(copy.id, "nExit3CNTRL");
    CHECK_STR(copy.name, "exit-amsterdam.example-tailnet.ts.net.");
    ts_suggestion_clear(&copy);
    g.id = NULL;
    g.name = NULL;
    CHECK(ts_suggestion_copy(&g, &copy));
    CHECK_STR(copy.id, "");
    CHECK_STR(copy.name, "");
    ts_suggestion_clear(&copy);
}

static void test_auto_exit_node(void)
{
    ts_prefs p;
    ts_status s;
    ts_suggestion g = {"", ""};
    const char *text;

    CHECK(ts_version_at_least("1.86.0", 1, 86));
    CHECK(ts_version_at_least("1.86.2-t1a2b3c4d5-g6e7f8a9b0", 1, 86));
    CHECK(ts_version_at_least("1.104.7-tdeadbeef-gcafef00d", 1, 86));
    CHECK(ts_version_at_least("1.86", 1, 86));
    CHECK(ts_version_at_least("2.0.0", 1, 86));
    CHECK(ts_version_at_least("1.87.0-dev20251120", 1, 86));
    CHECK(!ts_version_at_least("1.85.9", 1, 86));
    CHECK(!ts_version_at_least("1.8.6", 1, 86));
    CHECK(!ts_version_at_least("0.999.0", 1, 86));
    CHECK(!ts_version_at_least("", 1, 86));
    CHECK(!ts_version_at_least("1", 1, 86));
    CHECK(!ts_version_at_least("1.", 1, 86));
    CHECK(!ts_version_at_least("1.x", 1, 86));
    CHECK(!ts_version_at_least(".86", 1, 86));
    CHECK(!ts_version_at_least("v1.90.0", 1, 86));
    CHECK(!ts_version_at_least("1.1234567890", 1, 86)); /* too many digits */
    CHECK(ts_version_at_least("1.123456789", 1, 86));
    CHECK(!ts_version_at_least(NULL, 1, 86));
    CHECK(ts_auto_exit_node_supported("1.86.0") && ts_auto_exit_node_supported("1.90.6-tdeadbeef"));
    CHECK(!ts_auto_exit_node_supported("1.84.2-t1a2b3c4d5") && !ts_auto_exit_node_supported(""));

    CHECK(ts_is_auto_exit_node("auto:any") && ts_is_auto_exit_node("AUTO:Any"));
    CHECK(!ts_is_auto_exit_node("auto:") && !ts_is_auto_exit_node("auto:anyone"));
    CHECK(!ts_is_auto_exit_node("auto:mullvad") && !ts_is_auto_exit_node(" auto:any"));
    CHECK(!ts_is_auto_exit_node("") && !ts_is_auto_exit_node(NULL));
    CHECK_STR(TS_AUTO_EXIT_NODE, "auto:any");

    /* Use Exit Node turns off the one in use, or turns on the one remembered, or else the one
     * recommended; with none of those, it has nothing to do. */
    load_status(&s);
    text = "{\"ExitNodeID\":\"\"}";
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK(!ts_use_exit_node_available(&p, &s, &g));
    g.id = "nMullvad13CNTRL";
    CHECK(ts_use_exit_node_available(&p, &s, &g));
    g.id = "nLaptop2CNTRL";
    CHECK(!ts_use_exit_node_available(&p, &s, &g));
    g.id = "nBackup4CNTRL"; /* offline: as none */
    CHECK(!ts_use_exit_node_available(&p, &s, &g));
    ts_prefs_clear(&p);
    text = "{\"ExitNodeID\":\"\",\"InternalExitNodePrior\":\"nBackup4CNTRL\"}";
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK(ts_use_exit_node_available(&p, &s, &g));
    g.id = "";
    CHECK(ts_use_exit_node_available(&p, &s, &g));
    ts_prefs_clear(&p);
    /* Remembering it chose the exit node itself, it can choose again only while it recommends one:
     * else it would block internet traffic till it could. */
    text = "{\"ExitNodeID\":\"\",\"InternalExitNodePrior\":\"auto:any\"}";
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK(!ts_use_exit_node_available(&p, &s, &g));
    g.id = "nMullvad13CNTRL";
    CHECK(ts_use_exit_node_available(&p, &s, &g));
    g.id = "nLaptop2CNTRL"; /* no exit node */
    CHECK(!ts_use_exit_node_available(&p, &s, &g));
    g.id = "nBackup4CNTRL"; /* offline */
    CHECK(!ts_use_exit_node_available(&p, &s, &g));
    g.id = "nMullvad13CNTRL";
    ts_prefs_clear(&p);
    text = "{\"ExitNodeID\":\"nExit3CNTRL\"}";
    CHECK(ts_prefs_parse(text, strlen(text), &p));
    CHECK(ts_use_exit_node_available(&p, &s, &g));
    ts_prefs_clear(&p);
    ts_status_clear(&s);
}

/* Reads text as a prefix and writes it back: want, or NULL for text that isn't one. */
static void check_prefix(const char *text, const char *want)
{
    char out[TS_PREFIX_TEXT_SIZE];
    ts_prefix p;

    if (want == NULL) {
        CHECK(!ts_prefix_parse(text, &p));
        return;
    }
    CHECK(ts_prefix_parse(text, &p));
    ts_prefix_format(&p, out);
    CHECK_STR(out, want);
}

/* text's prefix with its address's bits past the prefix cleared, as written; masked says whether
 * none were set. */
static void check_masked(const char *text, bool masked, const char *want)
{
    char out[TS_PREFIX_TEXT_SIZE];
    ts_prefix p;

    CHECK(ts_prefix_parse(text, &p));
    CHECK(ts_prefix_is_masked(&p) == masked);
    ts_prefix_mask(&p);
    CHECK(ts_prefix_is_masked(&p));
    ts_prefix_format(&p, out);
    CHECK_STR(out, want);
}

static void test_prefixes(void)
{
    char longest[TS_PREFIX_TEXT_SIZE + 8];
    ts_prefix p = {.v6 = true, .bits = 7};

    check_prefix("192.168.1.0/24", "192.168.1.0/24");
    check_prefix("0.0.0.0/0", "0.0.0.0/0");
    check_prefix("255.255.255.255/32", "255.255.255.255/32");
    check_prefix("fd7a:115c:a1e0::/48", "fd7a:115c:a1e0::/48");
    check_prefix("FD7A:115C:A1E0:0:0:0:0:0/48", "fd7a:115c:a1e0::/48");
    check_prefix("2001:0db8:0000:0000:0000:ff00:0042:8329/128", "2001:db8::ff00:42:8329/128");
    /* The first of two longest runs of zeros, and the longer of two. */
    check_prefix("2001:db8:0:0:1:0:0:1/128", "2001:db8::1:0:0:1/128");
    check_prefix("0:0:1:0:0:0:1:0/128", "0:0:1::1:0/128");
    /* No run of two zero groups: none shortened. */
    check_prefix("1:0:2:0:3:0:4:0/128", "1:0:2:0:3:0:4:0/128");
    check_prefix("1:2:3:4:5:6:7:8/128", "1:2:3:4:5:6:7:8/128");
    check_prefix("::/0", "::/0");
    check_prefix("::1/128", "::1/128");
    check_prefix("1::/16", "1::/16");
    check_prefix("1:0:0:0:0:0:0:0/16", "1::/16");
    check_prefix("ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff/128",
                 "ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff/128");
    /* IPv4-mapped addresses in dotted decimal, as Go writes them; others in hexadecimal, where
     * glibc's inet_ntop would write ::1.2.3.4. */
    check_prefix("::ffff:10.0.0.0/104", "::ffff:10.0.0.0/104");
    check_prefix("::ffff:a00:0/104", "::ffff:10.0.0.0/104");
    check_prefix("::1.2.3.4/128", "::102:304/128");
    check_prefix("::102:304/128", "::102:304/128");
    check_prefix("::ffff:0:1.2.3.4/128", "::ffff:0:102:304/128");

    check_prefix("192.168.1.0", NULL);
    check_prefix("192.168.1.0/", NULL);
    check_prefix("192.168.1.0/33", NULL);
    check_prefix("::/129", NULL);
    check_prefix("192.168.1.0/024", NULL);
    check_prefix("192.168.1.0/+24", NULL);
    check_prefix("192.168.1.0/-0", NULL);
    check_prefix("192.168.1.0/24/", NULL);
    check_prefix("192.168.1.0/2 4", NULL);
    check_prefix("192.168.01.0/24", NULL);
    check_prefix("192.168.1/24", NULL);
    check_prefix("1.2.3.4 /24", NULL);
    check_prefix("fe80::1%eth0/64", NULL);
    check_prefix("::ffff:1.2.3.04/128", NULL);
    check_prefix("1:2:3:4:5:6:7:8:9/128", NULL);
    check_prefix("/24", NULL);
    check_prefix("", NULL);
    check_prefix("ffff:ffff:ffff:ffff:ffff:ffff:255.255.255.255:ffff/128", NULL);

    check_masked("10.0.0.0/8", true, "10.0.0.0/8");
    check_masked("10.0.0.1/24", false, "10.0.0.0/24");
    check_masked("192.168.1.255/23", false, "192.168.0.0/23");
    check_masked("1.2.3.4/32", true, "1.2.3.4/32");
    check_masked("1.2.3.4/0", false, "0.0.0.0/0");
    check_masked("fd7a:115c:a1e0::1/48", false, "fd7a:115c:a1e0::/48");
    check_masked("2001:db8::1/127", false, "2001:db8::/127");
    check_masked("2001:db8::ff/121", false, "2001:db8::80/121");
    check_masked("::1/128", true, "::1/128");

    /* The longest text fits, with its NUL. */
    memset(p.addr, 0xff, sizeof p.addr);
    p.bits = 128;
    memset(longest, 'x', sizeof longest);
    ts_prefix_format(&p, longest);
    CHECK(strlen(longest) == TS_PREFIX_TEXT_SIZE - 1);
    CHECK(longest[TS_PREFIX_TEXT_SIZE] == 'x');
}

/* text, which must be a prefix, read. */
static ts_prefix prefix_of(const char *text)
{
    ts_prefix p;

    memset(&p, 0, sizeof p);
    CHECK(ts_prefix_parse(text, &p));
    return p;
}

/* Whether the prefix p holds q's addresses, both as text, as ts_prefix_contains says. */
static bool text_contains(const char *p, const char *q)
{
    ts_prefix a = prefix_of(p), b = prefix_of(q);

    return ts_prefix_contains(&a, &b);
}

static void test_prefix_contains(void)
{
    ts_prefix unmasked = prefix_of("10.1.2.3/8"), net = prefix_of("10.0.0.0/8"), wide;

    CHECK(text_contains("10.0.0.0/8", "10.1.0.0/16"));
    CHECK(text_contains("10.0.0.0/8", "10.0.0.0/8"));
    CHECK(!text_contains("10.1.0.0/16", "10.0.0.0/8"));
    CHECK(!text_contains("10.0.0.0/8", "11.0.0.0/16"));
    CHECK(text_contains("0.0.0.0/0", "255.255.255.255/32"));
    CHECK(text_contains("128.0.0.0/1", "200.0.0.0/8"));
    CHECK(!text_contains("128.0.0.0/1", "100.0.0.0/8"));
    /* Within a byte: 10.16.0.0/12 runs to 10.31.255.255. */
    CHECK(text_contains("10.16.0.0/12", "10.31.0.0/16"));
    CHECK(!text_contains("10.16.0.0/12", "10.32.0.0/16"));
    CHECK(!text_contains("10.16.0.0/12", "10.15.0.0/16"));
    CHECK(text_contains("2001:db8::/32", "2001:db8:1::/48"));
    CHECK(!text_contains("2001:db8::/33", "2001:db8:8000::/48"));
    CHECK(text_contains("2001:db8::/127", "2001:db8::1/128"));
    CHECK(text_contains("2001:db8::1/128", "2001:db8::1/128"));
    CHECK(!text_contains("2001:db8::1/128", "2001:db8::/128"));
    /* Another family's: an IPv4-mapped address is IPv6's. */
    CHECK(!text_contains("0.0.0.0/0", "::/0"));
    CHECK(!text_contains("::/0", "0.0.0.0/0"));
    CHECK(text_contains("::/0", "::ffff:10.0.0.0/104"));
    CHECK(!text_contains("0.0.0.0/0", "::ffff:10.0.0.0/104"));
    /* Only p's own bits count, though bits past them are set. */
    CHECK(ts_prefix_contains(&unmasked, &net));
    /* Longer than its family's addresses, it holds nothing. */
    wide = net;
    wide.bits = 33;
    CHECK(!ts_prefix_contains(&wide, &wide));
    wide = prefix_of("::/128");
    wide.bits = 129;
    CHECK(!ts_prefix_contains(&wide, &wide));
}

/* Whether the n prefixes in texts, at most 8, cover whole's addresses, as ts_prefixes_cover
 * says. */
static bool texts_cover(const char *const *texts, size_t n, const char *whole)
{
    ts_prefix set[8], p = prefix_of(whole);

    CHECK(n <= 8);
    for (size_t i = 0; i < n && i < 8; i++)
        set[i] = prefix_of(texts[i]);
    return ts_prefixes_cover(set, n <= 8 ? n : 8, &p);
}

#define COVER(texts, whole) texts_cover(texts, sizeof texts / sizeof texts[0], whole)

/* The prefixes 0, 10, 110 and so on, of every length up to the family's addresses', then the
 * last address alone, which together hold every address: n of them, the last address last. */
static size_t staircase(bool v6, ts_prefix *set)
{
    unsigned bits = v6 ? 128 : 32;
    size_t n = 0;

    for (unsigned k = 1; k <= bits; k++) {
        memset(&set[n], 0, sizeof set[n]);
        set[n].v6 = v6;
        set[n].bits = k;
        for (unsigned i = 0; i + 1 < k; i++)
            set[n].addr[i / 8] |= (unsigned char)(0x80u >> (i % 8));
        n++;
    }
    set[n] = set[n - 1];
    set[n].addr[(bits - 1) / 8] |= 1;
    return n + 1;
}

/* A number from a sequence that's the same each run (xorshift32). */
static uint32_t next_random(uint32_t *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

/* The prefix bits long under base, the bits after base's own being value's last ones. */
static ts_prefix under(const ts_prefix *base, unsigned bits, uint32_t value)
{
    ts_prefix p = *base;

    p.bits = bits;
    for (unsigned i = base->bits; i < bits; i++) {
        unsigned char bit = (unsigned char)(0x80u >> (i % 8));

        if ((value >> (bits - 1 - i)) & 1)
            p.addr[i / 8] |= bit;
        else
            p.addr[i / 8] &= (unsigned char)~bit;
    }
    return p;
}

/*
 * ts_prefixes_cover against counting: a prefix p under base, up to 3 bits longer, is covered by
 * random prefixes under base, up to 7 bits longer, most of them within p, when each of the 128
 * prefixes 7 bits longer than base within it is within one of them. decoy_a and decoy_b, among
 * them, hold none of base's addresses.
 */
static void check_cover_random(const char *base_text, const char *decoy_a, const char *decoy_b,
                               uint32_t seed)
{
    enum { ROUNDS = 2000, MOST = 12 };
    const ts_prefix base = prefix_of(base_text);
    uint32_t state = seed, values[MOST];
    unsigned lens[MOST];
    ts_prefix set[MOST + 2];
    size_t wrong = 0, covered = 0;

    set[0] = prefix_of(decoy_a);
    set[1] = prefix_of(decoy_b);
    for (int round = 0; round < ROUNDS; round++) {
        unsigned p_len = next_random(&state) % 4;
        uint32_t p_value = next_random(&state) % (1u << p_len);
        size_t n = next_random(&state) % (MOST + 1);
        ts_prefix p = under(&base, base.bits + p_len, p_value);
        bool want = true;

        for (size_t i = 0; i < n; i++) {
            if (next_random(&state) % 4 != 0) { /* within p, 1 to 4 bits longer */
                unsigned extra = 1 + next_random(&state) % 4;

                lens[i] = p_len + extra;
                values[i] = p_value << extra | next_random(&state) % (1u << extra);
            } else { /* anywhere under base */
                lens[i] = next_random(&state) % 8;
                values[i] = next_random(&state) % (1u << lens[i]);
            }
            set[i + 2] = under(&base, base.bits + lens[i], values[i]);
        }
        for (uint32_t block = 0; block < 128; block++) {
            bool in = false;

            if (block >> (7 - p_len) != p_value)
                continue;
            for (size_t i = 0; i < n && !in; i++)
                in = block >> (7 - lens[i]) == values[i];
            want = want && in;
        }
        wrong += ts_prefixes_cover(set, n + 2, &p) != want;
        covered += want;
    }
    CHECK(wrong == 0);
    /* Both answers, often enough to tell. */
    CHECK(covered > ROUNDS / 10 && covered < ROUNDS - ROUNDS / 10);
}

static void test_prefixes_cover(void)
{
    static const char *const v4_halves[] = {"128.0.0.0/1", "0.0.0.0/1"};
    static const char *const v6_halves[] = {"::/1", "8000::/1"};
    static const char *const three_quarters[] = {"0.0.0.0/1", "128.0.0.0/2"};
    static const char *const quarters[] = {"0.0.0.0/1", "128.0.0.0/2", "192.0.0.0/2"};
    static const char *const overlapping[] = {"0.0.0.0/2", "0.0.0.0/1", "10.0.0.0/8",
                                              "64.0.0.0/2", "128.0.0.0/1", "192.0.0.0/8"};
    static const char *const gap[] = {"0.0.0.0/2", "0.0.0.0/1", "64.0.0.0/3", "192.0.0.0/2"};
    static const char *const twice[] = {"0.0.0.0/1", "0.0.0.0/1"};
    static const char *const twice_both[] = {"0.0.0.0/1", "0.0.0.0/1", "128.0.0.0/1",
                                             "128.0.0.0/1"};
    static const char *const v4_all[] = {"0.0.0.0/0"};
    static const char *const v6_all[] = {"::/0"};
    static const char *const ten[] = {"10.128.0.0/9", "10.0.0.0/9"};
    ts_prefix set[256], all = prefix_of("0.0.0.0/0");
    size_t n;

    CHECK(!ts_prefixes_cover(NULL, 0, &all));
    CHECK(COVER(v4_all, "0.0.0.0/0"));
    CHECK(COVER(v4_all, "10.0.0.0/8"));
    CHECK(COVER(v4_halves, "0.0.0.0/0"));
    CHECK(COVER(v6_halves, "::/0"));
    CHECK(!texts_cover(v4_halves, 1, "0.0.0.0/0"));
    CHECK(!COVER(three_quarters, "0.0.0.0/0"));
    CHECK(COVER(quarters, "0.0.0.0/0"));
    /* However they overlap, and as often as one is there. */
    CHECK(COVER(overlapping, "0.0.0.0/0"));
    CHECK(!COVER(gap, "0.0.0.0/0"));
    CHECK(!COVER(twice, "0.0.0.0/0"));
    CHECK(COVER(twice_both, "0.0.0.0/0"));
    /* Another family's hold none of p's addresses. */
    CHECK(!COVER(v6_all, "0.0.0.0/0"));
    CHECK(!COVER(v4_all, "::/0"));
    CHECK(!COVER(v4_halves, "::/0"));
    /* p smaller than all: within one, split between some, or one address. */
    CHECK(COVER(ten, "10.0.0.0/8"));
    CHECK(!COVER(ten, "0.0.0.0/0"));
    CHECK(COVER(ten, "10.0.0.0/10"));
    CHECK(COVER(ten, "10.200.1.2/32"));
    CHECK(!COVER(ten, "11.0.0.0/32"));
    CHECK(COVER(v6_halves, "2001:db8::1/128"));

    /* Every /8, and all but one, of three. */
    for (n = 0; n < 256; n++)
        set[n] = under(&(ts_prefix){.v6 = false}, 8, (uint32_t)n);
    CHECK(ts_prefixes_cover(set, 256, &all));
    CHECK(!ts_prefixes_cover(set, 255, &all));
    CHECK(!ts_prefixes_cover(set + 1, 255, &all));
    set[77] = set[255];
    CHECK(!ts_prefixes_cover(set, 255, &all));

    /* As deep as addresses go, and short of the last address, or of the first half. */
    n = staircase(false, set);
    CHECK(n == 33);
    CHECK(ts_prefixes_cover(set, n, &all));
    CHECK(!ts_prefixes_cover(set, n - 1, &all));
    CHECK(!ts_prefixes_cover(set + 1, n - 1, &all));
    n = staircase(true, set);
    all = prefix_of("::/0");
    CHECK(n == 129);
    CHECK(ts_prefixes_cover(set, n, &all));
    CHECK(!ts_prefixes_cover(set, n - 1, &all));
    CHECK(!ts_prefixes_cover(set + 1, n - 1, &all));

    /* At the top of IPv4, at its last bits, in IPv6's middle, and at its last bits. */
    check_cover_random("0.0.0.0/0", "::/0", "::ffff:0.0.0.0/96", 2463534242u);
    check_cover_random("198.51.100.0/25", "198.51.100.128/25", "::/0", 88172645u);
    check_cover_random("2001:db8:8000::/37", "2001:db8::/37", "0.0.0.0/0", 521288629u);
    check_cover_random("2001:db8::ff00/121", "2001:db8::ff80/121", "0.0.0.0/0", 1234567u);
}

/* ts_prefs_check_route's verdict on text, and the route it writes, while Run as Exit Node isn't
 * locked. */
static void check_route(const ts_prefs *prefs, const char *text, ts_route_check want,
                        const char *want_route)
{
    char route[TS_PREFIX_TEXT_SIZE];

    CHECK(ts_prefs_check_route(prefs, text, false, route) == want);
    CHECK_STR(route, want_route);
}

static void test_routes(void)
{
    char *offered[4] = {"0.0.0.0/0", "192.168.50.0/24", "::/0", "fd7a:115c:a1e0:ab12::/64"};
    char spaced[80];
    ts_prefs p;

    memset(&p, 0, sizeof p);
    p.advertise_routes = offered;
    p.n_advertise_routes = 4;
    check_route(&p, "10.1.0.0/16", TS_ROUTE_OK, "10.1.0.0/16");
    check_route(&p, " \t10.1.0.0/16\r\n", TS_ROUTE_OK, "10.1.0.0/16");
    check_route(&p, "FD00:0::/8", TS_ROUTE_OK, "fd00::/8");
    check_route(&p, "10.1.0.1/16", TS_ROUTE_HOST_BITS, "10.1.0.0/16");
    check_route(&p, "192.168.50.0/24", TS_ROUTE_OFFERED, "192.168.50.0/24");
    check_route(&p, "FD7A:115C:A1E0:AB12:0:0:0:0/64", TS_ROUTE_OFFERED, "fd7a:115c:a1e0:ab12::/64");
    check_route(&p, "192.168.50.1/24", TS_ROUTE_HOST_BITS, "192.168.50.0/24");
    check_route(&p, "0.0.0.0/0", TS_ROUTE_DEFAULT, "0.0.0.0/0");
    check_route(&p, "::/0", TS_ROUTE_DEFAULT, "::/0");
    check_route(&p, "1.2.3.4/0", TS_ROUTE_DEFAULT, "0.0.0.0/0");
    /* 4via6: at least a /96, and a site ID of 0xffff or less, the CLI's rules. */
    check_route(&p, "fd7a:115c:a1e0:b1a::/96", TS_ROUTE_OK, "fd7a:115c:a1e0:b1a::/96");
    check_route(&p, "fd7a:115c:a1e0:b1a:0:7:a00:0/120", TS_ROUTE_OK, "fd7a:115c:a1e0:b1a:0:7:a00:0/120");
    check_route(&p, "fd7a:115c:a1e0:b1a:0:ffff:a00:0/104", TS_ROUTE_OK,
                "fd7a:115c:a1e0:b1a:0:ffff:a00:0/104");
    check_route(&p, "fd7a:115c:a1e0:b1a::/95", TS_ROUTE_BAD_VIA, "fd7a:115c:a1e0:b1a::/95");
    check_route(&p, "fd7a:115c:a1e0:b1a::/64", TS_ROUTE_BAD_VIA, "fd7a:115c:a1e0:b1a::/64");
    check_route(&p, "fd7a:115c:a1e0:b1a::/63", TS_ROUTE_BAD_VIA, "fd7a:115c:a1e0:b1a::/63");
    check_route(&p, "fd7a:115c:a1e0:b1a:1:0:a00:0/104", TS_ROUTE_BAD_VIA,
                "fd7a:115c:a1e0:b1a:1:0:a00:0/104");
    check_route(&p, "fd7a:115c:a1e0:b1a:100:0:a00:0/104", TS_ROUTE_BAD_VIA,
                "fd7a:115c:a1e0:b1a:100:0:a00:0/104");
    /* Next to the range, or around it: not 4via6. */
    check_route(&p, "fd7a:115c:a1e0:b1b::/64", TS_ROUTE_OK, "fd7a:115c:a1e0:b1b::/64");
    check_route(&p, "fd7a:115c:a1e0:1b1a::/64", TS_ROUTE_OK, "fd7a:115c:a1e0:1b1a::/64");
    check_route(&p, "fd7a:115c:a1e0::/48", TS_ROUTE_OK, "fd7a:115c:a1e0::/48");
    check_route(&p, "fd7a:115c:a1e0:b1a::1/64", TS_ROUTE_HOST_BITS, "fd7a:115c:a1e0:b1a::/64");
    check_route(&p, "192.168.50.0", TS_ROUTE_NOT_PREFIX, "");
    check_route(&p, "a route", TS_ROUTE_NOT_PREFIX, "");
    check_route(&p, "", TS_ROUTE_NOT_PREFIX, "");
    check_route(&p, "   ", TS_ROUTE_NOT_PREFIX, "");
    /* Spaces around it aside, as long as text gets. */
    memset(spaced, ' ', sizeof spaced - 1);
    spaced[sizeof spaced - 1] = '\0';
    memcpy(spaced + 4, "10.1.0.0/16", 11);
    check_route(&p, spaced, TS_ROUTE_OK, "10.1.0.0/16");
    memset(spaced, '1', 70);
    spaced[70] = '\0';
    check_route(&p, spaced, TS_ROUTE_NOT_PREFIX, "");

    /* Edits keep the other routes, the exit node's among them, and only drop the one asked for. */
    check_edit(ts_prefs_edit_add_route(&p, "10.1.0.0/16"),
               "{\"AdvertiseRoutes\":[\"0.0.0.0/0\",\"192.168.50.0/24\",\"::/0\","
               "\"fd7a:115c:a1e0:ab12::/64\",\"10.1.0.0/16\"],\"AdvertiseRoutesSet\":true}");
    check_edit(ts_prefs_edit_remove_route(&p, "192.168.50.0/24"),
               "{\"AdvertiseRoutes\":[\"0.0.0.0/0\",\"::/0\",\"fd7a:115c:a1e0:ab12::/64\"],"
               "\"AdvertiseRoutesSet\":true}");
    check_edit(ts_prefs_edit_remove_route(&p, "10.9.0.0/16"),
               "{\"AdvertiseRoutes\":[\"0.0.0.0/0\",\"192.168.50.0/24\",\"::/0\","
               "\"fd7a:115c:a1e0:ab12::/64\"],\"AdvertiseRoutesSet\":true}");
    p.n_advertise_routes = 0;
    check_edit(ts_prefs_edit_add_route(&p, "10.1.0.0/16"),
               "{\"AdvertiseRoutes\":[\"10.1.0.0/16\"],\"AdvertiseRoutesSet\":true}");
    check_edit(ts_prefs_edit_remove_route(&p, "10.1.0.0/16"),
               "{\"AdvertiseRoutes\":[],\"AdvertiseRoutesSet\":true}");
    check_route(&p, "192.168.50.0/24", TS_ROUTE_OK, "192.168.50.0/24");
}

/* As check_route, while the administrator's policy locks Run as Exit Node. */
static void check_locked_route(const ts_prefs *prefs, const char *text, ts_route_check want,
                               const char *want_route)
{
    char route[TS_PREFIX_TEXT_SIZE];

    CHECK(ts_prefs_check_route(prefs, text, true, route) == want);
    CHECK_STR(route, want_route);
}

/* While Run as Exit Node is locked, a route that would make this node an exit node all the same is
 * refused: with the routes offered, it would cover every IPv4 or IPv6 address, which they don't
 * yet. */
static void test_exit_locked_routes(void)
{
    char *halves[] = {"0.0.0.0/1", "192.168.50.0/24", "::/1"};
    char *quarters[] = {"64.0.0.0/2", "not a route", "0.0.0.0/2", "128.0.0.0/2"};
    char *exit_node[] = {"0.0.0.0/0", "::/0", "192.168.50.0/24"};
    char *mapped[] = {"::ffff:0.0.0.0/97"};
    char texts[256][16], *eights[256];
    ts_prefs p;

    memset(&p, 0, sizeof p);
    /* With none offered, only a default route covers all. */
    check_locked_route(&p, "128.0.0.0/1", TS_ROUTE_OK, "128.0.0.0/1");
    check_locked_route(&p, "0.0.0.0/0", TS_ROUTE_DEFAULT, "0.0.0.0/0");
    check_locked_route(&p, "::/0", TS_ROUTE_DEFAULT, "::/0");

    /* Half of each family offered: the other half, unless the lock is off. */
    p.advertise_routes = halves;
    p.n_advertise_routes = 3;
    check_route(&p, "128.0.0.0/1", TS_ROUTE_OK, "128.0.0.0/1");
    check_route(&p, "8000::/1", TS_ROUTE_OK, "8000::/1");
    check_locked_route(&p, "128.0.0.0/1", TS_ROUTE_EXIT_LOCKED, "128.0.0.0/1");
    check_locked_route(&p, " 128.0.0.0/1\n", TS_ROUTE_EXIT_LOCKED, "128.0.0.0/1");
    check_locked_route(&p, "8000:0::/1", TS_ROUTE_EXIT_LOCKED, "8000::/1");
    check_locked_route(&p, "128.0.0.0/2", TS_ROUTE_OK, "128.0.0.0/2");
    check_locked_route(&p, "8000::/2", TS_ROUTE_OK, "8000::/2");
    check_locked_route(&p, "10.0.0.0/8", TS_ROUTE_OK, "10.0.0.0/8");
    check_locked_route(&p, "fd00::/8", TS_ROUTE_OK, "fd00::/8");
    /* The other checks come first. */
    check_locked_route(&p, "0.0.0.0/0", TS_ROUTE_DEFAULT, "0.0.0.0/0");
    check_locked_route(&p, "0.0.0.0/1", TS_ROUTE_OFFERED, "0.0.0.0/1");
    check_locked_route(&p, "128.0.0.1/1", TS_ROUTE_HOST_BITS, "128.0.0.0/1");
    check_locked_route(&p, "a route", TS_ROUTE_NOT_PREFIX, "");

    /* However the routes overlap; one that isn't a prefix covers nothing. */
    p.advertise_routes = quarters;
    p.n_advertise_routes = 4;
    check_locked_route(&p, "192.0.0.0/2", TS_ROUTE_EXIT_LOCKED, "192.0.0.0/2");
    check_locked_route(&p, "128.0.0.0/1", TS_ROUTE_EXIT_LOCKED, "128.0.0.0/1");
    check_locked_route(&p, "192.0.0.0/3", TS_ROUTE_OK, "192.0.0.0/3");
    check_locked_route(&p, "0.0.0.0/1", TS_ROUTE_OK, "0.0.0.0/1");

    /* However small: 255 of the 256 /8s, all but 77.0.0.0/8. */
    for (int i = 0, n = 0; i < 256; i++) {
        if (i == 77)
            continue;
        snprintf(texts[n], sizeof texts[n], "%u.0.0.0/8", (unsigned char)i);
        eights[n] = texts[n];
        n++;
    }
    p.advertise_routes = eights;
    p.n_advertise_routes = 255;
    check_locked_route(&p, "77.0.0.0/8", TS_ROUTE_EXIT_LOCKED, "77.0.0.0/8");
    check_locked_route(&p, "76.0.0.0/7", TS_ROUTE_EXIT_LOCKED, "76.0.0.0/7");
    check_locked_route(&p, "77.0.0.0/9", TS_ROUTE_OK, "77.0.0.0/9");
    check_locked_route(&p, "77.1.0.0/16", TS_ROUTE_OK, "77.1.0.0/16");
    check_locked_route(&p, "fd00::/8", TS_ROUTE_OK, "fd00::/8");
    /* All 256: covering all already, no route makes it so. */
    snprintf(texts[255], sizeof texts[255], "77.0.0.0/8");
    eights[255] = texts[255];
    p.n_advertise_routes = 256;
    check_locked_route(&p, "10.1.0.0/16", TS_ROUTE_OK, "10.1.0.0/16");

    /* An exit node offered already, as before the lock, stays one: no route makes it so. */
    p.advertise_routes = exit_node;
    p.n_advertise_routes = 3;
    check_locked_route(&p, "128.0.0.0/1", TS_ROUTE_OK, "128.0.0.0/1");
    check_locked_route(&p, "fd00::/8", TS_ROUTE_OK, "fd00::/8");
    check_locked_route(&p, "192.168.50.0/24", TS_ROUTE_OFFERED, "192.168.50.0/24");

    /* An IPv4-mapped route is IPv6's: it covers no IPv4 address. */
    p.advertise_routes = mapped;
    p.n_advertise_routes = 1;
    check_locked_route(&p, "128.0.0.0/1", TS_ROUTE_OK, "128.0.0.0/1");
    check_locked_route(&p, "::ffff:128.0.0.0/97", TS_ROUTE_OK, "::ffff:128.0.0.0/97");
}

/* ts_prefs_check_control_url's verdict on text, and the address it writes, or NULL. */
static void check_control_url(const char *text, ts_control_url_check want, const char *want_url)
{
    char *url = (char *)"unset";

    CHECK(ts_prefs_check_control_url(text, &url) == want);
    if (want_url == NULL)
        CHECK(url == NULL);
    else
        CHECK_STR(url, want_url);
    free(url == NULL || strcmp(url, "unset") == 0 ? NULL : url);
}

static void test_control_url(void)
{
    char long_url[TS_CONTROL_URL_MAX + 2];

    check_control_url("https://headscale.example.com", TS_CONTROL_URL_OK, "https://headscale.example.com");
    check_control_url(" \thttps://headscale.example.com/ \t", TS_CONTROL_URL_OK,
                      "https://headscale.example.com");
    /* Copied with its line: a line break around it, as a terminal or a page's text has it. */
    check_control_url("https://headscale.example.com\n", TS_CONTROL_URL_OK,
                      "https://headscale.example.com");
    check_control_url("\r\nhttps://headscale.example.com/\r\n", TS_CONTROL_URL_OK,
                      "https://headscale.example.com");
    check_control_url("\v\fhttps://headscale.example.com\f\v", TS_CONTROL_URL_OK,
                      "https://headscale.example.com");
    /* One inside isn't taken. */
    check_control_url("https://headscale.example.com/a\nb", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://head\nscale.example.com", TS_CONTROL_URL_BAD, NULL);
    check_control_url("HTTPS://HeadScale.Example.COM//", TS_CONTROL_URL_OK,
                      "https://headscale.example.com");
    check_control_url("https://hs.example.com:8443/Head%20Scale/", TS_CONTROL_URL_OK,
                      "https://hs.example.com:8443/Head%20Scale");
    check_control_url("https://hs.example.com:65535", TS_CONTROL_URL_OK, "https://hs.example.com:65535");
    check_control_url("https://192.0.2.10:443", TS_CONTROL_URL_OK, "https://192.0.2.10:443");
    check_control_url("https://[FD00::1]:8080/a", TS_CONTROL_URL_OK, "https://[fd00::1]:8080/a");
    check_control_url("https://[fd00::1]", TS_CONTROL_URL_OK, "https://[fd00::1]");
    check_control_url("https://[::ffff:192.0.2.1]", TS_CONTROL_URL_OK, "https://[::ffff:192.0.2.1]");
    check_control_url("https://hs.example.com/a@b/%2F%c3%a9", TS_CONTROL_URL_OK,
                      "https://hs.example.com/a@b/%2F%c3%a9");
    /* Tailscale's own, at either address it has had: its default, as the CLI writes it. */
    check_control_url("https://controlplane.tailscale.com", TS_CONTROL_URL_TAILSCALE,
                      TS_TAILSCALE_CONTROL_URL);
    check_control_url("https://Login.Tailscale.com/", TS_CONTROL_URL_TAILSCALE, TS_TAILSCALE_CONTROL_URL);
    check_control_url("https://controlplane.tailscale.com.example.com", TS_CONTROL_URL_OK,
                      "https://controlplane.tailscale.com.example.com");
    check_control_url("https://controlplane.tailscale.com/x", TS_CONTROL_URL_OK,
                      "https://controlplane.tailscale.com/x");

    check_control_url("", TS_CONTROL_URL_BLANK, NULL);
    check_control_url(" \t ", TS_CONTROL_URL_BLANK, NULL);
    check_control_url("\r\n \t\v\f\n", TS_CONTROL_URL_BLANK, NULL);
    check_control_url("http://headscale.example.com", TS_CONTROL_URL_NOT_HTTPS, NULL);
    check_control_url("headscale.example.com", TS_CONTROL_URL_NOT_HTTPS, NULL);
    check_control_url("https:/headscale.example.com", TS_CONTROL_URL_NOT_HTTPS, NULL);
    check_control_url("ftp://headscale.example.com", TS_CONTROL_URL_NOT_HTTPS, NULL);
    check_control_url("https://", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https:///path", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://user:pass@hs.example.com", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://user@hs.example.com", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs.example.com?key=1", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs.example.com/a?key=1", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs.example.com/#top", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs example.com", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs.example.com/a b", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs.example.com:", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs.example.com:0", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs.example.com:0443", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs.example.com:65536", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs.example.com:123456", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs.example.com:44a", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://fd00::1", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://[fd00::1", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://[]", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://[fd00::g]", TS_CONTROL_URL_BAD, NULL);
    /* In brackets, an IPv6 address alone, as Go's net/url takes it, without the zone it takes too. */
    check_control_url("https://[192.0.2.1]", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://[1]", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://[:]", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://[::1::2]", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://[1:2:3:4:5:6:7:8:9]", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://[fe80::1%25eth0]", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://[ffff:ffff:ffff:ffff:ffff:ffff:255.255.255.255:1]", TS_CONTROL_URL_BAD, NULL);
    /* A percent sign, with two hex digits after it alone. */
    check_control_url("https://hs.example.com/50%", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs.example.com/%2", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs.example.com/%2zx", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs.example.com/%zz", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs.example.com/%%41", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://hs.example.com/\x7f", TS_CONTROL_URL_BAD, NULL);
    check_control_url("https://h\xc3\xa9.example.com", TS_CONTROL_URL_BAD, NULL);
    /* As long as it may be, and one longer. */
    memset(long_url, 'a', sizeof long_url - 1);
    long_url[sizeof long_url - 1] = '\0';
    memcpy(long_url, "https://", 8);
    long_url[TS_CONTROL_URL_MAX] = '\0';
    check_control_url(long_url, TS_CONTROL_URL_OK, long_url);
    long_url[TS_CONTROL_URL_MAX] = 'a';
    check_control_url(long_url, TS_CONTROL_URL_BAD, NULL);

    /* The server in use, however the prefs have it. */
    {
        ts_prefs p;

        memset(&p, 0, sizeof p);
        CHECK(!ts_prefs_uses_control_url(&p, TS_TAILSCALE_CONTROL_URL));
        p.control_url = "https://HS.example.com/";
        CHECK(ts_prefs_uses_control_url(&p, "https://hs.example.com"));
        CHECK(!ts_prefs_uses_control_url(&p, "https://hs.example.com/x"));
        CHECK(!ts_prefs_uses_control_url(&p, TS_TAILSCALE_CONTROL_URL));
        p.control_url = "";
        CHECK(ts_prefs_uses_control_url(&p, TS_TAILSCALE_CONTROL_URL));
        CHECK(!ts_prefs_uses_control_url(&p, "https://hs.example.com"));
        p.control_url = "https://login.tailscale.com/";
        CHECK(ts_prefs_uses_control_url(&p, TS_TAILSCALE_CONTROL_URL));
        p.control_url = "http://hs.example.com";
        CHECK(!ts_prefs_uses_control_url(&p, "https://hs.example.com"));
        CHECK(ts_prefs_uses_control_url(&p, "http://hs.example.com"));
    }

    check_edit(ts_prefs_edit_control_url("https://headscale.example.com"),
               "{\"ControlURL\":\"https://headscale.example.com\",\"ControlURLSet\":true}");
    check_edit(ts_prefs_edit_control_url(TS_TAILSCALE_CONTROL_URL),
               "{\"ControlURL\":\"https://controlplane.tailscale.com\",\"ControlURLSet\":true}");
}

static void test_admin_console(void)
{
    static const char *const tailscale[] = {
        "",
        "https://controlplane.tailscale.com",
        "https://controlplane.tailscale.com/",
        "https://login.tailscale.com",
        "https://login.tailscale.com/",
    };
    static const char *const others[] = {
        "https://hs.example.com",
        "https://controlplane.tailscale.com//",
        "https://controlplane.tailscale.com.example.com",
        "https://controlplane.tailscale.co",
        "http://controlplane.tailscale.com",
        "https://login.tailscale.com/admin",
        "HTTPS://LOGIN.TAILSCALE.COM",
        "/",
    };
    ts_prefs p;

    memset(&p, 0, sizeof p);
    CHECK(ts_prefs_admin_console_url(&p) == NULL && !ts_prefs_tailscale_control(&p));
    for (size_t i = 0; i < sizeof tailscale / sizeof tailscale[0]; i++) {
        p.control_url = (char *)tailscale[i];
        CHECK_STR(ts_prefs_admin_console_url(&p), "https://login.tailscale.com/admin/machines");
        CHECK(ts_prefs_tailscale_control(&p));
    }
    for (size_t i = 0; i < sizeof others / sizeof others[0]; i++) {
        p.control_url = (char *)others[i];
        CHECK(ts_prefs_admin_console_url(&p) == NULL && !ts_prefs_tailscale_control(&p));
    }
}

static void test_is_mullvad(void)
{
    ts_peer p;

    memset(&p, 0, sizeof p);
    p.dns_name = "se-sto-wg-001.mullvad.ts.net";
    p.exit_node_option = true;
    CHECK(ts_peer_is_mullvad(&p));
    p.exit_node_option = false;
    CHECK(!ts_peer_is_mullvad(&p));
    p.exit_node_option = true;
    p.dns_name = "mullvad.ts.net.example.com";
    CHECK(!ts_peer_is_mullvad(&p));
    p.dns_name = "";
    CHECK(!ts_peer_is_mullvad(&p));
}

/* The index of the node with this ID in the status's mullvad, or SIZE_MAX. */
static size_t mullvad_node(const ts_status *s, const char *id)
{
    for (size_t i = 0; i < s->n_mullvad; i++) {
        if (strcmp(s->mullvad[i].id, id) == 0)
            return i;
    }
    return SIZE_MAX;
}

/* Checks a city: its name, the ID of the node choosing it uses, and how many nodes it has. */
static void check_city(const ts_status *s, const ts_mullvad_city *city, const char *name,
                       const char *node, size_t n_nodes)
{
    CHECK_STR(city->name, name);
    CHECK(city->node < s->n_mullvad && strcmp(s->mullvad[city->node].id, node) == 0);
    CHECK(city->n_nodes == n_nodes);
}

static void test_mullvad_fixture(void)
{
    static const char *const countries[] = {"Germany", "Japan", "Sweden", "Switzerland", "USA"};
    static const size_t n_cities[] = {2, 1, 2, 1, 2};
    ts_mullvad_list list;
    ts_status s;
    size_t stockholm_002;

    load_status(&s);
    CHECK(s.n_mullvad == 10);
    CHECK(mullvad_node(&s, "nMullvad9CNTRL") < s.n_mullvad);
    if (mullvad_node(&s, "nMullvad9CNTRL") < s.n_mullvad) {
        const ts_location *loc = &s.mullvad[mullvad_node(&s, "nMullvad9CNTRL")].location;

        CHECK_STR(loc->country, "Sweden");
        CHECK_STR(loc->city_code, "STO");
        CHECK(loc->priority == 100);
    }
    CHECK(mullvad_node(&s, "nMullvad18CNTRL") < s.n_mullvad &&
          s.mullvad[mullvad_node(&s, "nMullvad18CNTRL")].location.priority == 0);
    CHECK_STR(peer(&s, "nLaptop2CNTRL")->location.country, "");

    /* The prefs' exit node, Amsterdam, isn't Mullvad's. */
    CHECK(ts_mullvad_build(&s, "nExit3CNTRL", &list));
    CHECK(list.n_countries == 5 && list.n_cities == 8);
    for (size_t i = 0; i < list.n_countries && i < 5; i++) {
        CHECK_STR(list.countries[i].name, countries[i]);
        CHECK(list.countries[i].n_cities == n_cities[i]);
        CHECK(list.countries[i].in_use_city == TS_MULLVAD_NONE);
    }
    for (size_t i = 0; i < list.n_cities; i++)
        CHECK(list.cities[i].in_use_node == TS_MULLVAD_NONE);
    if (list.n_cities == 8) {
        check_city(&s, &list.cities[0], "Berlin", "nMullvad14CNTRL", 1);
        /* the higher priority */
        check_city(&s, &list.cities[1], "Frankfurt", "nMullvad13CNTRL", 2);
        check_city(&s, &list.cities[2], "Tokyo", "nMullvad16CNTRL", 1);
        check_city(&s, &list.cities[3], "Gothenburg", "nMullvad11CNTRL", 1);
        /* online, though its other node has the higher priority */
        check_city(&s, &list.cities[4], "Stockholm", "nMullvad9CNTRL", 2);
        /* offline, as none of its nodes is online */
        check_city(&s, &list.cities[5], "Zurich", "nMullvad15CNTRL", 1);
        check_city(&s, &list.cities[6], "New York", "nMullvad17CNTRL", 1);
        check_city(&s, &list.cities[7], "Seattle", "nMullvad18CNTRL", 1);
        CHECK(list.countries[2].first_city == 3 && list.countries[4].first_city == 6);
    }
    ts_mullvad_clear(&list);
    CHECK(list.countries == NULL && list.cities == NULL && list.n_countries == 0 && list.n_cities == 0);

    /* The prefs naming one of Mullvad's: its city is in use, though choosing it uses another. */
    stockholm_002 = mullvad_node(&s, "nMullvad10CNTRL");
    CHECK(ts_mullvad_build(&s, "nMullvad10CNTRL", &list));
    if (list.n_cities == 8 && stockholm_002 < s.n_mullvad) {
        CHECK(list.countries[2].in_use_city == 4);
        CHECK(list.cities[4].in_use_node == stockholm_002);
        CHECK_STR(s.mullvad[list.cities[4].node].id, "nMullvad9CNTRL");
        CHECK(list.countries[0].in_use_city == TS_MULLVAD_NONE);
    }
    ts_mullvad_clear(&list);

    /* The status's exit node comes before the prefs'. */
    if (mullvad_node(&s, "nMullvad16CNTRL") < s.n_mullvad)
        s.mullvad[mullvad_node(&s, "nMullvad16CNTRL")].exit_node = true;
    CHECK(ts_mullvad_build(&s, "nMullvad10CNTRL", &list));
    if (list.n_cities == 8) {
        CHECK(list.countries[1].in_use_city == 2 &&
              list.cities[2].in_use_node == mullvad_node(&s, "nMullvad16CNTRL"));
        CHECK(list.countries[2].in_use_city == TS_MULLVAD_NONE &&
              list.cities[4].in_use_node == TS_MULLVAD_NONE);
    }
    ts_mullvad_clear(&list);
    ts_status_clear(&s);
}

static ts_peer mullvad_peer(const char *id, const char *country, const char *country_code,
                            const char *city, const char *city_code, int64_t priority, bool online)
{
    ts_peer p;

    memset(&p, 0, sizeof p);
    p.id = (char *)id;
    p.name = (char *)id;
    p.dns_name = (char *)id;
    p.location.country = (char *)country;
    p.location.country_code = (char *)country_code;
    p.location.city = (char *)city;
    p.location.city_code = (char *)city_code;
    p.location.priority = priority;
    p.online = online;
    p.exit_node_option = true;
    return p;
}

static void test_mullvad_list(void)
{
    ts_peer nodes[] = {
        mullvad_peer("h", "USA", "US", "Seattle", "SEA", 0, true),
        mullvad_peer("b", "Ukraine", "UA", "Kyiv", "IEV", 0, true),
        mullvad_peer("c", "", "XX", "", "QQQ", 0, true),
        mullvad_peer("d", "", "", "", "", 0, true),
        mullvad_peer("e", "", "", "", "", 0, false),
        mullvad_peer("f", "UK", "GB", "Birmingham", "BHX", 0, true),
        mullvad_peer("g", "USA", "US", "Birmingham", "BHM", 0, true),
        mullvad_peer("a", "USA", "US", "Seattle", "SEA", 0, true),
        mullvad_peer("i", "Sweden", "", "Stockholm", "", 5, false),
        mullvad_peer("j", "Sweden", "", "Stockholm", "", 1, false),
    };
    ts_peer twins[] = {
        mullvad_peer("t1", "Aland", "AX", "Mariehamn", "MHQ", 0, true),
        mullvad_peer("t2", "Finland", "FI", "Mariehamn", "MHQ", 0, true),
    };
    ts_peer namesakes[] = {
        mullvad_peer("k1", "", "", "", "", 0, true),
        mullvad_peer("k2", "", "", "", "", 0, true),
    };
    /* Ignoring case, Ukraine comes before USA. */
    static const char *const countries[] = {"Other", "Sweden", "UK", "Ukraine", "USA", "XX"};
    ts_mullvad_list list;
    ts_status s;

    /* Seattle's two, equal, go by MagicDNS name, which orders them the other way from their IDs. */
    nodes[0].dns_name = (char *)"us-sea-wg-001.mullvad.ts.net";
    nodes[7].dns_name = (char *)"us-sea-wg-002.mullvad.ts.net";
    memset(&s, 0, sizeof s);
    CHECK(ts_mullvad_build(&s, "a", &list));
    CHECK(list.n_countries == 0 && list.countries == NULL && list.n_cities == 0 && list.cities == NULL);

    s.mullvad = nodes;
    s.n_mullvad = sizeof nodes / sizeof nodes[0];
    CHECK(ts_mullvad_build(&s, "g", &list));
    CHECK(list.n_countries == 6 && list.n_cities == 8);
    for (size_t i = 0; i < list.n_countries && i < 6; i++)
        CHECK_STR(list.countries[i].name, countries[i]);
    if (list.n_countries == 6 && list.n_cities == 8) {
        /* without a city, each node a city of its own, named after it */
        CHECK(list.countries[0].n_cities == 2);
        check_city(&s, &list.cities[0], "d", "d", 1);
        check_city(&s, &list.cities[1], "e", "e", 1);
        /* without codes, by names; both offline, the higher priority */
        check_city(&s, &list.cities[2], "Stockholm", "i", 2);
        check_city(&s, &list.cities[3], "Birmingham", "f", 1);
        check_city(&s, &list.cities[4], "Kyiv", "b", 1);
        /* a city of the same name elsewhere stays apart; equal nodes by MagicDNS name */
        CHECK(list.countries[4].n_cities == 2 && list.countries[4].first_city == 5);
        check_city(&s, &list.cities[5], "Birmingham", "g", 1);
        check_city(&s, &list.cities[6], "Seattle", "h", 2);
        check_city(&s, &list.cities[7], "QQQ", "c", 1);
        /* in use, by the prefs */
        CHECK(list.countries[4].in_use_city == 5 && list.cities[5].in_use_node == 6);
        CHECK(list.countries[2].in_use_city == TS_MULLVAD_NONE &&
              list.cities[3].in_use_node == TS_MULLVAD_NONE);
    }
    ts_mullvad_clear(&list);

    CHECK(ts_mullvad_build(&s, NULL, &list));
    for (size_t i = 0; i < list.n_countries; i++)
        CHECK(list.countries[i].in_use_city == TS_MULLVAD_NONE);
    ts_mullvad_clear(&list);
    CHECK(ts_mullvad_build(&s, "", &list));
    for (size_t i = 0; i < list.n_countries; i++)
        CHECK(list.countries[i].in_use_city == TS_MULLVAD_NONE);
    ts_mullvad_clear(&list);

    /* A city of the same name and code in the next country is another. */
    s.mullvad = twins;
    s.n_mullvad = sizeof twins / sizeof twins[0];
    CHECK(ts_mullvad_build(&s, "t2", &list));
    CHECK(list.n_countries == 2 && list.n_cities == 2);
    if (list.n_countries == 2 && list.n_cities == 2) {
        CHECK(list.countries[0].n_cities == 1 && list.countries[0].in_use_city == TS_MULLVAD_NONE);
        CHECK(list.countries[1].first_city == 1 && list.countries[1].n_cities == 1);
        CHECK(list.countries[1].in_use_city == 1 && list.cities[1].in_use_node == 1);
    }
    ts_mullvad_clear(&list);

    /* Nodes without a city are cities of their own, even of one name. */
    namesakes[0].name = namesakes[1].name = (char *)"k";
    s.mullvad = namesakes;
    s.n_mullvad = sizeof namesakes / sizeof namesakes[0];
    CHECK(ts_mullvad_build(&s, NULL, &list));
    CHECK(list.n_countries == 1 && list.n_cities == 2);
    for (size_t i = 0; i < list.n_cities; i++) {
        CHECK_STR(list.cities[i].name, "k");
        CHECK(list.cities[i].n_nodes == 1 && list.cities[i].node == i);
    }
    ts_mullvad_clear(&list);

    /* A stable ID listed twice is listed once, as ts_status_lists_first takes it. */
    {
        ts_peer listed[] = {
            mullvad_peer("m1", "Sweden", "SE", "Stockholm", "STO", 0, true),
            mullvad_peer("m1", "Germany", "DE", "Berlin", "BER", 0, true),
            mullvad_peer("n1", "Japan", "JP", "Tokyo", "TYO", 0, true),
            mullvad_peer("m2", "Germany", "DE", "Frankfurt", "FRA", 0, true),
            mullvad_peer("m2", "USA", "US", "Seattle", "SEA", 0, true),
        };
        ts_peer plain = {.id = "n1", .name = "gateway", .dns_name = "gateway.example.ts.net",
                         .exit_node_option = true};
        ts_peer in_use = mullvad_peer("m2", "USA", "US", "Seattle", "SEA", 0, true);

        /* Stockholm and Berlin share m1: Stockholm, listed first. */
        in_use.dns_name = (char *)"us-sea-wg-001.mullvad.ts.net";
        in_use.exit_node = true;
        listed[4] = in_use;
        memset(&s, 0, sizeof s);
        s.mullvad = listed;
        s.n_mullvad = 2;
        CHECK(ts_mullvad_build(&s, "m1", &list));
        CHECK(list.n_countries == 1 && list.n_cities == 1);
        if (list.n_cities == 1) {
            CHECK_STR(list.countries[0].name, "Sweden");
            check_city(&s, &list.cities[0], "Stockholm", "m1", 1);
            CHECK(list.cities[0].node == 0 && list.cities[0].in_use_node == 0);
        }
        ts_mullvad_clear(&list);

        /* Tokyo's n1 is a plain peer's: left out, and, the exit node in use by the prefs, no
         * city in use. With every node left out, no countries or cities. */
        s.peers = &plain;
        s.n_peers = 1;
        s.mullvad = &listed[2];
        s.n_mullvad = 1;
        CHECK(ts_mullvad_build(&s, "n1", &list));
        CHECK(list.n_countries == 0 && list.n_cities == 0);
        ts_mullvad_clear(&list);
        s.mullvad = listed;
        s.n_mullvad = 3;
        CHECK(ts_mullvad_build(&s, "n1", &list));
        CHECK(list.n_countries == 1 && list.n_cities == 1);
        if (list.n_countries == 1)
            CHECK(list.countries[0].in_use_city == TS_MULLVAD_NONE &&
                  list.cities[0].in_use_node == TS_MULLVAD_NONE);
        ts_mullvad_clear(&list);

        /* The node in use, among the peers too, after another with its ID: Seattle, in use. */
        s.peers = &in_use;
        s.n_peers = 1;
        s.mullvad = &listed[3];
        s.n_mullvad = 2;
        CHECK(ts_mullvad_build(&s, NULL, &list));
        CHECK(list.n_countries == 1 && list.n_cities == 1);
        if (list.n_countries == 1 && list.n_cities == 1) {
            CHECK_STR(list.countries[0].name, "USA");
            CHECK(list.cities[0].node == 1 && list.cities[0].in_use_node == 1);
            CHECK(list.countries[0].in_use_city == 0);
        }
        ts_mullvad_clear(&list);
    }
}

/* Builds a list of nodes and checks its countries' names and number of cities. */
static void build_countries(ts_status *s, ts_peer *nodes, size_t n, ts_mullvad_list *list,
                            const char *const *countries, const size_t *n_cities, size_t n_countries)
{
    s->mullvad = nodes;
    s->n_mullvad = n;
    CHECK(ts_mullvad_build(s, NULL, list));
    CHECK(list->n_countries == n_countries);
    for (size_t i = 0; i < list->n_countries && i < n_countries; i++) {
        CHECK_STR(list->countries[i].name, countries[i]);
        CHECK(list->countries[i].n_cities == n_cities[i]);
    }
}

/* A country is told apart by its name and code together, and a city within its country likewise. */
static void test_mullvad_names_and_codes(void)
{
    /* One name, two codes; the code's first two nodes, apart. */
    ts_peer portland[] = {
        mullvad_peer("p1", "USA", "US", "Portland", "PDX", 10, true),
        mullvad_peer("p2", "USA", "US", "Portland", "PWM", 5, true),
        mullvad_peer("p3", "USA", "US", "Portland", "PDX", 1, true),
    };
    /* One code, two names. */
    ts_peer renamed[] = {
        mullvad_peer("r1", "USA", "US", "Portland", "PDX", 0, true),
        mullvad_peer("r2", "USA", "US", "Portland, OR", "PDX", 0, true),
    };
    /* Two countries of one name, whose cities' names interleave. */
    ts_peer georgia[] = {
        mullvad_peer("g1", "Georgia", "GE", "Batumi", "BUS", 0, true),
        mullvad_peer("g2", "Georgia", "US", "Columbus", "CSG", 0, true),
        mullvad_peer("g3", "Georgia", "GE", "Tbilisi", "TBS", 0, true),
    };
    /* Two names of one country code. */
    ts_peer sweden[] = {
        mullvad_peer("s1", "Sweden", "SE", "Stockholm", "STO", 0, true),
        mullvad_peer("s2", "Sverige", "SE", "Malmo", "MMX", 0, true),
    };
    /* Cities, too, by name ignoring case. */
    ts_peer germany[] = {
        mullvad_peer("b1", "Germany", "DE", "Berlin", "BER", 0, true),
        mullvad_peer("a1", "Germany", "DE", "aachen", "AAH", 0, true),
    };
    /* Names that differ only in case, the code's first two nodes apart. */
    ts_peer paris[] = {
        mullvad_peer("f1", "France", "FR", "Paris", "PAR", 5, true),
        mullvad_peer("f2", "France", "FR", "paris", "PAR", 3, true),
        mullvad_peer("f3", "France", "FR", "Paris", "PAR", 1, true),
    };
    static const char *const usa[] = {"USA"}, *const georgias[] = {"Georgia", "Georgia"},
                             *const swedens[] = {"Sverige", "Sweden"}, *const france[] = {"France"},
                             *const germanys[] = {"Germany"};
    static const size_t two[] = {2}, georgia_cities[] = {2, 1}, one_each[] = {1, 1};
    ts_mullvad_list list;
    ts_status s;

    memset(&s, 0, sizeof s);
    build_countries(&s, portland, 3, &list, usa, two, 1);
    if (list.n_cities == 2) {
        check_city(&s, &list.cities[0], "Portland", "p1", 2);
        check_city(&s, &list.cities[1], "Portland", "p2", 1);
    }
    ts_mullvad_clear(&list);

    build_countries(&s, renamed, 2, &list, usa, two, 1);
    if (list.n_cities == 2) {
        check_city(&s, &list.cities[0], "Portland", "r1", 1);
        check_city(&s, &list.cities[1], "Portland, OR", "r2", 1);
    }
    ts_mullvad_clear(&list);

    build_countries(&s, georgia, 3, &list, georgias, georgia_cities, 2);
    if (list.n_cities == 3) {
        check_city(&s, &list.cities[0], "Batumi", "g1", 1);
        check_city(&s, &list.cities[1], "Tbilisi", "g3", 1);
        check_city(&s, &list.cities[2], "Columbus", "g2", 1);
    }
    ts_mullvad_clear(&list);

    build_countries(&s, sweden, 2, &list, swedens, one_each, 2);
    if (list.n_cities == 2) {
        check_city(&s, &list.cities[0], "Malmo", "s2", 1);
        check_city(&s, &list.cities[1], "Stockholm", "s1", 1);
    }
    ts_mullvad_clear(&list);

    build_countries(&s, germany, 2, &list, germanys, two, 1);
    if (list.n_cities == 2) {
        check_city(&s, &list.cities[0], "aachen", "a1", 1);
        check_city(&s, &list.cities[1], "Berlin", "b1", 1);
    }
    ts_mullvad_clear(&list);

    build_countries(&s, paris, 3, &list, france, two, 1);
    if (list.n_cities == 2) {
        check_city(&s, &list.cities[0], "Paris", "f1", 2);
        check_city(&s, &list.cities[1], "paris", "f2", 1);
    }
    ts_mullvad_clear(&list);
}

static void test_sidebar(void)
{
    /* NULL for this device's row and for Mullvad's, last among the exit nodes. */
    static const char *const order[] = {
        NULL, "backup-exit", "exit-amsterdam", NULL,
        "Caf\xc3\xa9\xe2\x80\x99s <b>&amp; \"quoted\" \xe4\xb8\xad \xf0\x9f\x98\x80",
        "home-router", "laptop", "pixel",
    };
    static const ts_section sections[] = {
        TS_SECTION_SELF,   TS_SECTION_EXIT_NODES, TS_SECTION_EXIT_NODES, TS_SECTION_EXIT_NODES,
        TS_SECTION_ONLINE, TS_SECTION_ONLINE,     TS_SECTION_ONLINE,     TS_SECTION_OFFLINE,
    };
    ts_status s;
    ts_sidebar_entry rows[9];
    ts_peer twins[2];
    size_t n;

    load_status(&s);
    CHECK(s.n_peers == 6 && s.n_mullvad == 10);
    n = ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, 9);
    CHECK(n == 8);
    for (size_t i = 0; i < n && i < 8; i++) {
        CHECK(rows[i].section == sections[i]);
        if (i == 0)
            CHECK(rows[i].peer == TS_SIDEBAR_SELF);
        else if (i == 3)
            CHECK(rows[i].peer == TS_SIDEBAR_MULLVAD);
        else
            CHECK(rows[i].peer < s.n_peers && strcmp(s.peers[rows[i].peer].name, order[i]) == 0);
    }
    /* Cut short, the rows keep their order, Mullvad's last among the exit nodes; with the fixture,
     * whose first peer tailscaled lists isn't an exit node, the last row makes way for it once
     * there's room for more than this device's. */
    for (size_t cap = 0; cap <= 8; cap++) {
        bool mullvad = false;

        n = ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, cap);
        CHECK(n == cap);
        CHECK(n == 0 || rows[0].peer == TS_SIDEBAR_SELF);
        for (size_t i = 0; i < n; i++)
            mullvad = mullvad || rows[i].peer == TS_SIDEBAR_MULLVAD;
        CHECK(mullvad == (cap >= 2));
        for (size_t i = 1; i < n; i++) {
            CHECK(rows[i - 1].section <= rows[i].section);
            CHECK(rows[i - 1].peer != TS_SIDEBAR_MULLVAD || rows[i].section > TS_SECTION_EXIT_NODES);
            CHECK(rows[i].peer == TS_SIDEBAR_MULLVAD ? rows[i].section == TS_SECTION_EXIT_NODES
                                                     : rows[i].peer < s.n_peers);
        }
    }

    s.have_self = false;
    n = ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, 9);
    CHECK(n == 7 && rows[0].section == TS_SECTION_EXIT_NODES && rows[2].peer == TS_SIDEBAR_MULLVAD);
    s.have_self = true;
    ts_status_clear(&s);

    /* Equal names are ordered by stable ID. */
    memset(&s, 0, sizeof s);
    memset(twins, 0, sizeof twins);
    twins[0].name = "Twin";
    twins[0].id = "n2";
    twins[0].online = true;
    twins[1].name = "twin";
    twins[1].id = "n1";
    twins[1].online = true;
    s.peers = twins;
    s.n_peers = 2;
    n = ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, 8);
    CHECK(n == 2 && rows[0].peer == 1 && rows[1].peer == 0);
    /* A stable ID listed twice gets one row, the first peer's, as ts_status_find_peer gives, though
     * the later one's name comes first. */
    twins[0].id = "n1";
    n = ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, 8);
    CHECK(n == 1 && rows[0].peer == 0 && ts_status_find_peer(&s, "n1") == &twins[0]);
    twins[0].id = "n2";

    /* With no exit node but Mullvad's, their row comes before the devices online. */
    s.n_mullvad = 1;
    n = ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, 8);
    CHECK(n == 3 && rows[0].peer == TS_SIDEBAR_MULLVAD && rows[0].section == TS_SECTION_EXIT_NODES);
    CHECK(rows[1].peer == 1 && rows[2].peer == 0);

    /* With nothing after the exit nodes, Mullvad's row is last: this device alone, or with exit nodes
     * alone; cut short before it, it's left out. */
    s.have_self = true;
    s.n_peers = 0;
    n = ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, 8);
    CHECK(n == 2 && rows[0].peer == TS_SIDEBAR_SELF && rows[1].peer == TS_SIDEBAR_MULLVAD);
    twins[0].exit_node_option = twins[1].exit_node_option = true;
    s.n_peers = 2;
    n = ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, 8);
    CHECK(n == 4 && rows[1].peer == 1 && rows[2].peer == 0 && rows[3].peer == TS_SIDEBAR_MULLVAD);
    CHECK(rows[1].section == TS_SECTION_EXIT_NODES && rows[3].section == TS_SECTION_EXIT_NODES);
    CHECK(ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, 3) == 3 && rows[2].peer == 0);

    CHECK_STR(ts_section_title(TS_SECTION_SELF), "This Device");
    CHECK_STR(ts_section_title(TS_SECTION_EXIT_NODES), "Exit Nodes");
    CHECK_STR(ts_section_title(TS_SECTION_SERVICES), "Services");
    CHECK(ts_section_title(TS_SECTION_ONLINE) == NULL);
    CHECK(ts_section_title(TS_SECTION_OFFLINE) == NULL);
}

/* The Automatic choice leads the exit nodes, then the one recommended: a peer's own row, or a row of
 * its own for one of Mullvad's the status lists apart. */
static void test_sidebar_recommended(void)
{
    /* A device that isn't an exit node, this one, or none known. */
    static const char *const others[] = {"nLaptop2CNTRL", "nSelf1CNTRL", "nosuch", ""};
    ts_status s;
    ts_sidebar_entry rows[12];
    ts_peer offline;
    size_t n, frankfurt = SIZE_MAX;

    load_status(&s);
    for (size_t i = 0; i < s.n_mullvad; i++) {
        if (strcmp(s.mullvad[i].id, "nMullvad13CNTRL") == 0)
            frankfurt = i;
    }
    CHECK(frankfurt < s.n_mullvad);
    /* One of the tailnet's own: exit-amsterdam goes first, before backup-exit, whose name comes
     * first. */
    n = ts_sidebar_build(&s, NULL, NULL, "nExit3CNTRL", true, rows, 12);
    CHECK(n == 9);
    CHECK(rows[0].peer == TS_SIDEBAR_SELF && !rows[0].recommended);
    CHECK(rows[1].peer == TS_SIDEBAR_AUTOMATIC && rows[1].section == TS_SECTION_EXIT_NODES);
    CHECK(rows[2].peer < s.n_peers && strcmp(s.peers[rows[2].peer].id, "nExit3CNTRL") == 0 &&
          rows[2].recommended);
    CHECK(rows[3].peer < s.n_peers && strcmp(s.peers[rows[3].peer].id, "nBackup4CNTRL") == 0 &&
          !rows[3].recommended);
    CHECK(rows[4].peer == TS_SIDEBAR_MULLVAD && rows[5].section == TS_SECTION_ONLINE);
    for (size_t i = 0; i < n; i++)
        CHECK(rows[i].recommended == (i == 2));
    /* One of Mullvad's: a row of its own, marked so, after the Automatic choice. */
    n = ts_sidebar_build(&s, NULL, NULL, "nMullvad13CNTRL", true, rows, 12);
    CHECK(n == 10);
    CHECK(rows[1].peer == TS_SIDEBAR_AUTOMATIC);
    CHECK(rows[2].peer == TS_SIDEBAR_MULLVAD_NODE && rows[2].node == frankfurt &&
          rows[2].recommended && rows[2].section == TS_SECTION_EXIT_NODES);
    CHECK(rows[3].peer < s.n_peers && strcmp(s.peers[rows[3].peer].name, "backup-exit") == 0);
    CHECK(rows[5].peer == TS_SIDEBAR_MULLVAD);
    /* Without the Automatic choice. */
    n = ts_sidebar_build(&s, NULL, NULL, "nMullvad13CNTRL", false, rows, 12);
    CHECK(n == 9 && rows[1].peer == TS_SIDEBAR_MULLVAD_NODE && rows[4].peer == TS_SIDEBAR_MULLVAD);
    /* Recommending another kind of device marks nothing. */
    for (size_t k = 0; k < sizeof others / sizeof others[0]; k++) {
        n = ts_sidebar_build(&s, NULL, NULL, others[k], true, rows, 12);
        CHECK(n == 9 && rows[1].peer == TS_SIDEBAR_AUTOMATIC);
        for (size_t i = 0; i < n; i++)
            CHECK(!rows[i].recommended && rows[i].peer != TS_SIDEBAR_MULLVAD_NODE);
    }
    /* Cut short, the rows keep their order. */
    for (size_t cap = 0; cap <= 10; cap++) {
        n = ts_sidebar_build(&s, NULL, NULL, "nMullvad13CNTRL", true, rows, cap);
        CHECK(n == cap);
        CHECK(cap < 2 || rows[1].peer == TS_SIDEBAR_AUTOMATIC);
        CHECK(cap < 3 || rows[2].peer == TS_SIDEBAR_MULLVAD_NODE);
        for (size_t i = 1; i < n; i++)
            CHECK(rows[i - 1].section <= rows[i].section);
    }
    ts_status_clear(&s);

    /* With no exit node to choose from, no Automatic choice: this device and an offline one. */
    memset(&s, 0, sizeof s);
    memset(&offline, 0, sizeof offline);
    offline.name = "box";
    offline.id = "n1";
    s.have_self = true;
    s.peers = &offline;
    s.n_peers = 1;
    n = ts_sidebar_build(&s, NULL, NULL, "n1", true, rows, 12);
    CHECK(n == 2 && rows[0].peer == TS_SIDEBAR_SELF && rows[1].peer == 0 && !rows[1].recommended);
    /* One that offers, offline, gets it, and is marked. */
    offline.exit_node_option = true;
    n = ts_sidebar_build(&s, NULL, NULL, "n1", true, rows, 12);
    CHECK(n == 3 && rows[1].peer == TS_SIDEBAR_AUTOMATIC && rows[2].peer == 0 && rows[2].recommended);
    /* Mullvad's alone are enough. */
    offline.exit_node_option = false;
    s.n_mullvad = 1;
    s.mullvad = &offline;
    n = ts_sidebar_build(&s, NULL, NULL, NULL, true, rows, 12);
    CHECK(n == 4 && rows[1].peer == TS_SIDEBAR_AUTOMATIC && rows[2].peer == TS_SIDEBAR_MULLVAD &&
          rows[3].peer == 0);
}

/* The services' rows come after the exit nodes and Mullvad's row, in their list's order. */
static void test_sidebar_services(void)
{
    /* NULL for this device's row, Mullvad's and the services'. */
    static const char *const order[] = {
        NULL, "backup-exit", "exit-amsterdam", NULL, NULL, NULL, NULL,
        "Caf\xc3\xa9\xe2\x80\x99s <b>&amp; \"quoted\" \xe4\xb8\xad \xf0\x9f\x98\x80",
        "home-router", "laptop", "pixel",
    };
    static const ts_section sections[] = {
        TS_SECTION_SELF,     TS_SECTION_EXIT_NODES, TS_SECTION_EXIT_NODES, TS_SECTION_EXIT_NODES,
        TS_SECTION_SERVICES, TS_SECTION_SERVICES,   TS_SECTION_SERVICES,   TS_SECTION_ONLINE,
        TS_SECTION_ONLINE,   TS_SECTION_ONLINE,     TS_SECTION_OFFLINE,
    };
    ts_service named[3] = {{.name = "svc:a"}, {.name = "svc:b"}, {.name = "svc:c"}};
    ts_services three = {named, 3}, two = {named, 2}, one = {named, 1};
    ts_status s;
    ts_sidebar_entry rows[12];
    ts_peer peers[2];
    size_t n;

    load_status(&s);
    n = ts_sidebar_build(&s, &three, NULL, NULL, false, rows, 12);
    CHECK(n == 11);
    for (size_t i = 0; i < n && i < 11; i++) {
        CHECK(rows[i].section == sections[i]);
        if (i == 0)
            CHECK(rows[i].peer == TS_SIDEBAR_SELF);
        else if (i == 3)
            CHECK(rows[i].peer == TS_SIDEBAR_MULLVAD);
        else if (i >= 4 && i <= 6)
            CHECK(rows[i].peer == TS_SIDEBAR_SERVICE && rows[i].service == i - 4);
        else
            CHECK(rows[i].peer < s.n_peers && strcmp(s.peers[rows[i].peer].name, order[i]) == 0);
    }
    /* Cut short, the rows keep their order, the services' indexes counting up from 0 after
     * Mullvad's row. The fixture's exit nodes are among the first three peers tailscaled lists, so
     * from five rows on the services follow Mullvad's, each taking the last device's place. */
    for (size_t cap = 0; cap <= 11; cap++) {
        size_t services = 0;

        n = ts_sidebar_build(&s, &three, NULL, NULL, false, rows, cap);
        CHECK(n == cap);
        for (size_t i = 0; i < n; i++) {
            if (rows[i].peer != TS_SIDEBAR_SERVICE)
                continue;
            CHECK(rows[i].section == TS_SECTION_SERVICES && rows[i].service == services);
            CHECK(i > 0 && (rows[i - 1].peer == TS_SIDEBAR_MULLVAD ||
                            rows[i - 1].peer == TS_SIDEBAR_SERVICE));
            services++;
        }
        for (size_t i = 1; i < n; i++)
            CHECK(rows[i - 1].section <= rows[i].section);
        CHECK(services == (cap < 5 ? 0 : cap - 4 < 3 ? cap - 4 : 3));
    }
    ts_status_clear(&s);

    /* Without exit nodes, the services come after this device, else first. */
    memset(&s, 0, sizeof s);
    memset(peers, 0, sizeof peers);
    peers[0].name = "online";
    peers[0].id = "n1";
    peers[0].online = true;
    peers[1].name = "offline";
    peers[1].id = "n2";
    s.peers = peers;
    s.n_peers = 2;
    n = ts_sidebar_build(&s, &two, NULL, NULL, false, rows, 12);
    CHECK(n == 4 && rows[0].peer == TS_SIDEBAR_SERVICE && rows[0].service == 0);
    CHECK(rows[1].peer == TS_SIDEBAR_SERVICE && rows[1].service == 1);
    CHECK(rows[2].peer == 0 && rows[2].section == TS_SECTION_ONLINE);
    CHECK(rows[3].peer == 1 && rows[3].section == TS_SECTION_OFFLINE);
    s.have_self = true;
    n = ts_sidebar_build(&s, &two, NULL, NULL, false, rows, 12);
    CHECK(n == 5 && rows[0].peer == TS_SIDEBAR_SELF && rows[1].peer == TS_SIDEBAR_SERVICE &&
          rows[2].peer == TS_SIDEBAR_SERVICE && rows[3].peer == 0 && rows[4].peer == 1);
    /* Cut short before them, they're left out; within them, the last ones are. */
    n = ts_sidebar_build(&s, &two, NULL, NULL, false, rows, 1);
    CHECK(n == 1 && rows[0].peer == TS_SIDEBAR_SELF);
    n = ts_sidebar_build(&s, &two, NULL, NULL, false, rows, 2);
    CHECK(n == 2 && rows[1].peer == TS_SIDEBAR_SERVICE && rows[1].service == 0);
    CHECK(ts_sidebar_build(&s, &two, NULL, NULL, false, rows, 0) == 0);
    /* Alone. */
    s.n_peers = 0;
    n = ts_sidebar_build(&s, &one, NULL, NULL, false, rows, 12);
    CHECK(n == 2 && rows[1].peer == TS_SIDEBAR_SERVICE && rows[1].section == TS_SECTION_SERVICES);
}

/* What a row lists, for checks: "self", "mullvad", a service's name, or a peer's. */
static const char *row_name(const ts_status *s, const ts_services *services,
                            const ts_sidebar_entry *row)
{
    if (row->peer == TS_SIDEBAR_SELF)
        return "self";
    if (row->peer == TS_SIDEBAR_MULLVAD)
        return "mullvad";
    if (row->peer == TS_SIDEBAR_AUTOMATIC)
        return "automatic";
    if (row->peer == TS_SIDEBAR_MULLVAD_NODE)
        return s->mullvad[row->node].name;
    if (row->peer == TS_SIDEBAR_SERVICE)
        return services->services[row->service].name;
    return s->peers[row->peer].name;
}

/* Pinned devices and services come first in their sections, in the order pinned, ahead of the
 * others in their usual order; a pin of something the status doesn't list, or of this device,
 * changes nothing. Devices and services share one order. */
static void test_sidebar_pins(void)
{
    static const char *const pinned[] = {
        "nLaptop2CNTRL", "svc:c", "nGone9CNTRL", "nExit3CNTRL", "svc:gone", "nSelf1CNTRL",
        "svc:a", "nRouter5CNTRL", "nLaptop2CNTRL", "svc:c", "nPhone6CNTRL", "nMullvad9CNTRL",
    };
    static const char *const order[] = {
        "self", "exit-amsterdam", "backup-exit", "mullvad", "svc:c", "svc:a", "svc:b", "laptop",
        "home-router", "Caf\xc3\xa9\xe2\x80\x99s <b>&amp; \"quoted\" \xe4\xb8\xad \xf0\x9f\x98\x80",
        "pixel",
    };
    static const size_t places[] = {
        TS_PINS_NONE, 3, TS_PINS_NONE, TS_PINS_NONE, 1, 6, TS_PINS_NONE, 0, 7, TS_PINS_NONE, 10,
    };
    /* A search lists the pinned first, in the order pinned, then the others in this order. */
    static const size_t search[] = {6, 2, 7, 8, 1, 3, 9, 0, 4, 10, 5};
    ts_service named[3] = {{.name = "svc:a"}, {.name = "svc:b"}, {.name = "svc:c"}};
    ts_services three = {named, 3};
    ts_pins pins = {pinned, 12}, none = {NULL, 0};
    ts_sidebar_entry rows[12], unpinned[12];
    size_t searched[12];
    ts_status s;
    ts_peer twins[2];
    size_t n;

    load_status(&s);
    n = ts_sidebar_build(&s, &three, &pins, NULL, false, rows, 12);
    CHECK(n == 11);
    ts_sidebar_search_order(rows, n, searched);
    for (size_t i = 0; i < n && i < 11; i++) {
        CHECK_STR(row_name(&s, &three, &rows[i]), order[i]);
        CHECK(rows[i].pin == places[i]);
        CHECK(searched[i] == search[i]);
    }
    /* Cut short, each section still lists its pinned rows first, in the order pinned, and a search
     * all the pinned first, in that order, then the others as they are. */
    for (size_t cap = 0; cap <= 11; cap++) {
        size_t n_pinned = 0;

        n = ts_sidebar_build(&s, &three, &pins, NULL, false, rows, cap);
        CHECK(n == cap);
        for (size_t i = 1; i < n; i++) {
            CHECK(rows[i - 1].section <= rows[i].section);
            if (rows[i - 1].section == rows[i].section && rows[i].pin != TS_PINS_NONE)
                CHECK(rows[i - 1].pin < rows[i].pin);
        }
        ts_sidebar_search_order(rows, n, searched);
        for (size_t i = 0; i < n; i++)
            n_pinned += rows[i].pin != TS_PINS_NONE;
        for (size_t i = 0; i < n; i++) {
            CHECK(searched[i] < n && (rows[i].pin != TS_PINS_NONE) == (searched[i] < n_pinned));
            for (size_t j = i + 1; j < n; j++) {
                CHECK(searched[i] != searched[j]);
                if (rows[i].pin != TS_PINS_NONE && rows[j].pin != TS_PINS_NONE)
                    CHECK((searched[i] < searched[j]) == (rows[i].pin < rows[j].pin));
                else if (rows[i].pin == TS_PINS_NONE && rows[j].pin == TS_PINS_NONE)
                    CHECK(searched[i] < searched[j]);
            }
        }
    }
    /* No pins: as without any, and a search keeps the order. */
    n = ts_sidebar_build(&s, &three, &none, NULL, false, rows, 12);
    CHECK(n == 11 && ts_sidebar_build(&s, &three, NULL, NULL, false, unpinned, 12) == 11);
    ts_sidebar_search_order(rows, n, searched);
    for (size_t i = 0; i < n && i < 11; i++) {
        CHECK(rows[i].pin == TS_PINS_NONE && unpinned[i].pin == TS_PINS_NONE);
        CHECK(rows[i].peer == unpinned[i].peer && rows[i].service == unpinned[i].service);
        CHECK(searched[i] == i);
    }
    /* Services pinned with no services listed. */
    n = ts_sidebar_build(&s, NULL, &pins, NULL, false, rows, 12);
    CHECK(n == 8 && rows[4].peer < s.n_peers && rows[4].pin == 0);
    ts_status_clear(&s);

    /* Pinned, a device goes before one whose name comes first; a status that lists one stable ID
     * twice gives the first peer alone a row, in its place, as ts_status_find_peer gives it, and a
     * search lists it. */
    memset(&s, 0, sizeof s);
    memset(twins, 0, sizeof twins);
    twins[0].name = "Twin";
    twins[0].id = "n2";
    twins[0].online = true;
    twins[1].name = "twin";
    twins[1].id = "n1";
    twins[1].online = true;
    s.peers = twins;
    s.n_peers = 2;
    pins = (ts_pins){(const char *const[]){"n2"}, 1};
    n = ts_sidebar_build(&s, NULL, &pins, NULL, false, rows, 8);
    CHECK(n == 2 && rows[0].peer == 0 && rows[0].pin == 0 && rows[1].peer == 1 &&
          rows[1].pin == TS_PINS_NONE);
    twins[1].id = "n2";
    n = ts_sidebar_build(&s, NULL, &pins, NULL, false, rows, 8);
    CHECK(n == 1 && rows[0].peer == 0 && rows[0].pin == 0);
    ts_sidebar_search_order(rows, n, searched);
    CHECK(searched[0] == 0);
    ts_sidebar_search_order(rows, 0, searched);
}

/* The exit nodes, pinned and recommended, as the owner ordered them on card 85: Automatic, the one
 * recommended, the pinned in the order pinned, then the others by name, Mullvad's row last. One
 * both pinned and recommended shows once, where the recommended one goes, and a search lists it
 * among the pinned, in the order pinned. */
static void test_sidebar_recommended_pins(void)
{
    static const char *const exit_pinned[] = {"nExit3CNTRL"};
    static const char *const both_pinned[] = {"nExit3CNTRL", "nBackup4CNTRL"};
    static const char *const mullvad_pinned[] = {"nLaptop2CNTRL", "nMullvad13CNTRL", "nExit3CNTRL"};
    static const char *const exits[] = {"automatic", "de-fra-wg-002", "exit-amsterdam",
                                        "backup-exit", "mullvad"};
    ts_sidebar_entry rows[12];
    size_t searched[12], laptop = SIZE_MAX;
    ts_pins pins;
    ts_status s;
    size_t n;

    load_status(&s);
    /* One of Mullvad's recommended, and exit-amsterdam pinned: it comes after the recommended one,
     * before backup-exit, whose name comes first. */
    pins = (ts_pins){exit_pinned, 1};
    n = ts_sidebar_build(&s, NULL, &pins, "nMullvad13CNTRL", true, rows, 12);
    CHECK(n == 10);
    for (size_t i = 0; i < 5 && i + 1 < n; i++) {
        CHECK_STR(row_name(&s, NULL, &rows[i + 1]), exits[i]);
        CHECK(rows[i + 1].section == TS_SECTION_EXIT_NODES);
        CHECK(rows[i + 1].recommended == (i == 1));
    }
    CHECK(rows[2].pin == TS_PINS_NONE && rows[3].pin == 0 && rows[4].pin == TS_PINS_NONE);

    /* Both pinned, backup-exit second, and it recommended: it shows once, first, then
     * exit-amsterdam; a search lists them in the order pinned. */
    pins = (ts_pins){both_pinned, 2};
    n = ts_sidebar_build(&s, NULL, &pins, "nBackup4CNTRL", true, rows, 12);
    CHECK(n == 9);
    CHECK_STR(row_name(&s, NULL, &rows[1]), "automatic");
    CHECK_STR(row_name(&s, NULL, &rows[2]), "backup-exit");
    CHECK(rows[2].recommended && rows[2].pin == 1);
    CHECK_STR(row_name(&s, NULL, &rows[3]), "exit-amsterdam");
    CHECK(!rows[3].recommended && rows[3].pin == 0);
    CHECK_STR(row_name(&s, NULL, &rows[4]), "mullvad");
    ts_sidebar_search_order(rows, n, searched);
    CHECK(searched[3] == 0 && searched[2] == 1);

    /* One of Mullvad's, pinned and recommended: its own row keeps its place among the pinned. */
    pins = (ts_pins){mullvad_pinned, 3};
    n = ts_sidebar_build(&s, NULL, &pins, "nMullvad13CNTRL", true, rows, 12);
    CHECK(n == 10);
    CHECK(rows[2].peer == TS_SIDEBAR_MULLVAD_NODE && rows[2].recommended && rows[2].pin == 1);
    CHECK_STR(row_name(&s, NULL, &rows[3]), "exit-amsterdam");
    CHECK(rows[3].pin == 2);
    for (size_t i = 0; i < n; i++) {
        if (rows[i].peer < s.n_peers && strcmp(s.peers[rows[i].peer].id, "nLaptop2CNTRL") == 0)
            laptop = i;
    }
    CHECK(laptop < n && rows[laptop].section == TS_SECTION_ONLINE && rows[laptop].pin == 0);
    ts_sidebar_search_order(rows, n, searched);
    CHECK(laptop < n && searched[laptop] == 0 && searched[2] == 1 && searched[3] == 2);
    ts_status_clear(&s);
}

/* A device for the groups' tests: online, neither tagged nor an exit node, its stable ID its name. */
static ts_peer owned_device(char *name, char *owner, char *owner_name, int64_t user_id)
{
    ts_peer p;

    memset(&p, 0, sizeof p);
    p.id = name;
    p.name = name;
    p.owner = owner;
    p.owner_name = owner_name;
    p.user_id = user_id;
    p.online = true;
    return p;
}

/* Whether n rows are the same, field by field: their padding, which rows copied by assignment may
 * not keep, aside. */
static bool same_rows(const ts_sidebar_entry *a, const ts_sidebar_entry *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (a[i].section != b[i].section || a[i].peer != b[i].peer ||
            a[i].service != b[i].service || a[i].pin != b[i].pin || a[i].node != b[i].node ||
            a[i].recommended != b[i].recommended)
            return false;
    }
    return true;
}

/* The devices' rows as the sidebar lists them by person, "0:laptop 0:pixel 1:router", each after
 * its group's place, "-" for none; the others left out. */
static const char *grouped_names(const ts_status *s, const ts_sidebar_entry *rows,
                                 const size_t *row_groups, size_t n)
{
    static char text[2048];
    size_t len = 0;

    text[0] = '\0';
    for (size_t i = 0; i < n; i++) {
        char place[24] = "-";
        int written;

        if (rows[i].section != TS_SECTION_ONLINE && rows[i].section != TS_SECTION_OFFLINE)
            continue;
        if (row_groups[i] != TS_SIDEBAR_NO_GROUP)
            snprintf(place, sizeof place, "%zu", row_groups[i]);
        written = snprintf(text + len, sizeof text - len, "%s%s:%s", len > 0 ? " " : "", place,
                           rows[i].peer < s->n_peers ? s->peers[rows[i].peer].name : "?");
        if (written < 0 || (size_t)written >= sizeof text - len)
            return "(too long)";
        len += (size_t)written;
    }
    return text;
}

/* The rows of status, as ts_sidebar_build writes them, then grouped by person with up to cap of
 * ts_sidebar_groups's groups: their names as grouped_names gives them. */
static const char *grouped(const ts_status *s, const ts_pins *pins, size_t cap)
{
    ts_group groups[64];
    ts_sidebar_entry rows[64];
    size_t row_groups[64], n, n_groups;

    n_groups = ts_sidebar_groups(s, groups, cap);
    n = ts_sidebar_build(s, NULL, pins, NULL, false, rows, 64);
    ts_sidebar_group_rows(s, groups, n_groups, rows, n, row_groups);
    return grouped_names(s, rows, row_groups, n);
}

/* The fixture's tailnet by person: this device's owner's laptop, online, and phone, offline, then
 * the tagged home router, then the Café's device, whose owner the User map doesn't have. The exit
 * nodes, this device and Mullvad's row stay where they are, in no group. */
static void test_sidebar_groups_fixture(void)
{
    ts_status s;
    ts_group groups[8];
    ts_sidebar_entry rows[12], built[12];
    size_t row_groups[12], n, n_groups;

    load_status(&s);
    n_groups = ts_sidebar_groups(&s, groups, s.n_peers);
    CHECK(n_groups == 3);
    if (n_groups == 3) {
        CHECK(groups[0].kind == TS_GROUP_PERSON && !groups[0].same_name);
        CHECK_STR(s.peers[groups[0].peer].id, "nLaptop2CNTRL");
        CHECK_STR(ts_person_name(&s.peers[groups[0].peer]), "Alex Example");
        CHECK(groups[1].kind == TS_GROUP_TAGGED && !groups[1].same_name);
        CHECK_STR(s.peers[groups[1].peer].id, "nRouter5CNTRL");
        CHECK(groups[2].kind == TS_GROUP_UNKNOWN && !groups[2].same_name);
        CHECK_STR(s.peers[groups[2].peer].id, "nCafe7CNTRL");
    }
    n = ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, 12);
    CHECK(n == 8);
    memcpy(built, rows, sizeof rows);
    ts_sidebar_group_rows(&s, groups, n_groups, rows, n, row_groups);
    CHECK_STR(grouped_names(&s, rows, row_groups, n),
              "0:laptop 0:pixel 1:home-router "
              "2:Caf\xc3\xa9\xe2\x80\x99s <b>&amp; \"quoted\" \xe4\xb8\xad \xf0\x9f\x98\x80");
    CHECK(same_rows(rows, built, 4));
    for (size_t i = 0; i < 4; i++)
        CHECK(row_groups[i] == TS_SIDEBAR_NO_GROUP);
    CHECK(rows[4].section == TS_SECTION_ONLINE && rows[5].section == TS_SECTION_OFFLINE);
    ts_status_clear(&s);
}

/* People's groups: this device's owner's first, then the others by name ignoring ASCII case, then
 * by its bytes, an accented capital after Z; a person named by login name alone; two people with one
 * name told apart; tagged devices together, one with tags owned by a person among them; the
 * unknown owner's last; a person whose only device is an exit node in none. Within a group, those
 * online first, the pinned first, then those offline. */
static void test_sidebar_groups(void)
{
    static const char *const pinned[] = {"my-laptop"};
    ts_peer peers[] = {
        owned_device("zed-phone", "zed@example.com", "Zed", 30),
        owned_device("my-laptop", "me@example.com", "Me Myself", 10),
        owned_device("sam-lee-1", "sam@example.com", "Sam Lee", 20),
        owned_device("sam-lee-2", "slee@example.org", "sam lee", 21),
        owned_device("router", "tagged-devices", "Tagged Devices", 2),
        owned_device("anon", "", "", 0),
        owned_device("exit", "kim@example.com", "Kim", 40),
        owned_device("ci", "sam@example.com", "Sam Lee", 20),
        owned_device("login-only", "lo@example.com", "", 50),
        owned_device("emile", "emile@example.com", "\xc3\x89mile", 60),
        owned_device("my-phone", "me@example.com", "Me Myself", 10),
        owned_device("alpha", "al@example.com", "al", 70),
        owned_device("my-desktop", "me@example.com", "Me Myself", 10),
    };
    const size_t n_peers = sizeof peers / sizeof peers[0];
    ts_pins pins = {pinned, 1};
    ts_status s;
    ts_group groups[16];
    ts_sidebar_entry rows[24], before[24];
    size_t row_groups[24], n, n_groups;

    peers[4].tagged = true;
    peers[6].exit_node_option = true;
    peers[7].tagged = true;
    peers[10].online = false;
    memset(&s, 0, sizeof s);
    s.peers = peers;
    s.n_peers = n_peers;
    s.have_self = true;
    s.self = owned_device("me", "me@example.com", "Me Myself", 10);

    n_groups = ts_sidebar_groups(&s, groups, n_peers);
    CHECK(n_groups == 9);
    if (n_groups == 9) {
        static const size_t first[] = {1, 11, 8, 2, 3, 0, 9, 4, 5};
        static const ts_group_kind kinds[] = {
            TS_GROUP_PERSON, TS_GROUP_PERSON, TS_GROUP_PERSON, TS_GROUP_PERSON, TS_GROUP_PERSON,
            TS_GROUP_PERSON, TS_GROUP_PERSON, TS_GROUP_TAGGED, TS_GROUP_UNKNOWN,
        };

        for (size_t g = 0; g < n_groups; g++) {
            CHECK(groups[g].peer == first[g] && groups[g].kind == kinds[g]);
            CHECK(groups[g].same_name == (g == 3 || g == 4));
        }
        CHECK_STR(ts_person_name(&peers[groups[2].peer]), "lo@example.com");
    }
    CHECK_STR(grouped(&s, &pins, n_peers),
              "0:my-laptop 0:my-desktop 0:my-phone 1:alpha 2:login-only 3:sam-lee-1 4:sam-lee-2 "
              "5:zed-phone 6:emile 7:ci 7:router 8:anon");

    /* Cut short, the first groups, the others' devices after them in the order they were in. */
    CHECK(ts_sidebar_groups(&s, groups, 3) == 3);
    CHECK(groups[0].peer == 1 && groups[1].peer == 11 && groups[2].peer == 8);
    CHECK_STR(grouped(&s, NULL, 3),
              "0:my-desktop 0:my-laptop 0:my-phone 1:alpha 2:login-only -:anon -:ci -:emile "
              "-:router -:sam-lee-1 -:sam-lee-2 -:zed-phone");
    CHECK(ts_sidebar_groups(&s, groups, 1) == 1 && groups[0].peer == 1);
    CHECK(ts_sidebar_groups(&s, NULL, 0) == 0);
    /* Sam Lee's name is shared still, with a group left out. */
    CHECK(ts_sidebar_groups(&s, groups, 4) == 4 && groups[3].peer == 2 && groups[3].same_name);

    /* Without groups, nothing moves; without row_groups, the same order as with. */
    n = ts_sidebar_build(&s, NULL, &pins, NULL, false, rows, 24);
    memcpy(before, rows, sizeof rows);
    ts_sidebar_group_rows(&s, groups, 0, rows, n, row_groups);
    CHECK(same_rows(rows, before, n));
    for (size_t i = 0; i < n; i++)
        CHECK(row_groups[i] == TS_SIDEBAR_NO_GROUP);
    n_groups = ts_sidebar_groups(&s, groups, n_peers);
    ts_sidebar_group_rows(&s, groups, n_groups, rows, n, NULL);
    memcpy(before, rows, sizeof rows);
    ts_sidebar_build(&s, NULL, &pins, NULL, false, rows, 24);
    ts_sidebar_group_rows(&s, groups, n_groups, rows, n, row_groups);
    CHECK(same_rows(rows, before, n));
    ts_sidebar_group_rows(&s, groups, n_groups, rows, 0, row_groups);
    CHECK(same_rows(rows, before, n));

    /* Entries of groups stand for a group by their kind, a person's by their device's names and
     * user ID, whatever that device is: the tagged devices', though its device is a person's; Sam
     * Lee's, though its device is tagged; none, of no kind or of no device; the unknown group. */
    {
        const ts_group any[] = {
            {TS_GROUP_TAGGED, 1, false}, {TS_GROUP_PERSON, 7, false},
            {(ts_group_kind)7, 0, false}, {TS_GROUP_UNKNOWN, 99, false},
            {TS_GROUP_UNKNOWN, 5, false},
        };
        ts_group none_listed;

        n = ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, 24);
        ts_sidebar_group_rows(&s, any, sizeof any / sizeof any[0], rows, n, row_groups);
        CHECK_STR(grouped_names(&s, rows, row_groups, n),
                  "0:ci 0:router 1:sam-lee-1 4:anon -:alpha -:emile -:login-only -:my-desktop "
                  "-:my-laptop -:sam-lee-2 -:zed-phone -:my-phone");
        none_listed = (ts_group){TS_GROUP_PERSON, n_peers, false};
        n = ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, 24);
        memcpy(before, rows, sizeof rows);
        ts_sidebar_group_rows(&s, &none_listed, 1, rows, n, row_groups);
        CHECK(same_rows(rows, before, n));
        /* An exit node is in no group, though its row says it's a device online, and an entry
         * stands for its owner. */
        none_listed = (ts_group){TS_GROUP_PERSON, 6, false};
        rows[0] = (ts_sidebar_entry){TS_SECTION_ONLINE, 6, 0, TS_PINS_NONE, 0, false};
        ts_sidebar_group_rows(&s, &none_listed, 1, rows, 1, row_groups);
        CHECK(rows[0].peer == 6 && row_groups[0] == TS_SIDEBAR_NO_GROUP);
    }

    /* A tagged device whose owner the status names neither way is the tagged devices', not the
     * unknown group's. */
    {
        ts_peer few[] = {owned_device("tagged-anon", "", "", 0), owned_device("anon", "", "", 0)};
        ts_status two;
        const ts_group unknown = {TS_GROUP_UNKNOWN, 1, false};

        few[0].tagged = true;
        memset(&two, 0, sizeof two);
        two.peers = few;
        two.n_peers = 2;
        CHECK(ts_sidebar_groups(&two, groups, 2) == 2);
        CHECK(groups[0].kind == TS_GROUP_TAGGED && groups[0].peer == 0);
        CHECK(groups[1].kind == TS_GROUP_UNKNOWN && groups[1].peer == 1);
        n = ts_sidebar_build(&two, NULL, NULL, NULL, false, rows, 24);
        ts_sidebar_group_rows(&two, &unknown, 1, rows, n, row_groups);
        CHECK_STR(grouped_names(&two, rows, row_groups, n), "0:anon -:tagged-anon");
    }

    /* No group leads when this device is tagged, its owner isn't named, or isn't this person; nor
     * without this device. */
    s.self.tagged = true;
    CHECK_STR(grouped(&s, NULL, n_peers),
              "0:alpha 1:login-only 2:my-desktop 2:my-laptop 2:my-phone 3:sam-lee-1 4:sam-lee-2 "
              "5:zed-phone 6:emile 7:ci 7:router 8:anon");
    s.self = owned_device("me", "", "", 10);
    CHECK_STR(grouped(&s, NULL, n_peers),
              "0:alpha 1:login-only 2:my-desktop 2:my-laptop 2:my-phone 3:sam-lee-1 4:sam-lee-2 "
              "5:zed-phone 6:emile 7:ci 7:router 8:anon");
    s.self = owned_device("me", "me@example.com", "Another Name", 10);
    CHECK_STR(ts_person_name(&s.self), "Another Name");
    CHECK_STR(grouped(&s, NULL, n_peers),
              "0:alpha 1:login-only 2:my-desktop 2:my-laptop 2:my-phone 3:sam-lee-1 4:sam-lee-2 "
              "5:zed-phone 6:emile 7:ci 7:router 8:anon");
    s.self = owned_device("me", "me@example.com", "Me Myself", 10);
    s.have_self = false;
    CHECK_STR(grouped(&s, NULL, n_peers),
              "0:alpha 1:login-only 2:my-desktop 2:my-laptop 2:my-phone 3:sam-lee-1 4:sam-lee-2 "
              "5:zed-phone 6:emile 7:ci 7:router 8:anon");
    s.have_self = true;

    /* One stable ID listed twice: in one group, which names the first, and one row, the first's. */
    peers[5] = owned_device("zed-phone", "zed@example.com", "Zed", 30);
    n_groups = ts_sidebar_groups(&s, groups, n_peers);
    CHECK(n_groups == 8 && groups[5].peer == 0);
    CHECK_STR(grouped(&s, NULL, n_peers),
              "0:my-desktop 0:my-laptop 0:my-phone 1:alpha 2:login-only 3:sam-lee-1 4:sam-lee-2 "
              "5:zed-phone 6:emile 7:ci 7:router");
    /* The later peer with that ID owned by another person of the same name: still one group, the
     * first's, not named as sharing its name, and no group for the later peer alone, which has no
     * row. */
    peers[5] = owned_device("zed-phone", "zed@other.example", "Zed", 31);
    n_groups = ts_sidebar_groups(&s, groups, n_peers);
    CHECK(n_groups == 8 && groups[5].peer == 0 && !groups[5].same_name);
    for (size_t g = 0; g < n_groups; g++)
        CHECK(groups[g].peer != 5);
    CHECK_STR(grouped(&s, NULL, n_peers),
              "0:my-desktop 0:my-laptop 0:my-phone 1:alpha 2:login-only 3:sam-lee-1 4:sam-lee-2 "
              "5:zed-phone 6:emile 7:ci 7:router");

    /* Only exit nodes, or no devices: no groups. */
    for (size_t i = 0; i < n_peers; i++)
        peers[i].exit_node = true;
    CHECK(ts_sidebar_groups(&s, groups, n_peers) == 0);
    s.n_peers = 0;
    CHECK(ts_sidebar_groups(&s, groups, 16) == 0);
    n = ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, 24);
    ts_sidebar_group_rows(&s, groups, 0, rows, n, row_groups);
    CHECK(n == 1 && row_groups[0] == TS_SIDEBAR_NO_GROUP);
}

/* The owner's tailnet: 40 people, one with 10 devices, the others 2 to 5, and 86 tagged devices,
 * listed in no order: each person's devices together, this device's owner's first, then the
 * others by name, then the tagged ones; each group naming its first device. */
static void test_sidebar_groups_scale(void)
{
    enum { PEOPLE = 40, TAGGED = 86, SELF = 7, MAX = 10 * PEOPLE + TAGGED };
    char logins[PEOPLE][24], names[PEOPLE][24], hosts[MAX][24];
    ts_peer *peers = calloc(MAX, sizeof *peers);
    ts_sidebar_entry *rows = calloc(MAX + TS_SIDEBAR_EXTRA_ROWS, sizeof *rows);
    size_t *row_groups = calloc(MAX + TS_SIDEBAR_EXTRA_ROWS, sizeof *row_groups);
    ts_group *groups = calloc(MAX, sizeof *groups);
    size_t n_peers = 0, n, n_groups, k = 0;
    ts_status s;

    if (peers == NULL || rows == NULL || row_groups == NULL || groups == NULL)
        exit(2);
    for (size_t p = 0; p < PEOPLE; p++) {
        snprintf(logins[p], sizeof logins[p], "p%02zu@example.com", p);
        snprintf(names[p], sizeof names[p], "Person %02zu", (p * 7) % PEOPLE);
    }
    /* Round by round, so that each person's devices are spread through the status's order. */
    for (size_t round = 0; round < 10; round++) {
        for (size_t p = 0; p < PEOPLE; p++) {
            if (round >= (p == 3 ? 10 : 2 + p % 4))
                continue;
            snprintf(hosts[n_peers], sizeof hosts[n_peers], "h%03zu", (n_peers * 37) % MAX);
            peers[n_peers] = owned_device(hosts[n_peers], logins[p], names[p], (int64_t)(100 + p));
            peers[n_peers].online = n_peers % 3 != 0;
            n_peers++;
            if (k < TAGGED) {
                snprintf(hosts[n_peers], sizeof hosts[n_peers], "t%03zu", k);
                peers[n_peers] = owned_device(hosts[n_peers], "tagged-devices", "Tagged Devices", 2);
                peers[n_peers].tagged = true;
                peers[n_peers].online = k % 2 == 0;
                n_peers++;
                k++;
            }
        }
    }
    CHECK(k == TAGGED);
    memset(&s, 0, sizeof s);
    s.peers = peers;
    s.n_peers = n_peers;
    s.have_self = true;
    s.self = owned_device("self", logins[SELF], names[SELF], 100 + SELF);

    n_groups = ts_sidebar_groups(&s, groups, n_peers);
    CHECK(n_groups == PEOPLE + 1);
    for (size_t g = 0; g < n_groups && n_groups == PEOPLE + 1; g++) {
        const ts_peer *first = &peers[groups[g].peer];

        CHECK(groups[g].kind == (g < PEOPLE ? TS_GROUP_PERSON : TS_GROUP_TAGGED));
        CHECK(!groups[g].same_name);
        /* Its first device in the status's order. */
        for (size_t i = 0; i < groups[g].peer; i++)
            CHECK(g == PEOPLE ? !peers[i].tagged : strcmp(peers[i].owner, first->owner) != 0);
        if (g == 0)
            CHECK_STR(first->owner, logins[SELF]);
        else if (g > 1 && g < PEOPLE)
            CHECK(ts_compare_ignoring_case(ts_person_name(&peers[groups[g - 1].peer]),
                                           ts_person_name(first)) < 0);
    }
    n = ts_sidebar_build(&s, NULL, NULL, NULL, false, rows, MAX + TS_SIDEBAR_EXTRA_ROWS);
    CHECK(n == n_peers + 1);
    ts_sidebar_group_rows(&s, groups, n_groups, rows, n, row_groups);
    CHECK(n > 0 && rows[0].peer == TS_SIDEBAR_SELF && row_groups[0] == TS_SIDEBAR_NO_GROUP);
    for (size_t i = 1; i < n && n_groups == PEOPLE + 1; i++) {
        const ts_peer *peer = &peers[rows[i].peer];
        const ts_peer *named = row_groups[i] < n_groups ? &peers[groups[row_groups[i]].peer] : NULL;

        CHECK(named != NULL && (peer->tagged ? named->tagged : named == peer || (!named->tagged &&
                                                    strcmp(named->owner, peer->owner) == 0)));
        if (i == 1)
            continue;
        /* Each group's together, in order; in each, those online first, then by name. */
        CHECK(row_groups[i - 1] <= row_groups[i]);
        if (row_groups[i - 1] == row_groups[i]) {
            const ts_peer *before = &peers[rows[i - 1].peer];

            CHECK(before->online >= peer->online);
            CHECK(before->online != peer->online ||
                  ts_compare_ignoring_case(before->name, peer->name) < 0);
        }
    }
    CHECK(row_groups[n - 1] == PEOPLE);
    free(groups);
    free(row_groups);
    free(rows);
    free(peers);
}

/* A device as a read shows it: online or not, and the way traffic to it goes while it's active. */
static ts_peer watched_peer(bool online, ts_path path)
{
    ts_peer p;

    memset(&p, 0, sizeof p);
    p.online = online;
    p.active = path != TS_PATH_NONE;
    p.cur_addr = path == TS_PATH_DIRECT ? "198.51.100.7:41641" : "";
    p.peer_relay = path == TS_PATH_PEER_RELAY ? "203.0.113.9:7777:vni:3" : "";
    p.relay = "fra";
    return p;
}

/* Reads the device as at now, a minute's hold, and a quarter of an hour's while it comes online
 * idle, and returns what to tell. */
static unsigned watch_read(ts_watch *w, bool online, ts_path path, int64_t now)
{
    ts_peer p = watched_peer(online, path);

    return ts_watch_read(w, &p, now, 60, 900);
}

static void test_peer_path(void)
{
    ts_status s;
    ts_peer p;

    load_status(&s);
    CHECK(ts_peer_path(peer(&s, "nLaptop2CNTRL")) == TS_PATH_DIRECT);
    CHECK(ts_peer_path(peer(&s, "nRouter5CNTRL")) == TS_PATH_PEER_RELAY);
    CHECK(ts_peer_path(peer(&s, "nExit3CNTRL")) == TS_PATH_DERP);
    /* Offline, and online but idle: the way isn't known. */
    CHECK(ts_peer_path(peer(&s, "nPhone6CNTRL")) == TS_PATH_NONE);
    CHECK(ts_peer_path(peer(&s, "nCafe7CNTRL")) == TS_PATH_NONE);
    ts_status_clear(&s);

    p = watched_peer(true, TS_PATH_DIRECT);
    p.active = false; /* the address tailscaled last used, idle since */
    CHECK(ts_peer_path(&p) == TS_PATH_NONE);
    /* Gone offline, still sending to its DERP region, as tailscaled tries to reach it. */
    p = watched_peer(false, TS_PATH_DERP);
    CHECK(p.active && ts_peer_path(&p) == TS_PATH_NONE);
    /* Active, with no way given, not even a DERP region. */
    p = watched_peer(true, TS_PATH_DERP);
    p.relay = "";
    CHECK(ts_peer_path(&p) == TS_PATH_NONE);
}

/* Which devices can be watched, and which reads show them as they are. */
static void test_watch_listed(void)
{
    ts_status s;
    ts_peer *exit;
    char *dns_name;

    load_status(&s);
    /* Connected, and in touch with the control server; disconnected, or out of touch, as without
     * its own network, not. */
    CHECK(ts_watch_shows(&s));
    s.self.online = false;
    CHECK(!ts_watch_shows(&s));
    s.self.online = true;
    s.backend_state = TS_BACKEND_STOPPED;
    CHECK(!ts_watch_shows(&s));
    s.backend_state = TS_BACKEND_RUNNING;
    s.have_self = false;
    CHECK(!ts_watch_shows(&s));
    s.have_self = true;

    /* A peer, but none of Mullvad's exit nodes, in use or not; this device stays watched, as
     * another computer sharing the settings may watch it, but isn't followed. */
    CHECK(ts_watch_find(&s, "nLaptop2CNTRL") == peer(&s, "nLaptop2CNTRL"));
    CHECK(ts_watch_find(&s, "nMullvad9CNTRL") == NULL && ts_watch_find(&s, "nSelf1CNTRL") == NULL);
    CHECK(ts_watch_listed(&s, "nLaptop2CNTRL") && ts_watch_listed(&s, "nSelf1CNTRL"));
    CHECK(!ts_watch_listed(&s, "nMullvad9CNTRL") && !ts_watch_listed(&s, "nSharee8CNTRL"));
    CHECK(!ts_watch_listed(&s, "nGone9CNTRL") && !ts_watch_listed(&s, "") &&
          !ts_watch_listed(&s, NULL));
    exit = (ts_peer *)peer(&s, "nExit3CNTRL");
    dns_name = exit->dns_name;
    exit->dns_name = "nl-ams-wg-001.mullvad.ts.net"; /* one of Mullvad's, in use */
    CHECK(ts_watch_find(&s, "nExit3CNTRL") == NULL && !ts_watch_listed(&s, "nExit3CNTRL"));
    exit->dns_name = dns_name;
    ts_status_clear(&s);
}

static void test_watch(void)
{
    ts_watch w;
    ts_peer p;

    /* Started online, reached directly: the way is taken as told once it has lasted a minute, with
     * nothing to tell, and nothing while it stays so. */
    p = watched_peer(true, TS_PATH_DIRECT);
    ts_watch_start(&w, &p);
    CHECK(w.online && w.path == TS_PATH_NONE);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 0) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 59) == 0 && w.path == TS_PATH_NONE);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 60) == 0 && w.path == TS_PATH_DIRECT);
    CHECK(watch_read(&w, true, TS_PATH_NONE, 90) == 0); /* idle */

    /* Offline: told once it has lasted a minute, in every read, and once only. */
    CHECK(watch_read(&w, false, TS_PATH_NONE, 100) == 0);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 159) == 0);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 160) == TS_WATCH_OFFLINE);
    CHECK(!w.online && w.path == TS_PATH_DIRECT);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 300) == 0);

    /* Online again, in use, undone within the minute: nothing; then again, counted from then. */
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 400) == 0);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 450) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 455) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 500) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 515) == TS_WATCH_ONLINE);
    CHECK(w.online);

    /* Reached the way told, then relayed: told once every read for a minute has shown it. */
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 520) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DERP, 600) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DERP, 659) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DERP, 660) == TS_WATCH_PATH);
    CHECK(w.path == TS_PATH_DERP);

    /* Direct for half a minute, then relayed again: nothing. Direct for a moment, idle, and direct
     * for another an hour on: nothing either, as no read showed it lasting meanwhile. */
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 700) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DERP, 730) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 800) == 0);
    CHECK(watch_read(&w, true, TS_PATH_NONE, 805) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 4400) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DERP, 4405) == 0 && w.path == TS_PATH_DERP);

    /* Through a peer relay: another way, counted from its first read. */
    CHECK(watch_read(&w, true, TS_PATH_PEER_RELAY, 4410) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 4440) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 4499) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 4500) == TS_WATCH_PATH && w.path == TS_PATH_DIRECT);
    CHECK(watch_read(&w, true, TS_PATH_PEER_RELAY, 4600) == 0);
    CHECK(watch_read(&w, true, TS_PATH_PEER_RELAY, 4660) == TS_WATCH_PATH);
    CHECK(w.path == TS_PATH_PEER_RELAY);

    /* A way awaited ends as the device is read offline, though only for a moment. */
    CHECK(watch_read(&w, true, TS_PATH_DERP, 4700) == 0);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 4710) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DERP, 4720) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DERP, 4770) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DERP, 4780) == TS_WATCH_PATH && w.path == TS_PATH_DERP);

    /* Offline, then back online another way: the way told last is kept meanwhile, and both are
     * told together, as both began with the same read. */
    CHECK(watch_read(&w, false, TS_PATH_NONE, 4800) == 0);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 4860) == TS_WATCH_OFFLINE);
    CHECK(w.path == TS_PATH_DERP);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 4900) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 4960) == (TS_WATCH_ONLINE | TS_WATCH_PATH));
    CHECK(w.online && w.path == TS_PATH_DIRECT);

    /* A read that doesn't show the device, as while this device is disconnected: the change
     * awaited starts again with the next read. */
    CHECK(watch_read(&w, false, TS_PATH_NONE, 5000) == 0);
    ts_watch_pause(&w);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 5050) == 0);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 5100) == 0);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 5110) == TS_WATCH_OFFLINE);
    CHECK(watch_read(&w, true, TS_PATH_DERP, 5200) == 0);
    ts_watch_pause(&w);
    CHECK(watch_read(&w, true, TS_PATH_DERP, 5260) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DERP, 5320) == (TS_WATCH_ONLINE | TS_WATCH_PATH));

    /* Started offline: no way known yet; the first way that lasts while it's online is taken as
     * told, with nothing to tell, not one read for a moment as traffic starts, before it goes
     * straight. */
    p = watched_peer(false, TS_PATH_NONE);
    ts_watch_start(&w, &p);
    CHECK(!w.online && w.path == TS_PATH_NONE);
    CHECK(watch_read(&w, true, TS_PATH_NONE, 0) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DERP, 10) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 15) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 60) == TS_WATCH_ONLINE && w.path == TS_PATH_NONE);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 75) == 0 && w.path == TS_PATH_DIRECT);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 200) == 0);
    /* With a hold of 0, the first way is taken at once, and another told at once. */
    p = watched_peer(true, TS_PATH_DIRECT);
    ts_watch_start(&w, &p);
    CHECK(ts_watch_read(&w, &p, 0, 0, 0) == 0 && w.path == TS_PATH_DIRECT);
    p = watched_peer(true, TS_PATH_DERP);
    CHECK(ts_watch_read(&w, &p, 1, 0, 0) == TS_WATCH_PATH && w.path == TS_PATH_DERP);

    /* A clock read before a change began doesn't tell it; a hold of 0, or less, tells it at once;
     * times far apart don't overflow. */
    p = watched_peer(true, TS_PATH_NONE);
    ts_watch_start(&w, &p);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 100) == 0);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 40) == 0);
    p = watched_peer(true, TS_PATH_NONE);
    CHECK(ts_watch_read(&w, &p, 40, 0, 0) == 0); /* undone */
    p = watched_peer(false, TS_PATH_NONE);
    CHECK(ts_watch_read(&w, &p, 50, 0, 0) == TS_WATCH_OFFLINE);
    p = watched_peer(true, TS_PATH_NONE);
    CHECK(ts_watch_read(&w, &p, 60, -5, -5) == TS_WATCH_ONLINE);
    p = watched_peer(false, TS_PATH_NONE);
    CHECK(ts_watch_read(&w, &p, INT64_MIN, INT64_MAX, INT64_MAX) == 0);
    CHECK(ts_watch_read(&w, &p, -2, INT64_MAX, INT64_MAX) == 0);
    CHECK(ts_watch_read(&w, &p, -1, INT64_MAX, INT64_MAX) == TS_WATCH_OFFLINE);
    p = watched_peer(true, TS_PATH_NONE);
    CHECK(ts_watch_read(&w, &p, 0, INT64_MAX, INT64_MAX) == 0);
    CHECK(ts_watch_read(&w, &p, INT64_MAX - 1, INT64_MAX, INT64_MAX) == 0);
    CHECK(ts_watch_read(&w, &p, INT64_MAX, INT64_MAX, INT64_MAX) == TS_WATCH_ONLINE);
}

/* When a change awaited will have lasted, for a read then to tell it, as reads that follow
 * tailscaled's events don't come by themselves: none while nothing is awaited. */
static void test_watch_due(void)
{
    ts_watch w;
    ts_peer p = watched_peer(true, TS_PATH_DIRECT);

    ts_watch_start(&w, &p);
    CHECK(ts_watch_due(&w, 60, 900) == INT64_MAX);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 10) == 0 && ts_watch_due(&w, 60, 900) == 70);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 40) == 0 && ts_watch_due(&w, 60, 900) == 70);
    /* Told at the read that comes then, with no read between: the way first known. */
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, ts_watch_due(&w, 60, 900)) == 0);
    CHECK(w.path == TS_PATH_DIRECT && ts_watch_due(&w, 60, 900) == INT64_MAX);
    /* Offline at 100, relayed at 130: the sooner of the two; the way's, dropped as the device is
     * offline; then the online state's alone. */
    CHECK(watch_read(&w, false, TS_PATH_NONE, 100) == 0 && ts_watch_due(&w, 60, 900) == 160);
    CHECK(watch_read(&w, true, TS_PATH_DERP, 130) == 0 && ts_watch_due(&w, 60, 900) == 190);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 140) == 0 && ts_watch_due(&w, 60, 900) == 200);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 200) == TS_WATCH_OFFLINE);
    CHECK(ts_watch_due(&w, 60, 900) == INT64_MAX);
    /* Online at 300 and relayed: both due at 360, the change told then with the way. */
    CHECK(watch_read(&w, true, TS_PATH_DERP, 300) == 0 && ts_watch_due(&w, 60, 900) == 360);
    CHECK(watch_read(&w, true, TS_PATH_DERP, 360) == (TS_WATCH_ONLINE | TS_WATCH_PATH));
    /* Paused, nothing is awaited; a hold of none is due at once; one past the clock's end, never. */
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 400) == 0 && ts_watch_due(&w, 60, 900) == 460);
    CHECK(ts_watch_due(&w, 0, 0) == 400 && ts_watch_due(&w, -5, -5) == 400);
    CHECK(ts_watch_due(&w, INT64_MAX, INT64_MAX) == INT64_MAX &&
          ts_watch_due(&w, INT64_MAX - 400, INT64_MAX - 400) == INT64_MAX);
    ts_watch_pause(&w);
    CHECK(ts_watch_due(&w, 60, 900) == INT64_MAX);
}

/* A device coming online with no traffic to it, as a sleeping laptop does as it wakes for a few
 * minutes, isn't told till it has stayed online a quarter of an hour; in use, a minute on. */
static void test_watch_idle(void)
{
    ts_watch w;
    ts_peer p = watched_peer(false, TS_PATH_NONE);

    /* Asleep, it wakes for two to five minutes every hour or so, idle: nothing, nor as it sleeps
     * again, though each wake lasts longer than the minute's hold. */
    ts_watch_start(&w, &p);
    for (int64_t wake = 1000; wake < 10 * 3600; wake += 3600) {
        int64_t until = wake + 120 + wake % 180;

        for (int64_t t = wake; t < until; t += 30) {
            CHECK(watch_read(&w, true, TS_PATH_NONE, t) == 0);
            CHECK(ts_watch_due(&w, 60, 900) == wake + 900);
        }
        for (int64_t t = until; t < until + 600; t += 30)
            CHECK(watch_read(&w, false, TS_PATH_NONE, t) == 0);
        CHECK(!w.online && ts_watch_due(&w, 60, 900) == INT64_MAX);
    }

    /* Opened and used from here: told a minute on, with nothing between. */
    CHECK(watch_read(&w, true, TS_PATH_NONE, 40000) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 40010) == 0);
    CHECK(ts_watch_due(&w, 60, 900) == 40060);
    CHECK(watch_read(&w, true, TS_PATH_NONE, 40030) == 0); /* idle a moment: still in use */
    CHECK(watch_read(&w, true, TS_PATH_NONE, 40060) == TS_WATCH_ONLINE && w.online);
    /* Closed for good: told once, a minute on. */
    CHECK(watch_read(&w, false, TS_PATH_NONE, 41000) == 0);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 41060) == TS_WATCH_OFFLINE && !w.online);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 50000) == 0);

    /* Online and never used: told once it has stayed a quarter of an hour, and offline after. */
    CHECK(watch_read(&w, true, TS_PATH_NONE, 60000) == 0);
    CHECK(watch_read(&w, true, TS_PATH_NONE, 60899) == 0);
    CHECK(watch_read(&w, true, TS_PATH_NONE, 60900) == TS_WATCH_ONLINE);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 61000) == 0);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 61060) == TS_WATCH_OFFLINE);

    /* Used only five minutes into a wake: told at that read, as it has lasted the minute. */
    CHECK(watch_read(&w, true, TS_PATH_NONE, 70000) == 0);
    CHECK(watch_read(&w, true, TS_PATH_DERP, 70300) == TS_WATCH_ONLINE);
    CHECK(w.path == TS_PATH_NONE && ts_watch_due(&w, 60, 900) == 70360); /* the first way known */

    /* Used in one wake, which ended within the minute, then a wake idle: the use doesn't carry
     * over, nor through a pause. */
    p = watched_peer(false, TS_PATH_NONE);
    ts_watch_start(&w, &p);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 80000) == 0);
    CHECK(watch_read(&w, false, TS_PATH_NONE, 80030) == 0 && !w.online_used);
    CHECK(watch_read(&w, true, TS_PATH_NONE, 80100) == 0 && !w.online_used);
    CHECK(watch_read(&w, true, TS_PATH_DIRECT, 80120) == 0 && w.online_used);
    ts_watch_pause(&w);
    CHECK(!w.online_used && ts_watch_due(&w, 60, 900) == INT64_MAX);
    CHECK(watch_read(&w, true, TS_PATH_NONE, 80500) == 0);
    CHECK(watch_read(&w, true, TS_PATH_NONE, 81000) == 0);
    CHECK(watch_read(&w, true, TS_PATH_NONE, 81400) == TS_WATCH_ONLINE);

    /* Going offline takes the minute, in use or not. */
    CHECK(watch_read(&w, false, TS_PATH_NONE, 82000) == 0 && ts_watch_due(&w, 60, 900) == 82060);

    /* An idle hold shorter than the hold: being in use never delays it; a hold of 0 for in use
     * tells at the first read that finds it so; holds past the clock's end, never. */
    p = watched_peer(false, TS_PATH_NONE);
    ts_watch_start(&w, &p);
    p = watched_peer(true, TS_PATH_NONE);
    CHECK(ts_watch_read(&w, &p, 100, 60, 10) == 0 && ts_watch_due(&w, 60, 10) == 110);
    p = watched_peer(true, TS_PATH_DIRECT);
    CHECK(ts_watch_read(&w, &p, 105, 60, 10) == 0 && ts_watch_due(&w, 60, 10) == 110);
    CHECK(ts_watch_read(&w, &p, 110, 60, 10) == TS_WATCH_ONLINE);
    p = watched_peer(false, TS_PATH_NONE);
    ts_watch_start(&w, &p);
    p = watched_peer(true, TS_PATH_NONE);
    CHECK(ts_watch_read(&w, &p, 200, 0, 900) == 0 && ts_watch_due(&w, 0, 900) == 1100);
    p = watched_peer(true, TS_PATH_DERP);
    CHECK(ts_watch_read(&w, &p, 201, 0, 900) == TS_WATCH_ONLINE);
    p = watched_peer(false, TS_PATH_NONE);
    ts_watch_start(&w, &p);
    p = watched_peer(true, TS_PATH_NONE);
    CHECK(ts_watch_read(&w, &p, INT64_MAX - 5, 60, INT64_MAX) == 0);
    CHECK(ts_watch_due(&w, 60, INT64_MAX) == INT64_MAX);
    CHECK(ts_watch_read(&w, &p, INT64_MAX, 60, INT64_MAX) == 0);
    p = watched_peer(true, TS_PATH_DIRECT);
    CHECK(ts_watch_read(&w, &p, INT64_MAX, 60, INT64_MAX) == 0);
    CHECK(ts_watch_due(&w, 60, INT64_MAX) == INT64_MAX);
}

static void test_pins(void)
{
    static const char *const list[] = {"a", "b", "a"};
    ts_status s;
    ts_prefs p;
    char *account, *self_id, *tailnet;

    CHECK(ts_pins_rank(list, 3, "a") == 0 && ts_pins_rank(list, 3, "b") == 1);
    CHECK(ts_pins_rank(list, 3, "c") == TS_PINS_NONE && ts_pins_rank(list, 1, "b") == TS_PINS_NONE);
    CHECK(ts_pins_rank(NULL, 0, "a") == TS_PINS_NONE && ts_pins_rank(list, 3, NULL) == TS_PINS_NONE);

    /* The account: this device's user and tailnet, and the control server unless it's
     * Tailscale's; not this device's node, which may be made again for the same account. */
    load_status(&s);
    CHECK(s.self.user_id == 1001 && s.peers[0].user_id != 0);
    memset(&p, 0, sizeof p);
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "1001 example-tailnet.ts.net");
    free(account);
    p.control_url = "";
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "1001 example-tailnet.ts.net");
    free(account);
    p.control_url = "https://login.tailscale.com/";
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "1001 example-tailnet.ts.net");
    free(account);
    p.control_url = "https://hs.example.com";
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "1001 example-tailnet.ts.net https://hs.example.com");
    free(account);
    p.control_url = "https://hs.example.com/";
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "1001 example-tailnet.ts.net https://hs.example.com");
    free(account);
    p.control_url = "/";
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "1001 example-tailnet.ts.net");
    free(account);
    p.control_url = "https://hs.example.com";
    self_id = s.self.id;
    s.self.id = "nOther9CNTRL";
    tailnet = s.tailnet;
    s.tailnet = "";
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "%1001  https://hs.example.com");
    free(account);
    /* A space or a % in the tailnet's name or the URL is escaped, so that user 1001 on tailnet
     * "a https://b" with Tailscale's server isn't user 1001 on tailnet "a" with the server
     * "https://b"; the keys above, which hold neither, are as they were. Such a key, and one with no
     * tailnet's name and a server, starts with a %. */
    s.tailnet = "a https://b";
    p.control_url = NULL;
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "%1001 a%20https://b");
    free(account);
    s.tailnet = "a";
    p.control_url = "https://b";
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "1001 a https://b");
    free(account);
    /* Nor is user 1001 on tailnet "https://b" with Tailscale's server user 1001 with no tailnet's
     * name and the server "https://b", whose tailnet's part is left empty. */
    s.tailnet = "https://b";
    p.control_url = NULL;
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "1001 https://b");
    free(account);
    s.tailnet = "";
    p.control_url = "https://b/";
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "%1001  https://b");
    free(account);
    s.tailnet = "50% off";
    p.control_url = "https://hs.example.com/a b%/";
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "%1001 50%25%20off https://hs.example.com/a%20b%25");
    free(account);
    /* Each key written otherwise than before starts with a %, as no key written before does: user
     * 1001 on tailnet "a b" doesn't get the key user 1001 on tailnet "a%20b" had before. */
    s.tailnet = "a b";
    p.control_url = "https://h";
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "%1001 a%20b https://h");
    free(account);
    s.tailnet = "a%20b";
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "%1001 a%2520b https://h");
    free(account);
    /* A space in the URL alone marks the key too; a tailnet's name and URL without either don't. */
    s.tailnet = "t";
    p.control_url = "https://h/a b";
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "%1001 t https://h/a%20b");
    free(account);
    p.control_url = "https://h/";
    account = ts_pins_account(&s, &p);
    CHECK_STR(account, "1001 t https://h");
    free(account);
    p.control_url = "https://hs.example.com";
    s.tailnet = tailnet;
    /* None without a node ID, as before a network map, a user, or this device. */
    s.self.id = "";
    CHECK(ts_pins_account(&s, &p) == NULL);
    s.self.id = self_id;
    s.self.user_id = 0;
    CHECK(ts_pins_account(&s, &p) == NULL);
    s.self.user_id = 1001;
    s.have_self = false;
    CHECK(ts_pins_account(&s, &p) == NULL);
    s.have_self = true;

    /* Still in the tailnet: a peer, or one of Mullvad's exit nodes, in use or not; this device, as
     * another computer on the account that shares the settings may pin it; a service the list has,
     * or any while tailscaled didn't list them. */
    CHECK(ts_pins_listed(&s, NULL, "nLaptop2CNTRL") && ts_pins_listed(&s, NULL, "nExit3CNTRL"));
    CHECK(ts_pins_listed(&s, NULL, "nMullvad9CNTRL") && ts_pins_listed(&s, NULL, "nSelf1CNTRL"));
    CHECK(!ts_pins_listed(&s, NULL, "nSharee8CNTRL"));
    CHECK(!ts_pins_listed(&s, NULL, "nGone9CNTRL") && !ts_pins_listed(&s, NULL, ""));
    CHECK(!ts_pins_listed(&s, NULL, NULL));
    CHECK(ts_pins_listed(&s, NULL, "svc:web") && !ts_pins_listed(&s, NULL, "svc"));
    {
        ts_service named[2] = {{.name = "svc:web"}, {.name = "odd"}};
        ts_services listed = {named, 2}, none = {NULL, 0};

        CHECK(ts_pins_listed(&s, &listed, "svc:web") && ts_pins_listed(&s, &listed, "odd"));
        CHECK(!ts_pins_listed(&s, &listed, "svc:gone") && !ts_pins_listed(&s, &none, "svc:web"));
        CHECK(ts_pins_listed(&s, &none, "nLaptop2CNTRL") && !ts_pins_listed(&s, &none, "nGone9CNTRL"));
    }
    ts_status_clear(&s);
}

static bool parse_services(const char *json, ts_services *out)
{
    return ts_services_parse(json, strlen(json), out);
}

/* A service's addresses or ports. */
static bool strings_are(char *const *strings, size_t n, const char *const *want, size_t n_want)
{
    if (n != n_want)
        return false;
    for (size_t i = 0; i < n; i++) {
        if (strcmp(strings[i], want[i]) != 0)
            return false;
    }
    return true;
}

static void test_services_fixture(void)
{
    static const char *const intranet_addrs[] = {"100.100.20.1", "fd7a:115c:a1e0::14:1"};
    static const char *const intranet_ports[] = {"tcp:443", "tcp:80"};
    static const char *const metrics_ports[] = {"tcp:3000-3002", "udp:8125"};
    size_t len;
    char *json = read_fixture("services.json", &len);
    ts_services list;
    const ts_service *s;

    CHECK(ts_services_parse(json, len, &list));
    free(json);
    CHECK(list.n_services == 4);
    if (list.n_services != 4)
        return;
    /* By what people call them, ignoring case: a display name, else the name without "svc:". */
    CHECK_STR(list.services[0].name, "svc:intranet");
    CHECK_STR(list.services[0].label, "Intranet");
    CHECK_STR(list.services[1].name, "svc:metrics");
    CHECK_STR(list.services[1].label, "Metrics");
    CHECK_STR(list.services[2].name, "svc:nas");
    CHECK_STR(list.services[2].label, "nas");
    CHECK_STR(list.services[3].name, "svc:wiki");
    CHECK_STR(list.services[3].label, "Team <Wiki> & Docs");
    s = &list.services[0];
    CHECK(strings_are(s->addrs, s->n_addrs, intranet_addrs, 2));
    CHECK(strings_are(s->ports, s->n_ports, intranet_ports, 2));
    s = &list.services[1];
    CHECK(strings_are(s->ports, s->n_ports, metrics_ports, 2));
    CHECK(ts_services_find(&list, "svc:nas") == &list.services[2]);
    CHECK(ts_services_find(&list, "nas") == NULL);
    CHECK(ts_services_find(&list, NULL) == NULL);
    ts_services_clear(&list);
    CHECK(list.services == NULL && list.n_services == 0);

    /* As tailscaled's encoder writes the answer: compact, sorted by name, with <, > and &
     * escaped. */
    CHECK(parse_services("{\"svc:wiki\":{\"Name\":\"svc:wiki\",\"DisplayName\":"
                         "\"Team \\u003cWiki\\u003e \\u0026 Docs\",\"Addrs\":[\"100.100.20.4\"],"
                         "\"Ports\":[\"tcp:443\"],\"Actions\":[{\"Type\":\"http\",\"Port\":443}]}}\n",
                         &list));
    CHECK(list.n_services == 1);
    if (list.n_services == 1)
        CHECK_STR(list.services[0].label, "Team <Wiki> & Docs");
    ts_services_clear(&list);
}

static void test_services_variants(void)
{
    static const char *const malformed[] = {
        "", "   ", "[]", "[{\"Name\":\"svc:web\"}]", "\"svc:web\"", "42", "true",
        "{\"svc:web\":{\"Name\":\"svc:w", "{\"svc:web\":{}} {}", "{\"svc:web\":{\"Name\":\"svc:web\",}}",
        "{\"svc:web\" {\"Name\":\"svc:web\"}}", "{\"svc:web\":{\"Name\":\"svc:\xff\"}}",
    };
    static const char *const kept_addrs[] = {"100.64.0.1", "fd7a:115c:a1e0::1"};
    static const char *const kept_ports[] = {"tcp:443"};
    ts_services list;

    for (size_t i = 0; i < sizeof malformed / sizeof malformed[0]; i++) {
        memset(&list, 0x5a, sizeof list);
        CHECK(!parse_services(malformed[i], &list));
        CHECK(list.services == NULL && list.n_services == 0);
    }

    /* None: null, as tailscaled answers without this device's node, or an empty object. */
    CHECK(parse_services("null", &list) && list.n_services == 0 && list.services == NULL);
    CHECK(parse_services(" {} \n", &list) && list.n_services == 0 && list.services == NULL);

    /* Entries that aren't objects, or have no name, are left out. */
    CHECK(parse_services("{\"svc:a\":null,\"svc:b\":1,\"svc:c\":\"svc:c\",\"svc:d\":[],"
                         "\"svc:e\":{\"Name\":\"svc:e\"},\"\":{\"Name\":\"\"},\"\":{}}",
                         &list));
    CHECK(list.n_services == 1);
    if (list.n_services == 1) {
        CHECK_STR(list.services[0].name, "svc:e");
        CHECK_STR(list.services[0].label, "e");
        CHECK(list.services[0].n_addrs == 0 && list.services[0].n_ports == 0);
    }
    ts_services_clear(&list);

    /* Without a Name, or with one that isn't a string or is empty, the key names it. */
    CHECK(parse_services("{\"svc:a\":{},\"svc:b\":{\"Name\":5},\"svc:c\":{\"Name\":\"\"},"
                         "\"svc:d\":{\"Name\":\"a\\u0000b\"}}",
                         &list));
    CHECK(list.n_services == 4);
    if (list.n_services == 4) {
        CHECK_STR(list.services[0].name, "svc:a");
        CHECK_STR(list.services[1].name, "svc:b");
        CHECK_STR(list.services[2].name, "svc:c");
        CHECK_STR(list.services[3].name, "svc:d");
    }
    ts_services_clear(&list);
    /* A key holding U+0000 can't name an entry without a Name, which is then left out. */
    CHECK(parse_services("{\"svc:a\\u0000\":{},\"svc:b\":{}}", &list));
    CHECK(list.n_services == 1);
    if (list.n_services == 1)
        CHECK_STR(list.services[0].name, "svc:b");
    ts_services_clear(&list);

    /* A second entry of a name is left out, the first kept, whether keys or names repeat. */
    CHECK(parse_services("{\"svc:a\":{\"Name\":\"svc:x\",\"DisplayName\":\"First\"},"
                         "\"svc:b\":{\"Name\":\"svc:x\",\"DisplayName\":\"Second\"},"
                         "\"svc:c\":{\"Name\":\"svc:c\"},\"svc:c\":{\"Name\":\"svc:c\",\"DisplayName\":\"C\"}}",
                         &list));
    CHECK(list.n_services == 2);
    if (list.n_services == 2) {
        CHECK_STR(list.services[0].label, "c");
        CHECK_STR(list.services[1].label, "First");
    }
    ts_services_clear(&list);

    /* Addresses and ports that aren't strings, hold U+0000, or are empty are left out; a list
     * that isn't an array is none. */
    CHECK(parse_services("{\"svc:a\":{\"Name\":\"svc:a\",\"Addrs\":[\"100.64.0.1\",7,\"\",null,"
                         "\"a\\u0000\",\"fd7a:115c:a1e0::1\"],\"Ports\":[\"\",\"tcp:443\",{},[]]},"
                         "\"svc:b\":{\"Name\":\"svc:b\",\"Addrs\":\"100.64.0.2\",\"Ports\":{\"tcp\":443}},"
                         "\"svc:c\":{\"Name\":\"svc:c\",\"Addrs\":[\"\"],\"Ports\":[\"\"]}}",
                         &list));
    CHECK(list.n_services == 3);
    if (list.n_services == 3) {
        CHECK(strings_are(list.services[0].addrs, list.services[0].n_addrs, kept_addrs, 2));
        CHECK(strings_are(list.services[0].ports, list.services[0].n_ports, kept_ports, 1));
        CHECK(list.services[1].n_addrs == 0 && list.services[1].n_ports == 0);
        CHECK(list.services[2].n_addrs == 0 && list.services[2].n_ports == 0);
    }
    ts_services_clear(&list);

    /* What people call one: its display name, else its name without "svc:", else its name; a
     * display name that isn't a string, or holds U+0000, is none. */
    CHECK(parse_services("{\"svc:a\":{\"Name\":\"svc:web\",\"DisplayName\":\"\"},"
                         "\"svc:b\":{\"Name\":\"plain\"},\"svc:c\":{\"Name\":\"svc:\"},"
                         "\"svc:d\":{\"Name\":\"svc:db\",\"DisplayName\":7},"
                         "\"svc:e\":{\"Name\":\"svc:mail\",\"DisplayName\":\"x\\u0000\"}}",
                         &list));
    CHECK(list.n_services == 5);
    if (list.n_services == 5) {
        CHECK_STR(list.services[0].label, "db");
        CHECK_STR(list.services[1].label, "mail");
        CHECK_STR(list.services[2].label, "plain");
        CHECK_STR(list.services[3].label, "svc:");
        CHECK_STR(list.services[4].label, "web");
    }
    ts_services_clear(&list);

    /* Ordered by label ignoring ASCII case, then exactly, then by name. */
    CHECK(parse_services("{\"svc:b\":{},\"svc:z\":{\"DisplayName\":\"A\"},"
                         "\"svc:y\":{\"DisplayName\":\"a\"},\"svc:x\":{\"DisplayName\":\"a\"},"
                         "\"svc:c\":{\"DisplayName\":\"\xc3\x89t\xc3\xa9\"}}",
                         &list));
    CHECK(list.n_services == 5);
    if (list.n_services == 5) {
        CHECK_STR(list.services[0].name, "svc:z");
        CHECK_STR(list.services[1].name, "svc:x");
        CHECK_STR(list.services[2].name, "svc:y");
        CHECK_STR(list.services[3].name, "svc:b");
        CHECK_STR(list.services[4].name, "svc:c");
    }
    ts_services_clear(&list);
}

/* Many services, as a big tailnet may have, in the order tailscaled's encoder writes them. */
static void test_services_many(void)
{
    ts_strbuf b;
    char *json;
    size_t len;
    ts_services list;
    bool sorted = true;

    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, "{");
    for (int i = 0; i < 500; i++) {
        char entry[160];

        snprintf(entry, sizeof entry,
                 "%s\"svc:s%03d\":{\"Name\":\"svc:s%03d\",\"DisplayName\":\"%c%03d\","
                 "\"Addrs\":[\"100.64.%d.%d\"],\"Ports\":[\"tcp:%d\"]}",
                 i > 0 ? "," : "", i, i, i % 2 ? 'b' : 'A', 499 - i, i / 250, i % 250 + 1, i + 1);
        ts_strbuf_append_str(&b, entry);
    }
    ts_strbuf_append_str(&b, "}");
    json = ts_strbuf_finish(&b, &len);
    CHECK(json != NULL && ts_services_parse(json, len, &list));
    free(json);
    CHECK(list.n_services == 500);
    for (size_t i = 1; i < list.n_services; i++)
        sorted = sorted && ts_compare_ignoring_case(list.services[i - 1].label,
                                                    list.services[i].label) < 0;
    CHECK(sorted);
    if (list.n_services == 500) {
        CHECK_STR(list.services[0].label, "A001");
        CHECK_STR(list.services[0].name, "svc:s498");
        CHECK_STR(list.services[499].label, "b498");
        CHECK_STR(list.services[499].name, "svc:s001");
        CHECK(list.services[499].n_addrs == 1 && list.services[499].n_ports == 1);
    }
    ts_services_clear(&list);
}

static void check_dns_name(const char *name, const char *suffix, const char *want)
{
    ts_service service;
    char *dns;

    memset(&service, 0, sizeof service);
    service.name = (char *)name;
    dns = ts_service_dns_name(&service, suffix);
    if (want == NULL)
        CHECK(dns == NULL);
    else
        CHECK_STR(dns, want);
    free(dns);
}

static void test_service_dns_name(void)
{
    check_dns_name("svc:web", "example-tailnet.ts.net", "web.example-tailnet.ts.net");
    /* The domain without the dots around it, as `tailscale service list` trims them. */
    check_dns_name("svc:web", ".example-tailnet.ts.net.", "web.example-tailnet.ts.net");
    check_dns_name("svc:web", "..x..", "web.x");
    check_dns_name("svc:web", "", NULL);
    check_dns_name("svc:web", "...", NULL);
    /* A name without "svc:" and a label has none. */
    check_dns_name("web", "example-tailnet.ts.net", NULL);
    check_dns_name("svc:", "example-tailnet.ts.net", NULL);
    check_dns_name("SVC:web", "example-tailnet.ts.net", NULL);
    check_dns_name("", "example-tailnet.ts.net", NULL);
}

static void test_service_hosts(void)
{
    char *router_ips[] = {"100.100.5.5/32", "192.168.1.0/24", "100.100.20.1/32"};
    char *nas_ips[] = {"x/32", "100.100.20.1", "100.100.20.1/32/1", "::ffff:100.100.20.1/128",
                       "FD7A:115C:A1E0:0:0:0:14:1/128"};
    char *wide_ips[] = {"100.100.20.0/24", "100.100.20.1/31", "fd7a:115c:a1e0::14:1/127",
                        "100.100.20.1/032", "100.100.20.1/ 32"};
    char *self_ips[] = {"100.100.1.1/32", "fd7a:115c:a1e0::14:1/128"};
    char *addrs[] = {"100.100.20.1", "fd7a:115c:a1e0::14:1"};
    char *v6_only[] = {"fd7a:115c:a1e0::14:1"};
    char *bad_addrs[] = {"not an address", "100.100.20.1/32"};
    ts_peer peers[4];
    ts_status status;
    ts_service service;
    size_t hosts[5];

    memset(&status, 0, sizeof status);
    memset(peers, 0, sizeof peers);
    memset(&service, 0, sizeof service);
    service.name = "svc:intranet";
    service.addrs = addrs;
    service.n_addrs = 2;
    peers[0].name = "Router";
    peers[0].id = "n3";
    peers[0].allowed_ips = router_ips;
    peers[0].n_allowed_ips = 3;
    peers[1].name = "nas";
    peers[1].id = "n2";
    peers[1].allowed_ips = nas_ips;
    peers[1].n_allowed_ips = 5;
    peers[2].name = "wide";
    peers[2].id = "n4";
    peers[2].allowed_ips = wide_ips;
    peers[2].n_allowed_ips = 5;
    peers[3].name = "router";
    peers[3].id = "n1";
    peers[3].allowed_ips = router_ips;
    peers[3].n_allowed_ips = 3;
    status.self.name = "workstation";
    status.self.id = "n0";
    status.self.allowed_ips = self_ips;
    status.self.n_allowed_ips = 2;
    status.peers = peers;
    status.n_peers = 4;

    /* An address alone among the prefixes routed to it, however IPv6 is written; not a prefix
     * holding it, an IPv4 address mapped to IPv6, or text that isn't a prefix. */
    CHECK(ts_peer_hosts_service(&peers[0], &service));
    CHECK(ts_peer_hosts_service(&peers[1], &service));
    CHECK(!ts_peer_hosts_service(&peers[2], &service));
    CHECK(ts_peer_hosts_service(&status.self, &service));

    /* Without this device, as it isn't known; then with it, first; peers by name ignoring case,
     * then by stable ID. */
    CHECK(ts_service_hosts(&status, &service, hosts, 5) == 3);
    CHECK(hosts[0] == 1 && hosts[1] == 3 && hosts[2] == 0);
    status.have_self = true;
    CHECK(ts_service_hosts(&status, &service, hosts, 5) == 4);
    CHECK(hosts[0] == TS_SERVICE_HOST_SELF && hosts[1] == 1 && hosts[2] == 3 && hosts[3] == 0);
    /* Cut short, it writes the first ones and counts them all. */
    hosts[2] = 99;
    CHECK(ts_service_hosts(&status, &service, hosts, 2) == 4);
    CHECK(hosts[0] == TS_SERVICE_HOST_SELF && hosts[1] == 1 && hosts[2] == 99);
    CHECK(ts_service_hosts(&status, &service, hosts, 1) == 4 && hosts[0] == TS_SERVICE_HOST_SELF);
    CHECK(ts_service_hosts(&status, &service, NULL, 0) == 4);
    status.have_self = false;
    CHECK(ts_service_hosts(&status, &service, hosts, 2) == 3 && hosts[0] == 1 && hosts[1] == 3);

    /* IPv6 alone: the nas, and this device. */
    service.addrs = v6_only;
    service.n_addrs = 1;
    status.have_self = true;
    CHECK(ts_service_hosts(&status, &service, hosts, 5) == 2);
    CHECK(hosts[0] == TS_SERVICE_HOST_SELF && hosts[1] == 1);
    /* Addresses that aren't addresses match nothing; nor does a service without any. */
    service.addrs = bad_addrs;
    service.n_addrs = 2;
    CHECK(ts_service_hosts(&status, &service, hosts, 5) == 0);
    service.n_addrs = 0;
    CHECK(ts_service_hosts(&status, &service, hosts, 5) == 0);

    /* A stable ID listed twice is the first peer's alone, counted and written alike, at any cap:
     * the router with the nas's ID, or with the ID of the wide one, which hosts nothing, is left
     * out. */
    service.addrs = addrs;
    service.n_addrs = 2;
    peers[3].dns_name = "";
    for (int twin = 1; twin <= 2; twin++) {
        peers[3].id = peers[twin].id;
        CHECK(ts_service_hosts(&status, &service, hosts, 5) == 3);
        CHECK(hosts[0] == TS_SERVICE_HOST_SELF && hosts[1] == 1 && hosts[2] == 0);
        hosts[2] = 99;
        CHECK(ts_service_hosts(&status, &service, hosts, 2) == 3);
        CHECK(hosts[0] == TS_SERVICE_HOST_SELF && hosts[1] == 1 && hosts[2] == 99);
    }
}

/* The fixture's services, and the device whose routes carry their addresses. */
static void test_route_is_tailscale_address(void)
{
    static const char *const yes[] = {
        "100.64.0.0/32", "100.127.255.255/32", "100.100.20.1/32", "100.115.91.255/32",
        "100.115.94.0/32", "fd7a:115c:a1e0::14:1/128", "FD7A:115C:A1E0:ffff:ffff:ffff:ffff:ffff/128",
        "fd7a:115c:a1e0::/128",
    };
    static const char *const no[] = {
        /* outside the ranges, or ChromeOS's */
        "100.63.255.255/32", "100.128.0.0/32", "10.0.0.1/32", "100.115.92.0/32",
        "100.115.93.255/32", "fd7a:115c:a1e1::1/128", "fd7a:115c:a0e0::1/128", "::/128",
        "::ffff:100.100.20.1/128",
        /* not one address alone, or no prefix */
        "100.100.20.0/24", "100.100.20.1/31", "fd7a:115c:a1e0::/48", "fd7a:115c:a1e0::1/127",
        "100.100.20.1", "100.100.20.1/032", "100.100.20.1/32 ", "/32", "", "0.0.0.0/0", "::/0",
        "192.168.1.0/24",
    };

    for (size_t i = 0; i < sizeof yes / sizeof yes[0]; i++) {
        if (!ts_route_is_tailscale_address(yes[i]))
            fprintf(stderr, "not a Tailscale address: %s\n", yes[i]);
        CHECK(ts_route_is_tailscale_address(yes[i]));
    }
    for (size_t i = 0; i < sizeof no / sizeof no[0]; i++) {
        if (ts_route_is_tailscale_address(no[i]))
            fprintf(stderr, "a Tailscale address: %s\n", no[i]);
        CHECK(!ts_route_is_tailscale_address(no[i]));
    }
}

static void test_services_fixture_hosts(void)
{
    size_t len;
    char *json = read_fixture("services.json", &len);
    ts_services list;
    ts_status status;
    size_t hosts[8];
    bool ok = ts_services_parse(json, len, &list);

    free(json);
    CHECK(ok && list.n_services == 4);
    if (!ok || list.n_services != 4)
        return;
    load_status(&status);
    for (size_t i = 0; i < list.n_services; i++) {
        size_t n = ts_service_hosts(&status, &list.services[i], hosts, 8);

        /* Metrics' host isn't the router, and this device reaches it through none. */
        if (strcmp(list.services[i].name, "svc:metrics") == 0) {
            CHECK(n == 0);
        } else {
            CHECK(n == 1 && hosts[0] < status.n_peers &&
                  strcmp(status.peers[hosts[0]].name, "home-router") == 0);
        }
    }
    ts_status_clear(&status);
    ts_services_clear(&list);
}

static void test_http_head(void)
{
    static const char length[] = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhel";
    static const char none[] = "HTTP/1.1 204 No Content\r\nContent-Length: 3\r\n\r\n";
    static const char chunked[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n";
    static const char raw[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\n\r\n";
    static const char until_close[] = "HTTP/1.0 403 Forbidden\r\nX-A: b\r\n\r\nfile access denied";
    ts_http_head head;
    size_t len = 0;
    char *built;

    CHECK(ts_http_parse_head(length, strlen(length), &head) == TS_HTTP_OK);
    CHECK(head.status == 200 && head.framing == TS_HTTP_BODY_LENGTH && head.content_length == 5);
    CHECK(head.body_off == strlen(length) - 3);
    CHECK(ts_http_parse_head(none, strlen(none), &head) == TS_HTTP_OK);
    CHECK(head.status == 204 && head.framing == TS_HTTP_BODY_NONE && head.body_off == strlen(none));
    CHECK(ts_http_parse_head(chunked, strlen(chunked), &head) == TS_HTTP_OK);
    CHECK(head.framing == TS_HTTP_BODY_CHUNKED);
    CHECK(ts_http_parse_head(raw, strlen(raw), &head) == TS_HTTP_OK);
    CHECK(head.framing == TS_HTTP_BODY_CLOSE);
    CHECK(ts_http_parse_head(until_close, strlen(until_close), &head) == TS_HTTP_OK);
    CHECK(head.status == 403 && head.framing == TS_HTTP_BODY_CLOSE);
    /* A file of 5 GB, past what a 32-bit system's size_t holds; the largest
     * length 64 bits hold, and one past it. */
    {
        static const char big[] = "HTTP/1.1 200 OK\r\nContent-Length: 5000000000\r\n\r\n";
        static const char most[] = "HTTP/1.1 200 OK\r\nContent-Length: 18446744073709551615\r\n\r\n";
        static const char past[] = "HTTP/1.1 200 OK\r\nContent-Length: 18446744073709551616\r\n\r\n";

        CHECK(ts_http_parse_head(big, strlen(big), &head) == TS_HTTP_OK);
        CHECK(head.framing == TS_HTTP_BODY_LENGTH && head.content_length == 5000000000ULL);
        CHECK(ts_http_parse_head(most, strlen(most), &head) == TS_HTTP_OK);
        CHECK(head.content_length == UINT64_MAX);
        CHECK(ts_http_parse_head(past, strlen(past), &head) == TS_HTTP_ERR_MALFORMED);
    }
    /* Not there yet: the head ends with a blank line. */
    for (size_t n = 0; n < strlen(length) - 3; n++)
        CHECK(ts_http_parse_head(length, n, &head) == TS_HTTP_ERR_TRUNCATED);
    CHECK(ts_http_parse_head("HTTP/2 200 OK\r\n\r\n", 17, &head) == TS_HTTP_ERR_MALFORMED);
    CHECK(ts_http_parse_head("SSH-2.0-x", 9, &head) == TS_HTTP_ERR_MALFORMED);

    built = ts_http_build_upload_head("PUT", "/localapi/v0/file-put/n1/a%20b.txt", 5000000000ULL,
                                      &len);
    CHECK_STR(built, "PUT /localapi/v0/file-put/n1/a%20b.txt HTTP/1.1\r\n"
                     "Host: " TS_HTTP_LOCALAPI_HOST "\r\n"
                     "User-Agent: tailspin\r\n"
                     "Connection: close\r\n"
                     "Content-Type: application/octet-stream\r\n"
                     "Content-Length: 5000000000\r\n\r\n");
    CHECK(built != NULL && len == strlen(built));
    free(built);
    CHECK(ts_http_build_upload_head("PUT", "/a b", 1, &len) == NULL);
    CHECK(ts_http_build_upload_head("P T", "/ab", 1, &len) == NULL);
}

static void test_taildrop_target(void)
{
    CHECK(ts_taildrop_target_from_int(0) == TS_TAILDROP_UNKNOWN);
    CHECK(ts_taildrop_target_from_int(1) == TS_TAILDROP_AVAILABLE);
    CHECK(ts_taildrop_target_from_int(5) == TS_TAILDROP_OFFLINE);
    CHECK(ts_taildrop_target_from_int(9) == TS_TAILDROP_OTHER_USER);
    CHECK(ts_taildrop_target_from_int(10) == TS_TAILDROP_UNKNOWN);
    CHECK(ts_taildrop_target_from_int(-1) == TS_TAILDROP_UNKNOWN);
    CHECK(ts_taildrop_can_send(TS_TAILDROP_AVAILABLE) && ts_taildrop_can_send(TS_TAILDROP_UNKNOWN));
    CHECK_STR(ts_taildrop_target_reason(TS_TAILDROP_AVAILABLE), "");
    CHECK_STR(ts_taildrop_target_reason(TS_TAILDROP_UNKNOWN), "");
    for (int64_t n = 2; n <= 9; n++) {
        ts_taildrop_target target = ts_taildrop_target_from_int(n);
        CHECK(!ts_taildrop_can_send(target));
        CHECK(ts_taildrop_target_reason(target)[0] != '\0');
    }
    CHECK_STR(ts_taildrop_target_reason(TS_TAILDROP_OFFLINE), "The device is offline.");
}

static void check_path(char *path, const char *want)
{
    CHECK_STR(path, want);
    free(path);
}

static void test_taildrop_paths(void)
{
    check_path(ts_taildrop_put_path("nAbc1CNTRL", "report 2024.pdf"),
               "/localapi/v0/file-put/nAbc1CNTRL/report%202024.pdf");
    check_path(ts_taildrop_put_path("n:1", "b?c#d%e+f~g_h-i.j"),
               "/localapi/v0/file-put/n%3A1/b%3Fc%23d%25e%2Bf~g_h-i.j");
    check_path(ts_taildrop_file_path("na\xC3\xAFve.txt"), "/localapi/v0/files/na%C3%AFve.txt");
    check_path(ts_taildrop_file_path("..."), "/localapi/v0/files/...");
    check_path(ts_taildrop_file_path(".hidden"), "/localapi/v0/files/.hidden");

    /* A name, or an ID, that isn't one path segment gets no path. */
    CHECK(ts_taildrop_name_ok("a") && ts_taildrop_name_ok("...") && ts_taildrop_name_ok(".a"));
    CHECK(!ts_taildrop_name_ok("") && !ts_taildrop_name_ok(".") && !ts_taildrop_name_ok(".."));
    CHECK(!ts_taildrop_name_ok("/") && !ts_taildrop_name_ok("a/b") && !ts_taildrop_name_ok("../x"));
    CHECK(ts_taildrop_file_path("") == NULL && ts_taildrop_file_path(".") == NULL);
    CHECK(ts_taildrop_file_path("..") == NULL && ts_taildrop_file_path("a/b") == NULL);
    CHECK(ts_taildrop_put_path("", "a") == NULL && ts_taildrop_put_path("..", "a") == NULL);
    CHECK(ts_taildrop_put_path("n/1", "a") == NULL && ts_taildrop_put_path("n1", ".") == NULL);
    CHECK(ts_taildrop_put_path("n1", "") == NULL && ts_taildrop_put_path("n1", "a/b") == NULL);
}

/* A sender's stable ID as long as Tailscale's are: a name takes 255 - 26 = 229 bytes. */
#define SENDER "nAbCdEfGhIj1CNTRL"

static void check_send_name_to(const char *local, bool windows, const char *want)
{
    char *name = ts_taildrop_send_name(local, SENDER, windows);

    CHECK_STR(name, want);
    free(name);
}

static void check_send_name(const char *local, const char *want)
{
    check_send_name_to(local, false, want);
}

static void test_taildrop_send_name(void)
{
    char long_name[410], want[300];
    char *name;

    check_send_name("report.pdf", "report.pdf");
    check_send_name("Screenshot from 2020-01-01 12:00:00.png", "Screenshot from 2020-01-01 12_00_00.png");
    check_send_name("a\\b*c\"d<e>f|g", "a_b_c_d_e_f_g");
    check_send_name("  spaced  ", "spaced");
    check_send_name("\xC2\xA0nbsp\xE3\x80\x80", "nbsp");
    check_send_name("tab\there\x7F", "tab_here_");
    check_send_name("bad\xFF" "byte\xC3", "bad_byte_");
    check_send_name("zero\xE2\x80\x8Bwidth\xEF\xBB\xBF", "zero_width_");
    /* Unicode 17's other format characters: U+0600, U+110BD, U+13430, U+1D173, and the
     * tag characters of a subdivision flag, U+E0067 and U+E007F. */
    check_send_name("a\xD8\x80" "b\xF0\x91\x82\xBD" "c\xF0\x93\x90\xB0" "d\xF0\x9D\x85\xB3" "e",
                    "a_b_c_d_e");
    check_send_name("flag \xF0\x9F\x8F\xB4\xF3\xA0\x81\xA7\xF3\xA0\x81\xBF.png",
                    "flag \xF0\x9F\x8F\xB4__.png");
    check_send_name("caf\xC3\xA9 \xF0\x9F\x8E\x89.txt", "caf\xC3\xA9 \xF0\x9F\x8E\x89.txt");
    check_send_name("", "file");
    check_send_name(".", "file");
    check_send_name("..", "file");
    check_send_name("   ", "file");
    check_send_name("x.partial", "x.partial_");
    check_send_name("y.deleted", "y.deleted_");
    check_send_name(".hidden", ".hidden");

    /* Cut so that NAME.SENDER.partial takes 255 bytes, before the extension. */
    memset(long_name, 'a', 300);
    strcpy(long_name + 300, ".txt");
    memset(want, 'a', 225);
    strcpy(want + 225, ".txt");
    check_send_name(long_name, want);
    long_name[229] = '\0';
    check_send_name(long_name, long_name); /* 229 bytes fit */

    for (int i = 0; i < 200; i++)
        memcpy(long_name + 2 * i, "\xC3\xA9", 2);
    strcpy(long_name + 400 - 4, ".jpg"); /* 198 e-acutes, then .jpg: 400 bytes */
    name = ts_taildrop_send_name(long_name, SENDER, false);
    CHECK(name != NULL && strlen(name) == 228 && strcmp(name + 224, ".jpg") == 0);
    CHECK(name != NULL && memcmp(name, long_name, 224) == 0);
    free(name);

    memset(long_name, 'b', 221);
    strcpy(long_name + 221, ".partial"); /* 229 bytes */
    name = ts_taildrop_send_name(long_name, SENDER, false);
    CHECK(name != NULL && strlen(name) == 229 && strcmp(name + 221, ".partia_") == 0);
    free(name);

    /* A cut leaves no space at the end, nor before the extension. */
    memset(long_name, 'a', 228);
    long_name[228] = ' ';
    memset(long_name + 229, 'b', 40);
    long_name[269] = '\0';
    memset(want, 'a', 228);
    want[228] = '\0';
    check_send_name(long_name, want);
    memcpy(long_name + 227, "\xC2\xA0", 2); /* a no-break space where the cut falls */
    want[227] = '\0';
    check_send_name(long_name, want);
    memset(long_name, 'a', 224);
    long_name[224] = ' ';
    memset(long_name + 225, 'b', 50);
    strcpy(long_name + 275, ".txt");
    memset(want, 'a', 224);
    strcpy(want + 224, ".txt");
    check_send_name(long_name, want);

    /* Without a sender's ID the receiver adds ".partial" only; a long one leaves 16 bytes. */
    memset(long_name, 'c', 300);
    long_name[300] = '\0';
    name = ts_taildrop_send_name(long_name, "", false);
    CHECK(name != NULL && strlen(name) == 247);
    free(name);
    memset(want, 'n', 299);
    want[299] = '\0';
    name = ts_taildrop_send_name("abcdefghijklmnopqrstuvwxyz.txt", want, false);
    CHECK_STR(name, "abcdefghijklmnop");
    free(name);

    /* Windows keeps devices' names, before any extension, in any case. */
    check_send_name_to("con", true, "con_");
    check_send_name_to("CON.txt", true, "CON_.txt");
    check_send_name_to("aux.c", true, "aux_.c");
    check_send_name_to("Nul .tar.gz", true, "Nul_ .tar.gz");
    check_send_name_to("prn", true, "prn_");
    check_send_name_to("com1.log", true, "com1_.log");
    check_send_name_to("LPT9", true, "LPT9_");
    check_send_name_to("COM\xC2\xB9.txt", true, "COM\xC2\xB9_.txt");
    check_send_name_to("conin$", true, "conin$_");
    check_send_name_to("CONOUT$.x", true, "CONOUT$_.x");
    check_send_name_to("com0", true, "com0");
    check_send_name_to("console.txt", true, "console.txt");
    check_send_name_to("aux:c", true, "aux_c");
    check_send_name_to(".con", true, ".con");
    check_send_name_to("con", false, "con");
    check_send_name_to("aux.c", false, "aux.c");
    /* Windows refuses '?' too, where tailscaled doesn't. */
    check_send_name_to("report.pdf?dl=1", true, "report.pdf_dl=1");
    check_send_name_to("Why?.txt", true, "Why_.txt");
    check_send_name_to("Why?.txt", false, "Why?.txt");
    memcpy(long_name, "con.", 4);
    memset(long_name + 4, 'x', 300);
    long_name[304] = '\0';
    name = ts_taildrop_send_name(long_name, SENDER, true);
    CHECK(name != NULL && strlen(name) == 229 && strncmp(name, "con_.xxx", 8) == 0);
    free(name);
    memcpy(long_name, "con", 3); /* the cut leaves the device's name alone */
    memset(long_name + 3, ' ', 300);
    strcpy(long_name + 303, "x");
    check_send_name_to(long_name, true, "con_");
}

static void test_taildrop_access_denied(void)
{
    CHECK(ts_taildrop_access_denied(403, "file access denied\n", 19));
    CHECK(ts_taildrop_access_denied(403, "file access denied", 18));
    CHECK(!ts_taildrop_access_denied(403, "Taildrop disabled; no storage directory\n", 40));
    CHECK(!ts_taildrop_access_denied(500, "file access denied\n", 19));
    CHECK(!ts_taildrop_access_denied(403, "file access denied, and more\n", 29));
    CHECK(!ts_taildrop_access_denied(403, NULL, 0));
    CHECK(!ts_taildrop_access_denied(403, "", 0));
}

static void test_taildrop_waiting(void)
{
    static const char two[] = "[{\"Name\":\"a.txt\",\"Size\":12},{\"Name\":\"b c.pdf\",\"Size\":3000000000}]";
    ts_waiting_file *files;
    size_t n;

    CHECK(ts_taildrop_parse_waiting("null", 4, &files, &n) && files == NULL && n == 0);
    CHECK(ts_taildrop_parse_waiting("[]\n", 3, &files, &n) && files == NULL && n == 0);
    CHECK(ts_taildrop_parse_waiting(two, strlen(two), &files, &n) && n == 2);
    if (files != NULL && n == 2) {
        CHECK_STR(files[0].name, "a.txt");
        CHECK(files[0].size == 12);
        CHECK_STR(files[1].name, "b c.pdf");
        CHECK(files[1].size == 3000000000LL);
    }
    ts_waiting_files_free(files, n);
    CHECK(!ts_taildrop_parse_waiting("{}", 2, &files, &n) && files == NULL && n == 0);
    CHECK(!ts_taildrop_parse_waiting("[1]", 3, &files, &n) && files == NULL);
    CHECK(!ts_taildrop_parse_waiting("[{\"Size\":1}]", 12, &files, &n) && files == NULL);
    CHECK(!ts_taildrop_parse_waiting("nope", 4, &files, &n) && files == NULL);
}

static void test_status_taildrop(void)
{
    const char *json = "{\"BackendState\":\"Running\",\"Peer\":{"
                       "\"a\":{\"ID\":\"n1\",\"HostName\":\"a\",\"TaildropTarget\":1},"
                       "\"b\":{\"ID\":\"n2\",\"HostName\":\"b\",\"TaildropTarget\":5},"
                       "\"c\":{\"ID\":\"n3\",\"HostName\":\"c\",\"TaildropTarget\":9},"
                       "\"d\":{\"ID\":\"n4\",\"HostName\":\"d\",\"TaildropTarget\":42},"
                       "\"e\":{\"ID\":\"n5\",\"HostName\":\"e\"}}}";
    ts_status s;

    CHECK(ts_status_parse(json, strlen(json), &s));
    CHECK(ts_status_find_peer(&s, "n1") != NULL &&
          ts_status_find_peer(&s, "n1")->taildrop_target == TS_TAILDROP_AVAILABLE);
    CHECK(ts_status_find_peer(&s, "n2") != NULL &&
          ts_status_find_peer(&s, "n2")->taildrop_target == TS_TAILDROP_OFFLINE);
    CHECK(ts_status_find_peer(&s, "n3") != NULL &&
          ts_status_find_peer(&s, "n3")->taildrop_target == TS_TAILDROP_OTHER_USER);
    CHECK(ts_status_find_peer(&s, "n4") != NULL &&
          ts_status_find_peer(&s, "n4")->taildrop_target == TS_TAILDROP_UNKNOWN);
    CHECK(ts_status_find_peer(&s, "n5") != NULL &&
          ts_status_find_peer(&s, "n5")->taildrop_target == TS_TAILDROP_UNKNOWN);
    ts_status_clear(&s);
}

static int remove_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
    (void)st;
    (void)flag;
    (void)ftw;
    return remove(path);
}

static void write_file(const char *path, const char *data, size_t len)
{
    FILE *f = fopen(path, "wb");

    CHECK(f != NULL);
    if (f == NULL)
        return;
    CHECK(fwrite(data, 1, len, f) == len);
    fclose(f);
}

/* The file's bytes, malloc'd, or NULL. */
static char *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    char *buf = malloc(1 << 20);
    size_t n = 0;

    if (f == NULL || buf == NULL) {
        if (f != NULL)
            fclose(f);
        free(buf);
        return NULL;
    }
    n = fread(buf, 1, 1 << 20, f);
    fclose(f);
    *len = n;
    return buf;
}

/* The mode the archive at path gives the entry called name, or -1. */
static long archive_mode(const char *path, const char *name)
{
    size_t len = 0;
    char *buf = slurp(path, &len);
    long mode = -1;

    for (size_t off = 0; buf != NULL && off + 512 <= len; off += 512) {
        if (strncmp(buf + off, name, 100) == 0) {
            mode = strtol(buf + off + 100, NULL, 8);
            break;
        }
    }
    free(buf);
    return mode;
}

/* Reads the whole archive into path, in pieces of changing sizes: how many bytes. */
static uint64_t read_archive(ts_tar *t, const char *path)
{
    static const size_t steps[] = {1, 7, 513, 4096, 100000};
    FILE *f = fopen(path, "wb");
    char *buf = malloc(100000);
    uint64_t total = 0;

    CHECK(f != NULL && buf != NULL);
    for (size_t i = 0; f != NULL && buf != NULL; i++) {
        ssize_t got = ts_tar_read(t, buf, steps[i % 5]);
        CHECK(got >= 0);
        if (got <= 0)
            break;
        CHECK(fwrite(buf, 1, (size_t)got, f) == (size_t)got);
        total += (uint64_t)got;
    }
    if (f != NULL)
        fclose(f);
    free(buf);
    return total;
}

static void test_tar(void)
{
    const char *tmp = getenv("TMPDIR");
    char root[256], path[1024], other[1024], command[2200], long_dir[121], long_file[151];
    char long_target[151], data[1000];
    size_t len = 0;
    char *got, *where = NULL;
    ts_tar *t;
    int err = 0;
    uint64_t size, total;

    snprintf(root, sizeof root, "%s/tailspin-tar-XXXXXX", tmp != NULL && tmp[0] != '\0' ? tmp : "/tmp");
    CHECK(mkdtemp(root) != NULL);
    memset(long_dir, 'd', 120);
    long_dir[120] = '\0';
    memset(long_file, 'f', 150);
    long_file[150] = '\0';
    memset(long_target, 't', 150);
    long_target[150] = '\0';
    for (size_t i = 0; i < sizeof data; i++)
        data[i] = (char)(i * 7);

    snprintf(path, sizeof path, "%s/Photos", root);
    CHECK(mkdir(path, 0755) == 0);
    snprintf(path, sizeof path, "%s/Photos/a.txt", root);
    write_file(path, "hello", 5);
    snprintf(path, sizeof path, "%s/Photos/empty", root);
    write_file(path, "", 0);
    snprintf(path, sizeof path, "%s/Photos/sub", root);
    CHECK(mkdir(path, 0700) == 0);
    snprintf(path, sizeof path, "%s/Photos/sub/b.bin", root);
    write_file(path, data, sizeof data);
    snprintf(path, sizeof path, "%s/Photos/%s", root, long_dir);
    CHECK(mkdir(path, 0755) == 0);
    snprintf(path, sizeof path, "%s/Photos/%s/%s", root, long_dir, long_file);
    write_file(path, "long", 4);
    /* Photos/DIR/short.txt: past 100 bytes, it goes in the prefix and name fields. */
    snprintf(path, sizeof path, "%s/Photos/%s/short.txt", root, long_dir);
    write_file(path, "short", 5);
    snprintf(path, sizeof path, "%s/Photos/link", root);
    CHECK(symlink("sub/b.bin", path) == 0);
    snprintf(path, sizeof path, "%s/Photos/long-link", root);
    CHECK(symlink(long_target, path) == 0);
    snprintf(path, sizeof path, "%s/Photos/pipe", root);
    CHECK(mkfifo(path, 0600) == 0);
    snprintf(path, sizeof path, "%s/Photos/run", root);
    write_file(path, "#!/bin/sh\n", 10);
    CHECK(chmod(path, 04755) == 0);
    snprintf(path, sizeof path, "%s/Photos/shared", root);
    CHECK(mkdir(path, 0755) == 0 && chmod(path, 03775) == 0);

    snprintf(path, sizeof path, "%s/Photos", root);
    t = ts_tar_open(path, "Photos", -1, &err, &where);
    CHECK(t != NULL && err == 0 && where == NULL);
    if (t != NULL) {
        size = ts_tar_size(t);
        CHECK(size % 512 == 0);
        snprintf(other, sizeof other, "%s/Photos.tar", root);
        total = read_archive(t, other);
        CHECK(total == size);
        CHECK(ts_tar_read(t, data, sizeof data) == 0);
        CHECK(ts_tar_failed(t) == NULL);
        ts_tar_free(t);
        /* No setuid, setgid or sticky bit, for files that say they're root's. */
        CHECK(archive_mode(other, "Photos/run") == 0755);
        CHECK(archive_mode(other, "Photos/shared/") == 0775);

        snprintf(path, sizeof path, "%s/out", root);
        CHECK(mkdir(path, 0755) == 0);
        snprintf(command, sizeof command, "tar -xf '%s' -C '%s'", other, path);
        CHECK(system(command) == 0);
        snprintf(path, sizeof path, "%s/out/Photos/a.txt", root);
        got = slurp(path, &len);
        CHECK(got != NULL && len == 5 && memcmp(got, "hello", 5) == 0);
        free(got);
        snprintf(path, sizeof path, "%s/out/Photos/empty", root);
        got = slurp(path, &len);
        CHECK(got != NULL && len == 0);
        free(got);
        snprintf(path, sizeof path, "%s/out/Photos/sub/b.bin", root);
        got = slurp(path, &len);
        for (size_t i = 0; i < sizeof data; i++)
            data[i] = (char)(i * 7);
        CHECK(got != NULL && len == sizeof data && memcmp(got, data, sizeof data) == 0);
        free(got);
        snprintf(path, sizeof path, "%s/out/Photos/%s/%s", root, long_dir, long_file);
        got = slurp(path, &len);
        CHECK(got != NULL && len == 4 && memcmp(got, "long", 4) == 0);
        free(got);
        snprintf(path, sizeof path, "%s/out/Photos/%s/short.txt", root, long_dir);
        got = slurp(path, &len);
        CHECK(got != NULL && len == 5 && memcmp(got, "short", 5) == 0);
        free(got);
        snprintf(path, sizeof path, "%s/out/Photos/link", root);
        len = (size_t)readlink(path, other, sizeof other - 1);
        CHECK(len == 9 && memcmp(other, "sub/b.bin", 9) == 0);
        snprintf(path, sizeof path, "%s/out/Photos/long-link", root);
        len = (size_t)readlink(path, other, sizeof other - 1);
        CHECK(len == 150 && memcmp(other, long_target, 150) == 0);
        snprintf(path, sizeof path, "%s/out/Photos/pipe", root);
        CHECK(access(path, F_OK) != 0);
    }

    /* A file that shrinks after the listing ends the archive early. */
    snprintf(path, sizeof path, "%s/Photos/pipe", root);
    CHECK(unlink(path) == 0);
    snprintf(path, sizeof path, "%s/Photos", root);
    t = ts_tar_open(path, "Photos", -1, &err, &where);
    CHECK(t != NULL);
    if (t != NULL) {
        size = ts_tar_size(t);
        snprintf(path, sizeof path, "%s/Photos/sub/b.bin", root);
        CHECK(truncate(path, 10) == 0);
        snprintf(other, sizeof other, "%s/short.tar", root);
        total = read_archive(t, other);
        CHECK(total < size);
        CHECK(ts_tar_failed(t) != NULL && strcmp(ts_tar_failed(t), path) == 0);
        ts_tar_free(t);
    }

    /* A file gone since the listing fails the archive, which names it. */
    snprintf(path, sizeof path, "%s/Photos", root);
    t = ts_tar_open(path, "Photos", -1, &err, &where);
    CHECK(t != NULL);
    if (t != NULL) {
        ssize_t piece;

        snprintf(path, sizeof path, "%s/Photos/a.txt", root);
        snprintf(other, sizeof other, "%s/a.txt", root);
        CHECK(rename(path, other) == 0);
        do
            piece = ts_tar_read(t, data, sizeof data);
        while (piece > 0);
        CHECK(piece == -1 && errno == ENOENT);
        CHECK(ts_tar_failed(t) != NULL && strcmp(ts_tar_failed(t), path) == 0);
        ts_tar_free(t);
        CHECK(rename(other, path) == 0);
    }

    snprintf(path, sizeof path, "%s/missing", root);
    CHECK(ts_tar_open(path, "missing", -1, &err, &where) == NULL && err == ENOENT);
    CHECK(where != NULL && strcmp(where, path) == 0);
    free(where);
    snprintf(path, sizeof path, "%s/Photos/a.txt", root);
    CHECK(ts_tar_open(path, "a.txt", -1, &err, &where) == NULL && err == ENOTDIR && where == NULL);
    /* The folder's name in the archive is one path segment, so that every entry's is under it. */
    snprintf(path, sizeof path, "%s/Photos", root);
    CHECK(ts_tar_open(path, "/", -1, &err, &where) == NULL && err == EINVAL && where == NULL);
    CHECK(ts_tar_open(path, "", -1, &err, &where) == NULL && err == EINVAL && where == NULL);
    CHECK(ts_tar_open(path, "..", -1, &err, &where) == NULL && err == EINVAL && where == NULL);
    CHECK(ts_tar_open(path, "a/b", -1, &err, &where) == NULL && err == EINVAL && where == NULL);

    /* What can't be read fails it at once, and is named: a file, and a folder. */
    if (geteuid() != 0) {
        snprintf(path, sizeof path, "%s/Photos/sub/secret", root);
        write_file(path, "no", 2);
        CHECK(chmod(path, 0) == 0);
        snprintf(other, sizeof other, "%s/Photos", root);
        CHECK(ts_tar_open(other, "Photos", -1, &err, &where) == NULL && err == EACCES);
        CHECK(where != NULL && strcmp(where, path) == 0);
        free(where);
        CHECK(chmod(path, 0600) == 0 && unlink(path) == 0);
        snprintf(path, sizeof path, "%s/Photos/locked", root);
        CHECK(mkdir(path, 0) == 0);
        CHECK(ts_tar_open(other, "Photos", -1, &err, &where) == NULL && err == EACCES);
        CHECK(where != NULL && strcmp(where, path) == 0);
        free(where);
        CHECK(rmdir(path) == 0);
    }

    /* Cancelled, the listing stops. */
    {
        int fds[2];

        CHECK(pipe(fds) == 0 && write(fds[1], "x", 1) == 1);
        snprintf(path, sizeof path, "%s/Photos", root);
        CHECK(ts_tar_open(path, "Photos", fds[0], &err, &where) == NULL && err == ECANCELED);
        CHECK(where == NULL);
        close(fds[0]);
        close(fds[1]);
    }

    /* A pipe where a file was listed ends the archive early, without waiting on it. */
    snprintf(path, sizeof path, "%s/Photos", root);
    t = ts_tar_open(path, "Photos", -1, &err, &where);
    CHECK(t != NULL);
    if (t != NULL) {
        size = ts_tar_size(t);
        snprintf(path, sizeof path, "%s/Photos/sub/b.bin", root);
        CHECK(unlink(path) == 0 && mkfifo(path, 0600) == 0);
        snprintf(other, sizeof other, "%s/piped.tar", root);
        total = read_archive(t, other);
        CHECK(total < size);
        CHECK(ts_tar_failed(t) != NULL && strcmp(ts_tar_failed(t), path) == 0);
        ts_tar_free(t);
        CHECK(unlink(path) == 0);
    }

    /* A file of 8 GiB, past what a ustar size field holds, gets a pax size
     * record; sparse, it takes no room, and only the headers are read. */
    snprintf(path, sizeof path, "%s/Big", root);
    CHECK(mkdir(path, 0755) == 0);
    snprintf(path, sizeof path, "%s/Big/huge.bin", root);
    {
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        CHECK(fd >= 0 && ftruncate(fd, (off_t)8 << 30) == 0);
        if (fd >= 0)
            close(fd);
    }
    snprintf(path, sizeof path, "%s/Big", root);
    t = ts_tar_open(path, "Big", -1, &err, &where);
    CHECK(t != NULL);
    if (t != NULL) {
        char head[3 * 512];
        size_t have = 0;

        /* Big/, then huge.bin's pax header and its records, then its ustar header and data. */
        CHECK(ts_tar_size(t) == 512 + 3 * 512 + ((uint64_t)8 << 30) + 2 * 512);
        while (have < sizeof head) {
            ssize_t piece = ts_tar_read(t, head + have, sizeof head - have);
            CHECK(piece > 0);
            if (piece <= 0)
                break;
            have += (size_t)piece;
        }
        CHECK(have == sizeof head && head[512 + 156] == 'x');
        {
            static const char record[] = "size=8589934592\n";
            int found = 0;

            for (size_t i = 1024; i + sizeof record - 1 <= sizeof head && !found; i++)
                found = memcmp(head + i, record, sizeof record - 1) == 0;
            CHECK(found);
        }
        ts_tar_free(t);
    }

    CHECK(nftw(root, remove_entry, 16, FTW_DEPTH | FTW_PHYS) == 0);
}

/* ---- STUN ---- */

/* A Binding Success Response with transaction ID 0..11, its attributes attrs[0, n). */
static size_t stun_response(uint8_t *out, uint16_t type, const uint8_t *attrs, size_t n)
{
    out[0] = (uint8_t)(type >> 8);
    out[1] = (uint8_t)type;
    out[2] = (uint8_t)(n >> 8);
    out[3] = (uint8_t)n;
    out[4] = 0x21;
    out[5] = 0x12;
    out[6] = 0xA4;
    out[7] = 0x42;
    for (int i = 0; i < 12; i++)
        out[8 + i] = (uint8_t)i;
    memcpy(out + 20, attrs, n);
    return 20 + n;
}

static ts_stun_error stun_parse(const uint8_t *attrs, size_t n, char *addr, size_t size)
{
    uint8_t buf[256], txid[TS_STUN_TXID_LEN];
    ts_stun_addr mapped;
    size_t len = stun_response(buf, 0x0101, attrs, n);
    ts_stun_error err = ts_stun_parse_response(buf, len, txid, &mapped);

    addr[0] = '\0';
    if (err == TS_STUN_OK) {
        CHECK(memcmp(txid, buf + 8, sizeof txid) == 0);
        ts_stun_addr_format(&mapped, addr, size);
    }
    return err;
}

static void test_stun(void)
{
    uint8_t txid[TS_STUN_TXID_LEN], request[TS_STUN_REQUEST_LEN], buf[256], got[TS_STUN_TXID_LEN];
    static const uint8_t want_request[TS_STUN_REQUEST_LEN] = {
        0x00, 0x01, 0x00, 0x14, 0x21, 0x12, 0xa4, 0x42, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
        0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x80, 0x22, 0x00, 0x08, 't',  'a',  'i',  'l',
        'n',  'o',  'd',  'e',  0x80, 0x28, 0x00, 0x04, 0x8a, 0xab, 0xad, 0x90};
    /* XOR-MAPPED-ADDRESS 192.0.2.1:41641: the port XOR 0x2112, the address XOR the cookie. */
    static const uint8_t xor_v4[] = {0x00, 0x20, 0x00, 0x08, 0x00, 0x01, 0x83, 0xbb,
                                     0xe1, 0x12, 0xa6, 0x43};
    static const uint8_t old_xor_v4[] = {0x80, 0x20, 0x00, 0x08, 0x00, 0x01, 0x83, 0xbb,
                                         0xe1, 0x12, 0xa6, 0x43};
    static const uint8_t mapped_v4[] = {0x00, 0x01, 0x00, 0x08, 0x00, 0x01, 0xa2, 0xa9,
                                        198,  51,   100,  7};
    /* 2001:db8::1, XOR the cookie and the transaction ID 0..11 */
    static const uint8_t xor_v6[] = {0x00, 0x20, 0x00, 0x14, 0x00, 0x02, 0x83, 0xbb,
                                     0x01, 0x13, 0xa9, 0xfa, 0x00, 0x01, 0x02, 0x03,
                                     0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0a};
    /* ::ffff:203.0.113.9, which is IPv4, not XOR'ed */
    static const uint8_t mapped_v4_in_v6[] = {0x00, 0x01, 0x00, 0x14, 0x00, 0x02, 0x00, 0x50,
                                              0,    0,    0,    0,    0,    0,    0,    0,
                                              0,    0,    0xff, 0xff, 203,  0,    113,  9};
    char addr[64];
    uint8_t attrs[64];
    ts_stun_addr mapped;

    for (int i = 0; i < TS_STUN_TXID_LEN; i++)
        txid[i] = (uint8_t)i;
    ts_stun_request(txid, request);
    CHECK(memcmp(request, want_request, sizeof request) == 0);

    CHECK(stun_parse(xor_v4, sizeof xor_v4, addr, sizeof addr) == TS_STUN_OK);
    CHECK_STR(addr, "192.0.2.1:41641");
    CHECK(stun_parse(old_xor_v4, sizeof old_xor_v4, addr, sizeof addr) == TS_STUN_OK);
    CHECK_STR(addr, "192.0.2.1:41641");
    CHECK(stun_parse(mapped_v4, sizeof mapped_v4, addr, sizeof addr) == TS_STUN_OK);
    CHECK_STR(addr, "198.51.100.7:41641");
    CHECK(stun_parse(xor_v6, sizeof xor_v6, addr, sizeof addr) == TS_STUN_OK);
    CHECK_STR(addr, "[2001:db8::1]:41641");
    CHECK(stun_parse(mapped_v4_in_v6, sizeof mapped_v4_in_v6, addr, sizeof addr) == TS_STUN_OK);
    CHECK_STR(addr, "203.0.113.9:80");

    /* XOR-MAPPED-ADDRESS wins over MAPPED-ADDRESS, either first; other attributes, padded, are skipped. */
    memcpy(attrs, mapped_v4, sizeof mapped_v4);
    memcpy(attrs + sizeof mapped_v4, xor_v4, sizeof xor_v4);
    CHECK(stun_parse(attrs, sizeof mapped_v4 + sizeof xor_v4, addr, sizeof addr) == TS_STUN_OK);
    CHECK_STR(addr, "192.0.2.1:41641");
    memcpy(attrs, (const uint8_t[]){0x80, 0x22, 0x00, 0x05, 'h', 'e', 'l', 'l', 'o', 0, 0, 0}, 12);
    memcpy(attrs + 12, mapped_v4, sizeof mapped_v4);
    CHECK(stun_parse(attrs, 12 + sizeof mapped_v4, addr, sizeof addr) == TS_STUN_OK);
    CHECK_STR(addr, "198.51.100.7:41641");

    /* Bytes after the message are ignored. */
    {
        size_t len = stun_response(buf, 0x0101, xor_v4, sizeof xor_v4);
        memset(buf + len, 0xEE, 16);
        CHECK(ts_stun_parse_response(buf, len + 16, got, &mapped) == TS_STUN_OK);
    }

    /* Not STUN; not a success; malformed. */
    {
        size_t len = stun_response(buf, 0x0101, xor_v4, sizeof xor_v4);
        CHECK(ts_stun_parse_response(buf, 19, got, &mapped) == TS_STUN_NOT_STUN);
        CHECK(ts_stun_parse_response(buf, 0, got, &mapped) == TS_STUN_NOT_STUN);
        buf[4] ^= 1;
        CHECK(ts_stun_parse_response(buf, len, got, &mapped) == TS_STUN_NOT_STUN);
        buf[4] ^= 1;
        buf[0] |= 0x40;
        CHECK(ts_stun_parse_response(buf, len, got, &mapped) == TS_STUN_NOT_STUN);
        buf[0] &= 0x3F;
        buf[1] = 0x11; /* an error response */
        CHECK(ts_stun_parse_response(buf, len, got, &mapped) == TS_STUN_NOT_SUCCESS);
        buf[1] = 0x01;
        /* Every message cut short claims more than it has. */
        for (size_t cut = 20; cut < len; cut++)
            CHECK(ts_stun_parse_response(buf, cut, got, &mapped) == TS_STUN_MALFORMED);
        CHECK(ts_stun_parse_response(buf, len, got, &mapped) == TS_STUN_OK);
    }
    CHECK(stun_parse(attrs, 0, addr, sizeof addr) == TS_STUN_MALFORMED);
    CHECK(stun_parse((const uint8_t[]){0x00, 0x20, 0x00, 0x08, 0x00, 0x03, 0x83, 0xbb, 1, 2, 3, 4}, 12,
                     addr, sizeof addr) == TS_STUN_MALFORMED); /* family 3 */
    CHECK(stun_parse((const uint8_t[]){0x00, 0x20, 0x00, 0x06, 0x00, 0x01, 0x83, 0xbb, 1, 2, 0, 0}, 12,
                     addr, sizeof addr) == TS_STUN_MALFORMED); /* an address cut short */
    CHECK(stun_parse((const uint8_t[]){0x00, 0x20, 0x00, 0x09, 0x00, 0x01, 0x83, 0xbb, 1, 2, 3, 4}, 12,
                     addr, sizeof addr) == TS_STUN_MALFORMED); /* its padding past the message */
    CHECK(stun_parse((const uint8_t[]){0x80, 0x22, 0x00}, 3, addr, sizeof addr) == TS_STUN_MALFORMED);

    /* Any bytes: never read past their end (ASan), and an answer only when whole. */
    {
        uint32_t seed = 12345;
        for (int round = 0; round < 20000; round++) {
            size_t len = 20 + (size_t)(round % 40);
            for (size_t i = 0; i < len; i++) {
                seed = seed * 1103515245u + 12345u;
                buf[i] = (uint8_t)(seed >> 16);
            }
            buf[0] = 0x01;
            buf[1] = 0x01;
            buf[2] = 0;
            buf[3] = (uint8_t)((round / 40) % 44);
            memcpy(buf + 4, "\x21\x12\xa4\x42", 4);
            if (ts_stun_parse_response(buf, len, got, &mapped) == TS_STUN_OK)
                CHECK(20 + (size_t)buf[3] <= len);
        }
    }
}

/* ---- The DERP map ---- */

static void test_derp_map(void)
{
    static const char map_json[] =
        "{\"HomeParams\":{\"RegionScore\":{\"2\":0.25e1,\"1\":1.5,\"7\":-2,\"x\":3}},"
        "\"Regions\":{"
        "\"2\":{\"RegionID\":2,\"RegionCode\":\"fra\",\"RegionName\":\"Frankfurt\",\"Avoid\":true,"
        "\"Nodes\":[{\"Name\":\"2a\",\"RegionID\":2,\"HostName\":\"derp2a.example\",\"IPv4\":\"192.0.2.2\","
        "\"IPv6\":\"none\",\"STUNPort\":-1,\"DERPPort\":8443,\"CanPort80\":true},7,"
        "{\"Name\":\"2b\",\"HostName\":\"derp2b.example\",\"STUNOnly\":true,\"STUNTestIP\":\"127.0.0.1\"}]},"
        "\"1\":{\"RegionID\":1,\"RegionCode\":\"nyc\",\"RegionName\":\"New York City\","
        "\"NoMeasureNoHome\":true,\"Nodes\":[]},"
        "\"0\":{\"RegionCode\":\"zero\"},\"x\":{\"RegionCode\":\"x\"},\"-3\":{},"
        "\"9007199254740992\":{\"RegionCode\":\"too big\"},"
        "\"9007199254740991\":{\"RegionCode\":\"big\"},"
        "\"3\":5,\"1\":{\"RegionCode\":\"again\"}},\"omitDefaultRegions\":true}";
    static const char nul_keys[] = "{\"Regions\":{\"1\\u0000\":{\"RegionCode\":\"nul\"},"
                                   "\"2\":{\"RegionCode\":\"fra\"}},"
                                   "\"HomeParams\":{\"RegionScore\":{\"2\\u0000\":3}}}";
    static const char huge_score[] = "{\"Regions\":{\"1\":{\"RegionCode\":\"a\"},"
                                     "\"2\":{\"RegionCode\":\"b\"}},"
                                     "\"HomeParams\":{\"RegionScore\":{\"1\":1e999,\"2\":3}}}";
    ts_derp_map map;
    const ts_derp_region *r;

    CHECK(ts_derp_map_parse("null", 4, &map) && map.n_regions == 0 && map.regions == NULL);
    CHECK(ts_derp_map_parse("{}", 2, &map) && map.n_regions == 0);
    CHECK(!ts_derp_map_parse("[]", 2, &map) && map.n_regions == 0);
    CHECK(!ts_derp_map_parse("{\"Regions\":", 11, &map) && map.n_regions == 0);

    CHECK(ts_derp_map_parse(map_json, sizeof map_json - 1, &map));
    CHECK(map.n_regions == 3);
    if (map.n_regions == 3) {
        CHECK(map.regions[0].id == 1 && map.regions[1].id == 2 &&
              map.regions[2].id == 9007199254740991);
        r = &map.regions[0];
        CHECK_STR(r->code, "nyc");
        CHECK_STR(r->name, "New York City");
        CHECK(r->no_measure_no_home && !r->avoid && r->n_nodes == 0 && r->score == 1.5);
        r = ts_derp_map_find(&map, 2);
        CHECK(r == &map.regions[1]);
        CHECK(r->avoid && !r->no_measure_no_home && r->score == 2.5 && r->n_nodes == 2);
        if (r->n_nodes == 2) {
            CHECK_STR(r->nodes[0].host_name, "derp2a.example");
            CHECK_STR(r->nodes[0].ipv4, "192.0.2.2");
            CHECK_STR(r->nodes[0].ipv6, "none");
            CHECK_STR(r->nodes[0].stun_test_ip, "");
            CHECK(r->nodes[0].stun_port == -1 && r->nodes[0].derp_port == 8443 &&
                  r->nodes[0].can_port80 && !r->nodes[0].stun_only);
            CHECK_STR(r->nodes[1].ipv4, "");
            CHECK_STR(r->nodes[1].stun_test_ip, "127.0.0.1");
            CHECK(r->nodes[1].stun_only && r->nodes[1].stun_port == 0 && !r->nodes[1].can_port80);
        }
        CHECK_STR(map.regions[2].code, "big");
        CHECK(map.regions[2].score == 0 && map.regions[2].nodes == NULL);
        CHECK(ts_derp_map_find(&map, 7) == NULL && ts_derp_map_find(&map, 0) == NULL);
    }
    ts_derp_map_clear(&map);
    CHECK(map.n_regions == 0 && map.regions == NULL);

    /* A key holding U+0000 names no region, and gives none a score. */
    CHECK(ts_derp_map_parse(nul_keys, sizeof nul_keys - 1, &map));
    CHECK(map.n_regions == 1 && map.regions != NULL && map.regions[0].id == 2 &&
          map.regions[0].score == 0);
    ts_derp_map_clear(&map);

    /* A score too large for a double gives none, as one of 0 or below does: an infinite one would
     * make a latency of 0 NaN. */
    CHECK(ts_derp_map_parse(huge_score, sizeof huge_score - 1, &map));
    CHECK(map.n_regions == 2 && map.regions != NULL && map.regions[0].score == 0 &&
          map.regions[1].score == 3);
    ts_derp_map_clear(&map);
}

/* ---- The network check's helpers ---- */

static int version_of(const char *ifname, bool up, bool loopback, const char *ip)
{
    struct sockaddr_storage sa;

    memset(&sa, 0, sizeof sa);
    if (strchr(ip, ':') != NULL) {
        ((struct sockaddr_in6 *)&sa)->sin6_family = AF_INET6;
        CHECK(inet_pton(AF_INET6, ip, &((struct sockaddr_in6 *)&sa)->sin6_addr) == 1);
    } else {
        ((struct sockaddr_in *)&sa)->sin_family = AF_INET;
        CHECK(inet_pton(AF_INET, ip, &((struct sockaddr_in *)&sa)->sin_addr) == 1);
    }
    return ts_netcheck_address_version(ifname, up, loopback, (struct sockaddr *)&sa);
}

/* Adds a line of /proc/net/route to table: addresses in the kernel's byte order, printed as numbers. */
static void route_line_on(char *table, size_t size, const char *iface, const char *dest, const char *gateway,
                          unsigned flags, unsigned long metric, const char *mask)
{
    uint32_t d, g, m;
    struct in_addr a;

    inet_pton(AF_INET, dest, &a);
    memcpy(&d, &a, 4);
    inet_pton(AF_INET, gateway, &a);
    memcpy(&g, &a, 4);
    inet_pton(AF_INET, mask, &a);
    memcpy(&m, &a, 4);
    snprintf(table + strlen(table), size - strlen(table), "%s\t%08X\t%08X\t%04X\t0\t0\t%lu\t%08X\t0\t0\t0\n", iface, (unsigned)d,
             (unsigned)g, flags, metric, (unsigned)m);
}

static void route_line(char *table, size_t size, const char *dest, const char *gateway, unsigned flags,
                       unsigned long metric, const char *mask)
{
    route_line_on(table, size, "eth0", dest, gateway, flags, metric, mask);
}

/* The default route's gateway, if a home router's, private; else "". */
static const char *route_gateway(const char *table, char *out, size_t size)
{
    uint8_t gw[4];
    char ifname[TS_NETCHECK_IFNAME];

    if (!ts_netcheck_default_route(table, ifname, gw) || !ts_netcheck_private_ipv4(gw))
        return "";
    snprintf(out, size, "%u.%u.%u.%u", gw[0], gw[1], gw[2], gw[3]);
    return out;
}

/* The default route's interface and gateway, as "IFACE GATEWAY", or "". */
static const char *default_route(const char *table, char *out, size_t size)
{
    uint8_t gw[4];
    char ifname[TS_NETCHECK_IFNAME];

    if (!ts_netcheck_default_route(table, ifname, gw))
        return "";
    snprintf(out, size, "%s %u.%u.%u.%u", ifname, gw[0], gw[1], gw[2], gw[3]);
    return out;
}

static void test_netcheck_helpers(void)
{
    static const char header[] =
        "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n";
    char table[1024], got[32];
    struct sockaddr_storage none;

    CHECK(version_of("eth0", true, false, "192.168.1.5") == 4);
    CHECK(version_of("eth0", false, false, "192.168.1.5") == 0);
    CHECK(version_of("lo", true, true, "127.0.0.1") == 0);
    CHECK(version_of("eth0", true, false, "169.254.3.4") == 0);
    CHECK(version_of("tailscale0", true, false, "100.101.102.103") == 0);
    CHECK(version_of("tailscale1", true, false, "2001:db8::1") == 0);
    CHECK(version_of("wlan0", true, false, "100.64.0.9") == 4); /* an ISP's shared space, elsewhere */
    CHECK(version_of("wlan0", true, false, "2001:db8::5") == 6);
    CHECK(version_of("wlan0", true, false, "fe80::1") == 0);
    CHECK(version_of("wlan0", true, false, "fd7a:115c:a1e0::1") == 0); /* Tailscale's own */
    CHECK(version_of("wlan0", true, false, "fd12:3456::7") == 6);      /* unique local, translated */
    CHECK(version_of("wlan0", true, false, "fc00::1") == 6);
    CHECK(version_of("wlan0", true, false, "fe00::1") == 0);
    CHECK(ts_netcheck_address_version("eth0", true, false, NULL) == 0);
    memset(&none, 0, sizeof none);
    CHECK(ts_netcheck_address_version("eth0", true, false, (struct sockaddr *)&none) == 0);

    /* The default route's gateway: the lowest metric's, if private. */
    snprintf(table, sizeof table, "%s", header);
    route_line(table, sizeof table, "0.0.0.0", "192.168.1.1", 0x3, 100, "0.0.0.0");
    route_line(table, sizeof table, "192.168.1.0", "0.0.0.0", 0x1, 100, "255.255.255.0");
    CHECK_STR(route_gateway(table, got, sizeof got), "192.168.1.1");

    snprintf(table, sizeof table, "%s", header);
    route_line(table, sizeof table, "0.0.0.0", "10.0.0.1", 0x3, 600, "0.0.0.0");
    route_line(table, sizeof table, "0.0.0.0", "172.20.0.1", 0x3, 100, "0.0.0.0");
    CHECK_STR(route_gateway(table, got, sizeof got), "172.20.0.1");

    snprintf(table, sizeof table, "%s", header);
    route_line(table, sizeof table, "0.0.0.0", "172.31.255.1", 0x3, 5, "0.0.0.0");
    CHECK_STR(route_gateway(table, got, sizeof got), "172.31.255.1");

    /* Not private: a public gateway, the lowest metric's though a private one follows. */
    snprintf(table, sizeof table, "%s", header);
    route_line(table, sizeof table, "0.0.0.0", "203.0.113.1", 0x3, 100, "0.0.0.0");
    route_line(table, sizeof table, "0.0.0.0", "192.168.0.1", 0x3, 200, "0.0.0.0");
    CHECK_STR(route_gateway(table, got, sizeof got), "");
    snprintf(table, sizeof table, "%s", header);
    route_line(table, sizeof table, "0.0.0.0", "172.32.0.1", 0x3, 100, "0.0.0.0");
    CHECK_STR(route_gateway(table, got, sizeof got), "");
    snprintf(table, sizeof table, "%s", header);
    route_line(table, sizeof table, "0.0.0.0", "172.15.0.1", 0x3, 100, "0.0.0.0");
    CHECK_STR(route_gateway(table, got, sizeof got), "");

    /* A default route without a gateway, as a point-to-point link's: its interface, no router. */
    snprintf(table, sizeof table, "%s", header);
    route_line_on(table, sizeof table, "ppp0", "0.0.0.0", "192.168.1.1", 0x1, 100, "0.0.0.0");
    route_line(table, sizeof table, "192.168.1.0", "192.168.1.1", 0x3, 100, "255.255.255.0");
    CHECK_STR(route_gateway(table, got, sizeof got), "");
    CHECK_STR(default_route(table, got, sizeof got), "ppp0 0.0.0.0");

    /* The interface to bind probes to: not tailscale's nor WireGuard's, nor one that's down. */
    snprintf(table, sizeof table, "%s", header);
    route_line_on(table, sizeof table, "tailscale0", "0.0.0.0", "100.100.100.100", 0x3, 0, "0.0.0.0");
    route_line_on(table, sizeof table, "wg0", "0.0.0.0", "10.9.0.1", 0x3, 1, "0.0.0.0");
    route_line_on(table, sizeof table, "eth1", "0.0.0.0", "10.0.0.1", 0x2, 2, "0.0.0.0");
    route_line_on(table, sizeof table, "wlp3s0", "0.0.0.0", "192.168.178.1", 0x3, 600, "0.0.0.0");
    CHECK_STR(default_route(table, got, sizeof got), "wlp3s0 192.168.178.1");
    route_line_on(table, sizeof table, "enp0s31f6", "0.0.0.0", "203.0.113.1", 0x3, 100, "0.0.0.0");
    CHECK_STR(default_route(table, got, sizeof got), "enp0s31f6 203.0.113.1");
    CHECK_STR(route_gateway(table, got, sizeof got), "");
    CHECK_STR(default_route("averyveryverylongname\t00000000\t0101A8C0\t0003\t0\t0\t1\t00000000\n", got,
                            sizeof got),
              "");
    /* A line with a number sscanf couldn't hold, a sign or a field that isn't a number is no route, not
     * the number cut short; trailing fields are ignored. Older kernels wrote the unsigned metric with %d,
     * so a priority of 2^31 or more showed negative (current ones write it with %u): -N reads as
     * ULONG_MAX + 1 - N, as strtoul reads it, so it ranks after every positive priority the kernel
     * writes, as the kernel's own unsigned order has it, but before a larger number still. */
    CHECK_STR(default_route("eth0\t00000000\t0101A8C0\t0003\t0\t0\t1\t00000000\t0\t0\t0\n", got, sizeof got),
              "eth0 192.168.1.1");
    CHECK_STR(default_route("eth0\t00000000\t0101A8C0\t0003\t99999999999\t0\t1\t00000000\n", got, sizeof got),
              "");
    CHECK_STR(default_route("eth0\t00000000\t0101A8C0\t0003\t0\t4294967296\t1\t00000000\n", got, sizeof got),
              "");
    CHECK_STR(default_route("eth0\t00000000\t0101A8C0\t100000003\t0\t0\t1\t00000000\n", got, sizeof got), "");
    CHECK_STR(default_route("eth0\t00000000\t0101A8C0\t0003\t0\t0\t99999999999999999999999\t00000000\n", got,
                            sizeof got),
              "");
    CHECK_STR(default_route("eth0\t00000000\t0101A8C0\t0x3\t0\t0\t1\t00000000\n", got, sizeof got), "");
    CHECK_STR(default_route("eth0\t00000000\t0101A8C0\t0003\t0\t0\t+1\t00000000\n", got, sizeof got), "");
    CHECK_STR(default_route("eth0\t00000000\t0101A8C0\t0003\t0\t-0\t1\t00000000\n", got, sizeof got), "");
    CHECK_STR(default_route("eth0 00000000 0102A8C0 3+0+0+7 00000000\n", got, sizeof got), "");
    CHECK_STR(default_route("eth0\t00000000\t0101A8C0\t0003\t0\t0\t1\n", got, sizeof got), "");
    CHECK_STR(default_route("eth0\t00000000\t0101A8C0\t0003\t0\t0\t-2\t00000000\n"
                            "eth1\t00000000\t0201A8C0\t0003\t0\t0\t4000000000\t00000000\n",
                            got, sizeof got),
              "eth1 192.168.1.2");
    CHECK_STR(default_route("eth0\t00000000\t0101A8C0\t0003\t0\t0\t-5\t00000000\n"
                            "eth1\t00000000\t0201A8C0\t0003\t0\t0\t18446744073709551614\t00000000\n",
                            got, sizeof got),
              "eth0 192.168.1.1");
    CHECK_STR(default_route("eth0\t00000000\t0101A8C0\t0003\t0\t0\t-1\t00000000\n", got, sizeof got), "");
    /* IPv6's default route, for a network with IPv6 alone: /proc/net/ipv6_route's lines. */
    {
        static const char zero[] = "00000000000000000000000000000000";
        char v6[2048], ifname[TS_NETCHECK_IFNAME];

        snprintf(v6, sizeof v6,
                 "%s 00 %s 00 %s ffffffff 00000001 00000000 00200200       lo\n"
                 "%s 00 %s 00 %s 00000000 00000001 00000000 00000001       lo\n"
                 "%s 00 %s 00 %s 00000000 00000001 00000000 00000201     eth9\n"
                 "%s 00 %s 00 %s 00000000 00000001 00000000 00000001 tailscale0\n"
                 "%s 00 %s 00 fe800000000000000000000000000002 00000064 00000002 00000000 00450003     eth0\n"
                 "%s 00 %s 00 fe800000000000000000000000000001 00000258 00000001 00000000 00450003    wlan0\n"
                 "%s 00 %s 00 %s 00000001 00000000 00000000 00000001      wg0\n"
                 "fe800000000000000000000000000000 40 %s 00 %s 00000100 00000001 00000000 00000001     eth1\n",
                 zero, zero, zero, zero, zero, zero, zero, zero, zero, zero, zero, zero, zero, zero, zero, zero,
                 zero, zero, zero, zero, zero);
        CHECK(ts_netcheck_default_route6(v6, ifname));
        CHECK_STR(ifname, "eth0");
        snprintf(v6, sizeof v6,
                 "%s 00 %s 00 %s ffffffff 00000001 00000000 00200200       lo\n"
                 "%s 00 %s 00 %s 00000000 00000001 00000000 00000001 tailscale0\n"
                 "fe800000000000000000000000000000 40 %s 00 %s 00000100 00000001 00000000 00000001     eth1\n",
                 zero, zero, zero, zero, zero, zero, zero, zero);
        CHECK(!ts_netcheck_default_route6(v6, ifname));
        CHECK(!ts_netcheck_default_route6("", ifname));
        CHECK(!ts_netcheck_default_route6("not a route\n", ifname));
        /* a number too large for an unsigned long, or one with a sign or a 0x, is no route */
        snprintf(v6, sizeof v6, "%s 00 %s 00 %s 00000064 00000001 00000000 00000001 eth0 extra\n", zero, zero, zero);
        CHECK(ts_netcheck_default_route6(v6, ifname));
        CHECK_STR(ifname, "eth0");
        snprintf(v6, sizeof v6, "%s 00 %s 00 %s 1ffffffffffffffff 00000001 00000000 00000001 eth0\n", zero, zero,
                 zero);
        CHECK(!ts_netcheck_default_route6(v6, ifname));
        snprintf(v6, sizeof v6, "%s 00 %s 00 %s 00000064 00000001 00000000 10000000000000001 eth0\n", zero, zero,
                 zero);
        CHECK(!ts_netcheck_default_route6(v6, ifname));
        snprintf(v6, sizeof v6, "%s 00 %s 00 %s 00000064 +0000001 00000000 00000001 eth0\n", zero, zero, zero);
        CHECK(!ts_netcheck_default_route6(v6, ifname));
        snprintf(v6, sizeof v6, "%s 00 %s 00 %s 00000064 00000001 -0000001 00000001 eth0\n", zero, zero, zero);
        CHECK(!ts_netcheck_default_route6(v6, ifname));
        snprintf(v6, sizeof v6, "%s 00 %s 00 %s 0x000064 00000001 00000000 00000001 eth0\n", zero, zero, zero);
        CHECK(!ts_netcheck_default_route6(v6, ifname));
    }
    CHECK(ts_netcheck_private_ipv4((const uint8_t[]){10, 1, 2, 3}) &&
          ts_netcheck_private_ipv4((const uint8_t[]){192, 168, 0, 1}) &&
          !ts_netcheck_private_ipv4((const uint8_t[]){192, 169, 0, 1}) &&
          !ts_netcheck_private_ipv4((const uint8_t[]){100, 64, 0, 1}));
    CHECK_STR(route_gateway(header, got, sizeof got), "");
    CHECK_STR(route_gateway("", got, sizeof got), "");
    CHECK_STR(route_gateway("eth0 00000000 0101A8C0\nnot a route at all\n\n\t\n", got, sizeof got), "");
    CHECK_STR(route_gateway("eth0\t00000000\tZZZZZZZZ\t0003\t0\t0\t1\t00000000\n", got, sizeof got), "");
}

/*
 * The default route from route table files read whole, however long: IPv6's
 * lists each table's ::/0 after the table's other routes, which a system with
 * many addresses has more than 16 kB of.
 */
static void test_route_files(void)
{
    static const char zero[] = "00000000000000000000000000000000";
    static const char header[] =
        "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n";
    const char *tmp = getenv("TMPDIR");
    char root[256], route[512], route6[512], missing[512], table[512];
    char ifname[TS_NETCHECK_IFNAME] = "";
    uint8_t gw[4] = {9, 9, 9, 9};
    size_t len = 0, size = 600 * 160;
    char *v6 = malloc(size);

    CHECK(v6 != NULL);
    if (v6 == NULL)
        return;
    snprintf(root, sizeof root, "%s/tailspin-routes-XXXXXX", tmp != NULL && tmp[0] != '\0' ? tmp : "/tmp");
    CHECK(mkdtemp(root) != NULL);
    snprintf(route, sizeof route, "%s/route", root);
    snprintf(route6, sizeof route6, "%s/ipv6_route", root);
    snprintf(missing, sizeof missing, "%s/missing", root);
    /* 500 routes to an address each, as the local table's, then the main table's ::/0 */
    for (int i = 0; i < 500; i++)
        len += (size_t)snprintf(v6 + len, size - len,
                                "fd000000000000000000000000%06x 80 %s 00 %s 00000000 00000001 00000000 80200001"
                                "       lo\n",
                                i, zero, zero);
    len += (size_t)snprintf(v6 + len, size - len,
                            "%s 00 %s 00 fe800000000000000000000000000001 00000400 00000001 00000000 00450003"
                            "     eth0\n",
                            zero, zero);
    CHECK(len > 4 * 16384);
    write_file(route6, v6, len);
    write_file(route, header, strlen(header)); /* IPv4 with no default route */
    CHECK(ts_netcheck_default_route_files(route, route6, ifname, gw));
    CHECK_STR(ifname, "eth0");
    CHECK(gw[0] == 0 && gw[1] == 0 && gw[2] == 0 && gw[3] == 0);

    /* IPv4's, where it has one */
    snprintf(table, sizeof table, "%s", header);
    route_line_on(table, sizeof table, "wlan0", "0.0.0.0", "192.168.1.1", 0x3, 600, "0.0.0.0");
    write_file(route, table, strlen(table));
    CHECK(ts_netcheck_default_route_files(route, route6, ifname, gw));
    CHECK_STR(ifname, "wlan0");
    CHECK(gw[0] == 192 && gw[1] == 168 && gw[2] == 1 && gw[3] == 1);

    /* Neither file: none. */
    CHECK(!ts_netcheck_default_route_files(missing, missing, ifname, gw));
    CHECK(unlink(route) == 0 && unlink(route6) == 0 && rmdir(root) == 0);
    free(v6);
}

/* ---- Pings ---- */

/* A network check's report, as far as the likely reason for a relay reads it: STUN requests went
 * out, and of two regions, v4_regions, 0 to 2, answered over IPv4, the first first. */
static ts_netcheck_report relay_report(bool udp, int v4_regions, ts_found varies, ts_found upnp, ts_found pmp,
                                       ts_found pcp)
{
    static ts_netcheck_latency latencies[2];
    ts_netcheck_report r;

    memset(&r, 0, sizeof r);
    for (int i = 0; i < 2; i++) {
        latencies[i] = (ts_netcheck_latency){.region_id = i + 1, .latency_us = 20000 * (i + 1), .v4_us = -1,
                                             .v6_us = 20000 * (i + 1)};
        if (i < v4_regions)
            latencies[i].v4_us = 20000 * (i + 1);
    }
    r.latencies = latencies;
    r.n_latencies = 2;
    r.udp = udp;
    r.stun_sent = true;
    r.ipv4 = v4_regions > 0;
    r.mapping_varies_by_dest_ip = varies;
    r.upnp = upnp;
    r.nat_pmp = pmp;
    r.pcp = pcp;
    return r;
}

static void test_relay(void)
{
    static const ts_found founds[] = {TS_FOUND_UNKNOWN, TS_FOUND_NO, TS_FOUND_YES};
    const ts_found U = TS_FOUND_UNKNOWN, N = TS_FOUND_NO, Y = TS_FOUND_YES;
    ts_netcheck_report r;

    /* Without a network check, it can't tell. */
    CHECK(ts_relay_cause_of(NULL, false) == TS_RELAY_UNKNOWN);
    CHECK(ts_relay_cause_of(NULL, true) == TS_RELAY_UNKNOWN);

    /* No STUN answer over UDP: blocked, whatever else the report holds. */
    r = relay_report(false, 0, U, N, N, N);
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_UDP_BLOCKED);
    r = relay_report(false, 0, U, U, U, U); /* and no router asked */
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_UDP_BLOCKED);
    r = relay_report(false, 0, U, Y, Y, Y); /* the router maps ports, but UDP can't get out */
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_UDP_BLOCKED);
    /* But not when no STUN request went out, as when no server had an address, nor when a reply
     * came over UDP all the same, through a peer relay: it can't tell. */
    r.stun_sent = false;
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_UNKNOWN);
    r = relay_report(false, 0, U, N, N, N);
    CHECK(ts_relay_cause_of(&r, true) == TS_RELAY_UNKNOWN);

    /* The address varies with the server, and nothing maps a port: a hard NAT, whether the router
     * was asked or, without a router a home's would have, not, each with its own advice. */
    r = relay_report(true, 2, Y, N, N, N);
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_HARD_NAT);
    CHECK(ts_relay_cause_of(&r, true) == TS_RELAY_HARD_NAT); /* a peer relay changes nothing here */
    r = relay_report(true, 2, Y, U, U, U);
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_HARD_NAT_UNASKED);
    /* With UPnP, NAT-PMP or PCP, tailscaled maps a port past it: that's not why. */
    r = relay_report(true, 2, Y, Y, N, N);
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_UNKNOWN);
    r = relay_report(true, 2, Y, N, Y, N);
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_UNKNOWN);
    r = relay_report(true, 2, Y, N, N, Y);
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_UNKNOWN);

    /* One address for every server, and the router asked maps no port. */
    r = relay_report(true, 2, N, N, N, N);
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_NO_PORT_MAPPING);
    r = relay_report(true, 2, N, N, Y, N); /* it maps ports: nothing here explains it */
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_UNKNOWN);
    r = relay_report(true, 2, N, U, U, U); /* no router asked, as with a public address */
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_UNKNOWN);

    /* Too few answers over IPv4 to tell whether the address varies; none over IPv4 at all, as on a
     * network with IPv6 alone: it can't tell. */
    r = relay_report(true, 1, U, N, N, N);
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_UNKNOWN);
    r = relay_report(true, 0, U, N, N, N);
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_UNKNOWN);

    /* One region answered over IPv4, its address unvarying only between its own server's answers,
     * which the check takes for not varying: that's no comparison between servers, so it can't
     * tell; with two, no port mapping. */
    r = relay_report(true, 1, N, N, N, N);
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_UNKNOWN);
    r = relay_report(true, 2, N, N, N, N);
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_NO_PORT_MAPPING);
    r.latencies = NULL; /* a report without its latencies tells of none */
    CHECK(ts_relay_cause_of(&r, false) == TS_RELAY_UNKNOWN);

    /* Every report, and either way the reply came: blocked exactly without UDP's answer, a request
     * sent and no reply over UDP; a hard NAT exactly where the address varies and no port is mapped,
     * the asked one exactly where the router was asked; no port mapping exactly where the address
     * doesn't vary between two regions' servers or more and the router said none; and never a guess
     * where the router maps ports. */
    for (int udp = 0; udp <= 1; udp++) {
        for (int sent = 0; sent <= 1; sent++) {
            for (int through = 0; through <= 1; through++) {
                for (int v4 = 0; v4 <= 2; v4++) {
                    for (size_t v = 0; v < 3; v++) {
                        for (size_t u = 0; u < 3; u++) {
                            for (size_t m = 0; m < 3; m++) {
                                for (size_t p = 0; p < 3; p++) {
                                    bool mapped = founds[u] == Y || founds[m] == Y || founds[p] == Y;
                                    bool asked = founds[u] == N && founds[m] == N && founds[p] == N;
                                    bool nat = udp && v4 > 0 && !mapped;
                                    ts_relay_cause c;

                                    r = relay_report(udp != 0, v4, founds[v], founds[u], founds[m], founds[p]);
                                    r.stun_sent = sent != 0;
                                    c = ts_relay_cause_of(&r, through != 0);
                                    CHECK((c == TS_RELAY_UDP_BLOCKED) == (!udp && sent && !through));
                                    CHECK((c == TS_RELAY_HARD_NAT) == (nat && founds[v] == Y && asked));
                                    CHECK((c == TS_RELAY_HARD_NAT_UNASKED) == (nat && founds[v] == Y && !asked));
                                    CHECK((c == TS_RELAY_NO_PORT_MAPPING) ==
                                          (nat && founds[v] == N && asked && v4 >= 2));
                                    CHECK(!udp || !mapped || c == TS_RELAY_UNKNOWN);
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    /* Whether the address varies, as the Network group says: as the check found, but that it
     * doesn't only where servers of two regions or more answered over IPv4, not one server's
     * answers alike alone. */
    CHECK(ts_relay_address_varies(NULL) == U);
    for (int v4 = 0; v4 <= 2; v4++) {
        for (size_t v = 0; v < 3; v++) {
            r = relay_report(true, v4, founds[v], N, N, N);
            CHECK(ts_relay_address_varies(&r) == (founds[v] == N && v4 < 2 ? U : founds[v]));
        }
    }
    r = relay_report(true, 2, N, N, N, N);
    r.latencies = NULL;
    CHECK(ts_relay_address_varies(&r) == U);

    /* Each cause says what it is, what it means and what to try; one out of range is unknown's. */
    for (int c = TS_RELAY_UNKNOWN; c <= TS_RELAY_NO_PORT_MAPPING; c++) {
        const ts_relay_text *t = ts_relay_describe((ts_relay_cause)c);

        CHECK(t != NULL && t->title[0] != '\0' && t->explanation[0] != '\0' && t->suggestion[0] != '\0');
        for (int d = TS_RELAY_UNKNOWN; d < c; d++)
            CHECK(strcmp(t->explanation, ts_relay_describe((ts_relay_cause)d)->explanation) != 0);
    }
    CHECK(ts_relay_describe((ts_relay_cause)99) == ts_relay_describe(TS_RELAY_UNKNOWN));
    CHECK(ts_relay_describe((ts_relay_cause)-1) == ts_relay_describe(TS_RELAY_UNKNOWN));
    CHECK_STR(ts_relay_describe(TS_RELAY_UDP_BLOCKED)->suggestion,
              "Allow outgoing UDP on this device's firewall and its network's.");
    CHECK(strstr(ts_relay_describe(TS_RELAY_HARD_NAT)->suggestion, "UPnP or NAT-PMP") != NULL);
    CHECK(strstr(ts_relay_describe(TS_RELAY_NO_PORT_MAPPING)->suggestion, "UPnP or NAT-PMP") != NULL);
    /* Neither hard NAT's text says the NAT is the router's, which the check doesn't show: it may be a
     * provider's, past the router; and where no router was asked, which tailscaled wouldn't map a port
     * through either, it doesn't say to turn port mapping on. */
    CHECK(strstr(ts_relay_describe(TS_RELAY_HARD_NAT)->explanation, "router gives") == NULL);
    CHECK(strstr(ts_relay_describe(TS_RELAY_HARD_NAT_UNASKED)->explanation, "router gives") == NULL);
    CHECK(strstr(ts_relay_describe(TS_RELAY_HARD_NAT)->suggestion, "provider's") != NULL);
    CHECK(strstr(ts_relay_describe(TS_RELAY_HARD_NAT_UNASKED)->suggestion, "Turn on") == NULL);
    CHECK_STR(ts_relay_describe(TS_RELAY_UNKNOWN)->title, "Can't tell why from this device");
}

static void test_ping_path(void)
{
    static const char *const refused[] = {"",          "laptop",       "100.100.7",   "100.100.7.256",
                                          "01.2.3.4",  "1.2.3.4 ",     " 1.2.3.4",    "1.2.3.4&x=y",
                                          "[::1]",     "fe80::1%eth0", "::1::2",      "100.100.7.7/32"};
    char *path;

    path = ts_ping_path("100.100.7.7");
    CHECK_STR(path, "/localapi/v0/ping?ip=100.100.7.7&size=0&type=disco");
    free(path);
    /* Escaped as Go's url.Values escapes it, so the request is tailscale ping's own. */
    path = ts_ping_path("fd7a:115c:a1e0::7");
    CHECK_STR(path, "/localapi/v0/ping?ip=fd7a%3A115c%3Aa1e0%3A%3A7&size=0&type=disco");
    free(path);
    path = ts_ping_path("::ffff:192.0.2.1");
    CHECK_STR(path, "/localapi/v0/ping?ip=%3A%3Affff%3A192.0.2.1&size=0&type=disco");
    free(path);
    CHECK(ts_ping_path(NULL) == NULL);
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
        path = ts_ping_path(refused[i]);
        if (path != NULL)
            fprintf(stderr, "ts_ping_path took \"%s\"\n", refused[i]);
        CHECK(path == NULL);
        free(path);
    }
}

/* The microseconds a number of seconds comes to, or -1 if ts_ping_parse_seconds refuses it. */
static int64_t seconds_us(const char *s, int64_t max_us)
{
    int64_t us = -2;

    if (!ts_ping_parse_seconds(s, strlen(s), max_us, &us))
        return -1;
    return us;
}

static void test_ping_seconds(void)
{
    static const char *const refused[] = {"",     "-",     "+1",    "01",   "1.",    ".5",  "1e",
                                          "1e+",  "1e-",   "1x",    " 1",   "1 ",    "0x10", "NaN",
                                          "1e5.5", "1.5.2", "--1",  "-1",   "-0.000001", "1E+-2"};
    const int64_t max = TS_PING_MAX_LATENCY_US;
    char *s;
    size_t n;

    CHECK(seconds_us("0", max) == 0);
    CHECK(seconds_us("0.0", max) == 0);
    CHECK(seconds_us("-0", max) == 0);
    CHECK(seconds_us("-0.0e5", max) == 0);
    CHECK(seconds_us("0e-5", max) == 0);
    CHECK(seconds_us("1", max) == 1000000);
    CHECK(seconds_us("0.012345678", max) == 12346);
    CHECK(seconds_us("0.0123454", max) == 12345);
    CHECK(seconds_us("0.0412", max) == 41200);
    CHECK(seconds_us("1.5e-3", max) == 1500);
    CHECK(seconds_us("15E-4", max) == 1500);
    CHECK(seconds_us("1e+0", max) == 1000000);
    CHECK(seconds_us("2E1", max) == 20000000);
    /* Rounded half up, to the microsecond. */
    CHECK(seconds_us("0.0000005", max) == 1);
    CHECK(seconds_us("0.00000049", max) == 0);
    CHECK(seconds_us("0.0000015", max) == 2);
    CHECK(seconds_us("2.5e-7", max) == 0);
    CHECK(seconds_us("7.5e-7", max) == 1);
    CHECK(seconds_us("0.9999995", max) == 1000000);
    CHECK(seconds_us("0.1234567890123456789012345", max) == 123457);
    /* Digits past the nineteenth are dropped, which can't change the microseconds. */
    CHECK(seconds_us("0.00000050000000000000000000001", max) == 1);
    CHECK(seconds_us("0.00000049999999999999999999999", max) == 0);
    CHECK(seconds_us("1.000000000000000000000000000001", max) == 1000000);
    /* An hour at most. */
    CHECK(seconds_us("3600", max) == max);
    CHECK(seconds_us("3600.0000004", max) == max);
    CHECK(seconds_us("3600.0000005", max) == -1);
    CHECK(seconds_us("3.6e3", max) == max);
    CHECK(seconds_us("3601", max) == -1);
    CHECK(seconds_us("1e400", max) == -1);
    CHECK(seconds_us("1e99999999999999999999", max) == -1);
    CHECK(seconds_us("123456789012345678901234567890", max) == -1);
    CHECK(seconds_us("1e-400", max) == 0);
    CHECK(seconds_us("1e-99999999999999999999", max) == 0);
    CHECK(seconds_us("0.000000000000000000000000000001", max) == 0);
    CHECK(seconds_us("0.0000004", 0) == 0);
    CHECK(seconds_us("0.0000005", 0) == -1);
    CHECK(seconds_us("1", -1) == -1);
    CHECK(seconds_us("9.223372036854775807e12", INT64_MAX) == INT64_MAX);
    CHECK(seconds_us("9.223372036854775808e12", INT64_MAX) == -1);
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
        if (seconds_us(refused[i], max) != -1)
            fprintf(stderr, "ts_ping_parse_seconds took \"%s\"\n", refused[i]);
        CHECK(seconds_us(refused[i], max) == -1);
    }
    /* A NUL ends nothing: it's a byte the number can't hold. */
    {
        int64_t us = -2;
        CHECK(!ts_ping_parse_seconds("1\0", 2, max, &us) && us == -2);
        CHECK(ts_ping_parse_seconds("1\0", 1, max, &us) && us == 1000000);
    }
    /* Exact past the 19th digit too, at the largest microseconds an int64_t holds. */
    CHECK(seconds_us("1234567890123456789.5e-6", INT64_MAX) == 1234567890123456790);
    CHECK(seconds_us("1234567890123456789.4999999e-6", INT64_MAX) == 1234567890123456789);
    CHECK(seconds_us("12345678901234567895e-7", INT64_MAX) == 1234567890123456790);
    CHECK(seconds_us("12345678901234567890123e-10", INT64_MAX) == 1234567890123456789);
    CHECK(seconds_us("1234567890123456789.5e-7", INT64_MAX) == 123456789012345679);
    CHECK(seconds_us("9223372036854775807.4e-6", INT64_MAX) == INT64_MAX);
    CHECK(seconds_us("9223372036854775807.5e-6", INT64_MAX) == -1);
    CHECK(seconds_us("9223372036854775807.5e-6", INT64_MAX - 1) == -1);
    CHECK(seconds_us("9223372036854775806.5e-6", INT64_MAX) == INT64_MAX);
    CHECK(seconds_us("9999999999999999999e-7", INT64_MAX) == 1000000000000000000);
    CHECK(seconds_us("99999999999999999999e-7", INT64_MAX) == -1); /* 10^19 */
    /* 256 characters at most, however far the exponent moves the point. */
    n = 256;
    s = malloc(n + 1);
    CHECK(s != NULL);
    if (s != NULL) {
        int64_t us = -2;

        memcpy(s, "0.", 2);
        memset(s + 2, '0', 240);
        memcpy(s + 242, "7e247", 6);
        CHECK(ts_ping_parse_seconds(s, strlen(s), INT64_MAX, &us) && us == 7000000000000);
        memset(s, '0', n);
        memcpy(s, "1", 1);
        memcpy(s + 201, "e-195", 6);
        CHECK(ts_ping_parse_seconds(s, strlen(s), INT64_MAX, &us) && us == 100000000000);
        CHECK(!ts_ping_parse_seconds(s, strlen(s), max, &us));
        memset(s, '0', n);
        memcpy(s, "0.", 2);
        s[n - 1] = '7';
        s[n] = '\0';
        CHECK(ts_ping_parse_seconds(s, n, max, &us) && us == 0);
        memcpy(s + n - 5, "7e250", 5); /* 0.(249 zeros)7e250: 7 seconds */
        CHECK(ts_ping_parse_seconds(s, n, max, &us) && us == 7000000);
        /* 0.(200 zeros)12345678901234567895e213: 1234567890123456789.5 microseconds */
        memset(s, '0', n);
        memcpy(s, "0.", 2);
        memcpy(s + 202, "12345678901234567895e213", 25);
        CHECK(ts_ping_parse_seconds(s, strlen(s), INT64_MAX, &us) && us == 1234567890123456790);
        free(s);
        s = malloc(n + 2);
        CHECK(s != NULL);
        if (s != NULL) {
            memset(s, '0', n + 1);
            memcpy(s, "0.", 2);
            s[n + 1] = '\0';
            CHECK(!ts_ping_parse_seconds(s, n + 1, max, &us)); /* 257 characters */
            free(s);
        }
    }
}

static bool parse_ping(const char *json, ts_ping_result *r)
{
    return ts_ping_parse(json, strlen(json), r);
}

static void test_ping_parse(void)
{
    static const char *const malformed[] = {
        "",
        "null",
        "[]",
        "\"pong\"",
        "{",
        "{\"IP\":\"100.100.2.2\",\"LatencySeconds\":0.01",
        "{}",
        "{\"Err\":\"\"}",
        "{\"Err\":null,\"Endpoint\":\"198.51.100.7:41641\"}",
        "{\"LatencySeconds\":\"0.01\"}",
        "{\"LatencySeconds\":null}",
        "{\"LatencySeconds\":-0.01}",
        "{\"LatencySeconds\":3601}",
        "{\"LatencySeconds\":1e999}",
        "{\"LatencySeconds\":0.01,\"Endpoint\":5}",
        "{\"LatencySeconds\":0.01,\"PeerRelay\":true}",
        "{\"LatencySeconds\":0.01,\"DERPRegionID\":-1}",
        "{\"LatencySeconds\":0.01,\"DERPRegionID\":1.5}",
        "{\"LatencySeconds\":0.01,\"DERPRegionID\":1e1}",
        "{\"LatencySeconds\":0.01,\"DERPRegionID\":\"1\"}",
        "{\"LatencySeconds\":0.01,\"DERPRegionID\":99999999999999999999}",
        "{\"LatencySeconds\":0.01,\"DERPRegionCode\":[\"fra\"]}",
        "{\"LatencySeconds\":0.01,\"Endpoint\":\"198.51.100.7\\u0000:41641\"}",
        "{\"LatencySeconds\":0.01,\"Endpoint\":\"\xff\"}",
        "{\"Err\":7}",
        "{\"Err\":{\"text\":\"no matching peer\"}}",
        "{\"Err\":\"no\\u0000 matching peer\"}",
        "{\"Err\":\"x\",\"IsLocalIP\":\"yes\"}",
        "{\"LatencySeconds\":0.01,\"IsLocalIP\":1}",
        "{\"LatencySeconds\":0.01} {}",
    };
    ts_ping_result r;

    /* As tailscaled encodes a reply straight from the device. */
    CHECK(parse_ping("{\"IP\":\"100.100.2.2\",\"NodeIP\":\"100.100.2.2\",\"NodeName\":\"laptop\","
                     "\"Err\":\"\",\"LatencySeconds\":0.012345678,\"Endpoint\":\"198.51.100.7:41641\","
                     "\"PeerRelay\":\"\",\"DERPRegionID\":0,\"DERPRegionCode\":\"\"}",
                     &r));
    CHECK(r.via == TS_PING_VIA_DIRECT && r.latency_us == 12346 && !r.local_ip && r.derp_region == 0);
    CHECK_STR(r.err, "");
    CHECK_STR(r.endpoint, "198.51.100.7:41641");
    CHECK_STR(r.derp_code, "");
    ts_ping_result_clear(&r);
    CHECK(r.err == NULL && r.endpoint == NULL && r.derp_code == NULL && r.latency_us == 0);

    /* Relayed by a DERP server. */
    CHECK(parse_ping("{\"IP\":\"100.100.2.2\",\"NodeIP\":\"100.100.2.2\",\"NodeName\":\"laptop\","
                     "\"Err\":\"\",\"LatencySeconds\":0.0412,\"Endpoint\":\"\",\"PeerRelay\":\"\","
                     "\"DERPRegionID\":1,\"DERPRegionCode\":\"fra\"}",
                     &r));
    CHECK(r.via == TS_PING_VIA_DERP && r.derp_region == 1 && r.latency_us == 41200);
    CHECK_STR(r.derp_code, "fra");
    CHECK_STR(r.endpoint, "");
    ts_ping_result_clear(&r);

    /* Through a peer relay, which tailscale ping tells before a DERP region or an endpoint. */
    CHECK(parse_ping("{\"IP\":\"100.100.5.5\",\"Err\":\"\",\"LatencySeconds\":0.0251,"
                     "\"Endpoint\":\"198.51.100.5:41641\",\"PeerRelay\":\"203.0.113.9:7777:vni:3\","
                     "\"DERPRegionID\":1,\"DERPRegionCode\":\"fra\",\"PeerAPIPort\":41000}",
                     &r));
    CHECK(r.via == TS_PING_VIA_PEER_RELAY && r.latency_us == 25100 && r.derp_region == 0);
    CHECK_STR(r.endpoint, "203.0.113.9:7777:vni:3");
    CHECK_STR(r.derp_code, "");
    ts_ping_result_clear(&r);

    /* A DERP region before an endpoint, which is then left out. */
    CHECK(parse_ping("{\"LatencySeconds\":1,\"Endpoint\":\"198.51.100.7:41641\",\"DERPRegionID\":7}",
                     &r));
    CHECK(r.via == TS_PING_VIA_DERP && r.derp_region == 7 && r.latency_us == 1000000);
    CHECK_STR(r.derp_code, "");
    CHECK_STR(r.endpoint, "");
    ts_ping_result_clear(&r);

    /* Neither, as for a TSMP ping; nulls are as if missing; others' fields are ignored. */
    CHECK(parse_ping("{\"Err\":null,\"LatencySeconds\":-0,\"Endpoint\":null,\"DERPRegionID\":null,"
                     "\"DERPRegionCode\":\"fra\",\"PeerAPIURL\":\"http://100.100.2.2:41000\","
                     "\"IsLocalIP\":null,\"Extra\":[1,{}]}",
                     &r));
    CHECK(r.via == TS_PING_VIA_UNKNOWN && r.latency_us == 0 && r.derp_region == 0 && !r.local_ip);
    CHECK_STR(r.err, "");
    CHECK_STR(r.endpoint, "");
    CHECK_STR(r.derp_code, "");
    ts_ping_result_clear(&r);

    /* Why there's no reply, as tailscaled says it: the other fields aren't read. */
    CHECK(parse_ping("{\"IP\":\"100.100.9.99\",\"NodeIP\":\"\",\"NodeName\":\"\","
                     "\"Err\":\"no matching peer\",\"LatencySeconds\":0,\"Endpoint\":\"\","
                     "\"PeerRelay\":\"\",\"DERPRegionID\":0,\"DERPRegionCode\":\"\"}",
                     &r));
    CHECK(r.via == TS_PING_VIA_UNKNOWN && !r.local_ip && r.latency_us == 0);
    CHECK_STR(r.err, "no matching peer");
    CHECK_STR(r.endpoint, "");
    ts_ping_result_clear(&r);
    CHECK(parse_ping("{\"Err\":\"unknown peer\",\"LatencySeconds\":\"soon\",\"DERPRegionID\":-4,"
                     "\"Endpoint\":5}",
                     &r));
    CHECK(r.via == TS_PING_VIA_UNKNOWN && r.derp_region == 0 && r.latency_us == 0);
    CHECK_STR(r.err, "unknown peer");
    CHECK_STR(r.endpoint, "");
    CHECK_STR(r.derp_code, "");
    ts_ping_result_clear(&r);
    CHECK(parse_ping("{\"IP\":\"100.100.1.1\",\"Err\":\"100.100.1.1 is local Tailscale IP\","
                     "\"LatencySeconds\":0,\"IsLocalIP\":true}",
                     &r));
    CHECK(r.local_ip);
    CHECK_STR(r.err, "100.100.1.1 is local Tailscale IP");
    ts_ping_result_clear(&r);
    CHECK(parse_ping(" {\"Err\":\"caf\\u00e9 \xe4\xb8\xad\"} ", &r));
    CHECK_STR(r.err, "caf\xc3\xa9 \xe4\xb8\xad");
    ts_ping_result_clear(&r);

    for (size_t i = 0; i < sizeof malformed / sizeof malformed[0]; i++) {
        bool parsed = parse_ping(malformed[i], &r);

        if (parsed)
            fprintf(stderr, "ts_ping_parse took %s\n", malformed[i]);
        CHECK(!parsed && r.err == NULL && r.endpoint == NULL && r.derp_code == NULL &&
              r.latency_us == 0 && r.via == TS_PING_VIA_UNKNOWN);
        if (parsed)
            ts_ping_result_clear(&r);
    }
    /* Cut short anywhere, a reply isn't one. */
    {
        static const char whole[] = "{\"LatencySeconds\":0.0412,\"DERPRegionID\":1,\"DERPRegionCode\":\"fra\"}";

        for (size_t n = 0; n < sizeof whole - 1; n++) {
            CHECK(!ts_ping_parse(whole, n, &r));
        }
        CHECK(ts_ping_parse(whole, sizeof whole - 1, &r) && r.latency_us == 41200);
        ts_ping_result_clear(&r);
    }
}

/* ---- The administrator's policy, and tailscaled's ---- */

static void test_policy_names(void)
{
    static const char *const keys[TS_POLICY_N_ITEMS] = {
        "ExitNodesPicker", "Accounts", "LogOut", "AdminConsole", "Taildrop",
        "RunExitNode", "OfferRoutes", "LocalNetworkAccess", "SubnetRoutes", "TailscaleDNS",
        "ControlServer", "TrustedNetworks", "Serve", "Funnel", "SSH", "Taildrive",
    };
    ts_policy_value value = TS_POLICY_LOCK;
    ts_policy_item item;

    for (int i = 0; i < TS_POLICY_N_ITEMS; i++) {
        CHECK_STR(ts_policy_key((ts_policy_item)i), keys[i]);
        item = TS_POLICY_N_ITEMS;
        CHECK(ts_policy_item_from_key(keys[i], &item) && item == (ts_policy_item)i);
    }
    CHECK(ts_policy_key(TS_POLICY_N_ITEMS) == NULL);
    CHECK(ts_policy_key((ts_policy_item)-1) == NULL);
    /* Keys are exact: case, spaces, Tailscale's keys for tailscaled's own settings. */
    item = TS_POLICY_N_ITEMS;
    CHECK(!ts_policy_item_from_key("exitnodespicker", &item));
    CHECK(!ts_policy_item_from_key("ExitNodesPicker ", &item));
    CHECK(!ts_policy_item_from_key("", &item));
    CHECK(!ts_policy_item_from_key("UseTailscaleDNSSettings", &item));
    CHECK(!ts_policy_item_from_key("ExitNodesPicker[de]", &item));
    CHECK(!ts_policy_item_from_key("offerroutes", &item));
    CHECK(!ts_policy_item_from_key("AdvertiseRoutes", &item));
    CHECK(!ts_policy_item_from_key("ssh", &item));
    CHECK(!ts_policy_item_from_key("RunSSH", &item));
    CHECK(item == TS_POLICY_N_ITEMS);

    CHECK(ts_policy_value_parse("show", &value) && value == TS_POLICY_SHOW);
    CHECK(ts_policy_value_parse("lock", &value) && value == TS_POLICY_LOCK);
    CHECK(ts_policy_value_parse("hide", &value) && value == TS_POLICY_HIDE);
    value = TS_POLICY_SHOW;
    CHECK(!ts_policy_value_parse("Hide", &value));
    CHECK(!ts_policy_value_parse("LOCK", &value));
    CHECK(!ts_policy_value_parse("hidden", &value));
    CHECK(!ts_policy_value_parse("hid", &value));
    CHECK(!ts_policy_value_parse(" lock", &value));
    CHECK(!ts_policy_value_parse("", &value));
    CHECK(!ts_policy_value_parse("true", &value));
    CHECK(!ts_policy_value_parse("always", &value));
    CHECK(value == TS_POLICY_SHOW);
}

static void test_policy_get(void)
{
    ts_policy none = {TS_POLICY_NONE, {TS_POLICY_HIDE, TS_POLICY_LOCK}};
    ts_policy failed = {TS_POLICY_FAILED, {TS_POLICY_SHOW, TS_POLICY_HIDE}};
    ts_policy read = {TS_POLICY_READ, {[TS_POLICY_ACCOUNTS] = TS_POLICY_LOCK,
                                       [TS_POLICY_TAILDROP] = TS_POLICY_HIDE}};
    ts_policy odd = {(ts_policy_state)7, {TS_POLICY_SHOW}};
    ts_policy bad_value = {TS_POLICY_READ, {[TS_POLICY_LOG_OUT] = (ts_policy_value)9}};

    for (int i = 0; i < TS_POLICY_N_ITEMS; i++) {
        ts_policy_item item = (ts_policy_item)i;

        /* No file: as without a policy, whatever the values say. */
        CHECK(ts_policy_get(&none, item) == TS_POLICY_SHOW && ts_policy_allows(&none, item));
        /* A file that couldn't be read locks everything, never hides it. */
        CHECK(ts_policy_get(&failed, item) == TS_POLICY_LOCK && !ts_policy_allows(&failed, item));
        /* A state out of range locks too. */
        CHECK(ts_policy_get(&odd, item) == TS_POLICY_LOCK);
    }
    CHECK(ts_policy_get(&read, TS_POLICY_ACCOUNTS) == TS_POLICY_LOCK);
    CHECK(ts_policy_get(&read, TS_POLICY_TAILDROP) == TS_POLICY_HIDE);
    CHECK(ts_policy_get(&read, TS_POLICY_EXIT_NODES) == TS_POLICY_SHOW);
    CHECK(!ts_policy_allows(&read, TS_POLICY_ACCOUNTS) && !ts_policy_allows(&read, TS_POLICY_TAILDROP));
    CHECK(ts_policy_allows(&read, TS_POLICY_EXIT_NODES));
    /* A value out of range locks; so does an item out of range. */
    CHECK(ts_policy_get(&bad_value, TS_POLICY_LOG_OUT) == TS_POLICY_LOCK);
    CHECK(ts_policy_get(&none, TS_POLICY_N_ITEMS) == TS_POLICY_LOCK);
    CHECK(!ts_policy_allows(&none, (ts_policy_item)-1));
}

static bool daemon_policy(const char *json, ts_daemon_policy *out)
{
    return ts_daemon_policy_parse(json, strlen(json), out);
}

static void test_daemon_policy(void)
{
    ts_daemon_policy p;
    ts_prefs running = {0}, stopped = {0};

    running.want_running = true;
    /* As tailscaled sends it: settings with their origins, each "always" or "never". */
    CHECK(daemon_policy("{\"Summary\": {\"Scope\": \"Device\"}, \"Settings\": {"
                        "\"ExitNodeID\": {\"Value\": \"nExit1CNTRL\", \"Origin\": "
                        "{\"Name\": \"JSONFile\", \"Scope\": \"Device\"}},"
                        "\"AlwaysOn.Enabled\": {\"Value\": true},"
                        "\"AdvertiseExitNode\": {\"Value\": \"never\"},"
                        "\"ExitNodeAllowLANAccess\": {\"Value\": \"always\"},"
                        "\"UseTailscaleSubnets\": {\"Value\": \"user-decides\"},"
                        "\"UseTailscaleDNSSettings\": {\"Value\": \"always\"},"
                        "\"AdminConsole\": {\"Value\": \"hide\"}}}",
                        &p));
    CHECK(p.exit_node_id && !p.exit_node_ip && !p.exit_node_override && p.always_on);
    CHECK(p.run_exit_node == TS_DAEMON_NEVER && p.lan_access == TS_DAEMON_ALWAYS);
    CHECK(p.subnet_routes == TS_DAEMON_USER_DECIDES && p.tailscale_dns == TS_DAEMON_ALWAYS);
    CHECK_STR(ts_daemon_policy_sets(&p, TS_POLICY_EXIT_NODES, &running), "ExitNodeID");
    CHECK_STR(ts_daemon_policy_sets(&p, TS_POLICY_LOG_OUT, &running), "AlwaysOn.Enabled");
    CHECK(ts_daemon_policy_sets(&p, TS_POLICY_LOG_OUT, &stopped) == NULL);
    CHECK_STR(ts_daemon_policy_sets(&p, TS_POLICY_RUN_EXIT_NODE, &running), "AdvertiseExitNode");
    CHECK_STR(ts_daemon_policy_sets(&p, TS_POLICY_LAN_ACCESS, &running), "ExitNodeAllowLANAccess");
    CHECK(ts_daemon_policy_sets(&p, TS_POLICY_SUBNET_ROUTES, &running) == NULL);
    CHECK_STR(ts_daemon_policy_sets(&p, TS_POLICY_TAILSCALE_DNS, &running), "UseTailscaleDNSSettings");
    /* Its GUI settings, as AdminConsole, are for Tailscale's own apps: it enforces none of them. */
    CHECK(ts_daemon_policy_sets(&p, TS_POLICY_ADMIN_CONSOLE, &running) == NULL);
    CHECK(ts_daemon_policy_sets(&p, TS_POLICY_ACCOUNTS, &running) == NULL);
    CHECK(ts_daemon_policy_sets(&p, TS_POLICY_TAILDROP, &running) == NULL);
    /* Nor has it one for the routes this device offers. */
    CHECK(ts_daemon_policy_sets(&p, TS_POLICY_OFFER_ROUTES, &running) == NULL);
    CHECK(ts_daemon_policy_sets(&p, TS_POLICY_N_ITEMS, &running) == NULL);
    CHECK(!p.login_url && ts_daemon_policy_sets(&p, TS_POLICY_CONTROL_SERVER, &stopped) == NULL);

    /* The control server tailscaled logs in to: any text, an empty one too, which names its
     * default; a value of another kind, or with an error, is unset. */
    CHECK(daemon_policy("{\"Settings\": {\"LoginURL\": {\"Value\": \"https://hs.example.com\"}}}", &p));
    CHECK(p.login_url);
    CHECK_STR(ts_daemon_policy_sets(&p, TS_POLICY_CONTROL_SERVER, &stopped), "LoginURL");
    CHECK(ts_daemon_policy_sets(&p, TS_POLICY_EXIT_NODES, &stopped) == NULL);
    CHECK(daemon_policy("{\"Settings\": {\"LoginURL\": {\"Value\": \"\"}}}", &p) && p.login_url);
    CHECK(daemon_policy("{\"Settings\": {\"LoginURL\": {\"Value\": true}}}", &p) && !p.login_url);
    CHECK(daemon_policy("{\"Settings\": {\"LoginURL\": {\"Value\": \"https://hs.example.com\","
                        "\"Error\": \"no\"}}}",
                        &p) &&
          !p.login_url);
    CHECK(daemon_policy("{\"Settings\": {\"LoginURL\": \"https://hs.example.com\"}}", &p) &&
          !p.login_url);

    /* tailscaled choosing the exit node itself, as auto:any has it do. */
    CHECK(daemon_policy("{\"Settings\": {\"ExitNodeID\": {\"Value\": \"auto:any\"}}}", &p));
    CHECK(p.exit_node_id && !p.exit_node_override);
    CHECK_STR(ts_daemon_policy_sets(&p, TS_POLICY_EXIT_NODES, &running), "ExitNodeID");

    /* The exit node's address; and the user may override either. */
    CHECK(daemon_policy("{\"Settings\": {\"ExitNodeIP\": {\"Value\": \"100.64.0.9\"}}}", &p));
    CHECK(!p.exit_node_id && p.exit_node_ip);
    CHECK_STR(ts_daemon_policy_sets(&p, TS_POLICY_EXIT_NODES, &running), "ExitNodeIP");
    CHECK(daemon_policy("{\"Settings\": {\"ExitNodeID\": {\"Value\": \"auto:any\"},"
                        "\"ExitNode.AllowOverride\": {\"Value\": true}}}",
                        &p));
    CHECK(p.exit_node_id && p.exit_node_override);
    CHECK(ts_daemon_policy_sets(&p, TS_POLICY_EXIT_NODES, &running) == NULL);

    /* A setting with an error is unset, as tailscaled reads it, but for the exit node's,
     * whose error stops tailscaled changing the exit node all the same. */
    CHECK(daemon_policy("{\"Settings\": {"
                        "\"ExitNodeID\": {\"Error\": \"can't read it\"},"
                        "\"AlwaysOn.Enabled\": {\"Value\": true, \"Error\": \"no\"},"
                        "\"UseTailscaleDNSSettings\": {\"Value\": \"always\", \"Error\": \"no\"},"
                        "\"ExitNodeAllowLANAccess\": {\"Value\": \"never\", \"Error\": null}}}",
                        &p));
    CHECK(p.exit_node_id && !p.always_on && p.tailscale_dns == TS_DAEMON_USER_DECIDES);
    CHECK(p.lan_access == TS_DAEMON_NEVER);

    /* Values of another kind, or text tailscaled doesn't take, decide nothing. */
    CHECK(daemon_policy("{\"Settings\": {"
                        "\"AlwaysOn.Enabled\": {\"Value\": \"true\"},"
                        "\"ExitNode.AllowOverride\": {\"Value\": 1},"
                        "\"AdvertiseExitNode\": {\"Value\": \"Always\"},"
                        "\"ExitNodeAllowLANAccess\": {\"Value\": true},"
                        "\"UseTailscaleSubnets\": {\"Value\": [\"never\"]},"
                        "\"UseTailscaleDNSSettings\": \"always\"}}",
                        &p));
    CHECK(!p.exit_node_id && !p.exit_node_ip && !p.exit_node_override && !p.always_on);
    CHECK(p.run_exit_node == TS_DAEMON_USER_DECIDES && p.lan_access == TS_DAEMON_USER_DECIDES);
    CHECK(p.subnet_routes == TS_DAEMON_USER_DECIDES && p.tailscale_dns == TS_DAEMON_USER_DECIDES);
    /* An escaped value reads as its text. */
    CHECK(daemon_policy("{\"Settings\": {\"AdvertiseExitNode\": {\"Value\": \"alw\\u0061ys\"}}}", &p));
    CHECK(p.run_exit_node == TS_DAEMON_ALWAYS);

    /* No policy: null, {}, no settings, or settings of another kind. */
    CHECK(daemon_policy("null", &p) && !p.exit_node_id && !p.always_on);
    CHECK(daemon_policy("{}", &p) && p.tailscale_dns == TS_DAEMON_USER_DECIDES);
    CHECK(daemon_policy("{\"Settings\": null}", &p) && !p.exit_node_ip);
    CHECK(daemon_policy("{\"Settings\": [\"ExitNodeID\"]}", &p) && !p.exit_node_id);
    /* Not an answer of the kind: false, setting nothing. */
    memset(&p, 0xff, sizeof p);
    CHECK(!daemon_policy("[]", &p));
    CHECK(!p.exit_node_id && !p.exit_node_ip && !p.always_on && p.lan_access == TS_DAEMON_USER_DECIDES);
    memset(&p, 0xff, sizeof p);
    CHECK(!daemon_policy("{\"Settings\": {\"ExitNodeID\": ", &p) && !p.exit_node_id);
    CHECK(!daemon_policy("", &p) && !daemon_policy("\"always\"", &p) && !p.always_on);
    CHECK(!ts_daemon_policy_parse(NULL, 0, &p) && !p.exit_node_id);
}

static void test_policy_item_state(void)
{
    ts_policy none = {TS_POLICY_NONE, {0}};
    ts_policy failed = {TS_POLICY_FAILED, {0}};
    ts_policy read = {TS_POLICY_READ, {[TS_POLICY_EXIT_NODES] = TS_POLICY_HIDE,
                                       [TS_POLICY_TAILSCALE_DNS] = TS_POLICY_LOCK,
                                       [TS_POLICY_LAN_ACCESS] = TS_POLICY_HIDE,
                                       [TS_POLICY_SUBNET_ROUTES] = TS_POLICY_LOCK}};
    ts_daemon_policy nothing = {0}, daemon = {0};
    ts_prefs prefs = {0};

    daemon.exit_node_id = true;
    daemon.tailscale_dns = TS_DAEMON_ALWAYS;
    daemon.run_exit_node = TS_DAEMON_NEVER;
    prefs.want_running = true;
    for (int i = 0; i < TS_POLICY_N_ITEMS; i++) {
        ts_policy_item item = (ts_policy_item)i;

        CHECK(ts_policy_item_state(&none, &nothing, item, &prefs) == TS_ITEM_SHOWN);
        CHECK(ts_policy_item_state(&none, NULL, item, &prefs) == TS_ITEM_SHOWN);
        /* Unreadable: every item locked, but those tailscaled sets, which show why. */
        CHECK(ts_policy_item_state(&failed, &nothing, item, &prefs) == TS_ITEM_LOCKED);
        CHECK(ts_policy_item_state(&failed, &daemon, item, &prefs) ==
              (ts_daemon_policy_sets(&daemon, item, &prefs) != NULL ? TS_ITEM_ENFORCED
                                                                    : TS_ITEM_LOCKED));
    }
    /* tailscaled's settings show as it enforces them, unless Tailspin's policy hides the item. */
    CHECK(ts_policy_item_state(&none, &daemon, TS_POLICY_TAILSCALE_DNS, &prefs) == TS_ITEM_ENFORCED);
    CHECK(ts_policy_item_state(&none, &daemon, TS_POLICY_RUN_EXIT_NODE, &prefs) == TS_ITEM_ENFORCED);
    CHECK(ts_policy_item_state(&none, &daemon, TS_POLICY_SUBNET_ROUTES, &prefs) == TS_ITEM_SHOWN);
    CHECK(ts_policy_item_state(&read, &daemon, TS_POLICY_EXIT_NODES, &prefs) == TS_ITEM_HIDDEN);
    CHECK(ts_policy_item_state(&read, &daemon, TS_POLICY_TAILSCALE_DNS, &prefs) == TS_ITEM_ENFORCED);
    CHECK(ts_policy_item_state(&read, &nothing, TS_POLICY_TAILSCALE_DNS, &prefs) == TS_ITEM_LOCKED);
    CHECK(ts_policy_item_state(&read, &daemon, TS_POLICY_SUBNET_ROUTES, &prefs) == TS_ITEM_LOCKED);
    CHECK(ts_policy_item_state(&read, &daemon, TS_POLICY_LAN_ACCESS, &prefs) == TS_ITEM_HIDDEN);
    CHECK(ts_policy_item_state(&read, &daemon, TS_POLICY_RUN_EXIT_NODE, &prefs) == TS_ITEM_ENFORCED);
    CHECK(ts_policy_item_state(&read, &daemon, TS_POLICY_ACCOUNTS, &prefs) == TS_ITEM_SHOWN);
    CHECK(ts_policy_item_state(&read, &daemon, TS_POLICY_OFFER_ROUTES, &prefs) == TS_ITEM_SHOWN);
    CHECK(ts_policy_item_state(&failed, &daemon, TS_POLICY_OFFER_ROUTES, &prefs) == TS_ITEM_LOCKED);
}

/* Seconds, as the traffic's clock counts them, in microseconds. */
#define SECONDS(s) ((int64_t)(s) * 1000000)

/* Whether two rates are the same but for rounding. */
static bool near(double a, double b)
{
    return a - b < 1e-6 && b - a < 1e-6;
}

/* The device's hour; one the history doesn't have ends the run. */
static void hour_of(const ts_traffic *t, const char *id, ts_traffic_hour *hour)
{
    if (!ts_traffic_get_hour(t, id, hour)) {
        fprintf(stderr, "the traffic has no samples of %s\n", id);
        exit(1);
    }
}

/* The slice of the hour that holds time. */
static const ts_traffic_slice *slice_at(const ts_traffic_hour *hour, int64_t time)
{
    for (size_t i = 0; i < hour->n_slices; i++) {
        if (hour->slices[i].start <= time && time < hour->slices[i].end)
            return &hour->slices[i];
    }
    fprintf(stderr, "no slice of the hour holds %lld\n", (long long)time);
    exit(1);
}

static void check_scale(double scale, const char *want)
{
    char text[32];

    ts_traffic_format_scale(scale, text, sizeof text);
    CHECK_STR(text, want);
}

static void check_description(const ts_traffic_hour *hour, const char *want)
{
    char *text = ts_traffic_describe(hour);

    CHECK_STR(text, want);
    free(text);
}

static void test_traffic_sampling(void)
{
    ts_traffic *t = ts_traffic_new();
    ts_traffic_hour hour;

    /* Before any read: no hour, no slices. */
    CHECK(!ts_traffic_get_hour(t, "nLaptop", &hour));
    CHECK(hour.end == INT64_MIN && hour.n_slices == 0 && hour.since == hour.end);
    check_description(&hour, "No traffic measured yet.");

    /* One sample is no rate yet, though it makes the hour's slices. */
    CHECK(ts_traffic_sample(t, "nLaptop", SECONDS(1000), 5000, 2000));
    hour_of(t, "nLaptop", &hour);
    CHECK(hour.end == SECONDS(1000) && hour.n_slices == TS_TRAFFIC_SLICES);
    CHECK(hour.since == hour.end && !hour.have_now && hour.rx_total == 0 && hour.tx_total == 0);
    check_description(&hour, "No traffic measured yet.");
    /* Another device has none of its own. */
    CHECK(!ts_traffic_get_hour(t, "nRouter", &hour) && hour.since == hour.end && hour.n_slices > 0);

    /* 10 seconds on: 1000 bytes received and 500 sent, 100 and 50 a second. */
    CHECK(ts_traffic_sample(t, "nLaptop", SECONDS(1010), 6000, 2500));
    hour_of(t, "nLaptop", &hour);
    CHECK(hour.end == SECONDS(1010) && hour.since == SECONDS(1000));
    CHECK(near(hour.rx_total, 1000) && near(hour.tx_total, 500));
    CHECK(near(hour.rx_peak, 100) && near(hour.tx_peak, 50));
    CHECK(hour.have_now && near(hour.rx_now, 100) && near(hour.tx_now, 50));
    check_description(&hour, "Over the last 10 seconds, received 1.0 kB, at most 100 B/s, and sent "
                             "500 B, at most 50 B/s. Now receiving 100 B/s and sending 50 B/s.");

    /* A minute on, 3000 bytes received, 50 a second: spread over the three slices the step
     * crosses, [990 s, 1020 s), [1020 s, 1050 s) and [1050 s, 1070 s), as long as it's in each. */
    CHECK(ts_traffic_sample(t, "nLaptop", SECONDS(1070), 9000, 2500));
    hour_of(t, "nLaptop", &hour);
    CHECK(near(slice_at(&hour, SECONDS(1015))->rx, 1000 + 500));
    CHECK(near(slice_at(&hour, SECONDS(1015))->tx, 500));
    CHECK(slice_at(&hour, SECONDS(1015))->covered == SECONDS(20));
    CHECK(near(slice_at(&hour, SECONDS(1035))->rx, 1500) && near(slice_at(&hour, SECONDS(1035))->tx, 0));
    CHECK(slice_at(&hour, SECONDS(1035))->covered == SECONDS(30));
    CHECK(near(slice_at(&hour, SECONDS(1065))->rx, 1000));
    CHECK(slice_at(&hour, SECONDS(1065))->covered == SECONDS(20));
    CHECK(slice_at(&hour, SECONDS(1065))->end == SECONDS(1070));
    CHECK(near(ts_traffic_slice_rate(slice_at(&hour, SECONDS(1065)), false), 50));
    CHECK(near(ts_traffic_slice_rate(slice_at(&hour, SECONDS(1035)), true), 0));
    CHECK(ts_traffic_slice_rate(slice_at(&hour, SECONDS(985)), false) == 0);
    /* The first slice: 10 seconds at 100 a second, then 10 at 50, which make 75. */
    CHECK(near(ts_traffic_slice_rate(slice_at(&hour, SECONDS(1005)), false), 75));
    CHECK(near(ts_traffic_slice_rate(slice_at(&hour, SECONDS(1005)), true), 25));
    CHECK(near(hour.rx_total, 4000) && near(hour.tx_total, 500));
    CHECK(near(hour.rx_peak, 75) && near(hour.tx_peak, 25));
    CHECK(hour.have_now && near(hour.rx_now, 50) && near(hour.tx_now, 0));
    check_description(&hour, "Over the last minute, received 4.0 kB, at most 75 B/s, and sent 500 B, "
                             "at most 25 B/s. Now receiving 50 B/s and sending 0 B/s.");
    ts_traffic_free(t);
    ts_traffic_free(NULL);
}

static void test_traffic_slices(void)
{
    ts_traffic *t = ts_traffic_new();
    ts_traffic_hour hour;

    /* An hour that ends on a slice's edge has 120 whole slices; else it cuts one at each end. */
    CHECK(ts_traffic_sample(t, "a", SECONDS(7200), 0, 0));
    hour_of(t, "a", &hour);
    CHECK(hour.n_slices == TS_TRAFFIC_SLICES - 1);
    CHECK(ts_traffic_sample(t, "a", SECONDS(7210), 0, 0));
    hour_of(t, "a", &hour);
    CHECK(hour.n_slices == TS_TRAFFIC_SLICES);
    CHECK(hour.slices[0].start == SECONDS(7210) - TS_TRAFFIC_SPAN);
    CHECK(hour.slices[0].end == SECONDS(3630) && hour.slices[1].start == SECONDS(3630));
    CHECK(hour.slices[hour.n_slices - 1].start == SECONDS(7200));
    CHECK(hour.slices[hour.n_slices - 1].end == SECONDS(7210));
    for (size_t i = 1; i < hour.n_slices; i++)
        CHECK(hour.slices[i].start == hour.slices[i - 1].end && hour.slices[i].start < hour.slices[i].end);
    /* An hour that begins before the clock's 0, early after the computer starts, as the time since
     * boot counts. */
    ts_traffic_free(t);
    t = ts_traffic_new();
    CHECK(ts_traffic_sample(t, "a", SECONDS(5), 0, 0) && ts_traffic_sample(t, "a", SECONDS(65), 600, 60));
    hour_of(t, "a", &hour);
    CHECK(hour.n_slices == TS_TRAFFIC_SLICES && hour.slices[0].start == SECONDS(65) - TS_TRAFFIC_SPAN);
    CHECK(hour.slices[0].end == SECONDS(-3510) && hour.since == SECONDS(5));
    CHECK(slice_at(&hour, SECONDS(-1))->covered == 0 && slice_at(&hour, SECONDS(0))->start == 0);
    CHECK(slice_at(&hour, SECONDS(5))->covered == SECONDS(25) && near(slice_at(&hour, SECONDS(5))->rx, 250));
    CHECK(near(hour.rx_total, 600) && near(hour.tx_total, 60));

    CHECK(ts_traffic_scale(0) == 1000 && ts_traffic_scale(-5) == 1000 && ts_traffic_scale(NAN) == 1000);
    CHECK(ts_traffic_scale(1000) == 1000 && ts_traffic_scale(1000.5) == 2000);
    CHECK(ts_traffic_scale(2000) == 2000 && ts_traffic_scale(2001) == 5000);
    CHECK(ts_traffic_scale(5001) == 10000 && ts_traffic_scale(19999) == 20000);
    CHECK(ts_traffic_scale(1.5e6) == 2e6 && ts_traffic_scale(4.2e8) == 5e8);
    CHECK(ts_traffic_scale(1e300) >= 1e18 && ts_traffic_scale(1e300) < 1e19);
    check_scale(1000, "1 kB/s");
    check_scale(2000, "2 kB/s");
    check_scale(500000, "500 kB/s");
    check_scale(1e6, "1 MB/s");
    check_scale(2e9, "2 GB/s");
    check_scale(ts_traffic_scale(1e300), "1 EB/s");
    check_scale(5, "1 kB/s");
    check_scale(NAN, "1 kB/s");
    ts_traffic_free(t);
}

static void test_traffic_burst(void)
{
    ts_traffic *t = ts_traffic_new();
    ts_traffic_hour hour;

    /* Idle for 20 seconds, read every 5, then 10 MB in the last 5: the slice averages 400 kB/s,
     * but the summary's at most, and the graph's scale, are never under the rate now. */
    for (int64_t s = 3600; s <= 3620; s += 5)
        CHECK(ts_traffic_sample(t, "a", SECONDS(s), 0, 0));
    CHECK(ts_traffic_sample(t, "a", SECONDS(3625), 10000000, 0));
    hour_of(t, "a", &hour);
    CHECK(near(ts_traffic_slice_rate(slice_at(&hour, SECONDS(3620)), false), 400000));
    CHECK(hour.have_now && near(hour.rx_now, 2000000) && near(hour.rx_peak, 2000000));
    CHECK(ts_traffic_scale(hour.rx_peak) >= hour.rx_now);
    check_description(&hour, "Over the last 25 seconds, received 10.0 MB, at most 2.0 MB/s, and "
                             "sent 0 B, at most 0 B/s. Now receiving 2.0 MB/s and sending 0 B/s.");
    /* Once it's past, the slices alone say how fast it went. */
    CHECK(ts_traffic_sample(t, "a", SECONDS(3630), 10000000, 0));
    hour_of(t, "a", &hour);
    CHECK(near(hour.rx_now, 0) && near(hour.rx_peak, 10000000.0 / 30));
    ts_traffic_free(t);
}

static void test_traffic_now(void)
{
    ts_traffic *t = ts_traffic_new();
    ts_traffic_hour hour;
    int64_t at = SECONDS(1000), rx = 0, tx = 0;

    /* An hour of reads 5 seconds apart, 1 kB/s received and 250 B/s sent. */
    for (int i = 0; i <= 720; i++) {
        CHECK(ts_traffic_sample(t, "a", at, rx, tx));
        at += SECONDS(5);
        rx += 5000;
        tx += 1250;
    }
    at -= SECONDS(5);
    rx -= 5000;
    tx -= 1250;
    hour_of(t, "a", &hour);
    CHECK(hour.have_now && near(hour.rx_now, 1000) && near(hour.tx_now, 250));
    CHECK(near(hour.rx_peak, 1000) && ts_traffic_scale(hour.rx_peak) == 1000);
    /* A read 30 ms later, as an edit's answer or a poll brings one, with a 1500-byte packet: the
     * rate now is the last 5 seconds', not the packet's over 30 ms, and the scale stays near. */
    CHECK(ts_traffic_sample(t, "a", at + 30000, rx + 1500, tx));
    hour_of(t, "a", &hour);
    CHECK(hour.have_now && near(hour.rx_now, (1500 + 5000 * 4.97 / 5) / 5));
    CHECK(near(hour.tx_now, 1250 * 4.97 / 5 / 5));
    CHECK(ts_traffic_scale(hour.rx_peak) == 2000);
    check_description(&hour, "Over the last hour, received 3.6 MB, at most 1.3 kB/s, and sent "
                             "900.0 kB, at most 250 B/s. Now receiving 1.3 kB/s and sending 249 B/s.");

    /* A run under a second long has no rate yet: the counters dropped, and the next read came
     * 30 ms on. */
    CHECK(ts_traffic_sample(t, "a", at + SECONDS(5), 100, 100));
    CHECK(ts_traffic_sample(t, "a", at + SECONDS(5) + 30000, 1600, 100));
    hour_of(t, "a", &hour);
    CHECK(!hour.have_now && hour.rx_now == 0 && ts_traffic_scale(hour.rx_peak) == 2000);
    /* A second on, it has: over the whole run, as it's shorter than 5 seconds. */
    CHECK(ts_traffic_sample(t, "a", at + SECONDS(6), 2100, 100));
    hour_of(t, "a", &hour);
    CHECK(hour.have_now && near(hour.rx_now, 2000) && near(hour.tx_now, 0));
    ts_traffic_free(t);
}

static void test_traffic_short_slices(void)
{
    ts_traffic *t = ts_traffic_new();
    ts_traffic_hour hour;
    int64_t at = SECONDS(1020) + 20000, rx = 0;
    const ts_traffic_slice *newest;

    /* An hour of reads 5 seconds apart at 1 kB/s, the last 20 ms into a slice, then one 30 ms on
     * with a 1500-byte packet: the newest slice, covered for 50 ms, has no rate of its own, so the
     * packet makes neither the peak nor the scale. */
    for (int i = 0; i <= 720; i++) {
        CHECK(ts_traffic_sample(t, "a", at, rx, 0));
        at += SECONDS(5);
        rx += 5000;
    }
    at -= SECONDS(5);
    rx -= 5000;
    CHECK(ts_traffic_sample(t, "a", at + 30000, rx + 1500, 0));
    hour_of(t, "a", &hour);
    newest = &hour.slices[hour.n_slices - 1];
    CHECK(newest->covered == 50000 && !ts_traffic_slice_has_rate(newest));
    CHECK(ts_traffic_slice_rate(newest, false) == 0);
    CHECK(ts_traffic_slice_has_rate(&hour.slices[hour.n_slices - 2]));
    CHECK(hour.have_now && near(hour.rx_peak, hour.rx_now) && ts_traffic_scale(hour.rx_peak) == 2000);
    /* All but the first step's first 30 ms, which the hour ends 30 ms past. */
    CHECK(near(hour.rx_total, 3600000 - 30 + 1500));
    ts_traffic_free(t);

    /* A run that starts 100 ms before a slice's edge, with 1500 bytes in its first 30 ms, then
     * ten idle minutes: the slice it starts in has no rate, and the summary's at most is the
     * average, never 0 under bytes received. */
    t = ts_traffic_new();
    at = SECONDS(3600) - 100000;
    CHECK(ts_traffic_sample(t, "a", at, 0, 0));
    CHECK(ts_traffic_sample(t, "a", at + 30000, 1500, 0));
    for (int i = 1; i <= 120; i++)
        CHECK(ts_traffic_sample(t, "a", at + 30000 + SECONDS(5) * i, 1500, 0));
    hour_of(t, "a", &hour);
    CHECK(!ts_traffic_slice_has_rate(slice_at(&hour, SECONDS(3599))));
    CHECK(slice_at(&hour, SECONDS(3599))->covered == 100000);
    CHECK(ts_traffic_slice_has_rate(slice_at(&hour, SECONDS(3600))));
    CHECK(near(hour.rx_total, 1500) && near(hour.rx_peak, 1500.0 / 600.03));
    CHECK(ts_traffic_scale(hour.rx_peak) == 1000 && hour.have_now && hour.rx_now == 0);
    check_description(&hour, "Over the last 10 minutes, received 1.5 kB, at most 2 B/s, and sent "
                             "0 B, at most 0 B/s. Now receiving 0 B/s and sending 0 B/s.");
    ts_traffic_free(t);

    /* A device whose samples cover 30 ms in all, as two first reads that close do: the average
     * is over a second, as any rate, so the packet is no 50 kB/s. */
    t = ts_traffic_new();
    CHECK(ts_traffic_sample(t, "a", SECONDS(100), 0, 0));
    CHECK(ts_traffic_sample(t, "a", SECONDS(100) + 30000, 1500, 0));
    hour_of(t, "a", &hour);
    CHECK(!hour.have_now && near(hour.rx_peak, 1500) && ts_traffic_scale(hour.rx_peak) == 2000);
    check_description(&hour, "Over the last second, received 1.5 kB, at most 1.5 kB/s, and sent "
                             "0 B, at most 0 B/s.");
    ts_traffic_free(t);
}

static void test_traffic_gaps(void)
{
    ts_traffic *t = ts_traffic_new();
    ts_traffic_hour hour;
    int64_t at = SECONDS(1000);

    /* An idle device read every 5 seconds, then the computer slept 8 hours: the first read after,
     * 3 seconds after it woke, with 15 MB received meanwhile, starts a new run, rather than spread
     * the bytes over the sleep. */
    for (int i = 0; i < 60; i++, at += SECONDS(5))
        CHECK(ts_traffic_sample(t, "a", at, 5000, 7000));
    at += SECONDS(8 * 3600);
    CHECK(ts_traffic_sample(t, "a", at, 5000 + 15000000, 7000 + 148));
    hour_of(t, "a", &hour);
    CHECK(hour.since == hour.end && !hour.have_now && hour.rx_total == 0 && hour.rx_peak == 0);
    check_description(&hour, "No traffic measured yet.");
    /* Then on, as the run goes; the idle step before the sleep doesn't fold into it. */
    CHECK(ts_traffic_sample(t, "a", at + SECONDS(5), 5000 + 15000000 + 5000, 7000 + 148));
    CHECK(ts_traffic_sample(t, "a", at + SECONDS(10), 5000 + 15000000 + 5000, 7000 + 148));
    CHECK(ts_traffic_sample(t, "a", at + SECONDS(15), 5000 + 15000000 + 5000, 7000 + 148));
    hour_of(t, "a", &hour);
    /* The 5000 bytes share their slice with 10 idle seconds. */
    CHECK(hour.since == at && near(hour.rx_total, 5000) && near(hour.rx_peak, 5000.0 / 15));
    CHECK(hour.have_now && near(hour.rx_now, 0));

    /* A sleep shorter than the hour: the time before it still shows, the sleep counts nothing. */
    CHECK(ts_traffic_sample(t, "a", at + SECONDS(15) + SECONDS(20 * 60), 5000 + 15000000 + 9000,
                            7000 + 148));
    hour_of(t, "a", &hour);
    CHECK(hour.since == at && near(hour.rx_total, 5000) && !hour.have_now);
    CHECK(slice_at(&hour, at + SECONDS(10 * 60))->covered == 0);

    /* A gap no longer than TS_TRAFFIC_GAP_MAX is a step like any other, its bytes spread over it. */
    ts_traffic_free(t);
    t = ts_traffic_new();
    CHECK(ts_traffic_sample(t, "a", SECONDS(1000), 0, 0));
    CHECK(ts_traffic_sample(t, "a", SECONDS(1000) + TS_TRAFFIC_GAP_MAX, 300000, 0));
    CHECK(ts_traffic_sample(t, "a", SECONDS(1000) + TS_TRAFFIC_GAP_MAX + 1 + TS_TRAFFIC_GAP_MAX, 600000, 0));
    hour_of(t, "a", &hour);
    CHECK(hour.since == SECONDS(1000) && near(hour.rx_total, 300000) && near(hour.rx_peak, 1000));
    CHECK(!hour.have_now);
    ts_traffic_free(t);
}

static void test_traffic_resets(void)
{
    ts_traffic *t = ts_traffic_new();
    ts_traffic_hour hour;

    /* tailscaled restarted between the second read and the third: its counters started again
     * from nothing, which starts a new run of samples, with nothing between the runs, not a
     * negative rate. */
    CHECK(ts_traffic_sample(t, "a", SECONDS(100), 50000, 9000));
    CHECK(ts_traffic_sample(t, "a", SECONDS(110), 60000, 9500));
    CHECK(ts_traffic_sample(t, "a", SECONDS(120), 300, 100));
    hour_of(t, "a", &hour);
    CHECK(!hour.have_now && hour.rx_now == 0 && hour.tx_now == 0);
    CHECK(near(hour.rx_total, 10000) && near(hour.tx_total, 500) && hour.since == SECONDS(100));
    CHECK(slice_at(&hour, SECONDS(105))->covered == SECONDS(10));
    for (size_t i = 0; i < hour.n_slices; i++)
        CHECK(hour.slices[i].rx >= 0 && hour.slices[i].tx >= 0);
    check_description(&hour, "Over the last 20 seconds, received 10.0 kB, at most 1.0 kB/s, and "
                             "sent 500 B, at most 50 B/s.");
    /* The new run goes on from its first sample. */
    CHECK(ts_traffic_sample(t, "a", SECONDS(130), 2300, 600));
    hour_of(t, "a", &hour);
    CHECK(hour.have_now && near(hour.rx_now, 200) && near(hour.tx_now, 50));
    CHECK(near(hour.rx_total, 12000) && near(hour.tx_total, 1000));
    CHECK(slice_at(&hour, SECONDS(125))->covered == SECONDS(10));
    /* The time between the runs is no step: [90 s, 120 s) has only the first run's 10 seconds. */
    CHECK(slice_at(&hour, SECONDS(115))->covered == SECONDS(10));

    /* One counter dropping is enough, though the other grew: the device reconnected, and sent
     * more since than before. */
    CHECK(ts_traffic_sample(t, "a", SECONDS(140), 9000, 10));
    hour_of(t, "a", &hour);
    CHECK(!hour.have_now && near(hour.rx_total, 12000));
    CHECK(ts_traffic_sample(t, "a", SECONDS(150), 9000, 15));
    CHECK(ts_traffic_sample(t, "a", SECONDS(160), 9100, 1));
    hour_of(t, "a", &hour);
    CHECK(!hour.have_now && near(hour.rx_total, 12000) && near(hour.tx_total, 1005));

    /* A counter given as negative counts as 0: from 0, the next sample's are a rate. */
    CHECK(ts_traffic_sample(t, "b", SECONDS(200), -40, 70));
    CHECK(ts_traffic_sample(t, "b", SECONDS(210), 1000, -1));
    CHECK(ts_traffic_sample(t, "b", SECONDS(220), 2000, 100));
    hour_of(t, "b", &hour);
    CHECK(near(hour.rx_total, 1000) && near(hour.tx_total, 100) && hour.since == SECONDS(210));
    CHECK(hour.have_now && near(hour.rx_now, 100) && near(hour.tx_now, 10));
    ts_traffic_free(t);
}

static void test_traffic_times(void)
{
    ts_traffic *t = ts_traffic_new();
    ts_traffic_hour hour;

    /* A sample not after the device's last is left out, as is one at a time out of range. */
    CHECK(ts_traffic_sample(t, "a", SECONDS(100), 1000, 1000));
    CHECK(ts_traffic_sample(t, "a", SECONDS(110), 2000, 1000));
    CHECK(!ts_traffic_sample(t, "a", SECONDS(110), 9000, 9000));
    CHECK(!ts_traffic_sample(t, "a", SECONDS(105), 9000, 9000));
    CHECK(!ts_traffic_sample(t, "a", -1, 9000, 9000));
    CHECK(!ts_traffic_sample(t, "a", TS_TRAFFIC_TIME_MAX + 1, 9000, 9000));
    CHECK(!ts_traffic_sample(t, "b", INT64_MIN, 0, 0) && !ts_traffic_get_hour(t, "b", &hour));
    hour_of(t, "a", &hour);
    CHECK(hour.end == SECONDS(110) && near(hour.rx_total, 1000) && near(hour.rx_now, 100));
    /* Another device's later read is the latest read: the hour ends there for each. */
    CHECK(ts_traffic_sample(t, "c", SECONDS(130), 0, 0));
    hour_of(t, "a", &hour);
    CHECK(hour.end == SECONDS(130) && !hour.have_now && near(hour.rx_total, 1000));
    /* A device's sample at the earlier time still counts: its own last is earlier. */
    CHECK(ts_traffic_sample(t, "a", SECONDS(120), 3000, 1000));
    hour_of(t, "a", &hour);
    CHECK(hour.end == SECONDS(130) && near(hour.rx_total, 2000) && !hour.have_now);

    ts_traffic_free(t);

    /* An hour on, the samples before it go, but for the last, whose step into the hour counts as
     * far as it's in it: reads a minute apart from 100 s to 3820 s, then one at 3830 s, 100 B/s
     * all along, make the hour start at 230 s, inside the step from 220 s. */
    t = ts_traffic_new();
    for (int64_t s = 100, rx = 0; s <= 3820; s += 60, rx += 6000)
        CHECK(ts_traffic_sample(t, "a", SECONDS(s), rx, 0));
    CHECK(ts_traffic_sample(t, "a", SECONDS(3830), 62 * 6000 + 1000, 0));
    hour_of(t, "a", &hour);
    CHECK(hour.end == SECONDS(3830) && hour.since == SECONDS(230));
    CHECK(near(hour.rx_total, 360000) && near(hour.tx_total, 0));
    check_description(&hour, "Over the last hour, received 360.0 kB, at most 100 B/s, and sent 0 B, "
                             "at most 0 B/s. Now receiving 100 B/s and sending 0 B/s.");
    ts_traffic_free(t);

    /* However often samples come, a device keeps its last TS_TRAFFIC_MAX_SAMPLES, so that the step
     * from the oldest kept begins its hour. */
    t = ts_traffic_new();
    for (int64_t i = 0; i < 5000; i++)
        CHECK(ts_traffic_sample(t, "a", i * 1000, i, 0));
    hour_of(t, "a", &hour);
    CHECK(hour.since == (5000 - TS_TRAFFIC_MAX_SAMPLES) * 1000);
    CHECK(near(hour.rx_total, TS_TRAFFIC_MAX_SAMPLES - 1) && near(hour.rx_now, 1000));
    ts_traffic_free(t);

    /* An idle device's samples are one step, so that it keeps its hour whatever the reads: as
     * many as before, from the first. */
    t = ts_traffic_new();
    for (int64_t i = 0; i < 5000; i++)
        CHECK(ts_traffic_sample(t, "a", i * 1000, 4242, 77));
    CHECK(ts_traffic_sample(t, "a", SECONDS(5), 4242 + 10000, 77));
    hour_of(t, "a", &hour);
    CHECK(hour.since == 0 && hour.end == SECONDS(5) && near(hour.rx_total, 10000));
    CHECK(slice_at(&hour, SECONDS(2))->covered == SECONDS(5));
    /* The rate now is over the last 5 seconds, which the idle step reaches back over: not the
     * last millisecond's. */
    CHECK(hour.have_now && near(hour.rx_now, 2000) && near(hour.rx_peak, 2000));
    CHECK(near(ts_traffic_slice_rate(slice_at(&hour, SECONDS(2)), false), 2000));
    ts_traffic_free(t);
}

/* A status of the fixture's peers in state, but for those past n. */
static ts_status listing(const ts_status *fixture, size_t n, ts_backend_state state, bool have_self)
{
    ts_status s = *fixture;

    s.n_peers = n;
    s.backend_state = state;
    s.have_self = have_self;
    return s;
}

static void test_traffic_devices(void)
{
    ts_status fixture, s;
    ts_traffic *t = ts_traffic_new();
    ts_traffic_hour hour;
    const ts_peer *laptop, *router;
    const char *kept[2];

    load_status(&fixture);
    laptop = peer(&fixture, "nLaptop2CNTRL");
    router = peer(&fixture, "nRouter5CNTRL");
    CHECK(fixture.n_peers >= 3 && strcmp(fixture.peers[fixture.n_peers - 1].id, laptop->id) != 0);

    /* Each read samples every device listed. */
    CHECK(ts_traffic_read_status(t, &fixture, SECONDS(10)));
    s = listing(&fixture, fixture.n_peers, TS_BACKEND_RUNNING, true);
    for (size_t i = 0; i < s.n_peers; i++)
        s.peers[i].rx_bytes += 1000 * (int64_t)(i + 1);
    CHECK(ts_traffic_read_status(t, &s, SECONDS(20)));
    for (size_t i = 0; i < s.n_peers; i++) {
        hour_of(t, s.peers[i].id, &hour);
        CHECK(near(hour.rx_now, 100.0 * (double)(i + 1)) && hour.end == SECONDS(20));
    }
    hour_of(t, laptop->id, &hour);
    CHECK(near(hour.tx_now, 0) && hour.since == SECONDS(10));

    /* The last device left the tailnet: a read that lists the others forgets it. */
    s = listing(&fixture, fixture.n_peers - 1, TS_BACKEND_RUNNING, true);
    CHECK(ts_traffic_read_status(t, &s, SECONDS(30)));
    CHECK(!ts_traffic_get_hour(t, fixture.peers[fixture.n_peers - 1].id, &hour));
    hour_of(t, laptop->id, &hour);
    CHECK(hour.end == SECONDS(30) && hour.since == SECONDS(10));
    /* Back, it starts again: nothing between the read it left in and the one it's back in. */
    s = listing(&fixture, fixture.n_peers, TS_BACKEND_RUNNING, true);
    CHECK(ts_traffic_read_status(t, &s, SECONDS(40)));
    hour_of(t, fixture.peers[fixture.n_peers - 1].id, &hour);
    CHECK(hour.since == hour.end && hour.end == SECONDS(40) && !hour.have_now);

    /* Reads that don't list the whole tailnet forget no one: stopped, or still starting, with no
     * peers, or running without this device's details yet. */
    s = listing(&fixture, 0, TS_BACKEND_STOPPED, true);
    CHECK(ts_traffic_read_status(t, &s, SECONDS(50)));
    s = listing(&fixture, 0, TS_BACKEND_NO_STATE, false);
    CHECK(ts_traffic_read_status(t, &s, SECONDS(60)));
    s = listing(&fixture, 1, TS_BACKEND_RUNNING, false);
    CHECK(ts_traffic_read_status(t, &s, SECONDS(70)));
    for (size_t i = 0; i < fixture.n_peers; i++)
        CHECK(ts_traffic_get_hour(t, fixture.peers[i].id, &hour) && hour.end == SECONDS(70));
    hour_of(t, router->id, &hour);
    CHECK(!hour.have_now && hour.since == SECONDS(10));

    /* As an event stream would say which devices are in the tailnet. */
    kept[0] = router->id;
    kept[1] = "nGone99CNTRL";
    ts_traffic_keep(t, kept, 2);
    CHECK(ts_traffic_get_hour(t, router->id, &hour) && !ts_traffic_get_hour(t, laptop->id, &hour));
    CHECK(!ts_traffic_get_hour(t, "nGone99CNTRL", &hour));
    ts_traffic_keep(t, NULL, 0);
    CHECK(!ts_traffic_get_hour(t, router->id, &hour) && hour.end == SECONDS(70));
    /* Forgotten, a device's next sample starts it again. */
    CHECK(ts_traffic_sample(t, router->id, SECONDS(80), router->rx_bytes, router->tx_bytes));
    hour_of(t, router->id, &hour);
    CHECK(hour.since == hour.end);
    ts_status_clear(&fixture);
    ts_traffic_free(t);
}

static void test_traffic_mullvad(void)
{
    ts_status fixture, s;
    ts_traffic *t = ts_traffic_new();
    ts_traffic_hour hour;
    ts_peer *peers, *mullvad;

    load_status(&fixture);
    CHECK(fixture.n_mullvad >= 2 && !fixture.mullvad[0].exit_node);
    /* Mullvad's exit nodes have pages too: each read samples them, and keeps them. */
    CHECK(ts_traffic_read_status(t, &fixture, SECONDS(10)));
    CHECK(ts_traffic_read_status(t, &fixture, SECONDS(20)));
    hour_of(t, fixture.mullvad[0].id, &hour);
    CHECK(hour.since == SECONDS(10) && hour.have_now && hour.rx_now == 0);
    hour_of(t, fixture.mullvad[1].id, &hour);
    CHECK(hour.since == SECONDS(10));

    /* The one in use is among the peers too, and sampled once. */
    peers = calloc(fixture.n_peers + 1, sizeof *peers);
    mullvad = calloc(fixture.n_mullvad, sizeof *mullvad);
    if (peers == NULL || mullvad == NULL)
        exit(2);
    memcpy(peers, fixture.peers, fixture.n_peers * sizeof *peers);
    memcpy(mullvad, fixture.mullvad, fixture.n_mullvad * sizeof *mullvad);
    mullvad[0].exit_node = true;
    mullvad[0].rx_bytes += 3000;
    peers[fixture.n_peers] = mullvad[0];
    s = listing(&fixture, fixture.n_peers + 1, TS_BACKEND_RUNNING, true);
    s.peers = peers;
    s.mullvad = mullvad;
    CHECK(ts_traffic_read_status(t, &s, SECONDS(30)));
    hour_of(t, fixture.mullvad[0].id, &hour);
    CHECK(hour.have_now && near(hour.rx_now, 300) && near(hour.rx_total, 3000));
    free(peers);
    free(mullvad);

    /* No longer listed, as when the tailnet drops Mullvad's add-on, they're forgotten. */
    s = listing(&fixture, fixture.n_peers, TS_BACKEND_RUNNING, true);
    s.n_mullvad = 0;
    CHECK(ts_traffic_read_status(t, &s, SECONDS(40)));
    CHECK(!ts_traffic_get_hour(t, fixture.mullvad[0].id, &hour));
    CHECK(!ts_traffic_get_hour(t, fixture.mullvad[1].id, &hour));
    CHECK(ts_traffic_get_hour(t, fixture.peers[0].id, &hour));
    ts_status_clear(&fixture);
    ts_traffic_free(t);
}

static void test_traffic_describe(void)
{
    ts_traffic_hour hour;

    memset(&hour, 0, sizeof hour);
    hour.end = SECONDS(5000);
    hour.since = SECONDS(5000);
    check_description(&hour, "No traffic measured yet.");
    hour.since = SECONDS(4999);
    check_description(&hour, "Nothing received or sent over the last second.");
    hour.since = SECONDS(4998) + 400000;
    check_description(&hour, "Nothing received or sent over the last 2 seconds.");
    hour.since = SECONDS(4941);
    check_description(&hour, "Nothing received or sent over the last 59 seconds.");
    hour.since = SECONDS(4940);
    check_description(&hour, "Nothing received or sent over the last minute.");
    hour.since = SECONDS(4910);
    check_description(&hour, "Nothing received or sent over the last 2 minutes.");
    hour.since = SECONDS(5000 - 3569);
    check_description(&hour, "Nothing received or sent over the last 59 minutes.");
    hour.since = SECONDS(5000 - 3569) - 400000;
    check_description(&hour, "Nothing received or sent over the last 59 minutes.");
    /* Half a second short of 59 and a half minutes is as many, rounded: no "60 minutes". */
    hour.since = SECONDS(5000 - 3569) - 600000;
    check_description(&hour, "Nothing received or sent over the last hour.");
    hour.since = SECONDS(5000 - 3570);
    check_description(&hour, "Nothing received or sent over the last hour.");
    /* An hour not made by ts_traffic_get_hour, since too far before end to subtract. */
    hour.since = INT64_MIN;
    hour.end = INT64_MAX;
    check_description(&hour, "Nothing received or sent over the last hour.");
    hour.since = -2;
    hour.end = INT64_MAX - 1;
    check_description(&hour, "Nothing received or sent over the last hour.");
    hour.since = SECONDS(5000 - 3570);
    hour.end = SECONDS(5000);
    hour.rx_total = 0.4;
    hour.have_now = true;
    check_description(&hour, "Nothing received or sent over the last hour. Now receiving 0 B/s and "
                             "sending 0 B/s.");
    hour.tx_total = 123456789;
    hour.tx_peak = 2.5e6;
    hour.rx_peak = 0.25;
    hour.tx_now = 1999.4;
    check_description(&hour, "Over the last hour, received 0 B, at most 0 B/s, and sent 123.5 MB, "
                             "at most 2.5 MB/s. Now receiving 0 B/s and sending 2.0 kB/s.");
}

/* ---- Exit node by network ---- */

/* Checks the key a network goes by, then reads it back as that network. */
static void check_network_key(ts_network_kind kind, const char *id, size_t len, const char *expected)
{
    char key[TS_NETWORK_KEY_SIZE];
    unsigned char back[TS_CONNECTION_ID_MAX];
    ts_network_kind back_kind = kind == TS_NETWORK_WIFI ? TS_NETWORK_WIRED : TS_NETWORK_WIFI;
    size_t back_len = 0;

    CHECK(ts_network_key(kind, (const unsigned char *)id, len, key));
    CHECK_STR(key, expected);
    CHECK(ts_network_key_parse(key, &back_kind, back, &back_len));
    CHECK(back_kind == kind && back_len == len && memcmp(back, id, len) == 0);
}

static void test_network_keys(void)
{
    char key[TS_NETWORK_KEY_SIZE] = "untouched";
    unsigned char id[TS_CONNECTION_ID_MAX], every[256], longest[TS_CONNECTION_ID_MAX];
    ts_network_kind kind = TS_NETWORK_WIRED;
    size_t len = 99;

    /* An ID as a string literal: its bytes, a NUL among them too, without the one at its end. */
#define CHECK_NETWORK_KEY(kind, id, expected) check_network_key(kind, id, sizeof id - 1, expected)
    CHECK_NETWORK_KEY(TS_NETWORK_WIFI, "Home", "wifi:Home");
    CHECK_NETWORK_KEY(TS_NETWORK_WIFI, "Joe's Caf\xc3\xa9 & Bar; 2", "wifi:Joe's Caf%C3%A9 & Bar; 2");
    CHECK_NETWORK_KEY(TS_NETWORK_WIFI, " 100% \x7f\x00\t", "wifi: 100%25 %7F%00%09");
    CHECK_NETWORK_KEY(TS_NETWORK_WIRED, "5f1b6a52-0c7d-4b8e-9b0a-2a5f0e4c3d21",
                      "wired:5f1b6a52-0c7d-4b8e-9b0a-2a5f0e4c3d21");
#undef CHECK_NETWORK_KEY
    /* The longest IDs, every byte escaped: the key fills its room. */
    memset(longest, 0xff, sizeof longest);
    CHECK(ts_network_key(TS_NETWORK_WIRED, longest, TS_CONNECTION_ID_MAX, key));
    CHECK(strlen(key) == TS_NETWORK_KEY_SIZE - 1);
    CHECK(ts_network_key_parse(key, &kind, id, &len) && kind == TS_NETWORK_WIRED &&
          len == TS_CONNECTION_ID_MAX && memcmp(id, longest, len) == 0);
    CHECK(ts_network_key(TS_NETWORK_WIFI, longest, TS_SSID_MAX, key));
    CHECK(strlen(key) == strlen(TS_NETWORK_WIFI_PREFIX) + 3 * TS_SSID_MAX);
    /* Every byte, eight at a time, reads back as itself. */
    for (int i = 0; i < 256; i++)
        every[i] = (unsigned char)i;
    for (size_t i = 0; i < sizeof every; i += 8) {
        CHECK(ts_network_key(TS_NETWORK_WIFI, every + i, 8, key));
        CHECK(ts_network_key_parse(key, &kind, id, &len) && kind == TS_NETWORK_WIFI && len == 8 &&
              memcmp(id, every + i, 8) == 0);
    }
    /* None for an empty ID, one too long, or a kind out of range. */
    CHECK(!ts_network_key(TS_NETWORK_WIFI, (const unsigned char *)"", 0, key) && key[0] == '\0');
    strcpy(key, "untouched");
    CHECK(!ts_network_key(TS_NETWORK_WIFI, longest, TS_SSID_MAX + 1, key) && key[0] == '\0');
    CHECK(!ts_network_key(TS_NETWORK_WIRED, longest, TS_CONNECTION_ID_MAX + 1, key));
    CHECK(!ts_network_key((ts_network_kind)7, (const unsigned char *)"x", 1, key));
    CHECK(!ts_network_key(TS_NETWORK_WIFI, NULL, 1, key));

    /* Written by hand: escapes in either case, other bytes as they are. */
    CHECK(ts_network_key_parse("wifi:caf%c3%A9", &kind, id, &len) && kind == TS_NETWORK_WIFI &&
          len == 5 && memcmp(id, "caf\xc3\xa9", 5) == 0);
    CHECK(ts_network_key_parse("wifi:Caf\xc3\xa9 \x01", &kind, id, &len) && len == 7 &&
          memcmp(id, "Caf\xc3\xa9 \x01", 7) == 0);
    CHECK(ts_network_key_parse("wired:Office LAN", &kind, id, &len) && kind == TS_NETWORK_WIRED &&
          len == 10);
    /* Nothing set for what isn't a key. */
    kind = TS_NETWORK_WIRED;
    len = 99;
    CHECK(!ts_network_key_parse("wifi:", &kind, id, &len));
    CHECK(!ts_network_key_parse("wired:", &kind, id, &len));
    CHECK(!ts_network_key_parse("Home", &kind, id, &len));
    CHECK(!ts_network_key_parse("WIFI:Home", &kind, id, &len));
    CHECK(!ts_network_key_parse(" wifi:Home", &kind, id, &len));
    CHECK(!ts_network_key_parse("ethernet:Home", &kind, id, &len));
    CHECK(!ts_network_key_parse("", &kind, id, &len));
    CHECK(!ts_network_key_parse(NULL, &kind, id, &len));
    CHECK(!ts_network_key_parse("wifi:100%", &kind, id, &len));
    CHECK(!ts_network_key_parse("wifi:100%4", &kind, id, &len));
    CHECK(!ts_network_key_parse("wifi:100%4g", &kind, id, &len));
    CHECK(!ts_network_key_parse("wifi:%%41", &kind, id, &len));
    CHECK(!ts_network_key_parse("wifi:123456789012345678901234567890123", &kind, id, &len));
    CHECK(!ts_network_key_parse("wifi:%41%41%41%41%41%41%41%41%41%41%41%41%41%41%41%41"
                                "%41%41%41%41%41%41%41%41%41%41%41%41%41%41%41%41%41",
                                &kind, id, &len));
    CHECK(kind == TS_NETWORK_WIRED && len == 99);
    /* The longest a Wi-Fi network's name can be, and a wired connection's ID. */
    CHECK(ts_network_key_parse("wifi:12345678901234567890123456789012", &kind, id, &len) &&
          len == TS_SSID_MAX);
    memset(key, 0, sizeof key);
    memcpy(key, "wired:", 6);
    memset(key + 6, 'a', TS_CONNECTION_ID_MAX);
    CHECK(ts_network_key_parse(key, &kind, id, &len) && len == TS_CONNECTION_ID_MAX);
    key[6 + TS_CONNECTION_ID_MAX] = 'a';
    CHECK(!ts_network_key_parse(key, &kind, id, &len));
}

static void test_netrule_decide(void)
{
    char node[] = "nFriend1CNTRL", other[] = "nOther2CNTRL", none[] = "", automatic[] = "auto:any",
         any[] = "any";
    ts_prefs off = {0}, manual = {0}, other_node = {0}, chose = {0}, choosing = {0};

    off.exit_node_id = none;
    off.auto_exit_node = none;
    manual = off;
    manual.exit_node_id = node;
    other_node = off;
    other_node.exit_node_id = other;
    /* tailscaled chooses it itself: before it has one, and once it chose this very node. */
    choosing = off;
    choosing.exit_node_id = automatic;
    choosing.auto_exit_node = any;
    chose = off;
    chose.exit_node_id = node;
    chose.auto_exit_node = any;

    /* In neither list: nothing, whatever the exit node. */
    CHECK(ts_netrule_decide(TS_TRUST_NONE, node, &off) == TS_NETRULE_NOTHING);
    CHECK(ts_netrule_decide(TS_TRUST_NONE, TS_AUTO_EXIT_NODE, &manual) == TS_NETRULE_NOTHING);
    /* Trusted: the exit node in use goes off, whichever it is. */
    CHECK(ts_netrule_decide(TS_TRUST_TRUSTED, node, &off) == TS_NETRULE_NOTHING);
    CHECK(ts_netrule_decide(TS_TRUST_TRUSTED, node, &manual) == TS_NETRULE_STOP_EXIT_NODE);
    CHECK(ts_netrule_decide(TS_TRUST_TRUSTED, NULL, &other_node) == TS_NETRULE_STOP_EXIT_NODE);
    CHECK(ts_netrule_decide(TS_TRUST_TRUSTED, TS_AUTO_EXIT_NODE, &choosing) ==
          TS_NETRULE_STOP_EXIT_NODE);
    CHECK(ts_netrule_decide(TS_TRUST_TRUSTED, TS_AUTO_EXIT_NODE, &chose) ==
          TS_NETRULE_STOP_EXIT_NODE);
    /* Untrusted, Automatic: on, unless tailscaled chooses it itself already. */
    CHECK(ts_netrule_decide(TS_TRUST_UNTRUSTED, TS_AUTO_EXIT_NODE, &off) == TS_NETRULE_USE_EXIT_NODE);
    CHECK(ts_netrule_decide(TS_TRUST_UNTRUSTED, "AUTO:ANY", &off) == TS_NETRULE_USE_EXIT_NODE);
    CHECK(ts_netrule_decide(TS_TRUST_UNTRUSTED, TS_AUTO_EXIT_NODE, &manual) ==
          TS_NETRULE_USE_EXIT_NODE);
    CHECK(ts_netrule_decide(TS_TRUST_UNTRUSTED, TS_AUTO_EXIT_NODE, &choosing) == TS_NETRULE_NOTHING);
    CHECK(ts_netrule_decide(TS_TRUST_UNTRUSTED, TS_AUTO_EXIT_NODE, &chose) == TS_NETRULE_NOTHING);
    /* Untrusted, a node: on, unless it's the exit node chosen by hand already. */
    CHECK(ts_netrule_decide(TS_TRUST_UNTRUSTED, node, &off) == TS_NETRULE_USE_EXIT_NODE);
    CHECK(ts_netrule_decide(TS_TRUST_UNTRUSTED, node, &manual) == TS_NETRULE_NOTHING);
    CHECK(ts_netrule_decide(TS_TRUST_UNTRUSTED, node, &other_node) == TS_NETRULE_USE_EXIT_NODE);
    CHECK(ts_netrule_decide(TS_TRUST_UNTRUSTED, node, &chose) == TS_NETRULE_USE_EXIT_NODE);
    CHECK(ts_netrule_decide(TS_TRUST_UNTRUSTED, node, &choosing) == TS_NETRULE_USE_EXIT_NODE);
    /* No choice, or a mark out of range: nothing. */
    CHECK(ts_netrule_decide(TS_TRUST_UNTRUSTED, NULL, &off) == TS_NETRULE_NOTHING);
    CHECK(ts_netrule_decide(TS_TRUST_UNTRUSTED, "", &off) == TS_NETRULE_NOTHING);
    CHECK(ts_netrule_decide((ts_trust)9, node, &manual) == TS_NETRULE_NOTHING);
}

static void test_netrule_exit_node_changed(void)
{
    char node[] = "nFriend1CNTRL", other[] = "nOther2CNTRL", none[] = "", automatic[] = "auto:any",
         any[] = "any";
    ts_prefs off = {0}, manual = {0}, choosing = {0}, chose = {0}, unset = {0};

    off.exit_node_id = none;
    off.auto_exit_node = none;
    manual = off;
    manual.exit_node_id = node;
    choosing = off;
    choosing.exit_node_id = automatic;
    choosing.auto_exit_node = any;
    chose = off;
    chose.exit_node_id = other;
    chose.auto_exit_node = any;

    /* As they were: no change. */
    CHECK(!ts_netrule_exit_node_changed("", "", &off));
    CHECK(!ts_netrule_exit_node_changed(node, "", &manual));
    CHECK(!ts_netrule_exit_node_changed(automatic, "any", &choosing));
    /* Another node chosen, or one turned off or on: a change. */
    CHECK(ts_netrule_exit_node_changed(other, "", &manual));
    CHECK(ts_netrule_exit_node_changed("", "", &manual));
    CHECK(ts_netrule_exit_node_changed(node, "", &off));
    /* Automatic turned on or off: a change, whatever the node. */
    CHECK(ts_netrule_exit_node_changed("", "", &choosing));
    CHECK(ts_netrule_exit_node_changed(node, "", &chose));
    CHECK(ts_netrule_exit_node_changed(other, "any", &manual));
    CHECK(ts_netrule_exit_node_changed(automatic, "any", &off));
    /* tailscaled choosing it itself both times, moving to another node on its own: no change. */
    CHECK(!ts_netrule_exit_node_changed(automatic, "any", &chose));
    CHECK(!ts_netrule_exit_node_changed(node, "any", &chose));
    CHECK(!ts_netrule_exit_node_changed(other, "any", &choosing));
    /* NULL as "". */
    CHECK(!ts_netrule_exit_node_changed(NULL, NULL, &off));
    CHECK(!ts_netrule_exit_node_changed(NULL, NULL, &unset));
    CHECK(!ts_netrule_exit_node_changed("", "", &unset));
    CHECK(ts_netrule_exit_node_changed(node, NULL, &unset));
    CHECK(ts_netrule_exit_node_changed(NULL, "any", &unset));
}

static bool parse_serve(const char *json, ts_shares *out)
{
    return ts_shares_parse(json, strlen(json), out);
}

/* Whether a share is what's wanted, saying how it isn't. */
static bool share_is(const ts_share *s, ts_share_kind kind, unsigned port, const char *host,
                     const char *mount, const char *target, bool https, bool funnel,
                     bool foreground)
{
    bool ok = s->kind == kind && s->port == port && strcmp(s->host, host) == 0 &&
              strcmp(s->mount, mount) == 0 && strcmp(s->target, target) == 0 &&
              s->https == https && s->funnel == funnel && s->foreground == foreground;

    if (!ok)
        fprintf(stderr, "share: kind %d, port %u, host \"%s\", mount \"%s\", target \"%s\", https %d, "
                        "funnel %d, foreground %d\n",
                (int)s->kind, (unsigned)s->port, s->host, s->mount, s->target, s->https, s->funnel,
                s->foreground);
    return ok;
}

static bool taken_are(const ts_shares *s, const uint16_t *ports, size_t n)
{
    if (s->n_taken != n)
        return false;
    for (size_t i = 0; i < n; i++) {
        if (s->taken[i] != ports[i])
            return false;
    }
    return true;
}

#define WS "workstation.example-tailnet.ts.net"

/* As tailscaled writes it: a proxy and a folder at 443, a Funnel at 8443, a TCP forward at 10000,
 * a terminal's share at 5000, and a Tailscale Service this device hosts, which isn't its own. */
static void test_serve_fixture(void)
{
    static const uint16_t taken[] = {443, 5000, 8443, 10000};
    size_t len;
    char *json = read_fixture("serve-config.json", &len);
    ts_shares s;

    CHECK(ts_shares_parse(json, len, &s));
    free(json);
    CHECK(s.n_shares == 5);
    if (s.n_shares == 5) {
        CHECK(share_is(&s.shares[0], TS_SHARE_PROXY, 443, WS, "/", "http://127.0.0.1:3000", true,
                       false, false));
        CHECK(share_is(&s.shares[1], TS_SHARE_FILES, 443, WS, "/docs", "/srv/docs", true, false,
                       false));
        CHECK(share_is(&s.shares[2], TS_SHARE_PROXY, 5000, WS, "/", "http://127.0.0.1:5000", true,
                       false, true));
        CHECK(share_is(&s.shares[3], TS_SHARE_PROXY, 8443, WS, "/", "http://127.0.0.1:8080", true,
                       true, false));
        CHECK(share_is(&s.shares[4], TS_SHARE_TCP, 10000, "", "", "127.0.0.1:5432", false, false,
                       false));
    }
    CHECK(taken_are(&s, taken, 4));
    CHECK(ts_shares_port_taken(&s, 443) && ts_shares_port_taken(&s, 10000));
    CHECK(!ts_shares_port_taken(&s, 80) && !ts_shares_port_taken(&s, 0));
    ts_shares_clear(&s);
    CHECK(s.shares == NULL && s.n_shares == 0 && s.taken == NULL && s.n_taken == 0);
}

static void test_serve_variants(void)
{
    ts_shares s;

    /* Nothing shared: null, as before anything set it, or an empty configuration, as after the
     * last share stopped. */
    CHECK(parse_serve("null", &s) && s.n_shares == 0 && s.shares == NULL && s.n_taken == 0);
    CHECK(parse_serve(" {} \n", &s) && s.n_shares == 0 && s.n_taken == 0);
    CHECK(parse_serve("{\"TCP\":null,\"Web\":null,\"AllowFunnel\":null,\"Foreground\":null}", &s) &&
          s.n_shares == 0);

    /* A handler serves the first of its text, redirect, file or folder, and proxy that's set, as
     * tailscaled does; one with none serves only errors, and isn't listed, though its port is
     * taken; so is a null one's. */
    CHECK(parse_serve("{\"TCP\":{\"443\":{\"HTTPS\":true},\"80\":{\"HTTP\":true}},"
                      "\"Web\":{\"h:443\":{\"Handlers\":{\"/a\":{\"Proxy\":\"p\",\"Text\":\"hi\"},"
                      "\"/b\":{\"Path\":\"/srv\",\"Redirect\":\"301:https://example.com\"},"
                      "\"/c\":{\"Proxy\":\"p\",\"Path\":\"/srv\"},\"/d\":{},\"/e\":null,"
                      "\"/f\":{\"Proxy\":\"\",\"Text\":null}}},"
                      "\"h:80\":{\"Handlers\":{\"/\":{\"Proxy\":\"http://127.0.0.1:8000\","
                      "\"AcceptAppCaps\":[\"example.com/cap/x\"]}}}}}",
                      &s));
    CHECK(s.n_shares == 4);
    if (s.n_shares == 4) {
        CHECK(share_is(&s.shares[0], TS_SHARE_PROXY, 80, "h", "/", "http://127.0.0.1:8000", false,
                       false, false));
        CHECK(share_is(&s.shares[1], TS_SHARE_TEXT, 443, "h", "/a", "hi", true, false, false));
        CHECK(share_is(&s.shares[2], TS_SHARE_REDIRECT, 443, "h", "/b", "301:https://example.com",
                       true, false, false));
        CHECK(share_is(&s.shares[3], TS_SHARE_FILES, 443, "h", "/c", "/srv", true, false, false));
    }
    ts_shares_clear(&s);
    /* What a handler or a port doesn't serve isn't read, so U+0000 there is let be, as tailscaled
     * doesn't use it either: a Proxy after a Text, a web handler's TCPForward, a web server no
     * port serves. */
    CHECK(parse_serve("{\"TCP\":{\"443\":{\"HTTPS\":true,\"TCPForward\":\"\\u0000\"}},"
                      "\"Web\":{\"h:443\":{\"Handlers\":{\"/\":{\"Text\":\"hi\","
                      "\"Proxy\":\"\\u0000\"}}},"
                      "\"h:8443\":{\"Handlers\":{\"/\":{\"Proxy\":\"\\u0000\"}}}}}",
                      &s));
    CHECK(s.n_shares == 1 && s.n_taken == 2);
    if (s.n_shares == 1)
        CHECK(share_is(&s.shares[0], TS_SHARE_TEXT, 443, "h", "/", "hi", true, false, false));
    ts_shares_clear(&s);

    /* A TCP forward, which, with TerminateTLS, decrypts TLS for that name first; Funnel reaches it
     * from any name at its port. A handler that serves the web too serves the web alone, as
     * tailscaled takes HTTPS and HTTP before a forward. */
    CHECK(parse_serve("{\"TCP\":{\"22\":{\"TCPForward\":\"127.0.0.1:22\"},"
                      "\"443\":{\"TCPForward\":\"127.0.0.1:8443\",\"TerminateTLS\":\"t.example\"},"
                      "\"8443\":{\"HTTPS\":true,\"TCPForward\":\"127.0.0.1:2222\"}},"
                      "\"Web\":{\"t.example:8443\":{\"Handlers\":{\"/\":{\"Proxy\":\"x\"}}}},"
                      "\"AllowFunnel\":{\"t.example:443\":true,\"t.example:22\":false}}",
                      &s));
    CHECK(s.n_shares == 3);
    if (s.n_shares == 3) {
        CHECK(share_is(&s.shares[0], TS_SHARE_TCP, 22, "", "", "127.0.0.1:22", false, false, false));
        CHECK(share_is(&s.shares[1], TS_SHARE_TCP, 443, "t.example", "", "127.0.0.1:8443", true,
                       true, false));
        CHECK(share_is(&s.shares[2], TS_SHARE_PROXY, 8443, "t.example", "/", "x", true, false,
                       false));
    }
    ts_shares_clear(&s);

    /* A web server's configuration is served only at a port whose handler serves the web: none
     * here is listed, though each takes its port. */
    {
        static const uint16_t taken[] = {443, 8080, 8443};

        CHECK(parse_serve("{\"TCP\":{\"8443\":null,\"8080\":{}},\"Web\":{\"h:443\":{\"Handlers\":"
                          "{\"/\":{\"Proxy\":\"x\"}}},\"h:8443\":{\"Handlers\":{\"/\":{\"Proxy\":\"y\"}}},"
                          "\"h:8080\":null}}",
                          &s));
        CHECK(s.n_shares == 0 && taken_are(&s, taken, 3));
        ts_shares_clear(&s);
    }

    /* A terminal's Funnel reaches a background share, as tailscaled lets any configuration's reach a
     * name and port; and takes its port, where a share made would be reached from the internet,
     * while one that's false doesn't. */
    {
        static const uint16_t taken[] = {443, 8443};

        CHECK(parse_serve("{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"h:443\":{\"Handlers\":"
                          "{\"/\":{\"Proxy\":\"x\"}}}},\"Foreground\":{\"s1\":{\"AllowFunnel\":"
                          "{\"h:443\":true,\"h:8443\":true,\"h:10000\":false}},\"s2\":null}}",
                          &s));
        CHECK(s.n_shares == 1 && s.shares[0].funnel && !s.shares[0].foreground);
        CHECK(taken_are(&s, taken, 2));
        ts_shares_clear(&s);
    }

    /* The background's shares come before the terminals' at a port, then by name and path; the
     * services', and fields Tailspin doesn't know, are left alone. */
    CHECK(parse_serve("{\"Foreground\":{\"s\":{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"a:443\":"
                      "{\"Handlers\":{\"/\":{\"Proxy\":\"fg\"}}}}}},\"Future\":{\"x\":[1]},"
                      "\"Services\":{\"svc:a\":{\"TCP\":{\"8443\":{\"HTTPS\":true}},\"Web\":{\"a.t:8443\":"
                      "{\"Handlers\":{\"/\":{\"Proxy\":\"svc\"}}}}}},"
                      "\"TCP\":{\"443\":{\"HTTPS\":true,\"ProxyProtocol\":2}},\"Web\":{\"b:443\":{\"Handlers\":"
                      "{\"/z\":{\"Proxy\":\"z\"},\"/\":{\"Proxy\":\"b\"}}},\"a:443\":{\"Handlers\":"
                      "{\"/\":{\"Proxy\":\"a\"}}}}}",
                      &s));
    CHECK(s.n_shares == 4);
    if (s.n_shares == 4) {
        CHECK(share_is(&s.shares[0], TS_SHARE_PROXY, 443, "a", "/", "a", true, false, false));
        CHECK(share_is(&s.shares[1], TS_SHARE_PROXY, 443, "b", "/", "b", true, false, false));
        CHECK(share_is(&s.shares[2], TS_SHARE_PROXY, 443, "b", "/z", "z", true, false, false));
        CHECK(share_is(&s.shares[3], TS_SHARE_PROXY, 443, "a", "/", "fg", true, false, true));
    }
    CHECK(s.n_taken == 1 && !ts_shares_port_taken(&s, 8443));
    ts_shares_clear(&s);

    /* A name and port written otherwise than tailscaled looks them up, as Go's net.JoinHostPort
     * writes them, isn't served, so isn't listed, but takes its port. */
    {
        static const uint16_t taken[] = {443};

        CHECK(parse_serve("{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"[h]:443\":{\"Handlers\":"
                          "{\"/\":{\"Proxy\":\"x\"}}}}}",
                          &s));
        CHECK(s.n_shares == 0 && taken_are(&s, taken, 1));
        ts_shares_clear(&s);
    }

    /* An IPv6 address as the name, in brackets; and names and paths written with escapes. */
    CHECK(parse_serve("{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"[fd7a:115c:a1e0::1]:443\":"
                      "{\"Handlers\":{\"\\/caf\\u00e9\":{\"Proxy\":\"\\u003chttp://x\\u003e\"}}}}}",
                      &s));
    CHECK(s.n_shares == 1 &&
          share_is(&s.shares[0], TS_SHARE_PROXY, 443, "fd7a:115c:a1e0::1", "/caf\xc3\xa9",
                   "<http://x>", true, false, false));
    ts_shares_clear(&s);
}

static void test_serve_malformed(void)
{
    static const char *const malformed[] = {
        "", "  ", "[]", "\"x\"", "1", "true", "{} {}", "{\"TCP\":{", "{\"TCP\":{},}",
        /* Maps that aren't objects. */
        "{\"TCP\":[]}", "{\"Web\":\"x\"}", "{\"AllowFunnel\":1}", "{\"Foreground\":[]}",
        /* Ports that aren't Go's uint16 as it writes them. */
        "{\"TCP\":{\"0443\":{}}}", "{\"TCP\":{\"0\":{}}}", "{\"TCP\":{\"65536\":{}}}",
        "{\"TCP\":{\"x\":{}}}", "{\"TCP\":{\"\":{}}}", "{\"TCP\":{\"-1\":{}}}", "{\"TCP\":{\"44 3\":{}}}",
        /* Handlers of the wrong type, or with fields of the wrong type. */
        "{\"TCP\":{\"443\":1}}", "{\"TCP\":{\"443\":{\"HTTPS\":\"yes\"}}}",
        "{\"TCP\":{\"443\":{\"HTTP\":1}}}", "{\"TCP\":{\"443\":{\"TCPForward\":5}}}",
        "{\"TCP\":{\"443\":{\"TerminateTLS\":true}}}",
        /* Names and ports that aren't one. */
        "{\"Web\":{\"host\":{}}}", "{\"Web\":{\"h:x\":{}}}", "{\"Web\":{\":443\":{}}}",
        "{\"Web\":{\"a:b:443\":{}}}", "{\"Web\":{\"[::1:443\":{}}}", "{\"Web\":{\"[::1]443\":{}}}",
        "{\"Web\":{\"a]:443\":{}}}", "{\"Web\":{\"h:0\":{}}}", "{\"AllowFunnel\":{\"h\":true}}",
        /* Web servers and handlers of the wrong type. */
        "{\"Web\":{\"h:443\":[]}}", "{\"Web\":{\"h:443\":{\"Handlers\":[]}}}",
        "{\"Web\":{\"h:443\":{\"Handlers\":{\"/\":1}}}}",
        "{\"Web\":{\"h:443\":{\"Handlers\":{\"/\":{\"Proxy\":1}}}}}",
        "{\"Web\":{\"h:443\":{\"Handlers\":{\"/\":{\"Redirect\":[]}}}}}",
        "{\"AllowFunnel\":{\"h:443\":1}}", "{\"AllowFunnel\":{\"h:443\":\"true\"}}",
        /* A terminal's configuration, malformed. */
        "{\"Foreground\":{\"s\":1}}", "{\"Foreground\":{\"s\":{\"TCP\":{\"x\":{}}}}}",
        /* A member named twice, written the same or with escapes. */
        "{\"TCP\":{},\"TCP\":{}}", "{\"TCP\":{\"443\":{},\"443\":{}}}",
        "{\"Web\":{\"h:443\":{},\"\\u0068:443\":{}}}",
        "{\"Web\":{\"h:443\":{\"Handlers\":{\"/\":{},\"\\/\":{}}}}}",
        "{\"Foreground\":{\"s\":{},\"s\":{}}}", "{\"AllowFunnel\":{\"h:443\":true,\"h:443\":false}}",
        "{\"TCP\":{\"443\":{\"HTTPS\":false,\"HTTPS\":true}}}",
        "{\"Web\":{\"h:443\":{\"Handlers\":{},\"Handlers\":{\"/\":{}}}}}",
        "{\"Web\":{\"h:443\":{\"Handlers\":{\"/\":{\"Proxy\":\"a\",\"Proxy\":\"b\"}}}}}",
        /* Strings Tailspin can't hold: U+0000 in a name, or in what a share serves. */
        "{\"Web\":{\"h\\u0000:443\":{}}}", "{\"x\\u0000\":1}",
        "{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"h:443\":{\"Handlers\":{\"/\":{\"Proxy\":\"a\\u0000\"}}}}}",
        "{\"TCP\":{\"22\":{\"TCPForward\":\"a\\u0000\"}}}",
        "{\"TCP\":{\"22\":{\"TCPForward\":\"a\",\"TerminateTLS\":\"h\\u0000\"}}}",
        "{\"TCP\":{\"22\":{\"TCPForward\":\"\",\"TerminateTLS\":\"h\\u0000\"}}}",
    };
    ts_shares s;

    for (size_t i = 0; i < sizeof malformed / sizeof malformed[0]; i++) {
        memset(&s, 0x5a, sizeof s);
        if (parse_serve(malformed[i], &s)) {
            CHECK(!"malformed serve configuration parsed");
            fprintf(stderr, "  it was: %s\n", malformed[i]);
            ts_shares_clear(&s);
            continue;
        }
        CHECK(s.shares == NULL && s.n_shares == 0 && s.taken == NULL && s.n_taken == 0);
    }
}

/* The configuration share_port makes from before, or NULL; checks the result. */
static char *shared(const char *before, const char *host, uint16_t port, uint16_t local, bool funnel,
                    ts_serve_edit want)
{
    char *out = (char *)"unset";
    ts_serve_edit got = ts_serve_share_port(before, strlen(before), host, port, local, funnel, &out);

    CHECK(got == want);
    CHECK((out != NULL) == (want == TS_SERVE_EDITED));
    return out;
}

#define CHECK_SHARED(before, host, port, local, funnel, want_json)                                 \
    do {                                                                                       \
        char *out_ = shared((before), (host), (port), (local), (funnel), TS_SERVE_EDITED);       \
        CHECK_STR(out_, (want_json));                                                          \
        free(out_);                                                                            \
    } while (0)

static void test_serve_share(void)
{
    ts_shares s;
    char *out;

    /* As tailscaled has none yet, or none left. */
    CHECK_SHARED("null", WS, 443, 3000, false,
                 "{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"" WS ":443\":{\"Handlers\":{\"/\":"
                 "{\"Proxy\":\"http://127.0.0.1:3000\"}}}}}");
    CHECK_SHARED(" {}\n", WS, 8443, 8080, true,
                 "{\"TCP\":{\"8443\":{\"HTTPS\":true}},\"Web\":{\"" WS ":8443\":{\"Handlers\":{\"/\":"
                 "{\"Proxy\":\"http://127.0.0.1:8080\"}}}},\"AllowFunnel\":{\"" WS ":8443\":true}}");
    CHECK_SHARED("{\"TCP\":null,\"AllowFunnel\":null}", "h", 10000, 65535, false,
                 "{\"TCP\":{\"10000\":{\"HTTPS\":true}},\"Web\":{\"h:10000\":{\"Handlers\":{\"/\":"
                 "{\"Proxy\":\"http://127.0.0.1:65535\"}}}}}");

    /* Every other part stays as it's written, in its place: other shares, a terminal's, the
     * services', fields Tailspin doesn't know, escapes and all. */
    CHECK_SHARED("{\"TCP\":{\"8443\":{\"HTTPS\":true,\"Later\":1}},\"Web\":{\"\\u0068:8443\":{\"Handlers\":"
                 "{\"/\":{\"Proxy\":\"x\",\"AcceptAppCaps\":[\"a\"]}}}},\"Services\":{\"svc:a\":{\"Tun\":true}},"
                 "\"AllowFunnel\":{\"h:8443\":true},\"Foreground\":{\"s\":{\"TCP\":{\"5000\":{\"HTTPS\":true}}}},"
                 "\"Future\":[1, 2.50e1, \"\\u2028\"]}",
                 "h", 443, 3000, false,
                 "{\"TCP\":{\"8443\":{\"HTTPS\":true,\"Later\":1},\"443\":{\"HTTPS\":true}},\"Web\":{\"\\u0068:8443\":"
                 "{\"Handlers\":{\"/\":{\"Proxy\":\"x\",\"AcceptAppCaps\":[\"a\"]}}},\"h:443\":{\"Handlers\":{\"/\":"
                 "{\"Proxy\":\"http://127.0.0.1:3000\"}}}},\"Services\":{\"svc:a\":{\"Tun\":true}},"
                 "\"AllowFunnel\":{\"h:8443\":true},\"Foreground\":{\"s\":{\"TCP\":{\"5000\":{\"HTTPS\":true}}}},"
                 "\"Future\":[1, 2.50e1, \"\\u2028\"]}");

    /* With the tailnet alone, a Funnel left for the name and port goes, so that the internet doesn't
     * reach it, and with it the map, once empty; another name's at the port stays. */
    CHECK_SHARED("{\"AllowFunnel\":{\"h:443\":true}}", "h", 443, 3000, false,
                 "{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"h:443\":{\"Handlers\":{\"/\":"
                 "{\"Proxy\":\"http://127.0.0.1:3000\"}}}}}");
    CHECK_SHARED("{\"AllowFunnel\":{\"old:443\":true,\"h:443\":false}}", "h", 443, 3000, false,
                 "{\"AllowFunnel\":{\"old:443\":true},\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":"
                 "{\"h:443\":{\"Handlers\":{\"/\":{\"Proxy\":\"http://127.0.0.1:3000\"}}}}}");
    CHECK_SHARED("{\"AllowFunnel\":{\"h:443\":false}}", "h", 443, 3000, true,
                 "{\"AllowFunnel\":{\"h:443\":true},\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":"
                 "{\"h:443\":{\"Handlers\":{\"/\":{\"Proxy\":\"http://127.0.0.1:3000\"}}}}}");
    /* An IPv6 address as the name goes in brackets. */
    CHECK_SHARED("null", "fd7a::1", 443, 80, false,
                 "{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"[fd7a::1]:443\":{\"Handlers\":{\"/\":"
                 "{\"Proxy\":\"http://127.0.0.1:80\"}}}}}");

    /* What it makes reads back as the share. */
    out = shared("{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"h:443\":{\"Handlers\":{\"/\":"
                 "{\"Proxy\":\"a\"}}}}}",
                 "h", 8443, 3000, true, TS_SERVE_EDITED);
    CHECK(out != NULL && parse_serve(out, &s));
    CHECK(s.n_shares == 2 &&
          share_is(&s.shares[1], TS_SHARE_PROXY, 8443, "h", "/", "http://127.0.0.1:3000", true, true,
                   false));
    ts_shares_clear(&s);
    free(out);

    /* A port anything takes is refused: a share, in the background or a terminal's, a web server
     * nothing serves, a TCP handler, null or not, a terminal's Funnel. */
    {
        static const char *const taken[] = {
            "{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"h:443\":{\"Handlers\":{\"/x\":{\"Proxy\":\"a\"}}}}}",
            "{\"TCP\":{\"443\":null}}",
            "{\"TCP\":{\"443\":{\"TCPForward\":\"127.0.0.1:22\"}}}",
            "{\"Web\":{\"other:443\":null}}",
            "{\"Foreground\":{\"s\":{\"TCP\":{\"443\":{\"HTTPS\":true}}}}}",
            "{\"Foreground\":{\"s\":{\"AllowFunnel\":{\"h:443\":true}}}}",
        };

        for (size_t i = 0; i < sizeof taken / sizeof taken[0]; i++)
            CHECK(shared(taken[i], "h", 443, 3000, false, TS_SERVE_TAKEN) == NULL);
        /* A terminal's Funnel that's off, or at another port, doesn't take it. */
        out = shared("{\"Foreground\":{\"s\":{\"AllowFunnel\":{\"h:443\":false,\"h:8443\":true}}}}", "h",
                     443, 3000, false, TS_SERVE_EDITED);
        free(out);
    }

    /* Malformed, or no name, or port 0. */
    CHECK(shared("{\"TCP\":[]}", "h", 443, 3000, false, TS_SERVE_MALFORMED) == NULL);
    CHECK(shared("[]", "h", 443, 3000, false, TS_SERVE_MALFORMED) == NULL);
    CHECK(shared("null", "", 443, 3000, false, TS_SERVE_INVALID) == NULL);
    CHECK(shared("null", NULL, 443, 3000, false, TS_SERVE_INVALID) == NULL);
    CHECK(shared("null", "h", 0, 3000, false, TS_SERVE_INVALID) == NULL);
    CHECK(shared("null", "h", 443, 0, false, TS_SERVE_INVALID) == NULL);
}

/* What stopping the index-th share before lists, as the page listed it, comes to on after, the
 * configuration read then or since: *out is the configuration without it, malloc'd, when edited,
 * else NULL. */
static ts_serve_edit stop_listed(const char *before, size_t index, const char *after, char **out)
{
    ts_shares s;
    ts_serve_edit got;

    *out = (char *)"unset";
    if (!parse_serve(before, &s) || index >= s.n_shares) {
        CHECK(!"the configuration lists the share to stop");
        ts_shares_clear(&s);
        *out = NULL;
        return TS_SERVE_NOMEM;
    }
    got = ts_serve_stop_share(after, strlen(after), &s.shares[index], out);
    CHECK((*out != NULL) == (got == TS_SERVE_EDITED));
    if (got != TS_SERVE_EDITED)
        *out = NULL; /* freeing it is then safe, whatever the check found */
    ts_shares_clear(&s);
    return got;
}

/* The configuration stop_share makes from before without the share parsed from it, the index-th
 * share it lists; checks the result. */
static char *stopped(const char *before, size_t index, ts_serve_edit want)
{
    char *out;

    CHECK(stop_listed(before, index, before, &out) == want);
    return out;
}

#define CHECK_STOPPED(before, index, want_json)                                                \
    do {                                                                                       \
        char *out_ = stopped((before), (index), TS_SERVE_EDITED);                              \
        CHECK_STR(out_, (want_json));                                                          \
        free(out_);                                                                            \
    } while (0)

/* A configuration that serves web over a TCP handler at 443 and a handler at h:443's root, and
 * the rest of the configuration. */
#define STOP_WEB(tcp, handler, rest)                                                           \
    "{\"TCP\":{\"443\":{" tcp "}},\"Web\":{\"h:443\":{\"Handlers\":{\"/\":{" handler "}}}}" rest "}"
#define STOP_TCP(tcp, rest) "{\"TCP\":{\"22\":{" tcp "}}" rest "}"

static void test_serve_stop(void)
{
    static const char two_paths[] =
        "{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"h:443\":{\"Handlers\":{\"/\":{\"Proxy\":\"a\"},"
        "\"/docs\":{\"Path\":\"/srv\"}}}},\"AllowFunnel\":{\"h:443\":true},\"Future\":1}";
    size_t len;
    char *fixture = read_fixture("serve-config.json", &len);
    ts_shares s;
    ts_share gone;
    char *out;

    /* A path of several: that path alone. */
    CHECK_STOPPED(two_paths, 1,
                  "{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"h:443\":{\"Handlers\":{\"/\":"
                  "{\"Proxy\":\"a\"}}}},\"AllowFunnel\":{\"h:443\":true},\"Future\":1}");
    /* The last path: the name and port, its Funnel and its port's handler, and the maps left
     * empty, as Go leaves them out. */
    CHECK_STOPPED("{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"h:443\":{\"Handlers\":{\"/\":"
                  "{\"Proxy\":\"a\"}}}},\"AllowFunnel\":{\"h:443\":true},\"Future\":1}",
                  0, "{\"Future\":1}");
    CHECK_STOPPED("{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"h:443\":{\"Handlers\":{\"/\":"
                  "{\"Proxy\":\"a\"}}}}}",
                  0, "{}");
    /* The fixture's proxy, at 443, whose folder stays; its Funnel at 8443, whose name and port go,
     * its port's handler and Funnel too; its TCP forward, at 10000. The terminal's share, and the
     * service's configuration, stay. */
    out = stopped(fixture, 0, TS_SERVE_EDITED);
    CHECK(out != NULL && strstr(out, "\"/docs\":{\"Path\":\"/srv/docs\"}") != NULL &&
          strstr(out, "3000") == NULL && strstr(out, "\"Services\"") != NULL &&
          strstr(out, "\"Foreground\"") != NULL);
    free(out);
    CHECK_STOPPED(fixture, 3,
                  "{\"TCP\":{\"10000\":{\"TCPForward\":\"127.0.0.1:5432\"},\"443\":{\"HTTPS\":true}},"
                  "\"Web\":{\"" WS ":443\":{\"Handlers\":{\"/\":{\"Proxy\":\"http://127.0.0.1:3000\"},"
                  "\"/docs\":{\"Path\":\"/srv/docs\"}}}},\"Services\":{\"svc:wiki\":{\"TCP\":{\"443\":"
                  "{\"HTTPS\":true}},\"Web\":{\"wiki.example-tailnet.ts.net:443\":{\"Handlers\":{\"/\":"
                  "{\"Proxy\":\"http://127.0.0.1:4000\"}}}}}},\"Foreground\":{\"6f1d2c3b4a59\":{\"TCP\":"
                  "{\"5000\":{\"HTTPS\":true}},\"Web\":{\"" WS ":5000\":{\"Handlers\":{\"/\":"
                  "{\"Proxy\":\"http://127.0.0.1:5000\"}}}}}}}");
    out = stopped(fixture, 4, TS_SERVE_EDITED);
    CHECK(out != NULL && parse_serve(out, &s) && s.n_shares == 4 && !ts_shares_port_taken(&s, 10000));
    ts_shares_clear(&s);
    free(out);

    /* Another name at the port keeps its handler; a TCP share's Funnel goes for every name at its
     * port, others' staying. */
    CHECK_STOPPED("{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"new:443\":{\"Handlers\":{\"/\":"
                  "{\"Proxy\":\"a\"}}},\"old:443\":{\"Handlers\":{\"/\":{\"Proxy\":\"b\"}}}}}",
                  0,
                  "{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"old:443\":{\"Handlers\":{\"/\":"
                  "{\"Proxy\":\"b\"}}}}}");
    CHECK_STOPPED("{\"TCP\":{\"22\":{\"TCPForward\":\"127.0.0.1:22\"},\"443\":{\"HTTPS\":true}},"
                  "\"AllowFunnel\":{\"a:22\":true,\"b:22\":false,\"a:443\":true}}",
                  0, "{\"TCP\":{\"443\":{\"HTTPS\":true}},\"AllowFunnel\":{\"a:443\":true}}");

    /* A terminal's share is held by its command; the background's at the same name, port and path
     * is stopped, the terminal's staying. */
    CHECK(stopped("{\"Foreground\":{\"s\":{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"h:443\":"
                  "{\"Handlers\":{\"/\":{\"Proxy\":\"a\"}}}}}}}",
                  0, TS_SERVE_HELD) == NULL);
    CHECK_STOPPED("{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"h:443\":{\"Handlers\":{\"/\":"
                  "{\"Proxy\":\"bg\"}}}},\"Foreground\":{\"s\":{\"TCP\":{\"443\":{\"HTTPS\":true}},"
                  "\"Web\":{\"h:443\":{\"Handlers\":{\"/\":{\"Proxy\":\"fg\"}}}}}}}",
                  0,
                  "{\"Foreground\":{\"s\":{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"h:443\":"
                  "{\"Handlers\":{\"/\":{\"Proxy\":\"fg\"}}}}}}}");

    /* A share that's no longer there, as something else stopped it: at another path, name or
     * port, or in a malformed configuration. */
    CHECK(parse_serve(two_paths, &s) && s.n_shares == 2);
    if (s.n_shares == 2) {
        out = (char *)"unset";
        CHECK(ts_serve_stop_share("null", 4, &s.shares[0], &out) == TS_SERVE_GONE && out == NULL);
        CHECK(ts_serve_stop_share(fixture, len, &s.shares[1], &out) == TS_SERVE_GONE && out == NULL);
        gone = s.shares[0];
        gone.port = 8443;
        CHECK(ts_serve_stop_share(two_paths, strlen(two_paths), &gone, &out) == TS_SERVE_GONE);
        gone = s.shares[0];
        gone.kind = TS_SHARE_TCP;
        CHECK(ts_serve_stop_share(two_paths, strlen(two_paths), &gone, &out) == TS_SERVE_GONE);
        CHECK(ts_serve_stop_share("{\"TCP\":[]}", 10, &s.shares[0], &out) == TS_SERVE_MALFORMED &&
              out == NULL);
    }
    ts_shares_clear(&s);
    free(fixture);
}

/* A share another app changed since the page listed it isn't the share listed, and stays: its
 * target, how it serves it, over HTTPS or TLS or not, or whether the internet reaches it,
 * through the background's Funnel or a terminal's. A change elsewhere leaves it the share
 * listed; a terminal's share alone in its place holds it. */
static void test_serve_stop_since(void)
{
    static const char web[] = STOP_WEB("\"HTTPS\":true", "\"Proxy\":\"a\"", "");
    static const char web_funnel[] =
        STOP_WEB("\"HTTPS\":true", "\"Proxy\":\"a\"", ",\"AllowFunnel\":{\"h:443\":true}");
    static const char tcp[] = STOP_TCP("\"TCPForward\":\"127.0.0.1:22\"", "");
    static const struct {
        const char *before, *after;
        ts_serve_edit want;
    } since[] = {
        {web, STOP_WEB("\"HTTPS\":true", "\"Proxy\":\"b\"", ""), TS_SERVE_CHANGED},
        {web, STOP_WEB("\"HTTPS\":true", "\"Text\":\"a\"", ""), TS_SERVE_CHANGED},
        {web, STOP_WEB("\"HTTP\":true", "\"Proxy\":\"a\"", ""), TS_SERVE_CHANGED},
        {web, web_funnel, TS_SERVE_CHANGED},
        {web,
         STOP_WEB("\"HTTPS\":true", "\"Proxy\":\"a\"",
                  ",\"Foreground\":{\"s\":{\"AllowFunnel\":{\"h:443\":true}}}"),
         TS_SERVE_CHANGED},
        {web_funnel, web, TS_SERVE_CHANGED},
        {web,
         STOP_WEB("\"HTTPS\":true", "\"Proxy\":\"b\"",
                  ",\"Foreground\":{\"s\":{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"h:443\":"
                  "{\"Handlers\":{\"/\":{\"Proxy\":\"a\"}}}}}}"),
         TS_SERVE_CHANGED},
        {web,
         "{\"Foreground\":{\"s\":{\"TCP\":{\"443\":{\"HTTPS\":true}},\"Web\":{\"h:443\":"
         "{\"Handlers\":{\"/\":{\"Proxy\":\"a\"}}}}}}}",
         TS_SERVE_HELD},
        {web,
         STOP_WEB("\"HTTPS\":true", "\"Proxy\":\"a\"", ",\"AllowFunnel\":{\"other:443\":true}"),
         TS_SERVE_EDITED},
        {tcp, STOP_TCP("\"TCPForward\":\"127.0.0.1:2222\"", ""), TS_SERVE_CHANGED},
        {tcp, STOP_TCP("\"TCPForward\":\"127.0.0.1:22\",\"TerminateTLS\":\"h\"", ""),
         TS_SERVE_CHANGED},
        {tcp, STOP_TCP("\"TCPForward\":\"127.0.0.1:22\"", ",\"AllowFunnel\":{\"h:22\":true}"),
         TS_SERVE_CHANGED},
        {tcp, STOP_TCP("\"TCPForward\":\"127.0.0.1:22\"", ",\"AllowFunnel\":{\"h:443\":true}"),
         TS_SERVE_EDITED},
    };

    for (size_t i = 0; i < sizeof since / sizeof since[0]; i++) {
        char *out;
        ts_serve_edit got = stop_listed(since[i].before, 0, since[i].after, &out);

        if (got != since[i].want)
            fprintf(stderr, "stopped since, case %zu: %d\n", i, (int)got);
        CHECK(got == since[i].want);
        free(out);
    }
}

static void check_link(const ts_share *share, const char *fallback, const char *want)
{
    char *link = ts_share_link(share, fallback);

    CHECK_STR(link, want);
    free(link);
}

static void test_share_link(void)
{
    ts_share s = {.kind = TS_SHARE_PROXY, .port = 443, .host = (char *)WS, .mount = (char *)"/",
                  .target = (char *)"http://127.0.0.1:3000", .https = true};

    check_link(&s, "unused", "https://" WS);
    s.port = 8443;
    check_link(&s, "unused", "https://" WS ":8443");
    s.mount = (char *)"/docs/";
    check_link(&s, "unused", "https://" WS ":8443/docs/");
    s.mount = (char *)"docs";
    s.port = 443;
    check_link(&s, "unused", "https://" WS "/docs");
    s.mount = (char *)"/";
    s.https = false;
    check_link(&s, "unused", "http://" WS ":443");
    s.port = 80;
    check_link(&s, "unused", "http://" WS);
    s.host = (char *)"fd7a:115c:a1e0::1";
    check_link(&s, "unused", "http://[fd7a:115c:a1e0::1]");
    s.https = true;
    s.port = 8443;
    check_link(&s, "unused", "https://[fd7a:115c:a1e0::1]:8443");

    s.kind = TS_SHARE_TCP;
    s.host = (char *)"";
    s.mount = (char *)"";
    s.port = 5432;
    check_link(&s, WS, WS ":5432");
    check_link(&s, "fd7a:115c:a1e0::1", "[fd7a:115c:a1e0::1]:5432");
    check_link(&s, NULL, ":5432");
    s.host = (char *)"tls.example";
    check_link(&s, WS, "tls.example:5432");

    {
        char *target = ts_serve_local_target(3000);

        CHECK_STR(target, "http://127.0.0.1:3000");
        free(target);
    }
    CHECK(ts_serve_ports[0] == 443 && ts_serve_ports[1] == 8443 && ts_serve_ports[2] == 10000);
    {
        static const char *const bad[] = {"", "  ", "0", "00", "65536", "99999999999999999999", "-1",
                                          "+80", "8 0", "80x", "0x50", "８０", "3000\n"};
        uint16_t port = 7;

        CHECK(ts_serve_parse_port("3000", &port) && port == 3000);
        CHECK(ts_serve_parse_port(" 65535\t", &port) && port == 65535);
        CHECK(ts_serve_parse_port("1", &port) && port == 1);
        CHECK(ts_serve_parse_port("0080", &port) && port == 80);
        port = 7;
        for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
            CHECK(!ts_serve_parse_port(bad[i], &port));
        CHECK(port == 7);
    }
}

/* Whether a device named name, with caps, can share, as tailscaled of version reports it. */
static ts_share_check allowed_as(const char *version, const char *name, const char *const *caps,
                                 size_t n, bool funnel, uint16_t port)
{
    ts_status status;

    memset(&status, 0, sizeof status);
    status.version = (char *)version;
    status.self.dns_name = (char *)name;
    status.self_caps = (char **)caps;
    status.n_self_caps = n;
    return ts_share_allowed(&status, funnel, port);
}

static ts_share_check allowed(const char *const *caps, size_t n, bool funnel, uint16_t port)
{
    return allowed_as("1.104.7-t1234", WS, caps, n, funnel, port);
}

static void check_funnel_ports(const char *cap, const char *want)
{
    char *const caps[] = {(char *)"https", (char *)cap};
    char *got = ts_funnel_ports(caps, 2);

    if (want == NULL)
        CHECK(got == NULL);
    else
        CHECK_STR(got, want);
    free(got);
}

static void test_share_allowed(void)
{
    static const char *const all[] = {"funnel", "https://tailscale.com/cap/file-sharing", "https",
                                      "https://tailscale.com/cap/funnel-ports?ports=443,8443,10000"};
    static const char *const no_https[] = {"funnel", "https://tailscale.com/cap/funnel-ports?ports=443"};
    static const char *const no_funnel[] = {"https", "https://tailscale.com/cap/funnel-ports?ports=443"};
    static const char *const no_ports[] = {"https", "funnel"};
    static const char *const ranges[] = {"https", "funnel",
                                         "https://tailscale.com/cap/funnel-ports?ports=443,1000-2000,,9000-8000,x-y,0443"};

    CHECK(allowed_as("1.104.7", "", all, 4, false, 443) == TS_SHARE_NO_NAME);
    CHECK(allowed_as("1.104.7", NULL, all, 4, true, 443) == TS_SHARE_NO_NAME);
    CHECK(allowed(all, 4, false, 443) == TS_SHARE_ALLOWED);
    CHECK(allowed(all, 4, false, 12345) == TS_SHARE_ALLOWED);
    for (size_t i = 0; i < TS_SERVE_N_PORTS; i++)
        CHECK(allowed(all, 4, true, ts_serve_ports[i]) == TS_SHARE_ALLOWED);
    CHECK(allowed(all, 4, true, 8080) == TS_SHARE_FUNNEL_PORT);
    CHECK(allowed(no_https, 2, false, 443) == TS_SHARE_NO_HTTPS);
    CHECK(allowed(no_https, 2, true, 443) == TS_SHARE_NO_HTTPS);
    CHECK(allowed(no_funnel, 2, false, 443) == TS_SHARE_ALLOWED);
    CHECK(allowed(no_funnel, 2, true, 443) == TS_SHARE_NO_FUNNEL);
    CHECK(allowed(no_ports, 2, true, 443) == TS_SHARE_FUNNEL_PORT);
    CHECK(allowed(NULL, 0, false, 443) == TS_SHARE_NO_HTTPS);
    /* A single port as decimal writes it, a range by its numbers, a reversed one never. */
    CHECK(allowed(ranges, 3, true, 443) == TS_SHARE_ALLOWED);
    CHECK(allowed(ranges, 3, true, 1000) == TS_SHARE_ALLOWED);
    CHECK(allowed(ranges, 3, true, 2000) == TS_SHARE_ALLOWED);
    CHECK(allowed(ranges, 3, true, 2001) == TS_SHARE_FUNNEL_PORT);
    CHECK(allowed(ranges, 3, true, 8500) == TS_SHARE_FUNNEL_PORT);
    CHECK(allowed(ranges, 3, true, 8443) == TS_SHARE_FUNNEL_PORT);

    /* Before 1.48, tailscaled had no name for "https", and its command went by the tailnet's
     * warnings: HTTPS certificates are on unless it warns they're off, and Funnel needs its
     * attribute without the warning that it isn't turned on. A version that can't be read is
     * taken for a new one. */
    {
#define CAP "https://tailscale.com/cap/"
        static const char *const quiet[] = {"funnel", CAP "funnel-ports?ports=443"};
        static const char *const warned_https[] = {"funnel", CAP "warn-funnel-no-https",
                                                   CAP "funnel-ports?ports=443"};
        static const char *const warned_invite[] = {"funnel", CAP "warn-funnel-no-invite",
                                                    CAP "funnel-ports?ports=443"};
        static const char *const both[] = {"https", CAP "warn-funnel-no-https"};
#undef CAP

        CHECK(allowed_as("1.46.1", WS, quiet, 2, false, 443) == TS_SHARE_ALLOWED);
        CHECK(allowed_as("1.46.1", WS, quiet, 2, true, 443) == TS_SHARE_ALLOWED);
        CHECK(allowed_as("1.46.1", WS, quiet, 2, true, 8443) == TS_SHARE_FUNNEL_PORT);
        CHECK(allowed_as("1.34.0", WS, warned_https, 3, false, 443) == TS_SHARE_NO_HTTPS);
        CHECK(allowed_as("1.46.1", WS, warned_invite, 3, false, 443) == TS_SHARE_ALLOWED);
        CHECK(allowed_as("1.46.1", WS, warned_invite, 3, true, 443) == TS_SHARE_NO_FUNNEL);
        CHECK(allowed_as("1.46.1", WS, both, 2, false, 443) == TS_SHARE_NO_HTTPS);
        CHECK(allowed_as("1.46.1", WS, warned_https + 2, 1, true, 443) == TS_SHARE_NO_FUNNEL);
        /* From 1.48 on, as without a version that can be read: the "https" capability. */
        CHECK(allowed_as("1.48.0", WS, quiet, 2, false, 443) == TS_SHARE_NO_HTTPS);
        CHECK(allowed_as("", WS, quiet, 2, false, 443) == TS_SHARE_NO_HTTPS);
        CHECK(allowed_as(NULL, WS, quiet, 2, false, 443) == TS_SHARE_NO_HTTPS);
        CHECK(allowed_as("unknown", WS, quiet, 2, false, 443) == TS_SHARE_NO_HTTPS);
        CHECK(allowed_as("2.0.0", WS, all, 4, true, 443) == TS_SHARE_ALLOWED);
    }

    /* The ports, as tailscaled reads them from the first such capability. */
    check_funnel_ports("https://tailscale.com/cap/funnel-ports?ports=443,8443,10000", "443,8443,10000");
    check_funnel_ports("https://tailscale.com/cap/funnel-ports?ports=%34%34%33+", "443 ");
    check_funnel_ports("https://tailscale.com/cap/funnel-ports?a=1&ports=443&ports=8443", "443");
    check_funnel_ports("https://tailscale.com/cap/funnel-ports?a;b=1&ports=443", "443");
    check_funnel_ports("https://tailscale.com/cap/funnel-ports?ports=4;3&ports=8443", "8443");
    check_funnel_ports("https://tailscale.com/cap/funnel-ports?ports=%zz&ports=443", "443");
    check_funnel_ports("https://tailscale.com/cap/funnel-ports?&&ports=443", "443");
    check_funnel_ports("https://tailscale.com/cap/funnel-ports?ports&ports=443", NULL);
    check_funnel_ports("https://tailscale.com/cap/funnel-ports?ports=&ports=443", NULL);
    check_funnel_ports("https://tailscale.com/cap/funnel-ports?ports=443#x", NULL);
    check_funnel_ports("https://tailscale.com/cap/funnel-ports/?ports=443", NULL);
    check_funnel_ports("https://tailscale.com/cap/funnel-portsx?ports=443", NULL);
    check_funnel_ports("https://tailscale.com/cap/funnel-ports", NULL);
    check_funnel_ports("https://tailscale.com/cap/funnel-ports?ports=4\t43", NULL);
    check_funnel_ports("https://tailscale.com/cap/funnel-ports?x=1", NULL);
    check_funnel_ports("HTTPS://TAILSCALE.COM/cap/funnel-ports?ports=443", NULL);
    {
        /* The first such capability alone, though a later one would do. */
        char *const caps[] = {(char *)"https://tailscale.com/cap/funnel-ports?ports=",
                              (char *)"https://tailscale.com/cap/funnel-ports?ports=443"};
        char *got = ts_funnel_ports(caps, 2);

        CHECK(got == NULL);
        free(got);
    }
}

static bool parse_status_text(const char *json, ts_status *s)
{
    return ts_status_parse(json, strlen(json), s);
}

/* This device's capabilities, from its CapMap and its Capabilities, as tailscaled lists both. */
static void test_status_caps(void)
{
    ts_status s;
    bool found_https = false, found_ports = false;

    load_status(&s);
    CHECK(s.n_self_caps == 4);
    for (size_t i = 0; i < s.n_self_caps; i++) {
        found_https = found_https || strcmp(s.self_caps[i], "https") == 0;
        found_ports = found_ports ||
                      strcmp(s.self_caps[i], "https://tailscale.com/cap/funnel-ports?ports=443,8443,10000") == 0;
    }
    CHECK(found_https && found_ports);
    CHECK(ts_share_allowed(&s, true, 8443) == TS_SHARE_ALLOWED);
    ts_status_clear(&s);
    CHECK(s.self_caps == NULL && s.n_self_caps == 0);

    /* As tailscaled 1.104 lists them: the CapMap's names, then a marker and them again. */
    CHECK(parse_status_text("{\"Self\":{\"ID\":\"n1\",\"CapMap\":{\"funnel\":null,\"https\":[{\"a\":1}]},"
                            "\"Capabilities\":[\"HTTPS://TAILSCALE.COM/s/DEPRECATED-NODE-CAPS\",\"funnel\","
                            "\"https\",7,\"a\\u0000\"]}}",
                            &s));
    CHECK(s.n_self_caps == 5);
    if (s.n_self_caps == 5) {
        CHECK_STR(s.self_caps[0], "funnel");
        CHECK_STR(s.self_caps[1], "https");
        CHECK_STR(s.self_caps[2], "HTTPS://TAILSCALE.COM/s/DEPRECATED-NODE-CAPS");
    }
    ts_status_clear(&s);
    /* Before CapMap, the Capabilities alone; with neither, or a CapMap that isn't an object, none;
     * a name with U+0000 is left out. */
    CHECK(parse_status_text("{\"Self\":{\"ID\":\"n1\",\"Capabilities\":[\"https\"]}}", &s));
    CHECK(s.n_self_caps == 1 && strcmp(s.self_caps[0], "https") == 0);
    ts_status_clear(&s);
    CHECK(parse_status_text("{\"Self\":{\"ID\":\"n1\",\"CapMap\":[\"https\"]}}", &s));
    CHECK(s.n_self_caps == 0 && s.self_caps == NULL);
    ts_status_clear(&s);
    CHECK(parse_status_text("{\"Self\":{\"ID\":\"n1\",\"CapMap\":{\"a\\u0000\":null,\"funnel\":null}}}",
                            &s));
    CHECK(s.n_self_caps == 1 && strcmp(s.self_caps[0], "funnel") == 0);
    ts_status_clear(&s);
    /* An escaped backslash before "u0000" is text; one before U+0000 doesn't hide it. */
    CHECK(parse_status_text("{\"Self\":{\"ID\":\"n1\",\"Capabilities\":"
                            "[\"\\\\u0000\",\"\\\\\\u0000\"]}}",
                            &s));
    CHECK(s.n_self_caps == 1 && strcmp(s.self_caps[0], "\\u0000") == 0);
    ts_status_clear(&s);
    /* Whether this device has a capability: one of its CapMap's names, or Capabilities' strings. */
    {
        const char *json = "{\"BackendState\":\"Running\",\"Self\":{\"ID\":\"n1\","
                           "\"CapMap\":{\"drive:share\":null,\"https\":null},"
                           "\"Capabilities\":[\"funnel\"]}}";
        ts_status st;

        CHECK(ts_status_parse(json, strlen(json), &st));
        CHECK(ts_status_self_has_cap(&st, "drive:share") && ts_status_self_has_cap(&st, "https") &&
              ts_status_self_has_cap(&st, "funnel"));
        CHECK(!ts_status_self_has_cap(&st, "drive:access") &&
              !ts_status_self_has_cap(&st, "drive") && !ts_status_self_has_cap(&st, ""));
        ts_status_clear(&st);
        CHECK(!ts_status_self_has_cap(&st, "drive:share"));
    }
}

/* Which devices run Tailscale SSH, as the status lists their host keys: the fixture's Linux
 * servers, offline too, but not the laptop, the phone, the PC, this device or Mullvad's; and the
 * key's variants, any key at all counting, as tailcfg's TailscaleSSHEnabled has it. And whether
 * the tailnet has MagicDNS on. */
static void test_ssh_status(void)
{
    static const struct {
        const char *keys; /* sshHostKeys, as written, or NULL for none */
        bool runs;
    } cases[] = {
        {NULL, false},
        {"null", false},
        {"[]", false},
        {"\"ssh-ed25519 AAAA\"", false},
        {"{\"k\":\"ssh-ed25519 AAAA\"}", false},
        {"true", false},
        {"[\"ssh-ed25519 AAAA\"]", true},
        {"[\"ecdsa-sha2-nistp256 AAAA\",\"ssh-ed25519 AAAA\"]", true},
        {"[\"\"]", true},
    };
    static const struct {
        const char *json;
        bool magic_dns;
    } tailnets[] = {
        {"{\"CurrentTailnet\":{\"MagicDNSEnabled\":true}}", true},
        {"{\"CurrentTailnet\":{\"MagicDNSEnabled\":false}}", false},
        {"{\"CurrentTailnet\":{\"MagicDNSEnabled\":\"true\"}}", false},
        {"{\"CurrentTailnet\":null}", false},
        {"{\"MagicDNSEnabled\":true}", false},
        {"{}", false},
    };
    ts_status s;

    load_status(&s);
    CHECK(peer(&s, "nExit3CNTRL")->runs_ssh);
    CHECK(peer(&s, "nBackup4CNTRL")->runs_ssh && !peer(&s, "nBackup4CNTRL")->online);
    CHECK(peer(&s, "nRouter5CNTRL")->runs_ssh);
    CHECK(!peer(&s, "nLaptop2CNTRL")->runs_ssh);
    CHECK(!peer(&s, "nPhone6CNTRL")->runs_ssh);
    CHECK(!peer(&s, "nCafe7CNTRL")->runs_ssh);
    CHECK(!s.self.runs_ssh);
    CHECK(s.n_mullvad > 0);
    for (size_t i = 0; i < s.n_mullvad; i++)
        CHECK(!s.mullvad[i].runs_ssh);
    ts_status_clear(&s);

    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char json[256];

        if (cases[i].keys != NULL)
            snprintf(json, sizeof json, "{\"Peer\":{\"k\":{\"ID\":\"n1\",\"sshHostKeys\":%s}}}",
                     cases[i].keys);
        else
            snprintf(json, sizeof json, "{\"Peer\":{\"k\":{\"ID\":\"n1\"}}}");
        CHECK(ts_status_parse(json, strlen(json), &s) && s.n_peers == 1);
        if (s.n_peers == 1 && s.peers[0].runs_ssh != cases[i].runs)
            fprintf(stderr, "sshHostKeys %s: runs_ssh %d\n", cases[i].keys, s.peers[0].runs_ssh);
        CHECK(s.n_peers == 1 && s.peers[0].runs_ssh == cases[i].runs);
        ts_status_clear(&s);
    }
    /* Its JSON name exactly, as tailscaled writes it: not Go's field name. */
    {
        const char *json = "{\"Peer\":{\"k\":{\"ID\":\"n1\",\"SSH_HostKeys\":[\"ssh-ed25519 A\"]}}}";

        CHECK(ts_status_parse(json, strlen(json), &s) && s.n_peers == 1 && !s.peers[0].runs_ssh);
        ts_status_clear(&s);
    }

    for (size_t i = 0; i < sizeof tailnets / sizeof tailnets[0]; i++) {
        CHECK(ts_status_parse(tailnets[i].json, strlen(tailnets[i].json), &s));
        CHECK(s.magic_dns == tailnets[i].magic_dns);
        ts_status_clear(&s);
    }
}

/* Where ssh goes: a device's MagicDNS name while this device can look it up, else its first
 * Tailscale IPv4 address, else its first IPv6 one; a name or an address that could be taken for
 * one of ssh's options, or make a command, passed over; and nowhere for a device without Tailscale
 * SSH. */
static void test_ssh_host(void)
{
    static const struct {
        const char *dns_name;
        bool used; /* else the address */
    } names[] = {
        {"server.example-tailnet.ts.net", true},
        {"Server-2.Example.ts.net", true},
        {"localhost", true},
        {"", false},
        {"-oProxyCommand=reboot", false},
        {"-server.ts.net", false},
        {".server.ts.net", false},
        {"a server.ts.net", false},
        {"server$(reboot).ts.net", false},
        {"server;reboot", false},
        {"server_1.ts.net", false},
        {"caf\xc3\xa9.ts.net", false},
        {"server.ts.net\n", false},
    };
    char *both[] = {"fd7a:115c:a1e0::9", "100.100.9.9"};
    char *six[] = {"fd7a:115c:a1e0::9", "fd7a:115c:a1e0::10"};
    char *bad[] = {"-1.2.3.4", "100.100.9.9;reboot", "fe80::1%eth0", "not an address", ""};
    char *mixed[] = {"100.100.9.9 ", "fd7a:115c:a1e0::9", "100.100.9.10"};
    char name[300];
    ts_status s;
    ts_prefs prefs;
    ts_peer p;

    load_status(&s);
    memset(&prefs, 0, sizeof prefs);
    prefs.corp_dns = true;
    CHECK_STR(ts_ssh_host(&s, &prefs, peer(&s, "nExit3CNTRL")), "exit-amsterdam.example-tailnet.ts.net");
    CHECK_STR(ts_ssh_host(&s, &prefs, peer(&s, "nRouter5CNTRL")), "home-router.example-tailnet.ts.net");
    /* Offline, as it may come online. */
    CHECK_STR(ts_ssh_host(&s, &prefs, peer(&s, "nBackup4CNTRL")), "backup-exit.example-tailnet.ts.net");
    CHECK(ts_ssh_host(&s, &prefs, peer(&s, "nLaptop2CNTRL")) == NULL);
    CHECK(ts_ssh_host(&s, &prefs, peer(&s, "nCafe7CNTRL")) == NULL);
    CHECK(ts_ssh_host(&s, &prefs, &s.self) == NULL);
    /* Without Tailscale DNS, or MagicDNS, the name doesn't resolve: the first IPv4 address. */
    prefs.corp_dns = false;
    CHECK_STR(ts_ssh_host(&s, &prefs, peer(&s, "nRouter5CNTRL")), "100.100.5.5");
    prefs.corp_dns = true;
    s.magic_dns = false;
    CHECK_STR(ts_ssh_host(&s, &prefs, peer(&s, "nExit3CNTRL")), "100.100.3.3");
    s.magic_dns = true;

    memset(&p, 0, sizeof p);
    p.runs_ssh = true;
    p.ips = both;
    p.n_ips = 2;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        const char *host;

        p.dns_name = (char *)names[i].dns_name;
        host = ts_ssh_host(&s, &prefs, &p);
        CHECK_STR(host, names[i].used ? names[i].dns_name : "100.100.9.9");
    }
    /* The longest DNS name, and one longer. */
    memset(name, 'a', sizeof name);
    for (size_t i = 63; i < 253; i += 64)
        name[i] = '.';
    name[253] = '\0';
    p.dns_name = name;
    CHECK(ts_ssh_host(&s, &prefs, &p) == name);
    name[253] = 'a';
    name[254] = '\0';
    CHECK_STR(ts_ssh_host(&s, &prefs, &p), "100.100.9.9");
    /* IPv4 first, though listed after; else IPv6; an address that isn't one passed over. */
    p.dns_name = "";
    p.ips = six;
    CHECK_STR(ts_ssh_host(&s, &prefs, &p), "fd7a:115c:a1e0::9");
    p.ips = mixed;
    p.n_ips = 3;
    CHECK_STR(ts_ssh_host(&s, &prefs, &p), "100.100.9.10");
    p.ips = bad;
    p.n_ips = 5;
    CHECK(ts_ssh_host(&s, &prefs, &p) == NULL);
    p.n_ips = 0;
    CHECK(ts_ssh_host(&s, &prefs, &p) == NULL);
    /* Without Tailscale SSH, nowhere, whatever its name. */
    p.dns_name = "server.example-tailnet.ts.net";
    p.ips = both;
    p.n_ips = 2;
    p.runs_ssh = false;
    CHECK(ts_ssh_host(&s, &prefs, &p) == NULL);
    ts_status_clear(&s);
}

/* The user names ssh takes from its command line, as OpenSSH 10.6 checks them, which every OpenSSH
 * takes, and why the others won't do: a winbind user such as CORP\alex among them, which 10.1 to
 * 10.5 take, but 10.6 refuses. */
static void test_ssh_user(void)
{
    static const char *const good[] = {
        "alex", "a", "root", "a.b-c_d", "alex@corp.example", "Alex Example", "jos\xc3\xa9", "100",
        "a-", "a--b", "DOMAIN+user", "%u", "a,b", "a=b", "a[1]", "a#b", "~alex", "a/b", "a:b",
    };
    static const struct {
        const char *user;
        const char *why;
    } bad[] = {
        {"", "Type the user name to log in as."},
        {"-alex", "A user name can't start with a hyphen."},
        {"-oProxyCommand=reboot", "A user name can't start with a hyphen."},
        {"a -b", "A user name can't have a hyphen after a space."},
        {"a\tb", "A user name can't hold control characters."},
        {"a\nb", "A user name can't hold control characters."},
        {"a\x1b", "A user name can't hold control characters."},
        {"a\x7f", "A user name can't hold control characters."},
        {"CORP\\alex", "A user name can't hold any of ' \" ` $ \\ ; & | < > ( ) { }."},
        {"$alex", "A user name can't hold any of ' \" ` $ \\ ; & | < > ( ) { }."},
    };
    static const char forbidden[] = "'\"`$\\;&|<>(){}";
    char user[TS_SSH_USER_MAX + 2];

    for (size_t i = 0; i < sizeof good / sizeof good[0]; i++) {
        if (ts_ssh_user_problem(good[i]) != NULL)
            fprintf(stderr, "user %s refused\n", good[i]);
        CHECK(ts_ssh_user_problem(good[i]) == NULL);
    }
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
        CHECK_STR(ts_ssh_user_problem(bad[i].user), bad[i].why);
    for (size_t i = 0; forbidden[i] != '\0'; i++) {
        char text[] = {'a', forbidden[i], 'b', '\0'};
        char end[] = {'a', forbidden[i], '\0'};

        CHECK(ts_ssh_user_problem(end) != NULL);
        CHECK_STR(ts_ssh_user_problem(text),
                  "A user name can't hold any of ' \" ` $ \\ ; & | < > ( ) { }.");
    }
    memset(user, 'a', TS_SSH_USER_MAX);
    user[TS_SSH_USER_MAX] = '\0';
    CHECK(ts_ssh_user_problem(user) == NULL);
    user[TS_SSH_USER_MAX] = 'a';
    user[TS_SSH_USER_MAX + 1] = '\0';
    CHECK_STR(ts_ssh_user_problem(user), "That user name is too long.");
}

/* What finds_programs finds: the programs it lists, in /opt/bin, counting the lookups. */
typedef struct {
    const char *const *present;
    unsigned lookups;
} found_programs;

static char *find_listed(const char *program, void *data)
{
    found_programs *found = data;
    char path[64];

    found->lookups++;
    for (const char *const *p = found->present; *p != NULL; p++) {
        if (strcmp(*p, program) == 0) {
            snprintf(path, sizeof path, "/opt/bin/%s", program);
            return strdup(path);
        }
    }
    return NULL;
}

/* argv, which it frees, is want, NULL-terminated. */
static void check_argv(char **argv, const char *const *want)
{
    size_t i = 0;

    CHECK(argv != NULL);
    if (argv == NULL)
        return;
    for (; want[i] != NULL; i++) {
        CHECK(argv[i] != NULL);
        if (argv[i] == NULL)
            break;
        CHECK_STR(argv[i], want[i]);
    }
    CHECK(argv[i] == NULL);
    ts_ssh_command_free(argv);
}

/*
 * The terminals, in the order looked for, whether each ends a startup notification, and the
 * command line each is given: the terminal, its exec argument, then ssh, -l and the user, -- and
 * the host, each an argument of its own, whatever it holds, never one to be split; refused where
 * ssh or the terminal could take an argument for an option. And the message that says none was
 * found.
 */
static void test_ssh_command(void)
{
    static const ts_terminal want[] = {
        {"xdg-terminal-exec", "xdg-terminal-exec", NULL, true},
        {"kgx", "GNOME Console", "--", true},
        {"ptyxis", "Ptyxis", "--", true},
        {"gnome-terminal", "GNOME Terminal", "--", true},
        {"mate-terminal", "MATE Terminal", "-x", true},
        {"xfce4-terminal", "Xfce Terminal", "-x", true},
        {"konsole", "Konsole", "-e", true},
        {"xterm", "xterm", "-e", false},
    };
    static const char *const konsole_xterm[] = {"xterm", "konsole", NULL};
    static const char *const all_but_xdg[] = {"xterm", "konsole", "gnome-terminal", "kgx", NULL};
    static const char *const with_xdg[] = {"xterm", "xdg-terminal-exec", "gnome-terminal", NULL};
    static const char *const none[] = {NULL};
    const char *host = "home-router.example-tailnet.ts.net";
    const ts_terminal *xterm = NULL;
    found_programs found;
    char *path, *missing;

    CHECK(ts_n_terminals == sizeof want / sizeof want[0]);
    for (size_t i = 0; i < ts_n_terminals && i < sizeof want / sizeof want[0]; i++) {
        const ts_terminal *t = &ts_terminals[i];
        char terminal_path[64];
        const char *args[8];
        size_t n = 0;

        CHECK_STR(t->program, want[i].program);
        CHECK_STR(t->name, want[i].name);
        CHECK(t->exec == NULL ? want[i].exec == NULL
                              : want[i].exec != NULL && strcmp(t->exec, want[i].exec) == 0);
        CHECK(t->startup_notify == want[i].startup_notify);
        snprintf(terminal_path, sizeof terminal_path, "/usr/bin/%s", t->program);
        args[n++] = terminal_path;
        if (want[i].exec != NULL)
            args[n++] = want[i].exec;
        args[n++] = "/usr/bin/ssh";
        args[n++] = "-l";
        args[n++] = "alex";
        args[n++] = "--";
        args[n++] = host;
        args[n] = NULL;
        check_argv(ts_ssh_command(t, terminal_path, "/usr/bin/ssh", "alex", host), args);
        if (strcmp(t->program, "xterm") == 0)
            xterm = t;
    }
    CHECK(xterm != NULL);
    if (xterm == NULL)
        return;

    /* A user with a space, an address, each one argument, whatever they hold. */
    check_argv(ts_ssh_command(xterm, "/usr/bin/xterm", "/usr/local/bin/ssh", "Alex Example",
                              "fd7a:115c:a1e0::5"),
               (const char *const[]){"/usr/bin/xterm", "-e", "/usr/local/bin/ssh", "-l",
                                     "Alex Example", "--", "fd7a:115c:a1e0::5", NULL});
    check_argv(ts_ssh_command(xterm, "/opt/my terminals/xterm", "/usr/bin/ssh", "a#b", "100.100.5.5"),
               (const char *const[]){"/opt/my terminals/xterm", "-e", "/usr/bin/ssh", "-l", "a#b",
                                     "--", "100.100.5.5", NULL});
    CHECK(ts_ssh_command(xterm, "/usr/bin/xterm", "/usr/bin/ssh", "CORP\\alex", host) == NULL);
    CHECK(ts_ssh_command(xterm, "/usr/bin/xterm", "/usr/bin/ssh", "$alex", host) == NULL);
    /* Refused: paths that aren't absolute, which a terminal could take for an option; a user or a
     * host ssh could take for one, or that could make a command; an empty one. */
    CHECK(ts_ssh_command(xterm, "xterm", "/usr/bin/ssh", "alex", host) == NULL);
    CHECK(ts_ssh_command(xterm, "-e", "/usr/bin/ssh", "alex", host) == NULL);
    CHECK(ts_ssh_command(xterm, "/usr/bin/xterm", "ssh", "alex", host) == NULL);
    CHECK(ts_ssh_command(xterm, "/usr/bin/xterm", "/usr/bin/ssh", "-oProxyCommand=reboot", host) ==
          NULL);
    CHECK(ts_ssh_command(xterm, "/usr/bin/xterm", "/usr/bin/ssh", "a;reboot", host) == NULL);
    CHECK(ts_ssh_command(xterm, "/usr/bin/xterm", "/usr/bin/ssh", "", host) == NULL);
    CHECK(ts_ssh_command(xterm, "/usr/bin/xterm", "/usr/bin/ssh", "alex", "-oProxyCommand=reboot") ==
          NULL);
    CHECK(ts_ssh_command(xterm, "/usr/bin/xterm", "/usr/bin/ssh", "alex", "a$(reboot)") == NULL);
    CHECK(ts_ssh_command(xterm, "/usr/bin/xterm", "/usr/bin/ssh", "alex", "") == NULL);

    /* The first of the list found, xdg-terminal-exec where it's there, looking no further. */
    found = (found_programs){konsole_xterm, 0};
    CHECK(ts_terminal_find(find_listed, &found, &path) == &ts_terminals[6]);
    CHECK_STR(path, "/opt/bin/konsole");
    CHECK(found.lookups == 7);
    free(path);
    found = (found_programs){all_but_xdg, 0};
    CHECK(ts_terminal_find(find_listed, &found, &path) == &ts_terminals[1]);
    CHECK_STR(path, "/opt/bin/kgx");
    free(path);
    found = (found_programs){with_xdg, 0};
    CHECK(ts_terminal_find(find_listed, &found, &path) == &ts_terminals[0]);
    CHECK_STR(path, "/opt/bin/xdg-terminal-exec");
    CHECK(found.lookups == 1);
    free(path);
    found = (found_programs){none, 0};
    path = (char *)"unset";
    CHECK(ts_terminal_find(find_listed, &found, &path) == NULL && path == NULL);
    CHECK(found.lookups == ts_n_terminals);

    missing = ts_terminals_missing();
    CHECK_STR(missing, "No terminal found: install xdg-terminal-exec, or one of GNOME Console, "
                       "Ptyxis, GNOME Terminal, MATE Terminal, Xfce Terminal, Konsole or xterm.");
    free(missing);
    ts_ssh_command_free(NULL);
}

/* The command a Flatpak's Copy Command copies, as a shell reads it: the arguments ts_ssh_command
 * gives ssh, each quoted where a shell would read it otherwise, and nothing for what it refuses. */
static void test_ssh_command_text(void)
{
    static const struct {
        const char *user, *host, *text;
    } texts[] = {
        {"alex", "laptop.example-tailnet.ts.net", "ssh -l alex -- laptop.example-tailnet.ts.net"},
        {"alex", "100.100.5.5", "ssh -l alex -- 100.100.5.5"},
        {"alex", "fd7a:115c:a1e0::5", "ssh -l alex -- fd7a:115c:a1e0::5"},
        {"alex@corp.example", "laptop", "ssh -l alex@corp.example -- laptop"},
        {"DOMAIN+user", "laptop", "ssh -l DOMAIN+user -- laptop"},
        {"a.b-c_d", "laptop", "ssh -l a.b-c_d -- laptop"},
        {"%u", "laptop", "ssh -l %u -- laptop"},
        {"a:b,c/d", "laptop", "ssh -l a:b,c/d -- laptop"},
        /* What a shell would split, expand or take for a comment, and bytes past ASCII. */
        {"Alex Example", "laptop", "ssh -l 'Alex Example' -- laptop"},
        {"~alex", "laptop", "ssh -l '~alex' -- laptop"},
        {"a*", "laptop", "ssh -l 'a*' -- laptop"},
        {"a?", "laptop", "ssh -l 'a?' -- laptop"},
        {"a[1]", "laptop", "ssh -l 'a[1]' -- laptop"},
        {"#alex", "laptop", "ssh -l '#alex' -- laptop"},
        {"a!b", "laptop", "ssh -l 'a!b' -- laptop"},
        {"=alex", "laptop", "ssh -l '=alex' -- laptop"},
        {"a^b", "laptop", "ssh -l 'a^b' -- laptop"},
        {"jos\xc3\xa9", "laptop", "ssh -l 'jos\xc3\xa9' -- laptop"},
    };
    char *text;

    for (size_t i = 0; i < sizeof texts / sizeof texts[0]; i++) {
        text = ts_ssh_command_text(texts[i].user, texts[i].host);
        CHECK_STR(text, texts[i].text);
        free(text);
    }
    /* Refused as ts_ssh_command refuses them: a user or a host ssh could take for an option, or
     * that could make a command, or with a quote, which quoting couldn't hold; an empty one. */
    CHECK(ts_ssh_command_text("-oProxyCommand=reboot", "laptop") == NULL);
    CHECK(ts_ssh_command_text("a'b", "laptop") == NULL);
    CHECK(ts_ssh_command_text("a;reboot", "laptop") == NULL);
    CHECK(ts_ssh_command_text("", "laptop") == NULL);
    CHECK(ts_ssh_command_text("alex", "-oProxyCommand=reboot") == NULL);
    CHECK(ts_ssh_command_text("alex", "a$(reboot)") == NULL);
    CHECK(ts_ssh_command_text("alex", "a b") == NULL);
    CHECK(ts_ssh_command_text("alex", "") == NULL);
}

/* The request that sends a change only while what it changes has the ETag given, and the ETag of
 * an answer. */
static void test_http_etag(void)
{
    size_t len = 0;
    char *req;
    ts_http_head head;
    ts_http_response resp;
    char raw[256];

    req = ts_http_build_conditional_request("POST", "/localapi/v0/serve-config", "0a1b", "{}", 2, &len);
    CHECK_STR(req, "POST /localapi/v0/serve-config HTTP/1.1\r\n"
                   "Host: local-tailscaled.sock\r\n"
                   "User-Agent: tailspin\r\n"
                   "Connection: close\r\n"
                   "If-Match: 0a1b\r\n"
                   "Content-Type: application/json\r\n"
                   "Content-Length: 2\r\n"
                   "\r\n"
                   "{}");
    CHECK(req != NULL && len == strlen(req));
    free(req);
    req = ts_http_build_conditional_request("GET", "/a", NULL, NULL, 0, &len);
    CHECK(req != NULL && strstr(req, "If-Match") == NULL);
    free(req);
    CHECK(ts_http_build_conditional_request("POST", "/a", "", "{}", 2, &len) == NULL);
    CHECK(ts_http_build_conditional_request("POST", "/a", "a b", "{}", 2, &len) == NULL);
    CHECK(ts_http_build_conditional_request("POST", "/a", "a\r\nX: y", "{}", 2, &len) == NULL);
    CHECK(ts_http_build_conditional_request("POST", "/a", "caf\xc3\xa9", "{}", 2, &len) == NULL);
    CHECK(ts_http_build_conditional_request("POST", "/a", "a\x7f", "{}", 2, &len) == NULL);

    /* As tailscaled writes it, "Etag"; any case, without the spaces around it, the last of
     * several; none without one. */
    snprintf(raw, sizeof raw, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nEtag: 74234e\r\n"
                              "Content-Length: 4\r\n\r\nnull");
    CHECK(ts_http_parse_head(raw, strlen(raw), &head) == TS_HTTP_OK);
    CHECK(head.etag_len == 6 && memcmp(raw + head.etag_off, "74234e", 6) == 0);
    CHECK(ts_http_parse_response(raw, strlen(raw), &resp) == TS_HTTP_OK);
    CHECK(resp.etag_len == 6 && memcmp(raw + resp.etag_off, "74234e", 6) == 0 && resp.body_len == 4);
    snprintf(raw, sizeof raw, "HTTP/1.1 200 OK\r\nETAG:  \"W/x\" \r\neTaG: \"y\"\t\r\n"
                              "Transfer-Encoding: chunked\r\n\r\n2\r\n{}\r\n0\r\n\r\n");
    CHECK(ts_http_parse_response(raw, strlen(raw), &resp) == TS_HTTP_OK);
    CHECK(resp.etag_len == 3 && memcmp(raw + resp.etag_off, "\"y\"", 3) == 0);
    CHECK(resp.body_len == 2 && memcmp(raw + resp.body_off, "{}", 2) == 0);
    snprintf(raw, sizeof raw, "HTTP/1.1 412 Precondition Failed\r\nContent-Length: 14\r\n\r\n"
                              "etag mismatch\n");
    CHECK(ts_http_parse_response(raw, strlen(raw), &resp) == TS_HTTP_OK);
    CHECK(resp.status == 412 && resp.etag_len == 0);
}

/* ---- Taildrive ---- */

static bool parse_drive(const char *json, ts_drive_shares *out)
{
    return ts_drive_shares_parse(json, strlen(json), out);
}

static void test_drive_shares(void)
{
    ts_drive_shares d;

    /* None, as tailscaled encodes the nil slice of none, or an empty one. */
    CHECK(parse_drive("null\n", &d) && d.n_shares == 0 && d.shares == NULL);
    ts_drive_shares_clear(&d);
    CHECK(parse_drive("[]", &d) && d.n_shares == 0);
    ts_drive_shares_clear(&d);
    /* As tailscaled lists them, by name: a share made as root, one of the user's, and one made
     * where tailscaled shares as no user, which leaves "who" out, with bookmarkData, as the Mac's
     * app keeps, and a field Tailspin doesn't know. */
    CHECK(parse_drive("[{\"name\":\"backups\",\"path\":\"/srv/backups\",\"who\":\"root\"},"
                      "{\"name\":\"my docs (2)\",\"path\":\"/home/alex/My \\u0026 Docs\","
                      "\"who\":\"alex\"},"
                      "{\"name\":\"photos\",\"path\":\"/Users/alex/Pictures\","
                      "\"bookmarkData\":\"Ym9vaw==\",\"later\":{\"x\":[1]}}]\n",
                      &d));
    CHECK(d.n_shares == 3);
    if (d.n_shares == 3) {
        CHECK_STR(d.shares[0].name, "backups");
        CHECK_STR(d.shares[0].path, "/srv/backups");
        CHECK_STR(d.shares[0].as, "root");
        CHECK_STR(d.shares[1].name, "my docs (2)");
        CHECK_STR(d.shares[1].path, "/home/alex/My & Docs");
        CHECK_STR(d.shares[1].as, "alex");
        CHECK_STR(d.shares[2].name, "photos");
        CHECK_STR(d.shares[2].as, "");
    }
    CHECK(ts_drive_shares_find(&d, "photos") == &d.shares[2]);
    CHECK(ts_drive_shares_find(&d, "Photos") == NULL && ts_drive_shares_find(&d, "photo") == NULL);
    CHECK(ts_drive_shares_find(&d, NULL) == NULL && ts_drive_shares_find(NULL, "photos") == NULL);
    ts_drive_shares_clear(&d);
    CHECK(d.n_shares == 0 && d.shares == NULL);
    /* Names are kept as tailscaled sends them, as a later one may take more characters; a path
     * or user left out is "". */
    CHECK(parse_drive("[{\"name\":\"caf\\u00e9-2\"}]", &d) && d.n_shares == 1);
    if (d.n_shares == 1) {
        CHECK_STR(d.shares[0].name, "caf\xc3\xa9-2");
        CHECK_STR(d.shares[0].path, "");
        CHECK_STR(d.shares[0].as, "");
    }
    ts_drive_shares_clear(&d);
    /* What isn't such a list: not JSON, not a list, an element that isn't a share, a share
     * without a name, a field of another type, null among them, or holding U+0000; nothing kept. */
    {
        static const char *const malformed[] = {
            "", " ", "[", "nul", "[{\"name\":\"a\"}", "[] []", "{}", "\"docs\"", "1", "true",
            "[1]", "[\"docs\"]", "[null]", "[[]]", "[{\"name\":\"a\"},2]",
            "[{\"path\":\"/x\"}]", "[{\"name\":\"\"}]", "[{\"name\":null}]", "[{\"name\":1}]",
            "[{\"name\":[\"a\"]}]", "[{\"name\":\"a\",\"path\":2}]",
            "[{\"name\":\"a\",\"path\":null}]", "[{\"name\":\"a\",\"who\":null}]",
            "[{\"name\":\"a\",\"who\":{}}]", "[{\"name\":\"a\\u0000b\"}]",
            "[{\"name\":\"a\",\"path\":\"/x\\u0000\"}]", "[{\"name\":\"a\",\"who\":\"\\u0000\"}]",
            "[{\"name\":\"\xff\"}]", "[{\"name\":\"a\",\"path\":\"/\xc3\"}]",
            "[{\"name\":\"ok\"},{\"name\":\"\"}]",
        };

        for (size_t i = 0; i < sizeof malformed / sizeof malformed[0]; i++) {
            bool ok = parse_drive(malformed[i], &d);

            if (ok)
                fprintf(stderr, "drive shares %zu parsed: %s\n", i, malformed[i]);
            CHECK(!ok && d.n_shares == 0 && d.shares == NULL);
        }
    }
    /* A long list. */
    {
        char *json = malloc(1000 * 64 + 2);
        size_t len = 0;

        json[len++] = '[';
        for (int i = 0; i < 1000; i++)
            len += (size_t)sprintf(json + len, "%s{\"name\":\"s%d\",\"path\":\"/p/%d\"}",
                                   i > 0 ? "," : "", i, i);
        json[len++] = ']';
        CHECK(ts_drive_shares_parse(json, len, &d) && d.n_shares == 1000);
        if (d.n_shares == 1000)
            CHECK_STR(d.shares[999].path, "/p/999");
        ts_drive_shares_clear(&d);
        free(json);
    }
}

static void test_drive_names(void)
{
    char out[64];

    /* As tailscaled keeps a name: in lower case, the spaces around it trimmed, as Go's TrimSpace
     * trims ASCII's. */
    CHECK(ts_drive_name_normalize("Docs", out) == TS_DRIVE_NAME_OK);
    CHECK_STR(out, "docs");
    CHECK(ts_drive_name_normalize(" \t My Photos (2018)_old \r\n\v\f", out) == TS_DRIVE_NAME_OK);
    CHECK_STR(out, "my photos (2018)_old");
    CHECK(ts_drive_name_normalize("0123456789", out) == TS_DRIVE_NAME_OK);
    CHECK_STR(out, "0123456789");
    CHECK(ts_drive_name_normalize("a", out) == TS_DRIVE_NAME_OK);
    CHECK_STR(out, "a");
    /* Nothing but spaces. */
    CHECK(ts_drive_name_normalize("", out) == TS_DRIVE_NAME_EMPTY && out[0] == '\0');
    CHECK(ts_drive_name_normalize(" \t\n", out) == TS_DRIVE_NAME_EMPTY && out[0] == '\0');
    /* Characters tailscaled refuses, ASCII's and others, as Tailspin takes ASCII alone, and a
     * space Go would trim but ASCII hasn't. */
    {
        static const char *const refused[] = {
            "my-docs", "docs.old", "a/b", "a\\b", "a\tb", "a\nb", "~", "caf\xc3\xa9",
            "docs\xc2\xa0", "\xe2\x80\x83" "docs", "[x]", "a:b", "\xff",
        };

        for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
            CHECK(ts_drive_name_normalize(refused[i], out) == TS_DRIVE_NAME_INVALID);
            CHECK(out[0] == '\0');
        }
    }
}

/* The name ts_drive_name_for_folder gives folder against taken, NULL for none, freed. */
static void check_folder_name(const char *folder, const ts_drive_shares *taken, const char *want)
{
    char *name = ts_drive_name_for_folder(folder, taken);
    char *normal = name != NULL ? malloc(strlen(name) + 1) : NULL;

    CHECK_STR(name, want);
    /* tailscaled takes it as it is. */
    CHECK(normal != NULL && ts_drive_name_normalize(name, normal) == TS_DRIVE_NAME_OK &&
          strcmp(normal, name) == 0);
    CHECK(ts_drive_shares_find(taken, name) == NULL);
    free(normal);
    free(name);
}

static void test_drive_folder_names(void)
{
    ts_drive_shares taken;

    /* Named after the folder, as tailscaled takes it. */
    check_folder_name("Documents", NULL, "documents");
    check_folder_name("My Photos (2018)", NULL, "my photos (2018)");
    check_folder_name("music_lib", NULL, "music_lib");
    /* Each run of characters tailscaled refuses as one underscore, a character's every byte in
     * UTF-8 among them; spaces around it trimmed, as tailscaled does. */
    check_folder_name("photos-2024.old", NULL, "photos_2024_old");
    check_folder_name("Caf\xc3\xa9 & Co", NULL, "caf_ _ co");
    check_folder_name("a--..--b", NULL, "a_b");
    check_folder_name("  spaced  out  ", NULL, "spaced  out");
    check_folder_name(".config", NULL, "_config");
    check_folder_name("2024", NULL, "2024");
    check_folder_name("bad\xff\xfe" "bytes", NULL, "bad_bytes");
    /* Neither a letter nor a digit: "folder". */
    check_folder_name("\xe5\x86\x99\xe7\x9c\x9f", NULL, "folder");
    check_folder_name("___", NULL, "folder");
    check_folder_name("()", NULL, "folder");
    check_folder_name("   ", NULL, "folder");
    check_folder_name("", NULL, "folder");
    check_folder_name("/", NULL, "folder");
    /* A name taken gets " (2)", or the first number after it not taken. */
    CHECK(parse_drive("[{\"name\":\"documents\"},{\"name\":\"documents (2)\"},"
                      "{\"name\":\"documents (4)\"},{\"name\":\"folder\"},{\"name\":\"x\"}]",
                      &taken));
    check_folder_name("Documents", &taken, "documents (3)");
    check_folder_name("documents (2)", &taken, "documents (2) (2)");
    check_folder_name("\xe5\x86\x99", &taken, "folder (2)");
    check_folder_name("Pictures", &taken, "pictures");
    ts_drive_shares_clear(&taken);
    /* Every number up to the shares' count taken: the next. */
    {
        char json[512];
        size_t len = (size_t)sprintf(json, "[{\"name\":\"x\"}");

        for (int i = 2; i <= 9; i++)
            len += (size_t)sprintf(json + len, ",{\"name\":\"x (%d)\"}", i);
        sprintf(json + len, "]");
        CHECK(parse_drive(json, &taken) && taken.n_shares == 9);
        check_folder_name("X", &taken, "x (10)");
        ts_drive_shares_clear(&taken);
    }
}

static void test_drive_bodies(void)
{
    char *body;

    body = ts_drive_share_body("my docs (2)", "/home/alex/My \"Docs\"\\\x01");
    CHECK_STR(body, "{\"name\":\"my docs (2)\",\"path\":\"/home/alex/My \\\"Docs\\\"\\\\\\u0001\"}");
    free(body);
    body = ts_drive_share_body("caf", "/srv/caf\xc3\xa9");
    CHECK_STR(body, "{\"name\":\"caf\",\"path\":\"/srv/caf\xc3\xa9\"}");
    free(body);
    /* A path that isn't UTF-8 can't go as JSON. */
    CHECK(ts_drive_share_body("x", "/srv/\xff") == NULL);
    body = ts_drive_rename_body("docs", "my docs");
    CHECK_STR(body, "[\"docs\",\"my docs\"]");
    free(body);
    CHECK(ts_drive_rename_body("\xc3", "x") == NULL);
}

static void test_drive_uri(void)
{
    char *uri;

    uri = ts_drive_folder_uri("example-tailnet.ts.net");
    CHECK_STR(uri, "dav://100.100.100.100:8080/example-tailnet.ts.net/");
    free(uri);
    /* An older tailnet's name, a user's address, and what a segment can't hold, percent-encoded. */
    uri = ts_drive_folder_uri("alex@example.com");
    CHECK_STR(uri, "dav://100.100.100.100:8080/alex%40example.com/");
    free(uri);
    uri = ts_drive_folder_uri("a b/c?d#e%f~g_h\xc3\xa9");
    CHECK_STR(uri, "dav://100.100.100.100:8080/a%20b%2Fc%3Fd%23e%25f~g_h%C3%A9/");
    free(uri);
    /* Dots alone would name another folder. */
    uri = ts_drive_folder_uri("..");
    CHECK_STR(uri, "dav://100.100.100.100:8080/%2E%2E/");
    free(uri);
    uri = ts_drive_folder_uri(".a.");
    CHECK_STR(uri, "dav://100.100.100.100:8080/.a./");
    free(uri);
    /* No tailnet's name: Taildrive's server, whose one folder is the tailnet's. */
    uri = ts_drive_folder_uri("");
    CHECK_STR(uri, TS_DRIVE_URI);
    CHECK_STR(uri, "dav://100.100.100.100:8080/");
    free(uri);
}

/* ---- tailscaled's IPN bus ---- */

/* The messages a reader handed on, each as text, "(unread)" for one passed over; and, to stop
 * after some, how many more it takes. */
typedef struct {
    char *messages[16];
    size_t n;
    int stop_after; /* 0: never */
} bus_messages;

static bool collect_message(const char *json, size_t len, void *data)
{
    bus_messages *m = data;

    if (m->n < sizeof m->messages / sizeof m->messages[0])
        m->messages[m->n++] = json != NULL ? strndup(json, len) : strdup("(unread)");
    return m->stop_after == 0 || (int)m->n < m->stop_after;
}

static void bus_messages_clear(bus_messages *m)
{
    for (size_t i = 0; i < m->n; i++)
        free(m->messages[i]);
    memset(m, 0, sizeof *m);
}

/* Feeds the answer, len bytes of it, or all its text for 0, in pieces of at most step bytes, 0 for
 * all at once, then the connection's end if close: the result, and the messages in m. */
static ts_ipnbus_result bus_feed(const char *answer, size_t len, size_t step, bool close,
                                 bus_messages *m, ts_ipnbus_reader *r)
{
    ts_ipnbus_result result = TS_IPNBUS_MORE;
    size_t at = 0;

    if (len == 0)
        len = strlen(answer);
    ts_ipnbus_reader_init(r);
    if (step == 0)
        step = len > 0 ? len : 1;
    while (at < len && result == TS_IPNBUS_MORE) {
        size_t n = len - at < step ? len - at : step;

        result = ts_ipnbus_reader_feed(r, answer + at, n, collect_message, m);
        at += n;
    }
    if (close && result == TS_IPNBUS_MORE)
        result = ts_ipnbus_reader_close(r);
    return result;
}

/* As tailscaled's Go server answers a watch: chunked, each Encode a line flushed as a chunk of its
 * own, or a large one cut into several. */
#define GO_HEAD                                                                                    \
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"                                        \
    "Date: Tue, 24 Nov 2026 12:00:00 GMT\r\nTransfer-Encoding: chunked\r\n\r\n"

static void test_ipnbus_reader(void)
{
    static const char go_stream[] =
        GO_HEAD "31\r\n{\"Version\":\"1.104.7\",\"SessionID\":\"a1\",\"State\":6}\n\r\n"
                "d\r\n{\"State\":4}\n{\r\n"
                "C;x=y\r\n\"Prefs\":{}}\n\r\n"
                "0\r\n\r\n";
    static const char *const go_messages[] = {
        "{\"Version\":\"1.104.7\",\"SessionID\":\"a1\",\"State\":6}", "{\"State\":4}",
        "{\"Prefs\":{}}"};
    size_t go_len = strlen(go_stream);
    bus_messages m = {0};
    ts_ipnbus_reader r;
    ts_ipnbus_result result;
    char *big;

    /* Whole, a byte at a time, and cut at every point: the same three messages, then its end; the
     * head parsed once whole, or, in pieces, as its first 5 bytes came, as its first line ended,
     * and once whole. */
    for (size_t step = 0; step <= 3; step++) {
        result = bus_feed(go_stream, go_len, step, false, &m, &r);
        CHECK(result == TS_IPNBUS_ENDED && r.status == 200 && m.n == 3);
        CHECK(r.head_parses == (step == 0 ? 1u : 3u));
        for (size_t i = 0; i < 3 && i < m.n; i++)
            CHECK_STR(m.messages[i], go_messages[i]);
        bus_messages_clear(&m);
        ts_ipnbus_reader_free(&r);
    }
    for (size_t cut = 0; cut <= go_len; cut++) {
        ts_ipnbus_reader_init(&r);
        result = ts_ipnbus_reader_feed(&r, go_stream, cut, collect_message, &m);
        if (result == TS_IPNBUS_MORE)
            result = ts_ipnbus_reader_feed(&r, go_stream + cut, go_len - cut, collect_message, &m);
        CHECK(result == TS_IPNBUS_ENDED && m.n == 3 && r.head_parses <= 3);
        bus_messages_clear(&m);
        ts_ipnbus_reader_free(&r);
    }
    /* Its end stands, and later bytes are left alone, as they are after the last chunk. */
    result = bus_feed(GO_HEAD "0\r\nX-Trailer: done\r\n\r\n{\"State\":6}\n", 0, 0, false, &m, &r);
    CHECK(result == TS_IPNBUS_ENDED && m.n == 0);
    CHECK(ts_ipnbus_reader_feed(&r, "1\r\nx", 4, collect_message, &m) == TS_IPNBUS_ENDED);
    CHECK(ts_ipnbus_reader_close(&r) == TS_IPNBUS_ENDED && m.n == 0);
    ts_ipnbus_reader_free(&r);

    /* A stream the connection cuts short, as when tailscaled stops: what came whole is read, and
     * the message it cut is dropped. */
    result = bus_feed(GO_HEAD "18\r\n{\"State\":6}\n{\"State\":", 0, 1, true, &m, &r);
    CHECK(result == TS_IPNBUS_ENDED && m.n == 1);
    if (m.n == 1)
        CHECK_STR(m.messages[0], "{\"State\":6}");
    bus_messages_clear(&m);
    ts_ipnbus_reader_free(&r);

    /* Without chunks, till the connection ends, or of a length; carriage returns and blank lines
     * passed over. */
    result = bus_feed("HTTP/1.0 200 OK\r\n\r\n{\"State\":2}\r\n\n\r\n{\"State\":3}\n{\"Sta", 0, 2, true,
                      &m, &r);
    CHECK(result == TS_IPNBUS_ENDED && m.n == 2);
    if (m.n == 2) {
        CHECK_STR(m.messages[0], "{\"State\":2}");
        CHECK_STR(m.messages[1], "{\"State\":3}");
    }
    bus_messages_clear(&m);
    ts_ipnbus_reader_free(&r);
    result = bus_feed("HTTP/1.1 200 OK\r\nContent-Length: 12\r\n\r\n{\"State\":5}\nmore", 0, 0, false,
                      &m, &r);
    CHECK(result == TS_IPNBUS_ENDED && m.n == 1);
    bus_messages_clear(&m);
    ts_ipnbus_reader_free(&r);
    CHECK(bus_feed("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n", 0, 0, false, &m, &r) ==
          TS_IPNBUS_ENDED);
    ts_ipnbus_reader_free(&r);

    /* Refusals: their status and what they say, of a length, chunked, or till the end; and the
     * first TS_IPNBUS_MAX_REFUSAL bytes of a long one. */
    result = bus_feed("HTTP/1.1 404 Not Found\r\nContent-Length: 19\r\n\r\n404 page not found\n",
                      0, 1, false, &m, &r);
    CHECK(result == TS_IPNBUS_REFUSED && r.status == 404 && m.n == 0);
    CHECK_STR(r.refusal, "404 page not found\n");
    CHECK(r.refusal_len == 19);
    ts_ipnbus_reader_free(&r);
    result = bus_feed("HTTP/1.1 400 Bad Request\r\nTransfer-Encoding: chunked\r\n\r\n"
                      "9\r\nbad mask\n\r\n0\r\n\r\n", 0, 3, false, &m, &r);
    CHECK(result == TS_IPNBUS_REFUSED && r.status == 400);
    CHECK_STR(r.refusal, "bad mask\n");
    ts_ipnbus_reader_free(&r);
    result = bus_feed("HTTP/1.1 403 Forbidden\r\n\r\nwatch ipn bus access denied\n", 0, 0, true,
                      &m, &r);
    CHECK(result == TS_IPNBUS_REFUSED && r.status == 403);
    CHECK_STR(r.refusal, "watch ipn bus access denied\n");
    ts_ipnbus_reader_free(&r);
    CHECK(bus_feed("HTTP/1.1 304 Not Modified\r\n\r\n", 0, 0, false, &m, &r) == TS_IPNBUS_REFUSED);
    CHECK(r.status == 304 && r.refusal_len == 0);
    ts_ipnbus_reader_free(&r);
    big = malloc(TS_IPNBUS_MAX_REFUSAL + 200);
    if (big != NULL) {
        int head = snprintf(big, 64, "HTTP/1.1 500 Oops\r\nContent-Length: %u\r\n\r\n",
                            TS_IPNBUS_MAX_REFUSAL + 100);
        memset(big + head, 'x', TS_IPNBUS_MAX_REFUSAL + 100);
        result = bus_feed(big, (size_t)head + TS_IPNBUS_MAX_REFUSAL + 100, 1000, false, &m, &r);
        CHECK(result == TS_IPNBUS_REFUSED && r.refusal_len == TS_IPNBUS_MAX_REFUSAL &&
              strlen(r.refusal) == TS_IPNBUS_MAX_REFUSAL);
        ts_ipnbus_reader_free(&r);
        free(big);
    }
    /* A refusal the connection cuts short, and a head it cuts short, or that never came. */
    CHECK(bus_feed("HTTP/1.1 404 Not Found\r\nContent-Length: 19\r\n\r\n404 page", 0, 0, true, &m,
                   &r) == TS_IPNBUS_ERR_TRUNCATED);
    ts_ipnbus_reader_free(&r);
    CHECK(bus_feed("HTTP/1.1 400 Bad\r\nTransfer-Encoding: chunked\r\n\r\n9\r\nbad", 0, 0, true, &m,
                   &r) == TS_IPNBUS_ERR_TRUNCATED);
    ts_ipnbus_reader_free(&r);
    CHECK(bus_feed("HTTP/1.1 200 OK\r\nContent-Ty", 0, 0, true, &m, &r) == TS_IPNBUS_ERR_TRUNCATED);
    ts_ipnbus_reader_free(&r);
    CHECK(bus_feed("", 0, 0, true, &m, &r) == TS_IPNBUS_ERR_TRUNCATED);
    ts_ipnbus_reader_free(&r);

    /* What isn't HTTP, or a chunked body that's malformed: a size without digits, or with a
     * character no size has, one too large, data without its line break after, or a bad end. */
    {
        static const char *const malformed[] = {
            "this is not HTTP\r\n\r\n",
            GO_HEAD "\r\n",
            GO_HEAD ";ext\r\n",
            GO_HEAD "1g\r\nx\r\n",
            GO_HEAD "10000000000000000\r\n",
            GO_HEAD "2\r\n{}xx",
            GO_HEAD "2\r\n{}\rx",
            GO_HEAD "1\rx",
            GO_HEAD "0\r\n\rx",
            GO_HEAD "0\r\nX-Trailer: done\rx",
        };

        for (size_t i = 0; i < sizeof malformed / sizeof malformed[0]; i++) {
            CHECK(bus_feed(malformed[i], 0, 0, false, &m, &r) == TS_IPNBUS_ERR_MALFORMED);
            ts_ipnbus_reader_free(&r);
            CHECK(bus_feed(malformed[i], 0, 1, false, &m, &r) == TS_IPNBUS_ERR_MALFORMED);
            ts_ipnbus_reader_free(&r);
            CHECK(m.n == 0);
        }
        /* The largest size that fits, which no stream reaches, is a size all the same. */
        CHECK(bus_feed(GO_HEAD "ffffffffffffffff\r\n{}\n", 0, 0, false, &m, &r) == TS_IPNBUS_MORE);
        CHECK(m.n == 1);
        bus_messages_clear(&m);
        ts_ipnbus_reader_free(&r);
    }
    /*
     * What can't be HTTP's is refused as soon as it shows, the connection still open: its first 5
     * bytes, a first line that isn't a status line as it ends; a bad line after the first, as the
     * head ends, and a head cut short before that is cut short. However the answer comes, each
     * part of it has the result it has fed whole, and the head is parsed at most three times.
     */
    {
        static const struct {
            const char *answer;
            size_t refused_at; /* fed a byte at a time, the bytes in as it's refused; 0: never */
        } heads[] = {
            {GO_HEAD "2\r\n{}\r\n", 0},
            {"SSH-2.0-OpenSSH_9.6\r\n", 5},
            {"HTTP/2 200\r\n\r\n", 12},
            {"\r\n\r\n", 2},
            {"HTTP/1.1 200 OK\r\nBad header\r\n\r\n", 31},
            {"HTTP/1.1 200 OK\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\n", 57},
        };

        for (size_t i = 0; i < sizeof heads / sizeof heads[0]; i++) {
            const char *answer = heads[i].answer;
            size_t len = strlen(answer), refused_at = 0;
            ts_ipnbus_reader bytes;

            ts_ipnbus_reader_init(&bytes);
            for (size_t k = 1; k <= len; k++) {
                result = ts_ipnbus_reader_feed(&bytes, answer + k - 1, 1, collect_message, &m);
                if (result != TS_IPNBUS_MORE && refused_at == 0)
                    refused_at = k;
                CHECK(bus_feed(answer, k, 0, false, &m, &r) == result);
                ts_ipnbus_reader_free(&r);
            }
            CHECK(refused_at == heads[i].refused_at);
            CHECK(bytes.head_parses <= 3);
            bus_messages_clear(&m);
            ts_ipnbus_reader_free(&bytes);
        }
        CHECK(bus_feed("HTTP/1.1 200 OK\r\nBad header\r\n", 0, 0, true, &m, &r) ==
              TS_IPNBUS_ERR_TRUNCATED);
        ts_ipnbus_reader_free(&r);
    }
    /* A head longer than TS_IPNBUS_MAX_HEAD, and one that ends right at it, in pieces and a byte at
     * a time. */
    big = malloc(TS_IPNBUS_MAX_HEAD + 64);
    if (big != NULL) {
        const char *line = "HTTP/1.1 200 OK\r\nX: ";
        size_t n = strlen(line);

        memcpy(big, line, n);
        memset(big + n, 'a', TS_IPNBUS_MAX_HEAD + 64 - n);
        for (size_t step = 1; step <= 4096; step *= 4096) {
            CHECK(bus_feed(big, TS_IPNBUS_MAX_HEAD + 64, step, false, &m, &r) ==
                  TS_IPNBUS_ERR_MALFORMED);
            CHECK(r.head_parses <= 3);
            ts_ipnbus_reader_free(&r);
        }
        memcpy(big + TS_IPNBUS_MAX_HEAD - 4, "\r\n\r\n", 4);
        for (size_t step = 1; step <= 4096; step *= 4096) {
            CHECK(bus_feed(big, TS_IPNBUS_MAX_HEAD, step, false, &m, &r) == TS_IPNBUS_MORE);
            CHECK(r.status == 200 && r.head_parses <= 3);
            ts_ipnbus_reader_free(&r);
        }
        free(big);
    }

    /* The callback stops it: no more messages, and the same result after. */
    m.stop_after = 1;
    CHECK(bus_feed(go_stream, go_len, 0, false, &m, &r) == TS_IPNBUS_STOPPED && m.n == 1);
    CHECK(ts_ipnbus_reader_feed(&r, go_stream, go_len, collect_message, &m) == TS_IPNBUS_STOPPED);
    CHECK(ts_ipnbus_reader_close(&r) == TS_IPNBUS_STOPPED && m.n == 1);
    bus_messages_clear(&m);
    ts_ipnbus_reader_free(&r);

    /* A message as long as TS_IPNBUS_MAX_MESSAGE is kept; a longer one is passed over, as unread,
     * and the next is read. */
    big = malloc(TS_IPNBUS_MAX_MESSAGE + 64);
    if (big != NULL) {
        size_t head = strlen("HTTP/1.0 200 OK\r\n\r\n");

        for (size_t extra = 0; extra <= 1; extra++) {
            size_t n = TS_IPNBUS_MAX_MESSAGE + extra;

            memcpy(big, "HTTP/1.0 200 OK\r\n\r\n", head);
            memset(big + head, ' ', n);
            big[head] = '{';
            big[head + n - 1] = '}';
            memcpy(big + head + n, "\n{}\n", 4);
            CHECK(bus_feed(big, head + n + 4, 65536, true, &m, &r) == TS_IPNBUS_ENDED && m.n == 2);
            if (m.n == 2) {
                CHECK(extra == 0 ? strlen(m.messages[0]) == TS_IPNBUS_MAX_MESSAGE
                                 : strcmp(m.messages[0], "(unread)") == 0);
                CHECK_STR(m.messages[1], "{}");
            }
            bus_messages_clear(&m);
            ts_ipnbus_reader_free(&r);
        }
        free(big);
    }
}

static void test_notify_parse(void)
{
    ts_notify n;

    /* tailscaled 1.104's first message, with the state, prefs and policy asked for. */
    {
        const char *first =
            "{\"Version\":\"1.104.7-tabc\",\"SessionID\":\"5f\",\"ErrMessage\":null,\"State\":6,"
            "\"Prefs\":{\"ControlURL\":\"https://controlplane.tailscale.com\",\"WantRunning\":true},"
            "\"Policy\":{\"Settings\":{}},\"Engine\":null,\"BrowseToURL\":null,\"DriveShares\":null}";

        CHECK(ts_notify_parse(first, strlen(first), &n));
        CHECK(n.tells == (TS_NOTIFY_STATE | TS_NOTIFY_PREFS | TS_NOTIFY_POLICY) &&
              n.state == TS_BACKEND_RUNNING && n.error == NULL);
        ts_notify_clear(&n);
    }
    /* An older one's network map, its other fields null, as before omitempty. */
    {
        const char *old = "{\"Version\":\"1.80.0\",\"ErrMessage\":null,\"LoginFinished\":null,"
                          "\"State\":null,\"Prefs\":null,\"NetMap\":{\"Peers\":[{\"Name\":\"a}]\\\"\"}]},"
                          "\"Engine\":null,\"BrowseToURL\":null,\"BackendLogID\":null}";

        CHECK(ts_notify_parse(old, strlen(old), &n) && n.tells == TS_NOTIFY_DEVICES &&
              n.state == TS_BACKEND_UNKNOWN);
        ts_notify_clear(&n);
    }
    /* Each field that tells of something, alone. */
    {
        static const struct {
            const char *json;
            unsigned tells;
        } fields[] = {
            {"{\"LoginFinished\":{}}", TS_NOTIFY_LOGGED_IN},
            {"{\"BrowseToURL\":\"https://login.example/a/1\"}", TS_NOTIFY_LOGIN_URL},
            {"{\"SelfChange\":{\"ID\":1}}", TS_NOTIFY_DEVICES},
            {"{\"PeerChanges\":[{\"NodeID\":3,\"Online\":true}]}", TS_NOTIFY_DEVICES},
            {"{\"PeersChanged\":[]}", TS_NOTIFY_DEVICES},
            {"{\"PeersRemoved\":[3,4]}", TS_NOTIFY_DEVICES},
            {"{\"PeerChangedPatch\":[{\"NodeID\":3,\"Online\":false}]}", TS_NOTIFY_DEVICES},
            {"{\"UserProfiles\":{\"1\":{}}}", TS_NOTIFY_DEVICES},
            {"{\"InitialStatus\":{}}", TS_NOTIFY_DEVICES},
            {"{\"FilesWaiting\":{}}", TS_NOTIFY_FILES_WAITING},
            {"{\"IncomingFiles\":[]}", TS_NOTIFY_FILES},
            {"{\"Health\":{\"Warnings\":null}}", TS_NOTIFY_HEALTH},
            {"{\"SuggestedExitNode\":\"nExit1\"}", TS_NOTIFY_SUGGESTION},
            {"{\"Engine\":{\"RBytes\":1,\"LivePeers\":{}}}", TS_NOTIFY_ENGINE},
            {"{\"DriveShares\":[{\"name\":\"docs\",\"path\":\"/srv/docs\",\"who\":\"root\"}]}",
             TS_NOTIFY_DRIVE},
            {"{\"DriveShares\":[]}", TS_NOTIFY_DRIVE},
            {"{\"DriveShares\":null,\"State\":4}", TS_NOTIFY_STATE},
            {"{\"Version\":\"1.104.7\",\"SessionID\":\"x\",\"OutgoingFiles\":[],\"ClientVersion\":{},"
             "\"PeerState\":{},\"LocalTCPPort\":41641,\"Suspended\":true}",
             0},
            {"{}", 0},
            {" { \"State\" : 4 , \"Prefs\" : { } } ", TS_NOTIFY_STATE | TS_NOTIFY_PREFS},
            /* A key written with an escape isn't one tailscaled writes. */
            {"{\"St\\u0061te\":6}", 0},
            {"{\"Health\":{\"Warnings\":{\"x\":{\"Text\":\"a } \\\" ] {\"}}},\"State\":2}",
             TS_NOTIFY_HEALTH | TS_NOTIFY_STATE},
            {"{\"Prefs\":null,\"State\":null,\"NetMap\":null,\"FilesWaiting\":null}", 0},
            /* What isn't a JSON object, or isn't JSON. */
            {"[]", TS_NOTIFY_UNREAD},
            {"\"State\"", TS_NOTIFY_UNREAD},
            {"6", TS_NOTIFY_UNREAD},
            {"{\"State\":6", TS_NOTIFY_UNREAD},
            {"{\"State\":6}{}", TS_NOTIFY_UNREAD},
            {"{\"State\":06}", TS_NOTIFY_UNREAD},
            {"", TS_NOTIFY_UNREAD},
        };

        for (size_t i = 0; i < sizeof fields / sizeof fields[0]; i++) {
            CHECK(ts_notify_parse(fields[i].json, strlen(fields[i].json), &n));
            if (n.tells != fields[i].tells)
                fprintf(stderr, "notify %zu: %s tells %#x\n", i, fields[i].json, n.tells);
            CHECK(n.tells == fields[i].tells);
            ts_notify_clear(&n);
        }
    }
    CHECK(ts_notify_parse(NULL, 0, &n) && n.tells == TS_NOTIFY_UNREAD);
    ts_notify_clear(&n);
    /* The states by number: 1 is InUseOtherUser, which Linux never has; beyond 6, or not a
     * number, Tailspin doesn't know it. */
    {
        static const struct {
            const char *json;
            ts_backend_state state;
        } states[] = {
            {"{\"State\":0}", TS_BACKEND_NO_STATE},      {"{\"State\":1}", TS_BACKEND_UNKNOWN},
            {"{\"State\":2}", TS_BACKEND_NEEDS_LOGIN},   {"{\"State\":3}", TS_BACKEND_NEEDS_MACHINE_AUTH},
            {"{\"State\":4}", TS_BACKEND_STOPPED},       {"{\"State\":5}", TS_BACKEND_STARTING},
            {"{\"State\":6}", TS_BACKEND_RUNNING},       {"{\"State\":7}", TS_BACKEND_UNKNOWN},
            {"{\"State\":-1}", TS_BACKEND_UNKNOWN},      {"{\"State\":60}", TS_BACKEND_UNKNOWN},
            {"{\"State\":\"6\"}", TS_BACKEND_UNKNOWN},   {"{\"State\":6.0}", TS_BACKEND_UNKNOWN},
        };

        for (size_t i = 0; i < sizeof states / sizeof states[0]; i++) {
            CHECK(ts_notify_parse(states[i].json, strlen(states[i].json), &n));
            CHECK(n.tells == TS_NOTIFY_STATE && n.state == states[i].state);
            ts_notify_clear(&n);
        }
    }
    /* The exit node recommended, by stable ID; "" for one that isn't a string; none without it. */
    {
        const char *json = "{\"SuggestedExitNode\":\"nExit3CNTRL\"}";

        CHECK(ts_notify_parse(json, strlen(json), &n) && n.tells == TS_NOTIFY_SUGGESTION);
        CHECK_STR(n.suggested, "nExit3CNTRL");
        ts_notify_clear(&n);
        CHECK(n.suggested == NULL);
        json = "{\"SuggestedExitNode\":5}";
        CHECK(ts_notify_parse(json, strlen(json), &n) && n.tells == TS_NOTIFY_SUGGESTION);
        CHECK_STR(n.suggested, "");
        ts_notify_clear(&n);
        json = "{\"State\":6}";
        CHECK(ts_notify_parse(json, strlen(json), &n) && n.suggested == NULL && n.error == NULL);
        ts_notify_clear(&n);
    }
    /* An error, unescaped; the last of two; one holding U+0000, or not a string, as "". */
    {
        const char *json = "{\"ErrMessage\":\"IPN bus consumer fell behind; closing watch\"}";

        CHECK(ts_notify_parse(json, strlen(json), &n) && n.tells == TS_NOTIFY_ERROR);
        CHECK_STR(n.error, "IPN bus consumer fell behind; closing watch");
        ts_notify_clear(&n);
        CHECK(n.error == NULL && n.tells == 0);
        json = "{\"ErrMessage\":\"first\",\"ErrMessage\":\"caf\\u00e9 \\u003c\\n\"}";
        CHECK(ts_notify_parse(json, strlen(json), &n) && n.tells == TS_NOTIFY_ERROR);
        CHECK_STR(n.error, "caf\xc3\xa9 <\n");
        ts_notify_clear(&n);
        json = "{\"ErrMessage\":\"a\\u0000b\"}";
        CHECK(ts_notify_parse(json, strlen(json), &n) && n.tells == TS_NOTIFY_ERROR);
        CHECK_STR(n.error, "");
        ts_notify_clear(&n);
        json = "{\"ErrMessage\":{\"x\":1}}";
        CHECK(ts_notify_parse(json, strlen(json), &n) && n.tells == TS_NOTIFY_ERROR);
        CHECK_STR(n.error, "");
        ts_notify_clear(&n);
    }
}

static void test_notify_reads(void)
{
    unsigned reads = 99;

    /* Everything after what may change it all; the status alone, or more, after the rest. */
    {
        static const unsigned all[] = {TS_NOTIFY_STATE, TS_NOTIFY_PREFS, TS_NOTIFY_LOGGED_IN,
                                       TS_NOTIFY_ERROR, TS_NOTIFY_UNREAD,
                                       TS_NOTIFY_DEVICES | TS_NOTIFY_STATE | TS_NOTIFY_ENGINE};

        for (size_t i = 0; i < sizeof all / sizeof all[0]; i++)
            CHECK(ts_notify_reads(all[i], &reads) && reads == TS_READ_ALL);
    }
    CHECK(ts_notify_reads(TS_NOTIFY_DEVICES, &reads) &&
          reads == (TS_READ_SERVICES | TS_READ_SUGGESTION));
    CHECK(ts_notify_reads(TS_NOTIFY_FILES, &reads) && reads == TS_READ_FILES);
    /* Files said to wait, as every message says while they do, call for nothing by themselves. */
    CHECK(!ts_notify_reads(TS_NOTIFY_FILES_WAITING, &reads) && reads == 0);
    CHECK(!ts_notify_reads(TS_NOTIFY_FILES_WAITING | TS_NOTIFY_ENGINE, &reads) && reads == 0);
    CHECK(ts_notify_reads(TS_NOTIFY_FILES_WAITING | TS_NOTIFY_FILES, &reads) &&
          reads == TS_READ_FILES);
    CHECK(ts_notify_reads(TS_NOTIFY_POLICY, &reads) && reads == TS_READ_POLICY);
    CHECK(ts_notify_reads(TS_NOTIFY_SUGGESTION, &reads) && reads == TS_READ_SUGGESTION);
    CHECK(ts_notify_reads(TS_NOTIFY_DRIVE, &reads) && reads == TS_READ_DRIVE);
    CHECK(ts_notify_reads(TS_NOTIFY_DRIVE | TS_NOTIFY_DEVICES, &reads) &&
          reads == (TS_READ_DRIVE | TS_READ_SERVICES | TS_READ_SUGGESTION));
    CHECK((TS_READ_ALL & TS_READ_DRIVE) != 0);
    CHECK(ts_notify_reads(TS_NOTIFY_LOGIN_URL, &reads) && reads == 0);
    CHECK(ts_notify_reads(TS_NOTIFY_HEALTH, &reads) && reads == 0);
    CHECK(ts_notify_reads(TS_NOTIFY_FILES | TS_NOTIFY_DEVICES | TS_NOTIFY_ENGINE, &reads) &&
          reads == (TS_READ_FILES | TS_READ_SERVICES | TS_READ_SUGGESTION));
    /* Engine updates, which another watch may ask for, and nothing, call for no read. */
    CHECK(!ts_notify_reads(TS_NOTIFY_ENGINE, &reads) && reads == 0);
    CHECK(!ts_notify_reads(0, &reads) && reads == 0);

    /* Spaced: devices alone, or a message unread; not with anything else, nor engine updates. */
    CHECK(ts_notify_spaced(TS_NOTIFY_DEVICES) && ts_notify_spaced(TS_NOTIFY_UNREAD));
    CHECK(ts_notify_spaced(TS_NOTIFY_DEVICES | TS_NOTIFY_ENGINE));
    CHECK(ts_notify_spaced(TS_NOTIFY_DEVICES | TS_NOTIFY_FILES_WAITING));
    CHECK(ts_notify_spaced(TS_NOTIFY_UNREAD | TS_NOTIFY_FILES_WAITING | TS_NOTIFY_ENGINE));
    CHECK(!ts_notify_spaced(TS_NOTIFY_FILES_WAITING));
    CHECK(!ts_notify_spaced(TS_NOTIFY_DEVICES | TS_NOTIFY_STATE));
    CHECK(!ts_notify_spaced(TS_NOTIFY_DEVICES | TS_NOTIFY_FILES));
    /* Taildrive's shares too, which tailscaled 1.64 to 1.72 send with each network map. */
    CHECK(ts_notify_spaced(TS_NOTIFY_DRIVE) &&
          ts_notify_spaced(TS_NOTIFY_DEVICES | TS_NOTIFY_DRIVE));
    CHECK(ts_notify_spaced(TS_NOTIFY_DRIVE | TS_NOTIFY_FILES_WAITING | TS_NOTIFY_ENGINE));
    CHECK(!ts_notify_spaced(TS_NOTIFY_DRIVE | TS_NOTIFY_STATE) &&
          !ts_notify_spaced(TS_NOTIFY_DRIVE | TS_NOTIFY_FILES));
    CHECK(!ts_notify_spaced(TS_NOTIFY_DEVICES | TS_NOTIFY_PREFS | TS_NOTIFY_POLICY));
    CHECK(!ts_notify_spaced(TS_NOTIFY_LOGIN_URL) && !ts_notify_spaced(TS_NOTIFY_HEALTH));
    CHECK(!ts_notify_spaced(TS_NOTIFY_ENGINE) && !ts_notify_spaced(0));

    /* What a read every so often reads, the policy too before tailscaled streams it. */
    CHECK(ts_ipnbus_unstreamed_reads(true) ==
          (TS_READ_SHARES | TS_READ_FILES | TS_READ_SUGGESTION));
    CHECK(ts_ipnbus_unstreamed_reads(false) ==
          (TS_READ_SHARES | TS_READ_FILES | TS_READ_SUGGESTION | TS_READ_POLICY));

    /* Everything is read once a minute, give or take the slack: at the first read that late, or at
     * a read before it when the minute would go by before the read after, the poll's next. */
    {
        const int64_t s = 1000000;

        CHECK(TS_IPNBUS_FULL_READ_US == 60 * s && TS_IPNBUS_SLACK_US == s / 2);
        CHECK(!ts_ipnbus_read_all(0, 59 * s, 0) && ts_ipnbus_read_all(0, 59 * s + s / 2, 0));
        CHECK(ts_ipnbus_read_all(10 * s, 80 * s, 0) && ts_ipnbus_read_all(0, 60 * s, 5 * s));
        /* The read before the minute, the poll's next coming within the slack after it, doesn't:
         * the poll's next does. */
        CHECK(!ts_ipnbus_read_all(0, 55 * s, 5 * s) && !ts_ipnbus_read_all(0, 30 * s, 30 * s));
        CHECK(!ts_ipnbus_read_all(0, 20 * s, 40 * s) && !ts_ipnbus_read_all(0, 1 * s, 59 * s));
        /* One that the poll's next would come too late after does. */
        CHECK(ts_ipnbus_read_all(0, 40 * s, 40 * s) && ts_ipnbus_read_all(0, 59 * s, 59 * s));
        CHECK(ts_ipnbus_read_all(0, 56 * s, 7 * s) && !ts_ipnbus_read_all(0, 49 * s, 7 * s));
        /* Refresh Every raised to a minute, 50 seconds after the last: read now. */
        CHECK(ts_ipnbus_read_all(0, 50 * s, 60 * s) && !ts_ipnbus_read_all(0, 50 * s, 5 * s));
        /* The poll alone, Refresh Every apart for ten minutes, at every Refresh Every: everything
         * at most a minute apart, never sooner than the poll comes, and a minute apart exactly
         * where Refresh Every divides a minute. */
        for (int64_t refresh = 1; refresh <= 60; refresh++) {
            int64_t full_at = 0, longest = 0, shortest = INT64_MAX;

            for (int64_t t = refresh * s; t <= 600 * s; t += refresh * s) {
                if (!ts_ipnbus_read_all(full_at, t, refresh * s))
                    continue;
                longest = t - full_at > longest ? t - full_at : longest;
                shortest = t - full_at < shortest ? t - full_at : shortest;
                full_at = t;
            }
            CHECK(longest <= 60 * s && shortest >= refresh * s && 600 * s - full_at < 60 * s);
            if (60 % refresh == 0)
                CHECK(longest == 60 * s && shortest == 60 * s);
        }
    }

    /* A second, then twice as long, up to a minute. */
    {
        static const int waits[] = {1000, 1000, 2000, 4000, 8000, 16000, 32000, 60000, 60000};

        for (unsigned i = 0; i < sizeof waits / sizeof waits[0]; i++)
            CHECK(ts_ipnbus_backoff_ms(i) == waits[i]);
        CHECK(ts_ipnbus_backoff_ms(1000) == 60000 && ts_ipnbus_backoff_ms(UINT_MAX) == 60000);
    }

    /* The request asks for the mask, in decimal, no private keys among it, as 1.54 to 1.90 ask of
     * a user who isn't the operator; never for the initial network map, which 1.104 refuses, nor
     * for engine updates; and the rate limit, which 1.102 and newer refuse, only in the request
     * asked first. */
    {
        char path[64];

        snprintf(path, sizeof path, "/localapi/v0/watch-ipn-bus?mask=%llu",
                 (unsigned long long)TS_IPNBUS_MASK);
        CHECK_STR(TS_IPNBUS_PATH, path);
        snprintf(path, sizeof path, "/localapi/v0/watch-ipn-bus?mask=%llu",
                 (unsigned long long)(TS_IPNBUS_MASK | TS_IPNBUS_RATE_LIMIT));
        CHECK_STR(TS_IPNBUS_LIMITED_PATH, path);
        CHECK((TS_IPNBUS_MASK & ((UINT64_C(1) << 3) | TS_IPNBUS_RATE_LIMIT | UINT64_C(1))) == 0);
        CHECK((TS_IPNBUS_MASK & TS_IPNBUS_NO_PRIVATE_KEYS) == (UINT64_C(1) << 4));
        CHECK(TS_IPNBUS_RATE_LIMIT == (UINT64_C(1) << 8));
    }
}

/* ---- Fields, and reads when memory runs out ---- */

/* A string field missing, null, of another type or holding U+0000 reads as ""; a list keeps its
 * strings but those holding U+0000; a time missing, unparsable or holding U+0000 is none. */
static void test_fields(void)
{
    static const char json[] =
        "{\"s\":\"caf\\u00e9\",\"empty\":\"\",\"null\":null,\"n\":7,\"nul\":\"a\\u0000\","
        "\"list\":[\"a\",7,\"b\\u0000\",null,\"\",[\"c\"],\"d\"],\"none\":[7,\"\\u0000\"],"
        "\"t\":\"2025-03-04T05:06:07Z\",\"zero\":\"0001-01-01T00:00:00Z\",\"bad\":\"yesterday\","
        "\"tnul\":\"2025-03-04T05:06:07Z\\u0000\",\"tn\":1741064767}";
    static const struct {
        const char *key, *want;
    } strings[] = {
        {"s", "caf\xc3\xa9"}, {"empty", ""}, {"null", ""}, {"n", ""},
        {"nul", ""},          {"list", ""},  {"missing", ""},
    };
    static const char *const kept[] = {"a", "", "d"};
    static const char *const times[] = {"zero", "bad", "tnul", "tn", "s", "missing"};
    ts_json_doc doc;
    char *s, **list;
    size_t n;
    ts_time t;

    CHECK(ts_json_parse(&doc, json, sizeof json - 1) == TS_JSON_OK);
    for (size_t i = 0; i < sizeof strings / sizeof strings[0]; i++) {
        CHECK(ts_field_string(&doc, 0, strings[i].key, &s));
        CHECK_STR(s, strings[i].want);
        free(s);
    }
    CHECK(ts_field_string(&doc, TS_JSON_NONE, "s", &s)); /* a field of no object */
    CHECK_STR(s, "");
    free(s);

    CHECK(ts_field_strings(&doc, 0, "list", &list, &n));
    CHECK(strings_are(list, n, kept, 3));
    ts_strings_free(list, n);
    CHECK(ts_field_strings(&doc, 0, "none", &list, &n) && list == NULL && n == 0);
    CHECK(ts_field_strings(&doc, 0, "s", &list, &n) && list == NULL && n == 0);
    CHECK(ts_field_strings(&doc, 0, "missing", &list, &n) && list == NULL && n == 0);

    CHECK(ts_field_time(&doc, 0, "t", &t) && t == 1741064767);
    for (size_t i = 0; i < sizeof times / sizeof times[0]; i++)
        CHECK(ts_field_time(&doc, 0, times[i], &t) && t == TS_TIME_NONE);
    ts_json_free(&doc);
}

/*
 * The unit test is linked with these five wrapped, to make allocations fail one at a time: while
 * alloc_fail_at is n, more than 0, the nth from then on fails, alone, and alloc_calls counts them.
 */
static size_t alloc_calls, alloc_fail_at;

void *__real_malloc(size_t size);
void *__real_calloc(size_t n, size_t size);
void *__real_realloc(void *p, size_t size);
char *__real_strdup(const char *s);
char *__real_strndup(const char *s, size_t n);
void *__wrap_malloc(size_t size);
void *__wrap_calloc(size_t n, size_t size);
void *__wrap_realloc(void *p, size_t size);
char *__wrap_strdup(const char *s);
char *__wrap_strndup(const char *s, size_t n);

/* While swap_on is set, a strdup or strndup of that text first calls swap_then, once: so that a
 * folder changes mid-listing, as walk copies a name it listed or a folder's path in the archive.
 * swap_link swaps the folder at swap_from for a link to swap_to, moving it to swap_aside. While
 * swap_on_size is set, a malloc of that many bytes does the same: as walk makes room for a link's
 * target, between one entry and the next. */
static const char *swap_on, *swap_from, *swap_aside, *swap_to;
static size_t swap_on_size;
static void (*swap_then)(void);

static void swap_link(void)
{
    CHECK(rename(swap_from, swap_aside) == 0 && symlink(swap_to, swap_from) == 0);
}

/* Moves the folder at swap_from to swap_aside. */
static void swap_away(void)
{
    CHECK(rename(swap_from, swap_aside) == 0);
}

/* Leaves the folder at swap_from searchable, not readable. */
static void swap_search_only(void)
{
    CHECK(chmod(swap_from, 0100) == 0);
}

/* Leaves the folder at swap_from neither searchable nor readable. */
static void swap_closed(void)
{
    CHECK(chmod(swap_from, 0) == 0);
}

static void swap_at(const char *s)
{
    if (swap_on != NULL && strcmp(s, swap_on) == 0) {
        swap_on = NULL;
        swap_then();
    }
}

static bool alloc_fails(void)
{
    return alloc_fail_at > 0 && ++alloc_calls == alloc_fail_at;
}

void *__wrap_malloc(size_t size)
{
    if (swap_on_size != 0 && size == swap_on_size) {
        swap_on_size = 0;
        swap_then();
    }
    return alloc_fails() ? NULL : __real_malloc(size);
}

void *__wrap_calloc(size_t n, size_t size)
{
    return alloc_fails() ? NULL : __real_calloc(n, size);
}

void *__wrap_realloc(void *p, size_t size)
{
    return alloc_fails() ? NULL : __real_realloc(p, size);
}

char *__wrap_strdup(const char *s)
{
    swap_at(s);
    return alloc_fails() ? NULL : __real_strdup(s);
}

char *__wrap_strndup(const char *s, size_t n)
{
    swap_at(s);
    return alloc_fails() ? NULL : __real_strndup(s, n);
}

/* snprintf is wrapped too, and counted alike: while snprintf_fail_at is n, more than 0, the nth
 * call from then on fails alone, as C lets it for a text longer than INT_MAX bytes, returning less
 * than 0 and leaving buf as it may, here without a NUL. */
static size_t snprintf_calls, snprintf_fail_at;

int __wrap_snprintf(char *buf, size_t size, const char *format, ...);

int __wrap_snprintf(char *buf, size_t size, const char *format, ...)
{
    va_list args;
    int written;

    if (snprintf_fail_at > 0 && ++snprintf_calls == snprintf_fail_at) {
        if (size > 0)
            memset(buf, 'x', size);
        errno = EOVERFLOW;
        return -1;
    }
    va_start(args, format);
    written = vsnprintf(buf, size, format, args);
    va_end(args);
    return written;
}

/* strerror is wrapped too: while strerror_text isn't NULL, it gives that, as a locale with another
 * charset than UTF-8 would give its own bytes. */
static const char *strerror_text;

char *__real_strerror(int errnum);
char *__wrap_strerror(int errnum);

char *__wrap_strerror(int errnum)
{
    return strerror_text != NULL ? (char *)strerror_text : __real_strerror(errnum);
}

/*
 * A failure's description is valid UTF-8 whatever strerror speaks, and "" when any snprintf it
 * makes fails, never what snprintf left in its buffer.
 */
static void test_describe_failure_text(void)
{
    ts_localapi_addr a;
    ts_localapi_response r;
    char text[512];
    size_t made;

    CHECK(ts_localapi_addr_parse("/run/tailscale/tailscaled.sock", &a));
    memset(&r, 0, sizeof r);
    r.error = TS_LOCALAPI_ERR_SOCKET;
    r.sys_errno = EACCES;
    strerror_text = "Permiso denegado \xe0 \xc3\xa9\xc3"; /* Latin-1's à, then UTF-8 cut short */
    ts_localapi_describe_failure(&a, &r, text, sizeof text);
    CHECK_STR(text, "Can't connect to tailscaled at /run/tailscale/tailscaled.sock: "
                    "Permiso denegado ? \xc3\xa9?.");
    r.error = TS_LOCALAPI_ERR_WRITE;
    ts_localapi_describe_failure(&a, &r, text, sizeof text);
    CHECK_STR(text, "The file couldn't be written: Permiso denegado ? \xc3\xa9?.");
    strerror_text = NULL;

    r.error = TS_LOCALAPI_ERR_SOCKET;
    snprintf_calls = 0;
    snprintf_fail_at = SIZE_MAX;
    ts_localapi_describe_failure(&a, &r, text, sizeof text);
    snprintf_fail_at = 0;
    made = snprintf_calls;
    CHECK(made > 0);
    for (size_t n = 1; n <= made; n++) {
        memset(text, 'x', sizeof text);
        snprintf_calls = 0;
        snprintf_fail_at = n;
        ts_localapi_describe_failure(&a, &r, text, sizeof text);
        snprintf_fail_at = 0;
        CHECK(text[0] == '\0');
    }
    memset(text, 'x', sizeof text);
    snprintf_calls = 0;
    snprintf_fail_at = 1;
    ts_localapi_addr_format(&a, text, sizeof text);
    snprintf_fail_at = 0;
    CHECK(text[0] == '\0');
}

/* Reads one of tailscaled's answers as Tailspin does, and frees what it read: true if it read it. */
typedef bool read_answer(const char *json, size_t len);

static bool read_status(const char *json, size_t len)
{
    ts_status s;
    bool ok = ts_status_parse(json, len, &s);

    ts_status_clear(&s);
    return ok;
}

static bool read_prefs(const char *json, size_t len)
{
    ts_prefs p;
    bool ok = ts_prefs_parse(json, len, &p);

    ts_prefs_clear(&p);
    return ok;
}

static bool read_profile(const char *json, size_t len)
{
    ts_profile p;
    bool ok = ts_profile_parse(json, len, &p);

    ts_profile_clear(&p);
    return ok;
}

static bool read_profiles(const char *json, size_t len)
{
    ts_profile *profiles;
    size_t n;
    bool ok = ts_profiles_parse(json, len, &profiles, &n);

    ts_profiles_free(profiles, n);
    return ok;
}

static bool read_services(const char *json, size_t len)
{
    ts_services s;
    bool ok = ts_services_parse(json, len, &s);

    ts_services_clear(&s);
    return ok;
}

static bool read_suggestion(const char *json, size_t len)
{
    ts_suggestion g;
    bool ok = ts_suggestion_parse(json, len, &g);

    ts_suggestion_clear(&g);
    return ok;
}

static bool read_derp_map(const char *json, size_t len)
{
    ts_derp_map map;
    bool ok = ts_derp_map_parse(json, len, &map);

    ts_derp_map_clear(&map);
    return ok;
}

static bool read_waiting(const char *json, size_t len)
{
    ts_waiting_file *files;
    size_t n;
    bool ok = ts_taildrop_parse_waiting(json, len, &files, &n);

    ts_waiting_files_free(files, n);
    return ok;
}

static bool read_drive(const char *json, size_t len)
{
    ts_drive_shares shares;
    bool ok = ts_drive_shares_parse(json, len, &shares);

    ts_drive_shares_clear(&shares);
    return ok;
}

static bool read_notify(const char *json, size_t len)
{
    ts_notify notify;
    bool ok = ts_notify_parse(json, len, &notify);

    ts_notify_clear(&notify);
    return ok;
}

/* Reads json once whole, which must succeed, then with each allocation of that read failing in
 * turn, alone, the later ones succeeding: the reads that succeeded all the same. */
static size_t reads_despite_failure(read_answer *read, const char *json, size_t *made)
{
    size_t len = strlen(json), wrong = 0;

    alloc_calls = 0;
    alloc_fail_at = SIZE_MAX;
    CHECK(read(json, len));
    *made = alloc_calls;
    for (size_t n = 1; n <= *made; n++) {
        alloc_calls = 0;
        alloc_fail_at = n;
        if (read(json, len))
            wrong++;
    }
    alloc_fail_at = 0;
    return wrong;
}

/*
 * Every read that takes fields with fields.c fails when memory runs out, rather than read a string
 * whose copy failed as "", or leave out a list's string, a time, a region or a service named by its
 * key: tailscaled older than 1.48 would read as newer, its HTTPS and Funnel warnings unheeded. So
 * does the event stream's message, rather than read its error or the exit node recommended as "".
 */
static void test_reads_out_of_memory(void)
{
    size_t len, made;
    char *status = read_fixture("status.json", &len), *prefs = read_fixture("prefs.json", &len),
         *profiles = read_fixture("profiles.json", &len),
         *services = read_fixture("services.json", &len);
    const struct {
        const char *what;
        read_answer *read;
        const char *json;
    } reads[] = {
        {"the status fixture", read_status, status},
        {"a status before 1.48", read_status,
         "{\"BackendState\":\"Running\",\"Version\":\"1.46.0\",\"AuthURL\":\"\","
         "\"Health\":[\"not logged in\",\"second\"],\"Self\":{\"ID\":\"n1\","
         "\"DNSName\":\"me.example-tailnet.ts.net.\",\"Created\":\"2025-03-04T05:06:07Z\","
         "\"CapMap\":{\"https://tailscale.com/cap/warn-funnel-no-https\":null,\"funnel\":null}}}"},
        {"the prefs fixture", read_prefs, prefs},
        {"a profile without a display name", read_profile,
         "{\"ID\":\"a1b2\",\"Name\":\"alex@example.com\","
         "\"NetworkProfile\":{\"DomainName\":\"example.com\"}}"},
        {"the profiles fixture", read_profiles, profiles},
        {"the services fixture", read_services, services},
        {"services their keys name", read_services,
         "{\"svc:web\":{\"Addrs\":[\"100.100.20.9\"],\"Ports\":[\"tcp:443\"]},"
         "\"svc:db\":{\"Name\":\"\",\"DisplayName\":\"Database\"}}"},
        {"a recommended exit node", read_suggestion,
         "{\"ID\":\"nExit3CNTRL\",\"Name\":\"exit.example-tailnet.ts.net.\"}"},
        {"a DERP map", read_derp_map,
         "{\"HomeParams\":{\"RegionScore\":{\"2\":1.5}},\"Regions\":{"
         "\"1\":{\"RegionCode\":\"nyc\",\"RegionName\":\"New York City\",\"Nodes\":[{"
         "\"HostName\":\"derp1.example\",\"IPv4\":\"192.0.2.1\",\"IPv6\":\"2001:db8::1\","
         "\"STUNTestIP\":\"192.0.2.9\"}]},"
         "\"2\":{\"RegionCode\":\"fra\",\"RegionName\":\"Frankfurt\","
         "\"Nodes\":[{\"HostName\":\"derp2.example\"}]}}}"},
        {"files waiting", read_waiting,
         "[{\"Name\":\"a.txt\",\"Size\":12},{\"Name\":\"b c.pdf\",\"Size\":3}]"},
        {"Taildrive's shares", read_drive,
         "[{\"name\":\"docs\",\"path\":\"/srv/docs\",\"who\":\"root\"},"
         "{\"name\":\"photos\",\"path\":\"/home/a/Pictures\"}]"},
        {"an event stream's message", read_notify,
         "{\"ErrMessage\":\"IPN bus consumer fell behind; closing watch\","
         "\"SuggestedExitNode\":\"nExit3CNTRL\"}"},
        {"an event stream's message holding U+0000", read_notify, "{\"ErrMessage\":\"a\\u0000b\"}"},
    };

    for (size_t i = 0; i < sizeof reads / sizeof reads[0]; i++) {
        size_t wrong = reads_despite_failure(reads[i].read, reads[i].json, &made);

        if (wrong > 0)
            fprintf(stderr, "%s: %zu of %zu reads with an allocation failed succeeded\n",
                    reads[i].what, wrong, made);
        CHECK(wrong == 0 && made > 0);
    }
    free(status);
    free(prefs);
    free(profiles);
    free(services);
}

/* What makes a share's name, a request's body or Taildrive's address, built whole, or NULL as an
 * allocation fails: none is cut short. */
static void test_drive_out_of_memory(void)
{
    ts_drive_shares taken;
    enum { NAME, SHARE, RENAME, URI, N_BUILDS };

    CHECK(parse_drive("[{\"name\":\"docs\"}]", &taken));
    for (int b = 0; b < N_BUILDS; b++) {
        char *built = NULL;
        size_t made = 0;

        for (size_t n = 0; n == 0 || n <= made; n++) {
            alloc_calls = 0;
            alloc_fail_at = n == 0 ? SIZE_MAX : n;
            built = b == NAME     ? ts_drive_name_for_folder("Docs", &taken)
                    : b == SHARE  ? ts_drive_share_body("docs (2)", "/home/a/Docs")
                    : b == RENAME ? ts_drive_rename_body("docs", "my docs")
                                  : ts_drive_folder_uri("example-tailnet.ts.net");
            alloc_fail_at = 0;
            if (n == 0) {
                made = alloc_calls;
                CHECK(built != NULL && made > 0);
            } else {
                CHECK(built == NULL);
            }
            free(built);
        }
    }
    ts_drive_shares_clear(&taken);
}

/*
 * A folder's archive read while memory runs out, each allocation of the reads failing in turn,
 * alone: the bytes given are always the archive's first, with no entry skipped, and the failure is
 * told, ENOMEM, before any later entry's bytes or an end, and again by every read of 1 byte or
 * more after it, while a read of 0 bytes still gives 0. And a folder name ts_tar_open refuses
 * allocates nothing.
 */
static void test_tar_read_out_of_memory(void)
{
    const char *tmp = getenv("TMPDIR");
    char root[256], path[512], whole[16384], got[16384], piece[700];
    ts_tar *t;
    char *where = NULL;
    int err = 0;
    size_t size = 0, made = 0;

    snprintf(root, sizeof root, "%s/tailspin-tar-nomem-XXXXXX", tmp != NULL && tmp[0] != '\0' ? tmp : "/tmp");
    CHECK(mkdtemp(root) != NULL);
    snprintf(path, sizeof path, "%s/a.txt", root);
    write_file(path, "hello", 5);
    snprintf(path, sizeof path, "%s/b.txt", root);
    write_file(path, "world", 5);
    snprintf(path, sizeof path, "%s/sub", root);
    CHECK(mkdir(path, 0755) == 0);
    snprintf(path, sizeof path, "%s/sub/c.txt", root);
    write_file(path, "!", 1);

    for (size_t n = 0; n == 0 || n <= made; n++) {
        size_t have = 0;
        ssize_t last = 0;

        t = ts_tar_open(root, "Docs", -1, &err, &where);
        CHECK(t != NULL && err == 0);
        if (t == NULL)
            break;
        CHECK(ts_tar_size(t) <= sizeof whole);
        alloc_calls = 0;
        alloc_fail_at = n == 0 ? SIZE_MAX : n;
        for (;;) {
            last = ts_tar_read(t, piece, sizeof piece);
            if (last <= 0 || have + (size_t)last > sizeof got)
                break;
            memcpy(got + have, piece, (size_t)last);
            have += (size_t)last;
        }
        alloc_fail_at = 0;
        if (n == 0) {
            made = alloc_calls;
            size = (size_t)ts_tar_size(t);
            CHECK(last == 0 && have == size && made > 0);
            memcpy(whole, got, have);
        } else {
            CHECK(last == -1 && errno == ENOMEM && have < size && memcmp(got, whole, have) == 0);
            CHECK(ts_tar_read(t, piece, sizeof piece) == -1 && errno == ENOMEM);
            CHECK(ts_tar_read(t, piece, 0) == 0 && ts_tar_failed(t) == NULL);
        }
        ts_tar_free(t);
    }
    /* A name that isn't one segment is refused before anything is allocated, so not as ENOMEM. */
    {
        const char *refused[] = {"/", "", ".", "..", "a/b"};

        for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
            alloc_calls = 0;
            alloc_fail_at = 1;
            CHECK(ts_tar_open(root, refused[i], -1, &err, &where) == NULL && err == EINVAL &&
                  where == NULL);
            CHECK(alloc_calls == 0);
            alloc_fail_at = 0;
        }
    }
    /* Its names and pax records, a long name's among them, are copied, never snprintf'd, which
     * can't write more than INT_MAX bytes. */
    {
        char name[200];

        memset(name, 'n', 150);
        name[150] = '\0';
        snprintf(path, sizeof path, "%s/%s", root, name);
        write_file(path, "long", 4);
        snprintf_calls = 0;
        snprintf_fail_at = SIZE_MAX;
        t = ts_tar_open(root, "Docs", -1, &err, &where);
        CHECK(t != NULL && err == 0);
        while (t != NULL && ts_tar_read(t, piece, sizeof piece) > 0)
            ;
        snprintf_fail_at = 0;
        CHECK(snprintf_calls == 0);
        ts_tar_free(t);
    }
    CHECK(nftw(root, remove_entry, 16, FTW_DEPTH | FTW_PHYS) == 0);
}

/* Reads the archive into out, at most cap bytes, *have of them: the last read's result. */
static ssize_t read_into(ts_tar *t, char *out, size_t cap, size_t *have)
{
    ssize_t got;

    *have = 0;
    do {
        got = ts_tar_read(t, out + *have, cap - *have < 700 ? cap - *have : 700);
        if (got > 0)
            *have += (size_t)got;
    } while (got > 0);
    return got;
}

/* Whether the len bytes at buf hold text. */
static bool holds(const char *buf, size_t len, const char *text)
{
    size_t text_len = strlen(text);

    for (size_t i = 0; i + text_len <= len; i++) {
        if (memcmp(buf + i, text, text_len) == 0)
            return true;
    }
    return false;
}

/* Swaps the folder at from for a link to to, moving it to aside. */
static void swap_folder(const char *from, const char *aside, const char *to)
{
    CHECK(rename(from, aside) == 0 && symlink(to, from) == 0);
}

static void unswap_folder(const char *from, const char *aside)
{
    CHECK(unlink(from) == 0 && rename(aside, from) == 0);
}

/*
 * A folder in the one sent swapped for a link to a folder outside it, between the listing and the
 * reading, or during the listing, fails it, ELOOP, and names that folder, with no byte from
 * outside sent: whether the folder swapped holds the entry, or is on the way to it.
 */
static void test_tar_swapped_folder(void)
{
    const char *tmp = getenv("TMPDIR");
    char root[256], docs[300], sub[300], deeper[300], flat[300], aside[300], outside[300], ro[310];
    char path[400];
    char out[16384];
    char *where = NULL;
    ts_tar *t;
    int err = 0;
    size_t have = 0;

    snprintf(root, sizeof root, "%s/tailspin-tar-swap-XXXXXX", tmp != NULL && tmp[0] != '\0' ? tmp : "/tmp");
    CHECK(mkdtemp(root) != NULL);
    snprintf(docs, sizeof docs, "%s/Docs", root);
    snprintf(sub, sizeof sub, "%s/Docs/sub", root);
    snprintf(deeper, sizeof deeper, "%s/Docs/sub/deeper", root);
    snprintf(flat, sizeof flat, "%s/Docs/flat", root);
    snprintf(aside, sizeof aside, "%s/aside", root);
    snprintf(outside, sizeof outside, "%s/Outside", root);
    CHECK(mkdir(docs, 0755) == 0 && mkdir(sub, 0755) == 0 && mkdir(deeper, 0755) == 0);
    snprintf(path, sizeof path, "%s/a.txt", docs);
    write_file(path, "hello", 5);
    snprintf(path, sizeof path, "%s/c.txt", deeper);
    write_file(path, "in", 2);
    snprintf(path, sizeof path, "%s/e.txt", sub);
    write_file(path, "inside", 6);
    snprintf(path, sizeof path, "%s/z.txt", sub);
    write_file(path, "last", 4);
    /* Outside, the same names and sizes. */
    snprintf(path, sizeof path, "%s/deeper", outside);
    CHECK(mkdir(outside, 0755) == 0 && mkdir(path, 0755) == 0);
    snprintf(path, sizeof path, "%s/deeper/c.txt", outside);
    write_file(path, "XX", 2);
    snprintf(path, sizeof path, "%s/e.txt", outside);
    write_file(path, "SECRET", 6);
    snprintf(path, sizeof path, "%s/z.txt", outside);
    write_file(path, "LAST", 4);
    /* And a folder with only an empty file, whose listing alone can find it swapped. */
    CHECK(mkdir(flat, 0755) == 0);
    snprintf(path, sizeof path, "%s/only.txt", flat);
    write_file(path, "", 0);
    snprintf(path, sizeof path, "%s/only.txt", outside);
    write_file(path, "OUT!", 4);

    /* Between the listing and the reading: the folder on the way to the next file, sub, ... */
    t = ts_tar_open(docs, "Docs", -1, &err, &where);
    CHECK(t != NULL && err == 0);
    if (t != NULL) {
        swap_folder(sub, aside, outside);
        CHECK(read_into(t, out, sizeof out, &have) == -1 && errno == ELOOP);
        CHECK_STR(ts_tar_failed(t), sub);
        CHECK(!holds(out, have, "XX") && !holds(out, have, "SECRET") && !holds(out, have, "LAST"));
        CHECK(holds(out, have, "hello"));
        ts_tar_free(t);
        unswap_folder(sub, aside);
    }
    /* ... and the one holding it, deeper. */
    t = ts_tar_open(docs, "Docs", -1, &err, &where);
    CHECK(t != NULL && err == 0);
    if (t != NULL) {
        snprintf(path, sizeof path, "%s/deeper", outside);
        swap_folder(deeper, aside, path);
        CHECK(read_into(t, out, sizeof out, &have) == -1 && errno == ELOOP);
        CHECK_STR(ts_tar_failed(t), deeper);
        CHECK(!holds(out, have, "XX"));
        ts_tar_free(t);
        unswap_folder(deeper, aside);
    }

    /* During the listing: sub, once it's found a folder and before it's listed; ... */
    swap_on = "Docs/sub/";
    swap_then = swap_link;
    swap_from = sub;
    swap_aside = aside;
    swap_to = outside;
    CHECK(ts_tar_open(docs, "Docs", -1, &err, &where) == NULL && err == ELOOP);
    CHECK(swap_on == NULL);
    CHECK_STR(where, sub);
    free(where);
    unswap_folder(sub, aside);
    /* sub again, on the way to deeper, before deeper is listed; ... */
    swap_on = "Docs/sub/deeper/";
    CHECK(ts_tar_open(docs, "Docs", -1, &err, &where) == NULL && err == ELOOP);
    CHECK(swap_on == NULL);
    CHECK_STR(where, sub);
    free(where);
    unswap_folder(sub, aside);
    /* and sub while deeper is listed, before the rest of sub is. */
    swap_on = "c.txt";
    CHECK(ts_tar_open(docs, "Docs", -1, &err, &where) == NULL && err == ELOOP);
    CHECK(swap_on == NULL);
    CHECK_STR(where, sub);
    free(where);
    unswap_folder(sub, aside);
    /* and flat while it's listed, though nothing under it is read after. */
    swap_on = "only.txt";
    swap_from = flat;
    CHECK(ts_tar_open(docs, "Docs", -1, &err, &where) == NULL && err == ELOOP);
    CHECK(swap_on == NULL);
    CHECK_STR(where, flat);
    free(where);
    unswap_folder(flat, aside);
    /* and a folder between one entry and the next: links, after its link l, before m.txt. */
    {
        char links[310], target[334];

        snprintf(links, sizeof links, "%s/links", docs);
        CHECK(mkdir(links, 0755) == 0);
        memset(target, 'x', sizeof target - 1);
        target[sizeof target - 1] = '\0';
        snprintf(path, sizeof path, "%s/l", links);
        CHECK(symlink(target, path) == 0);
        snprintf(path, sizeof path, "%s/m.txt", links);
        write_file(path, "", 0);
        snprintf(path, sizeof path, "%s/l", outside);
        CHECK(symlink(target, path) == 0);
        snprintf(path, sizeof path, "%s/m.txt", outside);
        write_file(path, "MMMM", 4);
        swap_on_size = sizeof target;
        swap_from = links;
        CHECK(ts_tar_open(docs, "Docs", -1, &err, &where) == NULL && err == ELOOP);
        CHECK(swap_on_size == 0);
        CHECK_STR(where, links);
        free(where);
        unswap_folder(links, aside);
        swap_on_size = 0;
        CHECK(nftw(links, remove_entry, 16, FTW_DEPTH | FTW_PHYS) == 0);
    }
    swap_from = sub;
    swap_on = NULL;

    /* Unswapped, it's all read. */
    t = ts_tar_open(docs, "Docs", -1, &err, &where);
    CHECK(t != NULL && err == 0);
    if (t != NULL) {
        CHECK(read_into(t, out, sizeof out, &have) == 0 && have == ts_tar_size(t));
        CHECK(holds(out, have, "inside") && !holds(out, have, "SECRET"));
        ts_tar_free(t);
    }

    /* What isn't a swap fails as it did: a folder gone while it's listed names its first entry,
     * ENOENT, ... */
    swap_on = "only.txt";
    swap_then = swap_away;
    swap_from = flat;
    CHECK(ts_tar_open(docs, "Docs", -1, &err, &where) == NULL && err == ENOENT);
    CHECK(swap_on == NULL);
    snprintf(path, sizeof path, "%s/only.txt", flat);
    CHECK_STR(where, path);
    free(where);
    CHECK(rename(aside, flat) == 0);
    swap_from = sub;
    /* ... as does one on the way to a folder listed, ... */
    swap_on = "c.txt";
    CHECK(ts_tar_open(docs, "Docs", -1, &err, &where) == NULL && err == ENOENT);
    CHECK(swap_on == NULL);
    snprintf(path, sizeof path, "%s/c.txt", deeper);
    CHECK_STR(where, path);
    free(where);
    CHECK(rename(aside, sub) == 0);
    if (geteuid() != 0) {
        /* ... one that can still be searched, not read, is listed through, ... */
        swap_on = "c.txt";
        swap_then = swap_search_only;
        t = ts_tar_open(docs, "Docs", -1, &err, &where);
        CHECK(t != NULL && err == 0 && swap_on == NULL);
        if (t != NULL) {
            CHECK(read_into(t, out, sizeof out, &have) == 0 && have == ts_tar_size(t));
            ts_tar_free(t);
        }
        CHECK(chmod(sub, 0755) == 0);
        /* ... one that can't be searched names that folder's first entry, EACCES, ... */
        swap_on = "c.txt";
        swap_then = swap_closed;
        CHECK(ts_tar_open(docs, "Docs", -1, &err, &where) == NULL && err == EACCES);
        CHECK(swap_on == NULL);
        CHECK_STR(where, path);
        free(where);
        CHECK(chmod(sub, 0755) == 0);
    }
    swap_on = NULL;
    /* ... a folder on the way gone since the listing names the file, ENOENT, ... */
    t = ts_tar_open(docs, "Docs", -1, &err, &where);
    CHECK(t != NULL && err == 0);
    if (t != NULL) {
        CHECK(rename(sub, aside) == 0);
        CHECK(read_into(t, out, sizeof out, &have) == -1 && errno == ENOENT);
        snprintf(path, sizeof path, "%s/c.txt", deeper);
        CHECK_STR(ts_tar_failed(t), path);
        ts_tar_free(t);
        CHECK(rename(aside, sub) == 0);
    }
    /* ... and one that became a file names the file, ENOTDIR. */
    t = ts_tar_open(docs, "Docs", -1, &err, &where);
    CHECK(t != NULL && err == 0);
    if (t != NULL) {
        CHECK(rename(sub, aside) == 0);
        write_file(sub, "file", 4);
        CHECK(read_into(t, out, sizeof out, &have) == -1 && errno == ENOTDIR);
        snprintf(path, sizeof path, "%s/c.txt", deeper);
        CHECK_STR(ts_tar_failed(t), path);
        ts_tar_free(t);
        CHECK(unlink(sub) == 0 && rename(aside, sub) == 0);
    }
    if (geteuid() != 0) {
        /* A folder on the way that can be searched, but no longer read, is read through, ... */
        t = ts_tar_open(docs, "Docs", -1, &err, &where);
        CHECK(t != NULL && err == 0);
        if (t != NULL) {
            CHECK(chmod(sub, 0100) == 0);
            CHECK(read_into(t, out, sizeof out, &have) == 0 && have == ts_tar_size(t));
            CHECK(ts_tar_failed(t) == NULL && holds(out, have, "inside"));
            ts_tar_free(t);
            CHECK(chmod(sub, 0755) == 0);
        }
        /* ... and one that can be read but not searched is sent empty, or fails on its first
         * entry, EACCES, named. */
        snprintf(ro, sizeof ro, "%s/ro", docs);
        CHECK(mkdir(ro, 0755) == 0 && chmod(ro, 0400) == 0);
        t = ts_tar_open(docs, "Docs", -1, &err, &where);
        CHECK(t != NULL && err == 0 && where == NULL);
        if (t != NULL) {
            CHECK(read_into(t, out, sizeof out, &have) == 0 && have == ts_tar_size(t));
            ts_tar_free(t);
        }
        snprintf(path, sizeof path, "%s/x.txt", ro);
        CHECK(chmod(ro, 0700) == 0);
        write_file(path, "x", 1);
        CHECK(chmod(ro, 0400) == 0);
        CHECK(ts_tar_open(docs, "Docs", -1, &err, &where) == NULL && err == EACCES);
        CHECK_STR(where, path);
        free(where);
        CHECK(chmod(ro, 0700) == 0);
    }
    CHECK(nftw(root, remove_entry, 16, FTW_DEPTH | FTW_PHYS) == 0);
}

/*
 * A folder 200 deep, each folder listed again after the one in it, is read under an open-file
 * limit 3 above the descriptors open now, since the archive keeps at most 3 open at once. And an
 * entry whose path here is PATH_MAX bytes or more fails it, ENAMETOOLONG, named, as lstat would.
 */
static void test_tar_deep(void)
{
    const char *tmp = getenv("TMPDIR");
    char root[256], path[8192], name[201], buf[4096];
    struct rlimit old, low;
    char *where = NULL;
    ts_tar *t;
    int err = 0, highest = -1;
    size_t len;

    snprintf(root, sizeof root, "%s/tailspin-tar-deep-XXXXXX", tmp != NULL && tmp[0] != '\0' ? tmp : "/tmp");
    CHECK(mkdtemp(root) != NULL);
    len = strlen(root);
    memcpy(path, root, len + 1);
    for (int i = 0; i < 200; i++) {
        memcpy(path + len, "/z", 3);
        write_file(path, "z", 1);
        memcpy(path + len, "/d", 3);
        len += 2;
        CHECK(mkdir(path, 0755) == 0);
    }

    CHECK(getrlimit(RLIMIT_NOFILE, &old) == 0);
    for (int fd = 0; fd < 65536 && (rlim_t)fd < old.rlim_cur; fd++) {
        if (fcntl(fd, F_GETFD) != -1)
            highest = fd;
    }
    low = old;
    low.rlim_cur = (rlim_t)highest + 1 + 3;
    CHECK(setrlimit(RLIMIT_NOFILE, &low) == 0);
    t = ts_tar_open(root, "Deep", -1, &err, &where);
    CHECK(t != NULL && err == 0 && where == NULL);
    free(where);
    where = NULL;
    if (t != NULL) {
        uint64_t total = 0;
        ssize_t got;

        while ((got = ts_tar_read(t, buf, sizeof buf)) > 0)
            total += (uint64_t)got;
        CHECK(got == 0 && total == ts_tar_size(t) && ts_tar_failed(t) == NULL);
        /* Each of the 200 folders, files and the top: 401 entries, each a header at least. */
        CHECK(total >= 401 * 512);
        ts_tar_free(t);
    }
    CHECK(setrlimit(RLIMIT_NOFILE, &old) == 0);
    CHECK(nftw(root, remove_entry, 16, FTW_DEPTH | FTW_PHYS) == 0);

    /* Each name 200 bytes, till the path's PATH_MAX or more. */
    {
        int fds[32], levels = 0;

        snprintf(root, sizeof root, "%s/tailspin-tar-long-XXXXXX", tmp != NULL && tmp[0] != '\0' ? tmp : "/tmp");
        CHECK(mkdtemp(root) != NULL);
        memset(name, 'n', 200);
        name[200] = '\0';
        len = strlen(root);
        memcpy(path, root, len + 1);
        fds[0] = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        CHECK(fds[0] >= 0);
        while (fds[levels] >= 0 && len < PATH_MAX && levels < 31) {
            CHECK(mkdirat(fds[levels], name, 0755) == 0);
            fds[levels + 1] = openat(fds[levels], name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            CHECK(fds[levels + 1] >= 0);
            levels++;
            path[len] = '/';
            memcpy(path + len + 1, name, 201);
            len += 201;
        }
        CHECK(len >= PATH_MAX && ts_tar_open(root, "Long", -1, &err, &where) == NULL &&
              err == ENAMETOOLONG);
        CHECK_STR(where, path);
        free(where);
        for (int i = levels; i > 0; i--) {
            if (fds[i] >= 0)
                close(fds[i]);
            CHECK(unlinkat(fds[i - 1], name, AT_REMOVEDIR) == 0);
        }
        if (fds[0] >= 0)
            close(fds[0]);
        CHECK(rmdir(root) == 0);
    }
}

/* Copy Command's text, its allocations failing in turn: nothing, rather than a command cut short. */
static void test_ssh_text_out_of_memory(void)
{
    size_t made = 0;

    for (size_t n = 0; n == 0 || n <= made; n++) {
        char *text;

        alloc_calls = 0;
        alloc_fail_at = n == 0 ? SIZE_MAX : n;
        text = ts_ssh_command_text("Alex Example", "laptop.example-tailnet.ts.net");
        alloc_fail_at = 0;
        if (n == 0) {
            made = alloc_calls;
            CHECK(text != NULL && made > 0);
        } else {
            CHECK(text == NULL);
        }
        free(text);
    }
}

/* One of the formats test_snprintf_failure tries, with each snprintf it makes failing in turn. */
static void format_case(int f, char *buf, size_t size)
{
    switch (f) {
    case 0:
        ts_format_bytes(512, buf, size);
        break;
    case 1:
        ts_format_bytes(1500, buf, size);
        break;
    case 2:
        ts_format_rate(1500, buf, size);
        break;
    case 3:
        ts_format_ago(TS_TIME_NONE, 1000, buf, size);
        break;
    case 4:
        ts_format_ago(1000, 1000, buf, size);
        break;
    case 5:
        ts_format_ago(0, 120, buf, size);
        break;
    case 6:
        ts_format_ago(0, 3 * 3600, buf, size);
        break;
    default:
        ts_format_ago(0, 3 * 86400, buf, size);
        break;
    }
}

/*
 * Each snprintf a format makes failing in turn, alone, as C lets it: it gives "", never reading
 * what snprintf left in its buffer, which AddressSanitizer would catch, the rate too when the
 * size's fails; and writes nothing for a size of 0. A share's name that needs a number takes none
 * of snprintf.
 */
static void test_snprintf_failure(void)
{
    static const char *const texts[] = {"512 B",       "1.5 kB",        "1.5 kB/s",
                                        "Never",       "Just now",      "2 minutes ago",
                                        "3 hours ago", "3 days ago"};
    const size_t sizes[] = {0, 1, 2, TS_FORMAT_SIZE};
    char buf[TS_FORMAT_SIZE], *name;
    ts_drive_shares taken;

    for (int f = 0; f < (int)(sizeof texts / sizeof texts[0]); f++) {
        size_t made = 0;

        for (size_t n = 0; n == 0 || n <= made; n++) {
            for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
                memset(buf, 'x', sizeof buf);
                snprintf_calls = 0;
                snprintf_fail_at = n == 0 ? SIZE_MAX : n;
                format_case(f, buf, sizes[i]);
                snprintf_fail_at = 0;
                if (sizes[i] == 0) {
                    CHECK(buf[0] == 'x'); /* nothing written */
                } else if (n == 0 && sizes[i] == sizeof buf) {
                    made = snprintf_calls;
                    CHECK_STR(buf, texts[f]);
                } else if (n > 0) {
                    CHECK(buf[0] == '\0');
                }
            }
        }
        CHECK(made == (f == 2 ? 2u : 1u));
    }
    CHECK(parse_drive("[{\"name\":\"docs\"}]", &taken));
    snprintf_calls = 0;
    snprintf_fail_at = SIZE_MAX;
    name = ts_drive_name_for_folder("Docs", &taken);
    snprintf_fail_at = 0;
    CHECK_STR(name, "docs (2)");
    CHECK(snprintf_calls == 0);
    free(name);
    ts_drive_shares_clear(&taken);
}

/*
 * The connection's and the traffic's texts, each snprintf they make failing in turn, alone: they
 * never read what snprintf left in its buffer, which AddressSanitizer would catch, and what they
 * give holds none of the 'x's the wrapper leaves there; a size of 0 gets nothing written.
 */
static void test_snprintf_failure_texts(void)
{
    const size_t sizes[] = {0, 1, 2, 160};
    ts_traffic_hour busy = {.end = SECONDS(300), .since = 0, .rx_total = 5000, .tx_total = 2000,
                            .rx_peak = 100, .tx_peak = 50, .have_now = true, .rx_now = 10,
                            .tx_now = 5};
    ts_traffic_hour quiet = {.end = SECONDS(300), .since = 0};
    const ts_traffic_hour *hours[] = {&busy, &quiet};
    char buf[160];
    ts_status s;

    load_status(&s);
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        memset(buf, 'x', sizeof buf);
        snprintf_calls = 0;
        snprintf_fail_at = 1;
        ts_peer_describe_connection(peer(&s, "nLaptop2CNTRL"), buf, sizes[i]);
        snprintf_fail_at = 0;
        CHECK(sizes[i] == 0 ? buf[0] == 'x' && snprintf_calls == 0 : buf[0] == '\0');
        memset(buf, 'x', sizeof buf);
        snprintf_calls = 0;
        snprintf_fail_at = 1;
        ts_traffic_format_scale(5000, buf, sizes[i]);
        snprintf_fail_at = 0;
        CHECK(sizes[i] == 0 ? buf[0] == 'x' : buf[0] == '\0');
    }
    ts_status_clear(&s);
    for (size_t h = 0; h < sizeof hours / sizeof hours[0]; h++) {
        size_t made;
        char *text;

        snprintf_calls = 0;
        snprintf_fail_at = SIZE_MAX;
        text = ts_traffic_describe(hours[h]);
        snprintf_fail_at = 0;
        made = snprintf_calls;
        CHECK(text != NULL && strchr(text, 'x') == NULL && made >= 2);
        free(text);
        for (size_t n = 1; n <= made; n++) {
            snprintf_calls = 0;
            snprintf_fail_at = n;
            text = ts_traffic_describe(hours[h]);
            snprintf_fail_at = 0;
            CHECK(text != NULL && strchr(text, 'x') == NULL);
            free(text);
        }
    }
}

/* A history whose room is full: seven devices, then the laptop, as many as its first room for
 * devices holds, the laptop with eight samples, as many as its first room for samples holds, its
 * counters climbing, so that no sample is idle. */
static ts_traffic *full_history(void)
{
    ts_traffic *t = ts_traffic_new();

    for (int i = 0; i < 7; i++) {
        char id[16];

        snprintf(id, sizeof id, "n%d", i);
        CHECK(ts_traffic_sample(t, id, SECONDS(1000), 100, 100));
    }
    for (int i = 0; i < 8; i++)
        CHECK(ts_traffic_sample(t, "nLaptop", SECONDS(1000 + i), 1000 * i, 500 * i));
    return t;
}

/* Whether two histories give the same hour of a device, and say alike whether they have it. */
static bool same_hour(const ts_traffic *a, const ts_traffic *b, const char *id)
{
    ts_traffic_hour x, y;
    bool in_a = ts_traffic_get_hour(a, id, &x), in_b = ts_traffic_get_hour(b, id, &y);

    return in_a == in_b && x.end == y.end && x.n_slices == y.n_slices && x.since == y.since &&
           memcmp(x.slices, y.slices, x.n_slices * sizeof x.slices[0]) == 0 &&
           x.rx_total == y.rx_total && x.tx_total == y.tx_total && x.rx_peak == y.rx_peak &&
           x.tx_peak == y.tx_peak && x.have_now == y.have_now && x.rx_now == y.rx_now &&
           x.tx_now == y.tx_now;
}

/*
 * A sample memory can't hold, each of its allocations failing in turn: a new device's, room for
 * one more device, its ID and room for its samples; an old one's, room for one more sample. It's
 * left out, and every device's samples are as they were, now becoming the latest read's time
 * unless a later read came, as after a read at now that listed no device; a new device stays,
 * without samples, only when its samples' room failed. The next sample is taken all the same.
 */
static void test_traffic_out_of_memory(void)
{
    /* A new device's sample after the latest read, at 1007 seconds, and before it; an old one's. */
    static const struct {
        const char *id;
        int64_t now;
        size_t allocations;
    } cases[] = {
        {"nRouter", SECONDS(1008), 3},
        {"nRouter", SECONDS(1005), 3},
        {"nLaptop", SECONDS(1008), 1},
    };
    ts_status none;

    memset(&none, 0, sizeof none);
    for (size_t c = 0; c < sizeof cases / sizeof cases[0]; c++) {
        const char *id = cases[c].id;
        int64_t now = cases[c].now, latest = now > SECONDS(1007) ? now : SECONDS(1007);
        size_t made = 0;

        for (size_t n = 0; n == 0 || n <= made; n++) {
            ts_traffic *t = full_history(), *want = full_history();
            ts_traffic_hour hour;
            bool sampled;

            alloc_calls = 0;
            alloc_fail_at = n == 0 ? SIZE_MAX : n;
            sampled = ts_traffic_sample(t, id, now, 9000, 4500);
            alloc_fail_at = 0;
            if (n == 0) {
                made = alloc_calls;
                CHECK(sampled && made == cases[c].allocations);
            } else {
                CHECK(!sampled);
                CHECK(ts_traffic_read_status(want, &none, now));
                CHECK(same_hour(t, want, "nLaptop") && same_hour(t, want, "n0"));
                if (cases[c].allocations == 3) {
                    CHECK(ts_traffic_get_hour(t, id, &hour) == (n == made));
                    CHECK(hour.end == latest && hour.since == hour.end && hour.rx_total == 0 &&
                          hour.tx_total == 0 && !hour.have_now);
                }
                CHECK(ts_traffic_sample(t, id, SECONDS(1009), 9000, 4500));
            }
            ts_traffic_free(t);
            ts_traffic_free(want);
        }
    }
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0); /* keep stdout in step with stderr in logs */
    if (argc != 2) {
        fprintf(stderr, "usage: %s FIXTURES_DIR\n", argv[0]);
        return 2;
    }
    fixtures = argv[1];
    test_json_valid();
    test_json_invalid();
    test_json_depth();
    test_json_tokens();
    test_json_access();
    test_json_strings();
    test_utf8_exhaustive();
    test_strbuf();
    test_http_build();
    test_http_parse();
    test_addr();
    test_describe_failure();
    test_describe_failure_text();
    test_time();
    test_format();
    test_status_fixture();
    test_status_lists_first();
    test_connection();
    test_route_approval();
    test_status_variants();
    test_status_owners();
    test_prefs();
    test_suggestion();
    test_suggestion_due();
    test_auto_exit_node();
    test_prefixes();
    test_prefix_contains();
    test_prefixes_cover();
    test_routes();
    test_exit_locked_routes();
    test_admin_console();
    test_control_url();
    test_logged_in();
    test_status_debug_line();
    test_notices();
    test_profiles();
    test_is_mullvad();
    test_mullvad_fixture();
    test_mullvad_list();
    test_mullvad_names_and_codes();
    test_sidebar();
    test_sidebar_recommended();
    test_sidebar_services();
    test_sidebar_pins();
    test_sidebar_recommended_pins();
    test_sidebar_groups_fixture();
    test_sidebar_groups();
    test_sidebar_groups_scale();
    test_pins();
    test_peer_path();
    test_watch_listed();
    test_watch();
    test_watch_due();
    test_watch_idle();
    test_services_fixture();
    test_services_variants();
    test_services_many();
    test_service_dns_name();
    test_service_hosts();
    test_route_is_tailscale_address();
    test_services_fixture_hosts();
    test_http_head();
    test_taildrop_target();
    test_taildrop_paths();
    test_taildrop_send_name();
    test_taildrop_access_denied();
    test_taildrop_waiting();
    test_status_taildrop();
    test_tar();
    test_stun();
    test_derp_map();
    test_netcheck_helpers();
    test_route_files();
    test_relay();
    test_ping_path();
    test_ping_seconds();
    test_ping_parse();
    test_policy_names();
    test_policy_get();
    test_daemon_policy();
    test_policy_item_state();
    test_traffic_sampling();
    test_traffic_slices();
    test_traffic_burst();
    test_traffic_now();
    test_traffic_short_slices();
    test_traffic_gaps();
    test_traffic_resets();
    test_traffic_times();
    test_traffic_devices();
    test_traffic_mullvad();
    test_traffic_describe();
    test_network_keys();
    test_netrule_decide();
    test_netrule_exit_node_changed();
    test_serve_fixture();
    test_serve_variants();
    test_serve_malformed();
    test_serve_share();
    test_serve_stop();
    test_serve_stop_since();
    test_share_link();
    test_share_allowed();
    test_status_caps();
    test_ssh_status();
    test_ssh_host();
    test_ssh_user();
    test_ssh_command();
    test_ssh_command_text();
    test_http_etag();
    test_drive_shares();
    test_drive_names();
    test_drive_folder_names();
    test_drive_bodies();
    test_drive_uri();
    test_drive_out_of_memory();
    test_tar_read_out_of_memory();
    test_tar_swapped_folder();
    test_tar_deep();
    test_ssh_text_out_of_memory();
    test_snprintf_failure();
    test_snprintf_failure_texts();
    test_traffic_out_of_memory();
    test_ipnbus_reader();
    test_notify_parse();
    test_notify_reads();
    test_fields();
    test_reads_out_of_memory();
    return check_report("unit");
}
