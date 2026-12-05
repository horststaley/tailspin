/* The devices watched, followed from read to read, and what their notifications say. */
#include <glib.h>
#include <stdlib.h>

#include "check.h"
#include "core/status.h"
#include "ui/watcher.h"

#define SECOND ((gint64)G_USEC_PER_SEC)
#define HOLD (60 * SECOND)
#define IDLE_HOLD (15 * 60 * SECOND)
#define ACCOUNT "1001 example-tailnet.ts.net"

static const char *fixtures;

/* The fixture's status, as the window reads it from the fake; exits if it can't be read. */
static void read_status(ts_status *s)
{
    char *path = g_build_filename(fixtures, "status.json", NULL), *json = NULL;
    gsize len;

    if (!g_file_get_contents(path, &json, &len, NULL) || !ts_status_parse(json, len, s)) {
        fprintf(stderr, "watcher: can't read %s\n", path);
        exit(1);
    }
    g_free(json);
    g_free(path);
}

/* The device with this stable ID, a peer or one of Mullvad's exit nodes; exits if it's missing. */
static ts_peer *device(ts_status *s, const char *id)
{
    for (size_t i = 0; i < s->n_peers; i++) {
        if (strcmp(s->peers[i].id, id) == 0)
            return &s->peers[i];
    }
    for (size_t i = 0; i < s->n_mullvad; i++) {
        if (strcmp(s->mullvad[i].id, id) == 0)
            return &s->mullvad[i];
    }
    fprintf(stderr, "watcher: no device %s in the fixture\n", id);
    exit(1);
}

static void set_text(char **field, const char *text)
{
    free(*field);
    *field = strdup(text);
}

/* Has traffic to the device go straight to address, through peer relay relay, or through its DERP
 * region; NULL for both, and online, idle. */
static void connect_device(ts_status *s, const char *id, const char *address, const char *relay)
{
    ts_peer *p = device(s, id);

    p->online = TRUE;
    p->active = address != NULL || relay != NULL || p->relay[0] != '\0';
    set_text(&p->cur_addr, address != NULL ? address : "");
    set_text(&p->peer_relay, relay != NULL ? relay : "");
}

/* Has the device come online with no traffic to it, as a sleeping laptop as it wakes a while. */
static void wake_device(ts_status *s, const char *id)
{
    ts_peer *p = device(s, id);

    p->online = TRUE;
    p->active = FALSE;
}

/* What the notices are, as "ID: summary / body" lines. */
static char *notices_text(GPtrArray *notices)
{
    GString *text = g_string_new(NULL);

    for (guint i = 0; i < notices->len; i++) {
        const TsWatchNotice *n = g_ptr_array_index(notices, i);

        g_string_append_printf(text, "%s: %s / %s\n", n->id, n->summary, n->body);
    }
    g_ptr_array_unref(notices);
    return g_string_free(text, FALSE);
}

/* Reads the devices watched at now, in seconds, and checks the notices are want. */
#define CHECK_READ(watcher, account, status, watched, now, want)                                   \
    do {                                                                                           \
        char *got_ = notices_text(                                                                 \
            ts_watcher_read(watcher, account, status, watched, (now) * SECOND, HOLD, IDLE_HOLD));  \
        CHECK_STR(got_, want);                                                                     \
        g_free(got_);                                                                              \
    } while (0)

#define IDS(...) ((const char *const[]){__VA_ARGS__, NULL})

