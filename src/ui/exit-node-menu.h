/* The mini window's exit node picker, and what it says of the exit node in use, with GLib alone, so
 * the tests can check them. */
#ifndef TAILSPIN_EXIT_NODE_MENU_H
#define TAILSPIN_EXIT_NODE_MENU_H

#include <gio/gio.h>

#include "core/pins.h"
#include "ui/client.h"

/* For each: snapshot is NULL before the first fetch; a failed one has !ok. */

/* Whether an exit node can be picked: this device is logged in to a tailnet, connected or not. */
gboolean ts_exit_node_can_pick(const TsSnapshot *snapshot);

/* What the prefs choose as exit node: its stable ID, the one tailscaled chose while it chooses
 * itself, else its address, or "auto:" and how tailscaled picks it, before it has; "" for none. */
const char *ts_exit_node_choice(const TsSnapshot *snapshot);

/* What this device's page and the mini window call the exit node the prefs choose, newly
 * allocated: its name, after "Automatic: " while tailscaled chose it itself; its address;
 * "Automatic" while tailscaled picks it, before it has; "Not in your tailnet" for one the status
 * doesn't list; or "Off". */
char *ts_exit_node_label(const ts_status *status, const ts_prefs *prefs);

/*
 * The picker: Off; in a section of its own, the exit node tailscaled recommends, saying so, if it's
 * online (see ts_suggestion_find), one of Mullvad's too, as the sidebar lists it first; the
 * tailnet's other exit nodes, in use or offered, as the sidebar lists them, those in pins first
 * (NULL for none), then by name ignoring ASCII case; then Mullvad's, while the status lists any, in
 * a submenu of countries, each a submenu of its cities, as the Mullvad page groups them. Each item
 * has action, with the stable ID of the exit node it picks as its target, "" for Off: for a city,
 * its exit node in use, else the one choosing the city uses (see ts_mullvad_build). Names are
 * escaped for the menu's mnemonics, and an offline exit node or city says so.
 */
GMenu *ts_exit_node_menu_new(const TsSnapshot *snapshot, const ts_pins *pins, const char *action);

/* Adds to the picker, last, a section with a line that says why, escaped as the names are, the
 * administrator's policy or tailscaled's locks picking an exit node, which runs action: one never
 * enabled, so that the menu shows it greyed, as the main menu shows why. */
void ts_exit_node_menu_add_why_locked(GMenu *menu, const char *why, const char *action);

/* A text that two menus share only if they show the same items, in the same sections and submenus:
 * to replace a menu only when it changes, as replacing it closes it while it's open. */
char *ts_menu_shape(GMenuModel *menu);

#endif
