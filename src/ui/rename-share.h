/* The dialog that renames a folder this device shares through Taildrive: it checks the new name
 * against tailscaled's rules and what the window read last, and renames it through the window. */
#ifndef TAILSPIN_RENAME_SHARE_H
#define TAILSPIN_RENAME_SHARE_H

#include <adwaita.h>
#include <glib/gi18n.h>

#include "ui/window.h"

#define TS_RENAME_SHARE_HEADING _("Rename Share")

/*
 * A dialog for window to present, for the share named name: it takes the new name, checks it, as
 * tailscaled would keep it, in lower case, against tailscaled's rules and the other shares, again
 * each time the window reads tailscaled's state, and Rename has the window rename the share to
 * it, on the account the dialog opened on.
 */
AdwDialog *ts_rename_share_dialog_new(TsWindow *window, const char *name);

#endif
