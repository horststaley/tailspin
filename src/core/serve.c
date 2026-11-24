#include "serve.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fields.h"
#include "json.h"
#include "strbuf.h"
#include "suggest.h"

const uint16_t ts_serve_ports[TS_SERVE_N_PORTS] = {443, 8443, 10000};

/* The capability that lists the ports Funnel can take, before "?ports=". */
#define FUNNEL_PORTS_CAP "https://tailscale.com/cap/funnel-ports"
/* The tailnet's warnings that tailscaled's command before 1.48 went by: HTTPS certificates are
 * off; Funnel isn't turned on. */
#define WARN_NO_HTTPS_CAP "https://tailscale.com/cap/warn-funnel-no-https"
#define WARN_NO_INVITE_CAP "https://tailscale.com/cap/warn-funnel-no-invite"

#define MAX_PORT 65535u

/* A web handler's fields, in the order tailscaled serves the first of them that's set. */
static const char *const handler_fields[] = {"Text", "Redirect", "Path", "Proxy"};
static const ts_share_kind handler_kinds[] = {TS_SHARE_TEXT, TS_SHARE_REDIRECT, TS_SHARE_FILES,
                                              TS_SHARE_PROXY};
#define N_HANDLER_FIELDS (sizeof handler_fields / sizeof handler_fields[0])

void ts_shares_clear(ts_shares *shares)
{
    for (size_t i = 0; i < shares->n_shares; i++) {
        free(shares->shares[i].host);
        free(shares->shares[i].mount);
        free(shares->shares[i].target);
    }
    free(shares->shares);
    free(shares->taken);
    memset(shares, 0, sizeof *shares);
}

/* What reading the configuration came to. */
typedef enum {
    READ_OK,
    READ_MALFORMED,
    READ_NOMEM,
} read_result;

/* Reads n characters as Go's strconv.ParseUint(s, 10, 16) does: decimal digits alone, leading
 * zeros or not, up to 65535. */
static bool parse_digits(const char *s, size_t n, unsigned long *out)
{
    unsigned long value = 0;

    if (n == 0)
        return false;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9')
            return false;
        value = value * 10u + (unsigned long)(s[i] - '0');
        if (value > MAX_PORT)
            return false;
    }
    *out = value;
    return true;
}

/* Reads a port as Go writes a uint16 map key: decimal digits without a leading zero, 1 to 65535. */
static bool parse_port(const char *s, size_t n, uint16_t *out)
{
    unsigned long value;

    if (n == 0 || s[0] == '0' || !parse_digits(s, n, &value))
        return false;
    *out = (uint16_t)value;
    return true;
}

/* The port of a TCP map's key token, which read_maps checked. */
static uint16_t key_port(const ts_json_doc *doc, size_t k)
{
    uint16_t port = 0;

    parse_port(doc->src + doc->tokens[k].start, doc->tokens[k].end - doc->tokens[k].start, &port);
    return port;
}

/*
 * Reads a name and port, ipn.HostPort, as Go's net.SplitHostPort does: "NAME:PORT", or
 * "[ADDR]:PORT" for an IPv6 address; the name malloc'd into *host, unless host is NULL. False when
 * it's no such thing, the name is empty, or memory runs out.
 */
static bool parse_host_port(const char *s, char **host, uint16_t *port)
{
    const char *colon, *name = s;
    size_t name_len;

    if (s[0] == '[') {
        const char *close = strchr(s, ']');

        if (close == NULL || close[1] != ':')
            return false;
        name = s + 1;
        name_len = (size_t)(close - name);
        colon = close + 1;
    } else {
        colon = strrchr(s, ':');
        if (colon == NULL || memchr(s, ':', (size_t)(colon - s)) != NULL)
            return false;
        name_len = (size_t)(colon - s);
    }
    if (name_len == 0 || memchr(name, '[', name_len) != NULL ||
        memchr(name, ']', name_len) != NULL || !parse_port(colon + 1, strlen(colon + 1), port))
        return false;
    if (host != NULL && (*host = strndup(name, name_len)) == NULL)
        return false;
    return true;
}

/* Appends "NAME:PORT", or "[NAME]:PORT" for a name with a colon, as Go's net.JoinHostPort does. */
static void append_host_port(ts_strbuf *b, const char *host, uint16_t port)
{
    char number[8];
    bool bracket = strchr(host, ':') != NULL;

    snprintf(number, sizeof number, ":%u", (unsigned)port);
    ts_strbuf_append_str(b, bracket ? "[" : "");
    ts_strbuf_append_str(b, host);
    ts_strbuf_append_str(b, bracket ? "]" : "");
    ts_strbuf_append_str(b, number);
}

static char *host_port(const char *host, uint16_t port)
{
    ts_strbuf b;

    ts_strbuf_init(&b);
    append_host_port(&b, host, port);
    return ts_strbuf_finish(&b, NULL);
}

/* A copy of string token i, malloc'd, in *out: READ_MALFORMED, with *out NULL, when i is no string
 * or holds U+0000, which Tailspin's strings can't, found before the copy is tried, so that a copy
 * that fails is for want of memory alone: READ_NOMEM. */
static read_result copy_string(const ts_json_doc *doc, size_t i, char **out)
{
    *out = NULL;
    if (ts_json_type_at(doc, i) != TS_JSON_STRING || ts_json_string_holds_nul(doc, i))
        return READ_MALFORMED;
    *out = ts_json_get_string(doc, i);
    return *out != NULL ? READ_OK : READ_NOMEM;
}

/* The key token of the member after the one whose key token is k, in the object obj: TS_JSON_NONE
 * after its last, as the token after that member's value is then the next of obj's parent. */
static size_t next_key(const ts_json_doc *doc, size_t obj, size_t k)
{
    size_t next = ts_json_skip(doc, k + 1);

    return next < doc->tokens[obj].next ? next : TS_JSON_NONE;
}

