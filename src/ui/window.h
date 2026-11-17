/* The main window: a sidebar of devices and the selected device's page. */
#ifndef TAILSPIN_WINDOW_H
#define TAILSPIN_WINDOW_H

#include <adwaita.h>

#include "core/localapi.h"
#include "core/prefs.h"

#define TS_TYPE_WINDOW (ts_window_get_type())
G_DECLARE_FINAL_TYPE(TsWindow, ts_window, TS, WINDOW, AdwApplicationWindow)

TsWindow *ts_window_new(AdwApplication *app, const ts_localapi_addr *addr);

/* Whether widgets are being set from tailscaled's state, not by the user. */
gboolean ts_window_is_updating(TsWindow *self);

void ts_window_set_flag(TsWindow *self, ts_pref_flag flag, gboolean value);

/* Uses the peer with this stable ID as exit node; NULL stops using one. */
void ts_window_use_exit_node(TsWindow *self, const char *id);

void ts_window_advertise_exit_node(TsWindow *self, gboolean advertise);

/* Selects a peer in the sidebar and shows its page. */
void ts_window_show_peer(TsWindow *self, const char *id);

void ts_window_toast(TsWindow *self, const char *text);

#endif
