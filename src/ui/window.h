/* The main window: a sidebar of devices and services, and the selected one's page, or Mullvad's
 * exit nodes. */
#ifndef TAILSPIN_WINDOW_H
#define TAILSPIN_WINDOW_H

#include <adwaita.h>

#include "core/localapi.h"
#include "core/netrules.h"
#include "core/notices.h"
#include "core/pins.h"
#include "core/policy.h"
#include "core/prefs.h"
#include "core/traffic.h"
#include "ui/client.h"
#include "ui/connection-check.h"
#include "ui/ping-run.h"
#include "ui/policy-file.h"

#define TS_TYPE_WINDOW (ts_window_get_type())
G_DECLARE_FINAL_TYPE(TsWindow, ts_window, TS, WINDOW, AdwApplicationWindow)

typedef struct _TsActions TsActions;   /* ui/actions.h */
typedef struct _TsFiles TsFiles;       /* ui/files.h */
typedef struct _TsMiniWindow TsMiniWindow; /* ui/mini-window.h */
typedef struct _TsNetworks TsNetworks; /* ui/networks.h */
typedef struct _TsSettings TsSettings; /* ui/settings.h */

/* A window talking to tailscaled at addr; settings outlive it. Its switches
 * and menus connect, use exit nodes and switch accounts through actions,
 * which tell it how each goes, whoever asked: it shows why one failed, unless
 * the one who asked says why itself, as the command line does. */
TsWindow *ts_window_new(AdwApplication *app, const ts_localapi_addr *addr, TsSettings *settings,
                        TsActions *actions);

/* Reads tailscaled's state again after a change Taildrop made, such as a file
 * saved and deleted: a read begun before it, which may predate it, is dropped. */
void ts_window_changed(TsWindow *self);

/*
 * Tells the user why a Taildrop request, what, didn't happen: on tailscaled's
 * own 403, how to become the operator; another device's 403, relayed, as it is.
 */
void ts_window_report_failure(TsWindow *self, const ts_localapi_response *resp, const char *what);

/* Tells the user that only root and the operator can send and receive files,
 * with the command that makes them the operator. */
void ts_window_report_files_refused(TsWindow *self);

/* The window's Taildrop, NULL once it has left the application. */
TsFiles *ts_window_get_files(TsWindow *self);

/* Shows what Taildrop's transfers or settings changed to. */
void ts_window_files_changed(TsWindow *self);

/* Files named on the command line, to send: asks which device to, in the full window. */
void ts_window_send_opened(TsWindow *self, GFile *const *files, guint n);

/* Presents a dialog only the full window shows, such as Taildrop's: the full window shows first,
 * in the mini window's place, or out of the tray, so that the dialog opens. */
void ts_window_present_dialog(TsWindow *self, AdwDialog *dialog);

/*
 * Checks the network as tailscale's netcheck does, unless a check is under
 * way; this device's page shows how it goes. The window emits
 * "network-checked" once it shows the result.
 */
void ts_window_check_network(TsWindow *self);

/* For --screenshot: where the network check's router probes go, copied. */
void ts_window_set_netcheck_options(TsWindow *self, const ts_netcheck_options *options);

/* For --screenshot: scrolls this device's page to the network check's result, its latencies listed. */
void ts_window_show_network(TsWindow *self);

/* Whether the window has a network check's result to show, for --screenshot's checks. */
gboolean ts_window_has_network_check(TsWindow *self);

/*
 * Pings the device whose page is shown at ip, its Tailscale address, unless
 * a ping is under way; the page shows how it goes, and the ping stops when
 * the page closes. The window emits "pinged" once the ping ends.
 */
void ts_window_ping(TsWindow *self, const char *ip);

/* Stops the ping under way; the page keeps its replies. */
void ts_window_stop_ping(TsWindow *self);

/* For --screenshot: the ping of the device shown, or NULL once its page has closed. */
const TsPingRun *ts_window_get_ping(TsWindow *self);

/* For --screenshot: scrolls the page shown to its ping's replies. */
void ts_window_show_ping(TsWindow *self);

/* The traffic over the last hour of each device on the last account a read named, sampled at each
 * read of tailscaled's state that worked, which the devices' pages graph; NULL if memory ran out as
 * the window was made. */
const ts_traffic *ts_window_get_traffic(TsWindow *self);

/* A clock for the traffic's samples: microseconds, from 0 on, never going back. */
typedef gint64 (*TsTrafficClock)(gpointer data);