/* Whether token i is missing, or null, which Go reads as a field's zero value. */
static bool absent(const ts_json_doc *doc, size_t i)
{
    return i == TS_JSON_NONE || ts_json_type_at(doc, i) == TS_JSON_NULL;
}

/* A member's value that's a map: the object, else TS_JSON_NONE for null or none; *ok false for
 * anything else. */
static size_t map_at(const ts_json_doc *doc, size_t obj, const char *key, bool *ok)
{
    size_t value = ts_json_object_get(doc, obj, key);

    if (absent(doc, value))
        return TS_JSON_NONE;
    if (ts_json_type_at(doc, value) != TS_JSON_OBJECT)
        *ok = false;
    return value;
}

/* Whether a field is missing, null, or of the type Go reads into it: a bool, or a string. */
static bool field_is(const ts_json_doc *doc, size_t obj, const char *key, bool boolean)
{
    size_t value = ts_json_object_get(doc, obj, key);
    ts_json_type got = ts_json_type_at(doc, value);

    if (absent(doc, value))
        return true;
    return boolean ? got == TS_JSON_TRUE || got == TS_JSON_FALSE : got == TS_JSON_STRING;
}

/* A string field, malloc'd, in *out: "" when missing or null; as copy_string otherwise. */
static read_result string_field(const ts_json_doc *doc, size_t obj, const char *key, char **out)
{
    size_t value = ts_json_object_get(doc, obj, key);

    if (!absent(doc, value))
        return copy_string(doc, value, out);
    *out = strdup("");
    return *out != NULL ? READ_OK : READ_NOMEM;
}

static int compare_strings(const void *p, const void *q)
{
    return strcmp(*(char *const *)p, *(char *const *)q);
}

/* Whether the object obj names each member once, as Go writes it, and each name is one Tailspin's
 * strings hold, without U+0000; and, with host_ports, each name is a name and port. */
static read_result check_keys(const ts_json_doc *doc, size_t obj, bool host_ports)
{
    size_t count = ts_json_count(doc, obj), n = 0;
    read_result r = READ_OK;
    char **names;

    if (count == 0)
        return READ_OK;
    names = calloc(count, sizeof *names);
    if (names == NULL)
        return READ_NOMEM;
    for (size_t k = ts_json_first(doc, obj); r == READ_OK && n < count && k != TS_JSON_NONE;
         k = next_key(doc, obj, k)) {
        uint16_t port;

        if ((r = copy_string(doc, k, &names[n])) != READ_OK)
            break;
        if (host_ports && !parse_host_port(names[n], NULL, &port))
            r = READ_MALFORMED;
        n++;
    }
    if (r == READ_OK) {
        qsort(names, n, sizeof *names, compare_strings);
        for (size_t i = 1; r == READ_OK && i < n; i++) {
            if (strcmp(names[i - 1], names[i]) == 0)
                r = READ_MALFORMED;
        }
    }
    for (size_t i = 0; i < n; i++)
        free(names[i]);
    free(names);
    return r;
}

/* One configuration's maps, the background one or a terminal's: TS_JSON_NONE for each it lacks. */
typedef struct {
    size_t tcp;    /* port -> ipn.TCPPortHandler */
    size_t web;    /* "NAME:PORT" -> ipn.WebServerConfig */
    size_t funnel; /* "NAME:PORT" -> whether Funnel reaches it */
} config_maps;

/* Checks a web server's configuration: its handlers, by path, each with string fields. */
static read_result check_web_server(const ts_json_doc *doc, size_t server)
{
    bool ok = true;
    size_t handlers;
    read_result r;

    if (absent(doc, server))
        return READ_OK;
    if (ts_json_type_at(doc, server) != TS_JSON_OBJECT)
        return READ_MALFORMED;
    if ((r = check_keys(doc, server, false)) != READ_OK)
        return r;
    handlers = map_at(doc, server, "Handlers", &ok);
    if (!ok)
        return READ_MALFORMED;
    if (handlers == TS_JSON_NONE)
        return READ_OK;
    r = check_keys(doc, handlers, false);
    for (size_t k = ts_json_first(doc, handlers); r == READ_OK && k != TS_JSON_NONE;
         k = next_key(doc, handlers, k)) {
        if (absent(doc, k + 1))
            continue;
        if (ts_json_type_at(doc, k + 1) != TS_JSON_OBJECT)
            return READ_MALFORMED;
        if ((r = check_keys(doc, k + 1, false)) != READ_OK)
            return r;
        for (size_t i = 0; i < N_HANDLER_FIELDS; i++) {
            if (!field_is(doc, k + 1, handler_fields[i], false))
                return READ_MALFORMED;
        }
    }
    return r;
}

