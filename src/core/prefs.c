#include "prefs.h"

#include <arpa/inet.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>

#include "fields.h"
#include "json.h"
#include "strbuf.h"

#define EXIT_ROUTE_V4 "0.0.0.0/0"
#define EXIT_ROUTE_V6 "::/0"
#define TAILSCALE_ADMIN_CONSOLE "https://login.tailscale.com/admin/machines"

bool ts_prefs_parse(const char *json, size_t len, ts_prefs *out)
{
    ts_json_doc doc;
    bool ok;

    memset(out, 0, sizeof *out);
    if (ts_json_parse(&doc, json, len) != TS_JSON_OK)
        return false;
    ok = ts_json_type_at(&doc, 0) == TS_JSON_OBJECT &&
         ts_field_string(&doc, 0, "ExitNodeID", &out->exit_node_id) &&
         ts_field_string(&doc, 0, "ExitNodeIP", &out->exit_node_ip) &&
         ts_field_string(&doc, 0, "InternalExitNodePrior", &out->exit_node_prior) &&
         ts_field_string(&doc, 0, "AutoExitNode", &out->auto_exit_node) &&
         ts_field_string(&doc, 0, "OperatorUser", &out->operator_user) &&
         ts_field_string(&doc, 0, "ControlURL", &out->control_url) &&
         /* "Config" is the login tailscaled keeps, its keys zeroed; null without one. */
         ts_field_string(&doc, ts_json_object_get(&doc, 0, "Config"), "NodeID", &out->node_id) &&
         ts_field_strings(&doc, 0, "AdvertiseRoutes", &out->advertise_routes,
                          &out->n_advertise_routes);
    if (ok) {
        out->want_running = ts_field_bool(&doc, 0, "WantRunning");
        out->route_all = ts_field_bool(&doc, 0, "RouteAll");
        out->corp_dns = ts_field_bool(&doc, 0, "CorpDNS");
        out->exit_node_allow_lan_access = ts_field_bool(&doc, 0, "ExitNodeAllowLANAccess");
        out->logged_out = ts_field_bool(&doc, 0, "LoggedOut");
    }
    ts_json_free(&doc);
    if (!ok)
        ts_prefs_clear(out);
    return ok;
}

void ts_prefs_clear(ts_prefs *prefs)
{
    free(prefs->exit_node_id);
    free(prefs->exit_node_ip);
    free(prefs->exit_node_prior);
    free(prefs->auto_exit_node);
    free(prefs->operator_user);
    free(prefs->control_url);
    free(prefs->node_id);
    ts_strings_free(prefs->advertise_routes, prefs->n_advertise_routes);
    memset(prefs, 0, sizeof *prefs);
}

/* tailscaled's default control server, by either of the addresses it has had. */
static bool is_tailscale_control(const char *url)
{
    static const char *const known[] = {
        TS_TAILSCALE_CONTROL_URL,
        "https://login.tailscale.com",
    };
    size_t n = strlen(url);

    if (n == 0)
        return true; /* tailscaled's default */
    if (url[n - 1] == '/')
        n--;
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) {
        if (strlen(known[i]) == n && strncmp(url, known[i], n) == 0)
            return true;
    }
    return false;
}

bool ts_prefs_tailscale_control(const ts_prefs *prefs)
{
    return prefs->control_url != NULL && is_tailscale_control(prefs->control_url);
}

bool ts_prefs_hold_login(const ts_prefs *prefs)
{
    return prefs->node_id != NULL && prefs->node_id[0] != '\0';
}

/* Whether c may be in a host name, or an address, as an URL's host has it. */
static bool is_host_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
           c == '.';
}

/* Whether host, n long, is a host name or an IPv4 address, or an IPv6 one in brackets, as
 * inet_pton reads it: Go's net/url, which tailscaled's control client parses the address with,
 * takes nothing else in brackets but such an address with a zone (%25 and an interface's name),
 * which Tailspin doesn't take. */
static bool is_host(const char *host, size_t n)
{
    char inner[INET6_ADDRSTRLEN];
    unsigned char addr[16];

    if (n == 0)
        return false;
    if (host[0] == '[') {
        if (n < 3 || host[n - 1] != ']' || n - 2 >= sizeof inner)
            return false;
        memcpy(inner, host + 1, n - 2);
        inner[n - 2] = '\0';
        return inet_pton(AF_INET6, inner, addr) == 1;
    }
    for (size_t i = 0; i < n; i++) {
        if (!is_host_char(host[i]))
            return false;
    }
    return true;
}

