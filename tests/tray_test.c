/*
 * The tray icon: its menu as dbusmenu shows it, its pixmaps, and the icon on
 * a bus of the test's own, as a tray would see it, with the test standing in
 * for the tray. Run as `tray_test tests/dbus.conf`.
 */
#include <gio/gio.h>
#include <stdlib.h>
#include <string.h>

#include "bus.h"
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
    int connects;     /* changes to "connected" */
    char *account;    /* the account last picked */
    gboolean refuse;  /* the actions leave their states as they were, as a change that fails */
    TsTray *tray;        /* whose activation token "present" takes, as the window does */
    char *present_token; /* the one it took last */
} Actions;

static void on_quit(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    (void)action;
    (void)parameter;
    ((Actions *)data)->quits++;
}

static void on_present(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    Actions *a = data;

    (void)action;
    (void)parameter;
    a->presents++;
    if (a->tray != NULL) {
        g_free(a->present_token);
        a->present_token = ts_tray_take_token(a->tray);
    }
}

static void on_connected_changed(GSimpleAction *action, GVariant *value, gpointer data)
{
    Actions *a = data;

    a->connects++;
    if (!a->refuse)
        g_simple_action_set_state(action, value);
}

static void on_account_changed(GSimpleAction *action, GVariant *value, gpointer data)
{
    Actions *a = data;

    g_free(a->account);
    a->account = g_variant_dup_string(value, NULL);
    if (!a->refuse)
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
    g_free(a->present_token);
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

/*
 * However long a menu lives, each item's ID stays its own, positive, and the
 * same while it's in the menu: past TS_DBUS_MENU_MAX_ID, new IDs start again
 * from 1, past those items have. An item whose target changes each time is a
 * new item each time, while three others stay.
 */
static void test_ids_wrap(void)
{
    Actions a;
    GMenu *menu = g_menu_new();
    TsDbusMenu *m;
    GVariant *layout;
    gint32 kept[3] = {-1, -1, -1}, last = 0;
    gboolean wrapped = FALSE, distinct = TRUE, stable = TRUE, positive = TRUE;

    actions_init(&a);
    g_menu_append(menu, "_Open Tailspin", "win.present");
    g_menu_append(menu, "_Connected", "win.connected");
    add_account(menu, "account", g_variant_new_string("n0"));
    g_menu_append(menu, "_Quit", "app.quit");
    m = ts_dbus_menu_new(G_MENU_MODEL(menu), G_ACTION_GROUP(a.app), G_ACTION_GROUP(a.win));
    for (int i = 0; i <= TS_DBUS_MENU_MAX_ID + 20; i++) {
        gint32 ids[4];
        char target[16];

        if (i > 0) {
            GMenuItem *item = g_menu_item_new("account", NULL);
            snprintf(target, sizeof target, "n%d", i);
            g_menu_item_set_action_and_target_value(item, "win.account",
                                                    g_variant_new_string(target));
            g_menu_remove(menu, 2);
            g_menu_insert_item(menu, 2, item);
            g_object_unref(item);
            flush();
        }
        layout = ts_dbus_menu_get_layout(m, NULL);
        CHECK(n_children(layout) == 4);
        for (gsize k = 0; k < 4; k++) {
            GVariant *it = child(layout, k);
            ids[k] = it != NULL ? item_id(it) : -1;
            if (it != NULL)
                g_variant_unref(it);
        }
        g_variant_unref(layout);
        for (gsize k = 0; k < 4; k++) {
            positive = positive && ids[k] > 0 && ids[k] <= TS_DBUS_MENU_MAX_ID;
            for (gsize j = k + 1; j < 4; j++)
                distinct = distinct && ids[k] != ids[j];
        }
        if (i == 0) {
            kept[0] = ids[0];
            kept[1] = ids[1];
            kept[2] = ids[3];
        }
        stable = stable && ids[0] == kept[0] && ids[1] == kept[1] && ids[3] == kept[2];
        wrapped = wrapped || ids[2] < last;
        last = ids[2];
        /* A click on the changing item picks what it shows now. */
        if (i == TS_DBUS_MENU_MAX_ID + 20) {
            CHECK(ts_dbus_menu_click(m, ids[2]));
            CHECK_STR(a.account, target);
        }
    }
    CHECK(wrapped);
    CHECK(distinct);
    CHECK(positive);
    CHECK(stable);
    ts_dbus_menu_free(m);
    g_object_unref(menu);
    actions_clear(&a);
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
                /* Near the disc's edge, below the swirl: the disc's own colour. */
                pixel(pixmap, 32, 60, argb);
                CHECK(argb[0] == 255 && near(argb[1], discs[icon][0]) &&
                      near(argb[2], discs[icon][1]) && near(argb[3], discs[icon][2]));
                /* The swirl's outer arm, straight below the centre: white, or,
                 * off, white seen through over the grey. */
                pixel(pixmap, 32, 48, argb);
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
    /* The state alone is the same, but for the tailnet and the exit node once connected. */
    if (!g_str_has_prefix(want, "Connected "))
        CHECK_STR(ts_tray_state_text(snapshot), want);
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
    CHECK_STR(ts_tray_state_text(&s), "Connected");
    /* The IPv4 address, though listed second; underscores doubled, as for a mnemonic. */
    check_device(&s, "100.64.0.1", "This _Device: laptop__1 (100.64.0.1)");
    s.prefs.exit_node_id = "nExit2";
    check_status_text(&s, TS_TRAY_ICON_EXIT_NODE, "Connected to example.com through an exit node");
    peers[1].exit_node = true;
    check_status_text(&s, TS_TRAY_ICON_EXIT_NODE, "Connected to example.com through exit_box");
    /* The device in use, listed second with the stable ID of one listed first, goes by the first's
     * name, as the rest of Tailspin shows it. */
    peers[0].id = peers[1].id = "nExit2";
    check_status_text(&s, TS_TRAY_ICON_EXIT_NODE, "Connected to example.com through nas");
    peers[0].id = peers[1].id = NULL;
    s.status.tailnet = "";
    check_status_text(&s, TS_TRAY_ICON_EXIT_NODE, "Connected through exit_box");
    CHECK_STR(ts_tray_state_text(&s), "Connected");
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

/* Whether a name on the bus has an owner. */
static gboolean has_owner(GDBusConnection *connection, const char *name)
{
    GVariant *reply = call(connection, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                           "NameHasOwner", g_variant_new("(s)", name), "(b)", NULL);
    gboolean owned = TRUE;

    if (reply != NULL) {
        g_variant_get(reply, "(b)", &owned);
        g_variant_unref(reply);
    }
    return owned;
}

/* The unique name of the connection owning a name on the bus, or NULL. */
static char *name_owner(GDBusConnection *connection, const char *name)
{
    GVariant *reply = call(connection, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                           "GetNameOwner", g_variant_new("(s)", name), "(s)", NULL);
    char *owner = NULL;

    if (reply != NULL) {
        g_variant_get(reply, "(s)", &owner);
        g_variant_unref(reply);
    }
    return owner;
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
    int new_icons, new_tooltips, items_updates;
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
    else if (strcmp(signal, "ItemsPropertiesUpdated") == 0)
        e->items_updates++;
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

static gboolean items_updated(gpointer data)
{
    return ((Events *)data)->items_updates == 1;
}

static gboolean activated_once(gpointer data)
{
    return ((Events *)data)->activations == 1;
}

static gboolean activated_twice(gpointer data)
{
    return ((Events *)data)->activations == 2;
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

    /* Picking an item: the tray sends Event "clicked", and is told of the
     * checkbox's new state; see check_trays for how trays read it. */
    reply = call(desktop, service, "/MenuBar", "com.canonical.dbusmenu", "Event",
                 g_variant_new("(isvu)", ids.connected, "clicked", g_variant_new_int32(0), 0u),
                 "()", NULL);
    CHECK(reply != NULL);
    if (reply != NULL)
        g_variant_unref(reply);
    CHECK(a->connects == 1);
    CHECK(wait_until(items_updated, e));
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
    /* A group call names the items that don't exist, and fails if none does. */
    reply = call(desktop, service, "/MenuBar", "com.canonical.dbusmenu", "EventGroup",
                 g_variant_new_parsed("([(9999, 'clicked', <0>, @u 0)],)"), "(ai)", &error);
    CHECK(reply == NULL && g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS));
    g_clear_error(&error);
    reply = call(desktop, service, "/MenuBar", "com.canonical.dbusmenu", "AboutToShowGroup",
                 g_variant_new_parsed("([0, 9999],)"), "(aiai)", NULL);
    CHECK(reply != NULL);
    if (reply != NULL) {
        GVariant *errors = g_variant_get_child_value(reply, 1);

        CHECK(g_variant_n_children(errors) == 1);
        g_variant_unref(errors);
        g_variant_unref(reply);
    }
    reply = call(desktop, service, "/MenuBar", "com.canonical.dbusmenu", "AboutToShowGroup",
                 g_variant_new_parsed("([9999],)"), "(aiai)", &error);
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
    /* Only items' properties changed, not the menu's items: AboutToShow says so. */
    reply = call(desktop, service, "/MenuBar", "com.canonical.dbusmenu", "AboutToShow",
                 g_variant_new("(i)", 0), "(b)", NULL);
    CHECK(reply != NULL);
    if (reply != NULL) {
        gboolean update = TRUE;

        g_variant_get(reply, "(b)", &update);
        CHECK(!update);
        g_variant_unref(reply);
    }
}

static void give_token(GDBusConnection *desktop, const char *service, const char *token)
{
    GVariant *reply = call(desktop, service, "/StatusNotifierItem", "org.kde.StatusNotifierItem",
                           "ProvideXdgActivationToken", g_variant_new("(s)", token), "()", NULL);

    CHECK(reply != NULL);
    if (reply != NULL)
        g_variant_unref(reply);
}

static void check_activation(Events *e, Actions *a, GDBusConnection *desktop,
                             const char *service)
{
    GVariant *layout, *reply;
    Ids ids;

    /* A tray that gives an activation token gives it first. */
    give_token(desktop, service, "token-1");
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
    /* A token given before a click in the menu waits there, for one window. */
    give_token(desktop, service, "token-2");
    {
        char *token = ts_tray_take_token(e->tray);

        CHECK_STR(token, "token-2");
        g_free(token);
        CHECK(ts_tray_take_token(e->tray) == NULL);
    }
    /* An empty token, as KDE's tray gives on X11, is none. */
    give_token(desktop, service, "");
    CHECK(ts_tray_take_token(e->tray) == NULL);

    /* A token waits a few seconds for its click, and then no longer. */
    give_token(desktop, service, "token-3");
    g_usleep((TS_TRAY_TOKEN_MS + 100) * 1000);
    CHECK(ts_tray_take_token(e->tray) == NULL);
    /* KDE's tray gives it as it opens the menu, and the user may read the menu
     * longer: a click in the menu starts the wait again, so Open Tailspin,
     * picked then, raises the window with it. */
    layout = get_layout(desktop, service, NULL);
    CHECK(layout != NULL);
    if (layout == NULL)
        return;
    check_layout(layout, FALSE, "c3d4", &ids); /* as check_menu left it */
    g_variant_unref(layout);
    give_token(desktop, service, "token-4");
    g_usleep((TS_TRAY_TOKEN_MS + 100) * 1000);
    reply = call(desktop, service, "/MenuBar", "com.canonical.dbusmenu", "Event",
                 g_variant_new("(isvu)", ids.open, "clicked", g_variant_new_int32(0), 0u), "()",
                 NULL);
    CHECK(reply != NULL);
    if (reply != NULL)
        g_variant_unref(reply);
    CHECK(a->presents == 1);
    CHECK_STR(a->present_token, "token-4");
    CHECK(ts_tray_take_token(e->tray) == NULL);
}

/* ---- How trays read the menu ---- */

/* An item as a tray keeps it. */
typedef struct {
    GHashTable *props; /* name -> GVariant */
    GArray *children;  /* its items' IDs, or NULL before they're read */
} Cached;

/*
 * The menu as a tray keeps it. GNOME's AppIndicator extension reads the whole
 * tree's structure on LayoutUpdated, the properties of items new to it with
 * GetGroupProperties, and changes to the others' from ItemsPropertiesUpdated
 * alone. KDE's reads one level, the one LayoutUpdated names, setting only the
 * properties it's sent, and a submenu again as it opens if AboutToShow says so.
 */
typedef struct {
    const char *name;
    gboolean kde;
    GDBusConnection *connection;
    const char *service;
    GHashTable *items; /* ID -> Cached */
    GQueue signals;    /* (s@*): the signals it hasn't handled yet */
    guint subscription;
} Tray;

static void cached_free(gpointer data)
{
    Cached *c = data;

    g_hash_table_unref(c->props);
    if (c->children != NULL)
        g_array_unref(c->children);
    g_free(c);
}

static Cached *cached(Tray *t, gint32 id)
{
    Cached *c = g_hash_table_lookup(t->items, GINT_TO_POINTER(id));

    if (c == NULL) {
        c = g_new0(Cached, 1);
        c->props =
            g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_variant_unref);
        g_hash_table_insert(t->items, GINT_TO_POINTER(id), c);
    }
    return c;
}

/* Sets the properties it's sent, a{sv}, leaving the others as they were. */
static void set_props(Cached *c, GVariant *props)
{
    GVariantIter iter;
    const char *name;
    GVariant *value;

    g_variant_iter_init(&iter, props);
    while (g_variant_iter_next(&iter, "{&sv}", &name, &value))
        g_hash_table_replace(c->props, g_strdup(name), value);
}

static void gnome_walk(Tray *t, GVariant *layout, GHashTable *seen, GArray *fresh)
{
    gint32 id = item_id(layout);
    GVariant *props = g_variant_get_child_value(layout, 1);
    gsize n = n_children(layout);
    Cached *c;

    if (!g_hash_table_contains(t->items, GINT_TO_POINTER(id)))
        g_array_append_val(fresh, id);
    c = cached(t, id);
    set_props(c, props);
    g_variant_unref(props);
    g_hash_table_add(seen, GINT_TO_POINTER(id));
    if (c->children != NULL)
        g_array_unref(c->children);
    c->children = g_array_new(FALSE, FALSE, sizeof(gint32));
    for (gsize i = 0; i < n; i++) {
        GVariant *item = child(layout, i);
        gint32 child_id = item_id(item);

        g_array_append_val(c->children, child_id);
        gnome_walk(t, item, seen, fresh);
        g_variant_unref(item);
    }
}

/* GNOME's: the tree's structure, then the properties of the items new to it. */
static void gnome_read(Tray *t)
{
    static const char *const structure[] = {"type", "children-display", NULL};
    static const char *const all[] = {NULL};
    GVariant *reply = call(t->connection, t->service, "/MenuBar", "com.canonical.dbusmenu",
                           "GetLayout", g_variant_new("(ii^as)", 0, -1, structure),
                           "(u(ia{sv}av))", NULL);
    GHashTable *seen = g_hash_table_new(NULL, NULL);
    GArray *fresh = g_array_new(FALSE, FALSE, sizeof(gint32));
    GHashTableIter iter;
    gpointer key;

    CHECK(reply != NULL);
    if (reply != NULL) {
        GVariant *layout = g_variant_get_child_value(reply, 1);

        gnome_walk(t, layout, seen, fresh);
        g_variant_unref(layout);
        g_variant_unref(reply);
        g_hash_table_iter_init(&iter, t->items);
        while (g_hash_table_iter_next(&iter, &key, NULL)) {
            if (!g_hash_table_contains(seen, key))
                g_hash_table_iter_remove(&iter);
        }
    }
    if (fresh->len > 0) {
        GVariant *ids = g_variant_new_fixed_array(G_VARIANT_TYPE_INT32, fresh->data, fresh->len,
                                                  sizeof(gint32));
        GVariant *props;
        GVariantIter *items;
        gint32 id;

        reply = call(t->connection, t->service, "/MenuBar", "com.canonical.dbusmenu",
                     "GetGroupProperties", g_variant_new("(@ai^as)", ids, all), "(a(ia{sv}))",
                     NULL);
        CHECK(reply != NULL);
        if (reply != NULL) {
            g_variant_get(reply, "(a(ia{sv}))", &items);
            while (g_variant_iter_next(items, "(i@a{sv})", &id, &props)) {
                set_props(cached(t, id), props);
                g_variant_unref(props);
            }
            g_variant_iter_free(items);
            g_variant_unref(reply);
        }
    }
    g_array_free(fresh, TRUE);
    g_hash_table_unref(seen);
}

/* KDE's: one level, an item and its items, setting only the properties it's sent. */
static void kde_read(Tray *t, gint32 parent)
{
    static const char *const all[] = {NULL};
    GVariant *reply = call(t->connection, t->service, "/MenuBar", "com.canonical.dbusmenu",
                           "GetLayout", g_variant_new("(ii^as)", parent, 1, all),
                           "(u(ia{sv}av))", NULL);
    GVariant *layout, *props;
    Cached *c;
    gsize n;

    CHECK(reply != NULL);
    if (reply == NULL)
        return;
    layout = g_variant_get_child_value(reply, 1);
    props = g_variant_get_child_value(layout, 1);
    c = cached(t, parent);
    set_props(c, props);
    g_variant_unref(props);
    if (c->children != NULL)
        g_array_unref(c->children);
    c->children = g_array_new(FALSE, FALSE, sizeof(gint32));
    n = n_children(layout);
    for (gsize i = 0; i < n; i++) {
        GVariant *item = child(layout, i);
        GVariant *item_props = g_variant_get_child_value(item, 1);
        gint32 id = item_id(item);

        g_array_append_val(c->children, id);
        set_props(cached(t, id), item_props);
        g_variant_unref(item_props);
        g_variant_unref(item);
    }
    g_variant_unref(layout);
    g_variant_unref(reply);
}

/* Whether AboutToShow says the item's items changed since it last asked. */
static gboolean about_to_show(Tray *t, gint32 id)
{
    GVariant *reply = call(t->connection, t->service, "/MenuBar", "com.canonical.dbusmenu",
                           "AboutToShow", g_variant_new("(i)", id), "(b)", NULL);
    gboolean update = FALSE;

    CHECK(reply != NULL);
    if (reply != NULL) {
        g_variant_get(reply, "(b)", &update);
        g_variant_unref(reply);
    }
    return update;
}

/* Clicks an item as KDE's tray does: Qt toggles a checkbox, or picks a radio
 * item and unpicks the others in its menu, itself, as it sends the click. */
static void kde_click(Tray *t, gint32 parent, gint32 id)
{
    Cached *menu = cached(t, parent), *item = cached(t, id);
    GVariant *toggle = g_hash_table_lookup(item->props, "toggle-type");
    GVariant *state = g_hash_table_lookup(item->props, "toggle-state");
    const char *type = toggle != NULL ? g_variant_get_string(toggle, NULL) : "";
    GVariant *reply;

    if (strcmp(type, "checkmark") == 0) {
        gint32 on = state != NULL && g_variant_get_int32(state) == 1 ? 0 : 1;

        g_hash_table_replace(item->props, g_strdup("toggle-state"),
                             g_variant_ref_sink(g_variant_new_int32(on)));
    }
    for (guint i = 0; strcmp(type, "radio") == 0 && menu->children != NULL &&
                      i < menu->children->len;
         i++) {
        gint32 sibling = g_array_index(menu->children, gint32, i);
        Cached *c = cached(t, sibling);
        GVariant *sibling_type = g_hash_table_lookup(c->props, "toggle-type");

        if (sibling_type != NULL && strcmp(g_variant_get_string(sibling_type, NULL), "radio") == 0)
            g_hash_table_replace(c->props, g_strdup("toggle-state"),
                                 g_variant_ref_sink(g_variant_new_int32(sibling == id)));
    }
    reply = call(t->connection, t->service, "/MenuBar", "com.canonical.dbusmenu", "Event",
                 g_variant_new("(isvu)", id, "clicked", g_variant_new_int32(0), 0u), "()", NULL);
    CHECK(reply != NULL);
    if (reply != NULL)
        g_variant_unref(reply);
}

/* Opens a submenu as KDE's tray does: reads it again if it's told to, or hasn't yet. */
static void kde_open(Tray *t, gint32 id)
{
    Cached *c = cached(t, id);

    if (about_to_show(t, id) || c->children == NULL || c->children->len == 0)
        kde_read(t, id);
}

/* Opens a submenu as GNOME's tray does: told its items changed, it reads the
 * whole menu again, and puts a new, closed submenu in place of the one
 * opening. Whether the submenu stays open. */
static gboolean gnome_open(Tray *t, gint32 id)
{
    if (!about_to_show(t, id))
        return TRUE;
    gnome_read(t);
    return FALSE;
}

static void on_tray_signal(GDBusConnection *connection, const char *sender, const char *path,
                           const char *interface, const char *signal, GVariant *parameters,
                           gpointer data)
{
    Tray *t = data;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    g_queue_push_tail(&t->signals, g_variant_ref_sink(g_variant_new("(s@*)", signal, parameters)));
}

/* Handles the signals the tray was sent, as it would. */
static void tray_sync(Tray *t)
{
    GVariant *signal;

    while ((signal = g_queue_pop_head(&t->signals)) != NULL) {
        GVariant *params = g_variant_get_child_value(signal, 1);
        const char *name;

        g_variant_get_child(signal, 0, "&s", &name);
        if (strcmp(name, "ItemsPropertiesUpdated") == 0) {
            GVariantIter *updated, *removed;
            GVariant *props;
            const char **names;
            gint32 id;

            g_variant_get(params, "(a(ia{sv})a(ias))", &updated, &removed);
            while (g_variant_iter_next(updated, "(i@a{sv})", &id, &props)) {
                Cached *c = g_hash_table_lookup(t->items, GINT_TO_POINTER(id));

                if (c != NULL)
                    set_props(c, props);
                g_variant_unref(props);
            }
            while (g_variant_iter_next(removed, "(i^a&s)", &id, &names)) {
                Cached *c = g_hash_table_lookup(t->items, GINT_TO_POINTER(id));

                for (const char **n = names; c != NULL && *n != NULL; n++)
                    g_hash_table_remove(c->props, *n);
                g_free(names);
            }
            g_variant_iter_free(updated);
            g_variant_iter_free(removed);
        } else if (strcmp(name, "LayoutUpdated") == 0) {
            guint32 revision;
            gint32 parent;

            g_variant_get(params, "(ui)", &revision, &parent);
            if (t->kde)
                kde_read(t, parent);
            else
                gnome_read(t);
        }
        g_variant_unref(params);
        g_variant_unref(signal);
    }
}

static gboolean tray_signalled(gpointer data)
{
    return !g_queue_is_empty(&((Tray *)data)->signals);
}

/* Waits for the trays to be told of a change, then lets them read it. A call
 * answered comes after whatever the icon sent before it, so the rest of what
 * the change sent is in by then. */
static void trays_sync(Tray *gnome, Tray *kde)
{
    GVariant *reply;

    CHECK(wait_until(tray_signalled, gnome));
    reply = call(gnome->connection, gnome->service, "/MenuBar", "org.freedesktop.DBus.Properties",
                 "Get", g_variant_new("(ss)", "com.canonical.dbusmenu", "Version"), "(v)", NULL);
    if (reply != NULL)
        g_variant_unref(reply);
    tray_sync(gnome);
    tray_sync(kde);
}

/* Checks what a tray shows of an item: its label, unless NULL, whether it
 * can be picked, and its checkbox's or radio button's state, -1 for none. */
static void check_shows(Tray *t, gint32 id, const char *label, gboolean enabled, gint32 state)
{
    Cached *c = g_hash_table_lookup(t->items, GINT_TO_POINTER(id));
    GVariant *value;
    gboolean ok;

    CHECK(c != NULL);
    if (c == NULL)
        return;
    value = g_hash_table_lookup(c->props, "label");
    ok = label == NULL || (value != NULL && strcmp(g_variant_get_string(value, NULL), label) == 0);
    value = g_hash_table_lookup(c->props, "enabled");
    ok = ok && (value == NULL || g_variant_get_boolean(value)) == enabled;
    value = g_hash_table_lookup(c->props, "toggle-state");
    ok = ok && (value == NULL ? -1 : g_variant_get_int32(value)) == state;
    CHECK(ok);
    if (!ok)
        fprintf(stderr, "  %s's tray shows item %d otherwise\n", t->name, (int)id);
}

/* Checks the items a tray shows in an item, by ID; 0 for one it doesn't know. */
static void check_children(Tray *t, gint32 id, const gint32 *want, guint n)
{
    Cached *c = g_hash_table_lookup(t->items, GINT_TO_POINTER(id));
    gboolean ok = c != NULL && c->children != NULL && c->children->len == n;

    for (guint i = 0; ok && i < n; i++)
        ok = want[i] == 0 || g_array_index(c->children, gint32, i) == want[i];
    CHECK(ok);
    if (!ok)
        fprintf(stderr, "  %s's tray shows other items in item %d\n", t->name, (int)id);
}

static void tray_init(Tray *t, const char *name, gboolean kde, GDBusConnection *connection,
                      const char *service)
{
    t->name = name;
    t->kde = kde;
    t->connection = connection;
    t->service = service;
    t->items = g_hash_table_new_full(NULL, NULL, NULL, cached_free);
    g_queue_init(&t->signals);
    t->subscription = g_dbus_connection_signal_subscribe(
        connection, NULL, "com.canonical.dbusmenu", NULL, "/MenuBar", NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, on_tray_signal, t, NULL);
}

static void tray_clear(Tray *t)
{
    g_dbus_connection_signal_unsubscribe(t->connection, t->subscription);
    g_queue_clear_full(&t->signals, (GDestroyNotify)g_variant_unref);
    g_hash_table_unref(t->items);
}

/*
 * The menu's changes, as GNOME's and KDE's trays see them: a checkbox the
 * user clicks, an item that couldn't be picked and then can, and back, and
 * the Accounts submenu's items going and coming back.
 */
static void check_trays(Actions *a, GMenu *accounts, GDBusConnection *desktop,
                        const char *service)
{
    GSimpleAction *exit_node =
        G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(a->win), "use-exit-node"));
    Tray gnome, kde;
    GVariant *layout, *reply;
    gint32 a1b2 = -1; /* the account's item, after it came back */
    Ids ids;

    layout = get_layout(desktop, service, NULL);
    CHECK(layout != NULL);
    if (layout == NULL)
        return;
    check_layout(layout, FALSE, "c3d4", &ids); /* as check_menu left it */
    g_variant_unref(layout);
    tray_init(&gnome, "GNOME", FALSE, desktop, service);
    tray_init(&kde, "KDE", TRUE, desktop, service);
    gnome_read(&gnome);
    kde_read(&kde, 0);
    kde_open(&kde, ids.accounts);
    for (Tray *t = &gnome; t != NULL; t = t == &gnome ? &kde : NULL) {
        gint32 want[] = {ids.a1b2, ids.c3d4, ids.wrong};

        check_shows(t, ids.connected, "_Connected", TRUE, 0);
        check_shows(t, ids.exit_node, "Use _Exit Node", FALSE, 0);
        check_shows(t, ids.c3d4, NULL, TRUE, 1);
        check_children(t, ids.accounts, want, G_N_ELEMENTS(want));
    }

    /* A checkbox clicked, and a radio item picked. */
    reply = call(desktop, service, "/MenuBar", "com.canonical.dbusmenu", "EventGroup",
                 g_variant_new_parsed("([(%i, 'clicked', <0>, @u 0), (%i, 'clicked', <0>, 0)],)",
                                      ids.connected, ids.a1b2),
                 "(ai)", NULL);
    if (reply != NULL)
        g_variant_unref(reply);
    trays_sync(&gnome, &kde);
    for (Tray *t = &gnome; t != NULL; t = t == &gnome ? &kde : NULL) {
        check_shows(t, ids.connected, "_Connected", TRUE, 1);
        check_shows(t, ids.a1b2, NULL, TRUE, 1);
        check_shows(t, ids.c3d4, NULL, TRUE, 0);
    }

    /* An item that couldn't be picked can be, and then not again. */
    g_simple_action_set_enabled(exit_node, TRUE);
    trays_sync(&gnome, &kde);
    check_shows(&gnome, ids.exit_node, "Use _Exit Node", TRUE, 0);
    check_shows(&kde, ids.exit_node, "Use _Exit Node", TRUE, 0);
    g_simple_action_set_enabled(exit_node, FALSE);
    trays_sync(&gnome, &kde);
    check_shows(&gnome, ids.exit_node, "Use _Exit Node", FALSE, 0);
    check_shows(&kde, ids.exit_node, "Use _Exit Node", FALSE, 0);

    /* An account goes from the submenu, and comes back, as a new item. Each
     * tray reads the submenu again from the LayoutUpdated that names it,
     * GNOME's with the whole menu; then AboutToShow doesn't say it changed, as
     * GNOME's would read the menu again as the submenu opens, and close it. */
    g_menu_remove(accounts, 0);
    trays_sync(&gnome, &kde);
    for (Tray *t = &gnome; t != NULL; t = t == &gnome ? &kde : NULL) {
        gint32 want[] = {ids.c3d4, ids.wrong};

        check_children(t, ids.accounts, want, G_N_ELEMENTS(want));
    }
    CHECK(gnome_open(&gnome, ids.accounts));
    /* KDE's tray may open the submenu before it reads the LayoutUpdated, as it
     * skips the one after a read AboutToShow asked for: AboutToShow says the
     * submenu changed, once, and it reads it then. Reading the menu one level
     * deep before, as KDE's tray does, tells it nothing of the submenu. */
    add_account(accounts, "alex@example.com", g_variant_new_string("a1b2"));
    kde_read(&kde, 0);
    kde_open(&kde, ids.accounts);
    {
        gint32 want[] = {ids.c3d4, ids.wrong, 0};

        check_children(&kde, ids.accounts, want, G_N_ELEMENTS(want));
    }
    CHECK(!about_to_show(&kde, ids.accounts));
    trays_sync(&gnome, &kde);
    for (Tray *t = &gnome; t != NULL; t = t == &gnome ? &kde : NULL) {
        gint32 want[] = {ids.c3d4, ids.wrong, 0};
        Cached *c = cached(t, ids.accounts);

        check_children(t, ids.accounts, want, G_N_ELEMENTS(want));
        if (c->children != NULL && c->children->len == 3) {
            gint32 id = g_array_index(c->children, gint32, 2);

            CHECK(id != ids.a1b2);
            check_shows(t, id, "alex@example.com", TRUE, 1);
            a1b2 = id;
        }
    }

    /* Changes that don't happen, as when tailscaled refuses them: KDE's tray
     * toggled the item itself as it was clicked, and is told it isn't so. */
    a->refuse = TRUE;
    kde_click(&kde, 0, ids.connected);
    trays_sync(&gnome, &kde);
    check_shows(&kde, ids.connected, "_Connected", TRUE, 1);
    kde_click(&kde, ids.accounts, ids.c3d4);
    trays_sync(&gnome, &kde);
    CHECK_STR(a->account, "c3d4");
    check_shows(&kde, ids.c3d4, NULL, TRUE, 0);
    check_shows(&kde, a1b2, NULL, TRUE, 1);
    check_shows(&gnome, ids.c3d4, NULL, TRUE, 0);
    a->refuse = FALSE;
    tray_clear(&gnome);
    tray_clear(&kde);
}