static void test_watched(void)
{
    const char *const *watched = IDS("nLaptop2CNTRL", "nExit3CNTRL", "nRouter5CNTRL",
                                     "nBackup4CNTRL", "nMullvad10CNTRL", "nGone9CNTRL");
    TsWatcher *w = ts_watcher_new();
    ts_status s;

    read_status(&s);
    /* The first read takes each as it is, and the read a minute on each way that lasted: Laptop
     * direct, exit-amsterdam relayed by DERP, home-router through a peer relay, backup-exit and one
     * of Mullvad's offline; one the status doesn't list is passed over. */
    CHECK_READ(w, ACCOUNT, &s, watched, 0, "");
    /* The ways first known, awaited since the first read. */
    CHECK(ts_watcher_due(w, HOLD, IDLE_HOLD) == HOLD);
    CHECK_READ(w, ACCOUNT, &s, watched, 100, "");
    CHECK(ts_watcher_due(w, HOLD, IDLE_HOLD) == G_MAXINT64);

    /* Laptop offline, backup-exit online and reached straight, exit-amsterdam straight too, and
     * home-router through DERP: each told a minute on, in watched's order; backup-exit's way is the
     * first known, so only its coming online is told. One of Mullvad's exit nodes, which can't be
     * watched, comes online, and isn't. */
    device(&s, "nLaptop2CNTRL")->online = FALSE;
    connect_device(&s, "nBackup4CNTRL", "192.0.2.4:41641", NULL);
    connect_device(&s, "nExit3CNTRL", "203.0.113.30:41641", NULL);
    connect_device(&s, "nRouter5CNTRL", NULL, NULL);
    device(&s, "nMullvad10CNTRL")->online = TRUE;
    CHECK_READ(w, ACCOUNT, &s, watched, 200, "");
    /* The soonest of them: all since 200. */
    CHECK(ts_watcher_due(w, HOLD, IDLE_HOLD) == 200 * SECOND + HOLD);
    CHECK_READ(w, ACCOUNT, &s, watched, 259, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 260,
               "nLaptop2CNTRL: laptop Is Offline / laptop, a device you watch, went offline.\n"
               "nExit3CNTRL: Direct Connection to exit-amsterdam / Traffic to exit-amsterdam, a "
               "device you watch, goes straight to it now.\n"
               "nRouter5CNTRL: Relayed Connection to home-router / Traffic to home-router, a device "
               "you watch, is relayed through DERP fra now.\n"
               "nBackup4CNTRL: backup-exit Is Online / backup-exit, a device you watch, came "
               "online.\n");
    CHECK_READ(w, ACCOUNT, &s, watched, 400, "");

    /* home-router through a peer relay again, but for less than a minute: nothing. */
    connect_device(&s, "nRouter5CNTRL", NULL, "203.0.113.9:7777:vni:3");
    CHECK_READ(w, ACCOUNT, &s, watched, 500, "");
    connect_device(&s, "nRouter5CNTRL", NULL, NULL);
    CHECK_READ(w, ACCOUNT, &s, watched, 530, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 600, "");

    /* Laptop back online, through a peer relay, after it went offline reached straight: both told
     * together. */
    connect_device(&s, "nLaptop2CNTRL", NULL, "203.0.113.9:7777:vni:3");
    CHECK_READ(w, ACCOUNT, &s, watched, 700, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 760,
               "nLaptop2CNTRL: laptop Is Online / laptop, a device you watch, came online. Traffic "
               "to it goes through a peer relay.\n");

    /* A read that doesn't show them, as while this device is disconnected: the change awaited
     * starts again with the next read that does. */
    device(&s, "nExit3CNTRL")->online = FALSE;
    CHECK_READ(w, ACCOUNT, &s, watched, 800, "");
    ts_watcher_pause(w);
    CHECK_READ(w, ACCOUNT, &s, watched, 860, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 920,
               "nExit3CNTRL: exit-amsterdam Is Offline / exit-amsterdam, a device you watch, went "
               "offline.\n");
    /* Nor one made while this device is out of touch with the control server, as without its own
     * network, when traffic that went straight to a device falls back to DERP: nothing of that is
     * told, though it lasts. */
    connect_device(&s, "nExit3CNTRL", "203.0.113.30:41641", NULL);
    CHECK_READ(w, ACCOUNT, &s, watched, 930, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 990,
               "nExit3CNTRL: exit-amsterdam Is Online / exit-amsterdam, a device you watch, came "
               "online.\n");
    s.self.online = FALSE;
    connect_device(&s, "nExit3CNTRL", NULL, NULL);
    CHECK_READ(w, ACCOUNT, &s, watched, 1000, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 1100, "");
    s.self.online = TRUE;
    connect_device(&s, "nExit3CNTRL", "203.0.113.30:41641", NULL);
    CHECK_READ(w, ACCOUNT, &s, watched, 1110, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 1200, "");

    /* home-router, relayed, offline, then online again, relayed for a moment as traffic starts,
     * then reached straight: told online, then straight a read later, which tells both, as its
     * notice takes the place of the first; relayed again a minute on, that alone. */
    device(&s, "nRouter5CNTRL")->online = FALSE;
    CHECK_READ(w, ACCOUNT, &s, watched, 1300, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 1360,
               "nRouter5CNTRL: home-router Is Offline / home-router, a device you watch, went "
               "offline.\n");
    connect_device(&s, "nRouter5CNTRL", NULL, NULL);
    CHECK_READ(w, ACCOUNT, &s, watched, 1400, "");
    connect_device(&s, "nRouter5CNTRL", "192.0.2.5:41641", NULL);
    CHECK_READ(w, ACCOUNT, &s, watched, 1405, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 1460,
               "nRouter5CNTRL: home-router Is Online / home-router, a device you watch, came "
               "online.\n");
    CHECK_READ(w, ACCOUNT, &s, watched, 1465,
               "nRouter5CNTRL: home-router Is Online / home-router, a device you watch, came "
               "online. Traffic to it goes straight to it.\n");
    connect_device(&s, "nRouter5CNTRL", NULL, NULL);
    CHECK_READ(w, ACCOUNT, &s, watched, 1500, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 1560,
               "nRouter5CNTRL: Relayed Connection to home-router / Traffic to home-router, a device "
               "you watch, is relayed through DERP fra now.\n");
    /* The same with reads a minute apart, as with Refresh Every at 60 seconds: the way, awaited as
     * its coming online was told, is told with it a read later. */
    device(&s, "nRouter5CNTRL")->online = FALSE;
    CHECK_READ(w, ACCOUNT, &s, watched, 1600, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 1660,
               "nRouter5CNTRL: home-router Is Offline / home-router, a device you watch, went "
               "offline.\n");
    connect_device(&s, "nRouter5CNTRL", NULL, NULL);
    CHECK_READ(w, ACCOUNT, &s, watched, 1700, "");
    connect_device(&s, "nRouter5CNTRL", "192.0.2.5:41641", NULL);
    CHECK_READ(w, ACCOUNT, &s, watched, 1760,
               "nRouter5CNTRL: home-router Is Online / home-router, a device you watch, came "
               "online.\n");
    CHECK_READ(w, ACCOUNT, &s, watched, 1820,
               "nRouter5CNTRL: home-router Is Online / home-router, a device you watch, came "
               "online. Traffic to it goes straight to it.\n");

    /* One no longer watched is forgotten, and watched again, taken as it is then. */
    device(&s, "nBackup4CNTRL")->online = FALSE;
    CHECK_READ(w, ACCOUNT, &s, watched, 2000, "");
    CHECK_READ(w, ACCOUNT, &s, IDS("nLaptop2CNTRL"), 2010, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 2100, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 2200, "");

    /* Another account's read takes them as they are, and so does a read of this one after it, as
     * Tailspin can't tell what changed while it showed the other. */
    device(&s, "nLaptop2CNTRL")->online = FALSE;
    CHECK_READ(w, ACCOUNT, &s, watched, 2300, "");
    CHECK_READ(w, "1002 other.example", &s, watched, 2310, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 2320, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 2400, "");

    /* A device the status stops listing has its change awaited dropped, as a pause drops it. */
    connect_device(&s, "nLaptop2CNTRL", NULL, NULL);
    CHECK_READ(w, ACCOUNT, &s, watched, 2500, "");
    CHECK_READ(w, ACCOUNT, &s, IDS("nLaptop2CNTRL"), 2510, "");
    {
        char *id = device(&s, "nLaptop2CNTRL")->id;

        id[0] = 'x'; /* gone from the status, as far as the watcher can tell */
        CHECK_READ(w, ACCOUNT, &s, IDS("nLaptop2CNTRL"), 2520, "");
        id[0] = 'n';
    }
    CHECK_READ(w, ACCOUNT, &s, IDS("nLaptop2CNTRL"), 2570, "");
    CHECK_READ(w, ACCOUNT, &s, IDS("nLaptop2CNTRL"), 2630,
               "nLaptop2CNTRL: laptop Is Online / laptop, a device you watch, came online.\n");

    ts_watcher_free(w);
    ts_status_clear(&s);
}

