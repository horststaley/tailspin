/* The dialog that changes the control server Log In uses, while this device is logged out: it
 * checks the address the user gives as ts_prefs_check_control_url does, and has the window use
 * it. */
#ifndef TAILSPIN_CONTROL_SERVER_H
#define TAILSPIN_CONTROL_SERVER_H

#include <adwaita.h>
#include <glib/gi18n.h>

#include "ui/window.h"

#define TS_CONTROL_SERVER_HEADING _("Change the Control Server")

/* Why the control server isn't changed while this device waits for a login but holds one. */
#define TS_CONTROL_SERVER_HELD \
    _("This device's account stays on its server: log out first, or add an account on another " \
      "server.")

/* A dialog for window to present: it checks the address again each time the window reads
 * tailscaled's state, and Use This Server, or Use Tailscale's while another is in use, has the
 * window change to it. */
AdwDialog *ts_control_server_dialog_new(TsWindow *window);

#endif