/* An object's references (GObject's own count, which GLib has no getter for), and the most it
 * may have. */
typedef struct {
    GObject *object;
    gint most;
} Refs;

static gboolean refs_at_most(gpointer data)
{
    const Refs *r = data;

    return g_atomic_int_get(&r->object->ref_count) <= r->most;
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
        {"/MenuBar", "com.canonical.dbusmenu", "ItemsPropertiesUpdated"},
    };

    bus = test_bus_start("tray", config, &address, &missing);
    if (bus == NULL && missing && getenv("TAILSPIN_REQUIRE_DBUS") == NULL) {
        printf("tray: skipped the tests on a bus: dbus-daemon isn't installed\n");
        return;
    }
    CHECK(bus != NULL);
    if (bus == NULL)
        return;
    w.connection = test_bus_connect("tray", address);
    app = test_bus_connect("tray", address);
    other = test_bus_connect("tray", address);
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
                         G_ACTION_GROUP(a.win), TRUE, &callbacks, &e);
    a.tray = e.tray;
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
    check_activation(&e, &a, w.connection, w.service);
    check_trays(&a, accounts, w.connection, w.service);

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

    /* The icon freed and made again on the same connection: it registers again, under a name of its
     * own, and the old name goes. */
    {
        char *before = g_strdup(w.service);

        ts_tray_free(e.tray);
        e.tray = ts_tray_new(app, ID, "Tailspin", G_MENU_MODEL(menu), G_ACTION_GROUP(a.app),
                             G_ACTION_GROUP(a.win), TRUE, &callbacks, &e);
        a.tray = e.tray;
        CHECK(wait_until(shown, &e));
        CHECK(w.registrations == 3 && w.service != NULL && g_strcmp0(w.service, before) != 0);
        /* The old name went with the old icon, as a tray follows it. */
        CHECK(before != NULL && !has_owner(w.connection, before));
        g_free(before);
    }

    /* An icon on a connection of its own, as the window makes it: freed, its connection goes too, and
     * with it the connection's unique name, which some trays follow an icon by; the next icon comes
     * from another connection. Then one on the shared connection again, for the tests after. */
    {
        char *first = NULL, *second_owner = NULL;
        GError *error = NULL;
        int tries = 0;

        ts_tray_free(e.tray);
        e.tray = ts_tray_new_for_address(address, ID, "Tailspin", G_MENU_MODEL(menu), G_ACTION_GROUP(a.app),
                                         G_ACTION_GROUP(a.win), TRUE, &callbacks, &e, &error);
        a.tray = e.tray;
        CHECK(e.tray != NULL && error == NULL);
        g_clear_error(&error);
        if (e.tray != NULL && wait_until(shown, &e))
            first = name_owner(w.connection, w.service);
        CHECK(first != NULL && g_strcmp0(first, g_dbus_connection_get_unique_name(app)) != 0);
        ts_tray_free(e.tray);
        e.tray = ts_tray_new_for_address(address, ID, "Tailspin", G_MENU_MODEL(menu), G_ACTION_GROUP(a.app),
                                         G_ACTION_GROUP(a.win), TRUE, &callbacks, &e, NULL);
        a.tray = e.tray;
        if (e.tray != NULL && wait_until(shown, &e))
            second_owner = name_owner(w.connection, w.service);
        CHECK(second_owner != NULL && g_strcmp0(second_owner, first) != 0);
        while (first != NULL && has_owner(w.connection, first) && ++tries < 100)
            g_usleep(20000); /* the connection closes on GDBus's own thread */
        CHECK(first != NULL && !has_owner(w.connection, first));
        g_free(first);
        g_free(second_owner);
        ts_tray_free(e.tray);
        e.tray = ts_tray_new(app, ID, "Tailspin", G_MENU_MODEL(menu), G_ACTION_GROUP(a.app),
                             G_ACTION_GROUP(a.win), TRUE, &callbacks, &e);
        a.tray = e.tray;
        CHECK(wait_until(shown, &e));
    }

    /* In a Flatpak, whose sandbox lets it own no name but its application's: an icon on a
     * connection of its own registers by the connection's unique name, which the tray then
     * reaches it by, and owns no other. Then one on the shared connection again. */
    {
        GError *error = NULL;
        char **names = NULL;
        GVariant *reply;

        ts_tray_free(e.tray);
        e.tray = ts_tray_new_for_address(address, ID, "Tailspin", G_MENU_MODEL(menu),
                                         G_ACTION_GROUP(a.app), G_ACTION_GROUP(a.win), FALSE,
                                         &callbacks, &e, &error);
        a.tray = e.tray;
        CHECK(e.tray != NULL && error == NULL);
        g_clear_error(&error);
        CHECK(e.tray != NULL && wait_until(shown, &e));
        CHECK(w.service != NULL && w.service[0] == ':' &&
              g_strcmp0(w.service, g_dbus_connection_get_unique_name(app)) != 0);
        if (w.service != NULL)
            check_properties(w.connection, w.service);
        reply = call(w.connection, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                     "org.freedesktop.DBus", "ListNames", NULL, "(as)", NULL);
        CHECK(reply != NULL);
        if (reply != NULL) {
            g_variant_get(reply, "(^as)", &names);
            for (char **n = names; *n != NULL; n++) {
                char *owner = g_str_has_prefix(*n, "org.kde.StatusNotifierItem-")
                                  ? name_owner(w.connection, *n)
                                  : NULL;

                CHECK(owner == NULL || g_strcmp0(owner, w.service) != 0);
                g_free(owner);
            }
            g_strfreev(names);
            g_variant_unref(reply);
        }
        ts_tray_free(e.tray);
        e.tray = ts_tray_new(app, ID, "Tailspin", G_MENU_MODEL(menu), G_ACTION_GROUP(a.app),
                             G_ACTION_GROUP(a.win), TRUE, &callbacks, &e);
        a.tray = e.tray;
        CHECK(wait_until(shown, &e));
        CHECK(w.service != NULL && g_str_has_prefix(w.service, "org.kde.StatusNotifierItem-"));
    }

    /* A second icon on the same connection can't have the same object path. */
    second.tray = ts_tray_new(app, ID, "Tailspin", G_MENU_MODEL(menu), G_ACTION_GROUP(a.app),
                              G_ACTION_GROUP(a.win), TRUE, &callbacks, &second);
    CHECK(ts_tray_get_state(second.tray) == TS_TRAY_HIDDEN);
    ts_tray_free(second.tray);

    /* A menu exports once: a second export fails, saying why, on the same connection or
     * another, and it stays where it was, as it was. */
    {
        static const char *const all[] = {NULL};
        TsDbusMenu *twice = ts_dbus_menu_new(G_MENU_MODEL(menu), G_ACTION_GROUP(a.app),
                                             G_ACTION_GROUP(a.win));
        TsDbusMenu *blocked = ts_dbus_menu_new(G_MENU_MODEL(menu), G_ACTION_GROUP(a.app),
                                               G_ACTION_GROUP(a.win));
        const char *name = g_dbus_connection_get_unique_name(other);
        GError *error = NULL;
        GVariant *reply;
        Refs refs = {G_OBJECT(other), 0}, app_refs = {G_OBJECT(app), 0};

        /* Once both menus are freed, neither connection has more references than now: no
         * export, refused or not, kept one, which LeakSanitizer can't see on a connection still
         * in use. GLib's own thread may hold one a moment, so the count is waited for, and may
         * be less. */
        flush();
        refs.most = g_atomic_int_get(&G_OBJECT(other)->ref_count);
        app_refs.most = g_atomic_int_get(&G_OBJECT(app)->ref_count);
        CHECK(ts_dbus_menu_export(twice, other, "/Twice", &error) && error == NULL);
        /* GLib would refuse this one itself; the menu's own registration stays, as below. */
        CHECK(!ts_dbus_menu_export(twice, other, "/Twice", NULL));
        CHECK(!ts_dbus_menu_export(twice, other, "/Elsewhere", &error));
        CHECK(g_error_matches(error, G_IO_ERROR, G_IO_ERROR_EXISTS));
        CHECK(error != NULL && strstr(error->message, "/Twice") != NULL &&
              strstr(error->message, "/Elsewhere") == NULL); /* where it is */
        g_clear_error(&error);
        /* Last, on another connection: the menu keeps its own, which it leaves /Twice on below. */
        CHECK(!ts_dbus_menu_export(twice, app, "/Elsewhere", &error));
        CHECK(g_error_matches(error, G_IO_ERROR, G_IO_ERROR_EXISTS));
        CHECK(error != NULL && strstr(error->message, "/Twice") != NULL &&
              strstr(error->message, "/Elsewhere") == NULL);
        g_clear_error(&error);
        /* It answers at /Twice, and nothing does at /Elsewhere. */
        reply = call(w.connection, name, "/Twice", "com.canonical.dbusmenu", "GetLayout",
                     g_variant_new("(ii^as)", 0, -1, all), "(u(ia{sv}av))", NULL);
        CHECK(reply != NULL);
        if (reply != NULL)
            g_variant_unref(reply);
        reply = call(w.connection, name, "/Elsewhere", "com.canonical.dbusmenu", "GetLayout",
                     g_variant_new("(ii^as)", 0, -1, all), "(u(ia{sv}av))", &error);
        CHECK(reply == NULL && error != NULL);
        g_clear_error(&error);
        /* A menu GLib doesn't export, as another holds the path, isn't exported: it exports
         * elsewhere after, and leaves there as it's freed. */
        CHECK(!ts_dbus_menu_export(blocked, other, "/Twice", &error));
        CHECK(g_error_matches(error, G_IO_ERROR, G_IO_ERROR_EXISTS));
        g_clear_error(&error);
        CHECK(ts_dbus_menu_export(blocked, other, "/Third", &error) && error == NULL);
        ts_dbus_menu_free(blocked);
        reply = call(w.connection, name, "/Third", "com.canonical.dbusmenu", "GetLayout",
                     g_variant_new("(ii^as)", 0, -1, all), "(u(ia{sv}av))", &error);
        CHECK(reply == NULL && error != NULL);
        g_clear_error(&error);
        ts_dbus_menu_free(twice);
        CHECK(wait_until(refs_at_most, &refs) && wait_until(refs_at_most, &app_refs));
        /* Freed, it left /Twice, which it could only do with its registration and connection
         * kept. */
        reply = call(w.connection, name, "/Twice", "com.canonical.dbusmenu", "GetLayout",
                     g_variant_new("(ii^as)", 0, -1, all), "(u(ia{sv}av))", &error);
        CHECK(reply == NULL && error != NULL);
        g_clear_error(&error);
    }

    /* Without a watcher, no tray shows it. */
    CHECK(bus_name(w.connection, "ReleaseName", "org.kde.StatusNotifierWatcher"));
    lone.tray = ts_tray_new(other, ID, "Tailspin", G_MENU_MODEL(menu), G_ACTION_GROUP(a.app),
                            G_ACTION_GROUP(a.win), TRUE, &callbacks, &lone);
    CHECK(wait_until(hidden, &lone));
    CHECK(lone.state_changes == 1);
    ts_tray_free(lone.tray);

    for (size_t i = 0; i < G_N_ELEMENTS(signals); i++)
        g_dbus_connection_signal_unsubscribe(w.connection, subscriptions[i]);
