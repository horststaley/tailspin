#include "ui/tray.h"

#include <string.h>
#include <unistd.h>

#include "ui/dbusmenu.h"

#define ITEM_PATH "/StatusNotifierItem"
#define ITEM_INTERFACE "org.kde.StatusNotifierItem"
#define MENU_PATH "/MenuBar"
#define WATCHER_NAME "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH "/StatusNotifierWatcher"
#define WATCHER_INTERFACE "org.kde.StatusNotifierWatcher"

static const char introspection_xml[] =
    "<node>"
    "  <interface name='org.kde.StatusNotifierItem'>"
    "    <property name='Category' type='s' access='read'/>"
    "    <property name='Id' type='s' access='read'/>"
    "    <property name='Title' type='s' access='read'/>"
    "    <property name='Status' type='s' access='read'/>"
    "    <property name='WindowId' type='i' access='read'/>"
    "    <property name='IconName' type='s' access='read'/>"
    "    <property name='IconPixmap' type='a(iiay)' access='read'/>"
    "    <property name='OverlayIconName' type='s' access='read'/>"
    "    <property name='OverlayIconPixmap' type='a(iiay)' access='read'/>"
    "    <property name='AttentionIconName' type='s' access='read'/>"
    "    <property name='AttentionIconPixmap' type='a(iiay)' access='read'/>"
    "    <property name='AttentionMovieName' type='s' access='read'/>"
    "    <property name='IconThemePath' type='s' access='read'/>"
    "    <property name='ToolTip' type='(sa(iiay)ss)' access='read'/>"
    "    <property name='ItemIsMenu' type='b' access='read'/>"
    "    <property name='Menu' type='o' access='read'/>"
    "    <method name='ContextMenu'>"
    "      <arg name='x' type='i' direction='in'/>"
    "      <arg name='y' type='i' direction='in'/>"
    "    </method>"
    "    <method name='Activate'>"
    "      <arg name='x' type='i' direction='in'/>"
    "      <arg name='y' type='i' direction='in'/>"
    "    </method>"
    "    <method name='SecondaryActivate'>"
    "      <arg name='x' type='i' direction='in'/>"
    "      <arg name='y' type='i' direction='in'/>"
    "    </method>"
    "    <method name='Scroll'>"
    "      <arg name='delta' type='i' direction='in'/>"
    "      <arg name='orientation' type='s' direction='in'/>"
    "    </method>"
    "    <method name='ProvideXdgActivationToken'>"
    "      <arg name='token' type='s' direction='in'/>"
    "    </method>"
    "    <signal name='NewTitle'/>"
    "    <signal name='NewIcon'/>"
    "    <signal name='NewAttentionIcon'/>"
    "    <signal name='NewOverlayIcon'/>"
    "    <signal name='NewToolTip'/>"
    "    <signal name='NewStatus'>"
    "      <arg name='status' type='s'/>"
    "    </signal>"
    "  </interface>"
    "</node>";

struct _TsTray {
    GDBusConnection *connection;
    gboolean own_connection; /* made for it alone: see ts_tray_new_for_address */
    char *id;
    char *title;
    TsDbusMenu *menu;
    TsTrayCallbacks callbacks;
    gpointer data;
    guint registration;
    char *bus_name; /* the name it's known by: org.kde.StatusNotifierItem-PID-N, or its unique one */
    guint own_id;
    gboolean name_owned;
    guint watch_id;
    char *watcher;          /* the watcher's unique name, while one is on the bus */
    guint host_signals[2];  /* the watcher's signals that a tray came or went */
    GCancellable *cancellable; /* the calls to the watcher in flight */
    gboolean registering;
    gboolean registered; /* the watcher took the icon */
    gboolean host;       /* the watcher has a tray to show it in */
    ts_tray_state state;
    ts_tray_icon icon;
    GVariant *pixmaps[TS_TRAY_ICON_COUNT]; /* each icon's, drawn when first asked for */
    char *text;
    char *token;      /* the activation token the tray gave for the next click, or NULL */
    /* when it came, or the last click in the menu since, in monotonic microseconds */
    gint64 token_time;
};

static void update_state(TsTray *tray)
{
    ts_tray_state state = tray->registered && tray->host ? TS_TRAY_SHOWN : TS_TRAY_HIDDEN;

    if (state == tray->state)
        return;
    tray->state = state;
    if (tray->callbacks.state_changed != NULL)
        tray->callbacks.state_changed(tray->data);
}