/* For --screenshot: samples each read's traffic at the time clock gives, rather than when
 * tailscaled answered the read's status (TsSnapshot's read_at), which NULL puts back. */
void ts_window_set_traffic_clock(TsWindow *self, TsTrafficClock clock, gpointer data);

/* For --screenshot: scrolls another device's page shown to its traffic. */
void ts_window_show_traffic(TsWindow *self);

/*
 * Checks the connection to the device whose page is shown, at ip, its
 * Tailscale address, unless a check is under way: direct or relayed, and
 * when relayed, why (see ts_connection_check_start). The page shows how it
 * goes, and the check stops when the page closes. The window emits
 * "connection-checked" once the check ends.
 */
void ts_window_check_connection(TsWindow *self, const char *ip);

/* Stops the connection check under way; the page keeps what it found. */
void ts_window_stop_connection_check(TsWindow *self);

/* For --screenshot: the connection check of the device shown, or NULL once its page has closed. */
const TsConnectionCheck *ts_window_get_connection_check(TsWindow *self);

/* For --screenshot: scrolls the page shown to its connection check. */
void ts_window_show_connection(TsWindow *self);

/*
 * Puts Tailspin's icon in the desktop's tray, with id as its ID, on a
 * connection of its own to the session bus at the address bus, which goes
 * with the icon, unless the settings have it off; ts_window_set_tray_icon puts
 * it there later. While a tray shows it, closing the window hides it, and
 * Tailspin goes on running; the icon and its menu show the window again.
 */
void ts_window_add_tray(TsWindow *self, const char *bus, const char *id);

/*
 * Leaves the window hidden, in the tray: without a session bus, or with the
 * icon off, it shows it at once; else it shows it after 10 seconds if no tray
 * has shown the icon by then, as one may come up after Tailspin. A tray that
 * goes away later leaves it hidden; starting Tailspin again shows it.
 */
void ts_window_start_hidden(TsWindow *self);

/*
 * Shows the window in use: the mini window, while it's the one open last
 * (see ts_settings_get_mini_window), else the full window, which holds the
 * models and actions that both show and run. Failures, dialogs and toasts
 * show in the window in use too, but for what only the full window does.
 */
void ts_window_present(TsWindow *self);

/* Shows the mini window in place of the full one, or the full one in place of the mini window,
 * and keeps which for Tailspin's next start, as the main menu's and the tray's Mini Window, and the
 * mini window's button, do. */
void ts_window_present_mini(TsWindow *self);
void ts_window_present_full(TsWindow *self);

/* For --screenshot: the mini window, or NULL until it's first needed, which may be while it's
 * hidden. */
TsMiniWindow *ts_window_get_mini(TsWindow *self);

/* The menu of the accounts the main menu lists, items running "win.account" and
 * "win.add-account"; NULL while it lists none. */
GMenuModel *ts_window_get_accounts_menu(TsWindow *self);

/* The devices and services pinned on the account of what the window read last, connected or not,
 * as the sidebar and the mini window's picker order them; none until a read names an account (see
 * ts_pins_account). */
ts_pins ts_window_get_pins(TsWindow *self);

/* Whether the sidebar lists the devices offline, as the main menu's Show Offline Devices says. */
gboolean ts_window_shows_offline(TsWindow *self);

/* Closes the window for good, the mini window with it, as quitting does, tray
 * or not; a logout under way still keeps it until its answer. A dialog open in
 * the window in use only closes. */
void ts_window_quit(TsWindow *self);

/* The tray icon's menu, whose actions are the window's ("win.") and the
 * application's ("app."). */
GMenuModel *ts_window_get_tray_menu(TsWindow *self);

/* What the window last read from tailscaled; NULL if that failed or nothing was read yet.
 * The window emits "updated" each time it has shown what it read. */
const TsSnapshot *ts_window_get_snapshot(TsWindow *self);

/* Whether widgets are being set from tailscaled's state, not by the user. */
gboolean ts_window_is_updating(TsWindow *self);

/* The administrator's policy, as the window last read it, as it reads tailscaled's state and as
 * the user asks for what it may lock (see ts_window_read_policy); never NULL. */
const TsPolicy *ts_window_get_policy(TsWindow *self);

/* Reads the administrator's policy again, as the user asks for something it may lock, and shows
 * what it locks or hides; returns it. */
const TsPolicy *ts_window_read_policy(TsWindow *self);

/* The window's action of the menus' lines that say why an item is locked, which is never
 * enabled, so that they show greyed, and can't be picked. */
