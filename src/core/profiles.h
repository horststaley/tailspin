/*
 * tailscaled's login profiles, the accounts this device can switch between
 * (GET /localapi/v0/profiles/ and /localapi/v0/profiles/current; POST
 * /localapi/v0/profiles/ID switches). tailscaled shows them only to root and
 * to its operator, which each profile's own prefs name.
 */
#ifndef TAILSPIN_PROFILES_H
#define TAILSPIN_PROFILES_H

#include <stdbool.h>
#include <stddef.h>

/* Strings are never NULL. */
typedef struct {
    char *id;      /* "" for the new profile tailscaled keeps until a login on it finishes */
    char *name;    /* the account's name: the nickname it was given, else its login name */
    char *tailnet; /* the tailnet's display name, else its domain name, or "" */
} ts_profile;

/* Parses one profile, as /localapi/v0/profiles/current answers; null reads as
 * a new profile. On failure returns false and leaves *out empty. */
bool ts_profile_parse(const char *json, size_t len, ts_profile *out);
void ts_profile_clear(ts_profile *profile);

/* Parses the profiles tailscaled saved, as /localapi/v0/profiles/ answers, in
 * its order; null reads as none, and elements that aren't objects or have no
 * ID are skipped. On failure returns false and sets *out to NULL and *n to 0. */
bool ts_profiles_parse(const char *json, size_t len, ts_profile **out, size_t *n);
void ts_profiles_free(ts_profile *profiles, size_t n);

/* The request path that switches to a profile: /localapi/v0/profiles/ and its
 * ID, percent-encoded. NULL when memory runs out. */
char *ts_profile_switch_path(const char *id);

#endif
