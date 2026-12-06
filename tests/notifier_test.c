/*
 * Tests the notifier against a stand-in for the desktop's notification server,
 * and one for its notification portal, as a Flatpak has, on a D-Bus daemon of
 * the test's own. Run as `notifier DBUS_CONFIG`.
 */
#include <gio/gio.h>
#include <stdlib.h>
#include <string.h>

#include "bus.h"
#include "check.h"
#include "portal.h"
#include "ui/notifier.h"

#define WAIT_SECONDS 10
#define ENTRY "io.github.horststaley.Tailspin"
/* The D-Bus error GDBus reads as G_IO_ERROR_CANCELLED, which any program can send. */
#define CANCELLED_ERROR "org.gtk.GDBus.UnmappedGError.Quark._g_2dio_2derror_2dquark.Code19"

static gboolean timed_out;

static gboolean on_wait_timeout(gpointer data)
{
    (void)data;
    timed_out = TRUE;
    return G_SOURCE_REMOVE;
}

/* Runs the main loop till the flag is set, or a while passes. */
static gboolean wait_for(const gboolean *flag)
{
    guint timeout;

    timed_out = FALSE;
    timeout = g_timeout_add_seconds(WAIT_SECONDS, on_wait_timeout, NULL);
    while (!*flag && !timed_out)
        g_main_context_iteration(NULL, TRUE);
    if (!timed_out)
        g_source_remove(timeout);
    return *flag;
}

/* Runs the main loop a moment, for what mustn't come. */
static void settle(void)
{
    gboolean never = FALSE;
    guint timeout;

    timed_out = FALSE;
    timeout = g_timeout_add(300, on_wait_timeout, NULL);
    while (!never && !timed_out)
        g_main_context_iteration(NULL, TRUE);
    if (!timed_out)
        g_source_remove(timeout);
}

/* Stands in for the server, reading markup in bodies or not, and showing actions or not: what it
 * was asked to show last. */
typedef struct {
    GDBusConnection *connection;
    guint registration, owner;
    gboolean owned, markup, shows_actions;
    guint asked;   /* GetCapabilities calls */
    guint shown;   /* Notify calls */
    guint32 next_id, last_id; /* the IDs it gave: the last one's */
    gboolean got;  /* a Notify came since the test last cleared it */
    char *app_name, *summary, *body, *desktop_entry, *icon;
    guint32 replaces;
    gint32 timeout;
    char **actions;
    /* Holding back its first answer to this method, as a server busy or being replaced: the call
     * it holds and the answer it will give. */
    const char *holds;
    gboolean replaced; /* another server took the name from it */
    /* Answering GetCapabilities with this D-Bus error, rather than its capabilities. */
    const char *refuses;
    GDBusMethodInvocation *held;
    GVariant *held_answer;
} Server;

/* Answers the call, or holds the answer back till server_answer_held. */
static void answer(Server *s, GDBusMethodInvocation *invocation, const char *method,
                   GVariant *value)
{
    if (s->holds != NULL && strcmp(s->holds, method) == 0 && s->held == NULL) {
        s->held = invocation;
        s->held_answer = g_variant_ref_sink(value);
        return;
    }
    g_dbus_method_invocation_return_value(invocation, value);
}

static void server_answer_held(Server *s)
{
    if (s->held == NULL)
        return;
    g_dbus_method_invocation_return_value(g_steal_pointer(&s->held), s->held_answer);
    g_clear_pointer(&s->held_answer, g_variant_unref);
    g_dbus_connection_flush_sync(s->connection, NULL, NULL);
}