done:
    a.tray = NULL;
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
    test_bus_stop(bus);
    g_free(address);
}

static void on_group_gone(gpointer data, GObject *gone)
{
    (void)gone;
    g_menu_append(G_MENU(data), "Late", "app.late");
}

/*
 * Freeing the menu stops following everything before it lets go of anything:
 * an action group whose end changes the menu, as the last reference to it
 * goes, doesn't reach the menu, which would rebuild itself once freed.
 */
static void test_free_order(void)
{
    GMenu *menu = g_menu_new();
    GSimpleActionGroup *group = g_simple_action_group_new();
    TsDbusMenu *m;

    g_menu_append(menu, "Item", "app.item");
    m = ts_dbus_menu_new(G_MENU_MODEL(menu), G_ACTION_GROUP(group), NULL);
    g_object_weak_ref(G_OBJECT(group), on_group_gone, menu);
    g_object_unref(group); /* the menu holds the last reference */
    ts_dbus_menu_free(m);
    /* Whatever the menu set to run on itself runs now, which AddressSanitizer
     * catches if it was freed. */
    for (int i = 0; i < 10; i++) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
    CHECK(g_menu_model_get_n_items(G_MENU_MODEL(menu)) == 2); /* the group went, changing the menu */
    g_object_unref(menu);
}

