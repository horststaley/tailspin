#define _GNU_SOURCE /* renameat2 */

#include "ui/client.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "core/ipnbus.h"
#include "core/tar.h"
#include "ui/flatpak.h"

#ifdef TS_SAVE_FALLBACK
/*
 * The tests build the client again as on a file system without O_TMPFILE or
 * hard links, as some USB disks have, to run its saves' other paths; and, with
 * TS_SAVE_FALLBACK 2, as on one that can't refuse a rename's replacing a file
 * either.
 */
#undef O_TMPFILE
static int no_link(const char *from, const char *to)
{
    (void)from;
    (void)to;
    errno = EPERM;
    return -1;
}
#define link no_link
#if TS_SAVE_FALLBACK > 1
static int no_renameat2(int from_dir, const char *from, int to_dir, const char *to, unsigned flags)
{
    (void)from_dir;
    (void)from;
    (void)to_dir;
    (void)to;
    (void)flags;
    errno = EINVAL;
    return -1;
}
#define renameat2 no_renameat2
#endif
#endif

/* Files of 2 GiB and more, which a 32-bit system's off_t can't hold without it. */
G_STATIC_ASSERT(sizeof(off_t) == 8);

/* A transfer gives up when nothing moves for this long; a send waits for the
 * device's answer as long as it takes, as the device may take minutes to
 * compare a large file with one it has, till its cancel button stops it. */
#define TRANSFER_IDLE_MS 60000

typedef struct {
    ts_localapi_addr addr;
    char *method;
    char *path;
    char *body;
    int timeout_ms;
    char *edit; /* a prefs edit to send instead if tailscaled answers 404, or NULL */
    unsigned reads; /* a fetch's: what it reads besides the status (TS_READ_*) */
} Request;

/* Built on the worker thread; the message is written on the main thread,
 * since describing a failure isn't thread-safe. */
typedef struct {
    TsSnapshot *snapshot;
    ts_localapi_addr addr;
    ts_localapi_response failure;
    gboolean malformed;
} Fetched;

static void request_free(gpointer data)
{
    Request *request = data;

    g_free(request->method);
    g_free(request->path);
    g_free(request->body);
    free(request->edit);
    g_free(request);
}

static void fetched_free(gpointer data)
{
    Fetched *fetched = data;

    if (fetched->snapshot != NULL)
        ts_snapshot_free(fetched->snapshot);
    ts_localapi_response_free(&fetched->failure);
    g_free(fetched);
}

void ts_snapshot_free(TsSnapshot *snapshot)
{
    unsigned owned = ~snapshot->lent;

    g_free(snapshot->error);
    ts_status_clear(&snapshot->status);
    if ((owned & TS_READ_PREFS) != 0)
        ts_prefs_clear(&snapshot->prefs);
    if ((owned & TS_READ_PROFILES) != 0) {
        ts_profile_clear(&snapshot->profile);
        ts_profiles_free(snapshot->profiles, snapshot->n_profiles);
    }
    if ((owned & TS_READ_FILES) != 0)
        ts_waiting_files_free(snapshot->files, snapshot->n_files);
    if ((owned & TS_READ_SERVICES) != 0)
        ts_services_clear(&snapshot->services);
    if ((owned & TS_READ_SHARES) != 0)
        ts_shares_clear(&snapshot->shares);
    if ((owned & TS_READ_SUGGESTION) != 0)
        ts_suggestion_clear(&snapshot->suggestion);
    if ((owned & TS_READ_DRIVE) != 0)
        ts_drive_shares_clear(&snapshot->drive);
    g_free(snapshot);
}

/* Whether tailscaled can recommend an exit node in this state: in every one but those that need a
 * login or an admin's approval. */
static gboolean suggests_in(ts_backend_state state)
{
    return state != TS_BACKEND_NEEDS_LOGIN && state != TS_BACKEND_NEEDS_MACHINE_AUTH;
}

void ts_snapshot_keep_unread(TsSnapshot *snapshot, TsSnapshot *before)
{
    unsigned unread = TS_READ_ALL & ~snapshot->reads & ~before->lent;

    if (!snapshot->ok || !before->ok)
        return;
    if (!suggests_in(snapshot->status.backend_state))
        unread &= ~(unsigned)TS_READ_SUGGESTION;
    if ((unread & TS_READ_PREFS) != 0)
        snapshot->prefs = before->prefs;
    if ((unread & TS_READ_PROFILES) != 0) {
        snapshot->have_profiles = before->have_profiles;
        snapshot->profiles_refused = before->profiles_refused;
        snapshot->profile = before->profile;
        snapshot->profiles = before->profiles;
        snapshot->n_profiles = before->n_profiles;
    }
    if ((unread & TS_READ_FILES) != 0) {
        snapshot->have_files = before->have_files;
        snapshot->files_refused = before->files_refused;
        snapshot->files = before->files;
        snapshot->n_files = before->n_files;
    }
    if ((unread & TS_READ_SERVICES) != 0) {
        snapshot->have_services = before->have_services;
        snapshot->services = before->services;
    }
    if ((unread & TS_READ_SHARES) != 0) {
        snapshot->have_shares = before->have_shares;
        snapshot->serve_missing = before->serve_missing;
        snapshot->serve_refused = before->serve_refused;
        snapshot->shares = before->shares;
    }
    if ((unread & TS_READ_POLICY) != 0)
        snapshot->daemon_policy = before->daemon_policy;
    if ((unread & TS_READ_SUGGESTION) != 0)
        snapshot->suggestion = before->suggestion;
    if ((unread & TS_READ_DRIVE) != 0) {
        snapshot->have_drive = before->have_drive;
        snapshot->drive_missing = before->drive_missing;
        snapshot->drive_refused = before->drive_refused;
        snapshot->drive = before->drive;
    }
    before->lent |= unread;
}

void ts_client_response_free(ts_localapi_response *resp)
{
    ts_localapi_response_free(resp);
    g_free(resp);
}

static void response_free(gpointer data)
{
    ts_client_response_free(data);
}

/* GETs path into *resp; false, keeping the response, unless tailscaled answered 2xx. */
static gboolean get(const ts_localapi_addr *addr, const char *path, ts_localapi_response *resp)
{
    ts_localapi_request(addr, "GET", path, NULL, 0, TS_LOCALAPI_TIMEOUT_MS,
                        TS_LOCALAPI_MAX_RESPONSE, resp);
    return ts_localapi_succeeded(resp);
}

/* Reads the current profile and the saved ones; tailscaled answers anyone but
 * root and its operator with 403, and the snapshot then has none. */
static void fetch_profiles(const ts_localapi_addr *addr, TsSnapshot *snapshot)
{
    ts_localapi_response resp;
    gboolean ok;

    ok = get(addr, "/localapi/v0/profiles/current", &resp) &&
         ts_profile_parse(resp.body, resp.body_len, &snapshot->profile);
    snapshot->profiles_refused = resp.error == TS_LOCALAPI_OK && resp.status == 403;
    ts_localapi_response_free(&resp);
    if (!ok)
        return;
    ok = get(addr, "/localapi/v0/profiles/", &resp) &&
         ts_profiles_parse(resp.body, resp.body_len, &snapshot->profiles, &snapshot->n_profiles);
    ts_localapi_response_free(&resp);
    if (!ok) {
        ts_profile_clear(&snapshot->profile);
        return;
    }
    snapshot->have_profiles = TRUE;
}

/* Reads the files waiting for this device's user; tailscaled answers anyone but
 * root and its operator with 403. */
static void fetch_files(const ts_localapi_addr *addr, TsSnapshot *snapshot)
{
    ts_localapi_response resp;

    snapshot->have_files =
        get(addr, TS_TAILDROP_FILES_PATH, &resp) &&
        ts_taildrop_parse_waiting(resp.body, resp.body_len, &snapshot->files, &snapshot->n_files);
    snapshot->files_refused = resp.error == TS_LOCALAPI_OK && resp.status == 403;
    ts_localapi_response_free(&resp);
}

/* Reads the services this device can reach; tailscaled before 1.98 answers 404, and one without a
 * network map 503, which leave the snapshot without any, as does an answer that can't be read. */
