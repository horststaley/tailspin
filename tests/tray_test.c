/*
 * The tray icon: its menu as dbusmenu shows it, its pixmaps, and the icon on
 * a bus of the test's own, as a tray would see it, with the test standing in
 * for the tray. Run as `tray_test tests/dbus.conf`.
 */
#include <gio/gio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "ui/dbusmenu.h"
#include "ui/tray-icon.h"
#include "ui/tray-status.h"
#include "ui/tray.h"

#define ID "io.github.horststaley.Tailspin"
#define CALL_TIMEOUT_MS 3000
#define WAIT_MS 10000 /* longer than a call's timeout, so every call has answered by then */

static gboolean timed_out;

static gboolean on_wait_timeout(gpointer data)
{
    (void)data;
    timed_out = TRUE;
    return G_SOURCE_REMOVE;
}

/* Runs the main loop until done says so, or for WAIT_MS; returns what done says. */
static gboolean wait_until(gboolean (*done)(gpointer), gpointer data)
{
    guint timeout;

    timed_out = FALSE;
    timeout = g_timeout_add(WAIT_MS, on_wait_timeout, NULL);
    while (!done(data) && !timed_out)
        g_main_context_iteration(NULL, TRUE);
    if (!timed_out)
        g_source_remove(timeout);
    return done(data);
}

static void flush(void)
{
    while (g_main_context_iteration(NULL, FALSE))
        ;
}

/* The actions the menu acts on, and what was done with them. */
typedef struct {
    GSimpleActionGroup *app;
    GSimpleActionGroup *win;
    int quits;
    int presents;
    int connects;  /* changes to "connected" */
    char *account; /* the account last picked */
} Actions;

static void on_quit(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    (void)action;
    (void)parameter;
    ((Actions *)data)->quits++;
}

static void on_present(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    (void)action;
    (void)parameter;
    ((Actions *)data)->presents++;
}

static void on_connected_changed(GSimpleAction *action, GVariant *value, gpointer data)
{
    ((Actions *)data)->connects++;
    g_simple_action_set_state(action, value);
}

static void on_account_changed(GSimpleAction *action, GVariant *value, gpointer data)
{
    Actions *a = data;

    g_free(a->account);
    a->account = g_variant_dup_string(value, NULL);
    g_simple_action_set_state(action, value);
}

static void actions_init(Actions *a)
{
    static const GActionEntry app_entries[] = {
        {"quit", on_quit, NULL, NULL, NULL, {0}},
    };
    static const GActionEntry win_entries[] = {
        {"present", on_present, NULL, NULL, NULL, {0}},
        {"connected", NULL, NULL, "true", on_connected_changed, {0}},
        {"use-exit-node", NULL, NULL, "false", NULL, {0}},
        {"account", NULL, "s", "'a1b2'", on_account_changed, {0}},
    };

    memset(a, 0, sizeof *a);
    a->app = g_simple_action_group_new();
    a->win = g_simple_action_group_new();
    g_action_map_add_action_entries(G_ACTION_MAP(a->app), app_entries, G_N_ELEMENTS(app_entries),
                                    a);
    g_action_map_add_action_entries(G_ACTION_MAP(a->win), win_entries, G_N_ELEMENTS(win_entries),
                                    a);
    /* As when there's no exit node to turn on. */
    g_simple_action_set_enabled(
        G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(a->win), "use-exit-node")), FALSE);
}

static void actions_clear(Actions *a)
{
    g_object_unref(a->app);
    g_object_unref(a->win);
    g_free(a->account);
}

static void add_account(GMenu *menu, const char *label, GVariant *target)
{
    GMenuItem *item = g_menu_item_new(label, NULL);

    g_menu_item_set_action_and_target_value(item, "win.account", target);
    g_menu_append_item(menu, item);
    g_object_unref(item);
}

/*
 * A menu like the tray's: Open | Connected, Use Exit Node, This Device |
 * Accounts ▸ | Quit. This Device's action is missing, and the third account's
 * target has the wrong type.
 */
static GMenu *test_menu(GMenu **accounts_out)
{
    GMenu *menu = g_menu_new(), *open = g_menu_new(), *state = g_menu_new();
    GMenu *accounts = g_menu_new(), *switching = g_menu_new(), *app = g_menu_new();

    g_menu_append(open, "_Open Tailspin", "win.present");
    g_menu_append(state, "_Connected", "win.connected");
    g_menu_append(state, "Use _Exit Node", "win.use-exit-node");
    g_menu_append(state, "This _Device", "win.show-this-device");
    add_account(accounts, "alex@example.com", g_variant_new_string("a1b2"));
    add_account(accounts, "alex__w@work.example (Work)", g_variant_new_string("c3d4"));
    add_account(accounts, "Wrong", g_variant_new_int32(7));
    g_menu_append_submenu(switching, "_Accounts", G_MENU_MODEL(accounts));
    g_menu_append(app, "_Quit", "app.quit");
    g_menu_append_section(menu, NULL, G_MENU_MODEL(open));
    g_menu_append_section(menu, NULL, G_MENU_MODEL(state));
    g_menu_append_section(menu, NULL, G_MENU_MODEL(switching));
    g_menu_append_section(menu, NULL, G_MENU_MODEL(app));
    g_object_unref(open);
    g_object_unref(state);
    g_object_unref(switching);
    g_object_unref(app);
    *accounts_out = accounts;
    return menu;
}

