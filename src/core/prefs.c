#include "prefs.h"

#include <stdlib.h>
#include <string.h>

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
        "https://controlplane.tailscale.com",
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

ts_route_check ts_prefs_check_route(const ts_prefs *prefs, const char *text,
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
    return has_route(prefs, route) ? TS_ROUTE_OFFERED : TS_ROUTE_OK;
}

char *ts_prefs_edit_add_route(const ts_prefs *current, const char *route)
{
    return edit_routes(current, false, NULL, &route, 1);
}

char *ts_prefs_edit_remove_route(const ts_prefs *current, const char *route)
{
    return edit_routes(current, false, route, NULL, 0);
}
