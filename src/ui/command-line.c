#include "ui/command-line.h"

#include <stdlib.h>

#include "ui/accounts.h"

/* The command line's requests, at the application's object path: Run takes an
 * action's name and its parameter, as org.gtk.Actions.Activate does, but
 * answers once the action is done, with an error saying why if it couldn't be. */
#define INTERFACE "io.github.horststaley.Tailspin.Actions"

static const char interface_xml[] = "<node>"
                                    "  <interface name='" INTERFACE "'>"
                                    "    <method name='Run'>"
                                    "      <arg type='s' name='action' direction='in'/>"
                                    "      <arg type='av' name='parameter' direction='in'/>"
                                    "    </method>"
                                    "  </interface>"
                                    "</node>";

/* How long the command line waits for the Tailspin running to answer: an
 * action waits for those asked before it, and each may wait for tailscaled
 * twice, up to its timeout each time. */
#define RUN_TIMEOUT_MS (2 * 60 * 1000)

static const struct {
    ts_action action;
    const char *description;
    const char *arg_description; /* the target's, NULL for an action without one */
    const char *needs;           /* what an empty target lacks */
} options[] = {
    {TS_ACTION_CONNECT, "Connect to the tailnet", NULL, NULL},
    {TS_ACTION_DISCONNECT, "Disconnect from the tailnet", NULL, NULL},
    {TS_ACTION_USE_EXIT_NODE, "Turn the exit node back on, as Use Exit Node does", NULL, NULL},
    {TS_ACTION_EXIT_NODE,
     "Use DEVICE as exit node: its name, MagicDNS name or Tailscale address", "DEVICE",
     "a device's name or address"},
    {TS_ACTION_STOP_USING_EXIT_NODE,
     "Stop using the exit node, which tailscaled remembers for --use-exit-node", NULL, NULL},
    {TS_ACTION_SWITCH_ACCOUNT,
     "Switch to ACCOUNT: its name, or its name and tailnet as the menu lists them", "ACCOUNT",
     "an account's name"},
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
    g_application_set_option_context_description(
        app, "--connect and the other actions go to the Tailspin running for the same tailscaled, "
             "which does them, or are done here, without a window, if none is running. If one "
             "can't be done, Tailspin says why and exits with status 1.");
}

gboolean ts_command_line_get_action(GVariantDict *dict, gboolean *found, ts_action *action,
                                    char **target, GError **error)
{
    const char *first = NULL;

    *found = FALSE;
    *target = NULL;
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
                        "--%s and --%s can't go together", first, name);
        } else if (value != NULL && value[0] == '\0') {
            g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "--%s needs %s", name,
                        options[i].needs);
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

/* Whether the error means that no Tailspin answers the command line there:
 * none runs, or one still starting does, or one from before the command line
 * handed it actions. */
static gboolean nobody_answers(const GError *error)
{
    return g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN) ||
           g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER) ||
           g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD) ||
           g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_INTERFACE) ||
           g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_OBJECT);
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

/* Says why the action couldn't be done, if it couldn't, and takes error: the exit status. */
static int report(GError *error)
{
    if (error == NULL)
        return EXIT_SUCCESS;
    g_dbus_error_strip_remote_error(error);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT))
        g_printerr("tailspin: The Tailspin running for this tailscaled didn't answer in time.\n");
    else
        g_printerr("tailspin: %s\n", error->message);
    if (g_error_matches(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NOT_OPERATOR)) {
        char *command = ts_operator_command(g_get_user_name());

        g_printerr("To make your user the operator of the account in use, run: %s\n", command);
        g_free(command);
    }
    g_error_free(error);
    return EXIT_FAILURE;
}

int ts_command_line_run(const char *app_id, const ts_localapi_addr *addr, ts_action action,
                        const char *target)
{
    GDBusConnection *bus;
    GError *error = NULL;

    /* The errors' D-Bus names, so that a Tailspin's answer reads as the error it sent. */
    ts_actions_error_quark();
    bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (bus != NULL) {
        char *path = object_path(app_id);
        GVariantBuilder parameter;
        GVariant *reply;

        g_variant_builder_init(&parameter, G_VARIANT_TYPE("av"));
        if (target != NULL)
            g_variant_builder_add(&parameter, "v", g_variant_new_string(target));
        reply = g_dbus_connection_call_sync(
            bus, app_id, path, INTERFACE, "Run",
            g_variant_new("(s@av)", ts_action_get_name(action), g_variant_builder_end(&parameter)),
            G_VARIANT_TYPE_UNIT, G_DBUS_CALL_FLAGS_NO_AUTO_START, RUN_TIMEOUT_MS, NULL, &error);
        g_free(path);
        g_object_unref(bus);
        if (reply != NULL) {
            g_variant_unref(reply);
            return EXIT_SUCCESS;
        }
        if (!nobody_answers(error))
            return report(error);
        g_clear_error(&error);
    }
    return report(run_here(addr, action, target));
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
    GVariant *args, *target = NULL;
    const char *name;
    ts_action action;
    gsize n;

    (void)connection;
    (void)sender;
    (void)path;
    (void)interface;
    (void)method; /* Run, the only one */
    g_variant_get(parameters, "(&s@av)", &name, &args);
    n = g_variant_n_children(args);
    if (n == 1)
        g_variant_get_child(args, 0, "v", &target);
    if (!ts_action_from_name(name, &action)) {
        g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
                                              "Tailspin has no action called \"%s\"", name);
    } else if (ts_action_takes_target(action)
                   ? n != 1 || !g_variant_is_of_type(target, G_VARIANT_TYPE_STRING)
                   : n != 0) {
        g_dbus_method_invocation_return_error(
            invocation, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "The action \"%s\" takes %s",
            name, ts_action_takes_target(action) ? "a string" : "no parameter");
    } else {
        Request *request = g_new(Request, 1);

        /* Tailspin keeps running till the answer, though its window closes meanwhile. */
        request->app = g_object_ref(service->app);
        request->invocation = invocation;
        g_application_hold(service->app);
        ts_actions_run(service->actions, action,
                       target != NULL ? g_variant_get_string(target, NULL) : NULL,
                       on_request_done, request);
    }
    if (target != NULL)
        g_variant_unref(target);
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