static void fetch_services(const ts_localapi_addr *addr, TsSnapshot *snapshot)
{
    ts_localapi_response resp;

    snapshot->have_services = get(addr, TS_SERVICES_PATH, &resp) &&
                              ts_services_parse(resp.body, resp.body_len, &snapshot->services);
    ts_localapi_response_free(&resp);
}

/* Reads what this device shares; tailscaled before 1.34 answers 404, as does one built without
 * Serve, and before 1.36 403 to all but root and its operator, which leave the snapshot without
 * any, as does an answer that can't be read. */
static void fetch_shares(const ts_localapi_addr *addr, TsSnapshot *snapshot)
{
    ts_localapi_response resp;

    snapshot->have_shares = get(addr, TS_SERVE_CONFIG_PATH, &resp) &&
                            ts_shares_parse(resp.body, resp.body_len, &snapshot->shares);
    snapshot->serve_missing = resp.error == TS_LOCALAPI_OK && resp.status == 404;
    snapshot->serve_refused = resp.error == TS_LOCALAPI_OK && resp.status == 403;
    ts_localapi_response_free(&resp);
}

/* Reads the folders this device shares through Taildrive; tailscaled before 1.64 answers 404, as
 * does one built without Taildrive, and 403 while the tailnet's policy doesn't let this device
 * share, which leave the snapshot without any, as does an answer that can't be read. */
static void fetch_drive(const ts_localapi_addr *addr, TsSnapshot *snapshot)
{
    ts_localapi_response resp;

    snapshot->have_drive = get(addr, TS_DRIVE_SHARES_PATH, &resp) &&
                           ts_drive_shares_parse(resp.body, resp.body_len, &snapshot->drive);
    snapshot->drive_missing = resp.error == TS_LOCALAPI_OK && resp.status == 404;
    snapshot->drive_refused = resp.error == TS_LOCALAPI_OK && resp.status == 403;
    ts_localapi_response_free(&resp);
}

/* Reads what tailscaled's system policy sets; one without the request, or an answer that can't be
 * read, leaves the snapshot with nothing set. */
static void fetch_daemon_policy(const ts_localapi_addr *addr, TsSnapshot *snapshot)
{
    ts_localapi_response resp;

    if (get(addr, TS_DAEMON_POLICY_PATH, &resp))
        ts_daemon_policy_parse(resp.body, resp.body_len, &snapshot->daemon_policy);
    ts_localapi_response_free(&resp);
}

/*
 * Asks which exit node tailscaled recommends, in every state the actions
 * change the exit node in (all but those that need a login or an admin's
 * approval: see in_tailnet in actions.c), as tailscaled keeps its network map
 * while disconnected and while connecting again. tailscaled before 1.66
 * answers 404, and one that can't recommend one yet 500, as without a network
 * map, which leave the snapshot without one, as does an answer that can't be
 * read.
 */
static void fetch_suggestion(const ts_localapi_addr *addr, TsSnapshot *snapshot)
{
    ts_localapi_response resp;

    snapshot->asked_suggestion = TRUE;
    if (!suggests_in(snapshot->status.backend_state))
        return;
    if (get(addr, TS_SUGGEST_PATH, &resp))
        ts_suggestion_parse(resp.body, resp.body_len, &snapshot->suggestion);
    ts_localapi_response_free(&resp);
}

gint64 ts_client_boot_time(void)
{
    struct timespec now;

    if (clock_gettime(CLOCK_BOOTTIME, &now) == 0)
        return (gint64)now.tv_sec * G_USEC_PER_SEC + now.tv_nsec / 1000;
    return g_get_monotonic_time();
}

/* Reads the status, then the prefs unless they're to be kept: whether both are there. */
static gboolean fetch_base(const Request *request, Fetched *fetched)
{
    TsSnapshot *snapshot = fetched->snapshot;
    ts_localapi_response resp;

    if (!get(&request->addr, "/localapi/v0/status", &resp)) {
        fetched->failure = resp;
        return FALSE;
    }
    /* The counters' time, which the rest of the fetch, slower some times than others, would
     * blur. */
    snapshot->read_at = ts_client_boot_time();
    fetched->malformed = !ts_status_parse(resp.body, resp.body_len, &snapshot->status);
    ts_localapi_response_free(&resp);
    if (fetched->malformed || (request->reads & TS_READ_PREFS) == 0)
        return !fetched->malformed;
    if (!get(&request->addr, "/localapi/v0/prefs", &resp)) {
        fetched->failure = resp;
        return FALSE;
    }
    fetched->malformed = !ts_prefs_parse(resp.body, resp.body_len, &snapshot->prefs);
    ts_localapi_response_free(&resp);
    return !fetched->malformed;
}

static void fetch_thread(GTask *task, gpointer source, gpointer task_data, GCancellable *cancellable)
{
    Request *request = task_data;
    Fetched *fetched = g_new0(Fetched, 1);
    TsSnapshot *snapshot = g_new0(TsSnapshot, 1);
    unsigned reads = request->reads;

    (void)source;
    (void)cancellable;
    fetched->addr = request->addr;
    fetched->snapshot = snapshot;
    snapshot->reads = reads;
    snapshot->ok = fetch_base(request, fetched);
    if (snapshot->ok) {
        if ((reads & TS_READ_PROFILES) != 0)
            fetch_profiles(&request->addr, snapshot);
        if ((reads & TS_READ_FILES) != 0)
            fetch_files(&request->addr, snapshot);
        if ((reads & TS_READ_SERVICES) != 0)
            fetch_services(&request->addr, snapshot);
        if ((reads & TS_READ_SHARES) != 0)
            fetch_shares(&request->addr, snapshot);
        if ((reads & TS_READ_POLICY) != 0)
            fetch_daemon_policy(&request->addr, snapshot);
        if ((reads & TS_READ_SUGGESTION) != 0)
            fetch_suggestion(&request->addr, snapshot);
        if ((reads & TS_READ_DRIVE) != 0)
            fetch_drive(&request->addr, snapshot);
    }
    g_task_return_pointer(task, fetched, fetched_free);
}

/*
 * A request's source object and callback, held apart from its GTask. A GTask
 * run in a thread may be finalized on its worker, which drops the last
 * reference to it after the callback has run; a source the GTask held, a
 * window among them, would then be disposed of there. The source is held here
 * instead, and let go of on the caller's main context, once the callback has
 * returned.
 */
typedef struct {
    GObject *source;
    GAsyncReadyCallback callback;
    gpointer data;
} Reply;

static void on_reply(GObject *none, GAsyncResult *result, gpointer data)
{
    Reply *reply = data;

    (void)none;
    if (reply->callback != NULL)
        reply->callback(reply->source, result, reply->data);
    g_clear_object(&reply->source);
    g_free(reply);
}

/* A GTask as g_task_new's, but with no source object: callback gets source, held till it
 * returns. Should the main context stop before then, the source is kept for good. */
static GTask *new_task(gpointer source, GCancellable *cancellable, GAsyncReadyCallback callback,
                       gpointer user_data)
{
    Reply *reply = g_new(Reply, 1);

    reply->source = source != NULL ? g_object_ref(source) : NULL;
    reply->callback = callback;
    reply->data = user_data;
    return g_task_new(NULL, cancellable, on_reply, reply);
}

static Request *request_new(const ts_localapi_addr *addr, const char *method, const char *path,
                            const char *body)
{
    Request *request = g_new0(Request, 1);

    request->addr = *addr;
    request->method = g_strdup(method);
    request->path = g_strdup(path);
    request->body = g_strdup(body);
    return request;
}

void ts_client_fetch_some_async(const ts_localapi_addr *addr, unsigned reads, gpointer source,
                                GCancellable *cancellable, GAsyncReadyCallback callback,
                                gpointer user_data)
{
    GTask *task = new_task(source, cancellable, callback, user_data);
    Request *request = request_new(addr, NULL, NULL, NULL);

    request->reads = reads & TS_READ_ALL;
    g_task_set_task_data(task, request, request_free);
    g_task_run_in_thread(task, fetch_thread);
    g_object_unref(task);
}

void ts_client_fetch_async(const ts_localapi_addr *addr, gpointer source, GCancellable *cancellable,
                           GAsyncReadyCallback callback, gpointer user_data)
{
    ts_client_fetch_some_async(addr, TS_READ_ALL, source, cancellable, callback, user_data);
}

