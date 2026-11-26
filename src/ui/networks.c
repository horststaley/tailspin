#include "ui/networks.h"

#include <glib/gi18n.h>
#include <string.h>

#include "core/policy.h"
#include "core/status.h"
#include "core/suggest.h"
#include "ui/client.h"
#include "ui/policy-file.h"

#define NM_NAME "org.freedesktop.NetworkManager"
#define NM_PATH "/org/freedesktop/NetworkManager"
#define NM_IFACE "org.freedesktop.NetworkManager"
#define ACTIVE_IFACE "org.freedesktop.NetworkManager.Connection.Active"
#define SETTINGS_PATH "/org/freedesktop/NetworkManager/Settings"
#define SETTINGS_IFACE "org.freedesktop.NetworkManager.Settings"
#define CONNECTION_IFACE "org.freedesktop.NetworkManager.Settings.Connection"
#define PROPERTIES_IFACE "org.freedesktop.DBus.Properties"
#define WIFI_TYPE "802-11-wireless"
#define WIRED_TYPE "802-3-ethernet"
/* An active connection's state once it's up: NM_ACTIVE_CONNECTION_STATE_ACTIVATED. */
#define ACTIVATED 2
#define CALL_TIMEOUT_MS 10000

enum {
    MANAGER_CHANGED,
    ACTIVE_STATE_CHANGED,
    NEW_CONNECTION,
    CONNECTION_REMOVED,
    CONNECTION_UPDATED,
    N_SUBSCRIPTIONS
};

struct _TsNetworks {
    GObject parent_instance;

    GDBusConnection *bus;
    TsSettings *settings;
    TsActions *actions;
    ts_localapi_addr addr;
    GCancellable *cancellable; /* cancelled as it's disposed */
    guint watch;               /* of NetworkManager's name */
    gboolean has_manager;
    guint subscriptions[N_SUBSCRIPTIONS];
    guint reading;         /* bumped as the network the computer is on is read again: an older read
                            * is dropped */
    guint listing;         /* the same for the connections */
    gboolean listing_now;  /* a read of the connections is under way */
    gboolean list_again;   /* and they changed meanwhile */
    char *current;         /* the network the computer is on, by key, or NULL */
    char *current_name;
    GPtrArray *saved;      /* the networks NetworkManager has connections for, of TsNetwork */
    GPtrArray *list;       /* those, and those marked it has none for */
    /* The rules: one runs at a time, and the last network joined while it does goes next. */
    char *joined;          /* the network joined last, its rule acting or not; NULL once another
                            * is joined while that rule runs, or it's marked anew while the
                            * computer is off it, so that joining it again acts */
    char *pending;         /* a network joined while a rule ran, or NULL */
    char *pending_name;
    guint pending_hand;    /* hand_chosen as it was joined, or marked anew */
    gboolean pending_forced; /* its rule acts though it's the network joined last: marked anew */
    gboolean ruling;       /* a rule reads tailscaled's state, or runs its action */
    guint retry_id;        /* the wait to try a rule again, as it failed as tailscaled wasn't
                            * ready; 0 while it waits for its network, which the computer left */
    char *retry_key;       /* its network, while there's a rule to try again */
    char *retry_name;
    guint retry_attempt;   /* the try it'll be: 1 for the first one again */
    gboolean retry_seen;   /* tailscaled's exit node as a try read it last, which a try again
                            * leaves be if it changed since, as chosen by hand */
    char *retry_exit_node, *retry_auto;
    /* Exit nodes chosen through the actions, as by hand, not by a rule: those chosen, which a try
     * begun before one leaves be, and those under way, which a try waits for. */
    guint hand_chosen;
    guint hand_running;
};

G_DEFINE_FINAL_TYPE(TsNetworks, ts_networks, G_TYPE_OBJECT)

enum { CHANGED, RULED, N_SIGNALS };
static guint signals[N_SIGNALS];

static void network_free(gpointer data)
{
    TsNetwork *n = data;

    g_free(n->key);
    g_free(n->name);
    g_free(n);
}

static TsNetwork *network_new(const char *key, const char *name, ts_network_kind kind,
                              gboolean saved)
{
    TsNetwork *n = g_new0(TsNetwork, 1);

    n->key = g_strdup(key);
    n->name = g_utf8_make_valid(name, -1);
    n->kind = kind;
    n->saved = saved;
    return n;
}

/* A network's ID as people read it: valid UTF-8. */
static char *id_name(const unsigned char *id, size_t len)
{
    return g_utf8_make_valid((const char *)id, (gssize)len);
}

static int compare_networks(gconstpointer a, gconstpointer b)
{
    const TsNetwork *x = *(TsNetwork *const *)a, *y = *(TsNetwork *const *)b;
    char *fx = g_utf8_casefold(x->name, -1), *fy = g_utf8_casefold(y->name, -1);
    int order = g_utf8_collate(fx, fy);

    g_free(fx);
    g_free(fy);
    return order != 0 ? order : strcmp(x->key, y->key);
}

static gboolean listed(GPtrArray *networks, const char *key)
{
    for (guint i = 0; i < networks->len; i++) {
        if (strcmp(((TsNetwork *)g_ptr_array_index(networks, i))->key, key) == 0)
            return TRUE;
    }
    return FALSE;
}

