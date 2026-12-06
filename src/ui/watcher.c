#include "ui/watcher.h"

#include <glib/gi18n.h>

struct _TsWatcher {
    char *account;       /* whose devices these are, or NULL before a read */
    GHashTable *watches; /* stable ID to its Watched */
};

/* A device watched, and when its coming online was told last, for a way awaited then. */
typedef struct {
    ts_watch watch;
    gboolean came_online; /* told at came_online_at, and its going offline not since */
    gint64 came_online_at;
} Watched;

TsWatcher *ts_watcher_new(void)
{
    TsWatcher *watcher = g_new0(TsWatcher, 1);

    watcher->watches = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    return watcher;
}

void ts_watcher_free(TsWatcher *watcher)
{
    if (watcher == NULL)
        return;
    g_free(watcher->account);
    g_hash_table_unref(watcher->watches);
    g_free(watcher);
}

static void notice_free(gpointer data)
{
    TsWatchNotice *notice = data;

    g_free(notice->id);
    g_free(notice->summary);
    g_free(notice->body);
    g_free(notice);
}

/* That peer, a device watched, came online, and how traffic to it goes along path, but for
 * TS_PATH_NONE, if that isn't known. */
static char *came_online(const ts_peer *peer, ts_path path)
{
    switch (path) {
    case TS_PATH_DIRECT:
        return g_strdup_printf(_("%s, a device you watch, came online. Traffic to it goes "
                                 "straight to it."),
                               peer->name);
    case TS_PATH_PEER_RELAY:
        return g_strdup_printf(_("%s, a device you watch, came online. Traffic to it goes "
                                 "through a peer relay."),
                               peer->name);
    case TS_PATH_DERP:
        /* Translators: a device's name, then a DERP region's code, as "fra". */
        return g_strdup_printf(_("%s, a device you watch, came online. Traffic to it is "
                                 "relayed through DERP %s."),
                               peer->name, peer->relay);
    case TS_PATH_NONE:
    default:
        return g_strdup_printf(_("%s, a device you watch, came online."), peer->name);
    }
}

/* How traffic to peer, a device watched, goes now along path, or that it goes another way, for
 * TS_PATH_NONE. */
static char *goes_now(const ts_peer *peer, ts_path path)
{
    switch (path) {
    case TS_PATH_DIRECT:
        return g_strdup_printf(_("Traffic to %s, a device you watch, goes straight to it now."),
                               peer->name);
    case TS_PATH_PEER_RELAY:
        return g_strdup_printf(_("Traffic to %s, a device you watch, goes through a peer relay "
                                 "now."),
                               peer->name);
    case TS_PATH_DERP:
        /* Translators: a device's name, then a DERP region's code, as "fra". */
        return g_strdup_printf(_("Traffic to %s, a device you watch, is relayed through DERP %s "
                                 "now."),
                               peer->name, peer->relay);
    case TS_PATH_NONE:
    default:
        return g_strdup_printf(_("Traffic to %s, a device you watch, goes another way now."),
                               peer->name);
    }
}

void ts_watcher_notice(const ts_peer *peer, unsigned changes, ts_path path, char **summary,
                       char **body)
{
    /* The way traffic goes, if that's among what changed. */
    ts_path way = (changes & TS_WATCH_PATH) != 0 ? path : TS_PATH_NONE;

    if ((changes & TS_WATCH_OFFLINE) != 0) {
        *summary = g_strdup_printf(_("%s Is Offline"), peer->name);
        *body = g_strdup_printf(_("%s, a device you watch, went offline."), peer->name);
    } else if ((changes & TS_WATCH_ONLINE) != 0) {
        *summary = g_strdup_printf(_("%s Is Online"), peer->name);
        *body = came_online(peer, way);
    } else {
        *summary = g_strdup_printf(path == TS_PATH_DIRECT ? _("Direct Connection to %s")
                                                          : _("Relayed Connection to %s"),
                                   peer->name);
        *body = goes_now(peer, way);
    }
}

static gboolean unwatched(gpointer key, gpointer value, gpointer data)
{
    (void)value;
    return !g_strv_contains(data, key);
}

GPtrArray *ts_watcher_read(TsWatcher *watcher, const char *account, const ts_status *status,
                           const char *const *watched, gint64 now, gint64 hold,
                           gint64 idle_hold)
{
    GPtrArray *notices = g_ptr_array_new_with_free_func(notice_free);

    if (!ts_watch_shows(status)) {
        ts_watcher_pause(watcher);
        return notices;
    }
    if (g_strcmp0(watcher->account, account) != 0) {
        g_hash_table_remove_all(watcher->watches);
        g_free(watcher->account);
        watcher->account = g_strdup(account);
    }
    g_hash_table_foreach_remove(watcher->watches, unwatched, (gpointer)watched);
    for (const char *const *id = watched; *id != NULL; id++) {
        const ts_peer *peer = ts_watch_find(status, *id);
        Watched *w = g_hash_table_lookup(watcher->watches, *id);
        TsWatchNotice *notice;
        unsigned changes;

        if (peer == NULL) {
            if (w != NULL)
                ts_watch_pause(&w->watch);
            continue;
        }
        if (w == NULL) {
            w = g_new0(Watched, 1);
            ts_watch_start(&w->watch, peer);
            g_hash_table_insert(watcher->watches, g_strdup(*id), w);
        }
        changes = ts_watch_read(&w->watch, peer, now, hold, idle_hold);
        if ((changes & TS_WATCH_ONLINE) != 0) {
            w->came_online = TRUE;
            w->came_online_at = now;
        } else if ((changes & TS_WATCH_OFFLINE) != 0) {
            w->came_online = FALSE;
        } else if ((changes & TS_WATCH_PATH) != 0 && w->came_online &&
                   w->watch.path_since <= w->came_online_at) {
            /* A way awaited as its coming online was told: its notice takes the place of that one,
             * so it tells both. */
            changes |= TS_WATCH_ONLINE;
        }
        if (changes == 0)
            continue;
        notice = g_new0(TsWatchNotice, 1);
        notice->id = g_strdup(*id);
        ts_watcher_notice(peer, changes, w->watch.path, &notice->summary, &notice->body);
        g_ptr_array_add(notices, notice);
    }
    return notices;
}

gint64 ts_watcher_due(TsWatcher *watcher, gint64 hold, gint64 idle_hold)
{
    GHashTableIter iter;
    gpointer value;
    gint64 due = G_MAXINT64;

    g_hash_table_iter_init(&iter, watcher->watches);
    while (g_hash_table_iter_next(&iter, NULL, &value)) {
        gint64 when = ts_watch_due(&((Watched *)value)->watch, hold, idle_hold);

        if (when < due)
            due = when;
    }
    return due;
}

void ts_watcher_pause(TsWatcher *watcher)
{
    GHashTableIter iter;
    gpointer value;

    g_hash_table_iter_init(&iter, watcher->watches);
    while (g_hash_table_iter_next(&iter, NULL, &value))
        ts_watch_pause(&((Watched *)value)->watch);
}
