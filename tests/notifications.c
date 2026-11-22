/*
 * Stands in for the desktop's notification server on a test's own bus, as the
 * window's test needs, as tests/actions_test.c's Notifications does within that
 * test: owns org.freedesktop.Notifications there, says it reads markup in
 * bodies, and writes each notification it's asked to show to stdout, a line
 * each: its application's name, summary, body and desktop-entry hint,
 * tab-separated, each escaped as a C string is. It writes "ready" first, once
 * it owns the name, and ends once stdin does. Each line the test writes to its
 * stdin closes the last notification it showed, as one dismissed or expired
 * is, with NotificationClosed. It stands in for a tray too, as
 * org.kde.StatusNotifierWatcher, which takes each icon and says a tray shows
 * them, so that Tailspin started with --hidden stays in it.
 * Run as `notifications BUS_ADDRESS`.
 */
#include <gio/gio.h>
#include <glib-unix.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define NAME "org.freedesktop.Notifications"
#define WATCHER "org.kde.StatusNotifierWatcher"

static const char interface_xml[] =
    "<node><interface name='org.freedesktop.Notifications'>"
    "<method name='GetCapabilities'><arg type='as' direction='out'/></method>"
    "<method name='Notify'>"
    "<arg type='s' direction='in'/><arg type='u' direction='in'/>"
    "<arg type='s' direction='in'/><arg type='s' direction='in'/>"
    "<arg type='s' direction='in'/><arg type='as' direction='in'/>"
    "<arg type='a{sv}' direction='in'/><arg type='i' direction='in'/>"
    "<arg type='u' direction='out'/></method></interface></node>";

static const char watcher_xml[] =
    "<node><interface name='org.kde.StatusNotifierWatcher'>"
    "<method name='RegisterStatusNotifierItem'><arg type='s' direction='in'/></method>"
    "<property name='IsStatusNotifierHostRegistered' type='b' access='read'/>"
    "</interface></node>";

static guint32 shown;
static GDBusConnection *bus; /* the test's bus, for NotificationClosed */

static void print_field(const char *text, const char *end)
{
    char *escaped = g_strescape(text, NULL);

    printf("%s%s", escaped, end);
    g_free(escaped);
}

static void on_method_call(GDBusConnection *connection, const char *sender, const char *path,
                           const char *interface, const char *method, GVariant *parameters,
                           GDBusMethodInvocation *invocation, gpointer data)
{
    const char *app_name, *icon, *summary, *body, *entry = "";
    GVariant *buttons, *hints;
    guint32 replaces;
    gint32 timeout;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)data;
    if (strcmp(method, "GetCapabilities") == 0) {
        const char *const capabilities[] = {"body", "body-markup", NULL};

        g_dbus_method_invocation_return_value(
            invocation, g_variant_new("(^as)", (const char *const *)capabilities));
        return;
    }
    g_variant_get(parameters, "(&su&s&s&s@as@a{sv}i)", &app_name, &replaces, &icon, &summary,
                  &body, &buttons, &hints, &timeout);
    g_variant_lookup(hints, "desktop-entry", "&s", &entry);
    print_field(app_name, "\t");
    print_field(summary, "\t");
    print_field(body, "\t");
    print_field(entry, "\n");
    fflush(stdout); /* before the answer, so that the test has it once the sender goes on */
    g_variant_unref(buttons);
    g_variant_unref(hints);
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(u)", ++shown));
}

/* The tray's watcher: it takes every icon, and a tray always shows them. */
static void on_watcher_call(GDBusConnection *connection, const char *sender, const char *path,
                            const char *interface, const char *method, GVariant *parameters,
                            GDBusMethodInvocation *invocation, gpointer data)
{
    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)method;
    (void)parameters;
    (void)data;
    g_dbus_method_invocation_return_value(invocation, NULL);
}

static GVariant *on_watcher_property(GDBusConnection *connection, const char *sender,
                                     const char *path, const char *interface,
                                     const char *property, GError **error, gpointer data)
{
    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)property;
    (void)error;
    (void)data;
    return g_variant_new_boolean(TRUE);
}