/* The ID of the item with this label among a layout's children, or -1. */
static gint32 find_label(GVariant *layout, const char *label)
{
    for (gsize i = 0; i < n_children(layout); i++) {
        GVariant *item = child(layout, i);
        gint32 id = strcmp(prop_string(item, "label"), label) == 0 ? item_id(item) : -1;

        g_variant_unref(item);
        if (id != -1)
            return id;
    }
    return -1;
}

static void on_activate_count(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    (void)action;
    (void)parameter;
    (*(int *)data)++;
}

/* A group with the action "item", whose activations it counts in *activations. */
static GSimpleActionGroup *counting_group(int *activations)
{
    static const GActionEntry entries[] = {{"item", on_activate_count, NULL, NULL, NULL, {0}}};
    GSimpleActionGroup *group = g_simple_action_group_new();

    g_action_map_add_action_entries(G_ACTION_MAP(group), entries, G_N_ELEMENTS(entries), activations);
    return group;
}

static void on_section_gone_remove(gpointer data, GObject *gone)
{
    (void)gone;
    g_menu_remove(G_MENU(data), 0);
}

static void on_section_gone_remove_second(gpointer data, GObject *gone)
{
    (void)gone;
    g_menu_remove(G_MENU(data), 1);
}

static void on_section_gone_disable(gpointer data, GObject *gone)
{
    (void)gone;
    g_simple_action_set_enabled(G_SIMPLE_ACTION(data), FALSE);
}