/* The i-th child of a layout item, (ia{sv}av), or NULL. */
static GVariant *child(GVariant *layout, gsize i)
{
    GVariant *children = g_variant_get_child_value(layout, 2);
    GVariant *result = NULL;

    if (i < g_variant_n_children(children)) {
        GVariant *boxed = g_variant_get_child_value(children, i);

        result = g_variant_get_variant(boxed);
        g_variant_unref(boxed);
    }
    g_variant_unref(children);
    return result;
}

static gsize n_children(GVariant *layout)
{
    GVariant *children = g_variant_get_child_value(layout, 2);
    gsize n = g_variant_n_children(children);

    g_variant_unref(children);
    return n;
}

static gint32 item_id(GVariant *item)
{
    gint32 id = -1;

    if (item != NULL)
        g_variant_get_child(item, 0, "i", &id);
    return id;
}

/* A property of an item, or NULL. */
static GVariant *prop(GVariant *item, const char *name)
{
    GVariant *props = g_variant_get_child_value(item, 1);
    GVariant *value = g_variant_lookup_value(props, name, NULL);

    g_variant_unref(props);
    return value;
}

/* A string property, "" if missing; freed with the next call. */
static const char *prop_string(GVariant *item, const char *name)
{
    static char *last;
    GVariant *value = prop(item, name);

    g_free(last);
    last = value != NULL && g_variant_is_of_type(value, G_VARIANT_TYPE_STRING)
               ? g_variant_dup_string(value, NULL)
               : g_strdup("");
    if (value != NULL)
        g_variant_unref(value);
    return last;
}

/* An int32 property, or missing if it isn't there. */
static gint32 prop_int(GVariant *item, const char *name, gint32 missing)
{
    GVariant *value = prop(item, name);
    gint32 result = missing;

    if (value != NULL && g_variant_is_of_type(value, G_VARIANT_TYPE_INT32))
        result = g_variant_get_int32(value);
    if (value != NULL)
        g_variant_unref(value);
    return result;
}

/* Whether an item can be picked: dbusmenu's default unless "enabled" says otherwise. */
static gboolean enabled(GVariant *item)
{
    GVariant *value = prop(item, "enabled");
    gboolean result = value == NULL || g_variant_get_boolean(value);

    if (value != NULL)
        g_variant_unref(value);
    return result;
}

/* Checks the item at i of layout; toggle_type "" for none. Returns its ID. */
static gint32 check_item(GVariant *layout, gsize i, const char *label, gboolean can_pick,
                         const char *toggle_type, gint32 toggle_state)
{
    GVariant *item = child(layout, i);
    gint32 id;

    CHECK(item != NULL);
    if (item == NULL)
        return -1;
    CHECK_STR(prop_string(item, "label"), label);
    CHECK(enabled(item) == can_pick);
    CHECK_STR(prop_string(item, "toggle-type"), toggle_type);
    CHECK(prop_int(item, "toggle-state", -1) == toggle_state);
    CHECK_STR(prop_string(item, "type"), "");
    id = item_id(item);
    CHECK(id > 0);
    g_variant_unref(item);
    return id;
}

static void check_separator(GVariant *layout, gsize i)
{
    GVariant *item = child(layout, i);

    CHECK(item != NULL);
    if (item == NULL)
        return;
    CHECK_STR(prop_string(item, "type"), "separator");
    CHECK(n_children(item) == 0);
    g_variant_unref(item);
}

/* The IDs of the test menu's items. */
typedef struct {
    gint32 open, connected, exit_node, device, accounts, a1b2, c3d4, wrong, quit;
} Ids;

/* Checks the test menu's layout, the connect checkbox and the current account as given. */
static void check_layout(GVariant *layout, gboolean connected, const char *account, Ids *ids)
{
    GVariant *accounts;

    CHECK(item_id(layout) == 0);
    CHECK_STR(prop_string(layout, "children-display"), "submenu");
    CHECK(n_children(layout) == 9);
    ids->open = check_item(layout, 0, "_Open Tailspin", TRUE, "", -1);
    check_separator(layout, 1);
    ids->connected = check_item(layout, 2, "_Connected", TRUE, "checkmark", connected ? 1 : 0);
    ids->exit_node = check_item(layout, 3, "Use _Exit Node", FALSE, "checkmark", 0);
    ids->device = check_item(layout, 4, "This _Device", FALSE, "", -1);
    check_separator(layout, 5);
    ids->accounts = check_item(layout, 6, "_Accounts", TRUE, "", -1);
    check_separator(layout, 7);
    ids->quit = check_item(layout, 8, "_Quit", TRUE, "", -1);
    accounts = child(layout, 6);
    if (accounts == NULL)
        return;
    CHECK_STR(prop_string(accounts, "children-display"), "submenu");
    CHECK(n_children(accounts) == 3);
    ids->a1b2 = check_item(accounts, 0, "alex@example.com", TRUE, "radio",
                           strcmp(account, "a1b2") == 0);
    ids->c3d4 = check_item(accounts, 1, "alex__w@work.example (Work)", TRUE, "radio",
                           strcmp(account, "c3d4") == 0);
    /* A target the action can't take: neither picked nor pickable. */
    ids->wrong = check_item(accounts, 2, "Wrong", FALSE, "", -1);
    g_variant_unref(accounts);
}

