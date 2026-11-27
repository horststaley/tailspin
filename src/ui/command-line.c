#include "ui/command-line.h"

#include <glib/gi18n.h>
#include <stdlib.h>

#include "ui/accounts.h"
#include "ui/client.h"
#include "ui/flatpak.h"
#include "ui/notifier.h"

/*
 * The command line's requests, at the application's object path: Run takes an
 * action's name, its parameter and platform data, as org.freedesktop.Application's
 * ActivateAction does, but answers once the action is done, with an error saying
 * why if it couldn't be. The platform data is as for ts_actions_run_for. An
 * action it doesn't know, as a newer command line may ask an older Tailspin
 * for, is NotSupported.
 */
#define INTERFACE "io.github.horststaley.Tailspin.Actions"

static const char interface_xml[] = "<node>"
                                    "  <interface name='" INTERFACE "'>"
                                    "    <method name='Run'>"
                                    "      <arg type='s' name='action' direction='in'/>"
                                    "      <arg type='av' name='parameter' direction='in'/>"
                                    "      <arg type='a{sv}' name='platform_data' direction='in'/>"
                                    "    </method>"
                                    "  </interface>"
                                    "</node>";

/* How long the command line waits for the Tailspin running to answer: an
 * action waits for those asked before it, and each asks tailscaled several
 * things in turn, waiting up to TS_LOCALAPI_TIMEOUT_MS for each. */
#define RUN_TIMEOUT_MS (2 * 60 * 1000)

/* How long it waits for the desktop to take a notification. */
#define NOTIFY_TIMEOUT_MS 5000

/* In a Flatpak, the desktop's notification portal, and the ID of the notification that says why
 * an action failed, each in place of the one before. */
#define PORTAL_NAME "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define PORTAL_INTERFACE "org.freedesktop.portal.Notification"
#define FAILURE_ID "action-failed"

static const struct {
    ts_action action;
    const char *description;
    const char *arg_description; /* the target's, NULL for an action without one */
    const char *needs;           /* what an empty target lacks */
} options[] = {
    {TS_ACTION_CONNECT, N_("Connect to the tailnet"), NULL, NULL},
    {TS_ACTION_DISCONNECT, N_("Disconnect from the tailnet"), NULL, NULL},
    {TS_ACTION_USE_EXIT_NODE,
     N_("Turn the exit node back on, or else the one tailscaled recommends, as Use Exit Node does"),
     NULL, NULL},
    {TS_ACTION_EXIT_NODE,
     N_("Use DEVICE as exit node: its name, MagicDNS name, host name or Tailscale address; or "
        "auto:any, the one tailscaled recommends, which it changes as conditions change"),
     N_("DEVICE"), N_("a device's name or address")},
    {TS_ACTION_STOP_USING_EXIT_NODE,
     N_("Stop using the exit node, which tailscaled remembers for --use-exit-node"), NULL, NULL},
    {TS_ACTION_SWITCH_ACCOUNT,
     N_("Switch to ACCOUNT: its name, its name and tailnet as the menu lists them, or its ID"),
     N_("ACCOUNT"), N_("an account's name")},
};

void ts_command_line_add_options(GApplication *app)
{
    for (size_t i = 0; i < G_N_ELEMENTS(options); i++) {
        ts_action action = options[i].action;

        g_application_add_main_option(
            app, ts_action_get_name(action), 0, G_OPTION_FLAG_NONE,
            ts_action_takes_target(action) ? G_OPTION_ARG_STRING : G_OPTION_ARG_NONE,
            options[i].description, options[i].arg_description);
    }
    g_application_add_main_option(app, "notify", 0, G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE,
                                  N_("With an action, also say why it failed in a desktop "
                                     "notification, as the desktop file's actions do"),
                                  NULL);
    g_application_set_option_context_description(
        app, _("--connect and the other actions go to the Tailspin running for the same "
               "tailscaled, which does them, or are done here, without a window, if none is "
               "running. If one can't be done, Tailspin says why and exits with status 1."));
}

gboolean ts_command_line_get_action(GVariantDict *dict, gboolean *found, ts_action *action,
                                    char **target, gboolean *notify, GError **error)
{
    const char *first = NULL;

    *found = FALSE;
    *target = NULL;
    *notify = g_variant_dict_contains(dict, "notify");
    for (size_t i = 0; i < G_N_ELEMENTS(options); i++) {
        const char *name = ts_action_get_name(options[i].action);
        char *value = NULL;
        gboolean given;

        if (ts_action_takes_target(options[i].action))
            given = g_variant_dict_lookup(dict, name, "s", &value);
        else
            given = g_variant_dict_contains(dict, name);
        if (!given)
            continue;
        if (first != NULL) {
            g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_FAILED,
                        _("--%s and --%s can't go together"), first, name);
        } else if (value != NULL && value[0] == '\0') {
            /* Translators: an option, then what it lacks: "--exit-node needs a device's name". */
            g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, _("--%s needs %s"), name,
                        _(options[i].needs));
        } else {
            first = name;
            *found = TRUE;
            *action = options[i].action;
            *target = value;
            continue;
        }
        g_free(value);
        g_clear_pointer(target, g_free);
        *found = FALSE;
        return FALSE;
    }
    if (*notify && !*found) {
        g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_FAILED,
                    _("--notify goes with an action, such as --connect"));
        return FALSE;
    }
    return TRUE;
}

