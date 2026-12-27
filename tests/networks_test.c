/*
 * Exit node by network: the networks a stand-in for NetworkManager lists and
 * says the computer is on, on a D-Bus daemon of the test's own, and the exit
 * node each rule turns on or off, against the fake tailscaled. It never talks
 * to a real NetworkManager or tailscaled.
 * Run as `networks PYTHON FAKE_SCRIPT DBUS_CONFIG`.
 */
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>

#include "bus.h"
#include "check.h"
#include "core/prefs.h"
#include "core/suggest.h"
#include "fake.h"
#include "networkmanager.h"
#include "ui/actions.h"
#include "ui/networks.h"
#include "ui/policy-file.h"
#include "ui/settings.h"

/* Longer than a rule can take, each of tailscaled's requests waiting out its timeout. */
#define WAIT_SECONDS 60
/* How long the test lets a change it made settle, for what mustn't come of it. */
#define SETTLE_MS 600

#define HOME_KEY "wifi:Home"
#define CAFE_KEY "wifi:Cafe"
#define OFFICE_UUID "5f1b6a52-0c7d-4b8e-9b0a-2a5f0e4c3d21"
#define OFFICE_KEY "wired:" OFFICE_UUID
#define ODD_KEY "wifi:caf%E9%FF"
#define EXIT_NODE "nExit3CNTRL"
#define EXIT_NODE_NAME "exit-amsterdam"

static gboolean timed_out;

static gboolean on_wait_timeout(gpointer data)
{
    (void)data;
    timed_out = TRUE;
    return G_SOURCE_REMOVE;
}

/* Runs the main loop till done says so, or WAIT_SECONDS pass; returns what done says. */
static gboolean wait_until(gboolean (*done)(gpointer), gpointer data)
{
    guint timeout;

    timed_out = FALSE;
    timeout = g_timeout_add_seconds(WAIT_SECONDS, on_wait_timeout, NULL);
    while (!done(data) && !timed_out)
        g_main_context_iteration(NULL, TRUE);
    if (!timed_out)
        g_source_remove(timeout);
    return done(data);
}

/* Runs the main loop a moment, for what mustn't come. */
static void settle(void)
{
    guint timeout;

    timed_out = FALSE;
    timeout = g_timeout_add(SETTLE_MS, on_wait_timeout, NULL);
    while (!timed_out)
        g_main_context_iteration(NULL, TRUE);
    (void)timeout;
}

/* ---- The administrator's policy, and the fake's state ---- */

static void set_policy(const char *contents)
{
    char *dir = g_path_get_dirname(ts_policy_file_path());

    g_mkdir_with_parents(dir, 0755);
    CHECK(g_file_set_contents(ts_policy_file_path(), contents, -1, NULL));
    g_free(dir);
}

static void clear_policy(void)
{
    g_remove(ts_policy_file_path());
}

static void scenario(const fake_daemon *fake, const char *json)
{
    CHECK(fake_control(fake, "POST", "/fake/scenario", json) == 200);
}

/* Sends the fake a LocalAPI request, as another client of tailscaled would, as by hand. */
static void send_fake(const fake_daemon *fake, const char *method, const char *path,
                      const char *body)
{
    int status = fake_control(fake, method, path, body);

    CHECK(status == 200 || status == 204);
}

static ts_prefs read_prefs(const fake_daemon *fake)
{
    ts_prefs prefs = {0};
    char *body = NULL;

    CHECK(fake_control_body(fake, "GET", "/localapi/v0/prefs", NULL, &body) == 200 && body != NULL &&
          ts_prefs_parse(body, strlen(body), &prefs));
    free(body);
    return prefs;
}

/* Checks the exit node chosen by hand, "" for none, tailscaled not choosing it itself. */
#define CHECK_EXIT_NODE(fake, id)                                                              \
    do {                                                                                       \
        ts_prefs check_prefs_ = read_prefs(fake);                                              \
        CHECK_STR(check_prefs_.exit_node_id, id);                                              \
        CHECK_STR(check_prefs_.auto_exit_node, "");                                            \
        ts_prefs_clear(&check_prefs_);                                                         \
    } while (0)

/* Checks that tailscaled chooses the exit node itself, Automatic. */
#define CHECK_AUTOMATIC(fake)                                                                  \
    do {                                                                                       \
        ts_prefs check_prefs_ = read_prefs(fake);                                              \
        CHECK_STR(check_prefs_.auto_exit_node, "any");                                         \
        ts_prefs_clear(&check_prefs_);                                                         \
    } while (0)

/* Uses an exit node by hand, as another client of tailscaled would. */
static void use_by_hand(const fake_daemon *fake, const char *id)
{
    char *body = g_strdup_printf("{\"ExitNodeID\":\"%s\",\"ExitNodeIDSet\":true}", id);

    send_fake(fake, "PATCH", "/localapi/v0/prefs", body);
    g_free(body);
}

/* ---- What the networks say ---- */

typedef struct {
    TsNetworks *networks;
    guint ruled;      /* "ruled" signals */
    gboolean failed;  /* the last one's */
    char *summary, *body;
    guint changed;    /* "changed" signals */
    const char *want; /* the key to wait for, or NULL for none */
    const char *name; /* and its name, for on_named */
    guint listed;     /* how many networks to wait for, for on_listed */
    guint until;      /* how many "ruled", or "done", signals to wait for, for on_ruled_reached
                       * or on_done_reached */
    guint done;       /* the actions' "done" signals, and whether the last was a network's rule's,
                       * and asked for no failure to be said for it */
    gboolean network_rule, reports_failures, action_failed;
    /* The fake whose reads are held as the next rule's action starts, once a rule failed, till the
     * test lets them go; and whether they're held now. */
    const fake_daemon *hold_fake;
    gboolean hold_armed, holding;
} Watch;

static void on_ruled(TsNetworks *networks, gboolean failed, const char *summary, const char *body,
                     gpointer data)
{
    Watch *w = data;

    (void)networks;
    w->ruled++;
    w->failed = failed;
    if (failed && w->hold_fake != NULL)
        w->hold_armed = TRUE;
    g_free(w->summary);
    g_free(w->body);
    w->summary = g_strdup(summary);
    w->body = g_strdup(body);
}

/* Emitted before the action reads tailscaled's state: the reads held from then on are all its. */
static void on_action_started(TsActions *actions, int action, GVariant *platform_data,
                              gpointer data)
{
    Watch *w = data;
    gboolean rule = FALSE;

    (void)actions;
    (void)action;
    if (platform_data != NULL)
        g_variant_lookup(platform_data, "network-rule", "b", &rule);
    if (rule && w->hold_armed) {
        CHECK(fake_control(w->hold_fake, "POST", "/fake/hold-reads", "{\"held\": true}") == 200);
        w->hold_fake = NULL;
        w->hold_armed = FALSE;
        w->holding = TRUE;
    }
}

static void on_action_done(TsActions *actions, int action, gboolean sent, const GError *error,
                           GVariant *platform_data, gpointer data)
{
    Watch *w = data;

    (void)actions;
    (void)action;
    (void)sent;
    w->done++;
    w->action_failed = error != NULL;
    w->network_rule = w->reports_failures = FALSE;
    if (platform_data != NULL) {
        g_variant_lookup(platform_data, "network-rule", "b", &w->network_rule);
        g_variant_lookup(platform_data, "reports-failures", "b", &w->reports_failures);
    }
}

