/* Tailspin: an unofficial graphical interface for the Tailscale daemon. */
#include <adwaita.h>
#include <errno.h>
#include <glib/gi18n.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/localapi.h"
#include "ui/actions.h"
#include "ui/client.h"
#include "ui/command-line.h"
#include "ui/mini-window.h"
#include "ui/notifier.h"
#include "ui/popover-grab.h"
#ifdef TS_TEST_SCREENSHOTS
#include "ui/screenshot.h"
#endif
#include "ui/search-provider.h"
#include "ui/settings.h"
#include "ui/translations.h"
#include "ui/window.h"

/* How long Tailspin, started by the desktop's search, runs on after the search's last call, unless
 * the search opened its window: D-Bus starts it again for the next search. */
#define SEARCH_SERVICE_MS 10000
/* The platform data's key with which a Tailspin started again with --hidden says so. */
#define HIDDEN_KEY "tailspin-hidden"
#ifdef TS_TEST_SCREENSHOTS
/* What tests/fake_tailscaled.py answers at FAKE_MARKER_PATH, as no tailscaled does. */
#define FAKE_MARKER_PATH "/fake/marker"
#define FAKE_MARKER "Tailspin's fake tailscaled\n"
#endif

/* Tailspin's application: the desktop's search provider goes on D-Bus with it, before it takes its
 * name, so that the provider is there for the first call to the name, which D-Bus may have started
 * Tailspin for. */
#define TS_TYPE_APPLICATION (ts_application_get_type())
G_DECLARE_FINAL_TYPE(TsApplication, ts_application, TS, APPLICATION, AdwApplication)

struct _TsApplication {
    AdwApplication parent_instance;
    TsSearchProvider *search_provider; /* while the application is on the session bus */
};

G_DEFINE_FINAL_TYPE(TsApplication, ts_application, ADW_TYPE_APPLICATION)

static ts_localapi_addr daemon_addr;
/* The screenshot mode, --screenshot and its options, which the tests' build alone has. */
static char *screenshot_folder; /* --screenshot, or NULL */
#ifdef TS_TEST_SCREENSHOTS
static gboolean screenshot_switch; /* --screenshot-switch */
static gboolean screenshot_ping;   /* --screenshot-ping */
static char *screenshot_netcheck;  /* --screenshot-netcheck, or NULL */
static char *screenshot_connection; /* --screenshot-connection, or NULL */
static char *screenshot_policy;    /* --screenshot-policy, or NULL */
static char *screenshot_control_server; /* --screenshot-control-server, or NULL */
static char *screenshot_sharing;   /* --screenshot-sharing, or NULL */
static char *screenshot_file_sharing; /* --screenshot-file-sharing, or NULL */
static gboolean screenshot_file_sharing_change; /* --screenshot-file-sharing-change */
static char *screenshot_groups;    /* --screenshot-groups, or NULL */
static int screenshot_height;      /* --screenshot-height, or 0 */
static ts_netcheck_options netcheck_options;
#endif
static gboolean start_hidden;      /* --hidden */
static gboolean activate_hidden;   /* the start of another Tailspin, handed over, asks for it too */
static int screenshot_status = EXIT_SUCCESS;
static TsSettings *settings; /* once first needed: see get_settings */
static TsActions *actions;   /* once Tailspin is the instance that runs them */
static TsCommandLineService *command_line_service; /* while it answers the command line */

/*
 * Runs the action the options ask for, if any, through the Tailspin running
 * for the same tailscaled or here: its exit status, or -1 if they ask for none.
 */
static int run_action(GVariantDict *options)
{
    static const char *const alone[] = {"hidden", "mini-window",
#ifdef TS_TEST_SCREENSHOTS
                                        "screenshot", "screenshot-switch",
                                        "screenshot-ping", "screenshot-netcheck",
                                        "screenshot-connection", "screenshot-policy",
                                        "screenshot-control-server", "screenshot-sharing",
                                        "screenshot-file-sharing", "screenshot-file-sharing-change",
                                        "screenshot-groups", "screenshot-height",
#endif
    };
    gboolean found, notify;
    GError *error = NULL;
    ts_action action;
    char *target, *id;
    int status;

    if (!ts_command_line_get_action(options, &found, &action, &target, &notify, &error)) {
        g_printerr(_("tailspin: %s\n"), error->message);
        g_error_free(error);
        return EXIT_FAILURE;
    }
    if (!found)
        return -1;
    for (size_t i = 0; i < G_N_ELEMENTS(alone); i++) {
        if (g_variant_dict_contains(options, alone[i])) {
            g_printerr(_("tailspin: --%s doesn't go with --%s\n"), ts_action_get_name(action),
                       alone[i]);
            g_free(target);
            return EXIT_FAILURE;
        }
    }
    if (g_variant_dict_contains(options, G_OPTION_REMAINING)) {
        g_printerr(_("tailspin: --%s doesn't go with files to send\n"), ts_action_get_name(action));
        g_free(target);
        return EXIT_FAILURE;
    }
    id = ts_client_app_id(TS_APP_ID, &daemon_addr);
    status = ts_command_line_run(id, &daemon_addr, action, target, notify);
    g_free(id);
    g_free(target);
    return status;
}

