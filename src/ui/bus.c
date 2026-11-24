#include "ui/bus.h"

#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <limits.h>
#include <poll.h>
#include <unistd.h>

/* The tests wait less between watches: this many times less. */
#ifndef TS_BUS_RETRY_SCALE
#define TS_BUS_RETRY_SCALE 1
#endif

/* A stream that lasted this long counted as working: after it, the wait is a second again. */
#define STEADY_US (60 * G_USEC_PER_SEC)

/* What the bus and its thread share; the thread may outlive the bus, till it notices. */
typedef struct {
    gint ref;
    ts_localapi_addr addr;
    GMainContext *context;
    gint stopping;  /* the bus was freed */
    int stop[2];    /* written to as it's freed: the watch, or the wait, ends */
    int retry[2];   /* written to by ts_bus_retry: the wait ends */
    /* The main loop's alone. */
    gboolean freed;
    gboolean up;
    TsBusChanged changed;
    TsBusNotified notified;
    gpointer data;
} Shared;

struct _TsBus {
    Shared *shared;
};

typedef enum {
    EVENT_UP,
    EVENT_DOWN,
    EVENT_NOTIFY,
} EventKind;

/* What the thread hands the main loop. */
typedef struct {
    Shared *shared;
    EventKind kind;
    ts_notify notify;              /* EVENT_NOTIFY's */
    ts_localapi_response failure;  /* EVENT_DOWN's: how the watch ended */
    char *error;                   /* EVENT_DOWN's: the stream's last error message, or NULL */
    gboolean too_old;              /* EVENT_DOWN's: tailscaled has no stream */
} Event;

/* A watch under way, on the thread. */
typedef struct {
    Shared *shared;
    gboolean up;  /* its first message came */
    char *error;  /* the last error message it had, or NULL */
} Watch;

static Shared *shared_ref(Shared *s)
{
    g_atomic_int_inc(&s->ref);
    return s;
}

static void shared_unref(Shared *s)
{
    if (!g_atomic_int_dec_and_test(&s->ref))
        return;
    for (int i = 0; i < 2; i++) {
        close(s->stop[i]);
        close(s->retry[i]);
    }
    g_main_context_unref(s->context);
    g_free(s);
}

static void event_free(gpointer data)
{
    Event *e = data;

    ts_notify_clear(&e->notify);
    ts_localapi_response_free(&e->failure);
    g_free(e->error);
    shared_unref(e->shared);
    g_free(e);
}

/* Why the stream went down, or couldn't come up, for people. */
static char *describe_down(const Event *e)
{
    char detail[512];

    if (e->too_old)
        return g_strdup("tailscaled is older than 1.34, which can't send changes as they happen.");
    if (e->failure.error == TS_LOCALAPI_OK && e->failure.status == 200) {
        if (e->error != NULL && e->error[0] != '\0')
            return g_strdup_printf("tailscaled stopped sending changes: %s", e->error);
        return g_strdup("tailscaled stopped sending changes.");
    }
    /* Not thread-safe, as it uses strerror: here, on the main loop. */
    ts_localapi_describe_failure(&e->shared->addr, &e->failure, detail, sizeof detail);
    return g_strdup(detail);
}

static gboolean deliver(gpointer data)
{
    Event *e = data;
    Shared *s = e->shared;

    if (s->freed)
        return G_SOURCE_REMOVE;
    switch (e->kind) {
    case EVENT_UP:
        s->up = TRUE;
        s->changed(TRUE, NULL, s->data);
        break;
    case EVENT_DOWN: {
        char *why = describe_down(e);

        s->up = FALSE;
        s->changed(FALSE, why, s->data);
        g_free(why);
        break;
    }
    case EVENT_NOTIFY:
    default:
        s->notified(&e->notify, s->data);
        break;
    }
    return G_SOURCE_REMOVE;
}

/* Hands an event to the main loop, which takes it: as a source of its own, as
 * g_main_context_invoke would call deliver on this thread while no thread owns the context. */
static void post(Shared *s, EventKind kind, Event *e)
{
    GSource *source = g_idle_source_new();

    if (e == NULL)
        e = g_new0(Event, 1);
    e->shared = shared_ref(s);
    e->kind = kind;
    g_source_set_priority(source, G_PRIORITY_DEFAULT);
    g_source_set_callback(source, deliver, e, event_free);
    g_source_attach(source, s->context);
    g_source_unref(source);
}

static gboolean stopping(Shared *s)
{
    return g_atomic_int_get(&s->stopping) != 0;
}

/* Each message, as it comes, on the thread. */
static bool on_message(const char *json, size_t len, void *data)
{
    Watch *w = data;
    Event *e = g_new0(Event, 1);

    if (!ts_notify_parse(json, len, &e->notify)) /* memory ran out: what it told isn't known */
        e->notify.tells = TS_NOTIFY_UNREAD;
    if (e->notify.error != NULL) {
        g_free(w->error);
        w->error = g_strdup(e->notify.error);
    }
    if (!w->up) {
        w->up = TRUE;
        post(w->shared, EVENT_UP, NULL);
    }
    post(w->shared, EVENT_NOTIFY, e);
    return !stopping(w->shared);
}

