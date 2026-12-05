/*
 * A watched device: what changed of it from read to read of tailscaled's status, told once it has
 * lasted a while, so that a change that undoes itself sooner isn't told at all.
 */
#ifndef TAILSPIN_WATCH_H
#define TAILSPIN_WATCH_H

#include <stdbool.h>
#include <stdint.h>

#include "status.h"

/* Which way traffic to a device goes, as tailscaled's status says it. */
typedef enum {
    TS_PATH_NONE,       /* unknown: the device is offline, or nothing was sent to it lately */
    TS_PATH_DIRECT,     /* straight to the device */
    TS_PATH_PEER_RELAY, /* through a peer relay */
    TS_PATH_DERP,       /* relayed by a DERP server */
} ts_path;

/*
 * The way traffic to peer goes: TS_PATH_NONE while it's offline, or idle, as
 * tailscaled says which way it goes only while traffic is sent to it, and as a
 * device that went offline may still show the way it went.
 */
ts_path ts_peer_path(const ts_peer *peer);

/*
 * Whether a read shows the devices watched as they are: while tailscaled is
 * connected, Running, and this device is in touch with its tailnet's control
 * server, as its own entry's Online says while tailscaled polls the server for
 * its network map. Without its own network, this device stops polling, the
 * devices' online states stand still, and traffic that went straight to them
 * falls back to DERP, though nothing of theirs changed.
 */
bool ts_watch_shows(const ts_status *status);

/*
 * The device watched as id, as the status lists it: a peer, but none of
 * Mullvad's exit nodes, which the list shows only while one is in use or
 * recommended, so that one watched couldn't be unwatched. NULL for none.
 */
const ts_peer *ts_watch_find(const ts_status *status, const char *id);

/*
 * Whether id may stay watched: a device ts_watch_find finds, or this device,
 * as another computer on the same account, sharing the settings, may watch it.
 */
bool ts_watch_listed(const ts_status *status, const char *id);

/* What changed of a watched device, as ts_watch_read tells it: these, or'd. */
enum {
    TS_WATCH_ONLINE = 1 << 0,  /* it came online */
    TS_WATCH_OFFLINE = 1 << 1, /* it went offline */
    TS_WATCH_PATH = 1 << 2,    /* traffic to it goes another way, now the told path */
};

/*
 * A watched device, as last told, or as first read, and the change awaited: a
 * state other than the told one, read first at its since and in each read
 * since, which is told once it has lasted hold, or, coming online, idle_hold
 * unless it was read in use (ts_watch_read).
 */
typedef struct {
    bool online;  /* told */
    ts_path path; /* told: the last way that lasted, or TS_PATH_NONE before one */
    bool online_changing; /* it's read !online, since online_since */
    int64_t online_since;
    bool online_used; /* coming online, it was read in use, with a way known, since online_since */
    ts_path path_changing; /* another way than path, read since path_since; TS_PATH_NONE for none */
    int64_t path_since;
} ts_watch;

/*
 * Starts watching a device, peer being its entry as first read: its online
 * state is taken as told, but no way yet, as a read may catch traffic relayed
 * on its way to a direct path. ts_watch_read follows it from that read on.
 */
void ts_watch_start(ts_watch *watch, const ts_peer *peer);

/*
 * A read that doesn't show the device as it is, as one made while this device
 * is disconnected, or that doesn't list it: the changes awaited are dropped, to
 * begin again with the next read that shows them.
 */
void ts_watch_pause(ts_watch *watch);

/*
 * Follows the device through a read made at now, peer being its entry, and
 * returns what to tell: TS_WATCH_OFFLINE once it has been read offline, told
 * online, in every read for hold; TS_WATCH_ONLINE once it has been read online,
 * told offline, in every read for idle_hold, or for hold once a read of those
 * has found it in use, with a way known (ts_peer_path), so that a device
 * online a while, as a sleeping laptop is as it wakes briefly, unused, isn't
 * told; and TS_WATCH_PATH once traffic to it has gone another way than told,
 * in every read for hold. A change undone sooner is dropped; so is a way
 * awaited at a read that knows no way, offline or idle. The first way known
 * lasting hold is taken as told, with nothing to tell. now is in any unit hold
 * and idle_hold are, from a clock that doesn't go back; a now before a change's
 * since doesn't tell it.
 */
unsigned ts_watch_read(ts_watch *watch, const ts_peer *peer, int64_t now, int64_t hold,
                       int64_t idle_hold);

/*
 * When a change awaited will have lasted its hold, for a read then to tell it (ts_watch_read): the
 * soonest of the online state's and the way's, INT64_MAX while none is awaited, or for one that
 * lasts till past INT64_MAX. A read then or later that still shows the change tells it; one is due
 * then, as reads that follow tailscaled's events, which come only as something changes, may not
 * come by themselves.
 */
int64_t ts_watch_due(const ts_watch *watch, int64_t hold, int64_t idle_hold);

#endif