/* The list again: the saved networks, and those marked that NetworkManager has none for. */
static void update_list(TsNetworks *self)
{
    GPtrArray *list = g_ptr_array_new_with_free_func(network_free);

    for (guint i = 0; i < self->saved->len; i++) {
        const TsNetwork *n = g_ptr_array_index(self->saved, i);

        g_ptr_array_add(list, network_new(n->key, n->name, n->kind, TRUE));
    }
    for (int t = TS_TRUST_TRUSTED; t <= TS_TRUST_UNTRUSTED; t++) {
        for (const char *const *key = ts_settings_get_networks(self->settings, (ts_trust)t);
             *key != NULL; key++) {
            unsigned char id[TS_CONNECTION_ID_MAX];
            ts_network_kind kind;
            size_t len;
            char *name;

            if (listed(list, *key) || !ts_network_key_parse(*key, &kind, id, &len))
                continue;
            name = id_name(id, len);
            g_ptr_array_add(list, network_new(*key, name, kind, FALSE));
            g_free(name);
        }
    }
    g_ptr_array_sort(list, compare_networks);
    g_ptr_array_unref(self->list);
    self->list = list;
}

/* ---- The rules ---- */

/* A rule acting: what it read, and what it does. */
typedef struct {
    TsNetworks *self; /* a reference */
    char *key;        /* the network joined */
    char *name;       /* and its name, for people */
    ts_trust trust;
    char *chosen;     /* the exit node for untrusted networks, as the rule began */
    char *label;      /* the exit node it turns on, for people */
    ts_action action; /* the one it ran last */
    guint attempt;    /* 0 for the first try */
    gboolean again;   /* it failed as tailscaled wasn't ready: it's tried again */
    gboolean waited;  /* it only waited for an exit node being chosen by hand: tried again as the
                       * same try, which neither tells of its failure nor counts */
    gboolean seen;    /* tailscaled's exit node, and how it chooses it, as a try read them last */
    char *seen_exit_node, *seen_auto;
    guint hand_chosen; /* the exit nodes chosen through the actions as the try began */
} Rule;

static void rule_free(Rule *rule)
{
    g_object_unref(rule->self);
    g_free(rule->key);
    g_free(rule->name);
    g_free(rule->seen_exit_node);
    g_free(rule->seen_auto);
    g_free(rule->chosen);
    g_free(rule->label);
    g_free(rule);
}

static void run_pending(TsNetworks *self);
static void start_rule(TsNetworks *self, const char *key, const char *name, guint attempt,
                       const Rule *before, guint hand_chosen);

/* Drops the rule to try again, if any. */
static void drop_retry(TsNetworks *self)
{
    g_clear_handle_id(&self->retry_id, g_source_remove);
    g_clear_pointer(&self->retry_key, g_free);
    g_clear_pointer(&self->retry_name, g_free);
    g_clear_pointer(&self->retry_exit_node, g_free);
    g_clear_pointer(&self->retry_auto, g_free);
    self->retry_seen = FALSE;
}

/* Tries the rule again, unless a rule runs: while the computer is off the network a moment, as
 * when the Wi-Fi drops, it waits till the computer joins it again (see join). */
static gboolean on_retry(gpointer data)
{
    TsNetworks *self = data;
    Rule before = {.seen = self->retry_seen,
                   .seen_exit_node = self->retry_exit_node,
                   .seen_auto = self->retry_auto};
    char *key, *name;

    self->retry_id = 0;
    if (self->current == NULL)
        return G_SOURCE_REMOVE;
    key = g_steal_pointer(&self->retry_key);
    name = g_steal_pointer(&self->retry_name);
    self->retry_exit_node = self->retry_auto = NULL; /* now before's */
    if (!self->ruling && g_strcmp0(key, self->current) == 0)
        start_rule(self, key, name, self->retry_attempt, &before, self->hand_chosen);
    drop_retry(self);
    g_free(before.seen_exit_node);
    g_free(before.seen_auto);
    g_free(key);
    g_free(name);
    return G_SOURCE_REMOVE;
}

/* A rule ended: it's tried again later if it failed as tailscaled wasn't ready, unless another
 * network was joined meanwhile, or this one marked anew, whose rule goes next. */
static void rule_done(Rule *rule)
{
    TsNetworks *self = rule->self;
    gboolean superseded = self->pending != NULL &&
                          (self->pending_forced || strcmp(self->pending, rule->key) != 0);

    self->ruling = FALSE;
    g_object_ref(self);
    if (rule->again && (rule->waited || rule->attempt < TS_NETWORKS_RETRIES) && !superseded &&
        g_strcmp0(self->joined, rule->key) == 0 && self->hand_chosen == rule->hand_chosen &&
        !g_cancellable_is_cancelled(self->cancellable)) {
        drop_retry(self);
        self->retry_key = g_strdup(rule->key);
        self->retry_name = g_strdup(rule->name);
        self->retry_attempt = rule->waited ? rule->attempt : rule->attempt + 1;
        self->retry_seen = rule->seen;
        self->retry_exit_node = g_strdup(rule->seen_exit_node);
        self->retry_auto = g_strdup(rule->seen_auto);
        self->retry_id = g_timeout_add(TS_NETWORKS_RETRY_MS, on_retry, self);
    }
    rule_free(rule);
    run_pending(self);
    g_object_unref(self);
}

/* Says what a rule did, or why it couldn't: reason, after a colon, if it failed, but for a rule
 * tried again, whose failure was told as it was first tried. */
static void tell(Rule *rule, const char *reason)
{
    gboolean on = rule->trust == TS_TRUST_UNTRUSTED;
    const char *summary;
    char *body;

    if (reason != NULL && rule->attempt > 0)
        return;
    if (reason == NULL) {
        summary = on ? _("Exit Node Turned On") : _("Exit Node Turned Off");
        body = on ? g_strdup_printf(_("This computer joined “%s”, a network you don't trust, so "
                                      "Tailspin turned on the exit node: %s."),
                                    rule->name, rule->label)
                  : g_strdup_printf(_("This computer joined “%s”, a network you trust, so Tailspin "
                                      "turned the exit node off."),
                                    rule->name);
    } else {
        summary = on ? _("Couldn't Turn On the Exit Node") : _("Couldn't Turn Off the Exit Node");
        body = on ? g_strdup_printf(_("This computer joined “%s”, a network you don't trust, but "
                                      "Tailspin couldn't turn on the exit node: %s"),
                                    rule->name, reason)
                  : g_strdup_printf(_("This computer joined “%s”, a network you trust, but "
                                      "Tailspin couldn't turn the exit node off: %s"),
                                    rule->name, reason);
    }
    g_signal_emit(rule->self, signals[RULED], 0, reason != NULL, summary, body);
    g_free(body);
}

