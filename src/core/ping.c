#include "ping.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "strbuf.h"

/* The digits of a number kept, 19 at most: more can't change its microseconds. */
#define MANTISSA_CAP 1000000000000000000ULL /* 10^18: one digit more still fits 64 bits */
/* The longest number read as seconds: Go writes a float64 in 24 characters at most. */
#define MAX_NUMBER_LEN 256
/* Where an exponent stops counting: far past where the number is too long, or rounds to 0. */
#define EXPONENT_CAP 1000000

char *ts_ping_path(const char *ip)
{
    unsigned char addr[sizeof(struct in6_addr)];
    ts_strbuf b;

    if (ip == NULL || inet_pton(strchr(ip, ':') != NULL ? AF_INET6 : AF_INET, ip, addr) != 1)
        return NULL;
    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, "/localapi/v0/ping?ip=");
    for (const char *p = ip; *p != '\0'; p++)
        ts_strbuf_append(&b, *p == ':' ? "%3A" : p, *p == ':' ? 3 : 1);
    ts_strbuf_append_str(&b, "&size=0&type=disco");
    return ts_strbuf_finish(&b, NULL);
}

static bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

/* Takes digit d into the number mantissa * 10^*exp10, as the next one after its point. */
static void take_digit(uint64_t *mantissa, int64_t *exp10, int *dropped, int d, bool fraction)
{
    if (*mantissa < MANTISSA_CAP) {
        *mantissa = *mantissa * 10 + (uint64_t)d;
        if (fraction)
            (*exp10)--;
        return;
    }
    if (*dropped < 0) /* the first digit past the 19th: what rounding needs of the rest */
        *dropped = d;
    if (!fraction)
        (*exp10)++;
}

bool ts_ping_parse_seconds(const char *s, size_t n, int64_t max_us, int64_t *out_us)
{
    uint64_t mantissa = 0, divisor = 1, q, r;
    int64_t exp10 = 6; /* the number is mantissa * 10^exp10 microseconds, and the digits dropped */
    int64_t e = 0;
    int dropped = -1; /* the first digit dropped, -1 for none */
    bool negative = false, exp_negative = false;
    size_t k = 0, from;

    if (max_us < 0 || n > MAX_NUMBER_LEN)
        return false;
    if (k < n && s[k] == '-') {
        negative = true;
        k++;
    }
    from = k;
    if (k < n && s[k] == '0') {
        k++;
    } else {
        for (; k < n && is_digit(s[k]); k++)
            take_digit(&mantissa, &exp10, &dropped, s[k] - '0', false);
    }
    if (k == from)
        return false;
    if (k < n && s[k] == '.') {
        from = ++k;
        for (; k < n && is_digit(s[k]); k++)
            take_digit(&mantissa, &exp10, &dropped, s[k] - '0', true);
        if (k == from)
            return false;
    }
    if (k < n && (s[k] == 'e' || s[k] == 'E')) {
        k++;
        if (k < n && (s[k] == '+' || s[k] == '-'))
            exp_negative = s[k++] == '-';
        from = k;
        for (; k < n && is_digit(s[k]); k++) {
            if (e < EXPONENT_CAP)
                e = e * 10 + (s[k] - '0');
        }
        if (k == from)
            return false;
    }
    if (k != n)
        return false;
    if (mantissa == 0) { /* -0 too */
        *out_us = 0;
        return true;
    }
    if (negative)
        return false;
    exp10 += exp_negative ? -e : e;
    if (exp10 > 0) {
        /* Ends within 19 rounds, the mantissa being 1 or more. With digits dropped, it's 10^18
         * or more, so too large: they needn't count. */
        for (int64_t i = 0; i < exp10; i++) {
            if (mantissa > (uint64_t)max_us / 10)
                return false;
            mantissa *= 10;
        }
    } else if (exp10 == 0) {
        if (dropped >= 5) /* half up: the first digit dropped is the tenths */
            mantissa++;
    } else if (exp10 < -19) {
        mantissa = 0; /* less than 10^19 tenths of a microsecond, divided by 10^20 or more */
    } else {
        /* The digits kept go to the tenths at least: those dropped can't make a half. */
        for (int64_t i = exp10; i < 0; i++)
            divisor *= 10;
        q = mantissa / divisor;
        r = mantissa % divisor;
        mantissa = r >= divisor - r ? q + 1 : q; /* half up */
    }
    if (mantissa > (uint64_t)max_us)
        return false;
    *out_us = (int64_t)mantissa;
    return true;
}