/* What a section's or a target's end does: takes Item out of the menu, then reads the menu's layout and
 * clicks Item. */
typedef struct {
    GMenu *menu;
    TsDbusMenu *m;
    gint32 item_id;
    gboolean gone, item_listed, clicked;
} TargetEnd;

static void on_target_gone(gpointer data)
{
    TargetEnd *end = data;
    GVariant *layout;

    g_menu_remove(end->menu, 0);
    end->gone = TRUE;
    layout = ts_dbus_menu_get_layout(end->m, NULL);
    end->item_listed = find_label(layout, "Item") != -1;
    g_variant_unref(layout);
    end->clicked = ts_dbus_menu_click(end->m, end->item_id);
}

static void on_section_gone_read(gpointer data, GObject *gone)
{
    (void)gone;
    on_target_gone(data);
}

/* Checks the layout after the section's end: Item gone, or there and disabled. */
static void check_after_release(TsDbusMenu *m, gboolean disabled, gint32 item_id_before)
{
    GVariant *layout = ts_dbus_menu_get_layout(m, NULL);

    CHECK(find_label(layout, "Other") == -1 && find_label(layout, "Second") == -1);
    if (disabled)
        CHECK(check_item(layout, 0, "Item", FALSE, "", -1) == item_id_before);
    else
        CHECK(find_label(layout, "Item") == -1);
    g_variant_unref(layout);
}

