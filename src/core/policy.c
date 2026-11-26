#include "policy.h"

#include <string.h>

#include "json.h"

/* The policy file's keys, by item: Tailscale's own where it has one for the item. */
static const char *const keys[TS_POLICY_N_ITEMS] = {
    [TS_POLICY_EXIT_NODES] = "ExitNodesPicker",
    [TS_POLICY_ACCOUNTS] = "Accounts",
    [TS_POLICY_LOG_OUT] = "LogOut",
    [TS_POLICY_ADMIN_CONSOLE] = "AdminConsole",
    [TS_POLICY_TAILDROP] = "Taildrop",
    [TS_POLICY_RUN_EXIT_NODE] = "RunExitNode",
    [TS_POLICY_OFFER_ROUTES] = "OfferRoutes",
    [TS_POLICY_LAN_ACCESS] = "LocalNetworkAccess",
    [TS_POLICY_SUBNET_ROUTES] = "SubnetRoutes",
    [TS_POLICY_TAILSCALE_DNS] = "TailscaleDNS",
    [TS_POLICY_CONTROL_SERVER] = "ControlServer",
    [TS_POLICY_TRUSTED_NETWORKS] = "TrustedNetworks",
    [TS_POLICY_SERVE] = "Serve",
    [TS_POLICY_FUNNEL] = "Funnel",
    [TS_POLICY_SSH] = "SSH",
    [TS_POLICY_TAILDRIVE] = "Taildrive",
};

const char *ts_policy_key(ts_policy_item item)
{
    return (unsigned)item < TS_POLICY_N_ITEMS ? keys[item] : NULL;
}

bool ts_policy_item_from_key(const char *key, ts_policy_item *item)
{
    for (int i = 0; i < TS_POLICY_N_ITEMS; i++) {
        if (strcmp(key, keys[i]) == 0) {
            *item = (ts_policy_item)i;
            return true;
        }
    }
    return false;
}

bool ts_policy_value_parse(const char *text, ts_policy_value *value)
{
    if (strcmp(text, "show") == 0)
        *value = TS_POLICY_SHOW;
    else if (strcmp(text, "lock") == 0)
        *value = TS_POLICY_LOCK;
    else if (strcmp(text, "hide") == 0)
        *value = TS_POLICY_HIDE;
    else
        return false;
    return true;
}

ts_policy_value ts_policy_get(const ts_policy *policy, ts_policy_item item)
{
    ts_policy_value value;

    if ((unsigned)item >= TS_POLICY_N_ITEMS)
        return TS_POLICY_LOCK;
    switch (policy->state) {
    case TS_POLICY_NONE:
        return TS_POLICY_SHOW;
    case TS_POLICY_READ:
        value = policy->values[item];
        return value == TS_POLICY_SHOW || value == TS_POLICY_HIDE ? value : TS_POLICY_LOCK;
    case TS_POLICY_FAILED:
    default:
        return TS_POLICY_LOCK;
    }
}

bool ts_policy_allows(const ts_policy *policy, ts_policy_item item)
{
    return ts_policy_get(policy, item) == TS_POLICY_SHOW;
}

/* ---- tailscaled's own policy ---- */

/* The settings object's member for key, if it's an object without an error: else
 * TS_JSON_NONE, as tailscaled counts such a setting as unset. */
static size_t setting_value(const ts_json_doc *doc, size_t settings, const char *key)
{
    size_t item = ts_json_object_get(doc, settings, key);
    size_t error;

    if (ts_json_type_at(doc, item) != TS_JSON_OBJECT)
        return TS_JSON_NONE;
    error = ts_json_object_get(doc, item, "Error");
    if (error != TS_JSON_NONE && ts_json_type_at(doc, error) != TS_JSON_NULL)
        return TS_JSON_NONE;
    return ts_json_object_get(doc, item, "Value");
}

/* A boolean setting: true only when it's set to true. */
static bool setting_true(const ts_json_doc *doc, size_t settings, const char *key)
{
    bool value = false;

    return ts_json_get_bool(doc, setting_value(doc, settings, key), &value) && value;
}

/* A preference setting: "always" or "never", else the user decides, as tailscaled reads it. */
static ts_daemon_choice setting_choice(const ts_json_doc *doc, size_t settings, const char *key)
{
    size_t value = setting_value(doc, settings, key);

    if (ts_json_string_equals(doc, value, "always"))
        return TS_DAEMON_ALWAYS;
    if (ts_json_string_equals(doc, value, "never"))
        return TS_DAEMON_NEVER;
    return TS_DAEMON_USER_DECIDES;
}

