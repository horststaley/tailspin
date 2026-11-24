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

/* What changed of a watched device, as ts_watch_read tells it: these, or'd. */
enum {
    TS_WATCH_ONLINE = 1 << 0,  /* it came online */
    TS_WATCH_OFFLINE = 1 << 1, /* it went offline */
    TS_WATCH_PATH = 1 << 2,    /* traffic to it goes another way, now the told path */
};

/*
 * A watched device, as last told, or as first read, and the change awaited: a
 * state other than the told one, read first at its since and in each read
 * since, which is told once it has lasted hold.
 */
typedef struct {
    bool online;  /* told */
    ts_path path; /* told: the last way known while it was online, or TS_PATH_NONE before one */
    bool online_changing; /* it's read !online, since online_since */
    int64_t online_since;
    ts_path path_changing; /* another way than path, read since path_since; TS_PATH_NONE for none */
    int64_t path_since;
} ts_watch;

/* Starts watching a device as read now, peer being its entry: nothing to tell of it yet. */
void ts_watch_start(ts_watch *watch, const ts_peer *peer);

/*
 * A read that doesn't show the device as it is, as one made while this device
 * is disconnected, or that doesn't list it: the changes awaited are dropped, to
 * begin again with the next read that shows them.
 */
void ts_watch_pause(ts_watch *watch);

/*
 * Follows the device through a read made at now, peer being its entry, and
 * returns what to tell: TS_WATCH_ONLINE or TS_WATCH_OFFLINE once it has been
 * read online, or offline, other than told, in every read for hold, and
 * TS_WATCH_PATH once traffic to it has gone another way than told for hold, in
 * every read that knows the way, while it's online. A change undone sooner is
 * dropped, and so is a way awaited as the device is read offline. The first way
 * read while online is taken as told, with nothing to tell. now is in any unit
 * hold is, from a clock that doesn't go back; a now before a change's since
 * doesn't tell it.
 */
unsigned ts_watch_read(ts_watch *watch, const ts_peer *peer, int64_t now, int64_t hold);

#endif
