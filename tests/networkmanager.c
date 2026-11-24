#include "networkmanager.h"

#include <stdio.h>
#include <string.h>

#include "bus.h"

#define NM_NAME "org.freedesktop.NetworkManager"
#define NM_PATH "/org/freedesktop/NetworkManager"
#define SETTINGS_PATH "/org/freedesktop/NetworkManager/Settings"
#define SETTINGS_IFACE "org.freedesktop.NetworkManager.Settings"
#define CONNECTION_IFACE "org.freedesktop.NetworkManager.Settings.Connection"
#define ACTIVATED 2

static const char manager_xml[] =
    "<node><interface name='org.freedesktop.NetworkManager'>"
    "<property name='PrimaryConnection' type='o' access='read'/>"
    "<property name='ActiveConnections' type='ao' access='read'/>"
    "</interface></node>";
static const char settings_xml[] =
    "<node><interface name='org.freedesktop.NetworkManager.Settings'>"
    "<method name='ListConnections'><arg type='ao' direction='out'/></method>"
    "<signal name='NewConnection'><arg type='o'/></signal>"
    "<signal name='ConnectionRemoved'><arg type='o'/></signal>"
    "</interface></node>";
static const char connection_xml[] =
    "<node><interface name='org.freedesktop.NetworkManager.Settings.Connection'>"
    "<method name='GetSettings'><arg type='a{sa{sv}}' direction='out'/></method>"
    "<signal name='Updated'/>"
    "</interface></node>";
static const char active_xml[] =
    "<node><interface name='org.freedesktop.NetworkManager.Connection.Active'>"
    "<property name='Connection' type='o' access='read'/>"
    "<property name='Id' type='s' access='read'/>"
    "<property name='Uuid' type='s' access='read'/>"
    "<property name='Type' type='s' access='read'/>"
    "<property name='State' type='u' access='read'/>"
    "<signal name='StateChanged'><arg type='u'/><arg type='u'/></signal>"
    "</interface></node>";

typedef struct {
    guint number;
    char *path;
    char *id, *uuid, *type, *mode; /* mode NULL for none given */
    GBytes *ssid;                  /* a Wi-Fi network's, else NULL */
    guint registration;
} Connection;

typedef struct {
    FakeNM *nm;
    guint connection; /* the one it activates, by number */
    guint32 state;
    char *path;
    guint registration;
} Active;

struct _FakeNM {
    GDBusConnection *bus;
    GDBusNodeInfo *manager_info, *settings_info, *connection_info, *active_info;
    guint manager, settings; /* their registrations */
    GPtrArray *connections;  /* of Connection */
    GPtrArray *active;       /* of Active, the primary first */
    guint next_connection, next_active;
    gboolean no_primary; /* the primary is "/", though connections are active */
};

static Connection *find_connection(FakeNM *nm, guint number)
{
    for (guint i = 0; i < nm->connections->len; i++) {
        Connection *c = g_ptr_array_index(nm->connections, i);

        if (c->number == number)
            return c;
    }
    return NULL;
}

static Connection *connection_at(FakeNM *nm, const char *path)
{
    for (guint i = 0; i < nm->connections->len; i++) {
        Connection *c = g_ptr_array_index(nm->connections, i);

        if (strcmp(c->path, path) == 0)
            return c;
    }
    return NULL;
}

/* ---- What it serves ---- */

static GVariant *active_paths(FakeNM *nm)
{
    GVariantBuilder paths;

    g_variant_builder_init(&paths, G_VARIANT_TYPE("ao"));
    for (guint i = 0; i < nm->active->len; i++)
        g_variant_builder_add(&paths, "o", ((Active *)g_ptr_array_index(nm->active, i))->path);
    return g_variant_builder_end(&paths);
}

static GVariant *primary_path(FakeNM *nm)
{
    return g_variant_new_object_path(nm->active->len > 0 && !nm->no_primary
                                         ? ((Active *)g_ptr_array_index(nm->active, 0))->path
                                         : "/");
}