TsSnapshot *ts_client_fetch_finish(GAsyncResult *result)
{
    Fetched *fetched = g_task_propagate_pointer(G_TASK(result), NULL);
    TsSnapshot *snapshot;

    if (fetched == NULL)
        return NULL;
    snapshot = fetched->snapshot;
    fetched->snapshot = NULL;
    if (!snapshot->ok) {
        char message[512];
        if (fetched->malformed)
            g_strlcpy(message, _("tailscaled's answer couldn't be read, or memory ran out."),
                      sizeof message);
        else
            ts_localapi_describe_failure(&fetched->addr, &fetched->failure, message, sizeof message);
        snapshot->error = g_strdup(message);
        ts_status_clear(&snapshot->status);
        ts_prefs_clear(&snapshot->prefs);
    }
    fetched_free(fetched);
    return snapshot;
}

static void send_thread(GTask *task, gpointer source, gpointer task_data, GCancellable *cancellable)
{
    Request *request = task_data;
    ts_localapi_response *resp = g_new0(ts_localapi_response, 1);

    (void)source;
    (void)cancellable;
    ts_localapi_request(&request->addr, request->method, request->path, request->body,
                        request->body != NULL ? strlen(request->body) : 0, request->timeout_ms,
                        TS_LOCALAPI_MAX_RESPONSE, resp);
    if (request->edit != NULL && resp->error == TS_LOCALAPI_OK && resp->status == 404) {
        ts_localapi_response_free(resp);
        ts_localapi_request(&request->addr, "PATCH", "/localapi/v0/prefs", request->edit,
                            strlen(request->edit), request->timeout_ms, TS_LOCALAPI_MAX_RESPONSE,
                            resp);
    }
    g_task_return_pointer(task, resp, response_free);
}

/* Sends request on a worker thread, which then owns it. */
static void run_send(Request *request, int timeout_ms, gpointer source, GCancellable *cancellable,
                     GAsyncReadyCallback callback, gpointer user_data)
{
    GTask *task = new_task(source, cancellable, callback, user_data);

    request->timeout_ms = timeout_ms;
    g_task_set_task_data(task, request, request_free);
    g_task_run_in_thread(task, send_thread);
    g_object_unref(task);
}

void ts_client_send_async(const ts_localapi_addr *addr, const char *method, const char *path,
                          const char *body, int timeout_ms, gpointer source,
                          GCancellable *cancellable, GAsyncReadyCallback callback,
                          gpointer user_data)
{
    run_send(request_new(addr, method, path, body), timeout_ms, source, cancellable, callback,
             user_data);
}

void ts_client_stop_exit_node_async(const ts_localapi_addr *addr, int timeout_ms, gpointer source,
                                    GCancellable *cancellable, GAsyncReadyCallback callback,
                                    gpointer user_data)
{
    Request *request = request_new(addr, "POST", ts_prefs_use_exit_node_path(false), NULL);

    request->edit = ts_prefs_edit_exit_node(NULL); /* NULL if memory ran out: no edit, then */
    run_send(request, timeout_ms, source, cancellable, callback, user_data);
}

ts_localapi_response *ts_client_send_finish(GAsyncResult *result)
{
    return g_task_propagate_pointer(G_TASK(result), NULL);
}

/* ---- The folders this device shares through Taildrive ---- */

typedef struct {
    ts_localapi_addr addr;
    char *path;
    char *folder;
} DriveShareRequest;

static void drive_share_request_free(gpointer data)
{
    DriveShareRequest *request = data;

    g_free(request->path);
    g_free(request->folder);
    g_free(request);
}

void ts_drive_shared_free(TsDriveShared *shared)
{
    ts_localapi_response_free(&shared->response);
    free(shared->name);
    g_free(shared);
}

static void drive_shared_free(gpointer data)
{
    ts_drive_shared_free(data);
}

static void drive_share_thread(GTask *task, gpointer source, gpointer task_data,
                               GCancellable *cancellable)
{
    DriveShareRequest *request = task_data;
    TsDriveShared *shared = g_new0(TsDriveShared, 1);
    ts_drive_shares shares;
    char *body = NULL;

    (void)source;
    (void)cancellable;
    /* The name is chosen against the shares tailscaled has now, not those the window last read,
     * as another app may have shared a folder since: tailscaled would replace that one. */
    if (get(&request->addr, TS_DRIVE_SHARES_PATH, &shared->response)) {
        shared->malformed =
            !ts_drive_shares_parse(shared->response.body, shared->response.body_len, &shares);
        if (!shared->malformed) {
            shared->name = ts_drive_name_for_folder(request->folder, &shares);
            body = shared->name != NULL ? ts_drive_share_body(shared->name, request->path) : NULL;
            ts_drive_shares_clear(&shares);
            shared->nomem = body == NULL;
        }
    }
    if (body != NULL) {
        ts_localapi_response_free(&shared->response);
        ts_localapi_request(&request->addr, "PUT", TS_DRIVE_SHARES_PATH, body, strlen(body),
                            TS_LOCALAPI_TIMEOUT_MS, TS_LOCALAPI_MAX_RESPONSE, &shared->response);
        free(body);
    }
    g_task_return_pointer(task, shared, drive_shared_free);
}

void ts_client_drive_share_async(const ts_localapi_addr *addr, const char *path,
                                 const char *folder, gpointer source, GCancellable *cancellable,
                                 GAsyncReadyCallback callback, gpointer user_data)
{
    GTask *task = new_task(source, cancellable, callback, user_data);
    DriveShareRequest *request = g_new0(DriveShareRequest, 1);

    request->addr = *addr;
    request->path = g_strdup(path);
    request->folder = g_strdup(folder);
    g_task_set_task_data(task, request, drive_share_request_free);
    g_task_run_in_thread(task, drive_share_thread);
    g_object_unref(task);
}

TsDriveShared *ts_client_drive_share_finish(GAsyncResult *result)
{
    return g_task_propagate_pointer(G_TASK(result), NULL);
}

/* ---- What this device shares ---- */

/* How many times a change to what this device shares reads the configuration, as another client
 * may change it between the read and the change. */
#define SHARE_ATTEMPTS 3

/* A change to what this device shares: sharing a port, or stopping share. */
typedef struct {
    ts_localapi_addr addr;
    char *host;
    guint16 port;
    guint16 local_port;
    gboolean funnel;
    ts_share *share; /* the share to stop, owned; NULL sharing a port */
} ShareRequest;

ts_share *ts_client_share_copy(const ts_share *share)
{
    ts_share *copy = g_new(ts_share, 1);

    *copy = *share;
    copy->host = g_strdup(share->host);
    copy->mount = g_strdup(share->mount);
    copy->target = g_strdup(share->target);
    return copy;
}

void ts_client_share_free(gpointer data)
{
    ts_share *share = data;

    if (share == NULL)
        return;
    g_free(share->host);
    g_free(share->mount);
    g_free(share->target);
    g_free(share);
}

static void share_request_free(gpointer data)
{
    ShareRequest *request = data;

    g_free(request->host);
    ts_client_share_free(request->share);
    g_free(request);
}

void ts_share_change_free(TsShareChange *change)
{
    ts_localapi_response_free(&change->response);
    g_free(change);
}

static void share_change_free(gpointer data)
{
    ts_share_change_free(data);
}

static void share_thread(GTask *task, gpointer source, gpointer task_data,
                         GCancellable *cancellable)
{
    ShareRequest *request = task_data;
    TsShareChange *change = g_new0(TsShareChange, 1);

    (void)source;
    change->edit = TS_SERVE_EDITED;
    for (int attempt = 0; attempt < SHARE_ATTEMPTS && !g_cancellable_is_cancelled(cancellable);
         attempt++) {
        ts_localapi_response read;
        char *config = NULL;

        ts_localapi_response_free(&change->response);
        if (!get(&request->addr, TS_SERVE_CONFIG_PATH, &read)) {
            change->response = read;
            break;
        }
        change->edit = request->share != NULL
                           ? ts_serve_stop_share(read.body, read.body_len, request->share, &config)
                           : ts_serve_share_port(read.body, read.body_len, request->host,
                                                 request->port, request->local_port,
                                                 request->funnel, &config);
        if (change->edit == TS_SERVE_EDITED)
            ts_localapi_request_if_match(&request->addr, "POST", TS_SERVE_CONFIG_PATH, read.etag,
                                         config, strlen(config), TS_LOCALAPI_TIMEOUT_MS,
                                         TS_LOCALAPI_MAX_RESPONSE, &change->response);
        free(config);
        ts_localapi_response_free(&read);
        /* Another client changed it since the read: the change goes again, on the change made. */
        if (change->edit != TS_SERVE_EDITED || change->response.error != TS_LOCALAPI_OK ||
            change->response.status != 412)
            break;
    }
    g_task_return_pointer(task, change, share_change_free);
}

