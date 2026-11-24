/*
 * Stands in for NetworkManager on a test's own bus, as much of its D-Bus API
 * as Tailspin reads: the manager's primary connection and active ones, with
 * PropertiesChanged as they change; the settings' connections, with
 * NewConnection, ConnectionRemoved and each connection's Updated; each
 * connection's settings; and each active connection's properties, with
 * StateChanged as its state changes. GIO alone.
 */
#ifndef TAILSPIN_TEST_NETWORKMANAGER_H
#define TAILSPIN_TEST_NETWORKMANAGER_H

#include <gio/gio.h>

typedef struct _FakeNM FakeNM;

/* Connects to the bus at address, serves NetworkManager's objects there, and owns its name;
 * NULL, saying why on stderr, if it can't. */
FakeNM *fake_nm_new(const char *address);

/* Gives up the name, as NetworkManager going away does, and stops serving. */
void fake_nm_free(FakeNM *nm);

/* Saves a connection: a Wi-Fi network's, its SSID len bytes, in mode ("infrastructure", "ap"...,
 * or NULL for none given), a wired one's, or one of another type, such as "vpn". Returns its ID,
 * for the calls below. */
guint fake_nm_add_wifi(FakeNM *nm, const char *id, const void *ssid, gsize len, const char *mode);
guint fake_nm_add_wired(FakeNM *nm, const char *id, const char *uuid);
guint fake_nm_add_other(FakeNM *nm, const char *id, const char *type);

/* Renames a connection, with its Updated signal. */
void fake_nm_rename(FakeNM *nm, guint connection, const char *id);

/* Deletes a connection, with ConnectionRemoved; one active stays active. */
void fake_nm_remove(FakeNM *nm, guint connection);

/*
 * Makes these connections the active ones, in this order, the first the primary
 * one, each with its State, 2 (activated) for them all unless states says
 * otherwise, with PropertiesChanged; n 0 for none, the primary "/". An active
 * connection keeps its object while it stays active.
 */
void fake_nm_set_active(FakeNM *nm, const guint *connections, const guint32 *states, gsize n);

/* Changes an active connection's state alone, with StateChanged, as NetworkManager does as one
 * comes up: the manager's properties stay as they are. */
void fake_nm_set_state(FakeNM *nm, guint connection, guint32 state);

/* Whether the first active connection is the primary one, as unless set otherwise; else the
 * primary is "/", as when no connection has the default route. Says so with PropertiesChanged. */
void fake_nm_set_primary(FakeNM *nm, gboolean primary);

/* Says the primary and active connections changed, as they are, as NetworkManager may. */
void fake_nm_announce(FakeNM *nm);

/* Flushes what it sent, so that the bus has it before the test waits. */
void fake_nm_flush(FakeNM *nm);

#endif
