#include "watch.h"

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
    watch->path = ts_peer_path(peer);
    watch->online_changing = false;
    watch->online_since = 0;
    watch->path_changing = TS_PATH_NONE;
    watch->path_since = 0;
}

void ts_watch_pause(ts_watch *watch)
{
    watch->online_changing = false;
    watch->path_changing = TS_PATH_NONE;
}

unsigned ts_watch_read(ts_watch *watch, const ts_peer *peer, int64_t now, int64_t hold)
{
    ts_path path = ts_peer_path(peer);
    unsigned told = 0;

    if (peer->online == watch->online) {
        watch->online_changing = false;
    } else {
        if (!watch->online_changing) {
            watch->online_changing = true;
            watch->online_since = now;
        }
        if (lasted(watch->online_since, now, hold)) {
            watch->online = peer->online;
            watch->online_changing = false;
            told |= peer->online ? TS_WATCH_ONLINE : TS_WATCH_OFFLINE;
        }
    }

    if (!peer->online) {
        /* The way traffic went ended with it. */
        watch->path_changing = TS_PATH_NONE;
    } else if (path == TS_PATH_NONE) {
        /* Idle: the way isn't known, so the way awaited is neither undone nor lasted. */
    } else if (watch->path == TS_PATH_NONE) {
        watch->path = path;
        watch->path_changing = TS_PATH_NONE;
    } else if (path == watch->path) {
        watch->path_changing = TS_PATH_NONE;
    } else {
        if (path != watch->path_changing) {
            watch->path_changing = path;
            watch->path_since = now;
        }
        if (lasted(watch->path_since, now, hold)) {
            watch->path = path;
            watch->path_changing = TS_PATH_NONE;
            told |= TS_WATCH_PATH;
        }
    }
    return told;
}