static void on_rule_done(GObject *source, GAsyncResult *result, gpointer data)
{
    Rule *rule = data;
    GError *error = NULL;

    if (ts_actions_run_finish(TS_ACTIONS(source), result, &error)) {
        tell(rule, NULL);
    } else {
        /* Without what failed, "Couldn't change the exit node", which the message says itself. */
        const char *why = ts_action_failure_reason(rule->action, error->message);

        /* tailscaled couldn't be reached or read, or had no exit node to choose yet. */
        rule->again = g_error_matches(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_FAILED) ||
                      g_error_matches(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NO_EXIT_NODE);
        tell(rule, why);
        g_error_free(error);
    }
    rule_done(rule);
}

/* The exit node with this stable ID, Mullvad's too, or NULL. */
static const ts_peer *find_exit_node(const ts_status *status, const char *id)
{
    const ts_peer *peer = ts_status_find_peer(status, id);

    for (size_t i = 0; peer == NULL && i < status->n_mullvad; i++) {
        if (strcmp(status->mullvad[i].id, id) == 0)
            peer = &status->mullvad[i];
    }
    return peer;
}

/* Runs the action the rule asks for, as a network's rule (see ts_actions_run_for). */
static void run_action(Rule *rule, ts_action action, const char *target)
{
    GVariantDict data;

    g_variant_dict_init(&data, NULL);
    g_variant_dict_insert(&data, "network-rule", "b", TRUE);
    rule->action = action;
    ts_actions_run_for(rule->self->actions, action, target, g_variant_dict_end(&data),
                       on_rule_done, rule);
}

/* Whether an action chooses the exit node, or stops using one, asked for by another than a
 * network's rule, as from the window, the tray, D-Bus or the command line: by hand. */
static gboolean by_hand(int action, GVariant *platform_data)
{
    gboolean rule = FALSE;

    if (platform_data != NULL)
        g_variant_lookup(platform_data, "network-rule", "b", &rule);
    return !rule && (action == TS_ACTION_USE_EXIT_NODE || action == TS_ACTION_EXIT_NODE ||
                     action == TS_ACTION_STOP_USING_EXIT_NODE);
}

/* An exit node being chosen by hand: a try waits for it (see on_rule_fetched). */
static void on_action_started(TsActions *actions, int action, GVariant *platform_data,
                              gpointer data)
{
    TsNetworks *self = data;

    (void)actions;
    if (by_hand(action, platform_data))
        self->hand_running++;
}

/* An exit node chosen by hand stands once it's chosen, so a rule to try again is dropped, and a
 * try under way leaves it be; one that couldn't be chosen leaves the exit node to the rule. */
static void on_action_done(TsActions *actions, int action, gboolean sent, const GError *error,
                           GVariant *platform_data, gpointer data)
{
    TsNetworks *self = data;

    (void)actions;
    (void)sent;
    if (!by_hand(action, platform_data))
        return;
    if (self->hand_running > 0)
        self->hand_running--;
    if (error == NULL) {
        self->hand_chosen++;
        drop_retry(self);
    }
}

/* Whether the network was marked anew since the rule began, or, for an untrusted network's rule,
 * the exit node for untrusted networks chosen anew: the rule then leaves the exit node be, as the
 * new mark's acts in its place, at once, or as the computer joins the network again (see join and
 * marked_while_off). */
static gboolean marked_anew(const Rule *rule)
{
    TsSettings *settings = rule->self->settings;

    return ts_settings_get_trust(settings, rule->key) != rule->trust ||
           (rule->trust == TS_TRUST_UNTRUSTED &&
            strcmp(ts_settings_get_untrusted_exit_node(settings), rule->chosen) != 0);
}