static GVariant *get_manager_property(GDBusConnection *connection, const char *sender,
                                      const char *path, const char *interface,
                                      const char *property, GError **error, gpointer data)
{
    FakeNM *nm = data;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)error;
    return strcmp(property, "PrimaryConnection") == 0 ? primary_path(nm) : active_paths(nm);
}

static void on_settings_call(GDBusConnection *connection, const char *sender, const char *path,
                             const char *interface, const char *method, GVariant *parameters,
                             GDBusMethodInvocation *invocation, gpointer data)
{
    FakeNM *nm = data;
    GVariantBuilder paths;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)method;
    (void)parameters;
    g_variant_builder_init(&paths, G_VARIANT_TYPE("ao"));
    for (guint i = 0; i < nm->connections->len; i++)
        g_variant_builder_add(&paths, "o",
                              ((Connection *)g_ptr_array_index(nm->connections, i))->path);
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(ao)", &paths));
}

static void on_connection_call(GDBusConnection *connection, const char *sender, const char *path,
                               const char *interface, const char *method, GVariant *parameters,
                               GDBusMethodInvocation *invocation, gpointer data)
{
    Connection *c = connection_at(data, path);
    GVariantBuilder settings, group;

    (void)connection;
    (void)sender;
    (void)interface;
    (void)method;
    (void)parameters;
    if (c == NULL) {
        g_dbus_method_invocation_return_dbus_error(
            invocation, "org.freedesktop.NetworkManager.Settings.Connection.Failed", "gone");
        return;
    }
    g_variant_builder_init(&settings, G_VARIANT_TYPE("a{sa{sv}}"));
    g_variant_builder_init(&group, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&group, "{sv}", "id", g_variant_new_string(c->id));
    g_variant_builder_add(&group, "{sv}", "uuid", g_variant_new_string(c->uuid));
    g_variant_builder_add(&group, "{sv}", "type", g_variant_new_string(c->type));
    g_variant_builder_add(&settings, "{sa{sv}}", "connection", &group);
    if (c->ssid != NULL) {
        gsize len;
        gconstpointer bytes = g_bytes_get_data(c->ssid, &len);

        g_variant_builder_init(&group, G_VARIANT_TYPE_VARDICT);
        g_variant_builder_add(&group, "{sv}", "ssid",
                              g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, bytes, len, 1));
        if (c->mode != NULL)
            g_variant_builder_add(&group, "{sv}", "mode", g_variant_new_string(c->mode));
        g_variant_builder_add(&settings, "{sa{sv}}", "802-11-wireless", &group);
    }
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(a{sa{sv}})", &settings));
}

static GVariant *get_active_property(GDBusConnection *connection, const char *sender,
                                     const char *path, const char *interface,
                                     const char *property, GError **error, gpointer data)
{
    Active *a = data;
    Connection *c = find_connection(a->nm, a->connection);

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)error;
    if (strcmp(property, "State") == 0)
        return g_variant_new_uint32(a->state);
    if (strcmp(property, "Connection") == 0)
        return g_variant_new_object_path(c != NULL ? c->path : "/");
    if (c == NULL)
        return g_variant_new_string("");
    if (strcmp(property, "Id") == 0)
        return g_variant_new_string(c->id);
    if (strcmp(property, "Uuid") == 0)
        return g_variant_new_string(c->uuid);
    return g_variant_new_string(c->type);
}

/* Serves the interface info has at path: its registration, or 0, saying why. */
static guint serve(GDBusConnection *bus, GDBusNodeInfo *info, const char *path,
                   const GDBusInterfaceVTable *vtable, gpointer data)
{
    GError *error = NULL;
    guint registration =
        g_dbus_connection_register_object(bus, path, info->interfaces[0], vtable, data, NULL, &error);

    if (registration == 0) {
        fprintf(stderr, "networkmanager: can't serve %s: %s\n", path, error->message);
        g_error_free(error);
    }
    return registration;
}

/* ---- Changing it ---- */

static void emit(FakeNM *nm, const char *path, const char *interface, const char *signal,
                 GVariant *parameters)
{
    g_dbus_connection_emit_signal(nm->bus, NULL, path, interface, signal, parameters, NULL);
}