static void on_call(GDBusConnection *connection, const char *sender, const char *path,
                    const char *interface, const char *method, GVariant *parameters,
                    GDBusMethodInvocation *invocation, gpointer data)
{
    Server *s = data;
    const char *app_name, *icon, *summary, *body;
    GVariant *hints;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    if (strcmp(method, "GetCapabilities") == 0) {
        const char *capabilities[4] = {"body", NULL, NULL, NULL};
        size_t k = 1;

        if (s->shows_actions)
            capabilities[k++] = "actions";
        if (s->markup)
            capabilities[k++] = "body-markup";

        s->asked++;
        if (s->refuses != NULL) {
            g_dbus_method_invocation_return_dbus_error(invocation, s->refuses, "Refused");
            return;
        }
        answer(s, invocation, method, g_variant_new("(^as)", (const char *const *)capabilities));
        return;
    }
    g_free(s->app_name);
    g_free(s->summary);
    g_free(s->body);
    g_free(s->icon);
    g_clear_pointer(&s->desktop_entry, g_free);
    g_strfreev(s->actions);
    g_variant_get(parameters, "(&su&s&s&s^as@a{sv}i)", &app_name, &s->replaces, &icon, &summary,
                  &body, &s->actions, &hints, &s->timeout);
    s->app_name = g_strdup(app_name);
    s->icon = g_strdup(icon);
    s->summary = g_strdup(summary);
    s->body = g_strdup(body);
    g_variant_lookup(hints, "desktop-entry", "s", &s->desktop_entry);
    g_variant_unref(hints);
    s->shown++;
    s->got = TRUE;
    /* The notification it replaces keeps its ID, as the specification has it. */
    s->last_id = s->replaces != 0 ? s->replaces : ++s->next_id;
    answer(s, invocation, method, g_variant_new("(u)", s->last_id));
}

static void on_name_acquired(GDBusConnection *connection, const char *name, gpointer data)
{
    (void)connection;
    (void)name;
    ((Server *)data)->owned = TRUE;
}

/* Replaced by another server: GLib would still release the name as it stops. */
static void on_name_lost(GDBusConnection *connection, const char *name, gpointer data)
{
    Server *s = data;

    (void)connection;
    (void)name;
    if (s->owned)
        s->replaced = TRUE;
    s->owned = FALSE;
}

/* Starts a server owning the name with flags: G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT for one
 * another can replace, G_BUS_NAME_OWNER_FLAGS_REPLACE for one that replaces it. */
static gboolean server_start_owning(Server *s, const char *address, gboolean markup,
                                    gboolean shows_actions, GBusNameOwnerFlags flags)
{
    static const char xml[] =
        "<node><interface name='org.freedesktop.Notifications'>"
        "<method name='GetCapabilities'><arg type='as' direction='out'/></method>"
        "<method name='Notify'>"
        "<arg type='s' direction='in'/><arg type='u' direction='in'/>"
        "<arg type='s' direction='in'/><arg type='s' direction='in'/>"
        "<arg type='s' direction='in'/><arg type='as' direction='in'/>"
        "<arg type='a{sv}' direction='in'/><arg type='i' direction='in'/>"
        "<arg type='u' direction='out'/></method>"
        "<signal name='ActionInvoked'><arg type='u'/><arg type='s'/></signal>"
        "<signal name='NotificationClosed'><arg type='u'/><arg type='u'/></signal>"
        "<signal name='ActivationToken'><arg type='u'/><arg type='s'/></signal>"
        "</interface></node>";
    static const GDBusInterfaceVTable vtable = {on_call, NULL, NULL, {0}};
    GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(xml, NULL);

    memset(s, 0, sizeof *s);
    s->markup = markup;
    s->shows_actions = shows_actions;
    s->connection = test_bus_connect("notifier", address);
    if (s->connection != NULL)
        s->registration = g_dbus_connection_register_object(
            s->connection, "/org/freedesktop/Notifications", info->interfaces[0], &vtable, s, NULL,
            NULL);
    g_dbus_node_info_unref(info);
    if (s->registration == 0)
        return FALSE;
    s->owner = g_bus_own_name_on_connection(s->connection, "org.freedesktop.Notifications",
                                            G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE | flags,
                                            on_name_acquired, on_name_lost, s, NULL);
    return wait_for(&s->owned);
}