/* What tailscaled showed, for the rule to decide with. */
static void on_rule_fetched(GObject *source, GAsyncResult *result, gpointer data)
{
    Rule *rule = data;
    TsNetworks *self = rule->self;
    TsSnapshot *snapshot = ts_client_fetch_finish(result);
    const ts_peer *node;

    (void)source;
    if (snapshot == NULL) { /* cancelled: disposed */
        rule_done(rule);
        return;
    }
    /* Marked anew while the rule read tailscaled's state: it ends, quietly, for good. */
    if (marked_anew(rule)) {
        ts_snapshot_free(snapshot);
        rule_done(rule);
        return;
    }
    /* Tried again: an exit node chosen since the last try read tailscaled's state, by hand or by
     * another app, stands, as the network hasn't changed. */
    if (snapshot->ok && rule->seen &&
        ts_netrule_exit_node_changed(rule->seen_exit_node, rule->seen_auto, &snapshot->prefs)) {
        ts_snapshot_free(snapshot);
        rule_done(rule);
        return;
    }
    if (snapshot->ok) {
        rule->seen = TRUE;
        g_free(rule->seen_exit_node);
        g_free(rule->seen_auto);
        rule->seen_exit_node = g_strdup(snapshot->prefs.exit_node_id);
        rule->seen_auto = g_strdup(snapshot->prefs.auto_exit_node);
    }
    /* An exit node chosen by hand since the try began, which the state it read may not show yet,
     * stands: the try ends, quietly, whether it could read the state or not. One being chosen: the
     * try ends as quietly, but is tried again, unless that choice works (see on_action_done). */
    if (self->hand_chosen != rule->hand_chosen || self->hand_running > 0) {
        rule->again = rule->waited = self->hand_chosen == rule->hand_chosen;
        ts_snapshot_free(snapshot);
        rule_done(rule);
        return;
    }
    if (!snapshot->ok) {
        rule->again = TRUE;
        tell(rule, snapshot->error);
    } else if (ts_daemon_policy_sets(&snapshot->daemon_policy, TS_POLICY_EXIT_NODES,
                                     &snapshot->prefs) == NULL) {
        switch (ts_netrule_decide(rule->trust, rule->chosen, &snapshot->prefs)) {
        case TS_NETRULE_USE_EXIT_NODE:
            if (ts_is_auto_exit_node(rule->chosen)) {
                rule->label = g_strdup(_("Automatic"));
            } else if ((node = find_exit_node(&snapshot->status, rule->chosen)) != NULL) {
                rule->label = g_strdup(node->name);
            } else { /* as before tailscaled has the tailnet's map, or on another account */
                rule->again = TRUE;
                tell(rule, _("the exit node chosen for untrusted networks isn't in this tailnet."));
                break;
            }
            run_action(rule, TS_ACTION_EXIT_NODE, rule->chosen);
            ts_snapshot_free(snapshot);
            return;
        case TS_NETRULE_STOP_EXIT_NODE:
            run_action(rule, TS_ACTION_STOP_USING_EXIT_NODE, NULL);
            ts_snapshot_free(snapshot);
            return;
        case TS_NETRULE_NOTHING:
        default:
            break;
        }
    }
    ts_snapshot_free(snapshot);
    rule_done(rule);
}

/* Whether the administrator's policy, read now, lets the rules act: it doesn't hide the marks,
 * and lets the user choose exit nodes. */
static gboolean policy_allows_rules(void)
{
    TsPolicy *policy = ts_policy_read(ts_policy_file_path());
    gboolean allows = ts_policy_get(&policy->policy, TS_POLICY_TRUSTED_NETWORKS) != TS_POLICY_HIDE &&
                      ts_policy_allows(&policy->policy, TS_POLICY_EXIT_NODES);

    ts_policy_free(policy);
    return allows;
}

/* Runs the rule of the network joined last, unless one runs: if it's another network than the
 * one joined before, or marked anew, and marked, and the policies let it. */
static void run_pending(TsNetworks *self)
{
    char *key, *name;
    gboolean forced;

    if (self->ruling || self->pending == NULL)
        return;
    if (g_cancellable_is_cancelled(self->cancellable)) { /* stopped */
        g_clear_pointer(&self->pending, g_free);
        g_clear_pointer(&self->pending_name, g_free);
        return;
    }
    key = g_steal_pointer(&self->pending);
    name = g_steal_pointer(&self->pending_name);
    forced = self->pending_forced;
    self->pending_forced = FALSE;
    if (!forced && g_strcmp0(key, self->joined) == 0) {
        g_free(key);
        g_free(name);
        return;
    }
    g_free(self->joined);
    self->joined = key;
    start_rule(self, key, name, 0, NULL, self->pending_hand);
    g_free(name);
}

/* Starts the rule of the network with this key, named name, the attempt-th time it's tried again,
 * after the try before, if it's marked, and the policies let it; hand_chosen counts the exit nodes
 * chosen by hand as the network was joined, or the try again began, which those chosen since
 * stand against. */
static void start_rule(TsNetworks *self, const char *key, const char *name, guint attempt,
                       const Rule *before, guint hand_chosen)
{
    ts_trust trust = ts_settings_get_trust(self->settings, key);
    Rule *rule;

    if (trust == TS_TRUST_NONE || !policy_allows_rules())
        return;
    rule = g_new0(Rule, 1);
    rule->self = g_object_ref(self);
    rule->key = g_strdup(key);
    rule->name = g_strdup(name);
    rule->trust = trust;
    rule->attempt = attempt;
    rule->hand_chosen = hand_chosen;
    if (before != NULL) {
        rule->seen = before->seen;
        rule->seen_exit_node = g_strdup(before->seen_exit_node);
        rule->seen_auto = g_strdup(before->seen_auto);
    }
    rule->chosen = g_strdup(ts_settings_get_untrusted_exit_node(self->settings));
    self->ruling = TRUE;
    ts_client_fetch_async(&self->addr, self, self->cancellable, on_rule_fetched, rule);
}

/* The computer is on the network with this key, named name: its rule acts, if it's another
 * network than the one joined last, or forced. */
static void join(TsNetworks *self, const char *key, const char *name, gboolean forced)
{
    /* A rule tried again is the network's, as marked when it failed; joined again after a moment
     * off it, the try waits anew. */
    if (forced || g_strcmp0(key, self->retry_key) != 0)
        drop_retry(self);
    else if (self->retry_id == 0)
        self->retry_id = g_timeout_add(TS_NETWORKS_RETRY_MS, on_retry, self);
    /* Joined, or marked anew: an exit node chosen by hand from now on stands against its rule, though
     * the rule waits behind another (see start_rule). */
    if (forced || g_strcmp0(self->pending, key) != 0)
        self->pending_hand = self->hand_chosen;
    /* Another network than the one whose rule runs: that one is no longer the network joined last,
     * so joining it again, though before its rule ends, is a change, as it would be once this one's
     * rule began; its rule acts anew, with its mark and the hand choices as they are then. */
    if (self->ruling && g_strcmp0(key, self->joined) != 0)
        g_clear_pointer(&self->joined, g_free);
    /* Marked anew while its rule waited: it still acts, though the network is joined again. */
    self->pending_forced = forced || (self->pending_forced && g_strcmp0(self->pending, key) == 0);
    g_free(self->pending);
    g_free(self->pending_name);
    self->pending = g_strdup(key);
    self->pending_name = g_strdup(name);
    run_pending(self);
}