/*
 * Shows the mini window, through the application's action: here, or in the
 * Tailspin already running for the same tailscaled. Returns the exit status.
 */
static int show_mini_window(GApplication *app)
{
    GError *error = NULL;

    if (!g_application_register(app, NULL, &error)) {
        g_printerr(_("tailspin: %s\n"), error->message);
        g_error_free(error);
        return EXIT_FAILURE;
    }
    g_action_group_activate_action(G_ACTION_GROUP(app), "mini-window", NULL);
    return EXIT_SUCCESS;
}

/*
 * Sends the files named on the command line, as GApplication would if the
 * options hadn't taken them: opened here, or in the Tailspin already running.
 * Returns the exit status.
 */
static int open_files(GApplication *app, char **paths)
{
    guint n = g_strv_length(paths);
    GError *error = NULL;
    GFile **files;

    if (!g_application_register(app, NULL, &error)) {
        g_printerr(_("tailspin: %s\n"), error->message);
        g_error_free(error);
        return EXIT_FAILURE;
    }
    files = g_new(GFile *, n);
    for (guint i = 0; i < n; i++)
        files[i] = g_file_new_for_commandline_arg(paths[i]);
    g_application_open(app, files, (int)n, "");
    for (guint i = 0; i < n; i++)
        g_object_unref(files[i]);
    g_free(files);
    return EXIT_SUCCESS;
}

#ifdef TS_TEST_SCREENSHOTS
/*
 * Whether the fake tailscaled listens at addr, answering with its marker: the
 * screenshot mode runs against it alone, as some of its options change
 * tailscaled's state, or try changes the window must refuse.
 */
static gboolean is_fake(const ts_localapi_addr *addr)
{
    ts_localapi_response resp;
    gboolean fake = ts_localapi_request(addr, "GET", FAKE_MARKER_PATH, NULL, 0,
                                        TS_LOCALAPI_TIMEOUT_MS, 4096, &resp) == TS_LOCALAPI_OK &&
                    resp.status == 200 && resp.body_len == strlen(FAKE_MARKER) &&
                    memcmp(resp.body, FAKE_MARKER, resp.body_len) == 0;

    ts_localapi_response_free(&resp);
    return fake;
}
#endif