/* The object path GApplication exports an application with this ID at. */
static char *object_path(const char *app_id)
{
    char *path = g_strconcat("/", app_id, NULL);

    for (char *p = path; *p != '\0'; p++) {
        if (*p == '.')
            *p = '/';
        else if (*p == '-')
            *p = '_';
    }
    return path;
}

/* Whether the error means that no Tailspin there does the action: none runs,
 * or one still starting does, or one from before the command line handed it
 * actions, or before it had this one. */
static gboolean nobody_answers(const GError *error)
{
    return g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN) ||
           g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER) ||
           g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD) ||
           g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_INTERFACE) ||
           g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_OBJECT) ||
           g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NOT_SUPPORTED);
}

/* What the command line says of itself to the Tailspin running: whether it says why the action
 * failed itself, so that the window needn't. */
static GVariant *platform_data(gboolean reports)
{
    GVariantBuilder b;

    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "reports-failures", g_variant_new_boolean(reports));
    return g_variant_builder_end(&b);
}

typedef struct {
    gboolean done;
    GError *error;
} Waiter;

static void on_ran_here(GObject *source, GAsyncResult *result, gpointer data)
{
    Waiter *w = data;

    ts_actions_run_finish(TS_ACTIONS(source), result, &w->error);
    w->done = TRUE;
}

/* Runs the action here: NULL if it went through, else why not. */
static GError *run_here(const ts_localapi_addr *addr, ts_action action, const char *target)
{
    TsActions *actions = ts_actions_new(addr);
    Waiter w = {FALSE, NULL};

    ts_actions_run(actions, action, target, on_ran_here, &w);
    while (!w.done)
        g_main_context_iteration(NULL, TRUE);
    g_object_unref(actions);
    return w.error;
}

/* What the command line says after the error, of what to do about it, or NULL. */
static char *hint(const GError *error)
{
    char *command, *text;

    if (g_error_matches(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NOT_LOGGED_IN))
        return g_strdup(_("Log in from Tailspin's window."));
    if (!g_error_matches(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NOT_OPERATOR))
        return NULL;
    command = ts_operator_command(g_get_user_name());
    text = g_strdup_printf(_("To make your user the operator of the account in use, run: %s"),
                           command);
    g_free(command);
    return text;
}

/* What the command line says the action came to, error's remote name stripped:
 * the actions' message, or a sentence of its own for a Tailspin that didn't
 * answer. */
static const char *failure_text(const GError *error)
{
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT))
        return _("The Tailspin running for this tailscaled didn't answer in time.");
    if (g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NO_REPLY))
        return _("The Tailspin running for this tailscaled quit before saying how the action went.");
    return error->message;
}

/* Says why the action couldn't be done, if it couldn't, and takes error: the exit status. */
static int report(GError *error)
{
    char *advice;

    if (error == NULL)
        return EXIT_SUCCESS;
    advice = hint(error);
    g_printerr(_("tailspin: %s\n"), failure_text(error));
    if (advice != NULL)
        g_printerr("%s\n", advice);
    g_free(advice);
    g_error_free(error);
    return EXIT_FAILURE;
}

/*
 * Whether the desktop shows notifications, its server answering on bus, or in
 * a Flatpak its notification portal, and whether it reads markup in their
 * bodies; a server that's D-Bus activated starts.
 */
static gboolean shows_notifications(GDBusConnection *bus, gboolean *markup)
{
    GVariant *reply;
    const char **capabilities;

    *markup = FALSE;
    /* In a Flatpak, the portal, which takes text, has notifications while it has their
     * interface, as it has while the desktop's part of it shows them. */
    if (ts_flatpak_sandboxed()) {
        reply = g_dbus_connection_call_sync(
            bus, PORTAL_NAME, PORTAL_PATH, "org.freedesktop.DBus.Properties", "Get",
            g_variant_new("(ss)", PORTAL_INTERFACE, "version"), G_VARIANT_TYPE("(v)"),
            G_DBUS_CALL_FLAGS_NONE, NOTIFY_TIMEOUT_MS, NULL, NULL);
        if (reply == NULL)
            return FALSE;
        g_variant_unref(reply);
        return TRUE;
    }
    reply = g_dbus_connection_call_sync(
        bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
        "org.freedesktop.Notifications", "GetCapabilities", NULL, G_VARIANT_TYPE("(as)"),
        G_DBUS_CALL_FLAGS_NONE, NOTIFY_TIMEOUT_MS, NULL, NULL);
    if (reply == NULL)
        return FALSE;
    g_variant_get(reply, "(^a&s)", &capabilities);
    *markup = g_strv_contains(capabilities, "body-markup");
    g_free(capabilities);
    g_variant_unref(reply);
    return TRUE;
}

