#include "ui/connection-check.h"

#include "ui/ping-run.h"

/* The network check awaited, which outlives its check once dropped. */
typedef struct {
    TsConnectionCheck *check; /* NULL once dropped */
    GCancellable *cancellable;
} Pending;

struct _TsConnectionCheck {
    ts_localapi_addr addr;
    ts_netcheck_options options;
    TsConnectionChanged changed;
    gpointer data;
    TsConnectionState state;
    TsPingRun *run;
    Pending *pending;    /* the network check awaited, or NULL */
    TsNetcheck *network; /* its result, once it ended */
    char *error;
};

static void on_network_checked(GObject *source, GAsyncResult *result, gpointer data)
{
    Pending *p = data;
    TsNetcheck *network = ts_client_netcheck_finish(result);
    TsConnectionCheck *check = p->check;

    (void)source;
    g_object_unref(p->cancellable);
    g_free(p);
    if (check == NULL || network == NULL) { /* dropped, which alone cancels it */
        ts_netcheck_free(network);
        return;
    }
    check->pending = NULL;
    check->network = network;
    check->state = TS_CONNECTION_DONE;
    check->changed(check, check->data);
}

static void on_pinged(TsPingRun *run, gpointer data)
{
    TsConnectionCheck *check = data;

    switch (ts_ping_run_get_state(run)) {
    case TS_PING_RUNNING:
        break;
    case TS_PING_FAILED:
        check->error = g_strdup(ts_ping_run_get_error(run));
        check->state = TS_CONNECTION_FAILED;
        break;
    case TS_PING_DONE:
        if (ts_connection_check_relayed(check)) {
            Pending *p = g_new0(Pending, 1);

            p->check = check;
            p->cancellable = g_cancellable_new();
            check->pending = p;
            check->state = TS_CONNECTION_CHECKING_NETWORK;
            ts_client_netcheck_async(&check->addr, &check->options, NULL, p->cancellable,
                                     on_network_checked, p);
        } else {
            check->state = TS_CONNECTION_DONE;
        }
        break;
    case TS_PING_STOPPED: /* never told: only ts_connection_check_stop stops it */
    default:
        return;
    }
    check->changed(check, check->data);
}

TsConnectionCheck *ts_connection_check_start(const ts_localapi_addr *addr,
                                             const ts_netcheck_options *options, const char *ip,
                                             TsConnectionChanged changed, gpointer data)
{
    TsConnectionCheck *check = g_new0(TsConnectionCheck, 1);

    check->addr = *addr;
    if (options != NULL)
        check->options = *options;
    check->changed = changed;
    check->data = data;
    check->state = TS_CONNECTION_PINGING;
    check->run = ts_ping_run_start_until_direct(addr, ip, TS_CONNECTION_PINGS, on_pinged, check);
    return check;
}

/* Drops the network check awaited. */
static void drop_pending(TsConnectionCheck *check)
{
    if (check->pending != NULL) {
        check->pending->check = NULL;
        g_cancellable_cancel(check->pending->cancellable);
        check->pending = NULL;
    }
}

void ts_connection_check_stop(TsConnectionCheck *check)
{
    if (!ts_connection_check_running(check))
        return;
    ts_ping_run_stop(check->run);
    drop_pending(check);
    check->state = TS_CONNECTION_STOPPED;
}

void ts_connection_check_free(TsConnectionCheck *check)
{
    if (check == NULL)
        return;
    drop_pending(check);
    ts_ping_run_free(check->run);
    ts_netcheck_free(check->network);
    g_free(check->error);
    g_free(check);
}

TsConnectionState ts_connection_check_get_state(const TsConnectionCheck *check)
{
    return check->state;
}

gboolean ts_connection_check_running(const TsConnectionCheck *check)
{
    return check->state == TS_CONNECTION_PINGING || check->state == TS_CONNECTION_CHECKING_NETWORK;
}

const char *ts_connection_check_get_ip(const TsConnectionCheck *check)
{
    return ts_ping_run_get_ip(check->run);
}

guint ts_connection_check_get_pinged(const TsConnectionCheck *check)
{
    return ts_ping_run_get_pings(check->run)->len;
}

const TsPinged *ts_connection_check_get_reply(const TsConnectionCheck *check)
{
    const GPtrArray *pings = ts_ping_run_get_pings(check->run);
    const TsPinged *last = NULL;

    for (guint i = 0; i < pings->len; i++) {
        const TsPinged *p = pings->pdata[i];

        if (p->timed_out)
            continue;
        if (p->result.via == TS_PING_VIA_DIRECT)
            return p;
        last = p;
    }
    return last;
}

gboolean ts_connection_check_pings_ended(const TsConnectionCheck *check)
{
    return ts_ping_run_get_state(check->run) == TS_PING_DONE;
}

gboolean ts_connection_check_relayed(const TsConnectionCheck *check)
{
    const TsPinged *reply = ts_connection_check_get_reply(check);

    return reply != NULL &&
           (reply->result.via == TS_PING_VIA_DERP || reply->result.via == TS_PING_VIA_PEER_RELAY);
}

const TsNetcheck *ts_connection_check_get_network(const TsConnectionCheck *check)
{
    return check->network;
}

/* Whether any reply came over UDP, through a peer relay or directly: then UDP gets out, whatever
 * STUN found, though the reply that tells the way came otherwise. */
static gboolean replied_over_udp(const TsConnectionCheck *check)
{
    const GPtrArray *pings = ts_ping_run_get_pings(check->run);

    for (guint i = 0; i < pings->len; i++) {
        const TsPinged *p = pings->pdata[i];

        if (!p->timed_out &&
            (p->result.via == TS_PING_VIA_PEER_RELAY || p->result.via == TS_PING_VIA_DIRECT))
            return TRUE;
    }
    return FALSE;
}

ts_relay_cause ts_connection_check_get_cause(const TsConnectionCheck *check)
{
    if (check->network == NULL || check->network->error != NULL)
        return TS_RELAY_UNKNOWN;
    return ts_relay_cause_of(&check->network->report, replied_over_udp(check));
}

const char *ts_connection_check_get_error(const TsConnectionCheck *check)
{
    return check->error;
}
