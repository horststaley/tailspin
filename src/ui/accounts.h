/* The accounts the main menu lists, with GLib alone, so the tests can check them. */
#ifndef TAILSPIN_ACCOUNTS_H
#define TAILSPIN_ACCOUNTS_H

#include <glib.h>

#include "core/profiles.h"

/* The menu item that offers to add an account; D, as the admin console's item takes A. */
#define TS_ADD_ACCOUNT_LABEL "A_dd an Account…"

/* A profile's label in the menu: its name and, unless that's the same, its
 * tailnet, with underscores doubled, as a menu takes one for a mnemonic. */
char *ts_account_label(const ts_profile *profile);

/* Whether the menu offers to add an account while this profile is current:
 * only while a saved one is, as logging in on a new one saves it. */
gboolean ts_accounts_offer_add(const ts_profile *current);

#endif
