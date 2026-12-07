#include "ui/notifier.h"

#include <glib/gi18n.h>
#include <string.h>

#define NAME "org.freedesktop.Notifications"
#define PATH "/org/freedesktop/Notifications"
#define TIMEOUT_MS 5000

typedef enum { MARKUP_UNKNOWN, MARKUP_ASKING, MARKUP_NO, MARKUP_YES } Markup;

/* A notification waiting for the server's capabilities. */
typedef struct {
    char *kind, *summary, *body;
} Waiting;

struct _TsNotifier {
    GDBusConnection *bus;
    char *desktop_entry;
    gboolean portal;              /* through the desktop's portal rather than the server */
    TsNotifierActivated activated;
    gpointer data;
    GCancellable *cancellable;
    guint invoked, closed, token; /* the server's signals' subscriptions */
    guint watch;                  /* of the server's name */
    Markup markup;
    gboolean actions;             /* whether the server shows actions, as its capabilities say */
    GPtrArray *waiting;  /* of Waiting, while the capabilities are asked for */
    /* The server's ID of each kind shown last: kind to ID; through the portal, kind to the number
     * of the last sent, which counts them. */
    GHashTable *shown;
    GHashTable *kinds;   /* ID to kind, for the notifications still shown */
    GHashTable *tokens;  /* ID to the activation token the server gave for its click */
    guint32 sent;        /* the notifications sent through the portal */
    /* The servers seen go, counted: a call carries it, so that the answer of a server gone, or of
     * one another replaced, counts for nothing. */
    guint server;
};

char *ts_notifier_body_markup(const char *text)
{
    GString *markup = g_string_new(NULL);

    for (const char *p = text; *p != '\0'; p++) {
        if (*p == '&')
            g_string_append(markup, "&amp;");
        else if (*p == '<')
            g_string_append(markup, "&lt;");
        else if (*p == '>')
            g_string_append(markup, "&gt;");
        else
            g_string_append_c(markup, *p);
    }
    return g_string_free(markup, FALSE);
}

static void waiting_free(gpointer data)
{
    Waiting *w = data;

    g_free(w->kind);
    g_free(w->summary);
    g_free(w->body);
    g_free(w);
}

/* A notification sent: the server's ID for it, kept to replace it and to know its clicks by;
 * through the portal, its number. */
typedef struct {
    TsNotifier *notifier;
    char *kind;
    guint32 number;
    guint server; /* the notifier's count of servers gone as it was sent */
    /* Through the portal, the notifier's cancellable, which tells whether it's gone, as an
     * error, whatever the portal sends, doesn't. */
    GCancellable *cancellable;
} Sent;

/* The server asked what it reads, as the notifier counted the servers gone; the notifier's
 * cancellable tells whether it's gone, which an error, whatever the server sends, doesn't. */
typedef struct {
    TsNotifier *notifier;
    guint server;
    GCancellable *cancellable;
} Asked;

static void on_notified(GObject *source, GAsyncResult *result, gpointer data)
{
    Sent *sent = data;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, NULL);
    guint32 id;

    /* Cancelled, the notifier is gone; failed, the next of its kind shows anew; answered by a
     * server since gone, or replaced, it's that server's number, which the next doesn't know. */
    if (reply != NULL) {
        g_variant_get(reply, "(u)", &id);
        g_variant_unref(reply);
        if (id != 0 && sent->server == sent->notifier->server) {
            g_hash_table_replace(sent->notifier->shown, g_strdup(sent->kind), GUINT_TO_POINTER(id));
            g_hash_table_replace(sent->notifier->kinds, GUINT_TO_POINTER(id), g_strdup(sent->kind));
        }
    }
    g_free(sent->kind);
    g_free(sent);
}