static gboolean server_start(Server *s, const char *address, gboolean markup,
                             gboolean shows_actions)
{
    return server_start_owning(s, address, markup, shows_actions, G_BUS_NAME_OWNER_FLAGS_NONE);
}

static void server_stop(Server *s)
{
    server_answer_held(s);
    if (s->replaced) /* closed first, so that GLib doesn't release a name it no longer has */
        g_dbus_connection_close_sync(s->connection, NULL, NULL);
    if (s->owner != 0)
        g_bus_unown_name(s->owner);
    if (s->registration != 0)
        g_dbus_connection_unregister_object(s->connection, s->registration);
    if (s->connection != NULL)
        g_dbus_connection_close_sync(s->connection, NULL, NULL);
    g_clear_object(&s->connection);
    g_free(s->app_name);
    g_free(s->summary);
    g_free(s->body);
    g_free(s->icon);
    g_free(s->desktop_entry);
    g_strfreev(s->actions);
    memset(s, 0, sizeof *s);
}

static void server_emit(Server *s, const char *signal, GVariant *parameters)
{
    g_dbus_connection_emit_signal(s->connection, NULL, "/org/freedesktop/Notifications",
                                  "org.freedesktop.Notifications", signal, parameters, NULL);
    g_dbus_connection_flush_sync(s->connection, NULL, NULL);
}

/* The kinds clicked, as the notifier hands them back. */
typedef struct {
    guint count;
    char *kind, *token;
    gboolean got;
} Clicks;

static void on_activated(const char *kind, const char *token, gpointer data)
{
    Clicks *c = data;

    c->count++;
    g_free(c->kind);
    g_free(c->token);
    c->kind = g_strdup(kind);
    c->token = g_strdup(token);
    c->got = TRUE;
}

static gboolean shows(Server *s, TsNotifier *n, const char *kind, const char *summary,
                      const char *body)
{
    s->got = FALSE;
    ts_notifier_show(n, kind, summary, body);
    return wait_for(&s->got);
}

/* What a notification is sent as, each of a kind in place of the last, and the server asked what
 * it reads once. */
