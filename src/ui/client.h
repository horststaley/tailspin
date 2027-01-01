/*
 * LocalAPI requests run on a worker thread; results come back on the main loop.
 * Each _async function's source, a GObject or NULL, is what its callback gets
 * as its first argument: held till the callback returns, and let go of there,
 * on the main loop, never on the worker. The GAsyncResult, a GTask, has no
 * source object.
 */
#ifndef TAILSPIN_CLIENT_H
#define TAILSPIN_CLIENT_H

#include <gio/gio.h>

#include "core/derpmap.h"
#include "core/drive.h"
#include "core/localapi.h"
#include "core/netcheck.h"
#include "core/ping.h"
#include "core/policy.h"
#include "core/prefs.h"
#include "core/profiles.h"
#include "core/serve.h"
#include "core/services.h"
#include "core/status.h"
#include "core/suggest.h"
#include "core/taildrop.h"

/* tailscaled's status and prefs, or why they couldn't be read, and its accounts. */
typedef struct {
    gboolean ok;
    char *error; /* for people: set exactly when !ok, else NULL */
    ts_status status;
    gint64 read_at; /* when the status came, on ts_client_boot_time's clock */
    ts_prefs prefs;
    /* Whether tailscaled showed its profiles, which it shows only to root and
     * its operator: then the current one, and those it saved. */
    gboolean have_profiles;
    gboolean profiles_refused; /* it answered 403: not root, nor this account's operator */
    ts_profile profile;
    ts_profile *profiles;
    size_t n_profiles;
    /* The files tailscaled received for this device's user and keeps till
     * they're saved or deleted, which it shows only to root and its operator. */
    gboolean have_files;
    gboolean files_refused; /* it answered 403 */
    ts_waiting_file *files;
    size_t n_files;
    /* The Tailscale Services this device can reach, which tailscaled lists from 1.98 on, once it
     * has a network map: none before, or when it answers otherwise. */
    gboolean have_services; /* it listed them */
    ts_services services;
    /* What this device shares, as tailscaled's serve configuration says, which it shows to any
     * user from 1.36 on, and to root and its operator alone before: have_shares once that's
     * read; serve_missing when tailscaled answered 404, as one before 1.34, or built without
     * Serve, does. */
    gboolean have_shares;
    gboolean serve_missing;
    gboolean serve_refused; /* it answered 403, as before 1.36 to all but root and its operator */
    ts_shares shares;
    /* The folders this device shares through Taildrive, which tailscaled lists to any user from
     * 1.64 on: have_drive once that's read; drive_missing when it answered 404, as one before 1.64,
     * or built without Taildrive, does; drive_refused when it answered 403, as it does while the
     * tailnet's policy doesn't let this device share folders. */
    gboolean have_drive;
    gboolean drive_missing;
    gboolean drive_refused;
    ts_drive_shares drive;
    /* What tailscaled's own system policy sets of what Tailspin's policy can lock, which
     * tailscaled enforces: nothing when it has no policy, or doesn't say. */
    ts_daemon_policy daemon_policy;
    /* The exit node tailscaled recommends, which it says from 1.66 on, but while it needs a login
     * or an admin's approval: its ID is NULL or "" while it recommends none, or couldn't be asked,
     * or answered otherwise. */
    ts_suggestion suggestion;
    /* This read asked tailscaled for it, rather than keep the one read before (see
     * ts_snapshot_keep_unread). */
    gboolean asked_suggestion;
    /* What this read read besides the status (TS_READ_*, in core/ipnbus.h): the other parts are
     * empty till ts_snapshot_keep_unread lends them from the snapshot read before. */
    unsigned reads;
    /* The parts lent to the snapshot read after it, which it then no longer frees. */
    unsigned lent;
} TsSnapshot;

void ts_snapshot_free(TsSnapshot *snapshot);

/* Microseconds since the computer started, the time it slept included, as the traffic's samples
 * are timed by; else GLib's monotonic clock's. */
gint64 ts_client_boot_time(void);