static void notify(TsNotifier *n, const char *kind, const char *summary, const char *body)
{
    /* A click is the default action, which a server that shows no actions isn't sent, as the
     * specification asks: notify-osd shows a notification with one as a dialog box instead. */
    const char *const actions[] = {"default", _("Open Tailspin"), NULL};
    const char *const none[] = {NULL};
    guint32 replaces = GPOINTER_TO_UINT(g_hash_table_lookup(n->shown, kind));
    char *text = n->markup == MARKUP_YES ? ts_notifier_body_markup(body) : g_strdup(body);
    GVariantBuilder hints;
    Sent *sent = g_new0(Sent, 1);

    g_variant_builder_init(&hints, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&hints, "{sv}", "desktop-entry", g_variant_new_string(n->desktop_entry));
    sent->notifier = n;
    sent->kind = g_strdup(kind);
    sent->server = n->server;
    g_dbus_connection_call(n->bus, NAME, PATH, NAME, "Notify",
                           g_variant_new("(susss^as@a{sv}i)", "Tailspin", replaces, "", summary,
                                         text, n->actions ? actions : none,
                                         g_variant_builder_end(&hints), -1),
                           G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, TIMEOUT_MS,
                           n->cancellable, on_notified, sent);
    g_free(text);
}

static void on_portal_added(GObject *source, GAsyncResult *result, gpointer data)
{
    Sent *sent = data;
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);

    if (reply != NULL) {
        g_variant_unref(reply);
    } else if (!g_cancellable_is_cancelled(sent->cancellable) &&
               GPOINTER_TO_UINT(g_hash_table_lookup(sent->notifier->shown, sent->kind)) ==
                   sent->number) {
        /* Refused, or no portal: none of its kind shows, unless one sent since does. */
        g_hash_table_remove(sent->notifier->shown, sent->kind);
    }
    g_clear_error(&error);
    g_object_unref(sent->cancellable);
    g_free(sent->kind);
    g_free(sent);
}

/* Through the portal, named by its kind, which a click hands to the application's action. */
static void notify_portal(TsNotifier *n, const char *kind, const char *summary, const char *body)
{
    GVariantBuilder notification;
    Sent *sent = g_new0(Sent, 1);

    g_variant_builder_init(&notification, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&notification, "{sv}", "title", g_variant_new_string(summary));
    g_variant_builder_add(&notification, "{sv}", "body", g_variant_new_string(body));
    g_variant_builder_add(&notification, "{sv}", "default-action",
                          g_variant_new_string("app." TS_NOTIFIER_ACTION));
    g_variant_builder_add(&notification, "{sv}", "default-action-target",
                          g_variant_new_string(kind));
    sent->notifier = n;
    sent->kind = g_strdup(kind);
    sent->number = ++n->sent;
    sent->cancellable = g_object_ref(n->cancellable);
    g_hash_table_replace(n->shown, g_strdup(kind), GUINT_TO_POINTER(sent->number));
    g_dbus_connection_call(n->bus, TS_PORTAL_NAME, TS_PORTAL_PATH, TS_PORTAL_NOTIFICATION,
                           "AddNotification",
                           g_variant_new("(s@a{sv})", kind, g_variant_builder_end(&notification)),
                           NULL, G_DBUS_CALL_FLAGS_NONE, TIMEOUT_MS, n->cancellable,
                           on_portal_added, sent);
}

static void on_capabilities(GObject *source, GAsyncResult *result, gpointer data);

/* Asks the server what it reads and shows, for the notifications waiting. */
static void ask_capabilities(TsNotifier *n)
{
    Asked *asked = g_new0(Asked, 1);

    asked->notifier = n;
    asked->server = n->server;
    asked->cancellable = g_object_ref(n->cancellable);
    n->markup = MARKUP_ASKING;
    g_dbus_connection_call(n->bus, NAME, PATH, NAME, "GetCapabilities", NULL,
                           G_VARIANT_TYPE("(as)"), G_DBUS_CALL_FLAGS_NONE, TIMEOUT_MS,
                           n->cancellable, on_capabilities, asked);
}