/* Registers the interface xml describes at path, with vtable: its registration, or 0. */
static guint serve(GDBusConnection *connection, const char *xml, const char *path,
                   const GDBusInterfaceVTable *vtable)
{
    GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(xml, NULL);
    GError *error = NULL;
    guint registration = g_dbus_connection_register_object(connection, path, info->interfaces[0],
                                                           vtable, NULL, NULL, &error);

    g_dbus_node_info_unref(info);
    if (registration == 0) {
        fprintf(stderr, "notifications: can't stand in at %s: %s\n", path, error->message);
        g_error_free(error);
    }
    return registration;
}

/* Owns name on the bus, not queueing for it. */
static gboolean own(GDBusConnection *connection, const char *name)
{
    GError *error = NULL;
    guint32 owned = 0;
    GVariant *reply = g_dbus_connection_call_sync(
        connection, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "RequestName", g_variant_new("(su)", name, 4 /* do not queue */), G_VARIANT_TYPE("(u)"),
        G_DBUS_CALL_FLAGS_NONE, -1, NULL, &error);

    if (reply != NULL) {
        g_variant_get(reply, "(u)", &owned);
        g_variant_unref(reply);
    }
    if (owned != 1) /* the primary owner */
        fprintf(stderr, "notifications: can't own %s: %s\n", name,
                error != NULL ? error->message : "another does");
    g_clear_error(&error);
    return owned == 1;
}

/* stdin ended, or had a line, which closes the last notification shown, as dismissed (2). */
static gboolean on_stdin(int fd, GIOCondition condition, gpointer loop)
{
    char buffer[64];
    ssize_t n;

    (void)condition;
    n = read(fd, buffer, sizeof buffer);
    if (n > 0) {
        for (ssize_t i = 0; i < n; i++) {
            if (buffer[i] == '\n')
                g_dbus_connection_emit_signal(bus, NULL, "/org/freedesktop/Notifications", NAME,
                                              "NotificationClosed",
                                              g_variant_new("(uu)", shown, 2), NULL);
        }
        g_dbus_connection_flush_sync(bus, NULL, NULL);
        return G_SOURCE_CONTINUE;
    }
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

int main(int argc, char **argv)
{
    static const GDBusInterfaceVTable vtable = {on_method_call, NULL, NULL, {0}};
    static const GDBusInterfaceVTable watcher_vtable = {on_watcher_call, on_watcher_property,
                                                        NULL, {0}};
    GDBusConnection *connection;
    GError *error = NULL;
    GMainLoop *loop;
    guint registration, watcher;

    if (argc != 2) {
        fprintf(stderr, "usage: %s BUS_ADDRESS\n", argv[0]);
        return 2;
    }
    connection = g_dbus_connection_new_for_address_sync(
        argv[1],
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
            G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
        NULL, NULL, &error);
    if (connection == NULL) {
        fprintf(stderr, "notifications: can't connect to the bus: %s\n", error->message);
        g_error_free(error);
        return 1;
    }
    registration = serve(connection, interface_xml, "/org/freedesktop/Notifications", &vtable);
    watcher = serve(connection, watcher_xml, "/StatusNotifierWatcher", &watcher_vtable);
    if (registration == 0 || watcher == 0 || !own(connection, NAME) || !own(connection, WATCHER)) {
        if (registration != 0)
            g_dbus_connection_unregister_object(connection, registration);
        if (watcher != 0)
            g_dbus_connection_unregister_object(connection, watcher);
        g_object_unref(connection);
        return 1;
    }
    bus = connection;
    printf("ready\n");
    fflush(stdout);
    loop = g_main_loop_new(NULL, FALSE);
    g_unix_fd_add(STDIN_FILENO, G_IO_IN | G_IO_HUP | G_IO_ERR, on_stdin, loop);
    g_main_loop_run(loop);
    g_main_loop_unref(loop);
    g_dbus_connection_unregister_object(connection, registration);
    g_dbus_connection_unregister_object(connection, watcher);
    g_dbus_connection_close_sync(connection, NULL, NULL);
    g_object_unref(connection);
    return 0;
}