#define TS_WINDOW_WHY_LOCKED "why-locked"

/* How an item shows, by the administrator's policy and tailscaled's, as last read. */
ts_item_state ts_window_get_item_state(TsWindow *self, ts_policy_item item);

/* Why a locked item is locked, or one tailscaled's policy sets is set, for people; NULL for one
 * shown or hidden. */
const char *ts_window_get_item_reason(TsWindow *self, ts_policy_item item);

/* Changes one of this device's settings, unless the administrator's policy locks it: then it
 * says why, and shows the setting as it is. It leaves WantRunning as it is: the actions connect and
 * disconnect, as Tailspin's own change, which no notification tells of. */
void ts_window_set_flag(TsWindow *self, ts_pref_flag flag, gboolean value);

/* Uses the peer with this stable ID as exit node; NULL stops using one, which
 * tailscaled then remembers for Use Exit Node. */
void ts_window_use_exit_node(TsWindow *self, const char *id);

/*
 * The routes this device offers are edited as a whole list, built from the one the window
 * shows: these three edit it only once the window shows every change it sent answered, and else
 * say with a toast that they didn't, as an edit built before would undo the change not yet shown.
 */

/* Offers this device as exit node, or stops, unless the administrator's policy locks that, as
 * ts_window_set_flag. */
void ts_window_advertise_exit_node(TsWindow *self, gboolean advertise);

/*
 * Offers the route text names from this device too, keeping the routes it offers, as the dialog
 * from the routes' Offer… asks: unless Tailscale left account, the profile ID tailscaled showed
 * as the dialog opened (any, if NULL), is logging out or switching accounts, or can't be
 * reached, or the route can't be offered by then, as a toast says, or the administrator's policy
 * locks offering routes, as ts_window_set_flag, or Run as Exit Node, and the route would make this
 * device an exit node all the same. A route offered waits for the tailnet's approval.
 */
void ts_window_offer_route(TsWindow *self, const char *text, const char *account);

/* Stops offering a route this device lists, keeping the others, unless the administrator's
 * policy locks offering routes, as ts_window_set_flag. */
void ts_window_stop_offering_route(TsWindow *self, const char *route);

/* Whether the window shows tailscaled's state as it is after every change it sent, or counted,
 * was answered: the routes' edits go only then. */
gboolean ts_window_shows_last_change(TsWindow *self);

/*
 * Shares local_port over HTTPS at port, with the tailnet, and the internet too if funnel, as the
 * dialog from the Web Sharing page's Share a Port… asks: unless Tailscale left account, the
 * profile ID tailscaled showed as the dialog opened (any, if NULL), is logging out or switching
 * accounts, or can't be reached, or the administrator's policy, read again, locks sharing, or
 * sharing with the internet, as a toast says; as one says why it didn't happen, if it didn't.
 */
void ts_window_share_port(TsWindow *self, guint16 local_port, guint16 port, gboolean funnel,
                          const char *account);

/* Stops a share the Web Sharing page lists, unless Tailscale is logging out or switching accounts,
 * or can't be reached, or the administrator's policy, read again, locks sharing, or sharing with
 * the internet, for one it shares with: as ts_window_share_port. */
void ts_window_stop_share(TsWindow *self, const ts_share *share);

/*
 * Shares folder through Taildrive, as the File Sharing page's Add Folder… chose it on account, the
 * profile ID tailscaled showed as its dialog opened (any, if NULL): unless Tailscale has switched
 * accounts, is logging out or switching, or can't be reached, or the administrator's policy, read
 * again, locks Taildrive, or the folder isn't one tailscaled can find, as one GVfs mounted, or its
 * path isn't UTF-8, as a toast says; as one says why it didn't happen, if it didn't.
 */
void ts_window_share_folder(TsWindow *self, GFile *folder, const char *account);

/* Opens the dialog that renames the folder this device shares through Taildrive as name, unless
 * the administrator's policy, read again, locks Taildrive, as a toast says. */
void ts_window_ask_rename_share(TsWindow *self, const char *name);

/*
 * Renames the share from to to, a name as tailscaled keeps it (ts_drive_name_normalize), as the
 * dialog from the File Sharing page's Rename asks: unless Tailscale left account, the profile ID
 * tailscaled showed as the dialog opened (any, if NULL), is logging out or switching accounts, or
 * can't be reached, or the administrator's policy, read again, locks Taildrive, as a toast says;
 * as one says why it didn't happen, if it didn't.
 */