/* Gives text, if it's UTF-8, a capital for its first letter, as it starts a sentence. */
static void capitalize(GString *text)
{
    char first[6];
    int n;

    if (text->len == 0 || !g_utf8_validate(text->str, (gssize)text->len, NULL))
        return;
    n = g_unichar_to_utf8(g_unichar_totitle(g_utf8_get_char(text->str)), first);
    g_string_erase(text, 0, g_utf8_next_char(text->str) - text->str);
    g_string_prepend_len(text, first, n);
}

/* Tells the desktop why the action failed, in a notification, through its server on bus, which
 * reads markup in the body or not, or in a Flatpak its portal. Best effort: what fails here was
 * said on stderr all the same. */
static void notify_failure(GDBusConnection *bus, ts_action action, const GError *error,
                           gboolean markup)
{
    const char *title = ts_action_get_failure(action);
    /* The summary says what failed; the body, why: the error's message after "TITLE: ". */
    const char *reason = ts_action_failure_reason(action, failure_text(error));
    char *advice = hint(error), *text;
    GVariantBuilder fields; /* the server's hints, or the portal's notification */
    GVariant *reply;
    GString *body;

    body = g_string_new(reason);
    if (!g_str_has_prefix(body->str, "tailscaled")) /* a sentence, but a name */
        capitalize(body);
    if (advice != NULL)
        g_string_append_printf(body, "\n%s", advice);
    g_free(advice);
    text = markup ? ts_notifier_body_markup(body->str) : g_strdup(body->str);
    g_variant_builder_init(&fields, G_VARIANT_TYPE_VARDICT);
    if (ts_flatpak_sandboxed()) {
        /* Through the portal, which names it for the Flatpak's ID; a click on it opens Tailspin. */
        g_variant_builder_add(&fields, "{sv}", "title", g_variant_new_string(title));
        g_variant_builder_add(&fields, "{sv}", "body", g_variant_new_string(text));
        reply = g_dbus_connection_call_sync(
            bus, PORTAL_NAME, PORTAL_PATH, PORTAL_INTERFACE, "AddNotification",
            g_variant_new("(s@a{sv})", FAILURE_ID, g_variant_builder_end(&fields)), NULL,
            G_DBUS_CALL_FLAGS_NONE, NOTIFY_TIMEOUT_MS, NULL, NULL);
    } else {
        g_variant_builder_add(&fields, "{sv}", "desktop-entry", g_variant_new_string(TS_APP_ID));
        reply = g_dbus_connection_call_sync(
            bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
            "org.freedesktop.Notifications", "Notify",
            g_variant_new("(susss@as@a{sv}i)", "Tailspin", 0, "", title, text,
                          g_variant_new_strv(NULL, 0), g_variant_builder_end(&fields), -1),
            G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, NOTIFY_TIMEOUT_MS, NULL, NULL);
    }
    if (reply != NULL)
        g_variant_unref(reply);
    g_free(text);
    g_string_free(body, TRUE);
}

void ts_command_line_notify_failure(GDBusConnection *bus, ts_action action, const GError *error)
{
    gboolean markup;

    if (shows_notifications(bus, &markup))
        notify_failure(bus, action, error, markup);
}

/*
 * Hands the action to the Tailspin that owns app_id on bus, which answers once
 * it's done, telling it whether the command line says why it failed itself:
 * FALSE if none answers there, else TRUE, with error set if it failed.
 */
static gboolean hand_over(GDBusConnection *bus, const char *app_id, ts_action action,
                          const char *target, gboolean reports, GError **error)
{
    char *path = object_path(app_id);
    GVariantBuilder parameter;
    GError *failure = NULL;
    GVariant *reply;

    g_variant_builder_init(&parameter, G_VARIANT_TYPE("av"));
    if (target != NULL)
        g_variant_builder_add(&parameter, "v", g_variant_new_string(target));
    reply = g_dbus_connection_call_sync(
        bus, app_id, path, INTERFACE, "Run",
        g_variant_new("(s@av@a{sv})", ts_action_get_name(action), g_variant_builder_end(&parameter),
                      platform_data(reports)),
        G_VARIANT_TYPE_UNIT, G_DBUS_CALL_FLAGS_NO_AUTO_START, RUN_TIMEOUT_MS, NULL, &failure);
    g_free(path);
    if (reply != NULL) {
        g_variant_unref(reply);
        return TRUE;
    }
    if (nobody_answers(failure)) {
        g_error_free(failure);
        return FALSE;
    }
    g_dbus_error_strip_remote_error(failure);
    g_propagate_error(error, failure);
    return TRUE;
}