static gint on_handle_local_options(GApplication *app, GVariantDict *options, gpointer data)
{
    const char *spec = NULL;
    gboolean socket_given, mini_window;
    char **files;
    int status;

    (void)data;
    if (g_variant_dict_contains(options, "version")) {
        g_print("Tailspin %s\n", TS_VERSION);
        return EXIT_SUCCESS;
    }
    socket_given = g_variant_dict_lookup(options, "socket", "&s", &spec);
    /* Started by D-Bus for the desktop's search, as its service file has it, Tailspin is the
     * default socket's, whose name D-Bus started it for, whatever TAILSPIN_SOCKET says. */
    if (!socket_given && (g_application_get_flags(app) & G_APPLICATION_IS_SERVICE) == 0)
        spec = g_getenv("TAILSPIN_SOCKET");
    if (!ts_localapi_addr_parse(spec, &daemon_addr)) {
        g_printerr(_("tailspin: can't use \"%s\" as tailscaled's address\n"), spec);
        return EXIT_FAILURE;
    }
    status = run_action(options);
    if (status >= 0)
        return status;
    g_variant_dict_lookup(options, "hidden", "b", &start_hidden);
    mini_window = g_variant_dict_contains(options, "mini-window");
    if (mini_window && start_hidden) {
        g_printerr(_("tailspin: --mini-window doesn't go with --hidden\n"));
        return EXIT_FAILURE;
    }
    if (mini_window && g_variant_dict_contains(options, G_OPTION_REMAINING)) {
        g_printerr(_("tailspin: --mini-window doesn't go with files to send\n"));
        return EXIT_FAILURE;
    }
#ifdef TS_TEST_SCREENSHOTS
    /* Untranslated, as the tests' build alone has the screenshot mode. */
    if (mini_window && g_variant_dict_contains(options, "screenshot")) {
        g_printerr("tailspin: --mini-window doesn't go with --screenshot\n");
        return EXIT_FAILURE;
    }
    g_variant_dict_lookup(options, "screenshot-switch", "b", &screenshot_switch);
    if (screenshot_switch && !g_variant_dict_contains(options, "screenshot")) {
        g_printerr("tailspin: --screenshot-switch goes with --screenshot\n");
        return EXIT_FAILURE;
    }
    g_variant_dict_lookup(options, "screenshot-ping", "b", &screenshot_ping);
    if (screenshot_ping && !g_variant_dict_contains(options, "screenshot")) {
        g_printerr("tailspin: --screenshot-ping goes with --screenshot\n");
        return EXIT_FAILURE;
    }
    if (g_variant_dict_lookup(options, "screenshot-policy", "s", &screenshot_policy) &&
        (!g_variant_dict_contains(options, "screenshot") || screenshot_policy[0] == '\0' ||
         strchr(screenshot_policy, '/') != NULL)) {
        g_printerr("tailspin: --screenshot-policy goes with --screenshot, and takes a name for "
                   "the pages\n");
        return EXIT_FAILURE;
    }
    if (g_variant_dict_lookup(options, "screenshot-control-server", "s",
                              &screenshot_control_server) &&
        (!g_variant_dict_contains(options, "screenshot") || screenshot_policy != NULL ||
         screenshot_control_server[0] == '\0' || strchr(screenshot_control_server, '/') != NULL)) {
        g_printerr("tailspin: --screenshot-control-server goes with --screenshot, not with "
                   "--screenshot-policy, and takes a name for its page\n");
        return EXIT_FAILURE;
    }
    /* Its network check's probes go where --screenshot-netcheck's do, never to this machine's router. */
    if (g_variant_dict_lookup(options, "screenshot-connection", "s", &screenshot_connection) &&
        (!g_variant_dict_contains(options, "screenshot") ||
         !g_variant_dict_contains(options, "screenshot-netcheck") || screenshot_policy != NULL ||
         screenshot_control_server != NULL || screenshot_connection[0] == '\0' ||
         strchr(screenshot_connection, '/') != NULL)) {
        g_printerr("tailspin: --screenshot-connection goes with --screenshot and "
                   "--screenshot-netcheck, not with --screenshot-policy or "
                   "--screenshot-control-server, and takes a name for its page\n");
        return EXIT_FAILURE;
    }
    if (g_variant_dict_lookup(options, "screenshot-sharing", "s", &screenshot_sharing) &&
        (!g_variant_dict_contains(options, "screenshot") || screenshot_policy != NULL ||
         screenshot_control_server != NULL || screenshot_connection != NULL ||
         screenshot_sharing[0] == '\0' || strchr(screenshot_sharing, '/') != NULL)) {
        g_printerr("tailspin: --screenshot-sharing goes with --screenshot, not with "
                   "--screenshot-policy, --screenshot-control-server or --screenshot-connection, "
                   "and takes a name for its pages\n");
        return EXIT_FAILURE;
    }
    if (g_variant_dict_lookup(options, "screenshot-file-sharing", "s", &screenshot_file_sharing) &&
        (!g_variant_dict_contains(options, "screenshot") || screenshot_policy != NULL ||
         screenshot_control_server != NULL || screenshot_connection != NULL ||
         screenshot_sharing != NULL || screenshot_file_sharing[0] == '\0' ||
         strchr(screenshot_file_sharing, '/') != NULL)) {
        g_printerr("tailspin: --screenshot-file-sharing goes with --screenshot, not with "
                   "--screenshot-policy, --screenshot-control-server, --screenshot-connection "
                   "or --screenshot-sharing, and takes a name for its page\n");
        return EXIT_FAILURE;
    }
    g_variant_dict_lookup(options, "screenshot-file-sharing-change", "b",
                          &screenshot_file_sharing_change);
    if (screenshot_file_sharing_change && screenshot_file_sharing == NULL) {
        g_printerr("tailspin: --screenshot-file-sharing-change goes with "
                   "--screenshot-file-sharing\n");
        return EXIT_FAILURE;
    }
    if (g_variant_dict_lookup(options, "screenshot-groups", "s", &screenshot_groups) &&
        (!g_variant_dict_contains(options, "screenshot") || screenshot_policy != NULL ||
         screenshot_control_server != NULL || screenshot_connection != NULL ||
         screenshot_sharing != NULL || screenshot_file_sharing != NULL ||
         screenshot_groups[0] == '\0' || strchr(screenshot_groups, '/') != NULL)) {
        g_printerr("tailspin: --screenshot-groups goes with --screenshot, not with "
                   "--screenshot-policy, --screenshot-control-server, --screenshot-connection, "
                   "--screenshot-sharing or --screenshot-file-sharing, and takes a name for its "
                   "pages\n");
        return EXIT_FAILURE;
    }
    if (g_variant_dict_lookup(options, "screenshot-height", "i", &screenshot_height) &&
        (!g_variant_dict_contains(options, "screenshot") || screenshot_height <= 0)) {
        g_printerr("tailspin: --screenshot-height goes with --screenshot, and takes the window's "
                   "height in pixels\n");
        return EXIT_FAILURE;
    }
    if (g_variant_dict_lookup(options, "screenshot-netcheck", "s", &screenshot_netcheck)) {
        unsigned pxp, upnp, http;
        char end;

        if (!g_variant_dict_contains(options, "screenshot")) {
            g_printerr("tailspin: --screenshot-netcheck goes with --screenshot\n");
            return EXIT_FAILURE;
        }
        if (sscanf(screenshot_netcheck, "%u,%u,%u%c", &pxp, &upnp, &http, &end) != 3 || pxp == 0 ||
            pxp > 65535 || upnp == 0 || upnp > 65535 || http == 0 || http > 65535) {
            g_printerr("tailspin: --screenshot-netcheck takes three ports, as 5351,1900,80\n");
            return EXIT_FAILURE;
        }
        /* The router and its multicast group are a test's, on this machine. */
        netcheck_options.gateway.s_addr = netcheck_options.upnp_group.s_addr = htonl(INADDR_LOOPBACK);
        netcheck_options.pxp_port = (uint16_t)pxp;
        netcheck_options.upnp_port = (uint16_t)upnp;
        netcheck_options.http_port = (uint16_t)http;
    }
    if (g_variant_dict_lookup(options, "screenshot", "^ay", &screenshot_folder)) {
        /* So that it never saves the pages of this computer's tailnet by mistake. */
        if (!socket_given || spec[0] == '\0') {
            g_printerr("tailspin: --screenshot needs --socket, the address of the tailscaled "
                       "to show\n");
            return EXIT_FAILURE;
        }
        /* Nor changes its tailscaled, as some of the options do, or try to. */
        if (!is_fake(&daemon_addr)) {
            g_printerr("tailspin: --screenshot runs against the tests' fake tailscaled alone, "
                       "which isn't at %s\n", spec);
            return EXIT_FAILURE;
        }
        if (g_mkdir_with_parents(screenshot_folder, 0777) != 0) {
            g_printerr("tailspin: can't make the folder \"%s\": %s\n", screenshot_folder,
                       g_strerror(errno));
            return EXIT_FAILURE;
        }
    }
#endif
    if (screenshot_folder != NULL) {
        /* Not handed over to a Tailspin already running, which wouldn't save the pictures. */
        g_application_set_flags(app, g_application_get_flags(app) | G_APPLICATION_NON_UNIQUE);
        /* In English, whatever the locale, as it finds and checks the pages by their English text;
         * GTK, as it starts, would set the locale's messages again. */
        gtk_disable_setlocale();
        setlocale(LC_MESSAGES, "C");
    } else {
        /* One Tailspin for each tailscaled: started again with the same address, it shows the
         * window of the one running, hidden in the tray or not; with another, it runs apart,
         * never handing over to one that talks to another daemon. */
        char *id = ts_client_app_id(TS_APP_ID, &daemon_addr);

        g_application_set_application_id(app, id);
        g_free(id);
    }
    if (mini_window)
        return show_mini_window(app);
    if (g_variant_dict_lookup(options, G_OPTION_REMAINING, "^aay", &files)) {
        status = open_files(app, files);
        g_strfreev(files);
        return status;
    }
    return -1;
}