static void on_changed(TsNetworks *networks, gpointer data)
{
    (void)networks;
    ((Watch *)data)->changed++;
}

static void watch(Watch *w, TsNetworks *networks)
{
    memset(w, 0, sizeof *w);
    w->networks = networks;
    g_signal_connect(networks, "ruled", G_CALLBACK(on_ruled), w);
    g_signal_connect(networks, "changed", G_CALLBACK(on_changed), w);
}

static void unwatch(Watch *w)
{
    g_signal_handlers_disconnect_by_data(w->networks, w);
    g_free(w->summary);
    g_free(w->body);
}

/* The computer is on the network wanted, as the networks read it, and no rule is under way. */
static gboolean on_wanted(gpointer data)
{
    Watch *w = data;

    return g_strcmp0(ts_networks_get_current(w->networks), w->want) == 0 &&
           !ts_networks_is_ruling(w->networks);
}

/* Waits for the networks to have the computer on want, NULL for none, and its rule, if any, to
 * have ended. */
static gboolean wait_on(Watch *w, const char *want)
{
    w->want = want;
    return wait_until(on_wanted, w);
}

/* NetworkManager is there, as the networks know, and they list as many as the test wants. */
static gboolean on_listed(gpointer data)
{
    Watch *w = data;

    return ts_networks_has_manager(w->networks) && ts_networks_get_list(w->networks)->len == w->listed;
}

static gboolean on_idle(gpointer data)
{
    return !ts_networks_is_ruling(((Watch *)data)->networks);
}

static gboolean on_ruling(gpointer data)
{
    return ts_networks_is_ruling(((Watch *)data)->networks);
}

/* The networks have the computer on the network wanted, whether a rule is under way or not. */
static gboolean on_current(gpointer data)
{
    Watch *w = data;

    return g_strcmp0(ts_networks_get_current(w->networks), w->want) == 0;
}

static gboolean on_gone(gpointer data)
{
    return !ts_networks_has_manager(((Watch *)data)->networks);
}

/* A network's name, as listed, is the one wanted. */
static gboolean on_named(gpointer data)
{
    Watch *w = data;
    GPtrArray *list = ts_networks_get_list(w->networks);

    for (guint i = 0; i < list->len; i++) {
        const TsNetwork *n = g_ptr_array_index(list, i);

        if (strcmp(n->key, w->want) == 0)
            return strcmp(n->name, w->name) == 0;
    }
    return FALSE;
}

/* Has the stand-in make these connections active, the first the primary one, and waits for the
 * networks to find the computer on want, and the rule to end. */
static void join(FakeNM *nm, Watch *w, const guint *connections, gsize n, const char *want)
{
    gboolean same = g_strcmp0(ts_networks_get_current(w->networks), want) == 0;

    fake_nm_set_active(nm, connections, NULL, n);
    fake_nm_flush(nm);
    if (same) /* nothing to wait for: the read is let end */
        settle();
    CHECK(wait_on(w, want));
}

/* Checks the last rule: none failed, n so far, and what it said. */
#define CHECK_RULED(w, n, summary_, body_)                                                     \
    do {                                                                                       \
        CHECK((w)->ruled == (n));                                                              \
        CHECK(!(w)->failed);                                                                   \
        CHECK_STR((w)->summary, summary_);                                                     \
        CHECK_STR((w)->body, body_);                                                           \
    } while (0)

#define CHECK_FAILED(w, n, summary_, body_)                                                    \
    do {                                                                                       \
        CHECK((w)->ruled == (n));                                                              \
        CHECK((w)->failed);                                                                    \
        CHECK_STR((w)->summary, summary_);                                                     \
        CHECK_STR((w)->body, body_);                                                           \
    } while (0)

static const TsNetwork *find(TsNetworks *networks, const char *key)
{
    GPtrArray *list = ts_networks_get_list(networks);

    for (guint i = 0; i < list->len; i++) {
        const TsNetwork *n = g_ptr_array_index(list, i);

        if (strcmp(n->key, key) == 0)
            return n;
    }
    return NULL;
}

#define ON_CAFE                                                                                \
    "This computer joined “Cafe”, a network you don't trust, so Tailspin turned on the exit "  \
    "node: "
#define OFF_HOME "This computer joined “Home”, a network you trust, so Tailspin turned the exit node off."

/* The stand-in's connections. */
typedef struct {
    guint home, cafe, cafe_again, hotspot, office, vpn, odd;
} Connections;

static void add_connections(FakeNM *nm, Connections *c)
{
    c->home = fake_nm_add_wifi(nm, "Home", "Home", 4, "infrastructure");
    c->cafe = fake_nm_add_wifi(nm, "Cafe", "Cafe", 4, NULL);
    /* Another connection for the same network: listed once, by its name. */
    c->cafe_again = fake_nm_add_wifi(nm, "Cafe 2", "Cafe", 4, "infrastructure");
    /* A hotspot this computer makes: not a network it joins. */
    c->hotspot = fake_nm_add_wifi(nm, "Hotspot", "Shared", 6, "ap");
    c->office = fake_nm_add_wired(nm, "Office LAN", OFFICE_UUID);
    c->vpn = fake_nm_add_other(nm, "Work VPN", "vpn");
    /* A name that isn't UTF-8. */
    c->odd = fake_nm_add_wifi(nm, "odd", "caf\xe9\xff", 5, NULL);
}

/* The list: the saved networks, once each, but the hotspot and the VPN, by name; and how the
 * networks follow NetworkManager's connections as they change. */
static void test_list(FakeNM *nm, Watch *w, const Connections *c)
{
    TsNetworks *networks = w->networks;
    const TsNetwork *n;
    guint library;

    CHECK(ts_networks_get_list(networks)->len == 4);
    n = find(networks, HOME_KEY);
    CHECK(n != NULL && strcmp(n->name, "Home") == 0 && n->kind == TS_NETWORK_WIFI && n->saved);
    n = find(networks, CAFE_KEY);
    CHECK(n != NULL && strcmp(n->name, "Cafe") == 0 && n->saved);
    n = find(networks, OFFICE_KEY);
    CHECK(n != NULL && strcmp(n->name, "Office LAN") == 0 && n->kind == TS_NETWORK_WIRED);
    n = find(networks, ODD_KEY);
    CHECK(n != NULL && g_utf8_validate(n->name, -1, NULL) && g_str_has_prefix(n->name, "caf"));
    CHECK(find(networks, "wifi:Shared") == NULL);
    /* Before any is active, the computer is on none. */
    CHECK(ts_networks_get_current(networks) == NULL);

    /* Renamed and added, as NetworkManager says. */
    fake_nm_rename(nm, c->office, "Desk");
    fake_nm_flush(nm);
    w->want = OFFICE_KEY;
    w->name = "Desk";
    CHECK(wait_until(on_named, w));
    fake_nm_rename(nm, c->office, "Office LAN");
    library = fake_nm_add_wifi(nm, "Library", "Library", 7, NULL);
    fake_nm_flush(nm);
    w->want = "wifi:Library";
    w->name = "Library";
    CHECK(wait_until(on_named, w));
    w->want = OFFICE_KEY;
    w->name = "Office LAN";
    CHECK(wait_until(on_named, w));
    CHECK(ts_networks_get_list(networks)->len == 5);
    /* And removed: no longer listed, as it isn't marked. */
    fake_nm_remove(nm, library);
    fake_nm_flush(nm);
    w->listed = 4;
    CHECK(wait_until(on_listed, w));
    CHECK(find(networks, "wifi:Library") == NULL);
}