static void test_show(GDBusConnection *bus, const char *address)
{
    Server s;
    Clicks clicks = {0, NULL, NULL, FALSE};
    TsNotifier *n;
    guint32 files_id;

    CHECK(server_start(&s, address, TRUE, TRUE));
    n = ts_notifier_new(bus, ENTRY, FALSE, on_activated, &clicks);
    CHECK(shows(&s, n, "connection", "Tailscale Disconnected", "Out & <about>"));
    CHECK_STR(s.app_name, "Tailspin");
    CHECK_STR(s.summary, "Tailscale Disconnected");
    /* As markup the server reads. */
    CHECK_STR(s.body, "Out &amp; &lt;about&gt;");
    CHECK_STR(s.desktop_entry, ENTRY);
    CHECK_STR(s.icon, "");
    CHECK(s.replaces == 0 && s.timeout == -1);
    CHECK(s.actions != NULL && g_strv_length(s.actions) == 2 && strcmp(s.actions[0], "default") == 0);
    /* Another kind shows anew; the same kind in place of its last. */
    CHECK(s.last_id == 1);
    CHECK(shows(&s, n, "files", "File Received", "a.txt"));
    CHECK(s.replaces == 0);
    files_id = s.last_id;
    CHECK(files_id == 2);
    CHECK(shows(&s, n, "connection", "Tailscale Connected", "In"));
    CHECK(s.replaces == 1);
    CHECK(shows(&s, n, "files", "2 Files Received", "b.txt"));
    CHECK(s.replaces == files_id && s.last_id == files_id);
    CHECK(s.asked == 1);
    CHECK(ts_notifier_is_shown(n, "files") && ts_notifier_is_shown(n, "connection"));

    /* Clicked: its kind, for its default action alone, and ours alone; with the activation token
     * the server gave just before, if any. */
    clicks.got = FALSE;
    server_emit(&s, "ActionInvoked", g_variant_new("(us)", files_id, "default"));
    CHECK(wait_for(&clicks.got));
    CHECK_STR(clicks.kind, "files");
    CHECK(clicks.token == NULL);
    clicks.got = FALSE;
    server_emit(&s, "ActivationToken", g_variant_new("(us)", files_id, "token-1"));
    server_emit(&s, "ActionInvoked", g_variant_new("(us)", files_id, "default"));
    CHECK(wait_for(&clicks.got));
    CHECK_STR(clicks.token, "token-1");
    /* A token goes with its click alone, and its ID's next click has none. */
    clicks.got = FALSE;
    server_emit(&s, "ActionInvoked", g_variant_new("(us)", files_id, "default"));
    CHECK(wait_for(&clicks.got));
    CHECK(clicks.token == NULL);
    clicks.got = FALSE;
    server_emit(&s, "ActionInvoked", g_variant_new("(us)", 1, "default"));
    CHECK(wait_for(&clicks.got));
    CHECK_STR(clicks.kind, "connection");
    CHECK(clicks.token == NULL);
    server_emit(&s, "ActivationToken", g_variant_new("(us)", 99, "token-2"));
    server_emit(&s, "ActionInvoked", g_variant_new("(us)", files_id, "other"));
    server_emit(&s, "ActionInvoked", g_variant_new("(us)", 99, "default"));
    settle();
    CHECK(clicks.count == 4);

    /* Closed, its kind shows anew, and its ID has no clicks to come. */
    server_emit(&s, "NotificationClosed", g_variant_new("(uu)", files_id, 2));
    settle();
    CHECK(!ts_notifier_is_shown(n, "files") && ts_notifier_is_shown(n, "connection"));
    server_emit(&s, "ActionInvoked", g_variant_new("(us)", files_id, "default"));
    settle();
    CHECK(clicks.count == 4);
    CHECK(shows(&s, n, "files", "File Received", "c.txt"));
    CHECK(s.replaces == 0);

    /* Asked for the application's action, as a script can ask for it outside a Flatpak: the click
     * is handed back, but what's shown is the server's to say. */
    settle(); /* for the server's answer, which numbers it */
    CHECK(ts_notifier_is_shown(n, "files"));
    clicks.got = FALSE;
    ts_notifier_clicked(n, "files");
    CHECK(clicks.got && clicks.count == 5 && clicks.token == NULL);
    CHECK_STR(clicks.kind, "files");
    CHECK(ts_notifier_is_shown(n, "files"));

    /* Freed with a notification on its way: nothing is called back after. */
    ts_notifier_show(n, "files", "File Received", "d.txt");
    ts_notifier_free(n);
    settle();
    /* And while it asks the server what it reads, a new notifier's first: nothing either. */
    n = ts_notifier_new(bus, ENTRY, FALSE, on_activated, &clicks);
    ts_notifier_show(n, "files", "File Received", "e.txt");
    ts_notifier_free(n);
    settle();
    server_stop(&s);
    g_free(clicks.kind);
    g_free(clicks.token);
}

/* A server that goes, and another in its place, which numbers its notifications anew and may read
 * no markup: what the notifier knew of the first goes with it. */
static void test_restart(GDBusConnection *bus, const char *address)
{
    Server s;
    Clicks clicks = {0, NULL, NULL, FALSE};
    TsNotifier *n = ts_notifier_new(bus, ENTRY, FALSE, on_activated, &clicks);

    CHECK(server_start(&s, address, TRUE, TRUE));
    CHECK(shows(&s, n, "files", "File Received", "a & b"));
    CHECK_STR(s.body, "a &amp; b");
    CHECK(s.last_id == 1);
    server_stop(&s);
    settle();
    CHECK(server_start(&s, address, FALSE, FALSE));
    settle();
    CHECK(!ts_notifier_is_shown(n, "files"));
    /* Another app's notification, as the new server numbers it, isn't ours. */
    server_emit(&s, "ActionInvoked", g_variant_new("(us)", 1, "default"));
    settle();
    CHECK(clicks.count == 0);
    CHECK(shows(&s, n, "files", "File Received", "b & c"));
    CHECK(s.replaces == 0);
    CHECK_STR(s.body, "b & c");
    CHECK(s.actions != NULL && s.actions[0] == NULL);
    CHECK(s.asked == 1);
    ts_notifier_free(n);
    server_stop(&s);
}