static void test_layout(void)
{
    Actions a;
    GMenu *accounts, *menu;
    TsDbusMenu *m;
    GVariant *layout;
    guint revision, before;
    Ids ids, again;

    actions_init(&a);
    menu = test_menu(&accounts);
    m = ts_dbus_menu_new(G_MENU_MODEL(menu), G_ACTION_GROUP(a.app), G_ACTION_GROUP(a.win));
    layout = ts_dbus_menu_get_layout(m, &revision);
    check_layout(layout, TRUE, "a1b2", &ids);
    g_variant_unref(layout);

    /* Picking items does what their actions do. */
    CHECK(ts_dbus_menu_click(m, ids.c3d4));
    CHECK_STR(a.account, "c3d4");
    CHECK(ts_dbus_menu_click(m, ids.connected));
    CHECK(a.connects == 1);
    CHECK(ts_dbus_menu_click(m, ids.open) && ts_dbus_menu_click(m, ids.quit));
    CHECK(a.presents == 1 && a.quits == 1);
    /* Items that can't be picked do nothing; there's no item 9999. */
    CHECK(ts_dbus_menu_click(m, ids.exit_node) && ts_dbus_menu_click(m, ids.device));
    CHECK(ts_dbus_menu_click(m, ids.wrong) && ts_dbus_menu_click(m, ids.accounts));
    CHECK_STR(a.account, "c3d4");
    CHECK(!ts_dbus_menu_click(m, 9999));

    /* The layout follows the actions, with a new revision, each item keeping its ID. */
    flush();
    before = revision;
    layout = ts_dbus_menu_get_layout(m, &revision);
    check_layout(layout, FALSE, "c3d4", &again);
    g_variant_unref(layout);
    CHECK(revision > before);
    CHECK(memcmp(&ids, &again, sizeof ids) == 0);
    /* Nothing changed, nothing new. */
    g_simple_action_set_state(
        G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(a.win), "connected")),
        g_variant_new_boolean(FALSE));
    flush();
    g_variant_unref(ts_dbus_menu_get_layout(m, &before));
    CHECK(before == revision);

    /* It follows the menu too: an account removed takes its item along, and
     * the others keep their IDs; an item's ID isn't given to another. */
    g_menu_remove(accounts, 0);
    flush();
    layout = ts_dbus_menu_get_layout(m, &before);
    CHECK(before == revision + 1);
    revision = before;
    if (n_children(layout) == 9) {
        GVariant *submenu = child(layout, 6);

        CHECK(n_children(submenu) == 2);
        CHECK(check_item(submenu, 0, "alex__w@work.example (Work)", TRUE, "radio", 1) ==
              ids.c3d4);
        g_variant_unref(submenu);
    }
    CHECK(check_item(layout, 8, "_Quit", TRUE, "", -1) == ids.quit);
    g_variant_unref(layout);
    CHECK(!ts_dbus_menu_click(m, ids.a1b2));
    add_account(accounts, "alex@example.com", g_variant_new_string("a1b2"));
    flush();
    layout = ts_dbus_menu_get_layout(m, NULL);
    if (n_children(layout) == 9) {
        GVariant *submenu = child(layout, 6);
        gint32 id = check_item(submenu, 2, "alex@example.com", TRUE, "radio", 0);

        CHECK(id != ids.a1b2 && id > ids.quit);
        g_variant_unref(submenu);
    }
    g_variant_unref(layout);

    /* An action taken away makes its item one that can't be picked. */
    g_action_map_remove_action(G_ACTION_MAP(a.app), "quit");
    flush();
    layout = ts_dbus_menu_get_layout(m, NULL);
    check_item(layout, 8, "_Quit", FALSE, "", -1);
    g_variant_unref(layout);

    ts_dbus_menu_free(m);
    g_object_unref(accounts);
    g_object_unref(menu);
    actions_clear(&a);
}

/* The pixel at (x, y) of a pixmap, (iiay): alpha, red, green, blue. */
static void pixel(GVariant *pixmap, int x, int y, guint8 argb[4])
{
    GVariant *bytes = g_variant_get_child_value(pixmap, 2);
    gsize n;
    const guint8 *data = g_variant_get_fixed_array(bytes, &n, 1);
    gint32 width;

    g_variant_get_child(pixmap, 0, "i", &width);
    memset(argb, 0, 4);
    if ((gsize)(y * width + x) * 4 + 4 <= n)
        memcpy(argb, data + (gsize)(y * width + x) * 4, 4);
    g_variant_unref(bytes);
}

static gboolean near(guint8 value, int want)
{
    return abs((int)value - want) <= 2;
}