static void run_share(ShareRequest *request, gpointer source, GCancellable *cancellable,
                      GAsyncReadyCallback callback, gpointer user_data)
{
    GTask *task = new_task(source, cancellable, callback, user_data);

    g_task_set_task_data(task, request, share_request_free);
    g_task_run_in_thread(task, share_thread);
    g_object_unref(task);
}

void ts_client_share_port_async(const ts_localapi_addr *addr, const char *host, guint16 port,
                                guint16 local_port, gboolean funnel, gpointer source,
                                GCancellable *cancellable, GAsyncReadyCallback callback,
                                gpointer user_data)
{
    ShareRequest *request = g_new0(ShareRequest, 1);

    request->addr = *addr;
    request->host = g_strdup(host);
    request->port = port;
    request->local_port = local_port;
    request->funnel = funnel;
    run_share(request, source, cancellable, callback, user_data);
}

void ts_client_stop_share_async(const ts_localapi_addr *addr, const ts_share *share,
                                gpointer source, GCancellable *cancellable,
                                GAsyncReadyCallback callback, gpointer user_data)
{
    ShareRequest *request = g_new0(ShareRequest, 1);

    request->addr = *addr;
    request->share = ts_client_share_copy(share);
    run_share(request, source, cancellable, callback, user_data);
}

TsShareChange *ts_client_share_finish(GAsyncResult *result)
{
    return g_task_propagate_pointer(G_TASK(result), NULL);
}

/* ---- Taildrop transfers ---- */

/* Hands a worker's progress to the main loop: shared by the worker and the reports on their way. */
typedef struct {
    GMainContext *context;
    TsClientProgress callback;
    gpointer data;
    GMutex lock;
    guint64 done, total;
    gboolean posted;   /* a report is on its way */
    gboolean reported; /* the core reported how far it is: an empty body's head went, or bytes */
    gboolean finished; /* the transfer is over: no more reports */
    gint64 last;       /* when the last report was posted */
} Progress;

static void progress_clear(gpointer data)
{
    Progress *p = data;

    g_main_context_unref(p->context);
    g_mutex_clear(&p->lock);
}

static void progress_release(gpointer data)
{
    g_atomic_rc_box_release_full(data, progress_clear);
}

static gboolean report_progress(gpointer data)
{
    Progress *p = data;
    guint64 done, total;
    gboolean finished;

    g_mutex_lock(&p->lock);
    done = p->done;
    total = p->total;
    finished = p->finished;
    p->posted = FALSE;
    g_mutex_unlock(&p->lock);
    if (!finished && p->callback != NULL)
        p->callback(done, total, p->data);
    return G_SOURCE_REMOVE;
}

/* The core's progress callback, on the worker. */
static void on_progress(uint64_t done, uint64_t total, void *data)
{
    Progress *p = data;
    gint64 now = g_get_monotonic_time();
    gboolean post = FALSE;

    g_mutex_lock(&p->lock);
    p->done = done;
    p->total = total;
    p->reported = TRUE;
    if (!p->posted && !p->finished && (now - p->last >= 100000 || done == p->total)) {
        p->posted = TRUE;
        p->last = now;
        post = TRUE;
    }
    g_mutex_unlock(&p->lock);
    if (post) {
        GSource *idle = g_idle_source_new();

        g_source_set_priority(idle, G_PRIORITY_DEFAULT);
        g_source_set_callback(idle, report_progress, g_atomic_rc_box_acquire(p), progress_release);
        g_source_attach(idle, p->context);
        g_source_unref(idle);
    }
}

/* Whether the last report was of all of it. */
static gboolean progress_whole(Progress *p)
{
    gboolean whole;

    g_mutex_lock(&p->lock);
    whole = p->reported && p->done >= p->total;
    g_mutex_unlock(&p->lock);
    return whole;
}

/* Reports stop once the worker is done, before its callback runs. */
static void progress_finish(Progress *p)
{
    g_mutex_lock(&p->lock);
    p->finished = TRUE;
    g_mutex_unlock(&p->lock);
}

typedef struct {
    ts_localapi_addr addr;
    char *stable_id; /* a send's peer */
    char *self_id;   /* a send's sender, this device */
    gboolean to_windows; /* whether a send's peer runs Windows */
    char *name;      /* a save's file, as tailscaled names it */
    char *profile_id; /* the account a save's or a delete's file was listed on, or a send's peer
                       * picked on, or NULL */
    GFile *file;     /* what a send sends, or the folder a save saves into */
    Progress *progress;
} Job;

static void job_free(gpointer data)
{
    Job *job = data;

    g_free(job->stable_id);
    g_free(job->self_id);
    g_free(job->name);
    g_free(job->profile_id);
    g_clear_object(&job->file);
    if (job->progress != NULL)
        progress_release(job->progress);
    g_free(job);
}

/* Sends a request without a body that cancel_fd stops, waiting up to timeout_ms for the answer. */
static void request_cancellable(const ts_localapi_addr *addr, const char *method, const char *path,
                                int cancel_fd, int timeout_ms, size_t max_response,
                                ts_localapi_response *resp)
{
    ts_localapi_stream stream = {
        .read = NULL,
        .response_fd = -1,
        .cancel_fd = cancel_fd,
        .idle_timeout_ms = timeout_ms,
        .answer_timeout_ms = timeout_ms,
    };

    ts_localapi_request_stream(addr, method, path, &stream, max_response, resp);
}

/*
 * Whether a save, a delete or a send on the account profile_id can go on:
 * tailscaled is on that account, read just now. After a switch, tailscaled
 * keeps the other account's waiting files apart, under the same names. If not,
 * local_error says why, and response is tailscaled's answer when it gave one
 * but the account, as the 403 it gives anyone but root and its operator.
 * Without profile_id, or with "", the new profile's, the account it was asked
 * on wasn't known: it doesn't go on either, and nothing is read. A request
 * names no account, so a switch after this read goes unseen. cancel_fd, unless
 * -1, stops the read, which then doesn't let it go on either.
 */
static gboolean on_account(const ts_localapi_addr *addr, const char *profile_id, int cancel_fd,
                           TsTransfer *result)
{
    ts_localapi_response resp;
    ts_profile current = {0};
    const char *error = _("Tailscale's account couldn't be read, or memory ran out.");

    if (profile_id == NULL || profile_id[0] == '\0') {
        result->local_error = g_strdup(_("Tailscale's account couldn't be read."));
        return FALSE;
    }
    request_cancellable(addr, "GET", "/localapi/v0/profiles/current", cancel_fd, TS_LOCALAPI_TIMEOUT_MS,
                        TS_LOCALAPI_MAX_RESPONSE, &resp);
    if (!ts_localapi_succeeded(&resp) && resp.error == TS_LOCALAPI_OK) {
        error = resp.status == 403 ? _("Only root and Tailscale's operator can send and receive files.")
                                   : _("Tailscale's account couldn't be read.");
        ts_localapi_response_free(&result->response);
        result->response = resp;
        result->local_error = g_strdup(error);
        return FALSE;
    }
    if (ts_localapi_succeeded(&resp) && ts_profile_parse(resp.body, resp.body_len, &current)) {
        error = strcmp(current.id, profile_id) == 0 ? NULL : _("Tailscale is on another account now.");
        ts_profile_clear(&current);
    }
    ts_localapi_response_free(&resp);
    if (error != NULL)
        result->local_error = g_strdup(error);
    return error == NULL;
}