bool ts_daemon_policy_parse(const char *json, size_t len, ts_daemon_policy *out)
{
    ts_json_doc doc;
    ts_json_type type;
    size_t settings;
    bool ok;

    memset(out, 0, sizeof *out);
    if (ts_json_parse(&doc, json, len) != TS_JSON_OK)
        return false;
    type = ts_json_type_at(&doc, 0);
    ok = type == TS_JSON_OBJECT || type == TS_JSON_NULL;
    settings = type == TS_JSON_OBJECT ? ts_json_object_get(&doc, 0, "Settings") : TS_JSON_NONE;
    if (ok && ts_json_type_at(&doc, settings) == TS_JSON_OBJECT) {
        /* tailscaled won't change the exit node while either is there, though it can't be read. */
        out->exit_node_id = ts_json_object_get(&doc, settings, "ExitNodeID") != TS_JSON_NONE;
        out->exit_node_ip = ts_json_object_get(&doc, settings, "ExitNodeIP") != TS_JSON_NONE;
        out->exit_node_override = setting_true(&doc, settings, "ExitNode.AllowOverride");
        out->always_on = setting_true(&doc, settings, "AlwaysOn.Enabled");
        out->run_exit_node = setting_choice(&doc, settings, "AdvertiseExitNode");
        out->lan_access = setting_choice(&doc, settings, "ExitNodeAllowLANAccess");
        out->subnet_routes = setting_choice(&doc, settings, "UseTailscaleSubnets");
        out->tailscale_dns = setting_choice(&doc, settings, "UseTailscaleDNSSettings");
        /* A string, as tailscaled reads it, puts its server in place of the user's: an empty one,
         * tailscaled's default. */
        out->login_url = ts_json_type_at(&doc, setting_value(&doc, settings, "LoginURL")) ==
                         TS_JSON_STRING;
    }
    ts_json_free(&doc);
    return ok;
}

const char *ts_daemon_policy_sets(const ts_daemon_policy *daemon, ts_policy_item item,
                                  const ts_prefs *prefs)
{
    switch (item) {
    case TS_POLICY_EXIT_NODES:
        if (daemon->exit_node_override)
            return NULL;
        return daemon->exit_node_id ? "ExitNodeID" : daemon->exit_node_ip ? "ExitNodeIP" : NULL;
    case TS_POLICY_LOG_OUT:
        /* Logging out disconnects, which it refuses while it keeps this device connected. */
        return daemon->always_on && prefs->want_running ? "AlwaysOn.Enabled" : NULL;
    case TS_POLICY_RUN_EXIT_NODE:
        return daemon->run_exit_node != TS_DAEMON_USER_DECIDES ? "AdvertiseExitNode" : NULL;
    case TS_POLICY_LAN_ACCESS:
        return daemon->lan_access != TS_DAEMON_USER_DECIDES ? "ExitNodeAllowLANAccess" : NULL;
    case TS_POLICY_SUBNET_ROUTES:
        return daemon->subnet_routes != TS_DAEMON_USER_DECIDES ? "UseTailscaleSubnets" : NULL;
    case TS_POLICY_TAILSCALE_DNS:
        return daemon->tailscale_dns != TS_DAEMON_USER_DECIDES ? "UseTailscaleDNSSettings" : NULL;
    case TS_POLICY_CONTROL_SERVER:
        return daemon->login_url ? "LoginURL" : NULL;
    case TS_POLICY_ACCOUNTS:
    case TS_POLICY_ADMIN_CONSOLE:
    case TS_POLICY_TAILDROP:
    case TS_POLICY_OFFER_ROUTES:
    case TS_POLICY_TRUSTED_NETWORKS:
    case TS_POLICY_N_ITEMS:
    default:
        return NULL;
    }
}

ts_item_state ts_policy_item_state(const ts_policy *policy, const ts_daemon_policy *daemon,
                                   ts_policy_item item, const ts_prefs *prefs)
{
    ts_policy_value value = ts_policy_get(policy, item);

    if (value == TS_POLICY_HIDE)
        return TS_ITEM_HIDDEN;
    if (daemon != NULL && ts_daemon_policy_sets(daemon, item, prefs) != NULL)
        return TS_ITEM_ENFORCED;
    return value == TS_POLICY_SHOW ? TS_ITEM_SHOWN : TS_ITEM_LOCKED;
}