/* Reads a configuration object's maps, checking every member is what Go reads it as. */
static read_result read_maps(const ts_json_doc *doc, size_t obj, config_maps *maps)
{
    bool ok = true;
    read_result r;

    maps->tcp = maps->web = maps->funnel = TS_JSON_NONE;
    if (absent(doc, obj))
        return READ_OK;
    if (ts_json_type_at(doc, obj) != TS_JSON_OBJECT)
        return READ_MALFORMED;
    if ((r = check_keys(doc, obj, false)) != READ_OK)
        return r;
    maps->tcp = map_at(doc, obj, "TCP", &ok);
    maps->web = map_at(doc, obj, "Web", &ok);
    maps->funnel = map_at(doc, obj, "AllowFunnel", &ok);
    if (!ok)
        return READ_MALFORMED;
    if ((maps->tcp != TS_JSON_NONE && (r = check_keys(doc, maps->tcp, false)) != READ_OK) ||
        (maps->web != TS_JSON_NONE && (r = check_keys(doc, maps->web, true)) != READ_OK) ||
        (maps->funnel != TS_JSON_NONE && (r = check_keys(doc, maps->funnel, true)) != READ_OK))
        return r;
    for (size_t k = ts_json_first(doc, maps->tcp); k != TS_JSON_NONE;
         k = next_key(doc, maps->tcp, k)) {
        const ts_json_token *key = &doc->tokens[k];
        size_t h = k + 1;
        uint16_t port;

        if (!parse_port(doc->src + key->start, key->end - key->start, &port))
            return READ_MALFORMED;
        if (absent(doc, h))
            continue;
        if (ts_json_type_at(doc, h) != TS_JSON_OBJECT || !field_is(doc, h, "HTTPS", true) ||
            !field_is(doc, h, "HTTP", true) || !field_is(doc, h, "TCPForward", false) ||
            !field_is(doc, h, "TerminateTLS", false))
            return READ_MALFORMED;
        if ((r = check_keys(doc, h, false)) != READ_OK)
            return r;
    }
    for (size_t k = ts_json_first(doc, maps->web); k != TS_JSON_NONE;
         k = next_key(doc, maps->web, k)) {
        if ((r = check_web_server(doc, k + 1)) != READ_OK)
            return r;
    }
    for (size_t k = ts_json_first(doc, maps->funnel); k != TS_JSON_NONE;
         k = next_key(doc, maps->funnel, k)) {
        ts_json_type type = ts_json_type_at(doc, k + 1);

        if (type != TS_JSON_TRUE && type != TS_JSON_FALSE && type != TS_JSON_NULL)
            return READ_MALFORMED;
    }
    return READ_OK;
}

/* The configurations: the background one, and the terminals'. */
typedef struct {
    const ts_json_doc *doc;
    config_maps background;
    config_maps *foreground;
    size_t n_foreground;
} configs;

/* Reads the configuration's maps, the terminals' too, which *cfg holds till free_configs. */
static read_result read_configs(const ts_json_doc *doc, configs *cfg)
{
    bool ok = true;
    size_t fg, count;
    read_result r;

    cfg->doc = doc;
    if ((r = read_maps(doc, 0, &cfg->background)) != READ_OK || absent(doc, 0))
        return r;
    fg = map_at(doc, 0, "Foreground", &ok);
    if (!ok)
        return READ_MALFORMED;
    if (fg == TS_JSON_NONE)
        return READ_OK;
    if ((r = check_keys(doc, fg, false)) != READ_OK)
        return r;
    count = ts_json_count(doc, fg);
    if (count == 0)
        return READ_OK;
    cfg->foreground = calloc(count, sizeof *cfg->foreground);
    if (cfg->foreground == NULL)
        return READ_NOMEM;
    for (size_t k = ts_json_first(doc, fg); k != TS_JSON_NONE; k = next_key(doc, fg, k)) {
        if ((r = read_maps(doc, k + 1, &cfg->foreground[cfg->n_foreground++])) != READ_OK)
            return r;
    }
    return READ_OK;
}

static void free_configs(configs *cfg)
{
    free(cfg->foreground);
    memset(cfg, 0, sizeof *cfg);
}

/* Whether one configuration's Funnel reaches the name and port hp, or, with hp NULL, any name at
 * port. */
static bool maps_funnel(const ts_json_doc *doc, const config_maps *maps, const char *hp,
                        uint16_t port, read_result *r)
{
    for (size_t k = ts_json_first(doc, maps->funnel); k != TS_JSON_NONE;
         k = next_key(doc, maps->funnel, k)) {
        char *name;
        uint16_t p = 0;
        bool reaches;

        if (ts_json_type_at(doc, k + 1) != TS_JSON_TRUE)
            continue;
        if (hp != NULL) {
            if (ts_json_string_equals(doc, k, hp))
                return true;
            continue;
        }
        name = ts_json_get_string(doc, k);
        if (name == NULL) {
            *r = READ_NOMEM; /* read once already */
            return false;
        }
        reaches = parse_host_port(name, NULL, &p) && p == port;
        free(name);
        if (reaches)
            return true;
    }
    return false;
}

/* Whether Funnel reaches hp, or any name at port, in the background or a terminal's configuration,
 * as tailscaled's HasFunnelForTarget says. */
static bool funnel_for(const configs *cfg, const char *hp, uint16_t port, read_result *r)
{
    if (maps_funnel(cfg->doc, &cfg->background, hp, port, r))
        return true;
    for (size_t i = 0; i < cfg->n_foreground; i++) {
        if (maps_funnel(cfg->doc, &cfg->foreground[i], hp, port, r))
            return true;
    }
    return false;
}

typedef struct {
    ts_shares *out;
    size_t cap_shares;
    size_t cap_taken;
} collector;

static bool take_port(collector *c, uint16_t port)
{
    ts_shares *out = c->out;

    if (out->n_taken == c->cap_taken) {
        size_t cap = c->cap_taken > 0 ? c->cap_taken * 2 : 8;
        uint16_t *taken = realloc(out->taken, cap * sizeof *taken);

        if (taken == NULL)
            return false;
        out->taken = taken;
        c->cap_taken = cap;
    }
    out->taken[out->n_taken++] = port;
    return true;
}

/* Adds a share, whose strings it takes, freeing them if it can't. */
static read_result add_share(collector *c, ts_share *share)
{
    ts_shares *out = c->out;

    if (share->host != NULL && share->mount != NULL && share->target != NULL &&
        out->n_shares == c->cap_shares) {
        size_t cap = c->cap_shares > 0 ? c->cap_shares * 2 : 8;
        ts_share *shares = realloc(out->shares, cap * sizeof *shares);

        if (shares != NULL) {
            out->shares = shares;
            c->cap_shares = cap;
        }
    }
    if (share->host == NULL || share->mount == NULL || share->target == NULL ||
        out->n_shares == c->cap_shares) {
        free(share->host);
        free(share->mount);
        free(share->target);
        return READ_NOMEM;
    }
    out->shares[out->n_shares++] = *share;
    return READ_OK;
}

