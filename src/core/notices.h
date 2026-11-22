/*
 * What a desktop notification tells of, between two reads of tailscaled's
 * state: the device connected or disconnected by someone other than Tailspin,
 * a login it held needing to be made again, and files received.
 */
#ifndef TAILSPIN_NOTICES_H
#define TAILSPIN_NOTICES_H

#include <stdbool.h>
#include <stddef.h>

#include "prefs.h"
#include "status.h"
#include "taildrop.h"

/* One read of tailscaled's state: the account current (ts_notices_account), its status and prefs,
 * and the files tailscaled keeps for this device's user, if it listed them. */
typedef struct {
    const char *account;
    const ts_status *status;
    const ts_prefs *prefs;
    bool have_files;
    const ts_waiting_file *files;
    size_t n_files;
} ts_reading;

typedef struct {
    bool connected;        /* WantRunning turned on */
    bool disconnected;     /* WantRunning turned off */
    bool login_needed;     /* tailscaled waits for a login again, holding the one it had */
    size_t n_received;     /* files received */
} ts_notices;

/*
 * What changed from before to after that notifications tell of, both reads of
 * the same account: nothing for two of different accounts, as a switch or a
 * logout changes all of it. A connection change is WantRunning turned on or off
 * while tailscaled holds a login in both reads, Stopped, Starting or Running,
 * or NoState as a connect through its Start leaves it till a network map comes,
 * and its prefs aren't logged out, as a logout leaves them a moment; not if
 * tailspin_changed, as Tailspin connected, disconnected, logged out or switched
 * accounts between them. A login needed is tailscaled waiting for one in after,
 * NeedsLogin, while it held one in before, in another state, whoever made it
 * show, as a connect may; not while either's prefs are logged out, as a logout
 * that can't reach the control server leaves them. Files received are those
 * after lists and before didn't, by name, while both list them.
 */
void ts_notices_find(const ts_reading *before, const ts_reading *after, bool tailspin_changed,
                     ts_notices *out);

/*
 * The files a notification of files received tells of, after a read: of told, the n_told names it
 * told of till then, those after still lists, as one saved, deleted or of another account doesn't
 * wait any more; then those received from before to after, as ts_notices_find counts them; each
 * once. Puts their indices in after->files in out, which has room for after->n_files, and returns
 * how many.
 */
size_t ts_notices_told(const char *const *told, size_t n_told, const ts_reading *before,
                       const ts_reading *after, size_t *out);

/* The account a read is of: the current profile's ID, profile_id, while tailscaled lists the
 * profiles, which it shows only to root and its operator; else the node's ID, which the prefs show
 * to anyone, and which a switch or a logout changes, and an expired key doesn't; else "". */
const char *ts_notices_account(const char *profile_id, const ts_prefs *prefs);

#endif
