/* Starts and drives tests/fake_tailscaled.py, the fake LocalAPI the tests talk to. */
#ifndef TAILSPIN_FAKE_H
#define TAILSPIN_FAKE_H

#include <stdbool.h>
#include <sys/types.h>

#include "core/localapi.h"
#include "core/netcheck.h"

typedef struct {
    pid_t pid;
    int stdin_fd; /* closing it stops the fake */
    ts_localapi_addr addr;
} fake_daemon;

/*
 * Runs `python script --listen listen`. Returns 1 once the fake listens, 0 if
 * that kind of socket isn't available here, and -1 on any other failure.
 */
int fake_start(fake_daemon *fake, const char *python, const char *script, const char *listen);
void fake_stop(fake_daemon *fake);

/* Sends a request to the fake's controls; returns the HTTP status, or -1. */
int fake_control(const fake_daemon *fake, const char *method, const char *path, const char *body);

/* Like fake_control, but also returns the response body (malloc'd) in *out. */
int fake_control_body(const fake_daemon *fake, const char *method, const char *path,
                      const char *body, char **out);

/*
 * Options for a network check that point the router's probes, UPnP's
 * multicast and the DERP servers' plain HTTP at the fake's servers, on
 * 127.0.0.1, never this machine's router; false if the fake doesn't say where.
 */
bool fake_netcheck_options(const fake_daemon *fake, ts_netcheck_options *o);

#endif