/* Empties a pipe whose read end isn't blocking. */
static void drain(int fd)
{
    char bytes[64];

    while (read(fd, bytes, sizeof bytes) > 0)
        ;
}

/* Waits ms milliseconds, or less once ts_bus_retry asks to watch again: FALSE once the bus is
 * freed. */
static gboolean wait_to_retry(Shared *s, int ms)
{
    gint64 deadline = g_get_monotonic_time() + (gint64)ms * 1000;

    while (!stopping(s)) {
        struct pollfd fds[2] = {{.fd = s->stop[0], .events = POLLIN, .revents = 0},
                                {.fd = s->retry[0], .events = POLLIN, .revents = 0}};
        gint64 left = (deadline - g_get_monotonic_time()) / 1000;
        int ready;

        if (left <= 0)
            return TRUE;
        ready = poll(fds, 2, left > INT_MAX ? INT_MAX : (int)left);
        if (ready < 0 && errno != EINTR)
            return TRUE;
        if (ready > 0 && (fds[1].revents & POLLIN) != 0) {
            drain(s->retry[0]);
            return !stopping(s);
        }
    }
    return FALSE;
}

static gpointer watch_thread(gpointer data)
{
    Shared *s = data;
    unsigned failures = 0;
    gboolean limited = TRUE; /* it asks for tailscaled's rate limit, till tailscaled refuses it */

    while (!stopping(s)) {
        Watch w = {s, FALSE, NULL};
        Event *e = g_new0(Event, 1);
        gint64 started = g_get_monotonic_time();
        int wait_ms;

        ts_localapi_watch(&s->addr, limited ? TS_IPNBUS_LIMITED_PATH : TS_IPNBUS_PATH,
                          TS_LOCALAPI_TIMEOUT_MS, s->stop[0], on_message, &w, &e->failure);
        /* Freed; or tailscaled 1.102 or newer, which refuses the rate limit: watched again at once
         * without it. */
        if (stopping(s) ||
            (limited && e->failure.error == TS_LOCALAPI_OK && e->failure.status == 400)) {
            limited = FALSE;
            ts_localapi_response_free(&e->failure);
            g_free(e);
            g_free(w.error);
            continue;
        }
        e->too_old = e->failure.error == TS_LOCALAPI_OK && e->failure.status == 404;
        e->error = w.error;
        if (w.up && g_get_monotonic_time() - started >= STEADY_US)
            failures = 0;
        if (failures < UINT_MAX)
            failures++;
        wait_ms = ts_ipnbus_backoff_ms(e->too_old ? UINT_MAX : failures) / TS_BUS_RETRY_SCALE;
        post(s, EVENT_DOWN, e);
        if (!wait_to_retry(s, wait_ms))
            break;
    }
    shared_unref(s);
    return NULL;
}

/* A pipe whose ends don't block, nor outlive an exec. */
static void open_pipe(int fds[2])
{
    GError *error = NULL;

    if (!g_unix_open_pipe(fds, FD_CLOEXEC, &error))
        g_error("Couldn't make a pipe: %s", error->message);
    g_unix_set_fd_nonblocking(fds[0], TRUE, NULL);
    g_unix_set_fd_nonblocking(fds[1], TRUE, NULL);
}

TsBus *ts_bus_new(const ts_localapi_addr *addr, TsBusChanged changed, TsBusNotified notified,
                  gpointer data)
{
    TsBus *bus = g_new0(TsBus, 1);
    Shared *s = g_new0(Shared, 1);

    s->ref = 1;
    s->addr = *addr;
    s->context = g_main_context_ref_thread_default();
    open_pipe(s->stop);
    open_pipe(s->retry);
    s->changed = changed;
    s->notified = notified;
    s->data = data;
    bus->shared = s;
    g_thread_unref(g_thread_new("tailspin-bus", watch_thread, shared_ref(s)));
    return bus;
}

/* Wakes the thread through one of its pipes. */
static void poke(int fd)
{
    char byte = 0;
    ssize_t written = write(fd, &byte, 1);

    (void)written; /* a pipe full of them wakes it all the same */
}

void ts_bus_retry(TsBus *bus)
{
    poke(bus->shared->retry[1]);
}

gboolean ts_bus_is_up(const TsBus *bus)
{
    return bus->shared->up;
}

void ts_bus_free(TsBus *bus)
{
    if (bus == NULL)
        return;
    bus->shared->freed = TRUE;
    g_atomic_int_set(&bus->shared->stopping, 1);
    poke(bus->shared->stop[1]);
    shared_unref(bus->shared);
    g_free(bus);
}