/* ---- The network the computer is on ---- */

/* A read of the network the computer is on. */
typedef struct {
    TsNetworks *self; /* a reference */
    guint generation;
    char **candidates; /* active connections, the primary first */
    guint next;        /* the one read next */
} Reading;

static void reading_free(Reading *r)
{
    g_object_unref(r->self);
    g_strfreev(r->candidates);
    g_free(r);
}

/* Whether the read is the last one begun, as NetworkManager's state hasn't changed since; frees
 * it if not, or if the call failed as it was cancelled. */
static gboolean reading_on(Reading *r, const GError *error)
{
    if (r->generation == r->self->reading &&
        !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return TRUE;
    reading_free(r);
    return FALSE;
}

/* The computer is on the network with this key, or none (NULL). */
static void set_current(TsNetworks *self, const char *key, const char *name)
{
    if (g_strcmp0(self->current, key) != 0 || g_strcmp0(self->current_name, name) != 0) {
        g_free(self->current);
        g_free(self->current_name);
        self->current = g_strdup(key);
        self->current_name = g_strdup(name);
        g_signal_emit(self, signals[CHANGED], 0);
    }
    if (key != NULL) /* none isn't a change: joining the same network again leaves its rule be */
        join(self, key, name, FALSE);
}

static void read_candidate(Reading *r);

/* A Wi-Fi connection's settings, for the candidate's network: its name, unless it's a hotspot
 * this computer makes. */
static void on_wifi_settings(GObject *source, GAsyncResult *result, gpointer data)
{
    Reading *r = data;
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    GVariant *settings, *wifi = NULL, *ssid = NULL, *mode = NULL;
    char key[TS_NETWORK_KEY_SIZE];
    const guchar *bytes;
    gsize len = 0;

    if (!reading_on(r, error)) {
        g_clear_error(&error);
        g_clear_pointer(&reply, g_variant_unref);
        return;
    }
    g_clear_error(&error);
    if (reply != NULL) {
        settings = g_variant_get_child_value(reply, 0);
        wifi = g_variant_lookup_value(settings, WIFI_TYPE, G_VARIANT_TYPE_VARDICT);
        g_variant_unref(settings);
        g_variant_unref(reply);
    }
    if (wifi != NULL) {
        ssid = g_variant_lookup_value(wifi, "ssid", G_VARIANT_TYPE_BYTESTRING);
        mode = g_variant_lookup_value(wifi, "mode", G_VARIANT_TYPE_STRING);
        g_variant_unref(wifi);
    }
    bytes = ssid != NULL ? g_variant_get_fixed_array(ssid, &len, 1) : NULL;
    if ((mode == NULL || strcmp(g_variant_get_string(mode, NULL), "ap") != 0) &&
        ts_network_key(TS_NETWORK_WIFI, bytes, len, key)) {
        char *name = id_name(bytes, len);

        set_current(r->self, key, name);
        g_free(name);
        reading_free(r);
    } else {
        read_candidate(r);
    }
    g_clear_pointer(&ssid, g_variant_unref);
    g_clear_pointer(&mode, g_variant_unref);
}

/* An active connection's properties: the network the computer is on if it's Wi-Fi or wired, and
 * up; else the next candidate is read. */
static void on_active_read(GObject *source, GAsyncResult *result, gpointer data)
{
    Reading *r = data;
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    GVariant *props;
    const char *type = NULL, *uuid = NULL, *id = NULL, *connection = NULL;
    guint32 state = 0;
    char key[TS_NETWORK_KEY_SIZE];

    if (!reading_on(r, error)) {
        g_clear_error(&error);
        g_clear_pointer(&reply, g_variant_unref);
        return;
    }
    g_clear_error(&error);
    if (reply == NULL) { /* gone meanwhile */
        read_candidate(r);
        return;
    }
    props = g_variant_get_child_value(reply, 0);
    g_variant_lookup(props, "Type", "&s", &type);
    g_variant_lookup(props, "Uuid", "&s", &uuid);
    g_variant_lookup(props, "Id", "&s", &id);
    g_variant_lookup(props, "Connection", "&o", &connection);
    g_variant_lookup(props, "State", "u", &state);
    if (state == ACTIVATED && type != NULL && strcmp(type, WIRED_TYPE) == 0 && uuid != NULL &&
        ts_network_key(TS_NETWORK_WIRED, (const unsigned char *)uuid, strlen(uuid), key)) {
        set_current(r->self, key, id != NULL && id[0] != '\0' ? id : uuid);
        reading_free(r);
    } else if (state == ACTIVATED && type != NULL && strcmp(type, WIFI_TYPE) == 0 &&
               connection != NULL) {
        g_dbus_connection_call(r->self->bus, NM_NAME, connection, CONNECTION_IFACE, "GetSettings",
                               NULL, G_VARIANT_TYPE("(a{sa{sv}})"),
                               G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_TIMEOUT_MS,
                               r->self->cancellable, on_wifi_settings, r);
    } else {
        read_candidate(r);
    }
    g_variant_unref(props);
    g_variant_unref(reply);
}

/* Reads the next candidate, or, with none left, finds the computer on no network. */
static void read_candidate(Reading *r)
{
    const char *path = r->candidates[r->next];

    if (path == NULL) {
        set_current(r->self, NULL, NULL);
        reading_free(r);
        return;
    }
    r->next++;
    g_dbus_connection_call(r->self->bus, NM_NAME, path, PROPERTIES_IFACE, "GetAll",
                           g_variant_new("(s)", ACTIVE_IFACE), G_VARIANT_TYPE("(a{sv})"),
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_TIMEOUT_MS, r->self->cancellable,
                           on_active_read, r);
}

/* The manager's properties: the primary connection, and the active ones. */
static void on_manager_read(GObject *source, GAsyncResult *result, gpointer data)
{
    Reading *r = data;
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    GVariant *props;
    GPtrArray *candidates = g_ptr_array_new_with_free_func(g_free);
    const char *primary = NULL;
    GVariantIter *active = NULL;
    const char *path;

    if (!reading_on(r, error)) {
        g_clear_error(&error);
        g_clear_pointer(&reply, g_variant_unref);
        g_ptr_array_unref(candidates);
        return;
    }
    g_clear_error(&error);
    if (reply != NULL) {
        props = g_variant_get_child_value(reply, 0);
        if (g_variant_lookup(props, "PrimaryConnection", "&o", &primary) && strcmp(primary, "/") != 0)
            g_ptr_array_add(candidates, g_strdup(primary));
        if (g_variant_lookup(props, "ActiveConnections", "ao", &active)) {
            while (g_variant_iter_next(active, "&o", &path)) {
                if (g_strcmp0(path, primary) != 0)
                    g_ptr_array_add(candidates, g_strdup(path));
            }
            g_variant_iter_free(active);
        }
        g_variant_unref(props);
        g_variant_unref(reply);
    }
    g_ptr_array_add(candidates, NULL);
    r->candidates = (char **)g_ptr_array_free(candidates, FALSE);
    read_candidate(r);
}

/* Reads again which network the computer is on, dropping a read under way. */
static void read_current(TsNetworks *self)
{
    Reading *r;

    if (g_cancellable_is_cancelled(self->cancellable)) /* stopped */
        return;
    r = g_new0(Reading, 1);
    r->self = g_object_ref(self);
    r->generation = ++self->reading;
    g_dbus_connection_call(self->bus, NM_NAME, NM_PATH, PROPERTIES_IFACE, "GetAll",
                           g_variant_new("(s)", NM_IFACE), G_VARIANT_TYPE("(a{sv})"),
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_TIMEOUT_MS, self->cancellable,
                           on_manager_read, r);
}

/* ---- The networks NetworkManager has connections for ---- */

typedef struct {
    TsNetworks *self; /* a reference */
    guint generation;
    guint waiting;        /* connections' settings asked for and not answered */
    GPtrArray *networks;  /* of TsNetwork */
} Listing;

static void read_list(TsNetworks *self);

static void listing_done(Listing *l)
{
    TsNetworks *self = l->self;

    if (l->generation == self->listing) {
        g_ptr_array_unref(self->saved);
        self->saved = g_steal_pointer(&l->networks);
        self->listing_now = FALSE;
        update_list(self);
        g_signal_emit(self, signals[CHANGED], 0);
        if (self->list_again)
            read_list(self);
    }
    if (l->networks != NULL)
        g_ptr_array_unref(l->networks);
    g_object_unref(l->self);
    g_free(l);
}

/* A connection's settings: a Wi-Fi network's name, but a hotspot's this computer makes, or a
 * wired connection's UUID and name, added to the list once. */
static void add_connection(GPtrArray *networks, GVariant *settings)
{
    GVariant *connection = g_variant_lookup_value(settings, "connection", G_VARIANT_TYPE_VARDICT);
    GVariant *wifi = g_variant_lookup_value(settings, WIFI_TYPE, G_VARIANT_TYPE_VARDICT);
    const char *type = NULL, *uuid = NULL, *id = NULL, *mode = NULL;
    char key[TS_NETWORK_KEY_SIZE];

    if (connection != NULL) {
        g_variant_lookup(connection, "type", "&s", &type);
        g_variant_lookup(connection, "uuid", "&s", &uuid);
        g_variant_lookup(connection, "id", "&s", &id);
    }
    if (g_strcmp0(type, WIRED_TYPE) == 0 && uuid != NULL &&
        ts_network_key(TS_NETWORK_WIRED, (const unsigned char *)uuid, strlen(uuid), key) &&
        !listed(networks, key)) {
        g_ptr_array_add(networks, network_new(key, id != NULL && id[0] != '\0' ? id : uuid,
                                              TS_NETWORK_WIRED, TRUE));
    } else if (g_strcmp0(type, WIFI_TYPE) == 0 && wifi != NULL &&
               (!g_variant_lookup(wifi, "mode", "&s", &mode) || strcmp(mode, "ap") != 0)) {
        GVariant *ssid = g_variant_lookup_value(wifi, "ssid", G_VARIANT_TYPE_BYTESTRING);
        gsize len = 0;
        const guchar *bytes = ssid != NULL ? g_variant_get_fixed_array(ssid, &len, 1) : NULL;

        if (ts_network_key(TS_NETWORK_WIFI, bytes, len, key) && !listed(networks, key)) {
            char *name = id_name(bytes, len);

            g_ptr_array_add(networks, network_new(key, name, TS_NETWORK_WIFI, TRUE));
            g_free(name);
        }
        g_clear_pointer(&ssid, g_variant_unref);
    }
    g_clear_pointer(&connection, g_variant_unref);
    g_clear_pointer(&wifi, g_variant_unref);
}

static void on_connection_settings(GObject *source, GAsyncResult *result, gpointer data)
{
    Listing *l = data;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, NULL);

    if (reply != NULL) { /* else gone meanwhile, or not this user's to see */
        GVariant *settings = g_variant_get_child_value(reply, 0);

        add_connection(l->networks, settings);
        g_variant_unref(settings);
        g_variant_unref(reply);
    }
    if (--l->waiting == 0)
        listing_done(l);
}

