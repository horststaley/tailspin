#include "status.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fields.h"
#include "i18n.h"
#include "json.h"
#include "strbuf.h"

ts_backend_state ts_backend_state_from_string(const char *s)
{
    static const struct {
        const char *name;
        ts_backend_state state;
    } states[] = {
        {"NoState", TS_BACKEND_NO_STATE},
        {"NeedsLogin", TS_BACKEND_NEEDS_LOGIN},
        {"NeedsMachineAuth", TS_BACKEND_NEEDS_MACHINE_AUTH},
        {"Stopped", TS_BACKEND_STOPPED},
        {"Starting", TS_BACKEND_STARTING},
        {"Running", TS_BACKEND_RUNNING},
    };

    for (size_t i = 0; i < sizeof states / sizeof states[0]; i++) {
        if (strcmp(s, states[i].name) == 0)
            return states[i].state;
    }
    return TS_BACKEND_UNKNOWN;
}

char *ts_status_debug_line(const ts_status *status, const char *error)
{
    ts_strbuf b;

    ts_strbuf_init(&b);
    if (status == NULL && error != NULL) {
        ts_strbuf_append_str(&b, "tailscaled: couldn't be read: ");
        ts_strbuf_append_str(&b, error);
    } else if (status == NULL) {
        ts_strbuf_append_str(&b, "tailscaled: not read yet");
    } else {
        ts_strbuf_append_str(&b, "tailscaled ");
        ts_strbuf_append_str(&b, status->version != NULL && status->version[0] != '\0'
                                     ? status->version
                                     : "(no version given)");
        ts_strbuf_append_str(&b, ", ");
        if (status->backend_state_text == NULL || status->backend_state_text[0] == '\0') {
            ts_strbuf_append_str(&b, "(no state given)");
        } else {
            ts_strbuf_append_str(&b, status->backend_state_text);
            if (status->backend_state == TS_BACKEND_UNKNOWN)
                ts_strbuf_append_str(&b, " (a state Tailspin doesn't know)");
        }
    }
    ts_strbuf_append_str(&b, "\n");
    return ts_strbuf_finish(&b, NULL);
}

bool ts_logged_in(ts_backend_state state, const ts_prefs *prefs)
{
    if (ts_prefs_hold_login(prefs))
        return true;
    switch (state) {
    case TS_BACKEND_NEEDS_MACHINE_AUTH:
    case TS_BACKEND_STOPPED:
    case TS_BACKEND_STARTING:
    case TS_BACKEND_RUNNING:
        return true;
    case TS_BACKEND_UNKNOWN:
    case TS_BACKEND_NO_STATE:
    case TS_BACKEND_NEEDS_LOGIN:
    default:
        return false;
    }
}

bool ts_logged_out(ts_backend_state state, const ts_prefs *prefs)
{
    return state == TS_BACKEND_NEEDS_LOGIN && !ts_logged_in(state, prefs);
}

bool ts_can_log_out(ts_backend_state state, const ts_prefs *prefs)
{
    return ts_logged_in(state, prefs) && !prefs->logged_out;
}

static void peer_clear(ts_peer *p)
{
    free(p->id);
    free(p->name);
    free(p->host_name);
    free(p->dns_name);
    free(p->os);
    free(p->owner);
    free(p->owner_name);
    free(p->cur_addr);
    free(p->relay);
    free(p->peer_relay);
    ts_strings_free(p->ips, p->n_ips);
    ts_strings_free(p->routes, p->n_routes);
    ts_strings_free(p->allowed_ips, p->n_allowed_ips);
    free(p->location.country);
    free(p->location.country_code);
    free(p->location.city);
    free(p->location.city_code);
    memset(p, 0, sizeof *p);
}

/* User id's entry in the status's User map, or TS_JSON_NONE. */
static size_t user_entry(const ts_json_doc *doc, size_t users, int64_t id)
{
    char key[24];
    int len = snprintf(key, sizeof key, "%" PRId64, id);

    if (len < 0 || (size_t)len >= sizeof key)
        return TS_JSON_NONE;
    return ts_json_object_get(doc, users, key);
}

/* The control server's user for tagged nodes, as Tailscale's names it. */
#define TAGGED_DEVICES "tagged-devices"