static void on_host_read(GObject *source, GAsyncResult *result, gpointer data)
{
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    TsTray *tray = data;
    GVariant *value;

    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        g_error_free(error); /* the tray may be gone */
        return;
    }
    if (reply != NULL) {
        g_variant_get(reply, "(v)", &value);
        /* A watcher without the property is taken to show its icons. */
        tray->host = !g_variant_is_of_type(value, G_VARIANT_TYPE_BOOLEAN) ||
                     g_variant_get_boolean(value);
        g_variant_unref(value);
        g_variant_unref(reply);
    } else {
        tray->host = TRUE;
        g_error_free(error);
    }
    update_state(tray);
}

/* Asks the watcher whether a tray shows what it took. */
static void read_host(TsTray *tray)
{
    g_dbus_connection_call(tray->connection, tray->watcher, WATCHER_PATH,
                           "org.freedesktop.DBus.Properties", "Get",
                           g_variant_new("(ss)", WATCHER_INTERFACE, "IsStatusNotifierHostRegistered"),
                           G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, -1, tray->cancellable,
                           on_host_read, tray);
}

static void on_registered(GObject *source, GAsyncResult *result, gpointer data)
{
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    TsTray *tray = data;

    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        g_error_free(error);
        return;
    }
    tray->registering = FALSE;
    if (reply == NULL) {
        g_message("The tray didn't take Tailspin's icon: %s", error->message);
        g_error_free(error);
        tray->registered = FALSE;
        update_state(tray);
        return;
    }
    g_variant_unref(reply);
    tray->registered = TRUE;
    read_host(tray);
}

/* Registers the icon once it has its name and a watcher is on the bus. */
static void try_register(TsTray *tray)
{
    if (!tray->name_owned || tray->watcher == NULL || tray->registering || tray->registered)
        return;
    tray->registering = TRUE;
    g_dbus_connection_call(tray->connection, tray->watcher, WATCHER_PATH, WATCHER_INTERFACE,
                           "RegisterStatusNotifierItem", g_variant_new("(s)", tray->bus_name),
                           NULL, G_DBUS_CALL_FLAGS_NONE, -1, tray->cancellable, on_registered,
                           tray);
}

static void on_name_acquired(GDBusConnection *connection, const char *name, gpointer data)
{
    TsTray *tray = data;

    (void)connection;
    (void)name;
    tray->name_owned = TRUE;
    try_register(tray);
}

static void on_name_lost(GDBusConnection *connection, const char *name, gpointer data)
{
    TsTray *tray = data;

    (void)connection;
    (void)name;
    tray->name_owned = FALSE;
    tray->registered = FALSE;
    update_state(tray);
}

static void on_host_signal(GDBusConnection *connection, const char *sender, const char *path,
                           const char *interface, const char *signal, GVariant *parameters,
                           gpointer data)
{
    TsTray *tray = data;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)signal;
    (void)parameters;
    if (tray->registered)
        read_host(tray);
}

static void forget_watcher(TsTray *tray)
{
    for (size_t i = 0; i < G_N_ELEMENTS(tray->host_signals); i++) {
        if (tray->host_signals[i] != 0)
            g_dbus_connection_signal_unsubscribe(tray->connection, tray->host_signals[i]);
        tray->host_signals[i] = 0;
    }
    g_clear_pointer(&tray->watcher, g_free);
    /* What was asked of that watcher no longer matters. */
    g_cancellable_cancel(tray->cancellable);
    g_object_unref(tray->cancellable);
    tray->cancellable = g_cancellable_new();
    tray->registering = FALSE;
    tray->registered = FALSE;
    tray->host = FALSE;
}

static void on_watcher_appeared(GDBusConnection *connection, const char *name,
                                const char *owner, gpointer data)
{
    static const char *const signals[] = {"StatusNotifierHostRegistered",
                                          "StatusNotifierHostUnregistered"};
    TsTray *tray = data;

    (void)name;
    forget_watcher(tray);
    tray->watcher = g_strdup(owner);
    for (size_t i = 0; i < G_N_ELEMENTS(signals); i++)
        tray->host_signals[i] = g_dbus_connection_signal_subscribe(
            connection, owner, WATCHER_INTERFACE, signals[i], WATCHER_PATH, NULL,
            G_DBUS_SIGNAL_FLAGS_NONE, on_host_signal, tray, NULL);
    try_register(tray);
}

static void on_watcher_vanished(GDBusConnection *connection, const char *name, gpointer data)
{
    TsTray *tray = data;

    (void)connection;
    (void)name;
    forget_watcher(tray);
    update_state(tray);
}

