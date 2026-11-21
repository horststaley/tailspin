/*
 * The mini window: a compact window, shown in place of the full one, with the connection switch,
 * this device's name and address, the exit node in use with a picker, and the account switcher.
 * It shows what the full window read from tailscaled, and its controls run the full window's own
 * actions ("win."), as its switches, menus and tray icon do.
 */
#ifndef TAILSPIN_MINI_WINDOW_H
#define TAILSPIN_MINI_WINDOW_H

#include <adwaita.h>

#include "ui/client.h"
#include "ui/window.h"

#define TS_TYPE_MINI_WINDOW (ts_mini_window_get_type())
G_DECLARE_FINAL_TYPE(TsMiniWindow, ts_mini_window, TS, MINI_WINDOW, AdwWindow)

/* The mini window of window, in its application, with its actions; window destroys it, and
 * decides what closing it does. */
TsMiniWindow *ts_mini_window_new(TsWindow *window);

/* Shows what window read from tailscaled, snapshot, as for the tray: NULL before the first fetch,
 * !ok for one that failed. */
void ts_mini_window_update(TsMiniWindow *self, const TsSnapshot *snapshot);

void ts_mini_window_add_toast(TsMiniWindow *self, AdwToast *toast);

/* For --screenshot: opens the exit node picker, or the account switcher, and returns its popover;
 * NULL if its row is hidden. */
GtkWidget *ts_mini_window_popup_exit_nodes(TsMiniWindow *self);
GtkWidget *ts_mini_window_popup_accounts(TsMiniWindow *self);

#endif
