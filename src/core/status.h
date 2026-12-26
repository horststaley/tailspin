/* tailscaled's status (GET /localapi/v0/status), reduced to what Tailspin shows. */
#ifndef TAILSPIN_STATUS_H
#define TAILSPIN_STATUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "format.h"
#include "prefs.h"
#include "taildrop.h"

typedef enum {
    TS_BACKEND_UNKNOWN,
    TS_BACKEND_NO_STATE,
    TS_BACKEND_NEEDS_LOGIN,
    TS_BACKEND_NEEDS_MACHINE_AUTH,
    TS_BACKEND_STOPPED,
    TS_BACKEND_STARTING,
    TS_BACKEND_RUNNING,
} ts_backend_state;

/*
 * Where a node is, as the control server says: Mullvad's exit nodes have a
 * location. Strings are never NULL, and "" when missing.
 */
typedef struct {
    char *country;      /* "Sweden" */
    char *country_code; /* ISO 3166-1 alpha-2, in upper case: "SE" */
    char *city;         /* "Stockholm" */
    char *city_code;    /* "STO": tells cities of the same name apart */
    int64_t priority;   /* of a location's nodes, the highest is used first; 0 for no preference */
} ts_location;

/* A node of the tailnet. Strings are never NULL. */
typedef struct {
    char *id;        /* stable node ID */
    char *name;      /* the MagicDNS name's first label, else the hostname, else the ID */
    char *host_name;
    char *dns_name;  /* MagicDNS name without the trailing dot */
    char *os;
    char *owner;     /* login name of the node's user, or "" */
    char *owner_name; /* display name of the node's user, or "" */
    int64_t user_id; /* the node's user, as the control server numbers its users; 0 if unknown */
    char *cur_addr;  /* the direct endpoint in use, or "" */
    char *relay;     /* its home DERP region, or "" */
    char *peer_relay; /* the peer relay its traffic goes through, or "" */
    char **ips;      /* Tailscale addresses */
    size_t n_ips;
    char **routes;   /* subnet routes the node serves */
    size_t n_routes;
    char **allowed_ips; /* its addresses and the routes approved for it */
    size_t n_allowed_ips;
    int64_t rx_bytes;
    int64_t tx_bytes;
    ts_time created;
    ts_time last_seen;
    ts_time last_handshake;
    bool online;
    bool active;
    bool exit_node;        /* this node is the exit node in use */
    bool exit_node_option; /* this node offers to be an exit node */
    /* It's tagged: its Tags list has one at least, or its user is the control server's
     * tagged-devices, as Tailscale's gives tagged nodes; Headscale gives them their creator's. */
    bool tagged;
    /* It runs Tailscale SSH: tailscaled lists SSH host keys for it (sshHostKeys), which a node
     * gives the control server only while it runs Tailscale SSH, as tailcfg's TailscaleSSHEnabled
     * has it. */
    bool runs_ssh;
    ts_taildrop_target taildrop_target; /* whether it can be sent files */
    ts_location location;
} ts_peer;

/* Strings are never NULL; self is all zeros unless have_self. */
typedef struct {
    ts_backend_state backend_state;
    char *backend_state_text; /* the state as tailscaled names it, which backend_state reads */
    char *version;
    char *auth_url; /* where to log in, while a login waits for the user */
    char *tailnet;  /* the tailnet's name */
    char *magic_dns_suffix;
    bool magic_dns; /* the tailnet has MagicDNS on (CurrentTailnet.MagicDNSEnabled) */
    char **health;  /* problems tailscaled reports */
    size_t n_health;
    bool have_self;
    ts_peer self;
    /* This device's capabilities, as the control server gives them: the names in its CapMap,
     * then those in its Capabilities, as tailscaled lists both, such as "https" and "funnel". */
    char **self_caps;
    size_t n_self_caps;
    ts_peer *peers; /* without nodes tailscaled hides: see ts_status_parse */
    size_t n_peers;
    ts_peer *mullvad; /* Mullvad's exit nodes, the one in use among them: see ts_status_parse */
    size_t n_mullvad;
} ts_status;