static void on_method_call(GDBusConnection *connection, const char *sender,
                           const char *object_path, const char *interface_name,
                           const char *method_name, GVariant *parameters,
                           GDBusMethodInvocation *invocation, gpointer data)
{
    TsTray *tray = data;

    (void)connection;
    (void)sender;
    (void)object_path;
    (void)interface_name;
    if (strcmp(method_name, "ProvideXdgActivationToken") == 0) {
        g_free(tray->token);
        g_variant_get(parameters, "(s)", &tray->token);
        tray->token_time = g_get_monotonic_time();
        if (tray->token[0] == '\0') /* as KDE's sends on X11, where it has none */
            g_clear_pointer(&tray->token, g_free);
    } else if (strcmp(method_name, "Activate") == 0) {
        char *token = ts_tray_take_token(tray);

        /* Answers first, as the window the callback raises may keep the main loop busy. */
        g_dbus_method_invocation_return_value(invocation, NULL);
        if (tray->callbacks.activate != NULL)
            tray->callbacks.activate(token, tray->data);
        g_free(token);
        return;
    }
    /* ContextMenu, SecondaryActivate and Scroll do nothing: the tray shows the
     * menu itself, and the icon has nothing else to do. */
    g_dbus_method_invocation_return_value(invocation, NULL);
}

static GVariant *pixmaps(TsTray *tray, ts_tray_icon icon)
{
    if (tray->pixmaps[icon] == NULL)
        tray->pixmaps[icon] = g_variant_ref_sink(ts_tray_icon_pixmaps(icon));
    return g_variant_ref(tray->pixmaps[icon]);
}

static GVariant *no_pixmaps(void)
{
    return g_variant_new_array(G_VARIANT_TYPE("(iiay)"), NULL, 0);
}

static GVariant *on_get_property(GDBusConnection *connection, const char *sender,
                                 const char *object_path, const char *interface_name,
                                 const char *property_name, GError **error, gpointer data)
{
    TsTray *tray = data;

    (void)connection;
    (void)sender;
    (void)object_path;
    (void)interface_name;
    if (strcmp(property_name, "Category") == 0)
        return g_variant_new_string("ApplicationStatus");
    if (strcmp(property_name, "Id") == 0)
        return g_variant_new_string(tray->id);
    if (strcmp(property_name, "Title") == 0)
        return g_variant_new_string(tray->title);
    if (strcmp(property_name, "Status") == 0)
        return g_variant_new_string("Active");
    if (strcmp(property_name, "WindowId") == 0)
        return g_variant_new_int32(0);
    if (strcmp(property_name, "IconPixmap") == 0)
        return pixmaps(tray, tray->icon);
    if (strcmp(property_name, "OverlayIconPixmap") == 0 ||
        strcmp(property_name, "AttentionIconPixmap") == 0)
        return no_pixmaps();
    /* No icons by name: the tray draws the pixmaps, the same on every desktop. */
    if (strcmp(property_name, "IconName") == 0 || strcmp(property_name, "OverlayIconName") == 0 ||
        strcmp(property_name, "AttentionIconName") == 0 ||
        strcmp(property_name, "AttentionMovieName") == 0 ||
        strcmp(property_name, "IconThemePath") == 0)
        return g_variant_new_string("");
    if (strcmp(property_name, "ToolTip") == 0)
        return g_variant_new("(s@a(iiay)ss)", "", no_pixmaps(), tray->title, tray->text);
    if (strcmp(property_name, "ItemIsMenu") == 0)
        return g_variant_new_boolean(FALSE);
    if (strcmp(property_name, "Menu") == 0)
        return g_variant_new_object_path(MENU_PATH);
    g_set_error(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_PROPERTY, "No property %s",
                property_name);
    return NULL;
}

static void emit(TsTray *tray, const char *signal)
{
    if (tray->registration != 0)
        g_dbus_connection_emit_signal(tray->connection, NULL, ITEM_PATH, ITEM_INTERFACE, signal,
                                      NULL, NULL);
}

/* A token KDE's tray gave as it opened the menu is for the item clicked in it. */
static void on_menu_click(gpointer data)
{
    TsTray *tray = data;

    tray->token_time = g_get_monotonic_time();
}

