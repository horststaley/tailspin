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

char *ts_prefs_edit_advertise_exit_node(const ts_prefs *current, bool advertise)
{
    ts_strbuf b;
    bool first = true;

    ts_strbuf_init(&b);
    ts_strbuf_append_str(&b, "{\"AdvertiseRoutes\":[");
    for (size_t i = 0; i < current->n_advertise_routes; i++) {
        const char *route = current->advertise_routes[i];
        if (ts_route_is_exit(route))
            continue;
        if (!first)
            ts_strbuf_append_str(&b, ",");
        ts_strbuf_append_json_string(&b, route);
        first = false;
    }
    if (advertise) {
        if (!first)
            ts_strbuf_append_str(&b, ",");
        ts_strbuf_append_str(&b, "\"" EXIT_ROUTE_V4 "\",\"" EXIT_ROUTE_V6 "\"");
    }
    ts_strbuf_append_str(&b, "],\"AdvertiseRoutesSet\":true}");
    return ts_strbuf_finish(&b, NULL);
}
