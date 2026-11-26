/* A D-Bus daemon of a test's own, as the tray icon's, the actions', the notifier's, the networks'
 * and the search provider's tests start with tests/dbus.conf, and their connections to it. */
#ifndef TAILSPIN_BUS_H
#define TAILSPIN_BUS_H

#include <gio/gio.h>

/*
 * Starts dbus-daemon with the config file config, which goes when the test does, however the test
 * ends; returns it, with its address in *address, to g_free. NULL on failure, *missing if
 * dbus-daemon isn't installed, and else said on stderr after suite, the test's name.
 */
GSubprocess *test_bus_start(const char *suite, const char *config, char **address,
                            gboolean *missing);

/* Connects to the bus at address, as one of its clients; NULL, said on stderr after suite, if it
 * can't. */
GDBusConnection *test_bus_connect(const char *suite, const char *address);

/* Stops the bus test_bus_start started, and frees it. */
void test_bus_stop(GSubprocess *bus);

#endif