static void on_capabilities(GObject *source, GAsyncResult *result, gpointer data)
{
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    Asked *asked = data;
    TsNotifier *n = asked->notifier;
    guint server = asked->server;
    gboolean gone = g_cancellable_is_cancelled(asked->cancellable);
    const char **capabilities;

    g_object_unref(asked->cancellable);
    g_free(asked);
    g_clear_error(&error);
    /* The notifier freed; or an answer of a server since gone, or replaced, whose successor the
     * notifier asked anew. */
    if (gone || server != n->server) {
        g_clear_pointer(&reply, g_variant_unref);
        return;
    }
    if (reply == NULL) { /* no server: nothing shows, and the next notification asks again */
        n->markup = MARKUP_UNKNOWN;
        g_ptr_array_set_size(n->waiting, 0);
        return;
    }
    g_variant_get(reply, "(^a&s)", &capabilities);
    n->markup = g_strv_contains(capabilities, "body-markup") ? MARKUP_YES : MARKUP_NO;
    n->actions = g_strv_contains(capabilities, "actions");
    g_free(capabilities);
    g_variant_unref(reply);
    for (guint i = 0; i < n->waiting->len; i++) {
        Waiting *w = g_ptr_array_index(n->waiting, i);

        notify(n, w->kind, w->summary, w->body);
    }
    g_ptr_array_set_size(n->waiting, 0);
}

void ts_notifier_show(TsNotifier *notifier, const char *kind, const char *summary, const char *body)
{
    Waiting *w;

    if (notifier->portal) {
        notify_portal(notifier, kind, summary, body);
        return;
    }
    if (notifier->markup == MARKUP_YES || notifier->markup == MARKUP_NO) {
        notify(notifier, kind, summary, body);
        return;
    }
    w = g_new0(Waiting, 1);
    w->kind = g_strdup(kind);
    w->summary = g_strdup(summary);
    w->body = g_strdup(body);
    g_ptr_array_add(notifier->waiting, w);
    if (notifier->markup != MARKUP_ASKING)
        ask_capabilities(notifier);
}

/* A notification was clicked: its default action, if it's one of ours. */
static void on_action_invoked(GDBusConnection *connection, const char *sender, const char *path,
                              const char *interface, const char *signal, GVariant *parameters,
                              gpointer data)
{
    TsNotifier *n = data;
    const char *action, *kind;
    guint32 id;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)signal;
    if (!g_variant_is_of_type(parameters, G_VARIANT_TYPE("(us)")))
        return;
    g_variant_get(parameters, "(u&s)", &id, &action);
    kind = g_hash_table_lookup(n->kinds, GUINT_TO_POINTER(id));
    if (kind != NULL && strcmp(action, "default") == 0)
        n->activated(kind, g_hash_table_lookup(n->tokens, GUINT_TO_POINTER(id)), n->data);
    g_hash_table_remove(n->tokens, GUINT_TO_POINTER(id));
}

/* The activation token for a click, which the server gives just before the click's ActionInvoked. */
static void on_activation_token(GDBusConnection *connection, const char *sender, const char *path,
                                const char *interface, const char *signal, GVariant *parameters,
                                gpointer data)
{
    TsNotifier *n = data;
    const char *token;
    guint32 id;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)signal;
    if (!g_variant_is_of_type(parameters, G_VARIANT_TYPE("(us)")))
        return;
    g_variant_get(parameters, "(u&s)", &id, &token);
    if (g_hash_table_contains(n->kinds, GUINT_TO_POINTER(id)))
        g_hash_table_replace(n->tokens, GUINT_TO_POINTER(id), g_strdup(token));
}

/* What the notifier knew of the server it talked to, which another numbers anew. Answers still to
 * come from it count for nothing: the notifications waiting for what it reads ask the next. */
static void forget_server(TsNotifier *n)
{
    n->server++;
    g_hash_table_remove_all(n->shown);
    g_hash_table_remove_all(n->kinds);
    g_hash_table_remove_all(n->tokens);
    if (n->markup == MARKUP_ASKING)
        ask_capabilities(n);
    else
        n->markup = MARKUP_UNKNOWN;
}

/* The server gone, or another in its place: GLib tells of a new owner as the old one vanishing
 * first. */