void ts_transfer_free(TsTransfer *transfer)
{
    if (transfer == NULL)
        return;
    ts_localapi_response_free(&transfer->response);
    g_free(transfer->local_error);
    g_free(transfer->name);
    g_free(transfer->path);
    g_free(transfer);
}

static void transfer_free(gpointer data)
{
    ts_transfer_free(data);
}

static void start_job(Job *job, const ts_localapi_addr *addr, GFile *file, gpointer source,
                      GCancellable *cancellable, TsClientProgress progress, gpointer progress_data,
                      GAsyncReadyCallback callback, gpointer user_data, GTaskThreadFunc thread)
{
    GTask *task = new_task(source, cancellable, callback, user_data);

    /* The worker tells whether it was cancelled: a send the device took, or a
     * save placed in its folder, went, though a cancel came after. */
    g_task_set_check_cancellable(task, FALSE);
    job->addr = *addr;
    job->file = g_object_ref(file);
    job->progress = g_atomic_rc_box_new0(Progress);
    g_mutex_init(&job->progress->lock);
    job->progress->context = g_main_context_ref_thread_default();
    job->progress->callback = progress;
    job->progress->data = progress_data;
    g_task_set_task_data(task, job, job_free);
    g_task_run_in_thread(task, thread);
    g_object_unref(task);
}

/* Returns what a transfer came to, or that it was cancelled. */
static void return_transfer(GTask *task, TsTransfer *result, gboolean cancelled)
{
    if (cancelled) {
        ts_transfer_free(result);
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled");
    } else {
        g_task_return_pointer(task, result, transfer_free);
    }
}

/* A GIO stream to send, and the transfer's cancellable, which its reads heed. */
typedef struct {
    GInputStream *in;
    GCancellable *cancellable;
} StreamReader;

/* A ts_localapi_read_fn for a StreamReader. */
static ssize_t read_stream(void *data, char *buf, size_t n)
{
    StreamReader *r = data;
    GError *error = NULL;
    gssize got = g_input_stream_read(r->in, buf, n, r->cancellable, &error);

    if (got < 0) {
        g_error_free(error);
        errno = EIO;
        return -1;
    }
    return got;
}

static void send_file_thread(GTask *task, gpointer source, gpointer task_data,
                             GCancellable *cancellable)
{
    Job *job = task_data;
    TsTransfer *result = g_new0(TsTransfer, 1);
    int cancel_fd = cancellable != NULL ? g_cancellable_get_fd(cancellable) : -1;
    char *base = g_file_get_basename(job->file), *path = g_file_get_path(job->file);
    char *local_name = NULL, *sent_name;
    ts_localapi_stream s = {
        .response_fd = -1,
        .cancel_fd = cancel_fd,
        .idle_timeout_ms = TRANSFER_IDLE_MS,
        .answer_timeout_ms = 0,
        .progress = on_progress,
        .progress_data = job->progress,
    };
    GFileInputStream *in = NULL;
    StreamReader reader = {NULL, cancellable};
    ts_tar *tar = NULL;
    struct stat st;
    int fd = -1;

    (void)source;
    if (base == NULL)
        base = g_strdup("file");
    if (path != NULL) {
        /* Opened without waiting, as a named pipe waits for something to write
         * to it: only a file or a folder is sent. */
        fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0 && errno == ENXIO) { /* a socket */
            result->local_error = g_strdup(_("Only files and folders can be sent."));
        } else if (fd < 0 || fstat(fd, &st) != 0) {
            result->local_error = g_strdup_printf(_("The file couldn't be read: %s."), g_strerror(errno));
        } else if (S_ISDIR(st.st_mode)) {
            char *where = NULL;
            int err = 0;

            /* The root folder's basename is "/": its archive's entries go under "_" instead, as
             * ts_taildrop_send_name makes "/.tar" "_.tar". */
            const char *folder = ts_taildrop_name_ok(base) ? base : "_";

            local_name = g_strconcat(base, ".tar", NULL);
            if ((tar = ts_tar_open(path, folder, cancel_fd, &err, &where)) == NULL) {
                char *shown = where != NULL ? ts_flatpak_display_name(where) : NULL;
                result->local_error =
                    shown != NULL ? g_strdup_printf(_("%s couldn't be read: %s."), shown, g_strerror(err))
                                  : g_strdup_printf(_("The folder couldn't be read: %s."), g_strerror(err));
                g_free(shown);
                free(where);
            } else {
                s.read = ts_tar_read;
                s.read_data = tar;
                s.body_len = ts_tar_size(tar);
            }
        } else if (!S_ISREG(st.st_mode)) {
            result->local_error = g_strdup(_("Only files and folders can be sent."));
        } else {
            (void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK);
            s.read = ts_localapi_read_fd;
            s.read_data = &fd;
            s.body_len = (uint64_t)st.st_size;
        }
    } else {
        /* Elsewhere, through GVfs: a file whose size is known. */
        GError *error = NULL;
        GFileInfo *info = g_file_query_info(
            job->file, G_FILE_ATTRIBUTE_STANDARD_TYPE "," G_FILE_ATTRIBUTE_STANDARD_SIZE,
            G_FILE_QUERY_INFO_NONE, cancellable, &error);

        if (info != NULL && g_file_info_get_file_type(info) == G_FILE_TYPE_REGULAR &&
            g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_SIZE))
            in = g_file_read(job->file, cancellable, &error);
        if (in != NULL) {
            reader.in = G_INPUT_STREAM(in);
            s.read = read_stream;
            s.read_data = &reader;
            s.body_len = (uint64_t)g_file_info_get_size(info);
        } else if (error != NULL) {
            result->local_error = g_strdup_printf(_("The file couldn't be read: %s."), error->message);
        } else if (g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY) {
            result->local_error = g_strdup(_("Only a folder on this computer's disks can be sent."));
        } else {
            result->local_error = g_strdup(_("Only files of a known size, and folders, can be sent."));
        }
        g_clear_error(&error);
        g_clear_object(&info);
    }
    if (local_name == NULL)
        local_name = g_strdup(base);
    sent_name = ts_taildrop_send_name(local_name, job->self_id, job->to_windows);
    result->name = g_strdup(sent_name);
    /* Sent only to the device picked, on the account it was picked on. */
    if (s.read != NULL && !ts_taildrop_name_ok(job->stable_id)) {
        result->local_error = g_strdup_printf(_("tailscaled gave the device the ID \"%s\"."), job->stable_id);
        s.read = NULL;
    }
    if (s.read != NULL && !on_account(&job->addr, job->profile_id, cancel_fd, result))
        s.read = NULL;
    if (s.read != NULL && sent_name != NULL) {
        char *put = ts_taildrop_put_path(job->stable_id, sent_name);

        if (put != NULL)
            ts_localapi_request_stream(&job->addr, "PUT", put, &s, TS_LOCALAPI_MAX_RESPONSE,
                                       &result->response);
        else
            result->response.error = TS_LOCALAPI_ERR_NOMEM;
        free(put);
    } else if (s.read != NULL) {
        result->response.error = TS_LOCALAPI_ERR_NOMEM;
    }
    if (result->response.error == TS_LOCALAPI_ERR_READ && tar != NULL &&
        ts_tar_failed(tar) != NULL) {
        /* A file in the folder, named, as the listing names one. */
        char *shown = ts_flatpak_display_name(ts_tar_failed(tar));

        if (result->response.sys_errno != 0)
            result->local_error = g_strdup_printf(_("%s couldn't be read: %s."), shown,
                                                  g_strerror(result->response.sys_errno));
        else
            result->local_error = g_strdup_printf(_("%s changed while it was being sent."), shown);
        g_free(shown);
    }
    free(sent_name);
    ts_tar_free(tar);
    if (in != NULL)
        g_input_stream_close(G_INPUT_STREAM(in), cancellable, NULL);
    g_clear_object(&in);
    if (fd >= 0)
        close(fd);
    g_free(local_name);
    g_free(path);
    g_free(base);
    if (cancel_fd >= 0)
        g_cancellable_release_fd(cancellable);
    progress_finish(job->progress);
    /* Sent once the device took it, though a cancel came after; cancelled once
     * all of it went, while the device's answer was awaited, which the device
     * may still take. */
    if (!ts_localapi_succeeded(&result->response) && g_cancellable_is_cancelled(cancellable)) {
        result->unanswered = progress_whole(job->progress);
        return_transfer(task, result, !result->unanswered);
        return;
    }
    return_transfer(task, result, FALSE);
}

