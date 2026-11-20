/* Devices and services pinned to the top of their sections of the sidebar, and whose they are. */
#ifndef TAILSPIN_PINS_H
#define TAILSPIN_PINS_H

#include <stdbool.h>
#include <stddef.h>

#include "prefs.h"
#include "status.h"

/* No place among the pinned: see ts_pins_rank. */
#define TS_PINS_NONE SIZE_MAX

/*
 * What's pinned, each list in the order pinned: devices by their stable IDs,
 * services by their names as tailscaled gives them ("svc:web").
 */
typedef struct {
    const char *const *devices;
    size_t n_devices;
    const char *const *services;
    size_t n_services;
} ts_pins;

/* Where name is in a list of n pinned: the first place it's at, or TS_PINS_NONE. */
size_t ts_pins_rank(const char *const *pinned, size_t n, const char *name);

/*
 * The account whose pins the window shows, as the status gives it: the ID of
 * this device's user, then a space and the tailnet's name, unless it has
 * none; and, unless the control server is Tailscale's own, a space and the
 * server's URL, as other servers, such as Headscale, number their users from
 * 1. Every user can read these, and they stay when this device's node is
 * made again, as after tailscaled's state is wiped. malloc'd; NULL without a
 * node ID, as before a network map, or a user ID, or when memory runs out.
 */
char *ts_pins_account(const ts_status *status, const ts_prefs *prefs);

/* Whether a pinned device is still in the tailnet: the status lists it, among the peers or
 * Mullvad's exit nodes. */
bool ts_pins_device_listed(const ts_status *status, const char *id);

#endif
