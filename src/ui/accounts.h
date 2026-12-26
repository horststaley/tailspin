/* The accounts the main menu lists, with GLib alone, so the tests can check them. */
#ifndef TAILSPIN_ACCOUNTS_H
#define TAILSPIN_ACCOUNTS_H

#include <glib.h>
#include <glib/gi18n.h>

#include "core/profiles.h"

/* The menu item that offers to add an account; D, as the admin console's item takes A. */
#define TS_ADD_ACCOUNT_LABEL _("A_dd an Account…")

/* The heading of the dialog after a switch to an account whose settings don't
 * name the user its operator. */
#define TS_NOT_OPERATOR_HEADING _("Not This Account's Operator")

/* The heading of the dialog that says how to add an account. */
#define TS_ADD_ACCOUNT_HEADING _("Add an Account")

/* Text as a menu shows it: underscores doubled, as a menu takes one for a mnemonic. */
char *ts_menu_escape(const char *text);

/* What a profile goes by: its name, else its ID, and its tailnet in
 * parentheses unless it has none or it's the same. */
char *ts_account_title(const ts_profile *profile);

/* A profile's label in the menu: its title, escaped as ts_menu_escape does. */
char *ts_account_label(const ts_profile *profile);

/* Whether the menu offers to add an account while this profile is current:
 * only while a saved one is, as logging in on a new one saves it. */
gboolean ts_accounts_offer_add(const ts_profile *current);

/* Whether account, the ID of the profile current as a dialog opened, or NULL if tailscaled
 * showed none then, is still current: current, NULL while tailscaled shows none. A dialog that
 * spoke of one account mustn't act on another, nor one that spoke of none on the account
 * tailscaled has come to show since, which may not be the one current as it opened. Showing none
 * includes a read of the profiles that failed or was refused, so that with none shown both then
 * and now, a dialog acts on whichever account is current, which Tailspin couldn't see. */
gboolean ts_account_is_current(const char *account, const ts_profile *current);

/* A word as a shell reads it back unchanged once pasted: as it is if it holds
 * only letters, digits and _@%+=:,./- (as Python's shlex.quote decides), else
 * in single quotes. User names can hold others, as winbind's DOMAIN\user. */
char *ts_shell_word(const char *word);

/* The command that makes user tailscaled's operator, for the account in use. */
char *ts_operator_command(const char *user);

/* The command that adds an account and makes user its operator. tailscale
 * login uses Tailscale's control server unless given another: control_url, if
 * it isn't NULL. */
char *ts_add_account_command(const char *user, const char *control_url);

#endif