/* Reads status and prefs, then the profiles, the files, the services, what
 * this device shares, tailscaled's system policy, the exit node recommended
 * and the folders this device shares through Taildrive, whose absence isn't a
 * failure. */
void ts_client_fetch_async(const ts_localapi_addr *addr, gpointer source, GCancellable *cancellable,
                           GAsyncReadyCallback callback, gpointer user_data);

/* Reads as ts_client_fetch_async does, but only the status and the parts reads names (TS_READ_*):
 * the snapshot's others are empty till ts_snapshot_keep_unread lends them. */
void ts_client_fetch_some_async(const ts_localapi_addr *addr, unsigned reads, gpointer source,
                                GCancellable *cancellable, GAsyncReadyCallback callback,
                                gpointer user_data);

/*
 * Lends a snapshot read that worked the parts it didn't read from before, the snapshot read before
 * it, which no longer frees them: free before first, as the snapshot takes its place. The exit
 * node recommended is lent only in the states a read asks for it in (all but those that need a
 * login or an admin's approval), as a read in the others has none.
 */
void ts_snapshot_keep_unread(TsSnapshot *snapshot, TsSnapshot *before);

/* NULL if the fetch was cancelled. */
TsSnapshot *ts_client_fetch_finish(GAsyncResult *result);

/* Sends one request, waiting up to timeout_ms for the answer, such as
 * TS_LOCALAPI_TIMEOUT_MS; body may be NULL and is copied. */
void ts_client_send_async(const ts_localapi_addr *addr, const char *method, const char *path,
                          const char *body, int timeout_ms, gpointer source,
                          GCancellable *cancellable, GAsyncReadyCallback callback,
                          gpointer user_data);

/*
 * Stops using the exit node so that tailscaled remembers it, for Use Exit Node
 * to turn back on (ts_prefs_use_exit_node_path). tailscaled before 1.64 hasn't
 * that request and answers 404: then it sends the prefs edit that stops using
 * it, which forgets it. Finish with ts_client_send_finish.
 */
void ts_client_stop_exit_node_async(const ts_localapi_addr *addr, int timeout_ms, gpointer source,
                                    GCancellable *cancellable, GAsyncReadyCallback callback,
                                    gpointer user_data);

/* NULL if the request was cancelled. Free with ts_client_response_free. */
ts_localapi_response *ts_client_send_finish(GAsyncResult *result);

void ts_client_response_free(ts_localapi_response *resp);

/* What a change to what this device shares came to. */
typedef struct {
    ts_serve_edit edit; /* TS_SERVE_EDITED, else why the configuration read couldn't be changed */
    ts_localapi_response response; /* tailscaled's last answer, to the read or to the change */
} TsShareChange;

void ts_share_change_free(TsShareChange *change);

/* A copy of share, its strings copied too, as the page keeps for a share it lists; free it with
 * ts_client_share_free, which takes NULL. */
ts_share *ts_client_share_copy(const ts_share *share);
void ts_client_share_free(gpointer share);

/*
 * Shares local_port with the tailnet, and the internet too if funnel, over HTTPS at port, at host,
 * this device's MagicDNS name, as ts_serve_share_port does: reads tailscaled's serve configuration,
 * changes it, and sends it back If-Match its ETag, which tailscaled refuses once another client
 * changed it meanwhile; then reads it again and changes that, up to 3 times in all. host may be
 * NULL or empty, as a device's MagicDNS name may be: once the configuration is read, the change is
 * then TS_SERVE_INVALID, and nothing goes back. A read that fails leaves TS_SERVE_EDITED with its
 * response, whatever host is. Finish with ts_client_share_finish.
 */
void ts_client_share_port_async(const ts_localapi_addr *addr, const char *host, guint16 port,
                                guint16 local_port, gboolean funnel, gpointer source,
                                GCancellable *cancellable, GAsyncReadyCallback callback,
                                gpointer user_data);

/* Stops a share, as ts_serve_stop_share does, as ts_client_share_port_async changes the
 * configuration. Finish with ts_client_share_finish. */