/* A laptop asleep, which wakes for a few minutes every hour or so, reconnecting to the control
 * server, with no traffic from this device: nothing is told, though each wake lasts longer than the
 * hold. Opened and used, it's told a minute on; closed for good, once; opened and left unused, once
 * it has stayed online a quarter of an hour. */
static void test_sleeping(void)
{
    const char *const *watched = IDS("nLaptop2CNTRL");
    TsWatcher *w = ts_watcher_new();
    ts_status s;

    read_status(&s);
    CHECK_READ(w, ACCOUNT, &s, watched, 0, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 60, "");
    device(&s, "nLaptop2CNTRL")->online = FALSE;
    CHECK_READ(w, ACCOUNT, &s, watched, 100, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 160,
               "nLaptop2CNTRL: laptop Is Offline / laptop, a device you watch, went offline.\n");

    for (gint64 wake = 1000; wake < 6 * 3600; wake += 3000 + wake % 1200) {
        gint64 until = wake + 120 + wake % 240; /* two to six minutes */

        wake_device(&s, "nLaptop2CNTRL");
        for (gint64 t = wake; t < until; t += 15) {
            CHECK_READ(w, ACCOUNT, &s, watched, t, "");
            CHECK(ts_watcher_due(w, HOLD, IDLE_HOLD) == wake * SECOND + IDLE_HOLD);
        }
        device(&s, "nLaptop2CNTRL")->online = FALSE;
        for (gint64 t = until; t < until + 900; t += 15)
            CHECK_READ(w, ACCOUNT, &s, watched, t, "");
        CHECK(ts_watcher_due(w, HOLD, IDLE_HOLD) == G_MAXINT64);
    }

    /* Opened, and reached straight from here a moment later: told a minute from its coming online,
     * the way being the one told before it slept. */
    wake_device(&s, "nLaptop2CNTRL");
    CHECK_READ(w, ACCOUNT, &s, watched, 30000, "");
    connect_device(&s, "nLaptop2CNTRL", "198.51.100.7:41641", NULL);
    CHECK_READ(w, ACCOUNT, &s, watched, 30020, "");
    CHECK(ts_watcher_due(w, HOLD, IDLE_HOLD) == 30060 * SECOND);
    CHECK_READ(w, ACCOUNT, &s, watched, 30060,
               "nLaptop2CNTRL: laptop Is Online / laptop, a device you watch, came online.\n");
    CHECK_READ(w, ACCOUNT, &s, watched, 30200, "");

    /* Closed for good: told once. */
    device(&s, "nLaptop2CNTRL")->online = FALSE;
    CHECK_READ(w, ACCOUNT, &s, watched, 31000, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 31060,
               "nLaptop2CNTRL: laptop Is Offline / laptop, a device you watch, went offline.\n");
    CHECK_READ(w, ACCOUNT, &s, watched, 40000, "");

    /* Opened and left unused from here: told once it has stayed online a quarter of an hour. */
    wake_device(&s, "nLaptop2CNTRL");
    CHECK_READ(w, ACCOUNT, &s, watched, 50000, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 50899, "");
    CHECK_READ(w, ACCOUNT, &s, watched, 50900,
               "nLaptop2CNTRL: laptop Is Online / laptop, a device you watch, came online.\n");
    CHECK_READ(w, ACCOUNT, &s, watched, 52000, "");

    ts_watcher_free(w);
    ts_status_clear(&s);
}

