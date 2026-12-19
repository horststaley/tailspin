/* Tailspin's own settings, in a key file: $XDG_CONFIG_HOME/tailspin/settings.ini. GLib alone. */
#ifndef TAILSPIN_SETTINGS_H
#define TAILSPIN_SETTINGS_H

#include <glib.h>

#include "core/netrules.h"

typedef struct _TsSettings TsSettings;

/* Where the settings are kept: tailspin/settings.ini in the user's configuration folder. */
char *ts_settings_default_path(void);

/*
 * The settings in the file at path, or none if it's missing or unreadable.
 * With path NULL they're kept in memory alone, as --screenshot keeps them.
 */
TsSettings *ts_settings_new(const char *path);
void ts_settings_free(TsSettings *settings);

/* The folder received files are saved into as they come, or NULL when they wait to be saved. */
const char *ts_settings_get_receive_folder(TsSettings *settings);

/* Sets that folder, an absolute path, or NULL for none, and writes the settings: FALSE, with
 * error set, if it couldn't, the setting then as it was. Writing reads the file again, so that
 * what another Tailspin, or the user, changed in it stays, and changes just this setting. A
 * folder whose name isn't UTF-8 is kept as a file: URI, as a key file holds UTF-8 alone. A file
 * there that couldn't be read, or isn't a key file, is never written over: setting the folder
 * fails, saying so. */
gboolean ts_settings_set_receive_folder(TsSettings *settings, const char *folder, GError **error);

/*
 * The settings below are TRUE, or TS_SETTINGS_REFRESH_DEFAULT, or FALSE for the
 * mini window, unless the file holds another value of their kind, which a
 * number of seconds outside the range is brought into. Each setter writes the
 * settings as setting the folder does: on failure, FALSE, with error set, and
 * the setting as it was.
 */

/* Whether Tailspin's icon goes in the desktop's tray. */
gboolean ts_settings_get_tray_icon(TsSettings *settings);
gboolean ts_settings_set_tray_icon(TsSettings *settings, gboolean shown, GError **error);

/* Whether the desktop's notifications tell what changed while no Tailspin window is active, and
 * files received and the devices watched while the mini window is the active one too. */
gboolean ts_settings_get_notifications(TsSettings *settings);
gboolean ts_settings_set_notifications(TsSettings *settings, gboolean shown, GError **error);

/* How many seconds apart the window reads tailscaled's state. */
#define TS_SETTINGS_REFRESH_MIN 1
#define TS_SETTINGS_REFRESH_MAX 60
#define TS_SETTINGS_REFRESH_DEFAULT 5
guint ts_settings_get_refresh_seconds(TsSettings *settings);
gboolean ts_settings_set_refresh_seconds(TsSettings *settings, guint seconds, GError **error);

/* Whether the sidebar shows the devices offline. */
gboolean ts_settings_get_show_offline(TsSettings *settings);
gboolean ts_settings_set_show_offline(TsSettings *settings, gboolean shown, GError **error);

/*
 * The devices and services pinned on an account, account being what
 * ts_pins_account gives, in the order pinned: devices by their stable IDs,
 * services by their names, NULL-terminated, empty for none. Each account's
 * pins are kept apart from the others'. Empty strings, and those listed
 * before, are left out.
 */
const char *const *ts_settings_get_pins(TsSettings *settings, const char *account);

/*
 * Pins id on the account, after those pinned before, or unpins it, and writes
 * the settings as the setters above do. The account's pins are those of the
 * file as it is now, read again, so that what another Tailspin pinned stays,
 * with this one change; one pinned already keeps its place. A list the file
 * holds that GLib can't read as a list, as with a byte that isn't UTF-8, is
 * left as it is, and the change fails, saying so.
 */
gboolean ts_settings_set_pinned(TsSettings *settings, const char *account, const char *id,
                                gboolean pinned, GError **error);

/*
 * Unpins quietly, on the account, those pinned that listed says are no longer
 * listed, as devices that left the tailnet, and writes the settings as
 * ts_settings_set_pinned does; if they can't be written, they're unpinned
 * here alone. Returns whether it unpinned any.
 */