void ts_client_send_file_async(const ts_localapi_addr *addr, const char *stable_id,
                               const char *self_id, gboolean to_windows, const char *profile_id,
                               GFile *file, gpointer source, GCancellable *cancellable,
                               TsClientProgress progress, gpointer progress_data,
                               GAsyncReadyCallback callback, gpointer user_data)
{
    Job *job = g_new0(Job, 1);

    job->stable_id = g_strdup(stable_id);
    job->self_id = g_strdup(self_id != NULL ? self_id : "");
    job->to_windows = to_windows;
    job->profile_id = g_strdup(profile_id);
    start_job(job, addr, file, source, cancellable, progress, progress_data, callback, user_data,
              send_file_thread);
}

/*
 * Renames from to to, failing with EEXIST if to is there. A file system that
 * can't refuse to replace a file gets a check that to is free first, which
 * a file made in between would get past.
 */
static int rename_new(const char *from, const char *to)
{
#ifdef RENAME_NOREPLACE
    if (renameat2(AT_FDCWD, from, AT_FDCWD, to, RENAME_NOREPLACE) == 0)
        return 0;
    if (errno != EINVAL && errno != ENOSYS)
        return -1;
#endif
    if (g_file_test(to, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK)) {
        errno = EEXIST;
        return -1;
    }
    return rename(from, to);
}

/*
 * Opens the file a save writes into, in dir: one without a name (O_TMPFILE),
 * which goes with Tailspin should it end before the file is placed; or, where
 * the file system can't make one, a hidden one, its path in *tmp.
 */
static int open_temp(const char *dir, char **tmp)
{
    *tmp = NULL;
#ifdef O_TMPFILE
    {
        int fd = open(dir, O_TMPFILE | O_RDWR | O_CLOEXEC, 0644);
        if (fd >= 0)
            return fd;
    }
#endif
    *tmp = g_build_filename(dir, ".tailspin-XXXXXX", NULL);
    return g_mkstemp_full(*tmp, O_RDWR | O_CLOEXEC, 0644);
}

/* Links the file open as fd, at tmp unless it has no name, to path. */
static int link_temp(int fd, const char *tmp, const char *path)
{
    char proc[32];

    if (tmp != NULL)
        return link(tmp, path);
    snprintf(proc, sizeof proc, "/proc/self/fd/%d", fd);
    return linkat(AT_FDCWD, proc, AT_FDCWD, path, AT_SYMLINK_FOLLOW);
}

/*
 * Whether the regular file at path holds just what the file open as fd does,
 * or -1 with errno ECANCELED once cancellable is.
 */
static int same_contents(int fd, const char *path, GCancellable *cancellable)
{
    int other = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    struct stat ours, theirs;
    char *a, *b;
    off_t at = 0;
    int same;

    if (other < 0)
        return 0;
    if (fstat(fd, &ours) != 0 || fstat(other, &theirs) != 0 || !S_ISREG(theirs.st_mode) ||
        ours.st_size != theirs.st_size) {
        close(other);
        return 0;
    }
    a = g_malloc(65536);
    b = g_malloc(65536);
    same = 1;
    while (same == 1 && at < ours.st_size) {
        size_t want = (size_t)MIN((off_t)65536, ours.st_size - at);
        ssize_t got_a, got_b;

        if (g_cancellable_is_cancelled(cancellable)) {
            same = -1;
            break;
        }
        got_a = pread(fd, a, want, at);
        got_b = pread(other, b, want, at);
        if (got_a != (ssize_t)want || got_b != (ssize_t)want || memcmp(a, b, want) != 0)
            same = 0;
        at += (off_t)want;
    }
    g_free(a);
    g_free(b);
    close(other);
    if (same < 0)
        errno = ECANCELED;
    return same;
}

/*
 * Links the file a save wrote, open as fd, and at tmp unless it has no name,
 * into dir as name, or "STEM (N).EXT" for the first N from 2 that's free,
 * never over another file: the path it got, or NULL with errno set. A file
 * system without hard links gets a rename instead. A file there already that
 * holds just what this one does is this one, which then isn't placed again,
 * as when tailscaled kept its copy of a file saved before.
 */
static char *place(int fd, const char *tmp, const char *dir, const char *name,
                   GCancellable *cancellable)
{
    const char *dot = strrchr(name, '.');
    int stem = (int)(dot != NULL && dot != name ? (size_t)(dot - name) : strlen(name));

    for (int n = 1; n < 1000; n++) {
        char *candidate = n == 1 ? g_build_filename(dir, name, NULL)
                                 : g_strdup_printf("%s/%.*s (%d)%s", dir, stem, name, n, name + stem);
        int err = link_temp(fd, tmp, candidate) == 0 ? 0 : errno;

        if (tmp != NULL && (err == EPERM || err == EOPNOTSUPP || err == EMLINK || err == ENOSYS))
            err = rename_new(tmp, candidate) == 0 ? 0 : errno;
        if (err == EEXIST) {
            int same = same_contents(fd, candidate, cancellable);
            if (same != 0) {
                if (same > 0)
                    return candidate;
                err = errno;
            }
        }
        if (err == 0)
            return candidate;
        g_free(candidate);
        if (err != EEXIST) {
            errno = err;
            return NULL;
        }
    }
    errno = EEXIST;
    return NULL;
}

/* Puts the folder's entries on the disk: FALSE with errno set if that fails. A
 * file system that can't sync a folder (EINVAL) has nothing more to put there. */
static gboolean sync_folder(const char *dir)
{
    int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int err;
    gboolean ok;

    if (fd < 0)
        return FALSE;
    ok = fsync(fd) == 0 || errno == EINVAL;
    err = errno;
    close(fd);
    errno = err;
    return ok;
}

static void save_thread(GTask *task, gpointer source, gpointer task_data, GCancellable *cancellable)
{
    Job *job = task_data;
    TsTransfer *result = g_new0(TsTransfer, 1);
    int cancel_fd = cancellable != NULL ? g_cancellable_get_fd(cancellable) : -1;
    char *dir = g_file_get_path(job->file), *tmp = NULL, *path = NULL;
    /* The folder's name in messages, as text whatever its bytes, and in a Flatpak as the computer
     * has it, not as the document portal lends it. */
    char *shown = dir != NULL ? ts_flatpak_display_name(dir) : NULL;
    ts_localapi_stream s = {
        .cancel_fd = cancel_fd,
        .idle_timeout_ms = TRANSFER_IDLE_MS,
        .answer_timeout_ms = TRANSFER_IDLE_MS,
        .progress = on_progress,
        .progress_data = job->progress,
    };
    int fd;

    (void)source;
    if (dir == NULL) {
        result->local_error = g_strdup(_("Files can be saved only to this computer's disks."));
        goto done;
    }
    /* tailscaled keeps names to one path segment; this one gets no chance to leave dir. */
    if (!ts_taildrop_name_ok(job->name)) {
        result->local_error = g_strdup_printf(_("tailscaled named a file \"%s\"."), job->name);
        goto done;
    }
    /* Fetched only from, and deleted only on, the account it was listed on. */
    if (!on_account(&job->addr, job->profile_id, cancel_fd, result)) {
        result->other_account = job->profile_id != NULL && job->profile_id[0] != '\0';
        goto done;
    }
    path = ts_taildrop_file_path(job->name);
    fd = open_temp(dir, &tmp);
    if (fd < 0 || path == NULL) {
        result->local_error =
            g_strdup_printf(_("The file couldn't be written in %s: %s."), shown, g_strerror(errno));
        if (fd >= 0) {
            close(fd);
            if (tmp != NULL)
                g_unlink(tmp);
        }
        goto done;
    }
    s.response_fd = fd;
    ts_localapi_request_stream(&job->addr, "GET", path, &s, TS_LOCALAPI_MAX_RESPONSE,
                               &result->response);
    /* The file, then its name, on the disk before tailscaled deletes its copy,
     * so that a crash meanwhile loses neither. A cancel stops it till the file
     * is placed, after which it's saved. */
    if (ts_localapi_succeeded(&result->response) && !g_cancellable_is_cancelled(cancellable) &&
        fsync(fd) != 0)
        result->local_error =
            g_strdup_printf(_("The file couldn't be written in %s: %s."), shown, g_strerror(errno));
    if (result->local_error == NULL && ts_localapi_succeeded(&result->response) &&
        !g_cancellable_is_cancelled(cancellable)) {
        result->path = place(fd, tmp, dir, job->name, cancellable);
        if (result->path == NULL)
            result->local_error =
                g_strdup_printf(_("The file couldn't be saved in %s: %s."), shown, g_strerror(errno));
    }
    close(fd); /* what it wrote is synced, or not wanted */
    if (tmp != NULL)
        g_unlink(tmp);
    if (result->path != NULL && !sync_folder(dir))
        result->local_error =
            g_strdup_printf(_("The folder %s couldn't be written: %s."), shown, g_strerror(errno));
    /* Else its copy is kept. Placed, it's finished, though cancelled: the read isn't stopped. */
    if (result->path != NULL && result->local_error == NULL &&
        on_account(&job->addr, job->profile_id, -1, result)) {
        /* Saved: tailscaled keeps its copy till it's deleted. */
        ts_localapi_response_free(&result->response);
        ts_localapi_request(&job->addr, "DELETE", path, NULL, 0, TS_LOCALAPI_TIMEOUT_MS,
                            TS_LOCALAPI_MAX_RESPONSE, &result->response);
    }

done:
    free(path);
    g_free(tmp);
    g_free(shown);
    g_free(dir);
    if (cancel_fd >= 0)
        g_cancellable_release_fd(cancellable);
    progress_finish(job->progress);
    return_transfer(task, result, result->path == NULL && g_cancellable_is_cancelled(cancellable));
}