void ts_client_stop_share_async(const ts_localapi_addr *addr, const ts_share *share,
                                gpointer source, GCancellable *cancellable,
                                GAsyncReadyCallback callback, gpointer user_data);

/* NULL if the change was cancelled. Free with ts_share_change_free. */
TsShareChange *ts_client_share_finish(GAsyncResult *result);

/* What sharing a folder through Taildrive came to. */
typedef struct {
    ts_localapi_response response; /* tailscaled's last answer: to the read of its shares, or to
                                    * the share */
    char *name;          /* the name the folder was shared as, once that was asked; else NULL */
    gboolean malformed;  /* the shares read couldn't be read, so nothing was asked */
    gboolean nomem;      /* memory ran out, so nothing was asked */
} TsDriveShared;

void ts_drive_shared_free(TsDriveShared *shared);

/*
 * Shares the folder at path, named folder, through Taildrive: reads the shares tailscaled has,
 * then shares it under a name none of them has (ts_drive_name_for_folder), as tailscaled replaces
 * a share of the same name. path is UTF-8. Finish with ts_client_drive_share_finish.
 */
void ts_client_drive_share_async(const ts_localapi_addr *addr, const char *path,
                                 const char *folder, gpointer source, GCancellable *cancellable,
                                 GAsyncReadyCallback callback, gpointer user_data);

/* NULL if it was cancelled. Free with ts_drive_shared_free. */
TsDriveShared *ts_client_drive_share_finish(GAsyncResult *result);

/* How far a transfer is: done of total bytes, total 0 when unknown. Called on
 * the main loop, a few times a second at most, and never after the transfer's
 * own callback. */
typedef void (*TsClientProgress)(guint64 done, guint64 total, gpointer data);

/* What a send or a save came to. */
typedef struct {
    ts_localapi_response response; /* tailscaled's last answer, or why it couldn't be asked */
    char *local_error; /* why the file couldn't be read, or written, here, for people; else NULL */
    char *name;        /* a send's: the name it went as */
    char *path;        /* a save's: where the file is, once written */
    gboolean unanswered; /* a send's: cancelled once all of it went, so the device may keep it */
    gboolean other_account; /* a save's: not fetched, as tailscaled was on another account than
                             * the file's, or its account couldn't be read; not for a file
                             * listed without an account, which isn't fetched either */
} TsTransfer;

void ts_transfer_free(TsTransfer *transfer);

/*
 * Sends the file to the peer stable_id through Taildrop, from this device,
 * whose stable ID is self_id, under a name the peer takes
 * (ts_taildrop_send_name; to_windows when it runs Windows); a folder goes as
 * NAME.tar, an archive of its files, folders and links ("_.tar" for the root
 * folder). It goes only while tailscaled is on profile_id, the account it was
 * queued on, read just before: local_error says why not, and with profile_id
 * NULL it doesn't go. Nor does it to a stable_id that isn't one path segment
 * (ts_taildrop_name_ok). Finish with ts_client_transfer_finish.
 */
void ts_client_send_file_async(const ts_localapi_addr *addr, const char *stable_id,
                               const char *self_id, gboolean to_windows, const char *profile_id,
                               GFile *file, gpointer source, GCancellable *cancellable,
                               TsClientProgress progress, gpointer progress_data,
                               GAsyncReadyCallback callback, gpointer user_data);

/*
 * Saves the file tailscaled received as name into the folder dir: as name,
 * or "STEM (2).EXT" and on when that's taken, never over another file, but on
 * a file system with neither hard links nor a rename that refuses to replace
 * one, where a file made under that name between the check and the rename is
 * replaced; one there that holds just the same is taken as this one, path then
 * naming it.
 * It's fetched only from, and deleted only on, profile_id, the account it was
 * listed on, as tailscaled keeps each account's files apart, under the same
 * names: local_error says so if tailscaled switched, and with profile_id NULL
 * it isn't fetched. A name that isn't one path segment (ts_taildrop_name_ok)
 * isn't either. Once the file and its name are on the disk, tailscaled
 * deletes its copy. With
 * path set, tailscaled keeps its copy if the folder couldn't be written to the
 * disk (local_error says why) or it couldn't delete it (response says why).
 * Finish with ts_client_transfer_finish.
 */