/* Whether port, n long, is a port number, 1 to 65535, without a leading zero. */
static bool is_port(const char *port, size_t n)
{
    unsigned long value = 0;

    if (n == 0 || n > 5 || port[0] == '0')
        return false;
    for (size_t i = 0; i < n; i++) {
        if (port[i] < '0' || port[i] > '9')
            return false;
        value = value * 10 + (unsigned long)(port[i] - '0');
    }
    return value <= 65535;
}

/* Whether c may be in a path as it is: RFC 3986's pchar, and the slash, but for a percent sign,
 * which starts an escape (see is_path). */
static bool is_path_char(char c)
{
    return is_host_char(c) || c == '/' || c == '_' || c == '~' || c == '!' || c == '$' || c == '&' ||
           c == '\'' || c == '(' || c == ')' || c == '*' || c == '+' || c == ',' || c == ';' ||
           c == '=' || c == ':' || c == '@';
}

static bool is_hex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

/* Whether path, n long, is a path of those, each percent sign followed by two hex digits, as Go's
 * net/url wants. */
static bool is_path(const char *path, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (path[i] == '%') {
            if (n - i < 3 || !is_hex(path[i + 1]) || !is_hex(path[i + 2]))
                return false;
            i += 2;
        } else if (!is_path_char(path[i])) {
            return false;
        }
    }
    return true;
}

/* Whether c is ASCII whitespace, as an address copied with its line has around it. */
static bool is_blank(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

ts_control_url_check ts_prefs_check_control_url(const char *text, char **url)
{
    static const char scheme[] = "https://";
    const size_t scheme_len = sizeof scheme - 1;
    size_t start = 0, end = strlen(text), authority, path, colon, n;
    char *out;

    *url = NULL;
    while (start < end && is_blank(text[start]))
        start++;
    while (end > start && is_blank(text[end - 1]))
        end--;
    if (start == end)
        return TS_CONTROL_URL_BLANK;
    if (end - start < scheme_len || strncasecmp(text + start, scheme, scheme_len) != 0)
        return TS_CONTROL_URL_NOT_HTTPS;
    if (end - start > TS_CONTROL_URL_MAX)
        return TS_CONTROL_URL_BAD;
    authority = start + scheme_len;
    path = authority;
    while (path < end && text[path] != '/')
        path++;
    /* The host, then a port after its last colon, but in an IPv6 address's brackets. */
    colon = path;
    for (size_t i = authority; i < path; i++) {
        if (text[i] == ':')
            colon = i;
        else if (text[i] == ']')
            colon = path;
    }
    if (!is_host(text + authority, colon - authority) ||
        (colon < path && !is_port(text + colon + 1, path - colon - 1)))
        return TS_CONTROL_URL_BAD;
    if (!is_path(text + path, end - path))
        return TS_CONTROL_URL_BAD;
    while (end > path && text[end - 1] == '/')
        end--;
    n = end - start;
    out = malloc(n + 1);
    if (out == NULL)
        return TS_CONTROL_URL_BAD;
    memcpy(out, scheme, scheme_len);
    for (size_t i = scheme_len; i < n; i++) {
        char c = text[start + i];
        /* The host's letters in lowercase, as DNS doesn't tell them apart; the path's as they are. */
        out[i] = start + i < path && c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
    }
    out[n] = '\0';
    if (is_tailscale_control(out)) {
        free(out);
        *url = strdup(TS_TAILSCALE_CONTROL_URL);
        return *url != NULL ? TS_CONTROL_URL_TAILSCALE : TS_CONTROL_URL_BAD;
    }
    *url = out;
    return TS_CONTROL_URL_OK;
}

bool ts_prefs_uses_control_url(const ts_prefs *prefs, const char *url)
{
    char *in_use;
    bool same;

    if (prefs->control_url == NULL)
        return false;
    ts_prefs_check_control_url(prefs->control_url, &in_use);
    if (in_use != NULL) /* as the check writes it */
        same = strcmp(in_use, url) == 0;
    else if (ts_prefs_tailscale_control(prefs)) /* "", tailscaled's default */
        same = strcmp(url, TS_TAILSCALE_CONTROL_URL) == 0;
    else /* a server the check wouldn't take, as typed */
        same = strcmp(prefs->control_url, url) == 0;
    free(in_use);
    return same;
}

char *ts_prefs_edit_control_url(const char *url)
{
    ts_strbuf b;

    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, "{\"ControlURL\":");
    ts_strbuf_append_json_string(&b, url);
    ts_strbuf_append_str(&b, ",\"ControlURLSet\":true}");
    return ts_strbuf_finish(&b, NULL);
}