/* The shares of the web server, key token k of the Web map, its name host, served at port over
 * HTTPS or plain HTTP. */
static read_result collect_web(collector *c, const configs *cfg, size_t k, const char *host,
                               uint16_t port, bool https, bool foreground)
{
    const ts_json_doc *doc = cfg->doc;
    size_t handlers =
        absent(doc, k + 1) ? TS_JSON_NONE : ts_json_object_get(doc, k + 1, "Handlers");
    char *hp = ts_json_get_string(doc, k);
    read_result r = hp != NULL ? READ_OK : READ_NOMEM; /* read once already */

    for (size_t m = absent(doc, handlers) ? TS_JSON_NONE : ts_json_first(doc, handlers);
         r == READ_OK && m != TS_JSON_NONE; m = next_key(doc, handlers, m)) {
        ts_share share = {.port = port, .https = https, .foreground = foreground};
        size_t picked = N_HANDLER_FIELDS;

        if (absent(doc, m + 1))
            continue;
        for (size_t i = 0; r == READ_OK && picked == N_HANDLER_FIELDS && i < N_HANDLER_FIELDS;
             i++) {
            char *value;

            r = string_field(doc, m + 1, handler_fields[i], &value);
            if (r == READ_OK && value[0] != '\0') {
                picked = i;
                share.target = value;
            } else {
                free(value);
            }
        }
        if (r != READ_OK || picked == N_HANDLER_FIELDS)
            continue;
        share.kind = handler_kinds[picked];
        share.funnel = funnel_for(cfg, hp, port, &r);
        share.host = strdup(host);
        share.mount = ts_json_get_string(doc, m); /* read once already */
        r = add_share(c, &share);
    }
    free(hp);
    return r;
}

/* Whether the TCP handler h serves the web, over HTTPS or plain HTTP, which tailscaled takes
 * before a TCP forward the handler may name too. */
static bool serves_web(const ts_json_doc *doc, size_t h)
{
    return ts_json_type_at(doc, h) == TS_JSON_OBJECT &&
           (ts_field_bool(doc, h, "HTTPS") || ts_field_bool(doc, h, "HTTP"));
}

/* The shares of one configuration, and the ports it takes. */
static read_result collect(collector *c, const configs *cfg, const config_maps *maps,
                           bool foreground)
{
    const ts_json_doc *doc = cfg->doc;
    read_result r = READ_OK;

    for (size_t k = ts_json_first(doc, maps->tcp); r == READ_OK && k != TS_JSON_NONE;
         k = next_key(doc, maps->tcp, k)) {
        uint16_t port = key_port(doc, k);
        ts_share share = {.kind = TS_SHARE_TCP, .port = port, .foreground = foreground};

        if (!take_port(c, port))
            return READ_NOMEM;
        if (absent(doc, k + 1) || serves_web(doc, k + 1))
            continue;
        r = string_field(doc, k + 1, "TCPForward", &share.target);
        if (r == READ_OK)
            r = string_field(doc, k + 1, "TerminateTLS", &share.host);
        if (r != READ_OK) {
            free(share.target);
            free(share.host);
        } else if (share.target[0] == '\0') {
            free(share.target);
            free(share.host);
        } else {
            share.https = share.host[0] != '\0';
            share.funnel = funnel_for(cfg, NULL, port, &r);
            share.mount = strdup("");
            if (r != READ_OK) { /* memory ran out: add_share frees the strings */
                free(share.mount);
                share.mount = NULL;
            }
            if (add_share(c, &share) != READ_OK)
                r = READ_NOMEM;
        }
    }
    for (size_t k = ts_json_first(doc, maps->web); r == READ_OK && k != TS_JSON_NONE;
         k = next_key(doc, maps->web, k)) {
        char *hp = ts_json_get_string(doc, k), *host = NULL, *written = NULL, number[8];
        uint16_t port = 0;
        size_t h;

        if (hp == NULL || !parse_host_port(hp, &host, &port) || /* read once already */
            (written = host_port(host, port)) == NULL || !take_port(c, port)) {
            free(written);
            free(host);
            free(hp);
            return READ_NOMEM;
        }
        /* A web server's configuration is served only at a port whose handler serves the web, and
         * only by its name and port as tailscaled looks them up, as Go's net.JoinHostPort writes
         * them: not "[NAME]:PORT" for a name without a colon. */
        snprintf(number, sizeof number, "%u", (unsigned)port);
        h = maps->tcp == TS_JSON_NONE ? TS_JSON_NONE : ts_json_object_get(doc, maps->tcp, number);
        if (serves_web(doc, h) && strcmp(written, hp) == 0)
            r = collect_web(c, cfg, k, host, port, ts_field_bool(doc, h, "HTTPS"), foreground);
        free(written);
        free(host);
        free(hp);
    }
    /* A terminal's Funnel takes its port, as a share made there would be reached from the
     * internet: tailscaled lets any configuration's Funnel reach a name and port. */
    for (size_t k = ts_json_first(doc, maps->funnel);
         foreground && r == READ_OK && k != TS_JSON_NONE; k = next_key(doc, maps->funnel, k)) {
        char *hp;
        uint16_t port = 0;

        if (ts_json_type_at(doc, k + 1) != TS_JSON_TRUE)
            continue;
        hp = ts_json_get_string(doc, k);
        if (hp == NULL)
            return READ_NOMEM; /* read once already */
        parse_host_port(hp, NULL, &port);
        free(hp);
        if (!take_port(c, port))
            return READ_NOMEM;
    }
    return r;
}

static int compare_shares(const void *p, const void *q)
{
    const ts_share *a = p, *b = q;
    int c;

    if (a->port != b->port)
        return a->port < b->port ? -1 : 1;
    if (a->foreground != b->foreground)
        return a->foreground ? 1 : -1;
    c = strcmp(a->host, b->host);
    return c != 0 ? c : strcmp(a->mount, b->mount);
}

