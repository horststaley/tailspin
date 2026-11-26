/* The dialog that shares a local port: it checks what the user gives against what the window read
 * last, tailscaled's state, the tailnet's and the administrator's policy, and shares it through
 * the window. */
#ifndef TAILSPIN_SHARE_PORT_H
#define TAILSPIN_SHARE_PORT_H

#include <adwaita.h>
#include <glib/gi18n.h>

#include "ui/window.h"

/* Translated from its variable's English. */
#define TS_SHARE_PORT_HEADING _(ts_share_port_heading)
extern const char *const ts_share_port_heading;

/*
 * A dialog for window to present: it takes the local port, whom to share it with, the tailnet or
 * the internet too, unless the administrator's policy hides Funnel, and the HTTPS port, of
 * ts_serve_ports, the first one free at first; it shows the link the share will have, checks
 * again each time the window reads tailscaled's state, and Share has the window share it, on the
 * account the dialog opened on.
 */
AdwDialog *ts_share_port_dialog_new(TsWindow *window);

#endif