/*
 * A rebuild follows the models it shows, and counts as current, before it
 * lets go of those it no longer shows, and the menu rebuilds until it's
 * current before it answers or acts: letting go of a model's last reference
 * may run code that changes the menu or an action, or lets go of another model
 * whose end changes them, which the menu then shows at once, rather than
 * keeping an item gone from the menu, whose action a click would still run, or
 * an action's old state.
 */
static void test_release_order(void)
{
    enum { REMOVE, DISABLE, CHAIN, REMOVE_READ };

    for (int c = REMOVE; c <= REMOVE_READ; c++) {
        GMenu *menu = g_menu_new(), *section = g_menu_new(), *second = NULL;
        GSimpleActionGroup *group;
        GSimpleAction *other = g_simple_action_new("other", NULL);
        TsDbusMenu *m;
        GVariant *layout;
        gint32 item_id_before;
        int activations = 0;
        TargetEnd end = {.menu = menu};

        group = counting_group(&activations);
        g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(other));
        g_menu_append(menu, "Item", "app.item");
        g_menu_append(section, "Other", "app.other");
        g_menu_append_section(menu, NULL, G_MENU_MODEL(section));
        if (c == CHAIN) {
            second = g_menu_new();
            g_menu_append(second, "Second", "app.other");
            g_menu_append_section(menu, NULL, G_MENU_MODEL(second));
        }
        m = ts_dbus_menu_new(G_MENU_MODEL(menu), G_ACTION_GROUP(group), NULL);
        layout = ts_dbus_menu_get_layout(m, NULL);
        item_id_before = check_item(layout, 0, "Item", TRUE, "", -1);
        CHECK(find_label(layout, "Other") > 0);
        g_variant_unref(layout);

        /* The section leaves the menu, and the menu over D-Bus holds its last reference, which the
         * next rebuild lets go of. The section's end takes Item out of the menu, or disables its
         * action, or takes the second section out, whose end, in the rebuild after, takes Item
         * out; or takes Item out, then reads the menu and clicks Item, as the new tree is in
         * place by then. */
        if (c == REMOVE_READ) {
            end.m = m;
            end.item_id = item_id_before;
            g_object_weak_ref(G_OBJECT(section), on_section_gone_read, &end);
        } else if (c == DISABLE) {
            g_object_weak_ref(G_OBJECT(section), on_section_gone_disable,
                              g_action_map_lookup_action(G_ACTION_MAP(group), "item"));
        } else if (c == REMOVE) {
            g_object_weak_ref(G_OBJECT(section), on_section_gone_remove, menu);
        } else {
            g_object_weak_ref(G_OBJECT(section), on_section_gone_remove_second, menu);
            g_object_weak_ref(G_OBJECT(second), on_section_gone_remove, menu);
            g_object_unref(second); /* the menu holds it till the first section's end */
        }
        g_menu_remove(menu, 1);
        g_object_unref(section);
        /* A click first, as from a tray: the menu is current before it acts, so Item's action
         * doesn't run, as Item has gone. */
        if (c != DISABLE)
            CHECK(!ts_dbus_menu_click(m, item_id_before));
        check_after_release(m, c == DISABLE, item_id_before);
        flush(); /* the idle rebuild finds nothing more */
        check_after_release(m, c == DISABLE, item_id_before);
        CHECK(activations == 0);
        if (c == REMOVE_READ)
            CHECK(end.gone && !end.item_listed && !end.clicked);
        ts_dbus_menu_free(m);
        g_object_unref(other);
        g_object_unref(group);
        g_object_unref(menu);
    }
}

/*
 * A menu model of one item, "Inner", whose first count of its items after
 * it's armed does what its fields say, as code a model runs might, while the
 * menu reads it in a rebuild.
 */
G_DECLARE_FINAL_TYPE(Reentrant, reentrant, TEST, REENTRANT, GMenuModel)

struct _Reentrant {
    GMenuModel parent;
    gboolean armed;     /* acts at its next count, then not again */
    TsDbusMenu *menu;   /* then reads its layout and clicks, if not NULL */
    GMenu *append_to;   /* first appends "Late" to this menu then, if not NULL */
    GMenu *remove_from; /* first takes the item at remove_at out of this menu then, if not NULL */
    int remove_at;
    gint32 click;     /* the ID clicked then, if any */
    GVariant *layout; /* what the read got */
    gboolean clicked; /* what the click returned */
};

G_DEFINE_TYPE(Reentrant, reentrant, G_TYPE_MENU_MODEL)

static gboolean model_is_mutable(GMenuModel *model)
{
    (void)model;
    return TRUE;
}

static gint reentrant_get_n_items(GMenuModel *model)
{
    Reentrant *r = TEST_REENTRANT(model);

    if (r->armed) {
        r->armed = FALSE;
        if (r->append_to != NULL)
            g_menu_append(r->append_to, "Late", "app.late");
        if (r->remove_from != NULL)
            g_menu_remove(r->remove_from, r->remove_at);
        if (r->menu != NULL) {
            r->layout = ts_dbus_menu_get_layout(r->menu, NULL);
            r->clicked = r->click > 0 && ts_dbus_menu_click(r->menu, r->click);
        }
    }
    return 1;
}