static int compare_ports(const void *p, const void *q)
{
    uint16_t a = *(const uint16_t *)p, b = *(const uint16_t *)q;

    return a < b ? -1 : a > b ? 1 : 0;
}

/* Reads the shares of a configuration read_configs read. */
static read_result read_shares(const configs *cfg, ts_shares *out)
{
    collector c = {.out = out};
    read_result r = collect(&c, cfg, &cfg->background, false);
    size_t kept = 0;

    for (size_t i = 0; r == READ_OK && i < cfg->n_foreground; i++)
        r = collect(&c, cfg, &cfg->foreground[i], true);
    if (r != READ_OK) {
        ts_shares_clear(out);
        return r;
    }
    if (out->n_shares > 1)
        qsort(out->shares, out->n_shares, sizeof *out->shares, compare_shares);
    if (out->n_taken > 1)
        qsort(out->taken, out->n_taken, sizeof *out->taken, compare_ports);
    for (size_t i = 0; i < out->n_taken; i++) {
        if (kept == 0 || out->taken[kept - 1] != out->taken[i])
            out->taken[kept++] = out->taken[i];
    }
    out->n_taken = kept;
    return READ_OK;
}

/* Parses json into doc and cfg, which end_read frees, and reads its shares into out. */
static read_result begin_read(const char *json, size_t len, ts_json_doc *doc, configs *cfg,
                              ts_shares *out)
{
    ts_json_error err = ts_json_parse(doc, json, len);
    ts_json_type type;
    read_result r;

    memset(out, 0, sizeof *out);
    memset(cfg, 0, sizeof *cfg);
    if (err != TS_JSON_OK) {
        memset(doc, 0, sizeof *doc);
        return err == TS_JSON_ERR_NOMEM ? READ_NOMEM : READ_MALFORMED;
    }
    type = ts_json_type_at(doc, 0);
    if (type != TS_JSON_OBJECT && type != TS_JSON_NULL)
        return READ_MALFORMED;
    r = read_configs(doc, cfg);
    return r == READ_OK ? read_shares(cfg, out) : r;
}

static void end_read(ts_json_doc *doc, configs *cfg, ts_shares *shares)
{
    ts_shares_clear(shares);
    free_configs(cfg);
    ts_json_free(doc);
}

bool ts_shares_parse(const char *json, size_t len, ts_shares *out)
{
    ts_json_doc doc;
    configs cfg;
    read_result r = begin_read(json, len, &doc, &cfg, out);

    free_configs(&cfg);
    ts_json_free(&doc);
    if (r != READ_OK)
        ts_shares_clear(out);
    return r == READ_OK;
}

bool ts_shares_port_taken(const ts_shares *shares, uint16_t port)
{
    for (size_t i = 0; i < shares->n_taken; i++) {
        if (shares->taken[i] == port)
            return true;
    }
    return false;
}

char *ts_share_link(const ts_share *share, const char *fallback_host)
{
    ts_strbuf b;
    bool bracket;

    ts_strbuf_init(&b);
    if (share->kind == TS_SHARE_TCP) {
        append_host_port(&b,
                         share->host[0] != '\0'   ? share->host
                         : fallback_host != NULL ? fallback_host
                                                 : "",
                         share->port);
        return ts_strbuf_finish(&b, NULL);
    }
    ts_strbuf_append_str(&b, share->https ? "https://" : "http://");
    if (share->port != (share->https ? 443 : 80)) {
        append_host_port(&b, share->host, share->port);
    } else {
        bracket = strchr(share->host, ':') != NULL;
        ts_strbuf_append_str(&b, bracket ? "[" : "");
        ts_strbuf_append_str(&b, share->host);
        ts_strbuf_append_str(&b, bracket ? "]" : "");
    }
    if (strcmp(share->mount, "/") != 0) {
        if (share->mount[0] != '/')
            ts_strbuf_append(&b, "/", 1);
        ts_strbuf_append_str(&b, share->mount);
    }
    return ts_strbuf_finish(&b, NULL);
}

char *ts_serve_local_target(uint16_t local_port)
{
    char text[32];

    snprintf(text, sizeof text, "http://127.0.0.1:%u", (unsigned)local_port);
    return strdup(text);
}

bool ts_serve_parse_port(const char *text, uint16_t *port)
{
    size_t start = strspn(text, " \t"), end = strlen(text);
    unsigned long value;

    while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t'))
        end--;
    if (!parse_digits(text + start, end - start, &value) || value == 0)
        return false;
    *port = (uint16_t)value;
    return true;
}

/* A member to change: the one named key, unescaped, takes value, JSON, in its place, or is added
 * at the end; with value NULL, it's dropped. */
typedef struct {
    const char *key;
    const char *value;
} change;

/* Appends token i as it's written, a string with its quotes. */
static void append_raw(ts_strbuf *b, const ts_json_doc *doc, size_t i)
{
    const ts_json_token *t = &doc->tokens[i];

    if (t->type == TS_JSON_STRING)
        ts_strbuf_append(b, doc->src + t->start - 1, t->end - t->start + 2);
    else
        ts_strbuf_append(b, doc->src + t->start, t->end - t->start);
}

/*
 * The object obj, or an empty one for TS_JSON_NONE or null, with changes made, and its other
 * members as they're written, in their order: malloc'd, NULL if memory runs out. Left empty, it's
 * "{}".
 */