/* Which window to show: the one in use (see ts_window_present), the full one
 * or the mini one, or none, starting hidden. */
typedef enum { SHOW_IN_USE, SHOW_FULL, SHOW_MINI, SHOW_HIDDEN } Show;

static void present(TsWindow *window, Show how)
{
    if (how == SHOW_FULL)
        ts_window_present_full(window);
    else if (how == SHOW_MINI)
        ts_window_present_mini(window);
    else
        ts_window_present(window);
}

/* Tailspin's own settings, read as a window or the desktop's search first needs them. */
static TsSettings *get_settings(void)
{
    if (settings == NULL) {
        /* --screenshot only reads: its settings stay in memory. */
        char *path = screenshot_folder == NULL ? ts_settings_default_path() : NULL;
        settings = ts_settings_new(path);
        g_free(path);
    }
    return settings;
}

/* Tailspin's window, hidden in the tray or not, or NULL. */
static TsWindow *find_window(GApplication *app)
{
    for (GList *l = gtk_application_get_windows(GTK_APPLICATION(app)); l != NULL; l = l->next) {
        if (TS_IS_WINDOW(l->data))
            return l->data;
    }
    return NULL;
}

/* Shows Tailspin's window as asked, made now if there's none yet, unless
 * starting hidden: the window. */
