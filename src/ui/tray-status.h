/* What the tray icon and its menu show of what the window read from tailscaled, with GLib alone. */
#ifndef TAILSPIN_TRAY_STATUS_H
#define TAILSPIN_TRAY_STATUS_H

#include <glib.h>

#include "ui/client.h"
#include "ui/tray-icon.h"

/* For each: snapshot is NULL before the first fetch; a failed one has !ok. */

/* Connected through an exit node, connected, or neither. */
ts_tray_icon ts_tray_status_icon(const TsSnapshot *snapshot);

/* The tooltip's text: "Connected to TAILNET", "Disconnected", and so on. */
char *ts_tray_status_text(const TsSnapshot *snapshot);

/* The state alone, as the tooltip says it but for "Connected", without the tailnet and the exit
 * node: "Connected", "Disconnected", "Not logged in", and so on. */
const char *ts_tray_state_text(const TsSnapshot *snapshot);

/* The address of this device the menu's This Device item copies: its first
 * IPv4 address, else its first; NULL while there's none. */
const char *ts_tray_device_address(const TsSnapshot *snapshot);

/* That item's label, mnemonic and all: "This _Device: NAME (ADDRESS)", or
 * "This _Device" while there's no address. */
char *ts_tray_device_label(const TsSnapshot *snapshot);

#endif