void ts_client_save_file_async(const ts_localapi_addr *addr, const char *name,
                               const char *profile_id, GFile *dir, gpointer source,
                               GCancellable *cancellable, TsClientProgress progress,
                               gpointer progress_data, GAsyncReadyCallback callback,
                               gpointer user_data);

/* Deletes the file tailscaled received as name, unasked to save it, only on
 * profile_id, as a save deletes: not with profile_id NULL, nor a name that
 * isn't one path segment. Finish with ts_client_transfer_finish, NULL if it was
 * cancelled. */
void ts_client_delete_file_async(const ts_localapi_addr *addr, const char *name,
                                 const char *profile_id, gpointer source,
                                 GCancellable *cancellable, GAsyncReadyCallback callback,
                                 gpointer user_data);

/* NULL if the transfer was cancelled before it went: a send the device took,
 * or a save placed in its folder, is told as it went, though a cancel came
 * after, and a send cancelled once all of it went, while the device's answer
 * was awaited, as `unanswered`. Free with ts_transfer_free. */
TsTransfer *ts_client_transfer_finish(GAsyncResult *result);

/* A network check's report and the regions it measured, or why there's none. */
typedef struct {
    char *error; /* for people, else NULL */
    ts_derp_map map;
    ts_netcheck_report report;
    gint64 when; /* real time, in microseconds, when it ended */
} TsNetcheck;

void ts_netcheck_free(TsNetcheck *check);

/*
 * Reads tailscaled's DERP map and checks the network against it, as
 * tailscale's netcheck does: a few seconds. options, copied, say where the
 * router's probes go for tests, else NULL.
 */
void ts_client_netcheck_async(const ts_localapi_addr *addr, const ts_netcheck_options *options,
                              gpointer source, GCancellable *cancellable,
                              GAsyncReadyCallback callback, gpointer user_data);

/* NULL if the check was cancelled. Free with ts_netcheck_free. */
TsNetcheck *ts_client_netcheck_finish(GAsyncResult *result);

/* What one ping came to. */
typedef struct {
    gboolean timed_out;    /* no answer came in time */
    char *error;           /* else why tailscaled couldn't be asked, or its answer read, for people */
    ts_ping_result result; /* else tailscaled's answer: a reply, or why there's none */
    char *region_name;     /* a reply through DERP: its region's name in tailscaled's DERP map, or NULL */
} TsPinged;

void ts_pinged_free(TsPinged *pinged);

/*
 * Pings ip, a device's Tailscale address, once, with the request `tailscale
 * ping` sends, waiting up to timeout_ms for the answer, as tailscaled waits
 * for the device's as long as the request lasts. A reply through DERP has
 * its region named from tailscaled's DERP map. Finish with
 * ts_client_ping_finish.
 */
void ts_client_ping_async(const ts_localapi_addr *addr, const char *ip, int timeout_ms,
                          gpointer source, GCancellable *cancellable,
                          GAsyncReadyCallback callback, gpointer user_data);

/* NULL if the ping was cancelled. Free with ts_pinged_free. */
TsPinged *ts_client_ping_finish(GAsyncResult *result);

/*
 * The application ID of a Tailspin that talks to tailscaled at addr: base_id
 * for the default socket, else base_id, ".Socket_" and a checksum of the
 * address, so that each tailscaled has a Tailspin of its own. Free with g_free.
 */
char *ts_client_app_id(const char *base_id, const ts_localapi_addr *addr);

/* Tailspin's application ID, the base ts_client_app_id makes one for each tailscaled from, which
 * its icon and the tray's are named by. */
#define TS_APP_ID "io.github.horststaley.Tailspin"

#endif