static void test_icons(void)
{
    static const int sizes[] = {16, 22, 24, 32, 44, 48, 64};
    /* Each icon's disc, in 0-255. */
    static const int discs[TS_TRAY_ICON_COUNT][3] = {
        [TS_TRAY_ICON_OFF] = {94, 92, 99},
        [TS_TRAY_ICON_ON] = {28, 112, 217},
        [TS_TRAY_ICON_EXIT_NODE] = {38, 163, 105},
    };
    GVariant *icons[TS_TRAY_ICON_COUNT];

    for (int icon = 0; icon < TS_TRAY_ICON_COUNT; icon++) {
        GVariant *pixmaps = g_variant_ref_sink(ts_tray_icon_pixmaps((ts_tray_icon)icon));

        icons[icon] = pixmaps;
        CHECK(g_variant_is_of_type(pixmaps, G_VARIANT_TYPE("a(iiay)")));
        CHECK(g_variant_n_children(pixmaps) == G_N_ELEMENTS(sizes));
        for (gsize i = 0; i < g_variant_n_children(pixmaps) && i < G_N_ELEMENTS(sizes); i++) {
            GVariant *pixmap = g_variant_get_child_value(pixmaps, i);
            GVariant *bytes = g_variant_get_child_value(pixmap, 2);
            gint32 width, height;
            guint8 argb[4];

            g_variant_get_child(pixmap, 0, "i", &width);
            g_variant_get_child(pixmap, 1, "i", &height);
            CHECK(width == sizes[i] && height == sizes[i]);
            CHECK(g_variant_n_children(bytes) == (gsize)width * (gsize)height * 4);
            /* The corners are clear, outside the disc. */
            pixel(pixmap, 0, 0, argb);
            CHECK(argb[0] == 0);
            pixel(pixmap, width - 1, height - 1, argb);
            CHECK(argb[0] == 0);
            if (width == 64) {
                /* Near the disc's edge, below the spiral: the disc's own colour. */
                pixel(pixmap, 32, 60, argb);
                CHECK(argb[0] == 255 && near(argb[1], discs[icon][0]) &&
                      near(argb[2], discs[icon][1]) && near(argb[3], discs[icon][2]));
                /* The spiral's outer end, straight below the centre: white, or,
                 * off, white seen through over the grey. */
                pixel(pixmap, 32, 53, argb);
                CHECK(argb[0] == 255);
                if (icon == TS_TRAY_ICON_OFF)
                    CHECK(near(argb[1], 190) && near(argb[2], 190) && near(argb[3], 193));
                else
                    CHECK(argb[1] == 255 && argb[2] == 255 && argb[3] == 255);
            }
            g_variant_unref(bytes);
            g_variant_unref(pixmap);
        }
    }
    CHECK(!g_variant_equal(icons[TS_TRAY_ICON_OFF], icons[TS_TRAY_ICON_ON]));
    CHECK(!g_variant_equal(icons[TS_TRAY_ICON_ON], icons[TS_TRAY_ICON_EXIT_NODE]));
    for (int icon = 0; icon < TS_TRAY_ICON_COUNT; icon++)
        g_variant_unref(icons[icon]);
}

static void check_status_text(const TsSnapshot *snapshot, ts_tray_icon icon, const char *want)
{
    char *text = ts_tray_status_text(snapshot);

    CHECK(ts_tray_status_icon(snapshot) == icon);
    CHECK_STR(text, want);
    g_free(text);
}

static void check_device(const TsSnapshot *snapshot, const char *address, const char *label)
{
    char *got = ts_tray_device_label(snapshot);

    if (address == NULL)
        CHECK(ts_tray_device_address(snapshot) == NULL);
    else
        CHECK_STR(ts_tray_device_address(snapshot), address);
    CHECK_STR(got, label);
    g_free(got);
}

/* What the icon, its tooltip and This Device show of what the window read. */
static void test_status(void)
{
    char *ips[] = {"fd7a:115c:a1e0::1", "100.64.0.1"};
    ts_peer peers[2];
    TsSnapshot s;

    check_status_text(NULL, TS_TRAY_ICON_OFF, "Starting");
    check_device(NULL, NULL, "This _Device");
    memset(&s, 0, sizeof s);
    check_status_text(&s, TS_TRAY_ICON_OFF, "Can't reach Tailscale");
    check_device(&s, NULL, "This _Device");

    memset(peers, 0, sizeof peers);
    peers[0].name = "nas";
    peers[1].name = "exit_box";
    s.ok = TRUE;
    s.status.backend_state = TS_BACKEND_RUNNING;
    s.status.tailnet = "example.com";
    s.status.have_self = TRUE;
    s.status.self.name = "laptop_1";
    s.status.self.ips = ips;
    s.status.self.n_ips = 2;
    s.status.peers = peers;
    s.status.n_peers = 2;
    s.prefs.exit_node_id = "";
    s.prefs.exit_node_prior = "";
    check_status_text(&s, TS_TRAY_ICON_ON, "Connected to example.com");
    /* The IPv4 address, though listed second; underscores doubled, as for a mnemonic. */
    check_device(&s, "100.64.0.1", "This _Device: laptop__1 (100.64.0.1)");
    s.prefs.exit_node_id = "nExit2";
    check_status_text(&s, TS_TRAY_ICON_EXIT_NODE, "Connected to example.com through an exit node");
    peers[1].exit_node = true;
    check_status_text(&s, TS_TRAY_ICON_EXIT_NODE, "Connected to example.com through exit_box");
    s.status.tailnet = "";
    check_status_text(&s, TS_TRAY_ICON_EXIT_NODE, "Connected through exit_box");
    s.status.self.n_ips = 1; /* IPv6 alone */
    check_device(&s, "fd7a:115c:a1e0::1", "This _Device: laptop__1 (fd7a:115c:a1e0::1)");
    s.status.self.n_ips = 0;
    check_device(&s, NULL, "This _Device");
    s.status.have_self = FALSE;
    check_status_text(&s, TS_TRAY_ICON_EXIT_NODE, "Connecting");

    /* Off in every other state, an exit node chosen or not. */
    s.status.backend_state = TS_BACKEND_STOPPED;
    check_status_text(&s, TS_TRAY_ICON_OFF, "Disconnected");
    s.status.backend_state = TS_BACKEND_STARTING;
    check_status_text(&s, TS_TRAY_ICON_OFF, "Connecting");
    s.status.backend_state = TS_BACKEND_NEEDS_LOGIN;
    check_status_text(&s, TS_TRAY_ICON_OFF, "Not logged in");
    s.status.backend_state = TS_BACKEND_NEEDS_MACHINE_AUTH;
    check_status_text(&s, TS_TRAY_ICON_OFF, "Waiting for approval");
    s.status.backend_state = TS_BACKEND_NO_STATE;
    check_status_text(&s, TS_TRAY_ICON_OFF, "Starting");
}

/* ---- On a bus ---- */