static void on_connections_listed(GObject *source, GAsyncResult *result, gpointer data)
{
    Listing *l = data;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, NULL);
    GVariantIter *paths = NULL;
    const char *path;

    if (reply != NULL)
        g_variant_get(reply, "(ao)", &paths);
    /* Each connection's settings, all asked at once; one waits as they're asked, so that none
     * finishes the list before the last is asked. */
    l->waiting = 1;
    while (paths != NULL && g_variant_iter_next(paths, "&o", &path)) {
        l->waiting++;
        g_dbus_connection_call(l->self->bus, NM_NAME, path, CONNECTION_IFACE, "GetSettings", NULL,
                               G_VARIANT_TYPE("(a{sa{sv}})"), G_DBUS_CALL_FLAGS_NO_AUTO_START,
                               CALL_TIMEOUT_MS, l->self->cancellable, on_connection_settings, l);
    }
    if (paths != NULL)
        g_variant_iter_free(paths);
    g_clear_pointer(&reply, g_variant_unref);
    if (--l->waiting == 0)
        listing_done(l);
}

/* Reads NetworkManager's connections again, once a read under way ends, if one is. */
static void read_list(TsNetworks *self)
{
    Listing *l;

    if (g_cancellable_is_cancelled(self->cancellable)) /* stopped */
        return;
    if (self->listing_now) {
        self->list_again = TRUE;
        return;
    }
    self->listing_now = TRUE;
    self->list_again = FALSE;
    l = g_new0(Listing, 1);
    l->self = g_object_ref(self);
    l->generation = ++self->listing;
    l->networks = g_ptr_array_new_with_free_func(network_free);
    g_dbus_connection_call(self->bus, NM_NAME, SETTINGS_PATH, SETTINGS_IFACE, "ListConnections",
                           NULL, G_VARIANT_TYPE("(ao)"), G_DBUS_CALL_FLAGS_NO_AUTO_START,
                           CALL_TIMEOUT_MS, self->cancellable, on_connections_listed, l);
}