static void reentrant_get_item_attributes(GMenuModel *model, gint i, GHashTable **table)
{
    (void)model;
    (void)i;
    *table = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, (GDestroyNotify)g_variant_unref);
    g_hash_table_insert(*table, (gpointer)G_MENU_ATTRIBUTE_LABEL,
                        g_variant_ref_sink(g_variant_new_string("Inner")));
}

static void reentrant_get_item_links(GMenuModel *model, gint i, GHashTable **table)
{
    (void)model;
    (void)i;
    *table = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_object_unref);
}

static void reentrant_finalize(GObject *object)
{
    g_clear_pointer(&TEST_REENTRANT(object)->layout, g_variant_unref);
    G_OBJECT_CLASS(reentrant_parent_class)->finalize(object);
}

static void reentrant_class_init(ReentrantClass *klass)
{
    GMenuModelClass *model_class = G_MENU_MODEL_CLASS(klass);

    G_OBJECT_CLASS(klass)->finalize = reentrant_finalize;
    model_class->is_mutable = model_is_mutable;
    model_class->get_n_items = reentrant_get_n_items;
    model_class->get_item_attributes = reentrant_get_item_attributes;
    model_class->get_item_links = reentrant_get_item_links;
}

static void reentrant_init(Reentrant *r)
{
    (void)r;
}

/*
 * Code a model runs as a rebuild reads it, appending to the menu, then reading
 * the layout and clicking an item, gets the layout from before and clicks
 * nothing: though the menu is stale then, it doesn't rebuild inside its own
 * rebuild, whose tree would then overwrite the inner one's. The rebuild after
 * is current.
 */
static void test_reentrant_rebuild(void)
{
    GMenu *menu = g_menu_new();
    Reentrant *inner = g_object_new(reentrant_get_type(), NULL);
    GSimpleActionGroup *group;
    TsDbusMenu *m;
    GVariant *layout;
    int activations = 0;

    group = counting_group(&activations);
    g_menu_append(menu, "Item", "app.item");
    g_menu_append_section(menu, NULL, G_MENU_MODEL(inner));
    m = ts_dbus_menu_new(G_MENU_MODEL(menu), G_ACTION_GROUP(group), NULL);
    layout = ts_dbus_menu_get_layout(m, NULL);
    inner->click = find_label(layout, "Item");
    CHECK(inner->click > 0 && find_label(layout, "Inner") > 0);
    g_variant_unref(layout);
    inner->menu = m;
    inner->append_to = menu;
    inner->armed = TRUE;
    g_menu_append(menu, "Added", "app.added"); /* stale: the next read rebuilds, and the walk reads */
    layout = ts_dbus_menu_get_layout(m, NULL);
    CHECK(!inner->armed && find_label(layout, "Inner") > 0 && find_label(layout, "Added") > 0 &&
          find_label(layout, "Late") > 0);
    g_variant_unref(layout);
    /* the layout from before */
    CHECK(inner->layout != NULL && find_label(inner->layout, "Added") == -1);
    CHECK(!inner->clicked && activations == 0);
    ts_dbus_menu_free(m);
    g_object_unref(group);
    g_object_unref(inner);
    g_object_unref(menu);
}

/*
 * A rebuild whose walk runs code that changes the menu and reads it, while a
 * section the menu let go of takes an item out of the menu as it ends, before
 * or after the section that code runs in: the read gets the layout from
 * before; the walk's change leaves the menu stale, and the release's, made
 * after the walk, is seen too before the click acts, so a click on the item
 * finds it gone. Other's action is its own, so the item keeps its ID while it
 * stays.
 */
static void test_release_in_reentrant_rebuild(void)
{
    for (int after = 0; after <= 1; after++) {
        GMenu *menu = g_menu_new(), *section = g_menu_new();
        Reentrant *inner = g_object_new(reentrant_get_type(), NULL);
        GSimpleActionGroup *group;
        TsDbusMenu *m;
        GVariant *layout;
        gint32 item_id_before;
        int activations = 0;

        group = counting_group(&activations);
        if (!after)
            g_menu_append(menu, "Item", "app.item");
        g_menu_append_section(menu, NULL, G_MENU_MODEL(inner));
        g_menu_append(section, "Other", "app.other");
        g_menu_append_section(menu, NULL, G_MENU_MODEL(section));
        if (after)
            g_menu_append(menu, "Item", "app.item");
        m = ts_dbus_menu_new(G_MENU_MODEL(menu), G_ACTION_GROUP(group), NULL);
        layout = ts_dbus_menu_get_layout(m, NULL);
        item_id_before = find_label(layout, "Item");
        CHECK(item_id_before > 0);
        g_variant_unref(layout);
        /* the section leaves the menu, whose next rebuild holds its last reference; its end takes Item
         * out, the item at 0, or at 1 once the section has gone */
        g_object_weak_ref(G_OBJECT(section),
                          after ? on_section_gone_remove_second : on_section_gone_remove, menu);
        g_menu_remove(menu, after ? 1 : 2);
        g_object_unref(section);
        inner->append_to = menu;
        inner->menu = m;
        inner->armed = TRUE;
        CHECK(!ts_dbus_menu_click(m, item_id_before));
        CHECK(activations == 0 && !inner->armed);
        /* the layout from before */
        CHECK(inner->layout != NULL && find_label(inner->layout, "Late") == -1 &&
              find_label(inner->layout, "Item") == item_id_before);
        check_after_release(m, FALSE, item_id_before);
        flush();
        check_after_release(m, FALSE, item_id_before);
        layout = ts_dbus_menu_get_layout(m, NULL);
        CHECK(find_label(layout, "Late") > 0 && find_label(layout, "Inner") > 0);
        g_variant_unref(layout);
        ts_dbus_menu_free(m);
        g_object_unref(group);
        g_object_unref(inner);
        g_object_unref(menu);
    }
}

/*
 * A menu model over a GMenu that checks every item asked for is in it, as
 * GMenu itself doesn't, and passes on the GMenu's changes.
 */
G_DECLARE_FINAL_TYPE(Bounded, bounded, TEST, BOUNDED, GMenuModel)

struct _Bounded {
    GMenuModel parent;
    GMenu *inner;
};

G_DEFINE_TYPE(Bounded, bounded, G_TYPE_MENU_MODEL)

static gint bounded_get_n_items(GMenuModel *model)
{
    return g_menu_model_get_n_items(G_MENU_MODEL(TEST_BOUNDED(model)->inner));
}

static gboolean bounded_has(GMenuModel *model, gint i)
{
    gboolean in = i >= 0 && i < bounded_get_n_items(model);

    CHECK(in);
    return in;
}

static void bounded_get_item_attributes(GMenuModel *model, gint i, GHashTable **table)
{
    GMenuModel *inner = G_MENU_MODEL(TEST_BOUNDED(model)->inner);

    if (bounded_has(model, i))
        G_MENU_MODEL_GET_CLASS(inner)->get_item_attributes(inner, i, table);
    else
        *table = g_hash_table_new(g_str_hash, g_str_equal);
}

static void bounded_get_item_links(GMenuModel *model, gint i, GHashTable **table)
{
    GMenuModel *inner = G_MENU_MODEL(TEST_BOUNDED(model)->inner);

    if (bounded_has(model, i))
        G_MENU_MODEL_GET_CLASS(inner)->get_item_links(inner, i, table);
    else
        *table = g_hash_table_new(g_str_hash, g_str_equal);
}

static void on_bounded_inner_changed(GMenuModel *inner, gint position, gint removed, gint added,
                                     gpointer self)
{
    (void)inner;
    g_menu_model_items_changed(G_MENU_MODEL(self), position, removed, added);
}

static void bounded_finalize(GObject *object)
{
    Bounded *b = TEST_BOUNDED(object);

    g_signal_handlers_disconnect_by_data(b->inner, b);
    g_object_unref(b->inner);
    G_OBJECT_CLASS(bounded_parent_class)->finalize(object);
}

static void bounded_class_init(BoundedClass *klass)
{
    GMenuModelClass *model_class = G_MENU_MODEL_CLASS(klass);

    G_OBJECT_CLASS(klass)->finalize = bounded_finalize;
    model_class->is_mutable = model_is_mutable;
    model_class->get_n_items = bounded_get_n_items;
    model_class->get_item_attributes = bounded_get_item_attributes;
    model_class->get_item_links = bounded_get_item_links;
}

static void bounded_init(Bounded *b)
{
    b->inner = g_menu_new();
    g_signal_connect(b->inner, "items-changed", G_CALLBACK(on_bounded_inner_changed), b);
}