static const char watcher_xml[] =
    "<node>"
    "  <interface name='org.kde.StatusNotifierWatcher'>"
    "    <method name='RegisterStatusNotifierItem'>"
    "      <arg name='service' type='s' direction='in'/>"
    "    </method>"
    "    <property name='RegisteredStatusNotifierItems' type='as' access='read'/>"
    "    <property name='IsStatusNotifierHostRegistered' type='b' access='read'/>"
    "    <property name='ProtocolVersion' type='i' access='read'/>"
    "    <signal name='StatusNotifierHostRegistered'/>"
    "    <signal name='StatusNotifierHostUnregistered'/>"
    "  </interface>"
    "</node>";

/* The test's StatusNotifierWatcher, which stands in for the desktop's. */
typedef struct {
    GDBusConnection *connection;
    guint registration;
    gboolean host;
    int registrations;
    char *service; /* the last icon registered */
} Watcher;

static void on_watcher_call(GDBusConnection *connection, const char *sender, const char *path,
                            const char *interface, const char *method, GVariant *parameters,
                            GDBusMethodInvocation *invocation, gpointer data)
{
    Watcher *w = data;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)method;
    g_free(w->service);
    g_variant_get(parameters, "(s)", &w->service);
    w->registrations++;
    g_dbus_method_invocation_return_value(invocation, NULL);
}

static GVariant *on_watcher_property(GDBusConnection *connection, const char *sender,
                                     const char *path, const char *interface,
                                     const char *property, GError **error, gpointer data)
{
    Watcher *w = data;
    const char *items[] = {w->service, NULL};

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)error;
    if (strcmp(property, "IsStatusNotifierHostRegistered") == 0)
        return g_variant_new_boolean(w->host);
    if (strcmp(property, "ProtocolVersion") == 0)
        return g_variant_new_int32(0);
    return g_variant_new_strv(items, w->service != NULL ? 1 : 0);
}

/* Takes or gives up a name on the test's bus. */
static gboolean bus_name(GDBusConnection *connection, const char *method, const char *name)
{
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_sync(
        connection, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        method,
        strcmp(method, "RequestName") == 0 ? g_variant_new("(su)", name, 4 /* don't queue */)
                                           : g_variant_new("(s)", name),
        G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, CALL_TIMEOUT_MS, NULL, &error);
    guint32 result = 0;

    if (reply == NULL) {
        fprintf(stderr, "tray: %s %s: %s\n", method, name, error->message);
        g_error_free(error);
        return FALSE;
    }
    g_variant_get(reply, "(u)", &result);
    g_variant_unref(reply);
    return result == 1; /* the primary owner; released */
}

typedef struct {
    gboolean done;
    GVariant *reply;
    GError *error;
} Call;

static void on_call_done(GObject *source, GAsyncResult *result, gpointer data)
{
    Call *call = data;

    call->reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &call->error);
    call->done = TRUE;
}

static gboolean call_done(gpointer data)
{
    return ((Call *)data)->done;
}

/*
 * Calls a method of the icon or its menu, waiting for the answer while the
 * main loop runs, as the icon answers from it. Returns the reply, or NULL and
 * the error in *error, or printed if error is NULL.
 */
static GVariant *call(GDBusConnection *connection, const char *service, const char *path,
                      const char *interface, const char *method, GVariant *parameters,
                      const char *reply_type, GError **error)
{
    Call c = {FALSE, NULL, NULL};

    g_dbus_connection_call(connection, service, path, interface, method, parameters,
                           reply_type != NULL ? G_VARIANT_TYPE(reply_type) : NULL,
                           G_DBUS_CALL_FLAGS_NONE, CALL_TIMEOUT_MS, NULL, on_call_done, &c);
    wait_until(call_done, &c);
    if (c.error != NULL && error != NULL)
        *error = c.error;
    else if (c.error != NULL) {
        fprintf(stderr, "tray: %s: %s\n", method, c.error->message);
        g_error_free(c.error);
    }
    return c.reply;
}

static GVariant *get_property(GDBusConnection *connection, const char *service, const char *name)
{
    GVariant *reply = call(connection, service, "/StatusNotifierItem",
                           "org.freedesktop.DBus.Properties", "Get",
                           g_variant_new("(ss)", "org.kde.StatusNotifierItem", name), "(v)", NULL);
    GVariant *value = NULL;

    if (reply != NULL) {
        g_variant_get(reply, "(v)", &value);
        g_variant_unref(reply);
    }
    return value;
}

/* The menu's layout as the tray gets it, and its revision. */
static GVariant *get_layout(GDBusConnection *connection, const char *service, guint *revision)
{
    static const char *const all[] = {NULL};
    GVariant *reply = call(connection, service, "/MenuBar", "com.canonical.dbusmenu", "GetLayout",
                           g_variant_new("(ii^as)", 0, -1, all), "(u(ia{sv}av))", NULL);
    GVariant *layout = NULL;

    if (reply != NULL) {
        g_variant_get(reply, "(u@(ia{sv}av))", revision, &layout);
        g_variant_unref(reply);
    }
    return layout;
}

/* What the icon did, through its callbacks, and what it said on the bus. */
typedef struct {
    TsTray *tray;
    int activations;
    char *token;
    int state_changes;
    int new_icons, new_tooltips, layout_updates;
} Events;

static void on_activate(const char *token, gpointer data)
{
    Events *e = data;

    e->activations++;
    g_free(e->token);
    e->token = g_strdup(token);
}

static void on_state_changed(gpointer data)
{
    ((Events *)data)->state_changes++;
}

static const TsTrayCallbacks callbacks = {on_activate, on_state_changed};