static bool parse_peer(const ts_json_doc *doc, size_t obj, size_t users, ts_peer *p)
{
    size_t location = ts_json_object_get(doc, obj, "Location");
    size_t host_keys = ts_json_object_get(doc, obj, "sshHostKeys");
    size_t tags = ts_json_object_get(doc, obj, "Tags");
    size_t user, dns_len;

    memset(p, 0, sizeof *p);
    if (!ts_field_string(doc, obj, "ID", &p->id) ||
        !ts_field_string(doc, obj, "HostName", &p->host_name) ||
        !ts_field_string(doc, obj, "DNSName", &p->dns_name) ||
        !ts_field_string(doc, obj, "OS", &p->os) ||
        !ts_field_string(doc, obj, "CurAddr", &p->cur_addr) ||
        !ts_field_string(doc, obj, "Relay", &p->relay) ||
        !ts_field_string(doc, obj, "PeerRelay", &p->peer_relay) ||
        !ts_field_strings(doc, obj, "TailscaleIPs", &p->ips, &p->n_ips) ||
        !ts_field_strings(doc, obj, "PrimaryRoutes", &p->routes, &p->n_routes) ||
        !ts_field_strings(doc, obj, "AllowedIPs", &p->allowed_ips, &p->n_allowed_ips) ||
        !ts_field_string(doc, location, "Country", &p->location.country) ||
        !ts_field_string(doc, location, "CountryCode", &p->location.country_code) ||
        !ts_field_string(doc, location, "City", &p->location.city) ||
        !ts_field_string(doc, location, "CityCode", &p->location.city_code) ||
        !ts_field_time(doc, obj, "Created", &p->created) ||
        !ts_field_time(doc, obj, "LastSeen", &p->last_seen) ||
        !ts_field_time(doc, obj, "LastHandshake", &p->last_handshake))
        goto fail;
    p->location.priority = ts_field_int64(doc, location, "Priority");

    dns_len = strlen(p->dns_name);
    if (dns_len > 0 && p->dns_name[dns_len - 1] == '.')
        p->dns_name[dns_len - 1] = '\0';
    if (p->dns_name[0] != '\0')
        p->name = strndup(p->dns_name, strcspn(p->dns_name, "."));
    else
        p->name = strdup(p->host_name[0] != '\0' ? p->host_name : p->id);
    if (p->name == NULL)
        goto fail;
    p->user_id = ts_field_int64(doc, obj, "UserID");
    user = user_entry(doc, users, p->user_id);
    if (!ts_field_string(doc, user, "LoginName", &p->owner) ||
        !ts_field_string(doc, user, "DisplayName", &p->owner_name))
        goto fail;
    p->tagged = (ts_json_type_at(doc, tags) == TS_JSON_ARRAY && ts_json_count(doc, tags) > 0) ||
                strcmp(p->owner, TAGGED_DEVICES) == 0;

    p->rx_bytes = ts_field_int64(doc, obj, "RxBytes");
    p->tx_bytes = ts_field_int64(doc, obj, "TxBytes");
    p->online = ts_field_bool(doc, obj, "Online");
    p->active = ts_field_bool(doc, obj, "Active");
    p->exit_node = ts_field_bool(doc, obj, "ExitNode");
    p->exit_node_option = ts_field_bool(doc, obj, "ExitNodeOption");
    p->runs_ssh =
        ts_json_type_at(doc, host_keys) == TS_JSON_ARRAY && ts_json_count(doc, host_keys) > 0;
    p->taildrop_target = ts_taildrop_target_from_int(ts_field_int64(doc, obj, "TaildropTarget"));
    return true;

fail:
    peer_clear(p);
    return false;
}

static bool ends_with(const char *s, const char *suffix)
{
    size_t n = strlen(s), m = strlen(suffix);

    return n >= m && strcmp(s + n - m, suffix) == 0;
}

bool ts_peer_is_mullvad(const ts_peer *peer)
{
    return peer->exit_node_option && ends_with(peer->dns_name, "mullvad.ts.net");
}