static char *changed(const ts_json_doc *doc, size_t obj, const change *changes, size_t n)
{
    ts_strbuf b;
    bool first = true;
    bool *made = calloc(n > 0 ? n : 1, sizeof *made);

    if (made == NULL)
        return NULL;
    ts_strbuf_init(&b);
    ts_strbuf_append(&b, "{", 1);
    for (size_t k = absent(doc, obj) ? TS_JSON_NONE : ts_json_first(doc, obj); k != TS_JSON_NONE;
         k = next_key(doc, obj, k)) {
        const change *c = NULL;

        for (size_t i = 0; c == NULL && i < n; i++) {
            if (ts_json_string_equals(doc, k, changes[i].key)) {
                c = &changes[i];
                made[i] = true;
            }
        }
        if (c != NULL && c->value == NULL)
            continue;
        ts_strbuf_append_str(&b, first ? "" : ",");
        append_raw(&b, doc, k);
        ts_strbuf_append(&b, ":", 1);
        if (c != NULL)
            ts_strbuf_append_str(&b, c->value);
        else
            append_raw(&b, doc, k + 1);
        first = false;
    }
    for (size_t i = 0; i < n; i++) {
        if (made[i] || changes[i].value == NULL)
            continue;
        ts_strbuf_append_str(&b, first ? "" : ",");
        ts_strbuf_append_json_string(&b, changes[i].key);
        ts_strbuf_append(&b, ":", 1);
        ts_strbuf_append_str(&b, changes[i].value);
        first = false;
    }
    ts_strbuf_append(&b, "}", 1);
    free(made);
    return ts_strbuf_finish(&b, NULL);
}

/* A map changed: a top-level member to set to it, or drop once it's empty, as Go leaves an empty
 * map out. */
typedef struct {
    const char *key;
    char *map; /* malloc'd, NULL leaving the member as it is */
} new_map;

/* The configuration with its maps changed: *out, malloc'd. */
static ts_serve_edit finish_edit(const ts_json_doc *doc, const new_map *maps, size_t n, char **out)
{
    change top[3];

    for (size_t i = 0; i < n && i < 3; i++) {
        top[i].key = maps[i].key;
        top[i].value = strcmp(maps[i].map, "{}") == 0 ? NULL : maps[i].map;
    }
    *out = changed(doc, absent(doc, 0) ? TS_JSON_NONE : 0, top, n < 3 ? n : 3);
    return *out != NULL ? TS_SERVE_EDITED : TS_SERVE_NOMEM;
}

/* Finishes an edit with maps, which it frees: TS_SERVE_NOMEM when one couldn't be made. */
static ts_serve_edit finish_maps(const ts_json_doc *doc, new_map *maps, size_t n, char **out)
{
    ts_serve_edit result = TS_SERVE_EDITED;

    for (size_t i = 0; i < n; i++) {
        if (maps[i].map == NULL)
            result = TS_SERVE_NOMEM;
    }
    if (result == TS_SERVE_EDITED)
        result = finish_edit(doc, maps, n, out);
    for (size_t i = 0; i < n; i++)
        free(maps[i].map);
    return result;
}

/* Starts an edit: parses json and reads its shares; end_read frees them. */
static ts_serve_edit begin_edit(const char *json, size_t len, ts_json_doc *doc, configs *cfg,
                                ts_shares *shares)
{
    switch (begin_read(json, len, doc, cfg, shares)) {
    case READ_OK:
        return TS_SERVE_EDITED;
    case READ_NOMEM:
        return TS_SERVE_NOMEM;
    case READ_MALFORMED:
    default:
        return TS_SERVE_MALFORMED;
    }
}

ts_serve_edit ts_serve_share_port(const char *json, size_t len, const char *host, uint16_t port,
                                  uint16_t local_port, bool funnel, char **out)
{
    ts_json_doc doc;
    configs cfg;
    ts_shares shares;
    ts_strbuf server;
    char number[8], *target, *hp, *web_value;
    ts_serve_edit result;

    *out = NULL;
    if (host == NULL || host[0] == '\0' || port == 0 || local_port == 0)
        return TS_SERVE_INVALID;
    result = begin_edit(json, len, &doc, &cfg, &shares);
    if (result == TS_SERVE_EDITED && ts_shares_port_taken(&shares, port))
        result = TS_SERVE_TAKEN;
    if (result != TS_SERVE_EDITED) {
        end_read(&doc, &cfg, &shares);
        return result;
    }
    snprintf(number, sizeof number, "%u", (unsigned)port);
    hp = host_port(host, port);
    target = ts_serve_local_target(local_port);
    ts_strbuf_init(&server);
    ts_strbuf_append_str(&server, "{\"Handlers\":{\"/\":{\"Proxy\":");
    ts_strbuf_append_json_string(&server, target != NULL ? target : "");
    ts_strbuf_append_str(&server, "}}}");
    web_value = ts_strbuf_finish(&server, NULL);
    if (hp != NULL && target != NULL && web_value != NULL) {
        change tcp_change = {number, "{\"HTTPS\":true}"};
        change web_change = {hp, web_value};
        /* Shared with the tailnet alone, a Funnel left for it would reach it from the internet. */
        change funnel_change = {hp, funnel ? "true" : NULL};
        new_map maps[] = {
            {"TCP", changed(&doc, cfg.background.tcp, &tcp_change, 1)},
            {"Web", changed(&doc, cfg.background.web, &web_change, 1)},
            {"AllowFunnel", changed(&doc, cfg.background.funnel, &funnel_change, 1)},
        };

        result = finish_maps(&doc, maps, 3, out);
    } else {
        result = TS_SERVE_NOMEM;
    }
    free(web_value);
    free(target);
    free(hp);
    end_read(&doc, &cfg, &shares);
    return result;
}

/* The key token of member name in map, or TS_JSON_NONE. */
static size_t key_of(const ts_json_doc *doc, size_t map, const char *name)
{
    for (size_t k = ts_json_first(doc, map); k != TS_JSON_NONE; k = next_key(doc, map, k)) {
        if (ts_json_string_equals(doc, k, name))
            return k;
    }
    return TS_JSON_NONE;
}