static void on_signal(GDBusConnection *connection, const char *sender, const char *path,
                      const char *interface, const char *signal, GVariant *parameters,
                      gpointer data)
{
    Events *e = data;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)parameters;
    if (strcmp(signal, "NewIcon") == 0)
        e->new_icons++;
    else if (strcmp(signal, "NewToolTip") == 0)
        e->new_tooltips++;
    else if (strcmp(signal, "LayoutUpdated") == 0)
        e->layout_updates++;
}

static gboolean shown(gpointer data)
{
    return ts_tray_get_state(((Events *)data)->tray) == TS_TRAY_SHOWN;
}

static gboolean hidden(gpointer data)
{
    return ts_tray_get_state(((Events *)data)->tray) == TS_TRAY_HIDDEN;
}

static gboolean status_announced(gpointer data)
{
    Events *e = data;

    return e->new_icons == 1 && e->new_tooltips == 1;
}

static gboolean layout_updated(gpointer data)
{
    return ((Events *)data)->layout_updates == 1;
}

static gboolean activated_once(gpointer data)
{
    return ((Events *)data)->activations == 1;
}

static gboolean activated_twice(gpointer data)
{
    return ((Events *)data)->activations == 2;
}

/* Starts dbus-daemon with the test's config; NULL and *missing if it isn't installed. */
static GSubprocess *start_bus(const char *config, char **address, gboolean *missing)
{
    char *option = g_strconcat("--config-file=", config, NULL);
    GError *error = NULL;
    GSubprocess *bus = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE, &error, "dbus-daemon",
                                        option, "--nofork", "--print-address=1", NULL);
    GDataInputStream *out;

    g_free(option);
    *address = NULL;
    *missing = FALSE;
    if (bus == NULL) {
        *missing = g_error_matches(error, G_SPAWN_ERROR, G_SPAWN_ERROR_NOENT);
        if (!*missing)
            fprintf(stderr, "tray: can't start dbus-daemon: %s\n", error->message);
        g_error_free(error);
        return NULL;
    }
    out = g_data_input_stream_new(g_subprocess_get_stdout_pipe(bus));
    g_filter_input_stream_set_close_base_stream(G_FILTER_INPUT_STREAM(out), FALSE);
    *address = g_data_input_stream_read_line(out, NULL, NULL, &error);
    g_object_unref(out);
    if (*address == NULL) {
        fprintf(stderr, "tray: dbus-daemon gave no address: %s\n",
                error != NULL ? error->message : "it ended");
        g_clear_error(&error);
        g_subprocess_force_exit(bus);
        g_subprocess_wait(bus, NULL, NULL);
        g_object_unref(bus);
        return NULL;
    }
    return bus;
}

static GDBusConnection *connect_bus(const char *address)
{
    GError *error = NULL;
    GDBusConnection *connection = g_dbus_connection_new_for_address_sync(
        address,
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
            G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
        NULL, NULL, &error);

    if (connection == NULL) {
        fprintf(stderr, "tray: can't connect to the test's bus: %s\n", error->message);
        g_error_free(error);
    }
    return connection;
}

/* Checks the icon's properties, as a tray reads them when it takes the icon. */
static void check_properties(GDBusConnection *desktop, const char *service)
{
    GVariant *reply = call(desktop, service, "/StatusNotifierItem",
                           "org.freedesktop.DBus.Properties", "GetAll",
                           g_variant_new("(s)", "org.kde.StatusNotifierItem"), "(a{sv})", NULL);
    GVariant *props, *pixmaps, *tooltip;
    const char *s;
    gboolean b;

    CHECK(reply != NULL);
    if (reply == NULL)
        return;
    props = g_variant_get_child_value(reply, 0);
    CHECK(g_variant_lookup(props, "Category", "&s", &s) && strcmp(s, "ApplicationStatus") == 0);
    CHECK(g_variant_lookup(props, "Id", "&s", &s) && strcmp(s, ID) == 0);
    CHECK(g_variant_lookup(props, "Title", "&s", &s) && strcmp(s, "Tailspin") == 0);
    CHECK(g_variant_lookup(props, "Status", "&s", &s) && strcmp(s, "Active") == 0);
    CHECK(g_variant_lookup(props, "IconName", "&s", &s) && strcmp(s, "") == 0);
    CHECK(g_variant_lookup(props, "Menu", "&o", &s) && strcmp(s, "/MenuBar") == 0);
    CHECK(g_variant_lookup(props, "ItemIsMenu", "b", &b) && !b);
    pixmaps = g_variant_lookup_value(props, "IconPixmap", G_VARIANT_TYPE("a(iiay)"));
    CHECK(pixmaps != NULL);
    if (pixmaps != NULL) {
        GVariant *off = g_variant_ref_sink(ts_tray_icon_pixmaps(TS_TRAY_ICON_OFF));

        CHECK(g_variant_equal(pixmaps, off)); /* until it's told otherwise */
        g_variant_unref(off);
        g_variant_unref(pixmaps);
    }
    tooltip = g_variant_lookup_value(props, "ToolTip", G_VARIANT_TYPE("(sa(iiay)ss)"));
    CHECK(tooltip != NULL);
    if (tooltip != NULL) {
        g_variant_get_child(tooltip, 2, "&s", &s);
        CHECK_STR(s, "Tailspin");
        g_variant_unref(tooltip);
    }
    g_variant_unref(props);
    g_variant_unref(reply);
}

