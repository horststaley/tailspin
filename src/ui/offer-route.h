/* The dialog that offers a subnet route from this device: it checks the network the user gives as
 * ts_prefs_check_route does, against what the window read last, tailscaled's state and the
 * administrator's policy, and offers it through the window. */
#ifndef TAILSPIN_OFFER_ROUTE_H
#define TAILSPIN_OFFER_ROUTE_H

#include <adwaita.h>
#include <glib/gi18n.h>

#include "ui/window.h"

/* Translated from its variable's English. */
#define TS_OFFER_ROUTE_HEADING _(ts_offer_route_heading)
extern const char *const ts_offer_route_heading;

/* A dialog for window to present: it checks the network again each time the window reads
 * tailscaled's state, and Offer has the window offer it, on the account the dialog opened on. */
AdwDialog *ts_offer_route_dialog_new(TsWindow *window);

#endif