const char *ts_prefs_admin_console_url(const ts_prefs *prefs)
{
    return ts_prefs_tailscale_control(prefs) ? TAILSCALE_ADMIN_CONSOLE : NULL;
}

bool ts_route_is_exit(const char *route)
{
    return strcmp(route, EXIT_ROUTE_V4) == 0 || strcmp(route, EXIT_ROUTE_V6) == 0;
}

static bool has_route(const ts_prefs *prefs, const char *route)
{
    for (size_t i = 0; i < prefs->n_advertise_routes; i++) {
        if (strcmp(prefs->advertise_routes[i], route) == 0)
            return true;
    }
    return false;
}

bool ts_prefs_advertises_exit_node(const ts_prefs *prefs)
{
    return has_route(prefs, EXIT_ROUTE_V4) && has_route(prefs, EXIT_ROUTE_V6);
}

bool ts_prefs_uses_exit_node(const ts_prefs *prefs)
{
    return prefs->exit_node_id != NULL && prefs->exit_node_id[0] != '\0';
}

bool ts_prefs_can_toggle_exit_node(const ts_prefs *prefs)
{
    return ts_prefs_uses_exit_node(prefs) ||
           (prefs->exit_node_prior != NULL && prefs->exit_node_prior[0] != '\0');
}

bool ts_prefs_uses_auto_exit_node(const ts_prefs *prefs)
{
    return (prefs->auto_exit_node != NULL && prefs->auto_exit_node[0] != '\0') ||
           (prefs->exit_node_id != NULL && strncmp(prefs->exit_node_id, "auto:", 5) == 0 &&
            prefs->exit_node_id[5] != '\0');
}

bool ts_prefs_remembers_auto_exit_node(const ts_prefs *prefs)
{
    return prefs->exit_node_prior != NULL && strncmp(prefs->exit_node_prior, "auto:", 5) == 0 &&
           prefs->exit_node_prior[5] != '\0';
}

const char *ts_prefs_use_exit_node_path(bool use)
{
    return use ? "/localapi/v0/set-use-exit-node-enabled?enabled=true"
               : "/localapi/v0/set-use-exit-node-enabled?enabled=false";
}

char *ts_prefs_edit_flag(ts_pref_flag flag, bool value)
{
    const char *field;
    ts_strbuf b;

    switch (flag) {
    case TS_PREF_WANT_RUNNING:
        field = "WantRunning";
        break;
    case TS_PREF_ROUTE_ALL:
        field = "RouteAll";
        break;
    case TS_PREF_CORP_DNS:
        field = "CorpDNS";
        break;
    case TS_PREF_EXIT_NODE_ALLOW_LAN_ACCESS:
        field = "ExitNodeAllowLANAccess";
        break;
    default:
        return NULL;
    }
    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, "{\"");
    ts_strbuf_append_str(&b, field);
    ts_strbuf_append_str(&b, value ? "\":true,\"" : "\":false,\"");
    ts_strbuf_append_str(&b, field);
    ts_strbuf_append_str(&b, "Set\":true}");
    return ts_strbuf_finish(&b, NULL);
}

char *ts_prefs_edit_exit_node(const char *id)
{
    ts_strbuf b;

    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, "{\"ExitNodeID\":");
    ts_strbuf_append_json_string(&b, id != NULL ? id : "");
    ts_strbuf_append_str(&b, ",\"ExitNodeIDSet\":true,\"ExitNodeIP\":\"\",\"ExitNodeIPSet\":true}");
    return ts_strbuf_finish(&b, NULL);
}

char *ts_prefs_edit_auto_exit_node(void)
{
    return strdup("{\"AutoExitNode\":\"any\",\"AutoExitNodeSet\":true}");
}

/* The edit that offers current's routes but the exit node's, if drop_exit, and drop, if not NULL;
 * then the n routes in add. */