static bool parse_peers(const ts_json_doc *doc, size_t users, ts_status *out)
{
    size_t map = ts_json_object_get(doc, 0, "Peer");
    size_t count = ts_json_type_at(doc, map) == TS_JSON_OBJECT ? ts_json_count(doc, map) : 0;
    size_t key = ts_json_first(doc, map);

    if (count == 0)
        return true;
    out->peers = calloc(count, sizeof *out->peers);
    out->mullvad = calloc(count, sizeof *out->mullvad);
    if (out->peers == NULL || out->mullvad == NULL)
        return false;
    for (size_t m = 0; m < count && key != TS_JSON_NONE; m++) {
        size_t value = key + 1;
        /* Nodes of users this tailnet shares a device with; tailscaled hides them. */
        if (ts_json_type_at(doc, value) == TS_JSON_OBJECT &&
            !ts_field_bool(doc, value, "ShareeNode")) {
            ts_peer *p = &out->peers[out->n_peers];
            if (!parse_peer(doc, value, users, p))
                return false;
            if (p->id[0] == '\0') {
                /* Without a stable ID it has left the network map; nothing to show. */
                peer_clear(p);
            } else if (!ts_peer_is_mullvad(p)) {
                out->n_peers++;
            } else if (!p->exit_node) {
                /* tailscaled lists every Mullvad exit node; `tailscale status` shows only the one
                 * in use. */
                out->mullvad[out->n_mullvad++] = *p;
                memset(p, 0, sizeof *p);
            } else {
                out->n_peers++;
                if (!parse_peer(doc, value, users, &out->mullvad[out->n_mullvad]))
                    return false;
                out->n_mullvad++;
            }
        }
        key = ts_json_skip(doc, value);
    }
    return true;
}

/* Adds the capability string token names to caps, but for one that holds U+0000, which Tailspin's
 * strings can't, and which is left out. False when memory runs out. */
static bool add_cap(const ts_json_doc *doc, size_t token, char **caps, size_t *n)
{
    char *cap;

    if (ts_json_string_holds_nul(doc, token))
        return true;
    cap = ts_json_get_string(doc, token);
    if (cap == NULL)
        return false;
    caps[(*n)++] = cap;
    return true;
}

/* A node's capabilities: its CapMap's names, then its Capabilities' strings; names holding U+0000
 * are left out. False only when memory runs out, rather than leave one out: before tailscaled
 * 1.48, a warning left out would read as the tailnet allowing HTTPS or Funnel. */
static bool parse_caps(const ts_json_doc *doc, size_t node, char ***out, size_t *n)
{
    size_t map = ts_json_object_get(doc, node, "CapMap");
    size_t list = ts_json_object_get(doc, node, "Capabilities");
    size_t n_map = ts_json_type_at(doc, map) == TS_JSON_OBJECT ? ts_json_count(doc, map) : 0;
    size_t n_list = ts_json_type_at(doc, list) == TS_JSON_ARRAY ? ts_json_count(doc, list) : 0;
    char **caps;
    bool ok = true;

    *out = NULL;
    *n = 0;
    if (n_map + n_list == 0)
        return true;
    caps = calloc(n_map + n_list, sizeof *caps);
    if (caps == NULL)
        return false;
    for (size_t m = 0, k = ts_json_first(doc, map); ok && m < n_map && k != TS_JSON_NONE;
         m++, k = ts_json_skip(doc, k + 1))
        ok = add_cap(doc, k, caps, n);
    for (size_t m = 0, i = ts_json_first(doc, list); ok && m < n_list && i != TS_JSON_NONE;
         m++, i = ts_json_skip(doc, i)) {
        if (ts_json_type_at(doc, i) == TS_JSON_STRING)
            ok = add_cap(doc, i, caps, n);
    }
    if (!ok) {
        ts_strings_free(caps, *n);
        *n = 0;
        return false;
    }
    *out = caps;
    return true;
}