void ts_ping_result_clear(ts_ping_result *r)
{
    free(r->err);
    free(r->endpoint);
    free(r->derp_code);
    memset(r, 0, sizeof *r);
}

/* A string member: "" when it's missing or null; false if it's of another type, holds U+0000,
 * or memory runs out. */
static bool get_string(const ts_json_doc *doc, const char *key, char **out)
{
    size_t i = ts_json_object_get(doc, 0, key);

    if (i == TS_JSON_NONE || ts_json_type_at(doc, i) == TS_JSON_NULL)
        *out = strdup("");
    else if (ts_json_type_at(doc, i) == TS_JSON_STRING)
        *out = ts_json_get_string(doc, i);
    else
        *out = NULL;
    return *out != NULL;
}

/* A boolean member: false when it's missing or null; false too if it's of another type. */
static bool get_bool(const ts_json_doc *doc, const char *key, bool *out)
{
    size_t i = ts_json_object_get(doc, 0, key);

    *out = false;
    return i == TS_JSON_NONE || ts_json_type_at(doc, i) == TS_JSON_NULL ||
           ts_json_get_bool(doc, i, out);
}

/* DERPRegionID: 0 when it's missing or null; false unless it's an integer of 0 or more. */
static bool get_region(const ts_json_doc *doc, int64_t *out)
{
    size_t i = ts_json_object_get(doc, 0, "DERPRegionID");

    *out = 0;
    if (i == TS_JSON_NONE || ts_json_type_at(doc, i) == TS_JSON_NULL)
        return true;
    return ts_json_get_int64(doc, i, out) && *out >= 0;
}

static bool get_latency(const ts_json_doc *doc, int64_t *out)
{
    size_t i = ts_json_object_get(doc, 0, "LatencySeconds");
    const ts_json_token *t;

    if (ts_json_type_at(doc, i) != TS_JSON_NUMBER)
        return false;
    t = &doc->tokens[i];
    return ts_ping_parse_seconds(doc->src + t->start, t->end - t->start, TS_PING_MAX_LATENCY_US,
                                 out);
}

bool ts_ping_parse(const char *json, size_t len, ts_ping_result *out)
{
    ts_json_doc doc;
    char *endpoint = NULL, *peer_relay = NULL, *code = NULL;
    int64_t region = 0;
    bool ok;

    memset(out, 0, sizeof *out);
    if (ts_json_parse(&doc, json, len) != TS_JSON_OK)
        return false;
    ok = ts_json_type_at(&doc, 0) == TS_JSON_OBJECT && get_string(&doc, "Err", &out->err) &&
         get_bool(&doc, "IsLocalIP", &out->local_ip);
    /* A reply has a latency and a way it came; an answer saying why there's none needn't. */
    if (ok && out->err[0] == '\0')
        ok = get_latency(&doc, &out->latency_us) && get_string(&doc, "Endpoint", &endpoint) &&
             get_string(&doc, "PeerRelay", &peer_relay) &&
             get_string(&doc, "DERPRegionCode", &code) && get_region(&doc, &region);
    if (ok) {
        /* As tailscale ping tells it: a peer relay, else a DERP region, else the endpoint. */
        if (peer_relay != NULL && peer_relay[0] != '\0') {
            out->via = TS_PING_VIA_PEER_RELAY;
            out->endpoint = peer_relay;
            peer_relay = NULL;
        } else if (region > 0) {
            out->via = TS_PING_VIA_DERP;
            out->derp_region = region;
            out->derp_code = code;
            code = NULL;
        } else if (endpoint != NULL && endpoint[0] != '\0') {
            out->via = TS_PING_VIA_DIRECT;
            out->endpoint = endpoint;
            endpoint = NULL;
        }
        if (out->endpoint == NULL)
            out->endpoint = strdup("");
        if (out->derp_code == NULL)
            out->derp_code = strdup("");
        ok = out->endpoint != NULL && out->derp_code != NULL;
    }
    free(endpoint);
    free(peer_relay);
    free(code);
    ts_json_free(&doc);
    if (!ok)
        ts_ping_result_clear(out);
    return ok;
}