static guint add(FakeNM *nm, const char *id, const char *uuid, const char *type, GBytes *ssid,
                 const char *mode)
{
    static const GDBusInterfaceVTable vtable = {on_connection_call, NULL, NULL, {0}};
    Connection *c = g_new0(Connection, 1);

    c->number = ++nm->next_connection;
    c->path = g_strdup_printf(SETTINGS_PATH "/%u", c->number);
    c->id = g_strdup(id);
    c->uuid = uuid != NULL ? g_strdup(uuid) : g_strdup_printf("uuid-%u", c->number);
    c->type = g_strdup(type);
    c->mode = g_strdup(mode);
    c->ssid = ssid;
    c->registration = serve(nm->bus, nm->connection_info, c->path, &vtable, nm);
    g_ptr_array_add(nm->connections, c);
    emit(nm, SETTINGS_PATH, SETTINGS_IFACE, "NewConnection", g_variant_new("(o)", c->path));
    return c->number;
}

guint fake_nm_add_wifi(FakeNM *nm, const char *id, const void *ssid, gsize len, const char *mode)
{
    return add(nm, id, NULL, "802-11-wireless", g_bytes_new(ssid, len), mode);
}

guint fake_nm_add_wired(FakeNM *nm, const char *id, const char *uuid)
{
    return add(nm, id, uuid, "802-3-ethernet", NULL, NULL);
}

guint fake_nm_add_other(FakeNM *nm, const char *id, const char *type)
{
    return add(nm, id, NULL, type, NULL, NULL);
}

void fake_nm_rename(FakeNM *nm, guint connection, const char *id)
{
    Connection *c = find_connection(nm, connection);

    g_free(c->id);
    c->id = g_strdup(id);
    emit(nm, c->path, CONNECTION_IFACE, "Updated", NULL);
}

static void connection_free(gpointer data)
{
    Connection *c = data;

    g_free(c->path);
    g_free(c->id);
    g_free(c->uuid);
    g_free(c->type);
    g_free(c->mode);
    if (c->ssid != NULL)
        g_bytes_unref(c->ssid);
    g_free(c);
}

void fake_nm_remove(FakeNM *nm, guint connection)
{
    Connection *c = find_connection(nm, connection);

    emit(nm, SETTINGS_PATH, SETTINGS_IFACE, "ConnectionRemoved", g_variant_new("(o)", c->path));
    g_dbus_connection_unregister_object(nm->bus, c->registration);
    g_ptr_array_remove(nm->connections, c);
}

static void active_free(gpointer data)
{
    Active *a = data;

    g_dbus_connection_unregister_object(a->nm->bus, a->registration);
    g_free(a->path);
    g_free(a);
}

void fake_nm_announce(FakeNM *nm)
{
    GVariantBuilder changed;

    g_variant_builder_init(&changed, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&changed, "{sv}", "PrimaryConnection", primary_path(nm));
    g_variant_builder_add(&changed, "{sv}", "ActiveConnections", active_paths(nm));
    emit(nm, NM_PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged",
         g_variant_new("(sa{sv}as)", NM_NAME, &changed, NULL));
}

void fake_nm_set_active(FakeNM *nm, const guint *connections, const guint32 *states, gsize n)
{
    static const GDBusInterfaceVTable vtable = {NULL, get_active_property, NULL, {0}};
    GPtrArray *active = g_ptr_array_new_with_free_func(active_free);

    for (gsize i = 0; i < n; i++) {
        Active *a = NULL;

        /* Kept while it stays active. */
        for (guint j = 0; j < nm->active->len && a == NULL; j++) {
            Active *before = g_ptr_array_index(nm->active, j);

            if (before->connection == connections[i])
                a = g_ptr_array_steal_index(nm->active, j);
        }
        if (a == NULL) {
            a = g_new0(Active, 1);
            a->nm = nm;
            a->connection = connections[i];
            a->path = g_strdup_printf(NM_PATH "/ActiveConnection/%u", ++nm->next_active);
            a->registration = serve(nm->bus, nm->active_info, a->path, &vtable, a);
        }
        a->state = states != NULL ? states[i] : ACTIVATED;
        g_ptr_array_add(active, a);
    }
    g_ptr_array_unref(nm->active);
    nm->active = active;
    fake_nm_announce(nm);
}