TsTray *ts_tray_new(GDBusConnection *connection, const char *id, const char *title,
                    GMenuModel *menu, GActionGroup *app, GActionGroup *win, gboolean named,
                    const TsTrayCallbacks *callbacks, gpointer data)
{
    static const GDBusInterfaceVTable vtable = {on_method_call, on_get_property, NULL, {0}};
    static guint count;
    TsTray *tray = g_new0(TsTray, 1);
    GDBusNodeInfo *info;
    GError *error = NULL;

    tray->connection = g_object_ref(connection);
    tray->id = g_strdup(id);
    tray->title = g_strdup(title);
    tray->text = g_strdup("");
    tray->callbacks = *callbacks;
    tray->data = data;
    tray->cancellable = g_cancellable_new();
    tray->menu = ts_dbus_menu_new(menu, app, win);
    ts_dbus_menu_set_click_func(tray->menu, on_menu_click, tray);
    info = g_dbus_node_info_new_for_xml(introspection_xml, NULL);
    if (!ts_dbus_menu_export(tray->menu, connection, MENU_PATH, &error) ||
        (tray->registration = g_dbus_connection_register_object(
             connection, ITEM_PATH, info->interfaces[0], &vtable, tray, NULL, &error)) == 0) {
        /* Another icon on this connection: this one stays out of the tray. */
        g_message("Tailspin's icon can't go in the tray: %s", error->message);
        g_error_free(error);
        g_dbus_node_info_unref(info);
        tray->state = TS_TRAY_HIDDEN;
        return tray;
    }
    g_dbus_node_info_unref(info);
    if (named) {
        tray->bus_name =
            g_strdup_printf("org.kde.StatusNotifierItem-%d-%u", (int)getpid(), ++count);
        tray->own_id = g_bus_own_name_on_connection(connection, tray->bus_name,
                                                    G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE,
                                                    on_name_acquired, on_name_lost, tray, NULL);
    } else {
        tray->bus_name = g_strdup(g_dbus_connection_get_unique_name(connection));
        tray->name_owned = TRUE;
    }
    tray->watch_id = g_bus_watch_name_on_connection(connection, WATCHER_NAME,
                                                    G_BUS_NAME_WATCHER_FLAGS_NONE,
                                                    on_watcher_appeared, on_watcher_vanished, tray,
                                                    NULL);
    return tray;
}

void ts_tray_free(TsTray *tray)
{
    if (tray == NULL)
        return;
    if (tray->watch_id != 0)
        g_bus_unwatch_name(tray->watch_id);
    if (tray->own_id != 0)
        g_bus_unown_name(tray->own_id);
    forget_watcher(tray);
    g_cancellable_cancel(tray->cancellable);
    g_object_unref(tray->cancellable);
    if (tray->registration != 0)
        g_dbus_connection_unregister_object(tray->connection, tray->registration);
    ts_dbus_menu_free(tray->menu);
    for (size_t i = 0; i < G_N_ELEMENTS(tray->pixmaps); i++)
        g_clear_pointer(&tray->pixmaps[i], g_variant_unref);
    if (tray->own_connection)
        g_dbus_connection_close(tray->connection, NULL, NULL, NULL);
    g_object_unref(tray->connection);
    g_free(tray->id);
    g_free(tray->title);
    g_free(tray->bus_name);
    g_free(tray->text);
    g_free(tray->token);
    g_free(tray);
}

TsTray *ts_tray_new_for_address(const char *address, const char *id, const char *title,
                                GMenuModel *menu, GActionGroup *app, GActionGroup *win,
                                gboolean named, const TsTrayCallbacks *callbacks, gpointer data,
                                GError **error)
{
    /* GLib's own connection to the session bus also crosses user namespaces, which
     * g_dbus_connection_new_for_address_sync doesn't let a program ask for. */
    GDBusConnection *connection = g_dbus_connection_new_for_address_sync(
        address, G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
        NULL, NULL, error);
    TsTray *tray;

    if (connection == NULL)
        return NULL;
    tray = ts_tray_new(connection, id, title, menu, app, win, named, callbacks, data);
    tray->own_connection = TRUE;
    g_object_unref(connection);
    return tray;
}

ts_tray_state ts_tray_get_state(TsTray *tray)
{
    return tray->state;
}

char *ts_tray_take_token(TsTray *tray)
{
    char *token = g_steal_pointer(&tray->token);

    if (token != NULL &&
        g_get_monotonic_time() - tray->token_time > (gint64)TS_TRAY_TOKEN_MS * 1000)
        g_clear_pointer(&token, g_free);
    return token;
}

void ts_tray_set_status(TsTray *tray, ts_tray_icon icon, const char *text)
{
    if (icon != tray->icon) {
        tray->icon = icon;
        emit(tray, "NewIcon");
    }
    if (strcmp(text, tray->text) != 0) {
        g_free(tray->text);
        tray->text = g_strdup(text);
        emit(tray, "NewToolTip");
    }
}