/*
 * Parses a status response. Like `tailscale status`, it leaves out of peers
 * the nodes of users a device is shared with, and Mullvad's exit nodes unless
 * one is in use; it also leaves out entries without a stable ID, which have
 * left the network map. mullvad lists Mullvad's exit nodes with a stable ID,
 * the one in use too, which is then in peers as well. On failure returns
 * false and leaves *out empty.
 */
bool ts_status_parse(const char *json, size_t len, ts_status *out);
void ts_status_clear(ts_status *status);

ts_backend_state ts_backend_state_from_string(const char *s);

/*
 * The line the About window's troubleshooting text gives tailscaled: "tailscaled VERSION, STATE",
 * as status has them, "(no version given)" or "(no state given)" for what tailscaled left out, and
 * "(a state Tailspin doesn't know)" after a state Tailspin doesn't know; without status,
 * "tailscaled: couldn't be read: " and error, why the window couldn't read it, or, without that
 * either, as before the window first reads it, "tailscaled: not read yet". Each ends with a line
 * break. malloc'd; NULL if memory ran out.
 */
char *ts_status_debug_line(const ts_status *status, const char *error);

/*
 * Whether tailscaled has a login that logging out would end: in each state
 * from Stopped on and while it waits for an admin's approval, and whenever
 * its prefs keep the node's ID, as they do after a logout that failed once
 * tailscaled had begun it, such as one that couldn't reach the control server.
 */
bool ts_logged_in(ts_backend_state state, const ts_prefs *prefs);

/*
 * Whether tailscaled waits for a login without holding one: logged out, as after a logout,
 * which deletes the account's profile. One whose node key expired, or whose logout failed once
 * begun, waits for a login too, but still holds its account's (ts_logged_in), whose prefs, the
 * control server among them, a change would rewrite.
 */
bool ts_logged_out(ts_backend_state state, const ts_prefs *prefs);

/*
 * Whether a logout can begin now: tailscaled has a login (ts_logged_in), and
 * no logout has begun on it. A logout sets LoggedOut in the prefs as it
 * begins, whichever client sends it, and a failed one leaves it set. A
 * finished login clears it, as does tailscaled starting with a network map it
 * kept on disk, which the control server lets some devices do. So none is
 * offered while one runs, or after one failed: that can't be tried again
 * before tailscaled restarts, and a restarted tailscaled that still has
 * LoggedOut set looks the same as one whose logout began before it had a
 * network map.
 */
bool ts_can_log_out(ts_backend_state state, const ts_prefs *prefs);

/*
 * Whether a node is one of Mullvad's exit nodes, as `tailscale status` tells
 * them: it offers to be an exit node, and its MagicDNS name is in
 * mullvad.ts.net.
 */
bool ts_peer_is_mullvad(const ts_peer *peer);

/* The peer with this stable ID (never self), or NULL. */
const ts_peer *ts_status_find_peer(const ts_status *status, const char *id);

/*
 * Whether node, one of status's peers or Mullvad nodes, is the first the status lists with its
 * stable ID, so that a list of the peers, or of the Mullvad nodes and the peers that aren't
 * Mullvad's, shows an ID listed twice once, as the device ts_status_find_peer gives: a peer when
 * ts_status_find_peer gives it; a Mullvad node when the first peer with its ID, if any, is
 * Mullvad's and, if the Mullvad node in use has its ID, when it's that node's copy, else when no
 * Mullvad node before it has it. The Mullvad node in use, unless a peer that isn't Mullvad's comes
 * before it with its ID, is first in both lists, so that a list taking all the peers and all the
 * Mullvad nodes must also leave out the Mullvad nodes a peer has the ID of.
 */
bool ts_status_lists_first(const ts_status *status, const ts_peer *node);

/* Whether the status gives this device the capability cap, such as a node attribute: whether it's
 * among self_caps. */
bool ts_status_self_has_cap(const ts_status *status, const char *cap);

/* Whether the control server approved a route for the node: it is among the
 * routes the node serves or the prefixes allowed to route to it. */
bool ts_peer_route_approved(const ts_peer *peer, const char *route);

/* How traffic to a peer travels, for people: "Idle", "Direct, ADDR", "Through
 * peer relay ADDR", "Relayed through DERP REGION" or "Active". */
void ts_peer_describe_connection(const ts_peer *peer, char *buf, size_t size);

#endif