/* ---- Following NetworkManager ---- */

/* Whether a PropertiesChanged signal's changed properties, or invalidated ones, have this one. */
static gboolean property_changed(GVariant *changed, const char *const *invalidated,
                                 const char *property)
{
    GVariant *value = g_variant_lookup_value(changed, property, NULL);
    gboolean found = value != NULL || g_strv_contains(invalidated, property);

    g_clear_pointer(&value, g_variant_unref);
    return found;
}

static void on_manager_changed(GDBusConnection *connection, const char *sender, const char *path,
                               const char *interface, const char *signal, GVariant *parameters,
                               gpointer data)
{
    TsNetworks *self = data;
    const char *changed_interface;
    const char **invalidated;
    GVariant *changed;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)signal;
    if (!g_variant_is_of_type(parameters, G_VARIANT_TYPE("(sa{sv}as)")))
        return;
    g_variant_get(parameters, "(&s@a{sv}^a&s)", &changed_interface, &changed, &invalidated);
    if (strcmp(changed_interface, NM_IFACE) == 0 &&
        (property_changed(changed, invalidated, "PrimaryConnection") ||
         property_changed(changed, invalidated, "ActiveConnections")))
        read_current(self);
    g_variant_unref(changed);
    g_free(invalidated);
}

/* An active connection's state changed: one that comes up is the computer's network only now,
 * and the manager's properties may not change as it does, as when none has the default route. */
static void on_active_state_changed(GDBusConnection *connection, const char *sender,
                                    const char *path, const char *interface, const char *signal,
                                    GVariant *parameters, gpointer data)
{
    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)signal;
    (void)parameters;
    read_current(data);
}

static void on_connections_changed(GDBusConnection *connection, const char *sender,
                                   const char *path, const char *interface, const char *signal,
                                   GVariant *parameters, gpointer data)
{
    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)signal;
    (void)parameters;
    read_list(data);
}

static void on_manager_appeared(GDBusConnection *connection, const char *name, const char *owner,
                                gpointer data)
{
    TsNetworks *self = data;

    (void)connection;
    (void)name;
    (void)owner;
    self->has_manager = TRUE;
    g_signal_emit(self, signals[CHANGED], 0);
    read_current(self);
    read_list(self);
}

/* NetworkManager went: the computer is on no network it knows of, which isn't a change, so that
 * joining the network it was on again, once it's back, leaves its rule be. */
static void on_manager_vanished(GDBusConnection *connection, const char *name, gpointer data)
{
    TsNetworks *self = data;

    (void)connection;
    (void)name;
    self->reading++;
    self->listing++;
    self->listing_now = FALSE;
    self->list_again = FALSE;
    self->has_manager = FALSE;
    g_clear_pointer(&self->current, g_free);
    g_clear_pointer(&self->current_name, g_free);
    g_ptr_array_set_size(self->saved, 0);
    update_list(self);
    g_signal_emit(self, signals[CHANGED], 0);
}

