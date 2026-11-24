/*
 * Exit node by network: follows the network NetworkManager says this computer
 * is on, over D-Bus, and lists the Wi-Fi networks and wired connections it has
 * connections for. As the computer joins a network the user marked trusted or
 * untrusted, the exit node goes off or on, through the actions, unless it's
 * as the mark wants already; an exit node chosen by hand then stands till the
 * computer joins another network. GIO alone, so the tests can drive it with a
 * stand-in for NetworkManager on a bus of their own.
 */
#ifndef TAILSPIN_NETWORKS_H
#define TAILSPIN_NETWORKS_H

#include <gio/gio.h>

#include "core/localapi.h"
#include "core/netrules.h"
#include "ui/actions.h"
#include "ui/settings.h"

/* A rule that failed as tailscaled wasn't ready, as when it couldn't be reached, recommended no
 * exit node yet, or didn't list the one chosen yet, is tried again this many milliseconds later,
 * while the computer stays on the network, this many times at most, but not once the exit node is
 * chosen meanwhile, by hand or by another app; the tests' build tries sooner. */
#ifndef TS_NETWORKS_RETRY_MS
#define TS_NETWORKS_RETRY_MS 10000
#endif
#define TS_NETWORKS_RETRIES 6

/* A network Preferences lists. */
typedef struct {
    char *key;  /* as ts_network_key writes it */
    char *name; /* a Wi-Fi network's name, a wired connection's, else its UUID; valid UTF-8 */
    ts_network_kind kind;
    gboolean saved; /* NetworkManager has a connection for it; else it's only marked */
} TsNetwork;

#define TS_TYPE_NETWORKS (ts_networks_get_type())
G_DECLARE_FINAL_TYPE(TsNetworks, ts_networks, TS, NETWORKS, GObject)

/*
 * Follows NetworkManager on bus, the system bus but in the tests, with
 * settings, which outlive it, reading tailscaled's state at addr as the
 * computer joins a network marked, and running the change its mark asks for
 * through actions, as a network's rule (see ts_actions_run_for). No rule acts
 * while the administrator's policy, read then, hides the marks, or locks or
 * hides choosing exit nodes, nor while tailscaled's own policy sets the exit
 * node. g_object_run_dispose stops it: it follows NetworkManager no more, and
 * starts no rule, though a rule under way ends.
 * Signals:
 *   "changed": the networks listed, the one the computer is on, or whether
 *     NetworkManager is on the bus changed.
 *   "ruled" (gboolean failed, const char *summary, const char *body): joining
 *     a network turned the exit node on or off, or failed to, as summary and
 *     body say for people, as a notification's: a rule tried again after a
 *     failure it told of (see TS_NETWORKS_RETRY_MS) says nothing more of its
 *     failures, but that it worked.
 */
TsNetworks *ts_networks_new(GDBusConnection *bus, TsSettings *settings, TsActions *actions,
                            const ts_localapi_addr *addr);

/* Whether NetworkManager is on the bus. */
gboolean ts_networks_has_manager(TsNetworks *self);

/* The networks NetworkManager has connections for, Wi-Fi networks by name, wired ones by
 * connection, but those for hotspots this computer makes, and those marked that it has none for:
 * by name, ignoring case, as TsNetwork, each once. */
GPtrArray *ts_networks_get_list(TsNetworks *self);

/* Whether a rule is under way: reading tailscaled's state, or running its action. */
gboolean ts_networks_is_ruling(TsNetworks *self);

/* The network the computer is on: the key of NetworkManager's primary connection, else of its
 * first active one, if a Wi-Fi network or a wired connection; NULL for none, or before it's read. */
const char *ts_networks_get_current(TsNetworks *self);

/*
 * Marks the network with this key trusted or untrusted, or neither, keeping the
 * mark in the settings: FALSE, with error set, if they couldn't be written. The
 * network the computer is on gets its new mark's rule at once, as when it's
 * joined; another, as the computer next joins it, though it was on it last, off
 * it or on another network a moment. A rule of its old mark that hasn't acted
 * yet then doesn't.
 */
gboolean ts_networks_set_trust(TsNetworks *self, const char *key, ts_trust trust, GError **error);

/*
 * Chooses the exit node for untrusted networks, TS_AUTO_EXIT_NODE or a node's
 * stable ID, keeping it in the settings as ts_networks_set_trust does; while
 * the computer is on an untrusted network, it's turned on at once, else as the
 * computer next joins one, though it was on it last, off it or on another
 * network a moment; a rule for an untrusted network that hasn't acted yet then
 * doesn't.
 */
gboolean ts_networks_set_exit_node(TsNetworks *self, const char *id, GError **error);

#endif