/* Marks, kept in the settings, and the rules as the computer joins networks. */
static void test_rules(const fake_daemon *fake, FakeNM *nm, Watch *w, const Connections *c,
                       const char *path)
{
    TsNetworks *networks = w->networks;
    char *text = NULL;
    guint ruled;

    /* Marked while it's on none: nothing changes yet. */
    CHECK(ts_networks_set_trust(networks, CAFE_KEY, TS_TRUST_UNTRUSTED, NULL));
    CHECK(ts_networks_set_trust(networks, HOME_KEY, TS_TRUST_TRUSTED, NULL));
    CHECK(g_file_get_contents(path, &text, NULL, NULL));
    CHECK(text != NULL && strstr(text, "[Networks]") != NULL &&
          strstr(text, "Untrusted=" CAFE_KEY ";") != NULL &&
          strstr(text, "Trusted=" HOME_KEY ";") != NULL);
    g_free(text);
    settle();
    CHECK(w->ruled == 0);
    CHECK_EXIT_NODE(fake, EXIT_NODE);

    /* An untrusted network: Automatic, the exit node chosen unless set, through the actions, as a
     * network's rule, which the window tells of itself, and whose failure Tailspin's notification
     * tells of once no window is left, as it doesn't report failures itself. */
    join(nm, w, &c->cafe, 1, CAFE_KEY);
    CHECK_RULED(w, 1, "Exit Node Turned On", ON_CAFE "Automatic.");
    CHECK_AUTOMATIC(fake);
    CHECK(w->done == 1 && w->network_rule && !w->reports_failures);

    /* The exit node turned off by hand stands while the computer stays on the network: as
     * NetworkManager says the same again, and as it leaves the network a moment and comes back. */
    send_fake(fake, "POST", "/localapi/v0/set-use-exit-node-enabled?enabled=false", NULL);
    fake_nm_announce(nm);
    fake_nm_flush(nm);
    settle();
    join(nm, w, NULL, 0, NULL);
    join(nm, w, &c->cafe, 1, CAFE_KEY);
    settle();
    CHECK(w->ruled == 1);
    CHECK_EXIT_NODE(fake, "");

    /* A network in neither list: nothing, whatever the exit node. */
    use_by_hand(fake, EXIT_NODE);
    join(nm, w, &c->office, 1, OFFICE_KEY);
    CHECK(w->ruled == 1);
    CHECK_EXIT_NODE(fake, EXIT_NODE);

    /* A trusted network: the exit node goes off. */
    join(nm, w, &c->home, 1, HOME_KEY);
    CHECK_RULED(w, 2, "Exit Node Turned Off", OFF_HOME);
    CHECK_EXIT_NODE(fake, "");
    /* Joined with the exit node off: nothing to say. */
    join(nm, w, &c->office, 1, OFFICE_KEY);
    join(nm, w, &c->home, 1, HOME_KEY);
    CHECK(w->ruled == 2);

    /* A node chosen for untrusted networks, kept in the settings, while the computer is on a
     * trusted one: nothing at once. */
    CHECK(ts_networks_set_exit_node(networks, EXIT_NODE, NULL));
    CHECK(g_file_get_contents(path, &text, NULL, NULL));
    CHECK(text != NULL && strstr(text, "UntrustedExitNode=" EXIT_NODE) != NULL);
    g_free(text);
    settle();
    CHECK(w->ruled == 2);
    join(nm, w, &c->cafe, 1, CAFE_KEY);
    CHECK_RULED(w, 3, "Exit Node Turned On", ON_CAFE EXIT_NODE_NAME ".");
    CHECK_EXIT_NODE(fake, EXIT_NODE);
    /* Another connection for the same network is the same network. */
    join(nm, w, &c->cafe_again, 1, CAFE_KEY);
    CHECK(w->ruled == 3);

    /* On an untrusted network, choosing another exit node for them turns it on at once. */
    CHECK(ts_networks_set_exit_node(networks, TS_AUTO_EXIT_NODE, NULL));
    CHECK(wait_on(w, CAFE_KEY) && w->ruled == 4);
    CHECK_RULED(w, 4, "Exit Node Turned On", ON_CAFE "Automatic.");
    CHECK_AUTOMATIC(fake);
    CHECK(g_file_get_contents(path, &text, NULL, NULL));
    CHECK(text != NULL && strstr(text, "UntrustedExitNode=" TS_AUTO_EXIT_NODE) != NULL);
    g_free(text);

    /* Marking the network the computer is on applies its rule at once, as joining it does. */
    CHECK(ts_networks_set_trust(networks, CAFE_KEY, TS_TRUST_TRUSTED, NULL));
    CHECK(wait_on(w, CAFE_KEY) && w->ruled == 5);
    CHECK_RULED(w, 5,
                "Exit Node Turned Off",
                "This computer joined “Cafe”, a network you trust, so Tailspin turned the exit node "
                "off.");
    CHECK_EXIT_NODE(fake, "");
    CHECK(ts_networks_set_trust(networks, CAFE_KEY, TS_TRUST_UNTRUSTED, NULL));
    CHECK(wait_on(w, CAFE_KEY) && w->ruled == 6);
    CHECK_RULED(w, 6, "Exit Node Turned On", ON_CAFE "Automatic.");
    /* Neither: nothing changes. */
    CHECK(ts_networks_set_trust(networks, CAFE_KEY, TS_TRUST_NONE, NULL));
    settle();
    CHECK(w->ruled == 6);
    CHECK_AUTOMATIC(fake);
    CHECK(ts_networks_set_trust(networks, CAFE_KEY, TS_TRUST_UNTRUSTED, NULL));
    CHECK(wait_on(w, CAFE_KEY));
    CHECK(w->ruled == 6); /* in use already */

    /* Joined in quick turns, the last network's rule holds. */
    ruled = w->ruled;
    fake_nm_set_active(nm, &c->home, NULL, 1);
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_set_active(nm, &c->home, NULL, 1);
    fake_nm_flush(nm);
    CHECK(wait_on(w, HOME_KEY));
    settle();
    CHECK(wait_on(w, HOME_KEY));
    CHECK(w->ruled > ruled);
    CHECK_EXIT_NODE(fake, "");

    /* The network the computer is on is the primary connection, else the first active one that's
     * Wi-Fi or wired and up: behind a VPN, the network under it. */
    {
        const guint behind[] = {c->vpn, c->cafe};
        const guint32 states[] = {1, 2}; /* the café still connecting */
        const guint starting[] = {c->cafe, c->office};
        const guint32 connecting[] = {1};

        ruled = w->ruled;
        join(nm, w, behind, 2, CAFE_KEY);
        CHECK_RULED(w, ruled + 1, "Exit Node Turned On", ON_CAFE "Automatic.");
        CHECK_AUTOMATIC(fake);
        /* Still connecting to the café, the computer is on the office's wired network. */
        fake_nm_set_active(nm, starting, states, 2);
        fake_nm_flush(nm);
        CHECK(wait_on(w, OFFICE_KEY));
        /* Up at last, the café is, as its state alone changes: its rule acts. */
        use_by_hand(fake, "");
        ruled = w->ruled;
        fake_nm_set_state(nm, c->cafe, 2);
        fake_nm_flush(nm);
        CHECK(wait_on(w, CAFE_KEY));
        CHECK_RULED(w, ruled + 1, "Exit Node Turned On", ON_CAFE "Automatic.");
        /* With no primary connection, as when none has the default route, the café is the
         * computer's network as soon as it's up, though the manager's properties stay as they
         * are. */
        join(nm, w, &c->office, 1, OFFICE_KEY);
        use_by_hand(fake, "");
        fake_nm_set_primary(nm, FALSE);
        fake_nm_set_active(nm, &c->cafe, connecting, 1);
        fake_nm_flush(nm);
        CHECK(wait_on(w, NULL));
        fake_nm_set_state(nm, c->cafe, 2);
        fake_nm_flush(nm);
        CHECK(wait_on(w, CAFE_KEY));
        CHECK_RULED(w, ruled + 2, "Exit Node Turned On", ON_CAFE "Automatic.");
        fake_nm_set_primary(nm, TRUE);
        /* The VPN alone: on no network. */
        join(nm, w, &c->vpn, 1, NULL);
    }
}