bool ts_status_parse(const char *json, size_t len, ts_status *out)
{
    ts_json_doc doc;
    size_t users, self, tailnet;
    bool ok;

    memset(out, 0, sizeof *out);
    if (ts_json_parse(&doc, json, len) != TS_JSON_OK)
        return false;
    if (ts_json_type_at(&doc, 0) != TS_JSON_OBJECT) {
        ts_json_free(&doc);
        return false;
    }
    users = ts_json_object_get(&doc, 0, "User");
    self = ts_json_object_get(&doc, 0, "Self");
    tailnet = ts_json_object_get(&doc, 0, "CurrentTailnet");

    ok = ts_field_string(&doc, 0, "BackendState", &out->backend_state_text) &&
         ts_field_string(&doc, 0, "Version", &out->version) &&
         ts_field_string(&doc, 0, "AuthURL", &out->auth_url) &&
         ts_field_string(&doc, 0, "MagicDNSSuffix", &out->magic_dns_suffix) &&
         ts_field_string(&doc, tailnet, "Name", &out->tailnet) &&
         ts_field_strings(&doc, 0, "Health", &out->health, &out->n_health);
    if (ok) {
        out->backend_state = ts_backend_state_from_string(out->backend_state_text);
        out->magic_dns = ts_field_bool(&doc, tailnet, "MagicDNSEnabled");
    }
    if (ok && ts_json_type_at(&doc, self) == TS_JSON_OBJECT) {
        ok = parse_peer(&doc, self, users, &out->self) &&
             parse_caps(&doc, self, &out->self_caps, &out->n_self_caps);
        out->have_self = ok;
    }
    if (ok)
        ok = parse_peers(&doc, users, out);

    ts_json_free(&doc);
    if (!ok)
        ts_status_clear(out);
    return ok;
}

void ts_status_clear(ts_status *status)
{
    free(status->backend_state_text);
    free(status->version);
    free(status->auth_url);
    free(status->tailnet);
    free(status->magic_dns_suffix);
    ts_strings_free(status->health, status->n_health);
    peer_clear(&status->self);
    ts_strings_free(status->self_caps, status->n_self_caps);
    for (size_t i = 0; i < status->n_peers; i++)
        peer_clear(&status->peers[i]);
    free(status->peers);
    for (size_t i = 0; i < status->n_mullvad; i++)
        peer_clear(&status->mullvad[i]);
    free(status->mullvad);
    memset(status, 0, sizeof *status);
}

const ts_peer *ts_status_find_peer(const ts_status *status, const char *id)
{
    if (id == NULL || id[0] == '\0')
        return NULL;
    for (size_t i = 0; i < status->n_peers; i++) {
        if (strcmp(status->peers[i].id, id) == 0)
            return &status->peers[i];
    }
    return NULL;
}

bool ts_status_lists_first(const ts_status *status, const ts_peer *node)
{
    const ts_peer *peer = ts_status_find_peer(status, node->id);

    if (peer == node)
        return true;
    if (!ts_peer_is_mullvad(node) || (peer != NULL && !ts_peer_is_mullvad(peer)))
        return false;
    /* With a peer of its ID, the Mullvad node in use, that peer's copy in the Mullvad list, which
     * alone of them is in use; else the first with its ID. */
    for (size_t i = 0; i < status->n_mullvad; i++) {
        if (strcmp(status->mullvad[i].id, node->id) == 0 &&
            (peer == NULL || status->mullvad[i].exit_node))
            return &status->mullvad[i] == node;
    }
    return false;
}

static bool contains(char *const *items, size_t n, const char *item)
{
    for (size_t i = 0; i < n; i++) {
        if (strcmp(items[i], item) == 0)
            return true;
    }
    return false;
}

bool ts_peer_route_approved(const ts_peer *peer, const char *route)
{
    return contains(peer->routes, peer->n_routes, route) ||
           contains(peer->allowed_ips, peer->n_allowed_ips, route);
}

void ts_peer_describe_connection(const ts_peer *peer, char *buf, size_t size)
{
    int written;

    if (size == 0)
        return;
    if (!peer->active)
        written = snprintf(buf, size, _("Idle"));
    else if (peer->cur_addr[0] != '\0')
        /* Translators: a connection straight to the device, at its address. */
        written = snprintf(buf, size, _("Direct, %s"), peer->cur_addr);
    else if (peer->peer_relay[0] != '\0')
        written = snprintf(buf, size, _("Through peer relay %s"), peer->peer_relay);
    else if (peer->relay[0] != '\0')
        written = snprintf(buf, size, _("Relayed through DERP %s"), peer->relay);
    else
        written = snprintf(buf, size, _("Active"));
    /* "" if snprintf failed, as C lets it for a text longer than INT_MAX bytes, leaving buf as it
     * may. */
    if (written < 0)
        buf[0] = '\0';
    ts_format_trim(buf, size);
}

bool ts_status_self_has_cap(const ts_status *status, const char *cap)
{
    for (size_t i = 0; i < status->n_self_caps; i++) {
        if (strcmp(status->self_caps[i], cap) == 0)
            return true;
    }
    return false;
}