/* Whether a name in the Web map other than key token skip takes port; *r says if memory ran out. */
static bool web_port_used(const ts_json_doc *doc, size_t web, size_t skip, uint16_t port,
                          read_result *r)
{
    for (size_t k = ts_json_first(doc, web); k != TS_JSON_NONE; k = next_key(doc, web, k)) {
        char *hp;
        uint16_t p = 0;
        bool used;

        if (k == skip)
            continue;
        hp = ts_json_get_string(doc, k);
        if (hp == NULL) {
            *r = READ_NOMEM; /* read once already */
            return true;
        }
        used = parse_host_port(hp, NULL, &p) && p == port;
        free(hp);
        if (used)
            return true;
    }
    return false;
}

/* Stops a background web share: its path; and, with the name and port's last path, the name and
 * port, its Funnel, and the port's handler, unless another name takes the port. */
static ts_serve_edit stop_web(const configs *cfg, const ts_share *share, char **out)
{
    const ts_json_doc *doc = cfg->doc;
    const config_maps *maps = &cfg->background;
    char number[8], *hp = host_port(share->host, share->port), *handlers;
    size_t k, server;
    change drop_mount = {share->mount, NULL};
    ts_serve_edit result;

    if (hp == NULL)
        return TS_SERVE_NOMEM;
    k = key_of(doc, maps->web, hp);
    if (k == TS_JSON_NONE) { /* none of the configuration's names writes it so */
        free(hp);
        return TS_SERVE_GONE;
    }
    server = k + 1;
    handlers = changed(doc, ts_json_object_get(doc, server, "Handlers"), &drop_mount, 1);
    snprintf(number, sizeof number, "%u", (unsigned)share->port);
    if (handlers == NULL) {
        result = TS_SERVE_NOMEM;
    } else if (strcmp(handlers, "{}") == 0) {
        change drop_hp = {hp, NULL}, drop_port = {number, NULL};
        read_result r = READ_OK;
        bool used = web_port_used(doc, maps->web, k, share->port, &r);
        new_map maps_out[] = {
            {"Web", changed(doc, maps->web, &drop_hp, 1)},
            {"AllowFunnel", changed(doc, maps->funnel, &drop_hp, 1)},
            {"TCP", changed(doc, maps->tcp, used ? NULL : &drop_port, used ? 0 : 1)},
        };

        result = finish_maps(doc, maps_out, 3, out);
        if (r != READ_OK) {
            free(*out);
            *out = NULL;
            result = TS_SERVE_NOMEM;
        }
    } else {
        change new_handlers = {"Handlers", handlers};
        char *entry = changed(doc, server, &new_handlers, 1);
        change new_entry = {hp, entry};
        new_map maps_out[] = {
            {"Web", entry != NULL ? changed(doc, maps->web, &new_entry, 1) : NULL},
        };

        result = finish_maps(doc, maps_out, 1, out);
        free(entry);
    }
    free(handlers);
    free(hp);
    return result;
}

/* Stops a background TCP share: its port's handler, and Funnel for the port. */
static ts_serve_edit stop_tcp(const configs *cfg, const ts_share *share, char **out)
{
    const ts_json_doc *doc = cfg->doc;
    const config_maps *maps = &cfg->background;
    size_t count = ts_json_count(doc, maps->funnel), n = 0;
    change *drops = calloc(count > 0 ? count : 1, sizeof *drops);
    char **names = calloc(count > 0 ? count : 1, sizeof *names);
    char number[8];
    change drop_port = {number, NULL};
    ts_serve_edit result = TS_SERVE_NOMEM;
    bool ok = drops != NULL && names != NULL;

    snprintf(number, sizeof number, "%u", (unsigned)share->port);
    for (size_t k = ts_json_first(doc, maps->funnel); ok && k != TS_JSON_NONE;
         k = next_key(doc, maps->funnel, k)) {
        uint16_t p = 0;
        char *name = ts_json_get_string(doc, k);

        ok = name != NULL; /* read once already */
        if (ok && parse_host_port(name, NULL, &p) && p == share->port) {
            names[n] = name;
            drops[n++].key = name;
        } else {
            free(name);
        }
    }
    if (ok) {
        new_map maps_out[] = {
            {"TCP", changed(doc, maps->tcp, &drop_port, 1)},
            {"AllowFunnel", changed(doc, maps->funnel, drops, n)},
        };

        result = finish_maps(doc, maps_out, 2, out);
    }
    for (size_t i = 0; i < n; i++)
        free(names[i]);
    free(names);
    free(drops);
    return result;
}

/* Whether a share read from a configuration is in the place of the one share names: the same
 * port, and a TCP share, or a web share with the same name and path. */
static bool same_place(const ts_share *a, const ts_share *share)
{
    if (a->port != share->port || (a->kind == TS_SHARE_TCP) != (share->kind == TS_SHARE_TCP))
        return false;
    return a->kind == TS_SHARE_TCP ||
           (strcmp(a->host, share->host) == 0 && strcmp(a->mount, share->mount) == 0);
}

/* Whether a share in that place is the one share names still: serving the same target the same
 * way, over HTTPS, or with TLS, as it did, and reached from the internet as it was. */
static bool same_share(const ts_share *a, const ts_share *share)
{
    return a->kind == share->kind && a->https == share->https && a->funnel == share->funnel &&
           strcmp(a->host, share->host) == 0 && strcmp(a->target, share->target) == 0;
}

ts_serve_edit ts_serve_stop_share(const char *json, size_t len, const ts_share *share, char **out)
{
    ts_json_doc doc;
    configs cfg;
    ts_shares shares;
    const ts_share *found = NULL;
    bool held = false, replaced = false;
    ts_serve_edit result;

    *out = NULL;
    result = begin_edit(json, len, &doc, &cfg, &shares);
    for (size_t i = 0; result == TS_SERVE_EDITED && i < shares.n_shares; i++) {
        const ts_share *s = &shares.shares[i];

        if (!same_place(s, share))
            continue;
        if (s->foreground)
            held = true;
        else if (same_share(s, share))
            found = s;
        else
            replaced = true; /* stopping it would stop what another app shared since */
    }
    if (result == TS_SERVE_EDITED && found == NULL)
        result = replaced ? TS_SERVE_CHANGED : held ? TS_SERVE_HELD : TS_SERVE_GONE;
    if (result == TS_SERVE_EDITED)
        result = found->kind == TS_SHARE_TCP ? stop_tcp(&cfg, found, out)
                                             : stop_web(&cfg, found, out);
    end_read(&doc, &cfg, &shares);
    return result;
}