/* While a rule runs, the networks joined meanwhile, and marks made meanwhile, wait for it: the last
 * network's rule goes next, once, though it's the network joined last, if it was marked anew; and a
 * rule whose network is marked anew as it reads tailscaled's state leaves the exit node be. */
static void test_queue(const fake_daemon *fake, FakeNM *nm, Watch *w, const Connections *c)
{
    guint ruled;

    /* Each of tailscaled's reads slowed, a rule takes a few seconds. */
    join(nm, w, &c->office, 1, OFFICE_KEY);
    scenario(fake, "{\"read_delay\": 0.2}");
    CHECK_EXIT_NODE(fake, EXIT_NODE);
    ruled = w->ruled;
    fake_nm_set_active(nm, &c->home, NULL, 1);
    fake_nm_flush(nm);
    CHECK(wait_until(on_ruling, w));
    /* Joined while Home's rule runs: the café, the office, then the café again. */
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    w->want = CAFE_KEY;
    CHECK(wait_until(on_current, w));
    fake_nm_set_active(nm, &c->office, NULL, 1);
    fake_nm_flush(nm);
    w->want = OFFICE_KEY;
    CHECK(wait_until(on_current, w));
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    w->want = CAFE_KEY;
    CHECK(wait_until(on_current, w));
    CHECK(ts_networks_is_ruling(w->networks) && w->ruled == ruled);
    /* Home's rule turned the exit node off; then the café's alone ran, turning Automatic on. */
    CHECK(wait_on(w, CAFE_KEY));
    CHECK_RULED(w, ruled + 2, "Exit Node Turned On", ON_CAFE "Automatic.");
    CHECK_AUTOMATIC(fake);

    /* Marked anew while its own rule reads tailscaled's state, the network's old mark's rule ends
     * without acting, and its new mark's goes next, once, though NetworkManager says it's on it
     * again meanwhile. */
    ruled = w->ruled;
    CHECK(ts_networks_set_exit_node(w->networks, EXIT_NODE, NULL));
    CHECK(ts_networks_is_ruling(w->networks));
    CHECK(ts_networks_set_trust(w->networks, CAFE_KEY, TS_TRUST_TRUSTED, NULL));
    fake_nm_announce(nm);
    fake_nm_flush(nm);
    settle();
    CHECK(ts_networks_is_ruling(w->networks) && w->ruled == ruled);
    CHECK(wait_on(w, CAFE_KEY));
    CHECK_RULED(w, ruled + 1, "Exit Node Turned Off",
                "This computer joined “Cafe”, a network you trust, so Tailspin turned the exit node "
                "off.");
    CHECK_EXIT_NODE(fake, "");

    /* The same, though the computer joins another network meanwhile, and then the café again: the
     * new mark still goes next. The café's trusted, and another app turned an exit node on. */
    use_by_hand(fake, EXIT_NODE);
    CHECK(ts_networks_set_exit_node(w->networks, TS_AUTO_EXIT_NODE, NULL));
    join(nm, w, &c->office, 1, OFFICE_KEY);
    ruled = w->ruled;
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    CHECK(wait_until(on_ruling, w));
    CHECK(ts_networks_set_trust(w->networks, CAFE_KEY, TS_TRUST_UNTRUSTED, NULL));
    fake_nm_set_active(nm, &c->office, NULL, 1);
    fake_nm_flush(nm);
    w->want = OFFICE_KEY;
    CHECK(wait_until(on_current, w));
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    w->want = CAFE_KEY;
    CHECK(wait_until(on_current, w));
    CHECK(ts_networks_is_ruling(w->networks) && w->ruled == ruled);
    CHECK(wait_on(w, CAFE_KEY));
    CHECK_RULED(w, ruled + 1, "Exit Node Turned On", ON_CAFE "Automatic.");
    CHECK_AUTOMATIC(fake);

    /* Marked No Rule while its rule reads tailscaled's state: the rule leaves the exit node be. */
    join(nm, w, &c->office, 1, OFFICE_KEY);
    use_by_hand(fake, "");
    ruled = w->ruled;
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    CHECK(wait_until(on_ruling, w));
    CHECK(ts_networks_set_trust(w->networks, CAFE_KEY, TS_TRUST_NONE, NULL));
    CHECK(wait_on(w, CAFE_KEY));
    settle();
    CHECK(w->ruled == ruled && !ts_networks_is_ruling(w->networks));
    CHECK_EXIT_NODE(fake, "");

    /* The exit node for untrusted networks chosen anew while an untrusted network's rule reads
     * tailscaled's state: that rule ends without acting, and the new choice's goes next. */
    join(nm, w, &c->office, 1, OFFICE_KEY);
    CHECK(ts_networks_set_trust(w->networks, CAFE_KEY, TS_TRUST_UNTRUSTED, NULL));
    ruled = w->ruled;
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    CHECK(wait_until(on_ruling, w));
    CHECK(ts_networks_set_exit_node(w->networks, EXIT_NODE, NULL));
    CHECK(wait_on(w, CAFE_KEY));
    CHECK_RULED(w, ruled + 1, "Exit Node Turned On", ON_CAFE EXIT_NODE_NAME ".");
    CHECK_EXIT_NODE(fake, EXIT_NODE);

    /* Marked anew while the computer is on another network a moment, as the network's rule reads
     * tailscaled's state: back on it before the rule ends, the new mark acts. */
    join(nm, w, &c->office, 1, OFFICE_KEY);
    ruled = w->ruled;
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    CHECK(wait_until(on_ruling, w));
    fake_nm_set_active(nm, &c->office, NULL, 1);
    fake_nm_flush(nm);
    w->want = OFFICE_KEY;
    CHECK(wait_until(on_current, w));
    CHECK(ts_networks_set_trust(w->networks, CAFE_KEY, TS_TRUST_TRUSTED, NULL));
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    w->want = CAFE_KEY;
    CHECK(wait_until(on_current, w));
    CHECK(ts_networks_is_ruling(w->networks) && w->ruled == ruled);
    CHECK(wait_on(w, CAFE_KEY));
    CHECK_RULED(w, ruled + 1, "Exit Node Turned Off",
                "This computer joined “Cafe”, a network you trust, so Tailspin turned the exit node "
                "off.");
    CHECK_EXIT_NODE(fake, "");

    /* The same for the exit node for untrusted networks, chosen anew while the computer is on
     * another untrusted network a moment, whose own rule that choice then waits to run. */
    join(nm, w, &c->home, 1, HOME_KEY);
    CHECK(ts_networks_set_trust(w->networks, OFFICE_KEY, TS_TRUST_UNTRUSTED, NULL));
    CHECK(ts_networks_set_trust(w->networks, CAFE_KEY, TS_TRUST_UNTRUSTED, NULL));
    ruled = w->ruled;
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    CHECK(wait_until(on_ruling, w));
    fake_nm_set_active(nm, &c->office, NULL, 1);
    fake_nm_flush(nm);
    w->want = OFFICE_KEY;
    CHECK(wait_until(on_current, w));
    CHECK(ts_networks_set_exit_node(w->networks, TS_AUTO_EXIT_NODE, NULL));
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    w->want = CAFE_KEY;
    CHECK(wait_until(on_current, w));
    CHECK(ts_networks_is_ruling(w->networks) && w->ruled == ruled);
    CHECK(wait_on(w, CAFE_KEY));
    CHECK_RULED(w, ruled + 1, "Exit Node Turned On", ON_CAFE "Automatic.");
    CHECK_AUTOMATIC(fake);
    CHECK(ts_networks_set_trust(w->networks, OFFICE_KEY, TS_TRUST_NONE, NULL));

    /* As they were: Automatic for untrusted networks, which the café, untrusted, turns on. */
    scenario(fake, "{}");
    CHECK(ts_networks_set_exit_node(w->networks, TS_AUTO_EXIT_NODE, NULL));
    CHECK(wait_on(w, CAFE_KEY));
    CHECK_AUTOMATIC(fake);
}