static TsWindow *show_window(GApplication *app, Show how)
{
    GDBusConnection *connection = g_application_get_dbus_connection(app);
    TsWindow *created = find_window(app);

    if (created != NULL) { /* started again, or the window hidden in the tray */
        present(created, how);
        return created;
    }
    created = ts_window_new(ADW_APPLICATION(app), &daemon_addr, get_settings(), actions);
#ifdef TS_TEST_SCREENSHOTS
    if (screenshot_folder != NULL) {
        /* No tray icon: the pictures are the window's alone. */
        ts_screenshot_start(created, screenshot_folder, screenshot_switch,
                            screenshot_netcheck != NULL ? &netcheck_options : NULL, screenshot_ping,
                            screenshot_connection, screenshot_policy, screenshot_control_server,
                            screenshot_sharing, screenshot_file_sharing,
                            screenshot_file_sharing_change, screenshot_groups, screenshot_height,
                            &screenshot_status);
        ts_window_present(created);
        return created;
    }
#endif
    /* One the desktop's search started is the user's now: it ends with its last window. */
    g_application_set_inactivity_timeout(app, 0);
    ts_window_follow_networks(created);
    if (connection != NULL) {
        char *bus = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SESSION, NULL, NULL);

        if (bus != NULL)
            ts_window_add_tray(created, bus, TS_APP_ID);
        g_free(bus);
    }
    if (how == SHOW_HIDDEN)
        ts_window_start_hidden(created);
    else
        present(created, how);
    return created;
}

/*
 * An action ended. If it failed, and no window is open to say why, as when the
 * last closed while it ran, a desktop notification says it, as --notify does,
 * before the action lets Tailspin go; no window opens for it. Not for one who
 * says why itself, as the command line does.
 */
static void on_action_done(TsActions *self, int action, gboolean sent, const GError *error,
                           GVariant *platform_data, gpointer app)
{
    GDBusConnection *bus = g_application_get_dbus_connection(app);
    gboolean reported = FALSE;

    (void)self;
    (void)sent;
    if (platform_data != NULL)
        g_variant_lookup(platform_data, "reports-failures", "b", &reported);
    /* A window, hidden in the tray or not, says why itself. */
    if (error != NULL && !reported && bus != NULL && find_window(app) == NULL)
        ts_command_line_notify_failure(bus, (ts_action)action, error);
}

/* What the desktop's search searches: what the window shows, as it last read tailscaled's state;
 * without a window, the search reads it itself. */
static gboolean search_state(TsSearchState *state, gpointer app)
{
    TsWindow *window = find_window(app);

    if (window == NULL)
        return FALSE;
    state->snapshot = ts_window_get_snapshot(window);
    state->pins = ts_window_get_pins(window);
    state->show_offline = ts_window_shows_offline(window);
    return TRUE;
}

/* A call of the desktop's search keeps Tailspin running till it's answered, and, started by the
 * search, for SEARCH_SERVICE_MS after. */
static void search_hold(gpointer app)
{
    g_application_hold(app);
}

static void search_release(gpointer app)
{
    g_application_release(app);
}

/* A device chosen in the desktop's search: its page, in the full window, once that has read
 * tailscaled's state, as one the search opens hasn't yet. */
static void search_show_device(const char *id, gpointer app)
{
    ts_window_show_peer(show_window(app, SHOW_FULL), id);
}

static void search_show_service(const char *name, gpointer app)
{
    ts_window_show_service(show_window(app, SHOW_FULL), name);
}

/* The desktop's search, asked to search in Tailspin: the window's search, for the same words. */
static void search_in_window(const char *text, gpointer app)
{
    TsWindow *window = show_window(app, SHOW_FULL);

    g_action_group_activate_action(G_ACTION_GROUP(window), "search", NULL);
    ts_window_search(window, text);
}

static gboolean ts_application_dbus_register(GApplication *app, GDBusConnection *connection,
                                             const char *path, GError **error)
{
    static const TsSearchProviderCallbacks callbacks = {
        search_state,       search_hold,         search_release,
        search_show_device, search_show_service, search_in_window,
    };
    TsApplication *self = TS_APPLICATION(app);
    char *provider_path = g_strconcat(path, TS_SEARCH_PROVIDER_PATH, NULL);
    GError *provider_error = NULL;

    if (!G_APPLICATION_CLASS(ts_application_parent_class)->dbus_register(app, connection, path,
                                                                           error)) {
        g_free(provider_path);
        return FALSE;
    }
    self->search_provider = ts_search_provider_new(connection, provider_path, &daemon_addr,
                                                   get_settings(), &callbacks, app,
                                                   &provider_error);
    if (self->search_provider == NULL) {
        /* Tailspin runs on without it. */
        g_message("The desktop's search can't find Tailspin's devices: %s",
                  provider_error->message);
        g_error_free(provider_error);
    }
    g_free(provider_path);
    return TRUE;
}

static void ts_application_dbus_unregister(GApplication *app, GDBusConnection *connection,
                                           const char *path)
{
    g_clear_pointer(&TS_APPLICATION(app)->search_provider, ts_search_provider_free);
    G_APPLICATION_CLASS(ts_application_parent_class)->dbus_unregister(app, connection, path);
}

