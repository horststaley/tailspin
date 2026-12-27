/* Devices and services pinned to the top of the sidebar, and whose they are. */
#ifndef TAILSPIN_PINS_H
#define TAILSPIN_PINS_H

#include <stdbool.h>
#include <stddef.h>

#include "prefs.h"
#include "services.h"
#include "status.h"

/* No place among the pinned: see ts_pins_rank. */
#define TS_PINS_NONE SIZE_MAX

/*
 * What's pinned, in the order pinned: devices by their stable IDs, and
 * services by their names as tailscaled gives them, which start with "svc:".
 */
typedef struct {
    const char *const *pinned;
    size_t n;
} ts_pins;

/* Where name is in a list of n pinned: the first place it's at, or TS_PINS_NONE. */
size_t ts_pins_rank(const char *const *pinned, size_t n, const char *name);

/*
 * The account whose pins the window shows, as the status gives it: the ID of
 * this device's user, then a space and the tailnet's name, unless it has
 * none; and, unless the control server is Tailscale's own, a space and the
 * server's URL, without a slash at its end, as other servers, such as
 * Headscale, number their users from 1, the tailnet's part left empty, with
 * its space, when it has no name. In the tailnet's name and the URL, each
 * space is written %20 and each % is written %25, so that one account's parts
 * can't read as another's; a key with either, or with the tailnet's part left
 * empty, starts with a %, as no key written before this escaping does, so
 * that it can't be the one another account had then. Every user can read
 * these, and they
 * stay when this device's node is made again, as after tailscaled's state is
 * wiped. malloc'd; NULL without a node ID, as before a network map, or a user
 * ID, or when memory runs out.
 */
char *ts_pins_account(const ts_status *status, const ts_prefs *prefs);

/*
 * Whether what's pinned as id is still in the tailnet: a device the status
 * lists, this device, a peer or one of Mullvad's exit nodes, or a service
 * services lists. With services NULL, as when tailscaled didn't list them, a
 * service is taken to be there yet.
 */
bool ts_pins_listed(const ts_status *status, const ts_services *services, const char *id);

#endif
