/* A stand-in for the desktop's notification portal, which a Flatpak's sandbox reaches in place of
 * its notification server, on a test's own bus, as the notifier's and the actions' tests start
 * it: what it was asked to show last. */
#ifndef TAILSPIN_PORTAL_H
#define TAILSPIN_PORTAL_H

#include <gio/gio.h>

typedef struct {
    GDBusConnection *connection;
    guint registration;
    gboolean refuses; /* each notification, as one whose desktop shows none does */
    const char *refusal; /* the D-Bus error it refuses with, if not the portal's NotAllowed */
    guint added;      /* AddNotification calls */
    gboolean got;     /* one came since the test last cleared it */
    char *id, *title, *body, *action, *target;
    char **keys; /* the notification's keys, in the order sent */
} TestPortal;

/* Puts it on the bus at address, as org.freedesktop.portal.Desktop: FALSE, said on stderr after
 * suite, if it can't. */
gboolean test_portal_start(TestPortal *portal, const char *suite, const char *address);

/* Takes it off the bus, as on a desktop without the portal, and frees what it kept. */
void test_portal_stop(TestPortal *portal);

#endif