/* Started again with --hidden, Tailspin asks the one running to start hidden too, which counts
 * while that one has no window yet, as when the desktop's search started it. */
static void ts_application_add_platform_data(GApplication *app, GVariantBuilder *builder)
{
    G_APPLICATION_CLASS(ts_application_parent_class)->add_platform_data(app, builder);
    if (start_hidden)
        g_variant_builder_add(builder, "{sv}", HIDDEN_KEY, g_variant_new_boolean(TRUE));
}

static void ts_application_before_emit(GApplication *app, GVariant *platform_data)
{
    G_APPLICATION_CLASS(ts_application_parent_class)->before_emit(app, platform_data);
    activate_hidden = FALSE;
    g_variant_lookup(platform_data, HIDDEN_KEY, "b", &activate_hidden);
}

static void ts_application_class_init(TsApplicationClass *klass)
{
    GApplicationClass *app_class = G_APPLICATION_CLASS(klass);

    app_class->dbus_register = ts_application_dbus_register;
    app_class->dbus_unregister = ts_application_dbus_unregister;
    app_class->add_platform_data = ts_application_add_platform_data;
    app_class->before_emit = ts_application_before_emit;
}

static void ts_application_init(TsApplication *self)
{
    (void)self;
}

/* Once Tailspin is the instance that runs its actions: they go on D-Bus as the
 * application's, and the command line hands them over. */
static void on_startup(GApplication *app, gpointer data)
{
    (void)data;
    /* Started by the desktop's search, as its D-Bus service file has it, with no window. */
    if ((g_application_get_flags(app) & G_APPLICATION_IS_SERVICE) != 0)
        g_application_set_inactivity_timeout(app, SEARCH_SERVICE_MS);
    ts_popover_grab_fix(gdk_display_get_default());
    actions = ts_actions_new(&daemon_addr);
    ts_actions_add_to(actions, G_ACTION_MAP(app));
    g_signal_connect(actions, "done", G_CALLBACK(on_action_done), app);
    command_line_service = ts_command_line_service_new(app, actions);
}

static void on_shutdown(GApplication *app, gpointer data)
{
    (void)app;
    (void)data;
    g_clear_pointer(&command_line_service, ts_command_line_service_free);
}

/* Started, or started again: its window, hidden as the start asks, if it's made now. */
static void on_activate(GApplication *app, gpointer data)
{
    (void)data;
    show_window(app, start_hidden || activate_hidden ? SHOW_HIDDEN : SHOW_IN_USE);
    activate_hidden = FALSE;
}

/* Files named on the command line, here or by a Tailspin started again: to send, from the full
 * window. */
static void on_open(GApplication *app, GFile **files, int n, const char *hint, gpointer data)
{
    TsWindow *window = show_window(app, SHOW_FULL);

    (void)hint;
    (void)data;
    if (screenshot_folder == NULL && n > 0)
        ts_window_send_opened(window, files, (guint)n);
}

/* --mini-window, here or from a Tailspin started with it. */
static void on_mini_window(GSimpleAction *action, GVariant *parameter, gpointer app)
{
    (void)action;
    (void)parameter;
    show_window(app, SHOW_MINI);
}

/* A notification sent through the desktop's portal, as in a Flatpak, was clicked: the portal
 * activates this, with the notification's kind, starting Tailspin first if it isn't running. */
static void on_open_notification(GSimpleAction *action, GVariant *parameter, gpointer app)
{
    TsWindow *window = find_window(app);

    (void)action;
    if (window == NULL) /* made hidden, as the click shows the window it needs */
        window = show_window(app, SHOW_HIDDEN);
    ts_window_open_notification(window, g_variant_get_string(parameter, NULL));
}

/* Closes the windows for good, which quits once the last is gone: unlike
 * g_application_quit, this lets a logout under way finish, as the window
 * then only hides until the answer. */
static void quit_windows(gpointer app)
{
    GList *windows = g_list_copy(gtk_application_get_windows(GTK_APPLICATION(app)));

    for (GList *l = windows; l != NULL; l = l->next) /* closing takes a window off the list */
        g_object_ref(l->data);
    for (GList *l = windows; l != NULL; l = l->next) {
        if (TS_IS_WINDOW(l->data))
            ts_window_quit(TS_WINDOW(l->data));
        else if (!TS_IS_MINI_WINDOW(l->data)) /* which goes with its window */
            gtk_window_close(GTK_WINDOW(l->data));
    }
    g_list_free_full(windows, g_object_unref);
}

/* From an idle: Quit in the tray icon's menu runs inside the icon's D-Bus
 * call, and the icon goes with the window. */