typedef gboolean (*TsPinListed)(const char *id, gconstpointer data);
gboolean ts_settings_drop_pins(TsSettings *settings, const char *account, TsPinListed listed,
                               gconstpointer data);

/*
 * The devices watched on an account, whose changes notifications tell, kept
 * as its pins are, apart from them: by their stable IDs, in the order watched,
 * NULL-terminated, empty for none.
 */
const char *const *ts_settings_get_watched(TsSettings *settings, const char *account);

/* Watches the device id on the account, or stops, and writes the settings, as
 * ts_settings_set_pinned does for a pin. */
gboolean ts_settings_set_watched(TsSettings *settings, const char *account, const char *id,
                                 gboolean watched, GError **error);

/* Stops watching quietly, on the account, the devices listed says are no longer listed, as
 * ts_settings_drop_pins unpins them. */
gboolean ts_settings_drop_watched(TsSettings *settings, const char *account, TsPinListed listed,
                                  gconstpointer data);

/*
 * The sidebar's groups collapsed on an account, kept as its pins are, apart
 * from them: each by its key (a person's user ID, "tagged" for the tagged
 * devices, "unknown" for those whose owner isn't named), in the order
 * collapsed, NULL-terminated, empty for none. A group that leaves the
 * tailnet stays collapsed, should it come back.
 */
const char *const *ts_settings_get_collapsed(TsSettings *settings, const char *account);

/* Collapses the group with this key on the account, or expands it, and writes the settings, as
 * ts_settings_set_pinned does for a pin. */
gboolean ts_settings_set_collapsed(TsSettings *settings, const char *account, const char *group,
                                   gboolean collapsed, GError **error);

/*
 * The user ssh logs in to the device id as, on an account, as kept for it, or NULL for none: kept
 * as pins are, each account's apart, in a group of its own, by the device's stable ID. One the file
 * holds that ssh wouldn't take (ts_ssh_user_problem), as written by hand, counts as none.
 */
const char *ts_settings_get_ssh_user(TsSettings *settings, const char *account, const char *id);

/* Keeps user as the one for the device id on the account, or forgets it with user NULL, and writes
 * the settings as ts_settings_set_pinned does: the file as it is now, read again, with this one
 * change. */
gboolean ts_settings_set_ssh_user(TsSettings *settings, const char *account, const char *id,
                                  const char *user, GError **error);

/* Forgets quietly, on the account, the users of the devices listed says are no longer listed, as
 * ts_settings_drop_pins unpins them. */
gboolean ts_settings_drop_ssh_users(TsSettings *settings, const char *account, TsPinListed listed,
                                    gconstpointer data);

/* Whether the mini window, not the full one, is the window Tailspin shows: the one open last. */
gboolean ts_settings_get_mini_window(TsSettings *settings);
gboolean ts_settings_set_mini_window(TsSettings *settings, gboolean mini, GError **error);

/*
 * Exit node by network: the networks marked trusted, or untrusted, by their keys
 * (ts_network_key), in the order marked, NULL-terminated, empty for none. A key
 * the file holds otherwise, as written by hand, counts as ts_network_key writes
 * it; one that can't be read, or listed before, is left out, and one in both
 * lists counts as untrusted.
 */
const char *const *ts_settings_get_networks(TsSettings *settings, ts_trust trust);

/* How the network with this key is marked: TS_TRUST_NONE when it's in neither list. */
ts_trust ts_settings_get_trust(TsSettings *settings, const char *key);

/*
 * Marks the network with this key trusted or untrusted, after those marked
 * before, or neither, taking it out of the other list, and writes the settings
 * as ts_settings_set_pinned does: the lists of the file as it is now, read
 * again, with this one change. A list the file holds that GLib can't read as a
 * list, as with an escape it doesn't know, is left as it is, and the mark
 * fails, saying so.
 */
gboolean ts_settings_set_trust(TsSettings *settings, const char *key, ts_trust trust,
                               GError **error);

/* The exit node joining an untrusted network turns on: TS_AUTO_EXIT_NODE, for tailscaled to choose
 * it itself, unless the file holds a node's stable ID. */
const char *ts_settings_get_untrusted_exit_node(TsSettings *settings);
gboolean ts_settings_set_untrusted_exit_node(TsSettings *settings, const char *id, GError **error);

#endif
