/* The main window: a sidebar of devices and the selected device's page. */
#ifndef TAILSPIN_WINDOW_H
#define TAILSPIN_WINDOW_H

#include <adwaita.h>

#include "core/localapi.h"
#include "core/prefs.h"
#include "ui/client.h"

#define TS_TYPE_WINDOW (ts_window_get_type())
G_DECLARE_FINAL_TYPE(TsWindow, ts_window, TS, WINDOW, AdwApplicationWindow)

TsWindow *ts_window_new(AdwApplication *app, const ts_localapi_addr *addr);

/*
 * Puts Tailspin's icon in the desktop's tray, on connection, the session bus,
 * with id as its ID. While a tray shows it, closing the window hides it, and
 * Tailspin goes on running; the icon and its menu show the window again.
 */
void ts_window_add_tray(TsWindow *self, GDBusConnection *connection, const char *id);

/*
 * Leaves the window hidden, in the tray: without a session bus, it shows it at
 * once; else it shows it after 10 seconds if no tray has shown the icon by then,
 * as one may come up after Tailspin. A tray that goes away later leaves it
 * hidden; starting Tailspin again shows it.
 */
void ts_window_start_hidden(TsWindow *self);

void ts_window_present(TsWindow *self);

/* Closes the window for good, as quitting does, tray or not; a logout under
 * way still keeps it until its answer. A dialog open in it only closes. */
void ts_window_quit(TsWindow *self);

/* The tray icon's menu, whose actions are the window's ("win.") and the
 * application's ("app."). */
GMenuModel *ts_window_get_tray_menu(TsWindow *self);

/* What the window last read from tailscaled; NULL if that failed or nothing was read yet.
 * The window emits "updated" each time it has shown what it read. */
const TsSnapshot *ts_window_get_snapshot(TsWindow *self);

/* Whether widgets are being set from tailscaled's state, not by the user. */
gboolean ts_window_is_updating(TsWindow *self);

void ts_window_set_flag(TsWindow *self, ts_pref_flag flag, gboolean value);

/* Uses the peer with this stable ID as exit node; NULL stops using one, which
 * tailscaled then remembers for Use Exit Node. */
void ts_window_use_exit_node(TsWindow *self, const char *id);

void ts_window_advertise_exit_node(TsWindow *self, gboolean advertise);

/* Shows a peer's page, and selects its row unless the search or the hidden
 * offline devices leave it out of the sidebar. */
void ts_window_show_peer(TsWindow *self, const char *id);

/* Opens the search and searches for text at once, as if it was typed. */
void ts_window_search(TsWindow *self, const char *text);

/* Opens the main menu of the page shown and returns its popover. */
GtkWidget *ts_window_popup_menu(TsWindow *self);

void ts_window_toast(TsWindow *self, const char *text);

#endif