/* A server replaced while it holds an answer back, and answering once the notifier has seen it
 * replaced: the answer counts for nothing. The ID it gives for a notification is another's to the
 * server after it, whose clicks on it, and tokens for it, aren't ours, and whose next notification
 * of that kind doesn't replace it. What it reads isn't what the server after it reads: the
 * notifications waiting for it ask that one. */
static void test_replaced(GDBusConnection *bus, const char *address)
{
    Server old, next;
    Clicks clicks = {0, NULL, NULL, FALSE};
    TsNotifier *n;

    /* A late answer to Notify: the first notification of a kind shows on the old server. The
     * notifier comes after it, and its name watch's first report too, which would otherwise make
     * it ask again: the server it watches would have seemed to go. */
    CHECK(server_start_owning(&old, address, TRUE, TRUE, G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT));
    n = ts_notifier_new(bus, ENTRY, FALSE, on_activated, &clicks);
    settle();
    old.holds = "Notify";
    CHECK(shows(&old, n, "files", "File Received", "a & b"));
    CHECK(old.held != NULL);
    CHECK(server_start_owning(&next, address, FALSE, TRUE, G_BUS_NAME_OWNER_FLAGS_REPLACE));
    settle();
    server_answer_held(&old);
    settle();
    CHECK(old.last_id == 1);
    CHECK(!ts_notifier_is_shown(n, "files"));
    server_emit(&next, "ActivationToken", g_variant_new("(us)", 1, "token"));
    server_emit(&next, "ActionInvoked", g_variant_new("(us)", 1, "default"));
    settle();
    CHECK(clicks.count == 0);
    CHECK(shows(&next, n, "files", "File Received", "b & c"));
    CHECK(next.replaces == 0);
    CHECK_STR(next.body, "b & c");
    CHECK(next.asked == 1);
    server_stop(&next);
    server_stop(&old);
    settle();
    ts_notifier_free(n);

    /* A late answer to GetCapabilities: the old server reads markup, the one after it doesn't. */
    CHECK(server_start_owning(&old, address, TRUE, TRUE, G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT));
    n = ts_notifier_new(bus, ENTRY, FALSE, on_activated, &clicks);
    settle();
    old.holds = "GetCapabilities";
    ts_notifier_show(n, "files", "File Received", "a & b");
    settle();
    CHECK(old.asked == 1 && old.held != NULL);
    CHECK(server_start_owning(&next, address, FALSE, TRUE, G_BUS_NAME_OWNER_FLAGS_REPLACE));
    CHECK(wait_for(&next.got));
    CHECK(next.asked == 1 && next.shown == 1);
    CHECK_STR(next.body, "a & b");
    server_answer_held(&old);
    settle();
    CHECK(old.shown == 0 && next.shown == 1);
    CHECK(shows(&next, n, "files", "File Received", "b & c"));
    CHECK_STR(next.body, "b & c");
    CHECK(next.asked == 1);
    ts_notifier_free(n);
    server_stop(&next);
    server_stop(&old);
    g_free(clicks.kind);
    g_free(clicks.token);
}

/* A server that answers GetCapabilities with an error, even one GDBus reads as
 * G_IO_ERROR_CANCELLED: nothing shows, and the next notification asks again, as with no server. */
