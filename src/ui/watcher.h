/*
 * The devices watched on the account in use, followed from read to read of tailscaled's state:
 * what notifications tell of each, as it comes online, goes offline, or traffic to it goes another
 * way, once the change has lasted. GLib alone.
 */
#ifndef TAILSPIN_WATCHER_H
#define TAILSPIN_WATCHER_H

#include <glib.h>

#include "core/status.h"
#include "core/watch.h"

typedef struct _TsWatcher TsWatcher;

TsWatcher *ts_watcher_new(void);
void ts_watcher_free(TsWatcher *watcher);

/* A notification to show of a watched device. */
typedef struct {
    char *id; /* the device's stable ID */
    char *summary;
    char *body;
} TsWatchNotice;

/*
 * Follows the devices watched on account, by their stable IDs in watched,
 * through a read of status made at now, and returns the notices of what
 * changed of them for hold and idle_hold, as ts_watch_read tells it, in watched's order:
 * a GPtrArray of TsWatchNotice, empty for none, which frees them. A way
 * awaited as the device's coming online was told, which that notice didn't
 * tell, is told with it, as its notice takes that one's place, of the same
 * device. A read that doesn't show the devices as they are (ts_watch_shows)
 * is as ts_watcher_pause. A device newly watched is taken as it's read
 * (ts_watch_start), with nothing to tell; so is each after a read of another
 * account, as a switch changes them all; one no longer watched is forgotten;
 * one ts_watch_find doesn't find, as one that left the tailnet, or one of
 * Mullvad's exit nodes, is passed over, its changes awaited dropped
 * (ts_watch_pause). now, hold and idle_hold are in microseconds, from
 * g_get_monotonic_time.
 */
GPtrArray *ts_watcher_read(TsWatcher *watcher, const char *account, const ts_status *status,
                           const char *const *watched, gint64 now, gint64 hold,
                           gint64 idle_hold);

/* A read that doesn't show the devices as they are, as one made while this device is
 * disconnected, or one that failed: the changes awaited are dropped (ts_watch_pause). */
void ts_watcher_pause(TsWatcher *watcher);

/* When the soonest change awaited of the devices watched will have lasted hold, or idle_hold, for a
 * read then to tell it (ts_watch_due), on g_get_monotonic_time's clock; G_MAXINT64 while none is
 * awaited. */
gint64 ts_watcher_due(TsWatcher *watcher, gint64 hold, gint64 idle_hold);

/* What the notification of a watched device says, changes being what ts_watch_read told, and
 * path the way traffic to it goes now; g_free both. */
void ts_watcher_notice(const ts_peer *peer, unsigned changes, ts_path path, char **summary,
                       char **body);

#endif
