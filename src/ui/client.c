#include "ui/client.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    ts_localapi_addr addr;
    char *method;
    char *path;
    char *body;
    int timeout_ms;
    char *edit; /* a prefs edit to send instead if tailscaled answers 404, or NULL */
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
    g_free(snapshot->error);
    ts_status_clear(&snapshot->status);
    ts_prefs_clear(&snapshot->prefs);
    ts_profile_clear(&snapshot->profile);
    ts_profiles_free(snapshot->profiles, snapshot->n_profiles);
    g_free(snapshot);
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

static void fetch_thread(GTask *task, gpointer source, gpointer task_data, GCancellable *cancellable)
{
    Request *request = task_data;
    Fetched *fetched = g_new0(Fetched, 1);
    TsSnapshot *snapshot = g_new0(TsSnapshot, 1);
    ts_localapi_response resp;

    (void)source;
    (void)cancellable;
    fetched->addr = request->addr;
    fetched->snapshot = snapshot;
    if (!get(&request->addr, "/localapi/v0/status", &resp)) {
        fetched->failure = resp;
    } else {
        fetched->malformed = !ts_status_parse(resp.body, resp.body_len, &snapshot->status);
        ts_localapi_response_free(&resp);
        if (!fetched->malformed) {
            if (!get(&request->addr, "/localapi/v0/prefs", &resp)) {
                fetched->failure = resp;
            } else {
                fetched->malformed = !ts_prefs_parse(resp.body, resp.body_len, &snapshot->prefs);
                ts_localapi_response_free(&resp);
                snapshot->ok = !fetched->malformed;
                if (snapshot->ok)
                    fetch_profiles(&request->addr, snapshot);
            }
        }
    }
    g_task_return_pointer(task, fetched, fetched_free);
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

void ts_client_fetch_async(const ts_localapi_addr *addr, gpointer source, GCancellable *cancellable,
                           GAsyncReadyCallback callback, gpointer user_data)
{
    GTask *task = g_task_new(source, cancellable, callback, user_data);

    g_task_set_task_data(task, request_new(addr, NULL, NULL, NULL), request_free);
    g_task_run_in_thread(task, fetch_thread);
    g_object_unref(task);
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
            g_strlcpy(message, "tailscaled's answer couldn't be read.", sizeof message);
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
    GTask *task = g_task_new(source, cancellable, callback, user_data);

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