static void test_notice_text(void)
{
    ts_status s;
    ts_peer *cafe;
    char *summary, *body;

    read_status(&s);
    /* Each way, after coming online; the name as it is, which the notifier escapes in a body. */
    cafe = device(&s, "nCafe7CNTRL");
    set_text(&cafe->relay, "nyc");
    ts_watcher_notice(cafe, TS_WATCH_ONLINE | TS_WATCH_PATH, TS_PATH_DERP, &summary, &body);
    CHECK_STR(summary, "Caf\xc3\xa9\xe2\x80\x99s <b>&amp; \"quoted\" \xe4\xb8\xad \xf0\x9f\x98\x80 Is Online");
    CHECK_STR(body, "Caf\xc3\xa9\xe2\x80\x99s <b>&amp; \"quoted\" \xe4\xb8\xad \xf0\x9f\x98\x80, a device "
                    "you watch, came online. Traffic to it is relayed through DERP nyc.");
    g_free(summary);
    g_free(body);
    ts_watcher_notice(device(&s, "nLaptop2CNTRL"), TS_WATCH_ONLINE | TS_WATCH_PATH, TS_PATH_DIRECT,
                      &summary, &body);
    CHECK_STR(body, "laptop, a device you watch, came online. Traffic to it goes straight to it.");
    g_free(summary);
    g_free(body);
    ts_watcher_notice(device(&s, "nLaptop2CNTRL"), TS_WATCH_PATH, TS_PATH_PEER_RELAY, &summary,
                      &body);
    CHECK_STR(summary, "Relayed Connection to laptop");
    CHECK_STR(body, "Traffic to laptop, a device you watch, goes through a peer relay now.");
    g_free(summary);
    g_free(body);
    ts_status_clear(&s);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s FIXTURES\n", argv[0]);
        return 2;
    }
    fixtures = argv[1];
    test_watched();
    test_sleeping();
    test_notice_text();
    return check_report("watcher");
}