static void check_status(Events *e, GDBusConnection *desktop, const char *service)
{
    GVariant *value, *want;
    const char *text;

    ts_tray_set_status(e->tray, TS_TRAY_ICON_EXIT_NODE, "Connected through an exit node");
    CHECK(wait_until(status_announced, e));
    value = get_property(desktop, service, "IconPixmap");
    want = g_variant_ref_sink(ts_tray_icon_pixmaps(TS_TRAY_ICON_EXIT_NODE));
    CHECK(value != NULL && g_variant_equal(value, want));
    g_variant_unref(want);
    if (value != NULL)
        g_variant_unref(value);
    value = get_property(desktop, service, "ToolTip");
    CHECK(value != NULL);
    if (value != NULL) {
        g_variant_get_child(value, 3, "&s", &text);
        CHECK_STR(text, "Connected through an exit node");
        g_variant_unref(value);
    }
    /* The same again says nothing: a call's answer comes after any signal sent before it. */
    ts_tray_set_status(e->tray, TS_TRAY_ICON_EXIT_NODE, "Connected through an exit node");
    value = get_property(desktop, service, "Title");
    if (value != NULL)
        g_variant_unref(value);
    CHECK(e->new_icons == 1 && e->new_tooltips == 1);
}

static void check_menu(Events *e, Actions *a, GDBusConnection *desktop, const char *service)
{
    GError *error = NULL;
    GVariant *layout, *reply;
    guint revision, later;
    Ids ids, again;

    layout = get_layout(desktop, service, &revision);
    CHECK(layout != NULL);
    if (layout == NULL)
        return;
    check_layout(layout, TRUE, "a1b2", &ids);
    g_variant_unref(layout);

    /* Picking an item: the tray sends Event "clicked", then reads the new layout. */
    reply = call(desktop, service, "/MenuBar", "com.canonical.dbusmenu", "Event",
                 g_variant_new("(isvu)", ids.connected, "clicked", g_variant_new_int32(0), 0u),
                 "()", NULL);
    CHECK(reply != NULL);
    if (reply != NULL)
        g_variant_unref(reply);
    CHECK(a->connects == 1);
    CHECK(wait_until(layout_updated, e));
    layout = get_layout(desktop, service, &later);
    CHECK(layout != NULL && later == revision + 1);
    if (layout != NULL) {
        check_layout(layout, FALSE, "a1b2", &again);
        CHECK(memcmp(&ids, &again, sizeof ids) == 0);
        g_variant_unref(layout);
    }
    reply = call(desktop, service, "/MenuBar", "com.canonical.dbusmenu", "EventGroup",
                 g_variant_new_parsed("([(%i, 'clicked', <0>, @u 0), (9999, 'clicked', <0>, 0)],)",
                                      ids.c3d4),
                 "(ai)", NULL);
    CHECK(reply != NULL);
    if (reply != NULL) {
        GVariant *errors = g_variant_get_child_value(reply, 0);

        CHECK(g_variant_n_children(errors) == 1);
        g_variant_unref(errors);
        g_variant_unref(reply);
    }
    CHECK_STR(a->account, "c3d4");
    reply = call(desktop, service, "/MenuBar", "com.canonical.dbusmenu", "Event",
                 g_variant_new("(isvu)", 9999, "clicked", g_variant_new_int32(0), 0u), "()",
                 &error);
    CHECK(reply == NULL && g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS));
    g_clear_error(&error);
    reply = call(desktop, service, "/MenuBar", "com.canonical.dbusmenu", "GetProperty",
                 g_variant_new("(is)", ids.quit, "label"), "(v)", NULL);
    CHECK(reply != NULL);
    if (reply != NULL) {
        const char *label;

        g_variant_get(reply, "(v)", &layout);
        label = g_variant_get_string(layout, NULL);
        CHECK_STR(label, "_Quit");
        g_variant_unref(layout);
        g_variant_unref(reply);
    }
    reply = call(desktop, service, "/MenuBar", "com.canonical.dbusmenu", "AboutToShow",
                 g_variant_new("(i)", 0), "(b)", NULL);
    CHECK(reply != NULL);
    if (reply != NULL)
        g_variant_unref(reply);
}

static void check_activation(Events *e, GDBusConnection *desktop, const char *service)
{
    GVariant *reply;

    /* A tray that gives an activation token gives it first. */
    reply = call(desktop, service, "/StatusNotifierItem", "org.kde.StatusNotifierItem",
                 "ProvideXdgActivationToken", g_variant_new("(s)", "token-1"), "()", NULL);
    if (reply != NULL)
        g_variant_unref(reply);
    reply = call(desktop, service, "/StatusNotifierItem", "org.kde.StatusNotifierItem",
                 "Activate", g_variant_new("(ii)", 10, 20), "()", NULL);
    CHECK(reply != NULL);
    if (reply != NULL)
        g_variant_unref(reply);
    CHECK(wait_until(activated_once, e));
    CHECK_STR(e->token, "token-1");
    /* A token is for one click alone. */
    reply = call(desktop, service, "/StatusNotifierItem", "org.kde.StatusNotifierItem",
                 "Activate", g_variant_new("(ii)", 10, 20), "()", NULL);
    if (reply != NULL)
        g_variant_unref(reply);
    CHECK(wait_until(activated_twice, e));
    CHECK(e->token == NULL);
}