void fake_nm_set_state(FakeNM *nm, guint connection, guint32 state)
{
    for (guint i = 0; i < nm->active->len; i++) {
        Active *a = g_ptr_array_index(nm->active, i);

        if (a->connection == connection) {
            a->state = state;
            emit(nm, a->path, "org.freedesktop.NetworkManager.Connection.Active", "StateChanged",
                 g_variant_new("(uu)", state, 0));
        }
    }
}

void fake_nm_set_primary(FakeNM *nm, gboolean primary)
{
    nm->no_primary = !primary;
    fake_nm_announce(nm);
}

void fake_nm_flush(FakeNM *nm)
{
    g_dbus_connection_flush_sync(nm->bus, NULL, NULL);
}

/* ---- Starting and stopping ---- */

static gboolean name_call(GDBusConnection *bus, const char *method, GVariant *parameters,
                          guint32 *result)
{
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                                  "org.freedesktop.DBus", method, parameters,
                                                  G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE,
                                                  -1, NULL, &error);

    if (reply == NULL) {
        fprintf(stderr, "networkmanager: %s failed: %s\n", method, error->message);
        g_error_free(error);
        return FALSE;
    }
    g_variant_get(reply, "(u)", result);
    g_variant_unref(reply);
    return TRUE;
}

FakeNM *fake_nm_new(const char *address)
{
    static const GDBusInterfaceVTable manager_vtable = {NULL, get_manager_property, NULL, {0}};
    static const GDBusInterfaceVTable settings_vtable = {on_settings_call, NULL, NULL, {0}};
    GDBusConnection *bus = test_bus_connect("networkmanager", address);
    FakeNM *nm;
    guint32 owned = 0;

    if (bus == NULL)
        return NULL;
    nm = g_new0(FakeNM, 1);
    nm->bus = bus;
    nm->connections = g_ptr_array_new_with_free_func(connection_free);
    nm->active = g_ptr_array_new_with_free_func(active_free);
    nm->manager_info = g_dbus_node_info_new_for_xml(manager_xml, NULL);
    nm->settings_info = g_dbus_node_info_new_for_xml(settings_xml, NULL);
    nm->connection_info = g_dbus_node_info_new_for_xml(connection_xml, NULL);
    nm->active_info = g_dbus_node_info_new_for_xml(active_xml, NULL);
    nm->manager = serve(bus, nm->manager_info, NM_PATH, &manager_vtable, nm);
    nm->settings = serve(bus, nm->settings_info, SETTINGS_PATH, &settings_vtable, nm);
    if (nm->manager == 0 || nm->settings == 0 ||
        !name_call(bus, "RequestName", g_variant_new("(su)", NM_NAME, 4 /* don't queue */), &owned) ||
        owned != 1 /* the primary owner */) {
        if (owned != 1)
            fprintf(stderr, "networkmanager: can't own %s\n", NM_NAME);
        fake_nm_free(nm);
        return NULL;
    }
    return nm;
}

void fake_nm_free(FakeNM *nm)
{
    guint32 released;

    if (nm == NULL)
        return;
    name_call(nm->bus, "ReleaseName", g_variant_new("(s)", NM_NAME), &released);
    g_ptr_array_unref(nm->active);
    for (guint i = 0; i < nm->connections->len; i++)
        g_dbus_connection_unregister_object(
            nm->bus, ((Connection *)g_ptr_array_index(nm->connections, i))->registration);
    g_ptr_array_unref(nm->connections);
    if (nm->manager != 0)
        g_dbus_connection_unregister_object(nm->bus, nm->manager);
    if (nm->settings != 0)
        g_dbus_connection_unregister_object(nm->bus, nm->settings);
    g_dbus_node_info_unref(nm->manager_info);
    g_dbus_node_info_unref(nm->settings_info);
    g_dbus_node_info_unref(nm->connection_info);
    g_dbus_node_info_unref(nm->active_info);
    g_dbus_connection_close_sync(nm->bus, NULL, NULL);
    g_object_unref(nm->bus);
    g_free(nm);
}
