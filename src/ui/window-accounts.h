/* What the window decides of its accounts: which it switches to, whether it logs out, and what
 * logging out does, from a read alone. */
#ifndef TAILSPIN_WINDOW_ACCOUNTS_H
#define TAILSPIN_WINDOW_ACCOUNTS_H

#include <glib.h>

#include "ui/client.h"

/* Whether snapshot, a read that worked, or NULL, lets the window switch to the account id: one it
 * lists, other than the current one, while no logout or switch waits (changing). */
gboolean ts_window_accounts_may_switch(const TsSnapshot *snapshot, gboolean changing,
                                       const char *id);

/* Whether snapshot, a read that worked, or NULL, still lets the window log out once the user
 * confirmed it for account, the ID of the account current as they were asked, or NULL: it can log
 * out (ts_can_log_out), and account is still current (ts_account_is_current). */
gboolean ts_window_accounts_may_log_out(const TsSnapshot *snapshot, const char *account);

/*
 * What logging out does, for the dialog that asks, from snapshot, a read that worked. tailscaled
 * deletes this device's profile as it logs out, so every setting goes back to its default, the
 * operator and the control server too, and switches to a new profile, not to another account.
 * Plain text; g_free it.
 */
char *ts_window_accounts_logout_body(const TsSnapshot *snapshot);

#endif