static void test_bus(const char *config)
{
    static const GDBusInterfaceVTable watcher_vtable = {on_watcher_call, on_watcher_property,
                                                        NULL, {0}};
    Watcher w = {NULL, 0, TRUE, 0, NULL};
    Events e = {0}, lone = {0}, second = {0};
    GDBusConnection *app, *other;
    GDBusNodeInfo *info;
    GSubprocess *bus;
    gboolean missing;
    char *address;
    GMenu *menu, *accounts;
    Actions a;
    guint subscriptions[3];
    static const char *const signals[3][3] = {
        {"/StatusNotifierItem", "org.kde.StatusNotifierItem", "NewIcon"},
        {"/StatusNotifierItem", "org.kde.StatusNotifierItem", "NewToolTip"},
        {"/MenuBar", "com.canonical.dbusmenu", "LayoutUpdated"},
    };

    bus = start_bus(config, &address, &missing);
    if (bus == NULL && missing && getenv("TAILSPIN_REQUIRE_DBUS") == NULL) {
        printf("tray: skipped the tests on a bus: dbus-daemon isn't installed\n");
        return;
    }
    CHECK(bus != NULL);
    if (bus == NULL)
        return;
    w.connection = connect_bus(address);
    app = connect_bus(address);
    other = connect_bus(address);
    CHECK(w.connection != NULL && app != NULL && other != NULL);
    if (w.connection == NULL || app == NULL || other == NULL)
        goto out;

    info = g_dbus_node_info_new_for_xml(watcher_xml, NULL);
    w.registration = g_dbus_connection_register_object(w.connection, "/StatusNotifierWatcher",
                                                       info->interfaces[0], &watcher_vtable, &w,
                                                       NULL, NULL);
    g_dbus_node_info_unref(info);
    CHECK(w.registration != 0);
    CHECK(bus_name(w.connection, "RequestName", "org.kde.StatusNotifierWatcher"));

    actions_init(&a);
    menu = test_menu(&accounts);
    e.tray = ts_tray_new(app, ID, "Tailspin", G_MENU_MODEL(menu), G_ACTION_GROUP(a.app),
                         G_ACTION_GROUP(a.win), &callbacks, &e);
    CHECK(ts_tray_get_state(e.tray) == TS_TRAY_UNKNOWN);
    CHECK(wait_until(shown, &e));
    CHECK(w.registrations == 1 && e.state_changes == 1);
    CHECK(w.service != NULL && g_str_has_prefix(w.service, "org.kde.StatusNotifierItem-"));
    if (w.service == NULL)
        goto done;
    for (size_t i = 0; i < G_N_ELEMENTS(signals); i++)
        subscriptions[i] = g_dbus_connection_signal_subscribe(
            w.connection, NULL, signals[i][1], signals[i][2], signals[i][0], NULL,
            G_DBUS_SIGNAL_FLAGS_NONE, on_signal, &e, NULL);

    check_properties(w.connection, w.service);
    check_status(&e, w.connection, w.service);
    check_menu(&e, &a, w.connection, w.service);
    check_activation(&e, w.connection, w.service);

    /* The tray goes, and comes back: the watcher says so. */
    w.host = FALSE;
    g_dbus_connection_emit_signal(w.connection, NULL, "/StatusNotifierWatcher",
                                  "org.kde.StatusNotifierWatcher",
                                  "StatusNotifierHostUnregistered", NULL, NULL);
    CHECK(wait_until(hidden, &e));
    w.host = TRUE;
    g_dbus_connection_emit_signal(w.connection, NULL, "/StatusNotifierWatcher",
                                  "org.kde.StatusNotifierWatcher", "StatusNotifierHostRegistered",
                                  NULL, NULL);
    CHECK(wait_until(shown, &e));

    /* The watcher goes, as when the desktop's panel restarts, and comes back:
     * the icon registers again. */
    CHECK(bus_name(w.connection, "ReleaseName", "org.kde.StatusNotifierWatcher"));
    CHECK(wait_until(hidden, &e));
    CHECK(bus_name(w.connection, "RequestName", "org.kde.StatusNotifierWatcher"));
    CHECK(wait_until(shown, &e));
    CHECK(w.registrations == 2);

    /* A second icon on the same connection can't have the same object path. */
    second.tray = ts_tray_new(app, ID, "Tailspin", G_MENU_MODEL(menu), G_ACTION_GROUP(a.app),
                              G_ACTION_GROUP(a.win), &callbacks, &second);
    CHECK(ts_tray_get_state(second.tray) == TS_TRAY_HIDDEN);
    ts_tray_free(second.tray);

    /* Without a watcher, no tray shows it. */
    CHECK(bus_name(w.connection, "ReleaseName", "org.kde.StatusNotifierWatcher"));
    lone.tray = ts_tray_new(other, ID, "Tailspin", G_MENU_MODEL(menu), G_ACTION_GROUP(a.app),
                            G_ACTION_GROUP(a.win), &callbacks, &lone);
    CHECK(wait_until(hidden, &lone));
    CHECK(lone.state_changes == 1);
    ts_tray_free(lone.tray);

    for (size_t i = 0; i < G_N_ELEMENTS(signals); i++)
        g_dbus_connection_signal_unsubscribe(w.connection, subscriptions[i]);
done:
    ts_tray_free(e.tray);
    g_free(e.token);
    g_object_unref(accounts);
    g_object_unref(menu);
    actions_clear(&a);
    if (w.registration != 0)
        g_dbus_connection_unregister_object(w.connection, w.registration);
    flush();
out:
    g_free(w.service);
    for (GDBusConnection **c = (GDBusConnection *[]){w.connection, app, other}, **end = c + 3;
         c < end; c++) {
        if (*c != NULL) {
            g_dbus_connection_close_sync(*c, NULL, NULL);
            g_object_unref(*c);
        }
    }
    flush();
    g_subprocess_force_exit(bus);
    g_subprocess_wait(bus, NULL, NULL);
    g_object_unref(bus);
    g_free(address);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0); /* keep stdout in step with stderr in logs */
    if (argc != 2) {
        fprintf(stderr, "usage: %s DBUS_CONFIG\n", argv[0]);
        return 2;
    }
    test_layout();
    test_icons();
    test_status();
    test_bus(argv[1]);
    return check_report("tray");
}