TsNetworks *ts_networks_new(GDBusConnection *bus, TsSettings *settings, TsActions *actions,
                            const ts_localapi_addr *addr)
{
    TsNetworks *self = g_object_new(TS_TYPE_NETWORKS, NULL);

    self->bus = g_object_ref(bus);
    self->settings = settings;
    self->actions = g_object_ref(actions);
    self->addr = *addr;
    g_signal_connect(actions, "started", G_CALLBACK(on_action_started), self);
    g_signal_connect(actions, "done", G_CALLBACK(on_action_done), self);
    update_list(self);
    /* Subscribed before the manager's name is watched, so that no change comes between the first
     * read and them. */
    self->subscriptions[MANAGER_CHANGED] = g_dbus_connection_signal_subscribe(
        bus, NM_NAME, PROPERTIES_IFACE, "PropertiesChanged", NM_PATH, NM_IFACE,
        G_DBUS_SIGNAL_FLAGS_NONE, on_manager_changed, self, NULL);
    self->subscriptions[ACTIVE_STATE_CHANGED] = g_dbus_connection_signal_subscribe(
        bus, NM_NAME, ACTIVE_IFACE, "StateChanged", NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        on_active_state_changed, self, NULL);
    self->subscriptions[NEW_CONNECTION] = g_dbus_connection_signal_subscribe(
        bus, NM_NAME, SETTINGS_IFACE, "NewConnection", SETTINGS_PATH, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, on_connections_changed, self, NULL);
    self->subscriptions[CONNECTION_REMOVED] = g_dbus_connection_signal_subscribe(
        bus, NM_NAME, SETTINGS_IFACE, "ConnectionRemoved", SETTINGS_PATH, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, on_connections_changed, self, NULL);
    self->subscriptions[CONNECTION_UPDATED] = g_dbus_connection_signal_subscribe(
        bus, NM_NAME, CONNECTION_IFACE, "Updated", NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        on_connections_changed, self, NULL);
    self->watch = g_bus_watch_name_on_connection(bus, NM_NAME, G_BUS_NAME_WATCHER_FLAGS_NONE,
                                                 on_manager_appeared, on_manager_vanished, self,
                                                 NULL);
    return self;
}

gboolean ts_networks_has_manager(TsNetworks *self)
{
    return self->has_manager;
}

GPtrArray *ts_networks_get_list(TsNetworks *self)
{
    return self->list;
}

gboolean ts_networks_is_ruling(TsNetworks *self)
{
    return self->ruling;
}

const char *ts_networks_get_current(TsNetworks *self)
{
    return self->current;
}

/* The network the computer was on last, off it a moment, as when the Wi-Fi drops, marked anew: its
 * rule acts as it's joined again, which then counts as joining it, and a try again of its old mark
 * goes. */
static void marked_while_off(TsNetworks *self, const char *key)
{
    if (self->current != NULL || key == NULL || g_strcmp0(key, self->joined) != 0)
        return;
    if (g_strcmp0(key, self->retry_key) == 0)
        drop_retry(self);
    g_clear_pointer(&self->joined, g_free);
}

gboolean ts_networks_set_trust(TsNetworks *self, const char *key, ts_trust trust, GError **error)
{
    if (!ts_settings_set_trust(self->settings, key, trust, error))
        return FALSE;
    update_list(self);
    g_signal_emit(self, signals[CHANGED], 0);
    if (g_strcmp0(key, self->current) == 0)
        join(self, self->current, self->current_name, TRUE);
    else
        marked_while_off(self, key);
    return TRUE;
}

gboolean ts_networks_set_exit_node(TsNetworks *self, const char *id, GError **error)
{
    if (!ts_settings_set_untrusted_exit_node(self->settings, id, error))
        return FALSE;
    g_signal_emit(self, signals[CHANGED], 0);
    if (self->current != NULL &&
        ts_settings_get_trust(self->settings, self->current) == TS_TRUST_UNTRUSTED)
        join(self, self->current, self->current_name, TRUE);
    else if (self->joined != NULL &&
             ts_settings_get_trust(self->settings, self->joined) == TS_TRUST_UNTRUSTED) {
        char *joined = g_strdup(self->joined);

        marked_while_off(self, joined);
        g_free(joined);
    }
    return TRUE;
}

static void ts_networks_dispose(GObject *object)
{
    TsNetworks *self = TS_NETWORKS(object);

    if (self->watch != 0) {
        g_bus_unwatch_name(self->watch);
        self->watch = 0;
    }
    for (int i = 0; i < N_SUBSCRIPTIONS; i++) {
        if (self->subscriptions[i] != 0)
            g_dbus_connection_signal_unsubscribe(self->bus, self->subscriptions[i]);
        self->subscriptions[i] = 0;
    }
    /* The reads under way are dropped, and none starts again: see read_current and read_list. */
    self->reading++;
    self->listing++;
    drop_retry(self);
    if (self->actions != NULL)
        g_signal_handlers_disconnect_by_data(self->actions, self);
    g_cancellable_cancel(self->cancellable);
    G_OBJECT_CLASS(ts_networks_parent_class)->dispose(object);
}

static void ts_networks_finalize(GObject *object)
{
    TsNetworks *self = TS_NETWORKS(object);

    g_object_unref(self->cancellable);
    g_clear_object(&self->bus);
    g_clear_object(&self->actions);
    g_free(self->current);
    g_free(self->current_name);
    g_ptr_array_unref(self->saved);
    g_ptr_array_unref(self->list);
    g_free(self->joined);
    g_free(self->pending);
    g_free(self->pending_name);
    G_OBJECT_CLASS(ts_networks_parent_class)->finalize(object);
}

static void ts_networks_class_init(TsNetworksClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS(klass);

    object_class->dispose = ts_networks_dispose;
    object_class->finalize = ts_networks_finalize;
    signals[CHANGED] = g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                    NULL, NULL, G_TYPE_NONE, 0);
    signals[RULED] = g_signal_new("ruled", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                  NULL, NULL, G_TYPE_NONE, 3, G_TYPE_BOOLEAN,
                                  G_TYPE_STRING | G_SIGNAL_TYPE_STATIC_SCOPE,
                                  G_TYPE_STRING | G_SIGNAL_TYPE_STATIC_SCOPE);
}

static void ts_networks_init(TsNetworks *self)
{
    self->cancellable = g_cancellable_new();
    self->saved = g_ptr_array_new_with_free_func(network_free);
    self->list = g_ptr_array_new_with_free_func(network_free);
}
