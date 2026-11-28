/*
 * Desktop notifications through the desktop's notification server, org.freedesktop.Notifications,
 * on a bus: each of a kind in place of the one before, and clicking one hands its kind back.
 * What it knew of a server goes with it, as one that comes after it numbers its notifications anew.
 * In a Flatpak, whose sandbox has no notification server, through the desktop's notification
 * portal instead, which takes each kind's notification by the kind, in place of the one before
 * too, and hands a click to the application's TS_NOTIFIER_ACTION. GIO alone.
 */
#ifndef TAILSPIN_NOTIFIER_H
#define TAILSPIN_NOTIFIER_H

#include <gio/gio.h>

/* The application's action, with the kind as its string parameter, that the portal activates as
 * a notification is clicked; the application then hands the click to ts_notifier_clicked. */
#define TS_NOTIFIER_ACTION "open-notification"

/* The desktop's notification portal, which a Flatpak's notifications go through. */
#define TS_PORTAL_NAME "org.freedesktop.portal.Desktop"
#define TS_PORTAL_PATH "/org/freedesktop/portal/desktop"
#define TS_PORTAL_NOTIFICATION "org.freedesktop.portal.Notification"

typedef struct _TsNotifier TsNotifier;

/* Called as a notification of this kind is clicked, the server invoking its default action, with
 * the activation token the server gave for the click, to raise a window with, or NULL. */
typedef void (*TsNotifierActivated)(const char *kind, const char *token, gpointer data);

/* Notifications on bus, named for the desktop file desktop_entry; activated, with data, as one
 * is clicked, till ts_notifier_free. Through the desktop's portal if portal is TRUE, as in a
 * Flatpak, whose application ID names them. */
TsNotifier *ts_notifier_new(GDBusConnection *bus, const char *desktop_entry, gboolean portal,
                            TsNotifierActivated activated, gpointer data);

/* Stops listening, and drops what's under way: nothing is called back after. */
void ts_notifier_free(TsNotifier *notifier);

/*
 * Shows a notification of kind, such as "files", in place of the last of that kind if it's still
 * shown, Tailspin's, with summary and body, the body as markup if the server reads it. Best effort,
 * not waiting: the server is asked what it reads first, once, and if none answers, nothing shows,
 * and the next one asks again. The portal takes the body as text.
 */
void ts_notifier_show(TsNotifier *notifier, const char *kind, const char *summary, const char *body);

/* Whether a notification of kind is still shown, as far as the server has said. The portal never
 * says one closed, so through it, one counts as shown till it's clicked, or the portal refused it:
 * the next of its kind takes its place all the same. */
gboolean ts_notifier_is_shown(TsNotifier *notifier, const char *kind);

/* A notification of kind, sent through the portal, was clicked, as the application's
 * TS_NOTIFIER_ACTION says: it no longer counts as shown, and activated is called for it, without
 * a token, as GTK takes the click's from the action itself. Not through the portal, as when
 * something else asks for the action, the notification server alone says what's shown. */
void ts_notifier_clicked(TsNotifier *notifier, const char *kind);

/* Text as markup for a notification's body: &, < and > escaped, all a body's text needs. */
char *ts_notifier_body_markup(const char *text);

#endif