void ts_window_rename_share(TsWindow *self, const char *from, const char *to, const char *account);

/* Stops sharing the folder the File Sharing page lists as name, unless Tailscale is logging out or
 * switching accounts, or can't be reached, or the administrator's policy, read again, locks
 * Taildrive: as ts_window_rename_share. One stopped already, as by another app, is taken as
 * stopped. */
void ts_window_stop_sharing_folder(TsWindow *self, const char *name);

/* Has tailscaled choose the exit node itself, the one it recommends; FALSE stops using an exit
 * node, which tailscaled then remembers for Use Exit Node, Automatic and all. */
void ts_window_set_auto_exit_node(TsWindow *self, gboolean on);

/*
 * Has tailscaled log in to the control server text names, as the dialog from the login page's
 * Change… asks: reads tailscaled's prefs again, and while they hold no login, sets it, then starts
 * tailscaled's login again, as it still goes to the server it started with, once the prefs
 * tailscaled answers the edit with hold no login either; a login it got meanwhile keeps its server,
 * the one the prefs read named, which is set back. Unless this device isn't logged out by then
 * (ts_logged_out), or waits for a login link, a logout or a switch, or the administrator's policy,
 * read again, locks it, as a toast says. Text that isn't a server's address, which the dialog lets
 * none of through, changes nothing.
 */
void ts_window_change_control_server(TsWindow *self, const char *text);

/* Puts Tailspin's icon in the tray or takes it out, as the preferences window does, and keeps
 * the setting; a setting that couldn't be kept is told with a toast, and changes nothing. */
void ts_window_set_tray_icon(TsWindow *self, gboolean shown);

/* Has the desktop's notifications tell what changed while no Tailspin window is active, and files
 * received and the devices watched while the mini window is the active one too, or not, as the
 * preferences window does, and keeps the setting, or says it couldn't with a toast. */
void ts_window_set_notifications(TsWindow *self, gboolean shown);

/* A notification of kind was clicked, as the desktop's portal tells the application in a Flatpak:
 * the window shows what it told of, as for a click the notification server tells of. */
void ts_window_open_notification(TsWindow *self, const char *kind);

/* Whether notifications tell of files received: while Taildrop shows, and they aren't saved as
 * they come. */
gboolean ts_window_tells_of_files(TsWindow *self);

/* Whether notifications tell of the devices watched: while the settings let notifications tell. */
gboolean ts_window_tells_of_watched(TsWindow *self);

/* Whether the window knows the account whose devices it shows, on which they're watched (see
 * ts_pins_account), as it does once it has shown them. */
gboolean ts_window_can_watch(TsWindow *self);

/* Whether the device with this stable ID is watched, on the account whose devices the window
 * shows. */
gboolean ts_window_is_watched(TsWindow *self, const char *id);

/* Watches the device with this stable ID, on the account whose devices the window shows, or stops,
 * as its page's Watch switch does, and keeps that in the settings, or says it couldn't with a
 * toast. */
void ts_window_set_watched(TsWindow *self, const char *id, gboolean watched);

/* The user ssh logs in to the device with this stable ID as, kept for it on the account of what
 * the window read last (ts_pins_account), or NULL for none. */
const char *ts_window_get_ssh_user(TsWindow *self, const char *id);

/* Keeps user, one ssh takes (ts_ssh_user_problem), for the device with this stable ID, on that
 * account, or forgets the one kept with user NULL, as its page's SSH group does: unless the
 * administrator's policy, read again, locks or hides SSH, or the settings can't be written, as a
 * toast then says, and FALSE. */
gboolean ts_window_set_ssh_user(TsWindow *self, const char *id, const char *user);

/*
 * Opens the desktop's terminal with ssh to the device with this stable ID, logged in as user, as
 * its page's Open Terminal does, while the device runs Tailscale SSH (ts_ssh_host), unless the
 * administrator's policy, read again, locks or hides SSH, as a toast then says. The terminal is the
 * first of ts_terminals found in PATH, xdg-terminal-exec where it's there, started, if it ends a
 * startup notification, with an activation token from the window's display, so that its window
 * comes to the front. FALSE if it didn't start, with why in *why for the page to show, g_free it,
 * or NULL when a toast said.
 */
gboolean ts_window_open_ssh(TsWindow *self, const char *id, const char *user, char **why);