void ts_client_save_file_async(const ts_localapi_addr *addr, const char *name,
                               const char *profile_id, GFile *dir, gpointer source,
                               GCancellable *cancellable, TsClientProgress progress,
                               gpointer progress_data, GAsyncReadyCallback callback,
                               gpointer user_data)
{
    Job *job = g_new0(Job, 1);

    job->name = g_strdup(name);
    job->profile_id = g_strdup(profile_id);
    start_job(job, addr, dir, source, cancellable, progress, progress_data, callback, user_data,
              save_thread);
}

static void delete_thread(GTask *task, gpointer source, gpointer task_data,
                          GCancellable *cancellable)
{
    Job *job = task_data;
    TsTransfer *result = g_new0(TsTransfer, 1);
    char *path = ts_taildrop_file_path(job->name);

    (void)source;
    (void)cancellable;
    /* As a save: a name that can't leave tailscaled's folder of files. */
    if (!ts_taildrop_name_ok(job->name))
        result->local_error = g_strdup_printf(_("tailscaled named a file \"%s\"."), job->name);
    else if (path == NULL)
        result->response.error = TS_LOCALAPI_ERR_NOMEM;
    else if (on_account(&job->addr, job->profile_id, -1, result))
        ts_localapi_request(&job->addr, "DELETE", path, NULL, 0, TS_LOCALAPI_TIMEOUT_MS,
                            TS_LOCALAPI_MAX_RESPONSE, &result->response);
    free(path);
    g_task_return_pointer(task, result, transfer_free);
}

void ts_client_delete_file_async(const ts_localapi_addr *addr, const char *name,
                                 const char *profile_id, gpointer source,
                                 GCancellable *cancellable, GAsyncReadyCallback callback,
                                 gpointer user_data)
{
    GTask *task = new_task(source, cancellable, callback, user_data);
    Job *job = g_new0(Job, 1);

    job->addr = *addr;
    job->name = g_strdup(name);
    job->profile_id = g_strdup(profile_id);
    g_task_set_task_data(task, job, job_free);
    g_task_run_in_thread(task, delete_thread);
    g_object_unref(task);
}

TsTransfer *ts_client_transfer_finish(GAsyncResult *result)
{
    return g_task_propagate_pointer(G_TASK(result), NULL);
}

/* ---- The network check ---- */

/* How long the DERP servers named without an address may take to look up, all at once. */
#define LOOKUP_SECONDS 2

typedef struct {
    char **field; /* a server's IPv4 or IPv6, to fill in */
    guint *pending;
} Lookup;

static void on_looked_up(GObject *source, GAsyncResult *result, gpointer data)
{
    Lookup *lookup = data;
    GList *found = g_resolver_lookup_by_name_with_flags_finish(G_RESOLVER(source), result, NULL);
    char *text = found != NULL ? g_inet_address_to_string(found->data) : NULL;
    char *copy = strdup(text != NULL ? text : "none"); /* the map's strings are malloc'd */

    if (copy != NULL) {
        free(*lookup->field);
        *lookup->field = copy;
    }
    g_free(text);
    g_resolver_free_addresses(found);
    (*lookup->pending)--;
    g_free(lookup);
}

static void cancel_lookups(GCancellable *cancellable, gpointer lookups)
{
    (void)cancellable;
    g_cancellable_cancel(lookups);
}

static gboolean on_lookups_late(gpointer lookups)
{
    g_cancellable_cancel(lookups);
    return G_SOURCE_REMOVE;
}

/*
 * Fills in the addresses of the servers the map names without one, as the
 * check doesn't look names up: all at once, for LOOKUP_SECONDS at most, as
 * tailscale's lookups take part of its check's time; one not found is "none".
 */
static void look_up_servers(ts_derp_map *map, GCancellable *cancellable)
{
    GMainContext *context = g_main_context_new();
    GResolver *resolver = g_resolver_get_default();
    GCancellable *lookups = g_cancellable_new();
    GSource *late = g_timeout_source_new(LOOKUP_SECONDS * 1000);
    gulong forwarded = 0;
    guint pending = 0;

    g_main_context_push_thread_default(context);
    if (cancellable != NULL)
        forwarded = g_cancellable_connect(cancellable, G_CALLBACK(cancel_lookups), lookups, NULL);
    for (size_t r = 0; r < map->n_regions; r++) {
        /* a region not to be measured: its servers aren't probed */
        for (size_t i = 0; !map->regions[r].no_measure_no_home && i < map->regions[r].n_nodes; i++) {
            ts_derp_node *n = &map->regions[r].nodes[i];
            for (int v6 = 0; v6 <= 1 && n->host_name[0] != '\0'; v6++) {
                Lookup *lookup;
                if ((v6 ? n->ipv6 : n->ipv4)[0] != '\0')
                    continue;
                lookup = g_new0(Lookup, 1);
                lookup->field = v6 ? &n->ipv6 : &n->ipv4;
                lookup->pending = &pending;
                pending++;
                g_resolver_lookup_by_name_with_flags_async(
                    resolver, n->host_name,
                    v6 ? G_RESOLVER_NAME_LOOKUP_FLAGS_IPV6_ONLY : G_RESOLVER_NAME_LOOKUP_FLAGS_IPV4_ONLY,
                    lookups, on_looked_up, lookup);
            }
        }
    }
    g_source_set_callback(late, on_lookups_late, lookups, NULL);
    g_source_attach(late, context);
    while (pending > 0) /* cancelled lookups end at once */
        g_main_context_iteration(context, TRUE);
    g_source_destroy(late);
    g_source_unref(late);
    if (forwarded != 0)
        g_cancellable_disconnect(cancellable, forwarded);
    g_main_context_pop_thread_default(context);
    g_main_context_unref(context);
    g_object_unref(lookups);
    g_object_unref(resolver);
}

typedef struct {
    ts_localapi_addr addr;
    ts_netcheck_options options;
} NetcheckJob;

void ts_netcheck_free(TsNetcheck *check)
{
    if (check == NULL)
        return;
    g_free(check->error);
    ts_derp_map_clear(&check->map);
    ts_netcheck_report_clear(&check->report);
    g_free(check);
}

/* A check, or the DERP map's failed request, told on the main thread, as strerror isn't thread-safe. */
typedef struct {
    TsNetcheck *check;
    ts_localapi_addr addr;
    gboolean failed;
    ts_localapi_response failure;
} Netchecked;

