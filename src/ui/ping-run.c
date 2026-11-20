#include "ui/ping-run.h"

/* The ping awaiting its answer, which outlives its run once dropped. */
typedef struct {
    TsPingRun *run; /* NULL once dropped */
    GCancellable *cancellable;
} Pending;

struct _TsPingRun {
    ts_localapi_addr addr;
    char *ip;
    TsPingChanged changed;
    gpointer data;
    TsPingState state;
    GPtrArray *pings; /* TsPinged *s */
    char *error;
    guint sent;       /* pings sent, the one awaiting its answer too */
    Pending *pending; /* the ping awaiting its answer, or NULL */
    guint next;       /* the wait before the next ping, or 0 */
};

static void pinged_free(gpointer data)
{
    ts_pinged_free(data);
}

static void on_pinged(GObject *source, GAsyncResult *result, gpointer data);

static void send_ping(TsPingRun *run)
{
    Pending *p = g_new0(Pending, 1);

    p->run = run;
    p->cancellable = g_cancellable_new();
    run->pending = p;
    run->sent++;
    ts_client_ping_async(&run->addr, run->ip, TS_PING_TIMEOUT_MS, NULL, p->cancellable, on_pinged,
                         p);
}

static gboolean on_next(gpointer data)
{
    TsPingRun *run = data;

    run->next = 0;
    send_ping(run);
    return G_SOURCE_REMOVE;
}

static void on_pinged(GObject *source, GAsyncResult *result, gpointer data)
{
    Pending *p = data;
    TsPinged *pinged = ts_client_ping_finish(result);
    TsPingRun *run = p->run;

    (void)source;
    g_object_unref(p->cancellable);
    g_free(p);
    if (run != NULL)
        run->pending = NULL;
    if (run == NULL || pinged == NULL) { /* dropped, which alone cancels it */
        ts_pinged_free(pinged);
        return;
    }
    if (pinged->error != NULL || (!pinged->timed_out && pinged->result.err[0] != '\0')) {
        run->state = TS_PING_FAILED;
        run->error = pinged->error != NULL
                         ? g_strdup(pinged->error)
                         : g_strdup_printf("tailscaled couldn't ping the device: %s",
                                           pinged->result.err);
        ts_pinged_free(pinged);
    } else {
        gboolean timed_out = pinged->timed_out;

        g_ptr_array_add(run->pings, pinged);
        if (run->sent >= TS_PING_COUNT)
            run->state = TS_PING_DONE;
        else
            run->next = g_timeout_add(timed_out ? 0 : TS_PING_INTERVAL_MS, on_next, run);
    }
    run->changed(run, run->data); /* which may free the run */
}

TsPingRun *ts_ping_run_start(const ts_localapi_addr *addr, const char *ip, TsPingChanged changed,
                             gpointer data)
{
    TsPingRun *run = g_new0(TsPingRun, 1);

    run->addr = *addr;
    run->ip = g_strdup(ip);
    run->changed = changed;
    run->data = data;
    run->state = TS_PING_RUNNING;
    run->pings = g_ptr_array_new_with_free_func(pinged_free);
    send_ping(run);
    return run;
}

/* Drops the ping awaiting its answer, and the wait for the next. */
static void drop_pending(TsPingRun *run)
{
    if (run->pending != NULL) {
        run->pending->run = NULL;
        g_cancellable_cancel(run->pending->cancellable);
        run->pending = NULL;
    }
    g_clear_handle_id(&run->next, g_source_remove);
}

void ts_ping_run_stop(TsPingRun *run)
{
    if (run->state != TS_PING_RUNNING)
        return;
    drop_pending(run);
    run->state = TS_PING_STOPPED;
}

void ts_ping_run_free(TsPingRun *run)
{
    if (run == NULL)
        return;
    drop_pending(run);
    g_ptr_array_unref(run->pings);
    g_free(run->error);
    g_free(run->ip);
    g_free(run);
}

TsPingState ts_ping_run_get_state(const TsPingRun *run)
{
    return run->state;
}

const char *ts_ping_run_get_ip(const TsPingRun *run)
{
    return run->ip;
}

const GPtrArray *ts_ping_run_get_pings(const TsPingRun *run)
{
    return run->pings;
}

const char *ts_ping_run_get_error(const TsPingRun *run)
{
    return run->error;
}