static void on_quit(GSimpleAction *action, GVariant *parameter, gpointer app)
{
    (void)action;
    (void)parameter;
    g_idle_add_once(quit_windows, app);
}

int main(int argc, char **argv)
{
    static const GActionEntry entries[] = {
        {"quit", on_quit, NULL, NULL, NULL, {0}},
        {"mini-window", on_mini_window, NULL, NULL, NULL, {0}},
        {TS_NOTIFIER_ACTION, on_open_notification, "s", NULL, NULL, {0}},
    };
    static const char *const quit_accels[] = {"<Control>q", NULL};
    static const char *const refresh_accels[] = {"<Control>r", "F5", NULL};
    static const char *const search_accels[] = {"<Control>f", NULL};
    static const char *const preferences_accels[] = {"<Control>comma", NULL};
    static const GOptionEntry files_entry[] = {
        {G_OPTION_REMAINING, 0, G_OPTION_FLAG_NONE, G_OPTION_ARG_FILENAME_ARRAY, NULL, NULL,
         N_("[FILE…]")},
        G_OPTION_ENTRY_NULL,
    };
    /* GApplication translates its options' text as it shows it, but not its summary; the one with a
     * value in it is translated as it's formatted here. */
    char *socket_help;
    AdwApplication *app;
    int status;

    ts_translations_init();
    app = g_object_new(TS_TYPE_APPLICATION, "application-id", TS_APP_ID, "flags",
                       G_APPLICATION_HANDLES_OPEN, NULL);
    /* Translators: keep unix:PATH, tcp:IP:PORT and $TAILSPIN_SOCKET; %s is a socket's path. */
    socket_help = g_strdup_printf(_("Where tailscaled listens: an absolute socket path, unix:PATH, "
                                    "or tcp:IP:PORT with a numeric IP ([::1] for IPv6). Default: "
                                    "$TAILSPIN_SOCKET, else %s"),
                                  TS_LOCALAPI_DEFAULT_SOCKET);
    g_application_add_main_option(G_APPLICATION(app), "socket", 's', G_OPTION_FLAG_NONE,
                                  G_OPTION_ARG_STRING, socket_help, N_("ADDRESS"));
#ifdef TS_TEST_SCREENSHOTS
    /* Untranslated, as the tests' build alone has the screenshot mode. */
    g_application_add_main_option(G_APPLICATION(app), "screenshot", 0, G_OPTION_FLAG_NONE,
                                  G_OPTION_ARG_FILENAME,
                                  "With --socket, the tests' fake tailscaled's address, as it runs "
                                  "against no other, save the pages the window shows, in English, "
                                  "as PNG files in FOLDER, then quit; it only reads tailscaled's "
                                  "state",
                                  "FOLDER");
    g_application_add_main_option(G_APPLICATION(app), "screenshot-switch", 0, G_OPTION_FLAG_NONE,
                                  G_OPTION_ARG_NONE,
                                  "With --screenshot, also switch tailscaled to another saved "
                                  "account, as the menu does, and save that page; tailscaled "
                                  "stays on that account. For tests against a fake tailscaled",
                                  NULL);
    g_application_add_main_option(G_APPLICATION(app), "screenshot-ping", 0, G_OPTION_FLAG_NONE,
                                  G_OPTION_ARG_NONE,
                                  "With --screenshot, also ping the last device listed online "
                                  "from its page, with the page's Ping button, and save that "
                                  "page with the replies",
                                  NULL);
    g_application_add_main_option(G_APPLICATION(app), "screenshot-netcheck", 0, G_OPTION_FLAG_NONE,
                                  G_OPTION_ARG_STRING,
                                  "With --screenshot, also check the network and save that page, "
                                  "asking 127.0.0.1 on these ports, a test's, in place of the "
                                  "router's NAT-PMP and PCP, UPnP and the DERP servers' HTTP",
                                  "PXP,UPNP,HTTP");
    g_application_add_main_option(G_APPLICATION(app), "screenshot-connection", 0,
                                  G_OPTION_FLAG_NONE, G_OPTION_ARG_STRING,
                                  "With --screenshot and --screenshot-netcheck, while connected, "
                                  "save instead one page, as NAME: the last device listed "
                                  "online's, once its Connection's Check has checked the "
                                  "connection",
                                  "NAME");
    g_application_add_main_option(G_APPLICATION(app), "screenshot-policy", 0, G_OPTION_FLAG_NONE,
                                  G_OPTION_ARG_STRING,
                                  "With --screenshot, save instead the pages that show what the "
                                  "administrator's policy and tailscaled's lock or hide, as NAME "
                                  "and NAME-..., and check that the window refuses what "
                                  "Tailspin's policy locks or hides",
                                  "NAME");
    g_application_add_main_option(G_APPLICATION(app), "screenshot-control-server", 0,
                                  G_OPTION_FLAG_NONE, G_OPTION_ARG_STRING,
                                  "With --screenshot, while logged out, change the control server "
                                  "to " CHANGED_CONTROL_URL " as Change… does, and save instead "
                                  "that page, as NAME; tailscaled stays on that server. For tests "
                                  "against a fake tailscaled",
                                  "NAME");
    g_application_add_main_option(G_APPLICATION(app), "screenshot-sharing", 0, G_OPTION_FLAG_NONE,
                                  G_OPTION_ARG_STRING,
                                  "With --screenshot, save instead the Web Sharing page, as "
                                  "NAME, and while it can share, its Share a Port dialog filled "
                                  "in to share port 3000 with the internet, but not sent, as "
                                  "NAME-share-port",
                                  "NAME");
    g_application_add_main_option(G_APPLICATION(app), "screenshot-file-sharing", 0,
                                  G_OPTION_FLAG_NONE, G_OPTION_ARG_STRING,
                                  "With --screenshot, save instead the File Sharing page, as "
                                  "NAME",
                                  "NAME");
    g_application_add_main_option(G_APPLICATION(app), "screenshot-file-sharing-change", 0,
                                  G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE,
                                  "With --screenshot-file-sharing, save instead its first "
                                  "share's Rename dialog, as NAME, then rename that share, "
                                  "share the root folder and stop the second share, and save "
                                  "the page, as NAME-changed. For tests against a fake "
                                  "tailscaled",
                                  NULL);
    g_application_add_main_option(G_APPLICATION(app), "screenshot-groups", 0, G_OPTION_FLAG_NONE,
                                  G_OPTION_ARG_STRING,
                                  "With --screenshot, save instead the devices by person, two "
                                  "groups collapsed, as NAME, and a search for the collapsed "
                                  "person's name, as NAME-search",
                                  "NAME");
    g_application_add_main_option(G_APPLICATION(app), "screenshot-height", 0, G_OPTION_FLAG_NONE,
                                  G_OPTION_ARG_INT,
                                  "With --screenshot, make the window this many pixels high, "
                                  "rather than 1100",
                                  "PIXELS");
#endif
    g_application_add_main_option(G_APPLICATION(app), "hidden", 0, G_OPTION_FLAG_NONE,
                                  G_OPTION_ARG_NONE,
                                  N_("Start with the window hidden, as the desktop's tray shows "
                                     "Tailspin's icon, which shows the window; if no tray shows the "
                                     "icon within 10 seconds, or the icon is turned off in "
                                     "Preferences, the window shows"),
                                  NULL);
    g_application_add_main_option(G_APPLICATION(app), "mini-window", 0, G_OPTION_FLAG_NONE,
                                  G_OPTION_ARG_NONE,
                                  N_("Show the mini window, a compact one, in place of the full "
                                     "window, in the Tailspin running for the same tailscaled, or "
                                     "in a new one; Tailspin then starts with it till the full "
                                     "window shows again"),
                                  NULL);
    ts_command_line_add_options(G_APPLICATION(app));
    g_application_add_main_option(G_APPLICATION(app), "version", 0, G_OPTION_FLAG_NONE,
                                  G_OPTION_ARG_NONE, N_("Print Tailspin's version, then quit"), NULL);
    /* Files to send: the options take them, so that an action can refuse them. */
    g_application_add_main_option_entries(G_APPLICATION(app), files_entry);
    g_application_set_option_context_summary(
        G_APPLICATION(app), _("An unofficial graphical interface for the Tailscale daemon."));
    g_action_map_add_action_entries(G_ACTION_MAP(app), entries, G_N_ELEMENTS(entries), app);
    gtk_application_set_accels_for_action(GTK_APPLICATION(app), "app.quit", quit_accels);
    gtk_application_set_accels_for_action(GTK_APPLICATION(app), "win.refresh", refresh_accels);
    gtk_application_set_accels_for_action(GTK_APPLICATION(app), "win.search", search_accels);
    gtk_application_set_accels_for_action(GTK_APPLICATION(app), "win.preferences", preferences_accels);
    g_signal_connect(app, "handle-local-options", G_CALLBACK(on_handle_local_options), NULL);
    g_signal_connect(app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(app, "shutdown", G_CALLBACK(on_shutdown), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(app, "open", G_CALLBACK(on_open), NULL);
    status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    g_free(socket_help);
    g_clear_object(&actions);
    ts_settings_free(settings);
    g_free(screenshot_folder);
#ifdef TS_TEST_SCREENSHOTS
    g_free(screenshot_netcheck);
    g_free(screenshot_connection);
    g_free(screenshot_policy);
    g_free(screenshot_control_server);
    g_free(screenshot_sharing);
    g_free(screenshot_file_sharing);
    g_free(screenshot_groups);
#endif
    return status != EXIT_SUCCESS ? status : screenshot_status;
}
