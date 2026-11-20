/*
 * The exit node tailscaled recommends, as GET /localapi/v0/suggest-exit-node
 * gives it, and tailscaled's choosing the exit node itself (auto:any).
 */
#ifndef TAILSPIN_SUGGEST_H
#define TAILSPIN_SUGGEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "status.h"

/* tailscaled 1.66 and newer answer it, as `tailscale exit-node suggest` asks: 500, with a JSON
 * error, while it can't recommend one yet, such as before it has a network map. Older ones
 * answer 404. */
#define TS_SUGGEST_PATH "/localapi/v0/suggest-exit-node"

/* The exit node tailscaled chooses itself, the one it recommends, as `tailscale set --exit-node`
 * and tailscaled's own prefs spell it. */
#define TS_AUTO_EXIT_NODE "auto:any"

/* tailscaled's answer: apitype.ExitNodeSuggestionResponse. Strings are never NULL. */
typedef struct {
    char *id;   /* the node's stable ID, or "" when tailscaled has none to recommend */
    char *name; /* its MagicDNS name as tailscaled gives it, with a dot at its end, or "" */
} ts_suggestion;

/*
 * Parses tailscaled's answer. An ID or a name that's missing, null or no
 * string reads as "", and an answer without an ID as no node to recommend.
 * On failure, when the answer isn't a JSON object or memory runs out, returns
 * false and leaves *out empty.
 */
bool ts_suggestion_parse(const char *json, size_t len, ts_suggestion *out);
void ts_suggestion_clear(ts_suggestion *suggestion);

/* Copies a suggestion, a NULL string as ""; false, with *to empty, if memory runs out. */
bool ts_suggestion_copy(const ts_suggestion *from, ts_suggestion *to);

/*
 * The node recommended, if the status lists it as offering to be an exit
 * node, online: among the peers, else among Mullvad's nodes, which the status
 * lists apart but for the one in use. NULL without one: one offline, as
 * tailscaled before 1.86 may recommend, counts as none.
 */
const ts_peer *ts_suggestion_find(const ts_suggestion *suggestion, const ts_status *status);

/*
 * Whether Use Exit Node has an exit node to turn off or on: one is in use;
 * tailscaled remembers one to turn back on; or it recommends one
 * (ts_suggestion_find), which Use Exit Node turns on when it remembers none,
 * and without which it can't choose one itself again when it remembers that
 * it did, but would block internet traffic till it could.
 */
bool ts_use_exit_node_available(const ts_prefs *prefs, const ts_status *status,
                                const ts_suggestion *suggestion);

/* How long the window keeps the recommendation it was given, while connected, before it asks
 * again, in microseconds: a minute. */
#define TS_SUGGEST_KEEP_US ((int64_t)60 * 1000000)

/*
 * When the window last asked tailscaled which exit node it recommends, for
 * ts_suggestion_due. tailscaled 1.104 logs a line each time it's asked and
 * can't recommend one, and, with traffic steering, each time it can, so the
 * window doesn't ask each time it reads tailscaled's state.
 */
typedef struct {
    bool asked;             /* the window has asked */
    ts_backend_state state; /* tailscaled's state then */
    char *self_id;          /* this device's stable ID then, "" before tailscaled knew it */
    bool recommended;       /* one was recommended then (see ts_suggestion_find) */
    size_t exit_nodes;      /* the exit nodes online then, Mullvad's among them */
    char *exit_node;        /* the exit node in use then, by stable ID, "" for none */
    int64_t at;             /* when, in microseconds of a monotonic clock */
} ts_suggestion_asked;

/* Notes that the window asked, tailscaled's status being this, and was answered this, at now. */
void ts_suggestion_asked_set(ts_suggestion_asked *asked, const ts_status *status,
                             const ts_suggestion *suggestion, int64_t now);
void ts_suggestion_asked_clear(ts_suggestion_asked *asked);

/*
 * Whether the window's next read should ask tailscaled which exit node it
 * recommends, rather than keep suggestion, the answer it has, status being
 * what it read last: when it hasn't asked; when tailscaled's state, or this
 * device, has changed since it did; and, while connected, once the exit node
 * in use changes, as when tailscaled moves Automatic to the one it recommends
 * now, once the node recommended then isn't any more, as it went offline, or,
 * none recommended, once another exit node is online, and else every
 * TS_SUGGEST_KEEP_US.
 * Disconnected, tailscaled has nothing new to recommend till its state
 * changes; connecting, it may, but the window asks again once it's connected.
 * The actions ask each time they read tailscaled's state.
 */
bool ts_suggestion_due(const ts_suggestion_asked *asked, const ts_status *status,
                       const ts_suggestion *suggestion, int64_t now);

/*
 * Whether a tailscaled version, as its status gives it ("1.86.2-t1a2b3c4d5-
 * g6e7f8a9b0"), is major.minor or newer. False for one that doesn't start
 * with two numbers and a dot between them.
 */
bool ts_version_at_least(const char *version, unsigned major, unsigned minor);

/* Whether tailscaled of this version can choose the exit node itself: 1.86 and newer can. */
bool ts_auto_exit_node_supported(const char *version);

/* Whether a target names the exit node tailscaled chooses itself: TS_AUTO_EXIT_NODE, in any
 * case. */
bool ts_is_auto_exit_node(const char *target);

#endif