/* What the administrator's policy and tailscaled's let the rules do, and their failures. */
static void test_policies(const fake_daemon *fake, FakeNM *nm, Watch *w, const Connections *c)
{
    guint ruled;

    /* Choosing exit nodes locked or hidden: no rule acts, saying nothing. */
    join(nm, w, &c->home, 1, HOME_KEY);
    use_by_hand(fake, EXIT_NODE);
    ruled = w->ruled;
    set_policy("[Policy]\nExitNodesPicker=lock\n");
    join(nm, w, &c->cafe, 1, CAFE_KEY);
    join(nm, w, &c->home, 1, HOME_KEY);
    set_policy("[Policy]\nExitNodesPicker=hide\n");
    join(nm, w, &c->office, 1, OFFICE_KEY);
    join(nm, w, &c->home, 1, HOME_KEY);
    /* The marks hidden: no rule acts either. */
    set_policy("[Policy]\nTrustedNetworks=hide\n");
    join(nm, w, &c->office, 1, OFFICE_KEY);
    join(nm, w, &c->home, 1, HOME_KEY);
    /* A policy that can't be read locks everything, choosing exit nodes too. */
    set_policy("[Policy]\nTrustedNetwork=lock\n");
    join(nm, w, &c->office, 1, OFFICE_KEY);
    join(nm, w, &c->home, 1, HOME_KEY);
    CHECK(w->ruled == ruled);
    CHECK_EXIT_NODE(fake, EXIT_NODE);
    /* The marks locked: they still act, as they're set. */
    set_policy("[Policy]\nTrustedNetworks=lock\n");
    join(nm, w, &c->office, 1, OFFICE_KEY);
    join(nm, w, &c->home, 1, HOME_KEY);
    CHECK_RULED(w, ruled + 1, "Exit Node Turned Off", OFF_HOME);
    CHECK_EXIT_NODE(fake, "");
    clear_policy();

    /* tailscaled's own policy sets the exit node: no rule acts. */
    scenario(fake, "{\"syspolicy\": {\"ExitNodeID\": \"" EXIT_NODE "\"}}");
    join(nm, w, &c->cafe, 1, CAFE_KEY);
    join(nm, w, &c->home, 1, HOME_KEY);
    CHECK(w->ruled == ruled + 1);
    CHECK_EXIT_NODE(fake, EXIT_NODE);
    scenario(fake, "{}");

    /* Failures: each says why, as the window and the notification show it, as first tried; one
     * tried again (see test_retry) is dropped as the computer leaves the network. */
    join(nm, w, &c->office, 1, OFFICE_KEY);
    scenario(fake, "{\"suggestable\": []}");
    use_by_hand(fake, "");
    join(nm, w, &c->cafe, 1, CAFE_KEY);
    CHECK_FAILED(w, ruled + 2, "Couldn't Turn On the Exit Node",
                 "This computer joined “Cafe”, a network you don't trust, but Tailspin couldn't "
                 "turn on the exit node: tailscaled recommends no exit node now, so it can't "
                 "choose one automatically.");
    CHECK_EXIT_NODE(fake, "");
    join(nm, w, &c->office, 1, OFFICE_KEY);
    scenario(fake, "{}");
    use_by_hand(fake, "");
    CHECK(ts_networks_set_exit_node(w->networks, "nGone99CNTRL", NULL));
    join(nm, w, &c->cafe, 1, CAFE_KEY);
    CHECK_FAILED(w, ruled + 3, "Couldn't Turn On the Exit Node",
                 "This computer joined “Cafe”, a network you don't trust, but Tailspin couldn't "
                 "turn on the exit node: the exit node chosen for untrusted networks isn't in this "
                 "tailnet.");
    CHECK(ts_networks_set_exit_node(w->networks, TS_AUTO_EXIT_NODE, NULL));
    CHECK(wait_on(w, CAFE_KEY));
    CHECK_RULED(w, ruled + 4, "Exit Node Turned On", ON_CAFE "Automatic.");
    scenario(fake, "{\"deny_writes\": true}");
    join(nm, w, &c->home, 1, HOME_KEY);
    CHECK_FAILED(w, ruled + 5, "Couldn't Turn Off the Exit Node",
                 "This computer joined “Home”, a network you trust, but Tailspin couldn't turn "
                 "the exit node off: only root and Tailscale's operator can change its settings.");
    scenario(fake, "{\"broken_status\": true}");
    join(nm, w, &c->cafe, 1, CAFE_KEY);
    CHECK(w->ruled == ruled + 6 && w->failed &&
          g_strcmp0(w->summary, "Couldn't Turn On the Exit Node") == 0 && w->body != NULL &&
          g_str_has_prefix(w->body, "This computer joined “Cafe”, a network you don't trust, "
                                    "but Tailspin couldn't turn on the exit node: "));
    join(nm, w, &c->office, 1, OFFICE_KEY);
    scenario(fake, "{}");
}

/* Runs the main loop for ms milliseconds. */
static void run_for(guint ms)
{
    timed_out = FALSE;
    g_timeout_add(ms, on_wait_timeout, NULL);
    while (!timed_out)
        g_main_context_iteration(NULL, TRUE);
}

static gboolean on_done_reached(gpointer data)
{
    Watch *w = data;

    return w->done >= w->until;
}

static gboolean on_ruled_reached(gpointer data)
{
    Watch *w = data;

    return w->ruled >= w->until;
}

static gboolean on_holding(gpointer data)
{
    return ((Watch *)data)->holding;
}

/* Lets the reads the fake holds go, and holds none at the next rule's action, though the hold
 * waited for one that never came. */