static void netchecked_free(gpointer data)
{
    Netchecked *done = data;

    ts_netcheck_free(done->check);
    ts_localapi_response_free(&done->failure);
    g_free(done);
}

static void netcheck_thread(GTask *task, gpointer source, gpointer task_data,
                            GCancellable *cancellable)
{
    NetcheckJob *job = task_data;
    Netchecked *done = g_new0(Netchecked, 1);
    TsNetcheck *check = g_new0(TsNetcheck, 1);
    int cancel_fd = cancellable != NULL ? g_cancellable_get_fd(cancellable) : -1;
    ts_localapi_response resp;

    (void)source;
    done->check = check;
    done->addr = job->addr;
    if (!get(&job->addr, TS_DERP_MAP_PATH, &resp)) {
        done->failed = TRUE;
        done->failure = resp;
        memset(&resp, 0, sizeof resp);
    } else if (!ts_derp_map_parse(resp.body, resp.body_len, &check->map)) {
        check->error =
            g_strdup(_("Tailscale's list of DERP servers couldn't be read, or memory ran out."));
    } else {
        look_up_servers(&check->map, cancellable);
        switch (ts_netcheck_run(&check->map, &job->options, cancel_fd, &check->report)) {
        case TS_NETCHECK_OK:
        case TS_NETCHECK_CANCELLED: /* the task's own check tells it */
            break;
        case TS_NETCHECK_NO_REGIONS:
            check->error = g_strdup(_("Tailscale has no DERP servers to check yet."));
            break;
        case TS_NETCHECK_NOMEM:
        default:
            check->error = g_strdup(_("The network couldn't be checked: out of memory."));
            break;
        }
    }
    ts_localapi_response_free(&resp);
    if (cancel_fd >= 0)
        g_cancellable_release_fd(cancellable);
    check->when = g_get_real_time();
    g_task_return_pointer(task, done, netchecked_free);
}

void ts_client_netcheck_async(const ts_localapi_addr *addr, const ts_netcheck_options *options,
                              gpointer source, GCancellable *cancellable,
                              GAsyncReadyCallback callback, gpointer user_data)
{
    GTask *task = new_task(source, cancellable, callback, user_data);
    NetcheckJob *job = g_new0(NetcheckJob, 1);

    job->addr = *addr;
    if (options != NULL)
        job->options = *options;
    g_task_set_task_data(task, job, g_free);
    g_task_run_in_thread(task, netcheck_thread);
    g_object_unref(task);
}

TsNetcheck *ts_client_netcheck_finish(GAsyncResult *result)
{
    Netchecked *done = g_task_propagate_pointer(G_TASK(result), NULL);
    TsNetcheck *check;

    if (done == NULL)
        return NULL;
    check = g_steal_pointer(&done->check);
    if (done->failed) {
        char reason[512];
        ts_localapi_describe_failure(&done->addr, &done->failure, reason, sizeof reason);
        check->error = g_strdup_printf(_("Tailscale's DERP servers couldn't be read: %s"), reason);
    }
    netchecked_free(done);
    return check;
}

/* ---- Pings ---- */

/* A ping's answer is a few hundred bytes. */
#define PING_MAX_RESPONSE (64 * 1024)

typedef struct {
    ts_localapi_addr addr;
    char *ip;
    int timeout_ms;
} PingJob;

/* A ping, its failed request told on the main thread, as strerror isn't thread-safe. */
typedef struct {
    TsPinged *pinged;
    ts_localapi_addr addr;
    gboolean failed;
    ts_localapi_response failure;
} PingDone;

static void ping_job_free(gpointer data)
{
    PingJob *job = data;

    g_free(job->ip);
    g_free(job);
}

void ts_pinged_free(TsPinged *pinged)
{
    if (pinged == NULL)
        return;
    g_free(pinged->error);
    ts_ping_result_clear(&pinged->result);
    g_free(pinged->region_name);
    g_free(pinged);
}

static void ping_done_free(gpointer data)
{
    PingDone *done = data;

    ts_pinged_free(done->pinged);
    ts_localapi_response_free(&done->failure);
    g_free(done);
}

/* The name tailscaled's DERP map gives region id, or NULL. */
static char *region_name(const ts_localapi_addr *addr, int64_t id, int cancel_fd, int timeout_ms)
{
    ts_localapi_response resp;
    ts_derp_map map;
    char *name = NULL;

    request_cancellable(addr, "GET", TS_DERP_MAP_PATH, cancel_fd, timeout_ms,
                        TS_LOCALAPI_MAX_RESPONSE, &resp);
    if (ts_localapi_succeeded(&resp) && ts_derp_map_parse(resp.body, resp.body_len, &map)) {
        const ts_derp_region *r = ts_derp_map_find(&map, id);

        if (r != NULL && r->name[0] != '\0')
            name = g_strdup(r->name);
        ts_derp_map_clear(&map);
    }
    ts_localapi_response_free(&resp);
    return name;
}

static void ping_thread(GTask *task, gpointer source, gpointer task_data, GCancellable *cancellable)
{
    PingJob *job = task_data;
    PingDone *done = g_new0(PingDone, 1);
    TsPinged *pinged = g_new0(TsPinged, 1);
    int cancel_fd = cancellable != NULL ? g_cancellable_get_fd(cancellable) : -1;
    char *path = ts_ping_path(job->ip);
    ts_localapi_response resp;

    (void)source;
    done->pinged = pinged;
    done->addr = job->addr;
    memset(&resp, 0, sizeof resp);
    if (path == NULL)
        resp.error = TS_LOCALAPI_ERR_REQUEST;
    else
        request_cancellable(&job->addr, "POST", path, cancel_fd, job->timeout_ms,
                            PING_MAX_RESPONSE, &resp);
    if (resp.error == TS_LOCALAPI_ERR_TIMEOUT) {
        pinged->timed_out = TRUE;
    } else if (!ts_localapi_succeeded(&resp)) { /* a cancel too: the task's own check tells it */
        done->failed = TRUE;
        done->failure = resp;
        memset(&resp, 0, sizeof resp);
    } else if (!ts_ping_parse(resp.body, resp.body_len, &pinged->result)) {
        pinged->error = g_strdup(_("tailscaled's answer couldn't be read, or memory ran out."));
    } else if (pinged->result.via == TS_PING_VIA_DERP) {
        pinged->region_name =
            region_name(&job->addr, pinged->result.derp_region, cancel_fd, job->timeout_ms);
    }
    ts_localapi_response_free(&resp);
    free(path);
    if (cancel_fd >= 0)
        g_cancellable_release_fd(cancellable);
    g_task_return_pointer(task, done, ping_done_free);
}

void ts_client_ping_async(const ts_localapi_addr *addr, const char *ip, int timeout_ms,
                          gpointer source, GCancellable *cancellable,
                          GAsyncReadyCallback callback, gpointer user_data)
{
    GTask *task = new_task(source, cancellable, callback, user_data);
    PingJob *job = g_new0(PingJob, 1);

    job->addr = *addr;
    job->ip = g_strdup(ip);
    job->timeout_ms = timeout_ms;
    g_task_set_task_data(task, job, ping_job_free);
    g_task_run_in_thread(task, ping_thread);
    g_object_unref(task);
}

TsPinged *ts_client_ping_finish(GAsyncResult *result)
{
    PingDone *done = g_task_propagate_pointer(G_TASK(result), NULL);
    TsPinged *pinged;

    if (done == NULL)
        return NULL;
    pinged = g_steal_pointer(&done->pinged);
    if (done->failed) {
        char reason[512];

        ts_localapi_describe_failure(&done->addr, &done->failure, reason, sizeof reason);
        pinged->error = g_strdup(reason);
    }
    ping_done_free(done);
    return pinged;
}

char *ts_client_app_id(const char *base_id, const ts_localapi_addr *addr)
{
    char text[160]; /* a path fits, as sun_path does */
    char *sum, *id;

    if (addr->kind == TS_ADDR_UNIX && strcmp(addr->path, TS_LOCALAPI_DEFAULT_SOCKET) == 0)
        return g_strdup(base_id);
    ts_localapi_addr_format(addr, text, sizeof text);
    sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, text, -1);
    id = g_strconcat(base_id, ".Socket_", sum, NULL);
    g_free(sum);
    return id;
}