static bool has_cap(char *const *caps, size_t n, const char *cap)
{
    for (size_t i = 0; i < n; i++) {
        if (strcmp(caps[i], cap) == 0)
            return true;
    }
    return false;
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* s[0, n) unescaped as a URL's query writes it, '+' for a space, in *out, malloc'd; NULL for a bad
 * escape, whose pair Go's query parser skips. False, with *out NULL, when memory runs out. */
static bool query_unescape(const char *s, size_t n, char **out)
{
    char *text = malloc(n + 1);
    size_t o = 0;

    *out = NULL;
    if (text == NULL)
        return false;
    for (size_t i = 0; i < n; i++) {
        if (s[i] != '%') {
            text[o++] = s[i] == '+' ? ' ' : s[i];
            continue;
        }
        if (n - i < 3 || hex_digit(s[i + 1]) < 0 || hex_digit(s[i + 2]) < 0) {
            free(text);
            return true;
        }
        text[o++] = (char)(hex_digit(s[i + 1]) * 16 + hex_digit(s[i + 2]));
        i += 2;
    }
    text[o] = '\0';
    *out = text;
    return true;
}

char *ts_funnel_ports(char *const *caps, size_t n_caps)
{
    size_t prefix = strlen(FUNNEL_PORTS_CAP);

    for (size_t i = 0; i < n_caps; i++) {
        const char *pair;

        if (strncmp(caps[i], FUNNEL_PORTS_CAP, prefix) != 0)
            continue;
        /* tailscaled reads the first alone: it must be the capability and a query, without a
         * fragment or a control character; its first "ports" that unescapes, in pairs split at
         * '&', those with ';' skipped, as Go's query parser reads them, and not empty. */
        if (caps[i][prefix] != '?' || strchr(caps[i], '#') != NULL)
            return NULL;
        for (const char *p = caps[i]; *p != '\0'; p++) {
            if ((unsigned char)*p < 0x20 || *p == 0x7F)
                return NULL;
        }
        for (pair = caps[i] + prefix + 1; pair != NULL;) {
            const char *end = strchr(pair, '&'), *eq;
            size_t n = end != NULL ? (size_t)(end - pair) : strlen(pair), key_len;
            char *key = NULL, *value = NULL;
            bool ok = true;

            eq = memchr(pair, '=', n);
            key_len = eq != NULL ? (size_t)(eq - pair) : n;
            if (n > 0 && memchr(pair, ';', n) == NULL)
                ok = query_unescape(pair, key_len, &key);
            /* A key without '=' has the value "". */
            if (ok && key != NULL && strcmp(key, "ports") == 0)
                ok = query_unescape(eq != NULL ? eq + 1 : "", eq != NULL ? n - key_len - 1 : 0,
                                    &value);
            free(key);
            /* Out of memory, it says the tailnet lists no ports, so that Funnel is refused, rather
             * than skip the pair, as for a bad escape, and read another. */
            if (!ok)
                return NULL;
            if (value != NULL && value[0] != '\0')
                return value;
            if (value != NULL) {
                free(value);
                return NULL;
            }
            pair = end != NULL ? end + 1 : NULL;
        }
        return NULL;
    }
    return NULL;
}

/* Whether a list of ports, "443,8443,10000-10010", has port, as tailscaled's CheckFunnelPort reads
 * it: a single port only as decimal writes it, a range "FIRST-LAST" by its numbers. */
static bool ports_have(const char *ports, uint16_t port)
{
    char wanted[8];

    snprintf(wanted, sizeof wanted, "%u", (unsigned)port);
    for (const char *p = ports; p != NULL;) {
        const char *end = strchr(p, ','), *dash;
        size_t n = end != NULL ? (size_t)(end - p) : strlen(p);
        unsigned long first, last;

        dash = memchr(p, '-', n);
        if (dash == NULL) {
            if (n == strlen(wanted) && memcmp(p, wanted, n) == 0)
                return true;
        } else if (parse_digits(p, (size_t)(dash - p), &first) &&
                   parse_digits(dash + 1, n - (size_t)(dash + 1 - p), &last) && first <= port &&
                   port <= last) {
            return true;
        }
        p = end != NULL ? end + 1 : NULL;
    }
    return false;
}

ts_share_check ts_share_allowed(const ts_status *status, bool funnel, uint16_t port)
{
    char *const *caps = status->self_caps;
    size_t n_caps = status->n_self_caps;
    bool old = ts_version_at_least(status->version, 0, 0) &&
               !ts_version_at_least(status->version, 1, 48);
    char *ports;
    bool allowed;

    if (status->self.dns_name == NULL || status->self.dns_name[0] == '\0')
        return TS_SHARE_NO_NAME;
    if (old ? has_cap(caps, n_caps, WARN_NO_HTTPS_CAP) : !has_cap(caps, n_caps, "https"))
        return TS_SHARE_NO_HTTPS;
    if (!funnel)
        return TS_SHARE_ALLOWED;
    if (!has_cap(caps, n_caps, "funnel") || (old && has_cap(caps, n_caps, WARN_NO_INVITE_CAP)))
        return TS_SHARE_NO_FUNNEL;
    ports = ts_funnel_ports(caps, n_caps);
    allowed = ports != NULL && ports_have(ports, port);
    free(ports);
    return allowed ? TS_SHARE_ALLOWED : TS_SHARE_FUNNEL_PORT;
}