static void let_reads_go(const fake_daemon *fake, Watch *w)
{
    CHECK(fake_control(fake, "POST", "/fake/hold-reads", "{\"held\": false}") == 200);
    w->hold_fake = NULL;
    w->hold_armed = w->holding = FALSE;
}

/* Takes the one exit node tailscaled may recommend offline, or brings it back, so that tailscaled
 * recommends none, or it, while the exit node in use stays as it is. */
static void recommendable(const fake_daemon *fake, gboolean online)
{
    send_fake(fake, "POST", "/fake/peer",
              online ? "{\"id\": \"" EXIT_NODE "\", \"online\": true}"
                     : "{\"id\": \"" EXIT_NODE "\", \"online\": false}");
}

/* Has the café's Automatic fail, as tailscaled recommends no exit node yet, the exit node off; each
 * of tailscaled's reads slowed, if slow, so that a try takes a few seconds. */
static void fail_on_cafe(const fake_daemon *fake, FakeNM *nm, Watch *w, const Connections *c,
                         gboolean slow)
{
    guint ruled;

    join(nm, w, &c->office, 1, OFFICE_KEY);
    scenario(fake, slow ? "{\"suggestable\": [\"" EXIT_NODE "\"], \"read_delay\": 0.2}"
                        : "{\"suggestable\": [\"" EXIT_NODE "\"]}");
    recommendable(fake, FALSE);
    use_by_hand(fake, "");
    ruled = w->ruled;
    join(nm, w, &c->cafe, 1, CAFE_KEY);
    CHECK_FAILED(w, ruled + 1, "Couldn't Turn On the Exit Node",
                 "This computer joined “Cafe”, a network you don't trust, but Tailspin couldn't "
                 "turn on the exit node: tailscaled recommends no exit node now, so it can't "
                 "choose one automatically.");
}

/* A rule that failed as tailscaled wasn't ready is tried again while the computer stays on the
 * network, saying nothing more till it works, TS_NETWORKS_RETRIES times at most, unless the exit
 * node is chosen meanwhile, which stands. */
static void test_retry(const fake_daemon *fake, FakeNM *nm, Watch *w, const Connections *c,
                       TsActions *actions)
{
    guint ruled;

    /* Tried again, failing again, quietly; then, once tailscaled recommends an exit node, it's
     * turned on, which it says. */
    fail_on_cafe(fake, nm, w, c, FALSE);
    ruled = w->ruled;
    run_for(TS_NETWORKS_RETRY_MS * 5 / 2);
    CHECK(w->ruled == ruled);
    recommendable(fake, TRUE);
    w->until = ruled + 1;
    CHECK(wait_until(on_ruled_reached, w));
    CHECK(wait_on(w, CAFE_KEY));
    CHECK_RULED(w, ruled + 1, "Exit Node Turned On", ON_CAFE "Automatic.");
    CHECK_AUTOMATIC(fake);

    /* Off the network a moment, as the try comes, it's tried once the computer is back on it. */
    fail_on_cafe(fake, nm, w, c, FALSE);
    ruled = w->ruled;
    join(nm, w, NULL, 0, NULL);
    run_for(TS_NETWORKS_RETRY_MS * 2);
    recommendable(fake, TRUE);
    join(nm, w, &c->cafe, 1, CAFE_KEY);
    w->until = ruled + 1;
    CHECK(wait_until(on_ruled_reached, w));
    CHECK(wait_on(w, CAFE_KEY));
    CHECK_RULED(w, ruled + 1, "Exit Node Turned On", ON_CAFE "Automatic.");
    CHECK_AUTOMATIC(fake);

    /* An exit node chosen meanwhile, by another app, stands. */
    fail_on_cafe(fake, nm, w, c, FALSE);
    ruled = w->ruled;
    use_by_hand(fake, EXIT_NODE);
    recommendable(fake, TRUE);
    run_for(TS_NETWORKS_RETRY_MS * 3);
    CHECK(wait_on(w, CAFE_KEY));
    CHECK(w->ruled == ruled);
    CHECK_EXIT_NODE(fake, EXIT_NODE);

    /* And one chosen through Tailspin's actions, as from the window, though it's none, as before. */
    fail_on_cafe(fake, nm, w, c, FALSE);
    ruled = w->ruled;
    ts_actions_run(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL, NULL, NULL);
    w->until = w->done + 1;
    CHECK(wait_until(on_done_reached, w));
    recommendable(fake, TRUE);
    run_for(TS_NETWORKS_RETRY_MS * 3);
    CHECK(wait_on(w, CAFE_KEY));
    CHECK(w->ruled == ruled);
    CHECK_EXIT_NODE(fake, "");

    /* One chosen through Tailspin's actions while a try reads tailscaled's state, which may not show
     * it yet, stands too: the try leaves it be. */
    fail_on_cafe(fake, nm, w, c, TRUE);
    ruled = w->ruled;
    CHECK(wait_until(on_idle, w)); /* between tries */
    recommendable(fake, TRUE);
    CHECK(wait_until(on_ruling, w)); /* the next try reads tailscaled's state */
    ts_actions_run(actions, TS_ACTION_EXIT_NODE, EXIT_NODE, NULL, NULL);
    w->until = w->done + 1;
    CHECK(wait_until(on_done_reached, w));
    CHECK(wait_until(on_idle, w));
    run_for(TS_NETWORKS_RETRY_MS * 3);
    CHECK(w->ruled == ruled && !ts_networks_is_ruling(w->networks));
    CHECK_EXIT_NODE(fake, EXIT_NODE);

    /* One that couldn't be chosen through them leaves the exit node to the rule, tried again. */
    fail_on_cafe(fake, nm, w, c, FALSE);
    ruled = w->ruled;
    ts_actions_run(actions, TS_ACTION_USE_EXIT_NODE, NULL, NULL, NULL);
    w->until = w->done + 1;
    CHECK(wait_until(on_done_reached, w));
    CHECK(w->action_failed); /* nothing to turn back on, nor recommended */
    recommendable(fake, TRUE);
    w->until = ruled + 1;
    CHECK(wait_until(on_ruled_reached, w));
    CHECK(wait_on(w, CAFE_KEY));
    CHECK_RULED(w, ruled + 1, "Exit Node Turned On", ON_CAFE "Automatic.");
    CHECK_AUTOMATIC(fake);

    /* One chosen through the actions while a try can't read tailscaled's state stands too: the try
     * ends quietly, and isn't tried again once tailscaled can be read. */
    join(nm, w, &c->office, 1, OFFICE_KEY);
    scenario(fake, "{\"broken_status\": true, \"read_delay\": 0.2}");
    ruled = w->ruled;
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    CHECK(wait_until(on_ruling, w));
    ts_actions_run(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL, NULL, NULL);
    w->until = w->done + 1;
    CHECK(wait_until(on_done_reached, w));
    CHECK(!w->action_failed);
    CHECK(wait_on(w, CAFE_KEY));
    scenario(fake, "{}");
    run_for(TS_NETWORKS_RETRY_MS * 3);
    CHECK(w->ruled == ruled && !ts_networks_is_ruling(w->networks));
    CHECK_EXIT_NODE(fake, EXIT_NODE); /* as the scenario has it: no rule turned Automatic on */

    /* One chosen through the actions after the computer joined a network, while that network's rule
     * waits behind another network's, stands against both. */
    join(nm, w, &c->office, 1, OFFICE_KEY);
    scenario(fake, "{\"read_delay\": 0.2}");
    ruled = w->ruled;
    fake_nm_set_active(nm, &c->home, NULL, 1);
    fake_nm_flush(nm);
    CHECK(wait_until(on_ruling, w));
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    w->want = CAFE_KEY;
    CHECK(wait_until(on_current, w));
    CHECK(ts_networks_is_ruling(w->networks)); /* Home's still */
    ts_actions_run(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL, NULL, NULL);
    w->until = w->done + 1;
    CHECK(wait_until(on_done_reached, w));
    CHECK(!w->action_failed);
    CHECK(wait_on(w, CAFE_KEY));
    run_for(TS_NETWORKS_RETRY_MS * 3);
    CHECK(wait_on(w, CAFE_KEY));
    CHECK(w->ruled == ruled);
    CHECK_EXIT_NODE(fake, "");

    /* One chosen through the actions while the computer is on another network a moment, as the
     * café's rule reads tailscaled's state, stands only till the computer is back on the café,
     * which is joining it again, though before that rule ends. */
    join(nm, w, &c->office, 1, OFFICE_KEY);
    recommendable(fake, TRUE);
    use_by_hand(fake, EXIT_NODE);
    ruled = w->ruled;
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    CHECK(wait_until(on_ruling, w));
    fake_nm_set_active(nm, &c->office, NULL, 1);
    fake_nm_flush(nm);
    w->want = OFFICE_KEY;
    CHECK(wait_until(on_current, w));
    ts_actions_run(actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL, NULL, NULL);
    w->until = w->done + 1;
    CHECK(wait_until(on_done_reached, w));
    CHECK(!w->action_failed);
    CHECK(ts_networks_is_ruling(w->networks) && w->ruled == ruled); /* the café's rule still */
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    w->want = CAFE_KEY;
    CHECK(wait_until(on_current, w));
    CHECK(wait_on(w, CAFE_KEY));
    CHECK_RULED(w, ruled + 1, "Exit Node Turned On", ON_CAFE "Automatic.");
    CHECK_AUTOMATIC(fake);

    /* A first try that waits for an exit node being chosen through the actions, which fails, is
     * the first try still, which tells of its failure. */
    join(nm, w, &c->office, 1, OFFICE_KEY);
    scenario(fake, "{\"suggestable\": [\"" EXIT_NODE "\"], \"read_delay\": 0.2}");
    recommendable(fake, FALSE);
    use_by_hand(fake, "");
    ruled = w->ruled;
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    CHECK(wait_until(on_ruling, w));
    ts_actions_run(actions, TS_ACTION_USE_EXIT_NODE, NULL, NULL, NULL);
    w->until = ruled + 1;
    CHECK(wait_until(on_ruled_reached, w));
    CHECK_FAILED(w, ruled + 1, "Couldn't Turn On the Exit Node",
                 "This computer joined “Cafe”, a network you don't trust, but Tailspin couldn't "
                 "turn on the exit node: tailscaled recommends no exit node now, so it can't "
                 "choose one automatically.");
    join(nm, w, &c->office, 1, OFFICE_KEY);

    /* A try whose action fails after the exit node for untrusted networks was chosen anew isn't
     * tried again, though the computer joins another network meanwhile, and then the café again:
     * the new choice's rule goes instead, which the marks, hidden by then, keep from acting; shown
     * again, they leave the exit node be till the computer joins another network. The next try's
     * action waits for tailscaled's state till then. */
    w->hold_fake = fake;
    fail_on_cafe(fake, nm, w, c, FALSE);
    ruled = w->ruled;
    CHECK(wait_until(on_holding, w));
    CHECK(ts_networks_set_exit_node(w->networks, EXIT_NODE, NULL));
    set_policy("[Policy]\nTrustedNetworks=hide\n");
    fake_nm_set_active(nm, &c->office, NULL, 1);
    fake_nm_flush(nm);
    w->want = OFFICE_KEY;
    CHECK(wait_until(on_current, w));
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    w->want = CAFE_KEY;
    CHECK(wait_until(on_current, w));
    CHECK(ts_networks_is_ruling(w->networks));
    let_reads_go(fake, w);
    CHECK(wait_until(on_idle, w));
    clear_policy();
    recommendable(fake, TRUE);
    run_for(TS_NETWORKS_RETRY_MS * 3);
    CHECK(wait_on(w, CAFE_KEY));
    CHECK(w->ruled == ruled);
    CHECK_EXIT_NODE(fake, "");
    join(nm, w, &c->office, 1, OFFICE_KEY);
    CHECK(ts_networks_set_exit_node(w->networks, TS_AUTO_EXIT_NODE, NULL));

    /* Tried TS_NETWORKS_RETRIES times again at most. */
    fail_on_cafe(fake, nm, w, c, FALSE);
    ruled = w->ruled;
    run_for(TS_NETWORKS_RETRY_MS * (TS_NETWORKS_RETRIES * 2 + 3));
    CHECK(wait_on(w, CAFE_KEY));
    recommendable(fake, TRUE);
    run_for(TS_NETWORKS_RETRY_MS * 3);
    CHECK(w->ruled == ruled && !ts_networks_is_ruling(w->networks));
    CHECK_EXIT_NODE(fake, "");
    join(nm, w, &c->office, 1, OFFICE_KEY);
    scenario(fake, "{}");
}

