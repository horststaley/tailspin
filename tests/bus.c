#include "bus.h"

#include <signal.h>
#include <stdio.h>
#include <sys/prctl.h>

/* In the bus's process, before it starts: it goes when the test does, however the test ends. */
static void end_with_test(gpointer data)
{
    (void)data;
    prctl(PR_SET_PDEATHSIG, SIGTERM);
}

GSubprocess *test_bus_start(const char *suite, const char *config, char **address,
                            gboolean *missing)
{
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE);
    char *option = g_strconcat("--config-file=", config, NULL);
    GError *error = NULL;
    GDataInputStream *out;
    GSubprocess *bus;

    g_subprocess_launcher_set_child_setup(launcher, end_with_test, NULL, NULL);
    bus = g_subprocess_launcher_spawn(launcher, &error, "dbus-daemon", option, "--nofork",
                                      "--print-address=1", NULL);
    g_object_unref(launcher);
    g_free(option);
    *address = NULL;
    *missing = FALSE;
    if (bus == NULL) {
        *missing = g_error_matches(error, G_SPAWN_ERROR, G_SPAWN_ERROR_NOENT);
        if (!*missing)
            fprintf(stderr, "%s: can't start dbus-daemon: %s\n", suite, error->message);
        g_error_free(error);
        return NULL;
    }
    out = g_data_input_stream_new(g_subprocess_get_stdout_pipe(bus));
    g_filter_input_stream_set_close_base_stream(G_FILTER_INPUT_STREAM(out), FALSE);
    *address = g_data_input_stream_read_line(out, NULL, NULL, &error);
    g_object_unref(out);
    if (*address == NULL) {
        fprintf(stderr, "%s: dbus-daemon gave no address: %s\n", suite,
                error != NULL ? error->message : "it ended");
        g_clear_error(&error);
        test_bus_stop(bus);
        return NULL;
    }
    return bus;
}

GDBusConnection *test_bus_connect(const char *suite, const char *address)
{
    GError *error = NULL;
    GDBusConnection *connection = g_dbus_connection_new_for_address_sync(
        address,
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
            G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
        NULL, NULL, &error);

    if (connection == NULL) {
        fprintf(stderr, "%s: can't connect to the test's bus: %s\n", suite, error->message);
        g_error_free(error);
    }
    return connection;
}

void test_bus_stop(GSubprocess *bus)
{
    g_subprocess_force_exit(bus);
    g_subprocess_wait(bus, NULL, NULL);
    g_object_unref(bus);
}