static void test_refused(GDBusConnection *bus, const char *address)
{
    Server s;
    Clicks clicks = {0, NULL, NULL, FALSE};
    TsNotifier *n;

    CHECK(server_start(&s, address, TRUE, TRUE));
    n = ts_notifier_new(bus, ENTRY, FALSE, on_activated, &clicks);
    settle(); /* the name watch's first report in, as in test_replaced */
    s.refuses = CANCELLED_ERROR;
    ts_notifier_show(n, "files", "File Received", "a & b");
    settle();
    CHECK(s.asked == 1 && s.shown == 0);
    s.refuses = NULL;
    CHECK(shows(&s, n, "files", "File Received", "b & c"));
    CHECK(s.asked == 2 && s.shown == 1);
    CHECK_STR(s.body, "b &amp; c");
    ts_notifier_free(n);
    server_stop(&s);
    g_free(clicks.kind);
    g_free(clicks.token);
}

/* A server that reads no markup, and shows no actions, gets the body as it is and no action; with
 * none, nothing shows, and the next notification asks again; one that reads markup but shows no
 * actions gets the body as markup and no action. */
static void test_servers(GDBusConnection *bus, const char *address)
{
    Server s;
    Clicks clicks = {0, NULL, NULL, FALSE};
    TsNotifier *n = ts_notifier_new(bus, ENTRY, FALSE, on_activated, &clicks);

    ts_notifier_show(n, "files", "File Received", "a & b");
    settle();
    CHECK(server_start(&s, address, FALSE, FALSE));
    CHECK(shows(&s, n, "files", "File Received", "a & b"));
    CHECK_STR(s.body, "a & b");
    CHECK(s.actions != NULL && s.actions[0] == NULL);
    settle();
    CHECK(s.asked == 1 && s.shown == 1);
    ts_notifier_free(n);
    server_stop(&s);
    /* One that reads markup but shows no actions, as notify-osd: the body as markup, no action. */
    n = ts_notifier_new(bus, ENTRY, FALSE, on_activated, &clicks);
    CHECK(server_start(&s, address, TRUE, FALSE));
    CHECK(shows(&s, n, "files", "File Received", "a & b"));
    CHECK_STR(s.body, "a &amp; b");
    CHECK(s.actions != NULL && s.actions[0] == NULL);
    ts_notifier_free(n);
    server_stop(&s);
    g_free(clicks.kind);
    g_free(clicks.token);
}

static gboolean portal_shows(TestPortal *p, TsNotifier *n, const char *kind, const char *summary,
                             const char *body)
{
    p->got = FALSE;
    ts_notifier_show(n, kind, summary, body);
    return wait_for(&p->got);
}

/* Through the portal, as in a Flatpak: each notification named by its kind, in place of the last
 * of it, its body as text, its click the application's action with the kind, which it hands back
 * as the application gives it; shown till clicked or refused, as the portal never says one closed;
 * and never through the notification server, which the sandbox can't reach. */
