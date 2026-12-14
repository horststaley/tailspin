#include "ui/window-accounts.h"

#include <glib/gi18n.h>
#include <string.h>

#include "core/status.h"
#include "core/prefs.h"
#include "ui/accounts.h"

/* Whether tailscaled showed a saved profile with this ID. */
static gboolean has_account(const TsSnapshot *snapshot, const char *id)
{
    for (size_t i = 0; snapshot->have_profiles && i < snapshot->n_profiles; i++) {
        if (strcmp(snapshot->profiles[i].id, id) == 0)
            return TRUE;
    }
    return FALSE;
}

/* Whether tailscaled showed a saved profile other than the current one. */
static gboolean has_other_accounts(const TsSnapshot *snapshot)
{
    for (size_t i = 0; snapshot->have_profiles && i < snapshot->n_profiles; i++) {
        if (strcmp(snapshot->profiles[i].id, snapshot->profile.id) != 0)
            return TRUE;
    }
    return FALSE;
}

gboolean ts_window_accounts_may_switch(const TsSnapshot *snapshot, gboolean changing,
                                       const char *id)
{
    return snapshot != NULL && !changing && has_account(snapshot, id) &&
           strcmp(id, snapshot->profile.id) != 0;
}

gboolean ts_window_accounts_may_log_out(const TsSnapshot *snapshot, const char *account)
{
    /* Another client may have begun a logout, or switched accounts, while the
     * dialog was open; it spoke of the account current when it opened, and a
     * logout ends whichever is current. */
    return snapshot != NULL && ts_can_log_out(snapshot->status.backend_state, &snapshot->prefs) &&
           ts_account_is_current(account, snapshot->have_profiles ? &snapshot->profile : NULL);
}

char *ts_window_accounts_logout_body(const TsSnapshot *snapshot)
{
    const ts_prefs *prefs = &snapshot->prefs;
    gboolean others = has_other_accounts(snapshot);
    GString *body = g_string_new(_("This device will leave your tailnet, and Tailscale will reset "
                                   "its settings on this device."));

    if (strcmp(prefs->operator_user, g_get_user_name()) == 0) {
        char *command = ts_operator_command(prefs->operator_user);

        g_string_append_printf(body,
                               /* Translators: after a sentence, with its space; %s is a command. */
                               others ? _(" That makes you no longer Tailscale's operator, so "
                                          "before logging in again or switching accounts from "
                                          "Tailspin, run %s again.")
                                      /* Translators: as the sentence above. */
                                      : _(" That makes you no longer Tailscale's operator, so "
                                          "before logging in again from Tailspin, run %s again."),
                               command);
        g_free(command);
    }
    if (ts_prefs_admin_console_url(prefs) == NULL)
        g_string_append_printf(body,
                               /* Translators: after a sentence, with its space; %s is a URL. */
                               _(" Logging in again from Tailspin will use Tailscale's control "
                                 "server, not %s."),
                               prefs->control_url);
    if (others)
        g_string_append(body, _(" Your other accounts stay on this device."));
    return g_string_free(body, FALSE);
}
