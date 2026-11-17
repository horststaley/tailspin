/* The accounts the main menu lists, with GLib alone, so the tests can check them. */
#ifndef TAILSPIN_ACCOUNTS_H
#define TAILSPIN_ACCOUNTS_H

#include <glib.h>

#include "core/profiles.h"

/* The menu item that offers to add an account; D, as the admin console's item takes A. */
#define TS_ADD_ACCOUNT_LABEL "A_dd an Account…"

/* The heading of the dialog after a switch to an account whose settings don't
 * name the user its operator. */
#define TS_NOT_OPERATOR_HEADING "Not This Account's Operator"

/* A profile's label in the menu: its name and, unless that's the same, its
 * tailnet, with underscores doubled, as a menu takes one for a mnemonic. */
char *ts_account_label(const ts_profile *profile);

/* Whether the menu offers to add an account while this profile is current:
 * only while a saved one is, as logging in on a new one saves it. */
gboolean ts_accounts_offer_add(const ts_profile *current);

/* The command that adds an account and makes user its operator. tailscale
 * login uses Tailscale's control server unless given another: control_url, if
 * it isn't NULL, quoted for the shell the command is pasted into. */
char *ts_add_account_command(const char *user, const char *control_url);

#endif