/*
 * Code a model runs as a rebuild reads it, taking an item out of the menu:
 * before the model, an item the rebuild has read, which leaves the menu stale
 * for the rebuild after, and the read the model makes gets the layout from
 * before, rather than rebuilding inside the rebuild; or after the model, where
 * the rebuild counts the menu's items again and doesn't read past its end. A
 * click on the item finds it gone either way.
 */
static void test_change_in_walk(void)
{
    for (int after = 0; after <= 1; after++) {
        Bounded *menu = g_object_new(bounded_get_type(), NULL);
        Reentrant *inner = g_object_new(reentrant_get_type(), NULL);
        GSimpleActionGroup *group;
        TsDbusMenu *m;
        GVariant *layout;
        gint32 item_id_before;
        int activations = 0;

        group = counting_group(&activations);
        if (!after)
            g_menu_append(menu->inner, "Item", "app.item");
        g_menu_append_section(menu->inner, NULL, G_MENU_MODEL(inner));
        if (after)
            g_menu_append(menu->inner, "Item", "app.item");
        m = ts_dbus_menu_new(G_MENU_MODEL(menu), G_ACTION_GROUP(group), NULL);
        layout = ts_dbus_menu_get_layout(m, NULL);
        item_id_before = find_label(layout, "Item");
        CHECK(item_id_before > 0);
        g_variant_unref(layout);
        inner->remove_from = menu->inner;
        inner->remove_at = after ? 1 : 0;
        inner->menu = m;
        inner->armed = TRUE;
        g_menu_append(menu->inner, "Added", "app.added"); /* stale: the next rebuild reads Inner */
        CHECK(!ts_dbus_menu_click(m, item_id_before));
        CHECK(activations == 0 && !inner->armed);
        /* the layout from before */
        CHECK(inner->layout != NULL && find_label(inner->layout, "Item") == item_id_before);
        layout = ts_dbus_menu_get_layout(m, NULL);
        CHECK(find_label(layout, "Item") == -1 && find_label(layout, "Added") > 0 &&
              find_label(layout, "Inner") > 0);
        g_variant_unref(layout);
        ts_dbus_menu_free(m);
        g_object_unref(group);
        g_object_unref(inner);
        g_object_unref(menu);
    }
}

/*
 * Code a model runs as a rebuild reads it, changing a model the rebuild meets
 * for the first time, after the walk read it: a section new to the menu since
 * the last rebuild, or, in the first rebuild, the menu itself. The menu follows
 * each model from before it reads it, so it's stale after, and current before
 * it answers or acts.
 */
static void test_new_model_in_walk(void)
{
    for (int first = 0; first <= 1; first++) {
        GMenu *menu = g_menu_new(), *added = g_menu_new();
        Reentrant *inner = g_object_new(reentrant_get_type(), NULL);
        GSimpleActionGroup *group;
        TsDbusMenu *m;
        GVariant *layout;
        const char *gone = first ? "Item" : "Added";
        int activations = 0;

        group = counting_group(&activations);
        if (first) {
            /* the first rebuild reads Item, then Inner, which takes Item out */
            g_menu_append(menu, "Item", "app.item");
            g_menu_append_section(menu, NULL, G_MENU_MODEL(inner));
            inner->remove_from = menu;
            inner->armed = TRUE;
            m = ts_dbus_menu_new(G_MENU_MODEL(menu), G_ACTION_GROUP(group), NULL);
            CHECK(!inner->armed);
            CHECK(!ts_dbus_menu_click(m, 1)); /* the ID the first rebuild gave Item */
        } else {
            /* a section added before Inner, read first, which Inner then empties */
            g_menu_append_section(menu, NULL, G_MENU_MODEL(inner));
            m = ts_dbus_menu_new(G_MENU_MODEL(menu), G_ACTION_GROUP(group), NULL);
            g_variant_unref(ts_dbus_menu_get_layout(m, NULL));
            g_menu_append(added, "Added", "app.item");
            g_menu_insert_section(menu, 0, NULL, G_MENU_MODEL(added));
            inner->remove_from = added;
            inner->armed = TRUE;
        }
        layout = ts_dbus_menu_get_layout(m, NULL);
        CHECK(!inner->armed && find_label(layout, gone) == -1 && find_label(layout, "Inner") > 0);
        g_variant_unref(layout);
        flush();
        layout = ts_dbus_menu_get_layout(m, NULL);
        CHECK(find_label(layout, gone) == -1 && activations == 0);
        g_variant_unref(layout);
        ts_dbus_menu_free(m);
        g_object_unref(group);
        g_object_unref(inner);
        g_object_unref(added);
        g_object_unref(menu);
    }
}

/* A rebuild stops following the models it no longer shows: a change to one that left the menu, but
 * lives on, doesn't reach the menu. */
static void test_unfollowed(void)
{
    GMenu *menu = g_menu_new(), *section = g_menu_new();
    GSimpleActionGroup *group = g_simple_action_group_new();
    guint items_changed = g_signal_lookup("items-changed", G_TYPE_MENU_MODEL), revision, before;
    TsDbusMenu *m;
    GVariant *layout;

    g_menu_append(menu, "Item", "app.item");
    g_menu_append(section, "Other", "app.other");
    g_menu_append_section(menu, NULL, G_MENU_MODEL(section));
    m = ts_dbus_menu_new(G_MENU_MODEL(menu), G_ACTION_GROUP(group), NULL);
    CHECK(g_signal_has_handler_pending(section, items_changed, 0, TRUE));
    g_menu_remove(menu, 1);
    layout = ts_dbus_menu_get_layout(m, &before);
    g_variant_unref(layout);
    CHECK(!g_signal_has_handler_pending(section, items_changed, 0, TRUE));
    g_menu_append(section, "Later", "app.other");
    flush();
    layout = ts_dbus_menu_get_layout(m, &revision);
    CHECK(revision == before && find_label(layout, "Later") == -1);
    g_variant_unref(layout);
    ts_dbus_menu_free(m);
    g_object_unref(section);
    g_object_unref(group);
    g_object_unref(menu);
}

/*
 * The old tree too is let go of last, once the new one is in place: the
 * target of an item gone from the menu, whose last reference the old tree
 * holds, may run code as it goes, here taking another item out of the menu,
 * then reading the menu and clicking that item, which find it gone.
 */
static void test_target_release(void)
{
    static const char target[] = "gone";
    GMenu *menu = g_menu_new();
    GMenuItem *gone = g_menu_item_new("Gone", NULL);
    GSimpleActionGroup *group;
    GSimpleAction *pick = g_simple_action_new("pick", G_VARIANT_TYPE_STRING);
    TsDbusMenu *m;
    GVariant *layout;
    gint32 item_id_before;
    int activations = 0;
    TargetEnd end = {.menu = menu};

    group = counting_group(&activations);
    g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(pick));
    g_menu_append(menu, "Item", "app.item");
    g_menu_item_set_action_and_target_value(
        gone, "app.pick",
        g_variant_new_from_data(G_VARIANT_TYPE_STRING, target, sizeof target, TRUE, on_target_gone, &end));
    g_menu_append_item(menu, gone);
    g_object_unref(gone);
    m = ts_dbus_menu_new(G_MENU_MODEL(menu), G_ACTION_GROUP(group), NULL);
    layout = ts_dbus_menu_get_layout(m, NULL);
    item_id_before = find_label(layout, "Item");
    CHECK(item_id_before > 0 && find_label(layout, "Gone") > 0);
    g_variant_unref(layout);
    end.m = m;
    end.item_id = item_id_before;
    /* Gone leaves the menu; the menu's old tree holds its target's last reference */
    g_menu_remove(menu, 1);
    CHECK(!ts_dbus_menu_click(m, item_id_before));
    CHECK(end.gone && !end.item_listed && !end.clicked && activations == 0);
    layout = ts_dbus_menu_get_layout(m, NULL);
    CHECK(find_label(layout, "Item") == -1 && find_label(layout, "Gone") == -1);
    g_variant_unref(layout);
    ts_dbus_menu_free(m);
    g_object_unref(pick);
    g_object_unref(group);
    g_object_unref(menu);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0); /* keep stdout in step with stderr in logs */
    if (argc != 2) {
        fprintf(stderr, "usage: %s DBUS_CONFIG\n", argv[0]);
        return 2;
    }
    /* A GLib warning or critical ends the test, as it fails CI's window run. */
    g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    test_layout();
    test_ids_wrap();
    test_free_order();
    test_release_order();
    test_reentrant_rebuild();
    test_release_in_reentrant_rebuild();
    test_change_in_walk();
    test_new_model_in_walk();
    test_unfollowed();
    test_target_release();
    test_icons();
    test_status();
    test_bus(argv[1]);
    return check_report("tray");
}