int ts_command_line_run(const char *app_id, const ts_localapi_addr *addr, ts_action action,
                        const char *target, gboolean notify)
{
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    gboolean shown = FALSE, markup = FALSE;
    GError *error = NULL;

    /* The errors' D-Bus names, so that a Tailspin's answer reads as the error it sent. */
    ts_actions_error_quark();
    if (notify && bus != NULL)
        shown = shows_notifications(bus, &markup);
    /* It says why on stderr, and in a notification when asked to; when it can't notify, the
     * Tailspin running says it in its window instead. */
    if (bus == NULL || !hand_over(bus, app_id, action, target, !notify || shown, &error))
        error = run_here(addr, action, target);
    if (error != NULL && shown)
        notify_failure(bus, action, error, markup);
    g_clear_object(&bus);
    return report(error);
}

struct _TsCommandLineService {
    GApplication *app;
    TsActions *actions;
    GDBusConnection *connection;
    guint registration;
};

/* A request the command line made, until its action is done. */
typedef struct {
    GApplication *app;
    GDBusMethodInvocation *invocation;
} Request;

static void on_request_done(GObject *source, GAsyncResult *result, gpointer data)
{
    Request *request = data;
    GError *error = NULL;

    if (ts_actions_run_finish(TS_ACTIONS(source), result, &error))
        g_dbus_method_invocation_return_value(request->invocation, NULL);
    else
        g_dbus_method_invocation_take_error(request->invocation, error);
    g_application_release(request->app);
    g_object_unref(request->app);
    g_free(request);
}

static void on_method_call(GDBusConnection *connection, const char *sender, const char *path,
                           const char *interface, const char *method, GVariant *parameters,
                           GDBusMethodInvocation *invocation, gpointer data)
{
    TsCommandLineService *service = data;
    GVariant *args, *platform, *target = NULL;
    const char *name;
    ts_action action;
    gsize n;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)method; /* Run, the only one */
    g_variant_get(parameters, "(&s@av@a{sv})", &name, &args, &platform);
    n = g_variant_n_children(args);
    if (n == 1)
        g_variant_get_child(args, 0, "v", &target);
    if (!ts_action_from_name(name, &action)) {
        g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_NOT_SUPPORTED,
                                              _("Tailspin has no action called \"%s\""), name);
    } else if (ts_action_takes_target(action)
                   ? n != 1 || !g_variant_is_of_type(target, G_VARIANT_TYPE_STRING)
                   : n != 0) {
        g_dbus_method_invocation_return_error(
            invocation, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
            ts_action_takes_target(action) ? _("The action \"%s\" takes a string")
                                           : _("The action \"%s\" takes no parameter"),
            name);
    } else {
        Request *request = g_new(Request, 1);

        /* Tailspin keeps running till the answer, though its window closes meanwhile. */
        request->app = g_object_ref(service->app);
        request->invocation = invocation;
        g_application_hold(service->app);
        ts_actions_run_for(service->actions, action,
                           target != NULL ? g_variant_get_string(target, NULL) : NULL, platform,
                           on_request_done, request);
    }
    if (target != NULL)
        g_variant_unref(target);
    g_variant_unref(platform);
    g_variant_unref(args);
}

TsCommandLineService *ts_command_line_service_new(GApplication *app, TsActions *actions)
{
    static const GDBusInterfaceVTable vtable = {on_method_call, NULL, NULL, {0}};
    GDBusConnection *connection = g_application_get_dbus_connection(app);
    const char *path = g_application_get_dbus_object_path(app);
    TsCommandLineService *service;
    GDBusNodeInfo *info;
    GError *error = NULL;

    if (connection == NULL || path == NULL)
        return NULL;
    service = g_new0(TsCommandLineService, 1);
    service->app = app;
    service->actions = g_object_ref(actions);
    service->connection = g_object_ref(connection);
    info = g_dbus_node_info_new_for_xml(interface_xml, NULL);
    service->registration = g_dbus_connection_register_object(
        connection, path, info->interfaces[0], &vtable, service, NULL, &error);
    g_dbus_node_info_unref(info);
    if (service->registration == 0) {
        g_message("The command line can't hand Tailspin its actions: %s", error->message);
        g_error_free(error);
        ts_command_line_service_free(service);
        return NULL;
    }
    return service;
}

void ts_command_line_service_free(TsCommandLineService *service)
{
    if (service == NULL)
        return;
    if (service->registration != 0)
        g_dbus_connection_unregister_object(service->connection, service->registration);
    g_object_unref(service->connection);
    g_object_unref(service->actions);
    g_free(service);
}