static char *edit_routes(const ts_prefs *current, bool drop_exit, const char *drop,
                         const char *const *add, size_t n)
{
    ts_strbuf b;
    bool first = true;

    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, "{\"AdvertiseRoutes\":[");
    for (size_t i = 0; i < current->n_advertise_routes; i++) {
        const char *route = current->advertise_routes[i];
        if ((drop_exit && ts_route_is_exit(route)) || (drop != NULL && strcmp(route, drop) == 0))
            continue;
        if (!first)
            ts_strbuf_append_str(&b, ",");
        ts_strbuf_append_json_string(&b, route);
        first = false;
    }
    for (size_t i = 0; i < n; i++) {
        if (!first)
            ts_strbuf_append_str(&b, ",");
        ts_strbuf_append_json_string(&b, add[i]);
        first = false;
    }
    ts_strbuf_append_str(&b, "],\"AdvertiseRoutesSet\":true}");
    return ts_strbuf_finish(&b, NULL);
}

char *ts_prefs_edit_advertise_exit_node(const ts_prefs *current, bool advertise)
{
    static const char *const exit_routes[] = {EXIT_ROUTE_V4, EXIT_ROUTE_V6};

    return edit_routes(current, true, NULL, exit_routes, advertise ? 2 : 0);
}

/* fd7a:115c:a1e0:b1a::/64, where Tailscale maps a site's IPv4 networks into IPv6 (4via6). */
static const unsigned char via_range[8] = {0xfd, 0x7a, 0x11, 0x5c, 0xa1, 0xe0, 0x0b, 0x1a};

/* Whether p is a 4via6 route tailscale set refuses, as its ValidateViaPrefix does: in that
 * range, but shorter than a /96, or with a site ID, the 32 bits after the range, over 0xffff. */
static bool is_bad_via(const ts_prefix *p)
{
    return p->v6 && memcmp(p->addr, via_range, sizeof via_range) == 0 &&
           (p->bits < 96 || p->addr[8] != 0 || p->addr[9] != 0);
}

/* Whether c is an ASCII space, tab or line break, as around text pasted in. */
static bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

/* Whether offering p too would have the routes prefs offers cover every address of p's family,
 * which they don't yet; true, as it refuses, if memory runs out. Routes that aren't prefixes
 * cover nothing. */
static bool completes_family(const ts_prefs *prefs, const ts_prefix *p)
{
    const ts_prefix all = {.v6 = p->v6};
    size_t n = 1;
    ts_prefix *set;
    bool completes;

    if (prefs->n_advertise_routes >= SIZE_MAX / sizeof *set)
        return true;
    set = malloc((prefs->n_advertise_routes + 1) * sizeof *set);
    if (set == NULL)
        return true;
    set[0] = *p;
    for (size_t i = 0; i < prefs->n_advertise_routes; i++) {
        if (ts_prefix_parse(prefs->advertise_routes[i], &set[n]))
            n++;
    }
    /* p first, so that the routes offered are the rest. */
    completes = ts_prefixes_cover(set, n, &all) && !ts_prefixes_cover(set + 1, n - 1, &all);
    free(set);
    return completes;
}

ts_route_check ts_prefs_check_route(const ts_prefs *prefs, const char *text, bool exit_node_locked,
                                    char route[TS_PREFIX_TEXT_SIZE])
{
    /* Longer than any prefix ts_prefix_parse reads, "ffff:ffff:ffff:ffff:ffff:ffff:255.255.255.255/128". */
    char trimmed[64];
    size_t start = 0, end = strlen(text);
    ts_prefix p;

    route[0] = '\0';
    while (start < end && is_space(text[start]))
        start++;
    while (end > start && is_space(text[end - 1]))
        end--;
    if (end - start >= sizeof trimmed)
        return TS_ROUTE_NOT_PREFIX;
    memcpy(trimmed, text + start, end - start);
    trimmed[end - start] = '\0';
    if (!ts_prefix_parse(trimmed, &p))
        return TS_ROUTE_NOT_PREFIX;
    if (p.bits == 0 || !ts_prefix_is_masked(&p)) {
        ts_prefix_mask(&p);
        ts_prefix_format(&p, route);
        return p.bits == 0 ? TS_ROUTE_DEFAULT : TS_ROUTE_HOST_BITS;
    }
    ts_prefix_format(&p, route);
    if (is_bad_via(&p))
        return TS_ROUTE_BAD_VIA;
    if (has_route(prefs, route))
        return TS_ROUTE_OFFERED;
    return exit_node_locked && completes_family(prefs, &p) ? TS_ROUTE_EXIT_LOCKED : TS_ROUTE_OK;
}

char *ts_prefs_edit_add_route(const ts_prefs *current, const char *route)
{
    return edit_routes(current, false, NULL, &route, 1);
}

char *ts_prefs_edit_remove_route(const ts_prefs *current, const char *route)
{
    return edit_routes(current, false, route, NULL, 0);
}
