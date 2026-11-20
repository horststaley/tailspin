/*
 * Stands in for the desktop's notification server on a test's own bus, as the
 * window's test needs, as tests/actions_test.c's Notifications does within that
 * test: owns org.freedesktop.Notifications there, says it reads markup in
 * bodies, and writes each notification it's asked to show to stdout, a line
 * each: its application's name, summary, body and desktop-entry hint,
 * tab-separated, each escaped as a C string is. It writes "ready" first, once
 * it owns the name, and ends once stdin does.
 * Run as `notifications BUS_ADDRESS`.
 */
#include <gio/gio.h>
#include <glib-unix.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define NAME "org.freedesktop.Notifications"

static const char interface_xml[] =
    "<node><interface name='org.freedesktop.Notifications'>"
    "<method name='GetCapabilities'><arg type='as' direction='out'/></method>"
    "<method name='Notify'>"
    "<arg type='s' direction='in'/><arg type='u' direction='in'/>"
    "<arg type='s' direction='in'/><arg type='s' direction='in'/>"
    "<arg type='s' direction='in'/><arg type='as' direction='in'/>"
    "<arg type='a{sv}' direction='in'/><arg type='i' direction='in'/>"
    "<arg type='u' direction='out'/></method></interface></node>";

static guint32 shown;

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

/* stdin ended, or had something to read, which the test never sends. */
static gboolean on_stdin(int fd, GIOCondition condition, gpointer loop)
{
    char buffer[64];

    (void)condition;
    if (read(fd, buffer, sizeof buffer) > 0)
        return G_SOURCE_CONTINUE;
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

int main(int argc, char **argv)
{
    static const GDBusInterfaceVTable vtable = {on_method_call, NULL, NULL, {0}};
    GDBusConnection *connection;
    GDBusNodeInfo *info;
    GError *error = NULL;
    GMainLoop *loop;
    GVariant *reply;
    guint32 owned = 0;
    guint registration;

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
    info = g_dbus_node_info_new_for_xml(interface_xml, NULL);
    registration = g_dbus_connection_register_object(connection, "/org/freedesktop/Notifications",
                                                     info->interfaces[0], &vtable, NULL, NULL,
                                                     &error);
    g_dbus_node_info_unref(info);
    if (registration == 0) {
        fprintf(stderr, "notifications: can't stand in for the server: %s\n", error->message);
        g_error_free(error);
        g_object_unref(connection);
        return 1;
    }
    reply = g_dbus_connection_call_sync(connection, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                        "org.freedesktop.DBus", "RequestName",
                                        g_variant_new("(su)", NAME, 4 /* do not queue */),
                                        G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL,
                                        &error);
    if (reply != NULL) {
        g_variant_get(reply, "(u)", &owned);
        g_variant_unref(reply);
    }
    if (owned != 1) { /* the primary owner */
        fprintf(stderr, "notifications: can't own %s: %s\n", NAME,
                error != NULL ? error->message : "another does");
        g_clear_error(&error);
        g_dbus_connection_unregister_object(connection, registration);
        g_object_unref(connection);
        return 1;
    }
    printf("ready\n");
    fflush(stdout);
    loop = g_main_loop_new(NULL, FALSE);
    g_unix_fd_add(STDIN_FILENO, G_IO_IN | G_IO_HUP | G_IO_ERR, on_stdin, loop);
    g_main_loop_run(loop);
    g_main_loop_unref(loop);
    g_dbus_connection_unregister_object(connection, registration);
    g_dbus_connection_close_sync(connection, NULL, NULL);
    g_object_unref(connection);
    return 0;
}
