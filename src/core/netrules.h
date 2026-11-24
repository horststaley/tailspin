/*
 * Exit node by network: the keys Tailspin keeps the networks a user marks
 * trusted or untrusted by, and what joining one does to the exit node. A Wi-Fi
 * network goes by its name, its SSID; a wired one by its NetworkManager
 * connection, that connection's UUID.
 */
#ifndef TAILSPIN_NETRULES_H
#define TAILSPIN_NETRULES_H

#include <stdbool.h>
#include <stddef.h>

#include "prefs.h"

typedef enum {
    TS_NETWORK_WIFI,  /* by its SSID */
    TS_NETWORK_WIRED, /* by its NetworkManager connection's UUID */
} ts_network_kind;

/* The most bytes of an SSID, as 802.11 allows, and of a wired connection's UUID, which
 * NetworkManager writes in 36. */
#define TS_SSID_MAX 32
#define TS_CONNECTION_ID_MAX 64

/* What a key starts with, by kind. */
#define TS_NETWORK_WIFI_PREFIX "wifi:"
#define TS_NETWORK_WIRED_PREFIX "wired:"

/* Room for any key: the longer prefix, each byte of the longer ID as %XX, and a NUL. */
#define TS_NETWORK_KEY_SIZE (sizeof TS_NETWORK_WIRED_PREFIX - 1 + 3 * TS_CONNECTION_ID_MAX + 1)

/*
 * Writes the key a network goes by: its kind's prefix, then its ID, len bytes,
 * each byte outside printable ASCII, and %, as %XX, in uppercase hex. False,
 * with key "", for an ID that's empty or longer than its kind allows, or a kind
 * out of range.
 */
bool ts_network_key(ts_network_kind kind, const unsigned char *id, size_t len,
                    char key[TS_NETWORK_KEY_SIZE]);

/*
 * Reads a key as the settings file holds it, written by hand too: a kind's
 * prefix, then the ID, each %XX the byte it stands for, its hex digits in either
 * case, and any other byte as it is. Writes the kind, the ID and its length.
 * False, setting nothing, for any other text: no prefix of the two, a % without
 * two hex digits after it, or an ID that's empty or too long for its kind.
 */
bool ts_network_key_parse(const char *key, ts_network_kind *kind,
                          unsigned char id[TS_CONNECTION_ID_MAX], size_t *len);

/* How the user marks a network. */
typedef enum {
    TS_TRUST_NONE,      /* in neither list: joining it changes nothing */
    TS_TRUST_TRUSTED,   /* joining it turns the exit node off */
    TS_TRUST_UNTRUSTED, /* joining it turns on the exit node chosen for untrusted networks */
} ts_trust;

/* What joining a network does to the exit node. */
typedef enum {
    TS_NETRULE_NOTHING,        /* nothing: it's in neither list, or the exit node is as it wants */
    TS_NETRULE_USE_EXIT_NODE,  /* turns on the exit node chosen for untrusted networks */
    TS_NETRULE_STOP_EXIT_NODE, /* turns the exit node off, which tailscaled then remembers */
} ts_netrule;

/*
 * What joining a network marked trust does, with tailscaled's prefs as it's
 * joined, chosen being the exit node chosen for untrusted networks:
 * TS_AUTO_EXIT_NODE, in any case, for tailscaled to choose it itself, else a
 * node's stable ID. Trusted, it turns off the exit node in use, if any.
 * Untrusted, it turns on the one chosen, unless that's in use already:
 * Automatic while tailscaled chooses the exit node itself, a node while it's
 * the exit node and tailscaled doesn't choose it. In neither list, nothing;
 * nothing too for a mark out of range, or for an untrusted network with no
 * choice, chosen NULL or "".
 */
ts_netrule ts_netrule_decide(ts_trust trust, const char *chosen, const ts_prefs *prefs);

/*
 * Whether the exit node changed since a rule's try read tailscaled's prefs,
 * their ExitNodeID then seen_id and their AutoExitNode seen_auto, NULL as "",
 * to now's, as when it's chosen by hand or by another app: how tailscaled
 * chooses it itself changed, or, while it doesn't, the exit node did. While
 * it does both times, tailscaled moves to another node itself, which doesn't
 * count.
 */
bool ts_netrule_exit_node_changed(const char *seen_id, const char *seen_auto,
                                  const ts_prefs *now);

#endif
