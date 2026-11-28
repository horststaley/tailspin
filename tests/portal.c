#include "portal.h"

#include <stdio.h>
#include <string.h>

#include "bus.h"

#define PATH "/org/freedesktop/portal/desktop"
#define INTERFACE "org.freedesktop.portal.Notification"

static void forget(TestPortal *p)
{
    g_clear_pointer(&p->id, g_free);
    g_clear_pointer(&p->title, g_free);
    g_clear_pointer(&p->body, g_free);
    g_clear_pointer(&p->action, g_free);
    g_clear_pointer(&p->target, g_free);
    g_clear_pointer(&p->keys, g_strfreev);
}

static void on_call(GDBusConnection *connection, const char *sender, const char *path,
                    const char *interface, const char *method, GVariant *parameters,
                    GDBusMethodInvocation *invocation, gpointer data)
{
    TestPortal *p = data;
    GVariant *notification;
    GVariantIter iter;
    GPtrArray *keys;
    const char *id, *key;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    if (strcmp(method, "AddNotification") != 0) { /* RemoveNotification */
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    p->added++;
    p->got = TRUE;
    if (p->refuses) {
        g_dbus_method_invocation_return_dbus_error(invocation,
                                                   "org.freedesktop.portal.Error.NotAllowed",
                                                   "Showing notifications is not allowed");
        return;
    }
    forget(p);
    g_variant_get(parameters, "(&s@a{sv})", &id, &notification);
    p->id = g_strdup(id);
    g_variant_lookup(notification, "title", "s", &p->title);
    g_variant_lookup(notification, "body", "s", &p->body);
    g_variant_lookup(notification, "default-action", "s", &p->action);
    g_variant_lookup(notification, "default-action-target", "s", &p->target);
    keys = g_ptr_array_new();
    g_variant_iter_init(&iter, notification);
    while (g_variant_iter_next(&iter, "{&s*}", &key, NULL))
        g_ptr_array_add(keys, g_strdup(key));
    g_ptr_array_add(keys, NULL);
    p->keys = (char **)g_ptr_array_free(keys, FALSE);
    g_variant_unref(notification);
    g_dbus_method_invocation_return_value(invocation, NULL);
}

static GVariant *on_get_property(GDBusConnection *connection, const char *sender, const char *path,
                                 const char *interface, const char *property, GError **error,
                                 gpointer data)
{
    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)property;
    (void)error;
    (void)data;
    return g_variant_new_uint32(1); /* version, its one property */
}

gboolean test_portal_start(TestPortal *p, const char *suite, const char *address)
{
    static const char xml[] =
        "<node><interface name='" INTERFACE "'>"
        "<method name='AddNotification'>"
        "<arg type='s' direction='in'/><arg type='a{sv}' direction='in'/></method>"
        "<method name='RemoveNotification'><arg type='s' direction='in'/></method>"
        "<signal name='ActionInvoked'><arg type='s'/><arg type='s'/><arg type='av'/></signal>"
        "<property name='version' type='u' access='read'/>"
        "</interface></node>";
    static const GDBusInterfaceVTable vtable = {on_call, on_get_property, NULL, {0}};
    GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(xml, NULL);
    GError *error = NULL;
    GVariant *reply;
    guint32 owned = 0;

    memset(p, 0, sizeof *p);
    p->connection = test_bus_connect(suite, address);
    if (p->connection != NULL)
        p->registration = g_dbus_connection_register_object(p->connection, PATH,
                                                            info->interfaces[0], &vtable, p, NULL,
                                                            &error);
    g_dbus_node_info_unref(info);
    if (p->connection != NULL && p->registration == 0) {
        fprintf(stderr, "%s: the portal's object: %s\n", suite, error->message);
        g_error_free(error);
    }
    if (p->registration == 0)
        return FALSE;
    reply = g_dbus_connection_call_sync(
        p->connection, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "RequestName", g_variant_new("(su)", "org.freedesktop.portal.Desktop", 4 /* don't queue */),
        G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, &error);
    if (reply == NULL) {
        fprintf(stderr, "%s: the portal's name: %s\n", suite, error->message);
        g_error_free(error);
        return FALSE;
    }
    g_variant_get(reply, "(u)", &owned);
    g_variant_unref(reply);
    return owned == 1; /* the primary owner */
}

void test_portal_stop(TestPortal *p)
{
    if (p->registration != 0)
        g_dbus_connection_unregister_object(p->connection, p->registration);
    if (p->connection != NULL)
        g_dbus_connection_close_sync(p->connection, NULL, NULL);
    g_clear_object(&p->connection);
    forget(p);
    memset(p, 0, sizeof *p);
}
