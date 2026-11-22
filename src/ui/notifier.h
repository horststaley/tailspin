/*
 * Desktop notifications through the desktop's notification server, org.freedesktop.Notifications,
 * on a bus: each of a kind in place of the one before, and clicking one hands its kind back.
 * What it knew of a server goes with it, as one that comes after it numbers its notifications anew.
 * GIO alone.
 */
#ifndef TAILSPIN_NOTIFIER_H
#define TAILSPIN_NOTIFIER_H

#include <gio/gio.h>

typedef struct _TsNotifier TsNotifier;

/* Called as a notification of this kind is clicked, the server invoking its default action, with
 * the activation token the server gave for the click, to raise a window with, or NULL. */
typedef void (*TsNotifierActivated)(const char *kind, const char *token, gpointer data);

/* Notifications on bus, named for the desktop file desktop_entry; activated, with data, as one
 * is clicked, till ts_notifier_free. */
TsNotifier *ts_notifier_new(GDBusConnection *bus, const char *desktop_entry,
                            TsNotifierActivated activated, gpointer data);

/* Stops listening, and drops what's under way: nothing is called back after. */
void ts_notifier_free(TsNotifier *notifier);

/*
 * Shows a notification of kind, such as "files", in place of the last of that kind if it's still
 * shown, Tailspin's, with summary and body, the body as markup if the server reads it. Best effort,
 * not waiting: the server is asked what it reads first, once, and if none answers, nothing shows,
 * and the next one asks again.
 */
void ts_notifier_show(TsNotifier *notifier, const char *kind, const char *summary, const char *body);

/* Whether a notification of kind is still shown, as far as the server has said. */
gboolean ts_notifier_is_shown(TsNotifier *notifier, const char *kind);

/* Text as markup for a notification's body: &, < and > escaped, all a body's text needs. */
char *ts_notifier_body_markup(const char *text);

#endif