static void test_portal(GDBusConnection *bus, const char *address)
{
    static const char *const keys[] = {"title", "body", "default-action", "default-action-target",
                                       NULL};
    Server s;
    TestPortal p;
    Clicks clicks = {0, NULL, NULL, FALSE};
    TsNotifier *n;

    CHECK(server_start(&s, address, TRUE, TRUE));
    CHECK(test_portal_start(&p, "notifier", address));
    n = ts_notifier_new(bus, ENTRY, TRUE, on_activated, &clicks);
    CHECK(portal_shows(&p, n, "connection", "Tailscale Disconnected", "Out & <about>"));
    CHECK_STR(p.id, "connection");
    CHECK_STR(p.title, "Tailscale Disconnected");
    CHECK_STR(p.body, "Out & <about>");
    CHECK_STR(p.action, "app." TS_NOTIFIER_ACTION);
    CHECK_STR(p.target, "connection");
    CHECK(p.keys != NULL && g_strv_equal((const char *const *)p.keys, keys));
    CHECK(portal_shows(&p, n, "files", "File Received", "a.txt"));
    CHECK_STR(p.id, "files");
    CHECK_STR(p.target, "files");
    CHECK(portal_shows(&p, n, "files", "2 Files Received", "b.txt"));
    CHECK_STR(p.id, "files");
    CHECK_STR(p.title, "2 Files Received");
    settle();
    CHECK(p.added == 3);
    CHECK(ts_notifier_is_shown(n, "files") && ts_notifier_is_shown(n, "connection"));
    /* The server's signals aren't the portal's clicks. */
    server_emit(&s, "ActionInvoked", g_variant_new("(us)", 1, "default"));
    settle();
    CHECK(clicks.count == 0);

    /* Clicked, as the application's action says: its kind alone no longer counts as shown. */
    ts_notifier_clicked(n, "files");
    CHECK(clicks.count == 1);
    CHECK_STR(clicks.kind, "files");
    CHECK(clicks.token == NULL);
    CHECK(!ts_notifier_is_shown(n, "files") && ts_notifier_is_shown(n, "connection"));

    /* Refused, as by a portal whose desktop shows none: none of its kind counts as shown. */
    p.refuses = TRUE;
    CHECK(portal_shows(&p, n, "files", "File Received", "c.txt"));
    settle();
    CHECK(!ts_notifier_is_shown(n, "files"));
    /* Refused with an error GDBus reads as G_IO_ERROR_CANCELLED, which isn't the notifier's. */
    p.refusal = CANCELLED_ERROR;
    CHECK(portal_shows(&p, n, "files", "File Received", "c.txt"));
    settle();
    CHECK(!ts_notifier_is_shown(n, "files"));
    p.refusal = NULL;
    p.refuses = FALSE;

    /* No portal at all: nothing shows, and the next asks again. */
    test_portal_stop(&p);
    ts_notifier_show(n, "files", "File Received", "d.txt");
    settle();
    CHECK(!ts_notifier_is_shown(n, "files"));
    CHECK(test_portal_start(&p, "notifier", address));
    CHECK(portal_shows(&p, n, "files", "File Received", "e.txt"));
    settle();
    CHECK(ts_notifier_is_shown(n, "files"));

    /* Freed with a notification on its way: nothing is called back after. */
    ts_notifier_show(n, "files", "File Received", "f.txt");
    ts_notifier_free(n);
    settle();
    CHECK(s.asked == 0 && s.shown == 0);
    test_portal_stop(&p);
    server_stop(&s);
    g_free(clicks.kind);
    g_free(clicks.token);
}

int main(int argc, char **argv)
{
    char *address = NULL, *markup;
    GSubprocess *daemon;
    GDBusConnection *bus;
    gboolean missing;

    if (argc != 2) {
        fprintf(stderr, "usage: %s DBUS_CONFIG\n", argv[0]);
        return 2;
    }
    g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    markup = ts_notifier_body_markup("a&b<c>d\"e'");
    CHECK_STR(markup, "a&amp;b&lt;c&gt;d\"e'");
    g_free(markup);
    daemon = test_bus_start("notifier", argv[1], &address, &missing);
    if (daemon == NULL && missing && getenv("TAILSPIN_REQUIRE_DBUS") == NULL) {
        printf("notifier: skipped the tests on a bus: dbus-daemon isn't installed\n");
        return check_report("notifier");
    }
    CHECK(daemon != NULL);
    if (daemon == NULL)
        return check_report("notifier");
    bus = test_bus_connect("notifier", address);
    CHECK(bus != NULL);
    if (bus != NULL) {
        test_show(bus, address);
        test_restart(bus, address);
        test_replaced(bus, address);
        test_refused(bus, address);
        test_servers(bus, address);
        test_portal(bus, address);
        g_dbus_connection_close_sync(bus, NULL, NULL);
        g_object_unref(bus);
    }
    test_bus_stop(daemon);
    g_free(address);
    return check_report("notifier");
}