static void on_server_vanished(GDBusConnection *connection, const char *name, gpointer data)
{
    (void)connection;
    (void)name;
    forget_server(data);
}

gboolean ts_notifier_is_shown(TsNotifier *notifier, const char *kind)
{
    return g_hash_table_contains(notifier->shown, kind);
}

void ts_notifier_clicked(TsNotifier *notifier, const char *kind)
{
    /* The server's notifications, which the action may be asked for too, say when they close. */
    if (notifier->portal)
        g_hash_table_remove(notifier->shown, kind);
    notifier->activated(kind, NULL, notifier->data);
}

/* A notification closed: one of its kind shows anew, and it has no clicks to come. */
static void on_closed(GDBusConnection *connection, const char *sender, const char *path,
                      const char *interface, const char *signal, GVariant *parameters,
                      gpointer data)
{
    TsNotifier *n = data;
    const char *kind;
    guint32 id, reason;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)signal;
    if (!g_variant_is_of_type(parameters, G_VARIANT_TYPE("(uu)")))
        return;
    g_variant_get(parameters, "(uu)", &id, &reason);
    kind = g_hash_table_lookup(n->kinds, GUINT_TO_POINTER(id));
    if (kind == NULL)
        return;
    if (GPOINTER_TO_UINT(g_hash_table_lookup(n->shown, kind)) == id)
        g_hash_table_remove(n->shown, kind);
    g_hash_table_remove(n->kinds, GUINT_TO_POINTER(id));
    g_hash_table_remove(n->tokens, GUINT_TO_POINTER(id));
}

TsNotifier *ts_notifier_new(GDBusConnection *bus, const char *desktop_entry, gboolean portal,
                            TsNotifierActivated activated, gpointer data)
{
    TsNotifier *n = g_new0(TsNotifier, 1);

    n->bus = g_object_ref(bus);
    n->desktop_entry = g_strdup(desktop_entry);
    n->portal = portal;
    n->activated = activated;
    n->data = data;
    n->cancellable = g_cancellable_new();
    n->waiting = g_ptr_array_new_with_free_func(waiting_free);
    n->shown = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    n->kinds = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
    n->tokens = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
    if (portal) /* whose clicks come through the application */
        return n;
    n->invoked = g_dbus_connection_signal_subscribe(bus, NAME, NAME, "ActionInvoked", PATH, NULL,
                                                    G_DBUS_SIGNAL_FLAGS_NONE, on_action_invoked,
                                                    n, NULL);
    n->closed = g_dbus_connection_signal_subscribe(bus, NAME, NAME, "NotificationClosed", PATH,
                                                   NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_closed, n,
                                                   NULL);
    n->token = g_dbus_connection_signal_subscribe(bus, NAME, NAME, "ActivationToken", PATH, NULL,
                                                  G_DBUS_SIGNAL_FLAGS_NONE, on_activation_token, n,
                                                  NULL);
    n->watch = g_bus_watch_name_on_connection(bus, NAME, G_BUS_NAME_WATCHER_FLAGS_NONE,
                                              NULL, on_server_vanished, n, NULL);
    return n;
}

void ts_notifier_free(TsNotifier *notifier)
{
    if (notifier == NULL)
        return;
    g_cancellable_cancel(notifier->cancellable);
    if (!notifier->portal) {
        g_dbus_connection_signal_unsubscribe(notifier->bus, notifier->invoked);
        g_dbus_connection_signal_unsubscribe(notifier->bus, notifier->closed);
        g_dbus_connection_signal_unsubscribe(notifier->bus, notifier->token);
        g_bus_unwatch_name(notifier->watch);
    }
    g_object_unref(notifier->cancellable);
    g_object_unref(notifier->bus);
    g_free(notifier->desktop_entry);
    g_ptr_array_unref(notifier->waiting);
    g_hash_table_unref(notifier->shown);
    g_hash_table_unref(notifier->kinds);
    g_hash_table_unref(notifier->tokens);
    g_free(notifier);
}