/*
 * Copies the command that would log in to that device as user, ssh -l USER -- HOST, quoted as a
 * shell reads it (ts_ssh_command_text), and says in a toast to paste it in a terminal, as its
 * page's Copy Command does in a Flatpak, whose sandbox can't start the desktop's terminal; on the
 * same conditions as ts_window_open_ssh, and FALSE as it is, with why the same way.
 */
gboolean ts_window_copy_ssh_command(TsWindow *self, const char *id, const char *user, char **why);

/* For --screenshot: opens no terminal, but hands launch the command line it would run, as if the
 * first of ts_terminals and ssh were in /usr/bin, without looking for them; NULL puts back the
 * desktop's terminal. */
typedef void (*TsTerminalLaunch)(char *const *argv, gpointer data);
void ts_window_set_terminal_launch(TsWindow *self, TsTerminalLaunch launch, gpointer data);

/* What the notification that tells of a change of the connection says, the one of notices's
 * connected, disconnected and login_needed it tells of first: FALSE if it tells of none. */
gboolean ts_window_connection_notice(const ts_notices *notices, const char **summary,
                                     const char **body);

/* What the notification of files received says, first among them, n in all; g_free both. */
void ts_window_files_notice(const ts_waiting_file *first, size_t n, char **summary, char **body);

/*
 * Follows the network the computer is on through NetworkManager, on the system
 * bus, while the window lives, hidden in the tray or not, for exit node by
 * network: as a rule turns the exit node on or off, or fails to, a toast says
 * so in the window in use while it shows, and a notification while no Tailspin
 * window is active, which tells of a rule's change only while the settings let
 * notifications tell of changes, and of its failure always, standing in for
 * the window.
 */
void ts_window_follow_networks(TsWindow *self);

/* Exit node by network, once the window follows NetworkManager; NULL before, or without a system
 * bus. */
TsNetworks *ts_window_get_networks(TsWindow *self);

/* Marks a network trusted or untrusted, or neither, or chooses the exit node for untrusted
 * networks, as Preferences does, unless the administrator's policy, read again, locks or hides
 * the marks, as ts_window_set_flag; a change that couldn't be kept is told with a toast. */
void ts_window_set_network_trust(TsWindow *self, const char *key, ts_trust trust);
void ts_window_set_untrusted_exit_node(TsWindow *self, const char *id);

/* Reads tailscaled's state this many seconds apart from now on, kept as the tray icon is: what its
 * event stream doesn't say as it changes, while the stream is up, and else everything. */
void ts_window_set_refresh_seconds(TsWindow *self, guint seconds);

/* Whether tailscaled's event stream is up, so that the window shows changes as they come; else,
 * in *why, if why isn't NULL, why it's down, for people, or NULL before it was first tried. */
gboolean ts_window_is_live(TsWindow *self, const char **why);

/* Shows a peer's page, and selects its row unless the search, the hidden
 * offline devices or its collapsed group leave it out of the sidebar; while
 * the window has no read of tailscaled's state, as before its first, the next
 * read that works shows it, if it lists the device. */
void ts_window_show_peer(TsWindow *self, const char *id);

/* Shows the page of Mullvad's exit nodes, while the status lists any, and
 * selects its row unless the search leaves it out of the sidebar. */
void ts_window_show_mullvad(TsWindow *self);

/* Shows the page of the Automatic choice, while the sidebar lists exit nodes,
 * and selects its row unless the search leaves it out of the sidebar. */
void ts_window_show_automatic(TsWindow *self);

/* Shows the Web Sharing page, while the sidebar lists it, and selects its row unless the search
 * leaves it out of the sidebar. */
void ts_window_show_sharing(TsWindow *self);

/* Shows the File Sharing page, while the sidebar lists it, and selects its row unless the search
 * leaves it out of the sidebar. */
void ts_window_show_file_sharing(TsWindow *self);

/* Shows the page of the service with this name, and selects its row unless
 * the search leaves it out of the sidebar; FALSE if the window doesn't list
 * the service, as while it has no read of tailscaled's state, when the next
 * read that works shows it, if it lists the service. */
gboolean ts_window_show_service(TsWindow *self, const char *name);

/* Opens the search and searches for text at once, as if it was typed. */
void ts_window_search(TsWindow *self, const char *text);

/* Empties the search, at once, and closes it, as its button does. */
void ts_window_end_search(TsWindow *self);

/* Opens the main menu of the page shown and returns its popover. */
GtkWidget *ts_window_popup_menu(TsWindow *self);

void ts_window_toast(TsWindow *self, const char *text);

#endif
