/*
 * The window's desktop notifications: the notifier, made as first needed, the names of the files
 * the notification of files tells of, and whether the connection's last told of a login needed.
 * Only these functions change them.
 */
#ifndef TAILSPIN_WINDOW_NOTIFY_H
#define TAILSPIN_WINDOW_NOTIFY_H

#include <gio/gio.h>

#include "core/notices.h"
#include "core/taildrop.h"
#include "ui/client.h"
#include "ui/notifier.h"

typedef struct _TsWindowNotify TsWindowNotify;

/* No notifier yet; one made calls clicked with data as a notification is clicked. */
TsWindowNotify *ts_window_notify_new(TsNotifierActivated clicked, gpointer data);
void ts_window_notify_free(TsWindowNotify *notify);

/* The notifier, made on bus as first needed: through the desktop's portal in a Flatpak. */
TsNotifier *ts_window_notify_make(TsWindowNotify *notify, GDBusConnection *bus);

/* The notifier, or NULL before one is needed, or once stopped. */
TsNotifier *ts_window_notify_get(const TsWindowNotify *notify);

/* Frees the notifier, as the window leaves the application. */
void ts_window_notify_stop(TsWindowNotify *notify);

/* Whether the connection's notification shown last tells of a login needed. */
gboolean ts_window_notify_login_told(const TsWindowNotify *notify);

/*
 * Tells on bus what changed from before to after, the reads shown, that Tailspin didn't change
 * itself (tailspin_changed, ts_notices_find): the connection, but while the window in use is
 * active, and the files received while files says to tell of them.
 */
void ts_window_notify_changes(TsWindowNotify *notify, GDBusConnection *bus,
                              const TsSnapshot *before, const TsSnapshot *after,
                              gboolean tailspin_changed, gboolean active, gboolean files);

/* What the notification that tells of a change of the connection says, the one of notices's
 * connected, disconnected and login_needed it tells of first: FALSE if it tells of none. */
gboolean ts_window_connection_notice(const ts_notices *notices, const char **summary,
                                     const char **body);

/* What the notification of files received says, first among them, n in all; g_free both. */
void ts_window_files_notice(const ts_waiting_file *first, size_t n, char **summary, char **body);

#endif
