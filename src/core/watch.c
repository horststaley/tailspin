#include "watch.h"

#include <string.h>

ts_path ts_peer_path(const ts_peer *peer)
{
    if (!peer->online || !peer->active)
        return TS_PATH_NONE;
    if (peer->cur_addr[0] != '\0')
        return TS_PATH_DIRECT;
    if (peer->peer_relay[0] != '\0')
        return TS_PATH_PEER_RELAY;
    if (peer->relay[0] != '\0')
        return TS_PATH_DERP;
    return TS_PATH_NONE;
}

bool ts_watch_shows(const ts_status *status)
{
    return status->backend_state == TS_BACKEND_RUNNING && status->have_self && status->self.online;
}

const ts_peer *ts_watch_find(const ts_status *status, const char *id)
{
    const ts_peer *peer = ts_status_find_peer(status, id);

    return peer != NULL && !ts_peer_is_mullvad(peer) ? peer : NULL;
}

bool ts_watch_listed(const ts_status *status, const char *id)
{
    if (id == NULL || id[0] == '\0')
        return false;
    if (status->have_self && strcmp(status->self.id, id) == 0)
        return true;
    return ts_watch_find(status, id) != NULL;
}

/* Whether a change read first at since, and in each read since, has lasted hold by now. */
static bool lasted(int64_t since, int64_t now, int64_t hold)
{
    if (now < since)
        return false;
    if (hold <= 0)
        return true;
    /* now - since may not fit an int64_t, but fits a uint64_t, as now >= since. */
    return (uint64_t)now - (uint64_t)since >= (uint64_t)hold;
}

void ts_watch_start(ts_watch *watch, const ts_peer *peer)
{
    watch->online = peer->online;
    watch->path = TS_PATH_NONE;
    watch->online_changing = false;
    watch->online_since = 0;
    watch->online_used = false;
    watch->path_changing = TS_PATH_NONE;
    watch->path_since = 0;
}

void ts_watch_pause(ts_watch *watch)
{
    watch->online_changing = false;
    watch->online_used = false;
    watch->path_changing = TS_PATH_NONE;
}

/* When a change awaited since since lasts hold: INT64_MAX if that's past it. */
static int64_t lasts_at(int64_t since, int64_t hold)
{
    if (hold <= 0)
        return since;
    return since <= INT64_MAX - hold ? since + hold : INT64_MAX;
}

int64_t ts_watch_due(const ts_watch *watch, int64_t hold, int64_t idle_hold)
{
    int64_t due = INT64_MAX;

    if (watch->online_changing) {
        /* Coming online unused lasts idle_hold; in use, or going offline, hold, if sooner. */
        if (!watch->online)
            due = lasts_at(watch->online_since, idle_hold);
        if (watch->online || watch->online_used) {
            int64_t held = lasts_at(watch->online_since, hold);

            if (held < due)
                due = held;
        }
    }
    if (watch->path_changing != TS_PATH_NONE) {
        int64_t path_due = lasts_at(watch->path_since, hold);

        if (path_due < due)
            due = path_due;
    }
    return due;
}

unsigned ts_watch_read(ts_watch *watch, const ts_peer *peer, int64_t now, int64_t hold,
                       int64_t idle_hold)
{
    ts_path path = ts_peer_path(peer);
    unsigned told = 0;

    if (peer->online == watch->online) {
        watch->online_changing = false;
        watch->online_used = false;
    } else {
        if (!watch->online_changing) {
            watch->online_changing = true;
            watch->online_since = now;
            watch->online_used = false;
        }
        /* Coming online, a way known is the device in use: a brief wake, unused, isn't told. */
        if (path != TS_PATH_NONE)
            watch->online_used = true;
        if (peer->online ? lasted(watch->online_since, now, idle_hold) ||
                               (watch->online_used && lasted(watch->online_since, now, hold))
                         : lasted(watch->online_since, now, hold)) {
            watch->online = peer->online;
            watch->online_changing = false;
            watch->online_used = false;
            told |= peer->online ? TS_WATCH_ONLINE : TS_WATCH_OFFLINE;
        }
    }

    /* Offline or idle, no way is known, so none read before has lasted through this read. */
    if (path == TS_PATH_NONE || path == watch->path) {
        watch->path_changing = TS_PATH_NONE;
    } else {
        if (path != watch->path_changing) {
            watch->path_changing = path;
            watch->path_since = now;
        }
        if (lasted(watch->path_since, now, hold)) {
            /* The first way known is taken as told, with nothing to tell. */
            if (watch->path != TS_PATH_NONE)
                told |= TS_WATCH_PATH;
            watch->path = path;
            watch->path_changing = TS_PATH_NONE;
        }
    }
    return told;
}
