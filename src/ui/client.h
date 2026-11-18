/* LocalAPI requests run on a worker thread; results come back on the main loop. */
#ifndef TAILSPIN_CLIENT_H
#define TAILSPIN_CLIENT_H

#include <gio/gio.h>

#include "core/localapi.h"
#include "core/prefs.h"
#include "core/profiles.h"
#include "core/status.h"

/* tailscaled's status and prefs, or why they couldn't be read, and its accounts. */
typedef struct {
    gboolean ok;
    char *error; /* for people, when !ok */
    ts_status status;
    ts_prefs prefs;
    /* Whether tailscaled showed its profiles, which it shows only to root and
     * its operator: then the current one, and those it saved. */
    gboolean have_profiles;
    gboolean profiles_refused; /* it answered 403: not root, nor this account's operator */
    ts_profile profile;
    ts_profile *profiles;
    size_t n_profiles;
} TsSnapshot;

void ts_snapshot_free(TsSnapshot *snapshot);

/* Reads status and prefs, then the profiles, whose absence isn't a failure.
 * source is the GTask's source object. */
void ts_client_fetch_async(const ts_localapi_addr *addr, gpointer source, GCancellable *cancellable,
                           GAsyncReadyCallback callback, gpointer user_data);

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

/*
 * The application ID of a Tailspin that talks to tailscaled at addr: base_id
 * for the default socket, else base_id, ".Socket_" and a checksum of the
 * address, so that each tailscaled has a Tailspin of its own. Free with g_free.
 */
char *ts_client_app_id(const char *base_id, const ts_localapi_addr *addr);

#endif