/* NetworkManager gone and back: the network it comes back on is no change; and Tailspin started
 * on a marked network applies its rule. */
static void test_restarts(const fake_daemon *fake, const char *address, FakeNM **nm, Watch *w,
                          Connections *c, TsSettings *settings, TsActions *actions,
                          GDBusConnection *client)
{
    const TsNetwork *n;
    TsNetworks *again;
    Watch w2;
    guint ruled;

    join(*nm, w, &c->cafe, 1, CAFE_KEY);
    use_by_hand(fake, "");
    ruled = w->ruled;
    fake_nm_free(*nm);
    CHECK(wait_until(on_gone, w));
    CHECK(ts_networks_get_current(w->networks) == NULL);
    /* The marked networks stay listed, as NetworkManager has none now. */
    n = find(w->networks, CAFE_KEY);
    CHECK(n != NULL && !n->saved && strcmp(n->name, "Cafe") == 0);
    n = find(w->networks, HOME_KEY);
    CHECK(n != NULL && !n->saved);
    CHECK(find(w->networks, OFFICE_KEY) == NULL);
    *nm = fake_nm_new(address);
    CHECK(*nm != NULL);
    if (*nm == NULL)
        return;
    add_connections(*nm, c);
    join(*nm, w, &c->cafe, 1, CAFE_KEY);
    settle();
    CHECK(w->ruled == ruled);
    CHECK_EXIT_NODE(fake, "");

    /* Started while the computer is on an untrusted network: its rule acts. */
    again = ts_networks_new(client, settings, actions, &fake->addr);
    watch(&w2, again);
    CHECK(wait_on(&w2, CAFE_KEY));
    CHECK_RULED(&w2, 1, "Exit Node Turned On", ON_CAFE "Automatic.");
    CHECK_AUTOMATIC(fake);
    /* Marking a network NetworkManager has no connection for: listed, as it's marked. */
    CHECK(ts_networks_set_trust(again, "wifi:Airport", TS_TRUST_UNTRUSTED, NULL));
    n = find(again, "wifi:Airport");
    CHECK(n != NULL && !n->saved && strcmp(n->name, "Airport") == 0);
    CHECK(ts_networks_set_trust(again, "wifi:Airport", TS_TRUST_NONE, NULL));
    CHECK(find(again, "wifi:Airport") == NULL);
    /* The name that isn't UTF-8, marked by its key. */
    CHECK(ts_networks_set_trust(again, ODD_KEY, TS_TRUST_TRUSTED, NULL));
    CHECK(ts_settings_get_trust(settings, ODD_KEY) == TS_TRUST_TRUSTED);
    unwatch(&w2);
    /* Stopped as the window stops it, as a request of its own may still hold it. */
    g_object_run_dispose(G_OBJECT(again));
    g_object_unref(again);
    settle();
}

/* A network marked anew while the computer is off it a moment, or the exit node for untrusted
 * networks chosen anew then, acts as the computer joins it again. */
static void test_marked_while_off(const fake_daemon *fake, FakeNM *nm, Watch *w,
                                  const Connections *c)
{
    guint ruled;

    join(nm, w, &c->office, 1, OFFICE_KEY);
    scenario(fake, "{}");
    use_by_hand(fake, "");
    ruled = w->ruled;
    join(nm, w, &c->cafe, 1, CAFE_KEY);
    CHECK_RULED(w, ruled + 1, "Exit Node Turned On", ON_CAFE "Automatic.");
    /* Off it, marked trusted: nothing yet; joined again, the exit node goes off. */
    join(nm, w, NULL, 0, NULL);
    CHECK(ts_networks_set_trust(w->networks, CAFE_KEY, TS_TRUST_TRUSTED, NULL));
    settle();
    CHECK(w->ruled == ruled + 1);
    join(nm, w, &c->cafe, 1, CAFE_KEY);
    CHECK_RULED(w, ruled + 2, "Exit Node Turned Off",
                "This computer joined “Cafe”, a network you trust, so Tailspin turned the exit node "
                "off.");
    CHECK_EXIT_NODE(fake, "");
    /* Untrusted again, then, off it, another exit node chosen for untrusted networks: it goes on as
     * the computer joins it again. */
    CHECK(ts_networks_set_trust(w->networks, CAFE_KEY, TS_TRUST_UNTRUSTED, NULL));
    CHECK(wait_on(w, CAFE_KEY));
    CHECK_RULED(w, ruled + 3, "Exit Node Turned On", ON_CAFE "Automatic.");
    join(nm, w, NULL, 0, NULL);
    CHECK(ts_networks_set_exit_node(w->networks, EXIT_NODE, NULL));
    settle();
    CHECK(w->ruled == ruled + 3);
    join(nm, w, &c->cafe, 1, CAFE_KEY);
    CHECK_RULED(w, ruled + 4, "Exit Node Turned On", ON_CAFE EXIT_NODE_NAME ".");
    CHECK_EXIT_NODE(fake, EXIT_NODE);
    /* As it was: Automatic. */
    CHECK(ts_networks_set_exit_node(w->networks, TS_AUTO_EXIT_NODE, NULL));
    CHECK(wait_on(w, CAFE_KEY));
    CHECK_RULED(w, ruled + 5, "Exit Node Turned On", ON_CAFE "Automatic.");
}

/* Stopped, as the window stops it as it leaves the application: a rule reading tailscaled's state
 * ends without acting, and it follows NetworkManager no more, starting no other. */
static void test_stop(const fake_daemon *fake, FakeNM *nm, Watch *w, const Connections *c)
{
    guint ruled;

    join(nm, w, &c->office, 1, OFFICE_KEY);
    scenario(fake, "{\"read_delay\": 0.2}");
    CHECK_EXIT_NODE(fake, EXIT_NODE);
    ruled = w->ruled;
    fake_nm_set_active(nm, &c->home, NULL, 1);
    fake_nm_flush(nm);
    CHECK(wait_until(on_ruling, w));
    g_object_run_dispose(G_OBJECT(w->networks));
    CHECK(wait_until(on_idle, w));
    fake_nm_set_active(nm, &c->cafe, NULL, 1);
    fake_nm_flush(nm);
    settle();
    CHECK_STR(ts_networks_get_current(w->networks), HOME_KEY);
    CHECK(w->ruled == ruled && !ts_networks_is_ruling(w->networks));
    CHECK_EXIT_NODE(fake, EXIT_NODE);
    scenario(fake, "{}");
}

int main(int argc, char **argv)
{
    char *address = NULL, *dir, *path;
    GDBusConnection *client;
    GSubprocess *daemon;
    fake_daemon fake;
    Connections c;
    TsSettings *settings;
    TsActions *actions;
    TsNetworks *networks;
    gboolean missing;
    FakeNM *nm;
    Watch w;

    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc != 4) {
        fprintf(stderr, "usage: %s PYTHON FAKE_SCRIPT DBUS_CONFIG\n", argv[0]);
        return 2;
    }
    g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    daemon = test_bus_start("networks", argv[3], &address, &missing);
    if (daemon == NULL && missing && getenv("TAILSPIN_REQUIRE_DBUS") == NULL) {
        printf("networks: skipped: dbus-daemon isn't installed\n");
        return check_report("networks");
    }
    CHECK(daemon != NULL);
    if (daemon == NULL)
        return check_report("networks");
    clear_policy();
    if (fake_start(&fake, argv[1], argv[2], "tcp:127.0.0.1:0") != 1) {
        fprintf(stderr, "networks: couldn't start the fake tailscaled\n");
        test_bus_stop(daemon);
        return 1;
    }
    dir = g_dir_make_tmp("tailspin-networks-XXXXXX", NULL);
    path = g_build_filename(dir, "settings.ini", NULL);
    settings = ts_settings_new(path);
    actions = ts_actions_new(&fake.addr);
    client = test_bus_connect("networks", address);
    nm = fake_nm_new(address);
    CHECK(client != NULL && nm != NULL);
    if (client != NULL && nm != NULL) {
        add_connections(nm, &c);
        fake_nm_flush(nm);
        networks = ts_networks_new(client, settings, actions, &fake.addr);
        watch(&w, networks);
        g_signal_connect(actions, "started", G_CALLBACK(on_action_started), &w);
        g_signal_connect(actions, "done", G_CALLBACK(on_action_done), &w);
        w.listed = 4;
        CHECK(wait_until(on_listed, &w));
        test_list(nm, &w, &c);
        test_rules(&fake, nm, &w, &c, path);
        test_queue(&fake, nm, &w, &c);
        test_policies(&fake, nm, &w, &c);
        test_retry(&fake, nm, &w, &c, actions);
        test_restarts(&fake, address, &nm, &w, &c, settings, actions, client);
        if (nm != NULL) {
            test_marked_while_off(&fake, nm, &w, &c);
            test_stop(&fake, nm, &w, &c);
        }
        g_signal_handlers_disconnect_by_data(actions, &w);
        unwatch(&w);
        g_object_unref(networks);
    }
    fake_nm_free(nm);
    clear_policy();
    settle();
    if (client != NULL) {
        g_dbus_connection_close_sync(client, NULL, NULL);
        g_object_unref(client);
    }
    g_object_unref(actions);
    ts_settings_free(settings);
    g_remove(path);
    g_rmdir(dir);
    g_free(path);
    g_free(dir);
    fake_stop(&fake);
    test_bus_stop(daemon);
    g_free(address);
    return check_report("networks");
}
