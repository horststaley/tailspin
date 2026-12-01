/*
 * The desktop's search provider, as GNOME Shell asks it over D-Bus: on a bus of the test's own, the
 * provider under Tailspin's name and at the path its .ini file gives, and the test, on another
 * connection, standing in for GNOME Shell, searching what it reads from the fake tailscaled. Run as
 * `search_provider_test PYTHON FAKE_SCRIPT DBUS_CONFIG SEARCH_PROVIDER_INI`.
 */
#include <gio/gio.h>
#include <stdlib.h>
#include <string.h>

#include <glib/gstdio.h>

#include "bus.h"
#include "check.h"
#include "fake.h"
#include "ui/client.h"
#include "ui/search-provider.h"
#include "ui/settings.h"

#define SUITE "search-provider"
#define INTERFACE "org.gnome.Shell.SearchProvider2"
#define CALL_TIMEOUT_MS 5000

/* What the provider searches, as the window would have it, and what it was asked to show. */
typedef struct {
    gboolean open;        /* there's a window, which shows state; else the provider reads itself */
    TsSearchState state;
    TsSnapshot *snapshot; /* what state searches, unless the test says otherwise */
    int states;           /* times the provider asked what to search */
    int holds, releases;  /* of the application, as calls come and are answered */
    int shown;            /* pages it showed, and searches it ran in the window */
    char *device;         /* the device whose page it showed last, by stable ID */
    char *service;        /* the service whose page it showed last, by name */
    char *search;         /* what it searched for in the window last */
} Window;

/* The provider's name and path on the bus, which the test calls as GNOME Shell does. */
typedef struct {
    GDBusConnection *connection;
    char *name;
    char *path;
} Shell;

static gboolean on_state(TsSearchState *state, gpointer data)
{
    Window *w = data;

    w->states++;
    if (!w->open)
        return FALSE;
    *state = w->state;
    return TRUE;
}

static void on_hold(gpointer data)
{
    ((Window *)data)->holds++;
}

static void on_release(gpointer data)
{
    ((Window *)data)->releases++;
}

static void on_show_device(const char *id, gpointer data)
{
    Window *w = data;

    w->shown++;
    g_free(w->device);
    w->device = g_strdup(id);
}

static void on_show_service(const char *name, gpointer data)
{
    Window *w = data;

    w->shown++;
    g_free(w->service);
    w->service = g_strdup(name);
}

static void on_search(const char *text, gpointer data)
{
    Window *w = data;

    w->shown++;
    g_free(w->search);
    w->search = g_strdup(text);
}

static const TsSearchProviderCallbacks callbacks = {
    on_state, on_hold, on_release, on_show_device, on_show_service, on_search,
};

typedef struct {
    gboolean done;
    TsSnapshot *snapshot;
    GVariant *reply;
    GError *error;
} Reply;

static void on_fetched(GObject *source, GAsyncResult *result, gpointer data)
{
    Reply *r = data;

    (void)source;
    r->snapshot = ts_client_fetch_finish(result);
    r->done = TRUE;
}

static void on_reply(GObject *source, GAsyncResult *result, gpointer data)
{
    Reply *r = data;

    r->reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &r->error);
    r->done = TRUE;
}

/* Reads the fake's state, as the window does, for the provider to search: what it read before
 * goes. */
static void read_state(Window *w, const fake_daemon *fake)
{
    Reply r = {FALSE, NULL, NULL, NULL};

    ts_client_fetch_async(&fake->addr, NULL, NULL, on_fetched, &r);
    while (!r.done)
        g_main_context_iteration(NULL, TRUE);
    CHECK(r.snapshot != NULL);
    if (w->snapshot != NULL)
        ts_snapshot_free(w->snapshot);
    w->snapshot = r.snapshot;
    w->state.snapshot = r.snapshot;
}

/* Calls method on the provider, as GNOME Shell does, and waits for its answer, which has the type
 * reply_type: NULL if the call failed, with *error set unless error is NULL. */
static GVariant *call(const Shell *shell, const char *method, GVariant *parameters,
                      const char *reply_type, GError **error)
{
    Reply r = {FALSE, NULL, NULL, NULL};

    g_dbus_connection_call(shell->connection, shell->name, shell->path, INTERFACE, method,
                           parameters, reply_type != NULL ? G_VARIANT_TYPE(reply_type) : NULL,
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, CALL_TIMEOUT_MS, NULL, on_reply, &r);
    while (!r.done)
        g_main_context_iteration(NULL, TRUE);
    if (r.reply == NULL) {
        if (error != NULL)
            *error = r.error;
        else
            g_error_free(r.error);
    }
    return r.reply;
}

/*
 * What a search for the words of text finds, a new search's if first, else one that narrows the
 * last, previous being the IDs that found (NULL for none): the IDs, each after a space, with those
 * that copy an address only if copies; "(failed)" if the call failed. g_free it.
 */
static char *found(const Shell *shell, gboolean first, const char *const *previous,
                   const char *text, gboolean copies)
{
    static const char *const none[] = {NULL};
    char **terms = g_strsplit(text, " ", -1);
    GString *ids = g_string_new(NULL);
    GVariant *reply;
    GVariantIter *iter;
    const char *id;

    if (first)
        reply = call(shell, "GetInitialResultSet", g_variant_new("(^as)", terms), "(as)", NULL);
    else
        reply = call(shell, "GetSubsearchResultSet",
                     g_variant_new("(^as^as)", previous != NULL ? previous : none, terms), "(as)",
                     NULL);
    g_strfreev(terms);
    if (reply == NULL) {
        g_string_free(ids, TRUE);
        return g_strdup("(failed)");
    }
    g_variant_get(reply, "(as)", &iter);
    while (g_variant_iter_next(iter, "&s", &id)) {
        if (copies || !g_str_has_prefix(id, "copy:"))
            g_string_append_printf(ids, " %s", id);
    }
    g_variant_iter_free(iter);
    g_variant_unref(reply);
    return g_string_free(ids, FALSE);
}

#define CHECK_FOUND(shell, text, want)                                                         \
    do {                                                                                       \
        char *found_ = found(shell, TRUE, NULL, text, FALSE);                                  \
        CHECK_STR(found_, want);                                                               \
        g_free(found_);                                                                        \
    } while (0)

#define CHECK_FOUND_COPIES(shell, text, want)                                                  \
    do {                                                                                       \
        char *found_ = found(shell, TRUE, NULL, text, TRUE);                                   \
        CHECK_STR(found_, want);                                                               \
        g_free(found_);                                                                        \
    } while (0)

#define CHECK_NARROWED(shell, previous, text, want)                                            \
    do {                                                                                       \
        char *found_ = found(shell, FALSE, previous, text, FALSE);                             \
        CHECK_STR(found_, want);                                                               \
        g_free(found_);                                                                        \
    } while (0)

/* The metas GetResultMetas gives for ids, NULL-terminated: an array of a{sv}, NULL if the call
 * failed. */
static GVariant *get_metas(const Shell *shell, const char *const *ids)
{
    GVariant *reply = call(shell, "GetResultMetas", g_variant_new("(^as)", ids), "(aa{sv})", NULL);
    GVariant *metas;

    if (reply == NULL)
        return NULL;
    metas = g_variant_get_child_value(reply, 0);
    g_variant_unref(reply);
    return metas;
}

/*
 * The meta of the result with this ID, as one line: its ID, name, description, its icon's first
 * name and the text it copies, each after "|", "" for one it hasn't; "(none)" if there's no meta
 * for it, "(failed)" if the call failed. g_free it.
 */
static char *meta(const Shell *shell, const char *id)
{
    const char *const ids[] = {id, NULL};
    GVariant *metas = get_metas(shell, ids), *icon_data;
    const char *meta_id = "", *name = "", *description = "", *copy = "", *icon_name = "";
    GIcon *icon = NULL;
    GVariant *m;
    char *line;

    if (metas == NULL)
        return g_strdup("(failed)");
    if (g_variant_n_children(metas) != 1) {
        CHECK(g_variant_n_children(metas) == 0);
        g_variant_unref(metas);
        return g_strdup("(none)");
    }
    m = g_variant_get_child_value(metas, 0);
    g_variant_lookup(m, "id", "&s", &meta_id);
    g_variant_lookup(m, "name", "&s", &name);
    g_variant_lookup(m, "description", "&s", &description);
    g_variant_lookup(m, "clipboardText", "&s", &copy);
    icon_data = g_variant_lookup_value(m, "icon", NULL);
    if (icon_data != NULL) {
        icon = g_icon_deserialize(icon_data);
        if (G_IS_THEMED_ICON(icon))
            icon_name = g_themed_icon_get_names(G_THEMED_ICON(icon))[0];
        g_variant_unref(icon_data);
    }
    line = g_strjoin("|", meta_id, name, description, icon_name, copy, NULL);
    if (icon != NULL)
        g_object_unref(icon);
    g_variant_unref(m);
    g_variant_unref(metas);
    return line;
}

#define CHECK_META(shell, id, want)                                                            \
    do {                                                                                       \
        char *meta_ = meta(shell, id);                                                         \
        CHECK_STR(meta_, want);                                                                \
        g_free(meta_);                                                                         \
    } while (0)

/* Chooses a result, as GNOME Shell does as one is clicked, and waits for the answer. */
static gboolean activate(const Shell *shell, const char *id)
{
    const char *const terms[] = {"term", NULL};
    GVariant *reply = call(shell, "ActivateResult", g_variant_new("(s^asu)", id, terms, 42u), "()",
                           NULL);

    if (reply == NULL)
        return FALSE;
    g_variant_unref(reply);
    return TRUE;
}

static void forget_shown(Window *w)
{
    w->shown = 0;
    g_clear_pointer(&w->device, g_free);
    g_clear_pointer(&w->service, g_free);
    g_clear_pointer(&w->search, g_free);
}

/* The provider's file: GNOME Shell finds the provider by the bus name and the path it gives, and
 * shows Tailspin's name and icon by its desktop file. */
static void test_ini(const char *path, Shell *shell)
{
    GKeyFile *ini = g_key_file_new();
    GError *error = NULL;
    char *version;

    CHECK(g_key_file_load_from_file(ini, path, G_KEY_FILE_NONE, &error));
    if (error != NULL) {
        fprintf(stderr, SUITE ": can't read %s: %s\n", path, error->message);
        g_error_free(error);
    }
    shell->name = g_key_file_get_string(ini, "Shell Search Provider", "BusName", NULL);
    shell->path = g_key_file_get_string(ini, "Shell Search Provider", "ObjectPath", NULL);
    version = g_key_file_get_string(ini, "Shell Search Provider", "Version", NULL);
    {
        char *desktop = g_key_file_get_string(ini, "Shell Search Provider", "DesktopId", NULL);

        CHECK_STR(desktop, "io.github.horststaley.Tailspin.desktop");
        g_free(desktop);
    }
    CHECK_STR(shell->name, "io.github.horststaley.Tailspin");
    /* Below the object path GApplication gives the application's ID, where Tailspin puts it. */
    CHECK_STR(shell->path, "/io/github/horststaley/Tailspin" TS_SEARCH_PROVIDER_PATH);
    CHECK_STR(version, "2");
    g_free(version);
    g_key_file_free(ini);
    if (shell->name == NULL)
        shell->name = g_strdup("io.github.horststaley.Tailspin");
    if (shell->path == NULL)
        shell->path = g_strdup("/io/github/horststaley/Tailspin" TS_SEARCH_PROVIDER_PATH);
}

/* Each finds what the sidebar's search finds, by name, host name, DNS name or address, in the
 * order the sidebar's search lists it. */
static void test_found(const Shell *shell, Window *w, const fake_daemon *fake)
{
    read_state(w, fake);
    w->state.show_offline = TRUE;

    /* By name, with case and composition folded; friends-laptop, a device shared from another
     * tailnet, isn't listed, as in the sidebar. */
    CHECK_FOUND(shell, "laptop", " device:nLaptop2CNTRL");
    CHECK_FOUND(shell, "LAPTOP", " device:nLaptop2CNTRL");
    CHECK_FOUND(shell, "\xef\xbc\xac\xef\xbc\xa1\xef\xbc\xb0", " device:nLaptop2CNTRL"); /* ＬＡＰ */
    CHECK_FOUND(shell, "Cafe\xcc\x81", " device:nCafe7CNTRL"); /* by its host name, with é */
    /* By address and DNS name, and each word anywhere. */
    CHECK_FOUND(shell, "100.100.5", " device:nRouter5CNTRL");
    CHECK_FOUND(shell, "fd7a:115c:a1e0::5", " device:nRouter5CNTRL");
    CHECK_FOUND(shell, "router.example-tailnet", " device:nRouter5CNTRL");
    CHECK_FOUND(shell, "example ws", "");
    CHECK_FOUND(shell, "home 100.100.5.5", " device:nRouter5CNTRL");
    CHECK_FOUND(shell, "home 100.100.6", "");
    /* This device, by its own name. */
    CHECK_FOUND(shell, "workstation", " device:");
    /* Services, by name, label, DNS name, address and port. */
    CHECK_FOUND(shell, "intranet", " service:svc:intranet");
    CHECK_FOUND(shell, "wiki docs", " service:svc:wiki");
    CHECK_FOUND(shell, "svc:nas", " service:svc:nas");
    CHECK_FOUND(shell, "metrics.example-tailnet.ts.net", " service:svc:metrics");
    CHECK_FOUND(shell, "100.100.20.3", " service:svc:nas");
    CHECK_FOUND(shell, "udp:8125", " service:svc:metrics");
    /* In the sidebar's order: this device, the exit nodes, the services, then the devices by
     * person, this device's owner's first, each person's online first, then the tagged devices. */
    CHECK_FOUND(shell, "example-tailnet",
                " device: device:nBackup4CNTRL device:nExit3CNTRL service:svc:intranet"
                " service:svc:metrics service:svc:nas service:svc:wiki device:nLaptop2CNTRL"
                " device:nPhone6CNTRL device:nRouter5CNTRL");
    /* A person's devices by the person's name, or login name; the tagged devices by their owner's. */
    CHECK_FOUND(shell, "alex",
                " device: device:nBackup4CNTRL device:nExit3CNTRL device:nLaptop2CNTRL"
                " device:nPhone6CNTRL");
    CHECK_FOUND(shell, "Example alex@", " device: device:nBackup4CNTRL device:nExit3CNTRL"
                " device:nLaptop2CNTRL device:nPhone6CNTRL");
    CHECK_FOUND(shell, "tagged devices", " device:nRouter5CNTRL");
    CHECK_FOUND(shell, "100.100.2", " service:svc:intranet service:svc:metrics service:svc:nas"
                                    " service:svc:wiki device:nLaptop2CNTRL");
    /* The exit node tailscaled recommends, one of Mullvad's the status lists apart, which the
     * sidebar lists, first among the exit nodes; not its others, which only their page lists. */
    CHECK_FOUND(shell, "de-fra", " device:nMullvad13CNTRL");
    CHECK_FOUND(shell, "mullvad", " device:nMullvad13CNTRL");
    CHECK_FOUND(shell, "se-sto", "");
    /* Nor the rows that lead to pages of neither devices nor services. */
    CHECK_FOUND(shell, "automatic", "");
    CHECK_FOUND(shell, "sharing", "");
    CHECK_FOUND(shell, "desktop", "");

    /* From the second character on: one is in every device's addresses. */
    CHECK_FOUND(shell, "l", "");
    CHECK_FOUND(shell, "1", "");
    CHECK_FOUND(shell, " f ", "");
    CHECK_FOUND(shell, "\xe4\xb8\xad", ""); /* 中, in the Café's name */
    CHECK_FOUND(shell, "la", " device:nLaptop2CNTRL");
    CHECK_FOUND(shell, "\xe4\xb8\xad \xf0\x9f\x98\x80", " device:nCafe7CNTRL"); /* 中 😀 */
    /* Counted as typed, though folding splits é in e and its accent, a Hangul syllable in its
     * letters, and ﬁ in f and i. */
    CHECK_FOUND(shell, "\xc3\xa9", "");
    CHECK_FOUND(shell, "\xed\x95\x9c", ""); /* 한 */
    CHECK_FOUND(shell, "\xef\xac\x81", "");
    CHECK_FOUND(shell, "f\xc3\xa9", " device:nCafe7CNTRL");
    {
        GVariant *reply = call(shell, "GetInitialResultSet",
                               g_variant_new_parsed("(@as [],)"), "(as)", NULL);

        CHECK(reply != NULL);
        if (reply != NULL) {
            GVariant *ids = g_variant_get_child_value(reply, 0);

            CHECK(g_variant_n_children(ids) == 0);
            g_variant_unref(ids);
            g_variant_unref(reply);
        }
    }
}

/* Each result is followed by the one that copies its address, the first IPv4 one. */
static void test_copies(const Shell *shell, Window *w)
{
    w->state.show_offline = TRUE;
    CHECK_FOUND_COPIES(shell, "laptop", " device:nLaptop2CNTRL copy:device:nLaptop2CNTRL");
    CHECK_FOUND_COPIES(shell, "100.100.20.3", " service:svc:nas copy:service:svc:nas");
    CHECK_FOUND_COPIES(shell, "home 100.100", " device:nRouter5CNTRL copy:device:nRouter5CNTRL");
    CHECK_FOUND_COPIES(shell, "workstation", " device: copy:device:");
}

/* What each result shows: its name, its addresses, the sidebar's icon, and for one that copies,
 * what it copies, which GNOME Shell copies itself. */
static void test_metas(const Shell *shell, Window *w)
{
    const char *const ids[] = {"device:nLaptop2CNTRL", "no such result", "copy:device:nLaptop2CNTRL",
                               "device:nExit3CNTRL", NULL};
    char *f;
    GVariant *metas;

    w->state.show_offline = TRUE;
    f = found(shell, TRUE, NULL, "example-tailnet", TRUE);
    g_free(f);
    CHECK_META(shell, "device:", "device:|workstation|100.100.1.1, fd7a:115c:a1e0::1|"
                                 "computer-symbolic|");
    CHECK_META(shell, "copy:device:", "copy:device:|Copy Address|100.100.1.1|edit-copy-symbolic|"
                                      "100.100.1.1");
    CHECK_META(shell, "device:nLaptop2CNTRL", "device:nLaptop2CNTRL|laptop|100.100.2.2, "
                                              "fd7a:115c:a1e0::2|network-wired-symbolic|");
    CHECK_META(shell, "copy:device:nLaptop2CNTRL", "copy:device:nLaptop2CNTRL|Copy Address|"
                                                   "100.100.2.2|edit-copy-symbolic|100.100.2.2");
    CHECK_META(shell, "device:nExit3CNTRL", "device:nExit3CNTRL|exit-amsterdam|100.100.3.3, "
                                            "fd7a:115c:a1e0::3|network-vpn-symbolic|");
    CHECK_META(shell, "device:nBackup4CNTRL", "device:nBackup4CNTRL|backup-exit|100.100.4.4|"
                                              "network-vpn-disabled-symbolic|");
    CHECK_META(shell, "device:nPhone6CNTRL", "device:nPhone6CNTRL|pixel|100.100.6.6|"
                                             "network-offline-symbolic|");
    CHECK_META(shell, "service:svc:wiki", "service:svc:wiki|Team <Wiki> & Docs|100.100.20.4, "
                                          "fd7a:115c:a1e0::14:4|network-server-symbolic|");
    CHECK_META(shell, "copy:service:svc:wiki", "copy:service:svc:wiki|Copy Address|100.100.20.4|"
                                               "edit-copy-symbolic|100.100.20.4");
    /* Its name as tailscaled gives it, markup and all, which GNOME Shell shows as text. */
    f = found(shell, TRUE, NULL, "100.100.7.7", TRUE);
    g_free(f);
    CHECK_META(shell, "device:nCafe7CNTRL",
               "device:nCafe7CNTRL|Caf\xc3\xa9\xe2\x80\x99s <b>&amp; \"quoted\" \xe4\xb8\xad "
               "\xf0\x9f\x98\x80|100.100.7.7|network-wired-symbolic|");
    /* Only those of the results this search found, in the order asked; the others are left out. */
    CHECK_META(shell, "device:nLaptop2CNTRL", "(none)");
    f = found(shell, TRUE, NULL, "example-tailnet", TRUE);
    g_free(f);
    metas = get_metas(shell, ids);
    CHECK(metas != NULL && g_variant_n_children(metas) == 3);
    if (metas != NULL && g_variant_n_children(metas) == 3) {
        const char *want[] = {"device:nLaptop2CNTRL", "copy:device:nLaptop2CNTRL",
                              "device:nExit3CNTRL"};

        for (size_t i = 0; i < 3; i++) {
            GVariant *m = g_variant_get_child_value(metas, i);
            const char *id = "";

            g_variant_lookup(m, "id", "&s", &id);
            CHECK_STR(id, want[i]);
            g_variant_unref(m);
        }
    }
    if (metas != NULL)
        g_variant_unref(metas);
}

/* A search that narrows the last finds again in the state as it is: the first words may have
 * found nothing, as one character does, or the window had read nothing yet. */
static void test_narrowed(const Shell *shell, Window *w, const fake_daemon *fake)
{
    const char *const laptop[] = {"device:nLaptop2CNTRL", "copy:device:nLaptop2CNTRL", NULL};
    char *f;

    w->state.show_offline = TRUE;
    f = found(shell, TRUE, NULL, "l", TRUE);
    CHECK_STR(f, "");
    g_free(f);
    CHECK_NARROWED(shell, NULL, "la", " device:nLaptop2CNTRL");
    CHECK_NARROWED(shell, laptop, "laptop 100.100.2", " device:nLaptop2CNTRL");
    CHECK_NARROWED(shell, laptop, "laptop 100.100.3", "");
    w->state.snapshot = NULL;
    CHECK_FOUND(shell, "laptop", "");
    w->state.snapshot = w->snapshot;
    CHECK_NARROWED(shell, NULL, "laptop", " device:nLaptop2CNTRL");

    /* As the device goes offline, with the devices offline hidden, it's no longer found, but its
     * meta, found before, is still told. */
    w->state.show_offline = FALSE;
    CHECK(fake_control(fake, "POST", "/fake/peer", "{\"id\": \"nLaptop2CNTRL\", \"online\": false}") ==
          200);
    read_state(w, fake);
    CHECK_NARROWED(shell, laptop, "laptop", "");
    CHECK_META(shell, "device:nLaptop2CNTRL", "device:nLaptop2CNTRL|laptop|100.100.2.2, "
                                              "fd7a:115c:a1e0::2|network-wired-symbolic|");
    CHECK(fake_control(fake, "POST", "/fake/peer", "{\"id\": \"nLaptop2CNTRL\", \"online\": true}") ==
          200);
    read_state(w, fake);
    CHECK_NARROWED(shell, laptop, "laptop", " device:nLaptop2CNTRL");
}

/* The devices offline are found only while the sidebar lists them; exit nodes offline it lists
 * among the exit nodes, always. The pinned are found first. */
static void test_offline_and_pins(const Shell *shell, Window *w)
{
    const char *const pinned[] = {"nLaptop2CNTRL", "svc:wiki", "nBackup4CNTRL"};

    w->state.show_offline = FALSE;
    CHECK_FOUND(shell, "pixel", "");
    CHECK_FOUND(shell, "backup", " device:nBackup4CNTRL");
    w->state.show_offline = TRUE;
    CHECK_FOUND(shell, "pixel", " device:nPhone6CNTRL");

    w->state.pins.pinned = pinned;
    w->state.pins.n = G_N_ELEMENTS(pinned);
    CHECK_FOUND(shell, "100.100.2", " device:nLaptop2CNTRL service:svc:wiki service:svc:intranet"
                                    " service:svc:metrics service:svc:nas");
    /* The pinned first, then the others, the phone in its owner's group before the tagged
     * router. */
    CHECK_FOUND(shell, "example-tailnet",
                " device:nLaptop2CNTRL service:svc:wiki device:nBackup4CNTRL device:"
                " device:nExit3CNTRL service:svc:intranet service:svc:metrics service:svc:nas"
                " device:nPhone6CNTRL device:nRouter5CNTRL");
    w->state.pins.pinned = NULL;
    w->state.pins.n = 0;
}

/* A device the status lists twice, by the same stable ID, is found once, as the sidebar lists it
 * once. */
static void test_twice(const Shell *shell, Window *w)
{
    ts_status *status = &w->snapshot->status;
    size_t phone = SIZE_MAX;
    char *id = NULL;

    w->state.show_offline = TRUE;
    for (size_t i = 0; i < status->n_peers; i++) {
        if (strcmp(status->peers[i].id, "nPhone6CNTRL") == 0) {
            phone = i;
            id = status->peers[i].id;
            status->peers[i].id = strdup("nLaptop2CNTRL");
        }
    }
    CHECK(phone != SIZE_MAX);
    /* By person: this device's owner's laptop, the tagged router, then the Café's device, whose
     * owner the status doesn't name. */
    CHECK_FOUND(shell, "100.100", " device: device:nMullvad13CNTRL device:nBackup4CNTRL"
                                  " device:nExit3CNTRL service:svc:intranet service:svc:metrics"
                                  " service:svc:nas service:svc:wiki device:nLaptop2CNTRL"
                                  " device:nRouter5CNTRL device:nCafe7CNTRL");
    if (phone != SIZE_MAX) {
        free(status->peers[phone].id);
        status->peers[phone].id = id;
    }
}

/* Nothing is found without a state, from a read that failed, or from one without this device's
 * details, though tailscaled runs, as the window lists no devices then. */
static void test_nothing(const Shell *shell, Window *w, const fake_daemon *fake)
{
    int states = w->states;

    w->state.snapshot = NULL;
    CHECK_FOUND(shell, "laptop", "");
    CHECK(w->states == states + 1);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"broken_status\": true}") == 200);
    read_state(w, fake);
    CHECK(!w->snapshot->ok);
    CHECK_FOUND(shell, "laptop", "");
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
    read_state(w, fake);
    CHECK(w->snapshot->ok);
    CHECK_FOUND(shell, "laptop", " device:nLaptop2CNTRL");
    CHECK(w->snapshot->status.backend_state == TS_BACKEND_RUNNING);
    w->snapshot->status.have_self = false;
    CHECK_FOUND(shell, "laptop", "");
    w->snapshot->status.have_self = true;
    CHECK_FOUND(shell, "laptop", " device:nLaptop2CNTRL");
}

/* Choosing a device or a service shows its page; one that copies shows nothing, as GNOME Shell
 * copies its address; the provider's own icon searches in Tailspin. */
static void test_activate(const Shell *shell, Window *w)
{
    const char *const terms[] = {"home", "router", NULL};
    GVariant *reply;

    forget_shown(w);
    CHECK(activate(shell, "device:nLaptop2CNTRL"));
    CHECK(w->shown == 1);
    CHECK_STR(w->device, "nLaptop2CNTRL");
    CHECK(activate(shell, "device:"));
    CHECK(w->shown == 2);
    CHECK_STR(w->device, "");
    CHECK(activate(shell, "service:svc:nas"));
    CHECK(w->shown == 3);
    CHECK_STR(w->service, "svc:nas");
    /* A device that left the tailnet, which the window then doesn't show. */
    CHECK(activate(shell, "device:nGone99CNTRL"));
    CHECK(w->shown == 4);
    CHECK_STR(w->device, "nGone99CNTRL");
    CHECK(activate(shell, "copy:device:nLaptop2CNTRL"));
    CHECK(activate(shell, "copy:service:svc:nas"));
    CHECK(activate(shell, "no such result"));
    CHECK(activate(shell, ""));
    CHECK(w->shown == 4);

    reply = call(shell, "LaunchSearch", g_variant_new("(^asu)", terms, 42u), "()", NULL);
    CHECK(reply != NULL);
    if (reply != NULL)
        g_variant_unref(reply);
    CHECK(w->shown == 5);
    CHECK_STR(w->search, "home router");
}

/* D-Bus takes only the calls the interface has, with its arguments. */
static void test_calls(const Shell *shell, Window *w)
{
    GError *error = NULL;
    GVariant *reply;

    reply = call(shell, "GetInitialResultSet", g_variant_new("(s)", "laptop"), "(as)", &error);
    CHECK(reply == NULL && g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS));
    g_clear_error(&error);
    reply = call(shell, "GetSearchResults", g_variant_new("(as)", NULL), NULL, &error);
    CHECK(reply == NULL && g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD));
    g_clear_error(&error);
    reply = g_dbus_connection_call_sync(shell->connection, shell->name, shell->path,
                                        "org.freedesktop.DBus.Introspectable", "Introspect", NULL,
                                        G_VARIANT_TYPE("(s)"), G_DBUS_CALL_FLAGS_NONE,
                                        CALL_TIMEOUT_MS, NULL, &error);
    CHECK(reply != NULL);
    if (reply != NULL) {
        const char *xml;

        g_variant_get(reply, "(&s)", &xml);
        CHECK(strstr(xml, "<interface name=\"" INTERFACE "\">") != NULL);
        CHECK(strstr(xml, "<method name=\"GetSubsearchResultSet\">") != NULL);
        g_variant_unref(reply);
    } else {
        g_clear_error(&error);
    }
    CHECK(w->shown == 5);
}

/* The requests for path the fake has had since its scenario was last set. */
static int requests_to(const fake_daemon *fake, const char *path)
{
    char *quoted = g_strdup_printf("\"%s\"", path), *body = NULL;
    int n = 0;

    if (fake_control_body(fake, "GET", "/fake/requests", NULL, &body) == 200) {
        for (const char *p = body; (p = strstr(p, quoted)) != NULL; p++)
            n++;
    }
    free(body);
    g_free(quoted);
    return n;
}

/* The status reads the fake has had since its scenario was last set. */
static int status_reads(const fake_daemon *fake)
{
    return requests_to(fake, "/localapi/v0/status");
}

/* Starts a search for words, as call does, without waiting for its answer, which r gets: a new
 * search's, or, given the IDs found before as previous, one that narrows that search. */
static void start_search(const Shell *shell, const char *const *previous, const char *words,
                         Reply *r)
{
    char **terms = g_strsplit(words, " ", -1);
    GVariant *parameters = previous == NULL ? g_variant_new("(^as)", terms)
                                            : g_variant_new("(^as^as)", previous, terms);

    g_dbus_connection_call(shell->connection, shell->name, shell->path, INTERFACE,
                           previous == NULL ? "GetInitialResultSet" : "GetSubsearchResultSet",
                           parameters, G_VARIANT_TYPE("(as)"), G_DBUS_CALL_FLAGS_NO_AUTO_START,
                           CALL_TIMEOUT_MS, NULL, on_reply, r);
    g_strfreev(terms);
}

static gboolean on_spun(gpointer data)
{
    *(gboolean *)data = TRUE;
    return G_SOURCE_REMOVE;
}

/* Runs the main loop for ms milliseconds, as the reads cancelled end. */
static void spin(guint ms)
{
    gboolean done = FALSE;

    g_timeout_add(ms, on_spun, &done);
    while (!done)
        g_main_context_iteration(NULL, TRUE);
}

/* The first ID a search's reply gives, or "" for none; "(failed)" if it failed. */
static const char *first_id(const Reply *r)
{
    const char *id = "";
    GVariant *ids;

    if (r->reply == NULL)
        return "(failed)";
    ids = g_variant_get_child_value(r->reply, 0);
    if (g_variant_n_children(ids) > 0)
        g_variant_get_child(ids, 0, "&s", &id);
    g_variant_unref(ids);
    return id;
}

/*
 * Without a window, as when a search started Tailspin, the provider reads tailscaled's state
 * itself for each new search, which a search that narrows it searches too, and the searches that
 * come as it reads wait for that read; it finds the devices pinned on the account first, and those
 * offline only, as the settings say.
 */
static void test_windowless(const Shell *shell, Window *w, const fake_daemon *fake,
                            TsSettings *settings)
{
    const char *const laptop[] = {"device:nLaptop2CNTRL", "copy:device:nLaptop2CNTRL", NULL};
    Reply a = {FALSE, NULL, NULL, NULL}, b = {FALSE, NULL, NULL, NULL};
    GError *error = NULL;
    int holds, releases;
    char *account;

    read_state(w, fake);
    account = ts_pins_account(&w->snapshot->status, &w->snapshot->prefs);
    CHECK(account != NULL);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
    w->open = FALSE;
    CHECK_FOUND(shell, "laptop", " device:nLaptop2CNTRL");
    CHECK(status_reads(fake) == 1);
    CHECK_NARROWED(shell, laptop, "laptop 100.100.2", " device:nLaptop2CNTRL");
    CHECK_META(shell, "copy:device:nLaptop2CNTRL", "copy:device:nLaptop2CNTRL|Copy Address|"
                                                   "100.100.2.2|edit-copy-symbolic|100.100.2.2");
    CHECK(status_reads(fake) == 1);
    CHECK(w->holds == w->releases);
    /* It doesn't ask which exit node tailscaled recommends, which tailscaled logs each time it's
     * asked, so it doesn't find the one of Mullvad's the window lists while it's recommended. */
    CHECK(requests_to(fake, "/localapi/v0/suggest-exit-node") == 0);
    CHECK_NARROWED(shell, laptop, "de-fra", "");

    CHECK(ts_settings_set_pinned(settings, account, "nRouter5CNTRL", TRUE, &error));
    CHECK(ts_settings_set_show_offline(settings, FALSE, &error));
    CHECK(error == NULL);
    g_clear_error(&error);
    CHECK_FOUND(shell, "example-tailnet",
                " device:nRouter5CNTRL device: device:nBackup4CNTRL device:nExit3CNTRL"
                " service:svc:intranet service:svc:metrics service:svc:nas service:svc:wiki"
                " device:nLaptop2CNTRL");
    CHECK(status_reads(fake) == 2);
    CHECK(ts_settings_set_pinned(settings, account, "nRouter5CNTRL", FALSE, &error));
    CHECK(ts_settings_set_show_offline(settings, TRUE, &error));
    CHECK(error == NULL);
    g_clear_error(&error);
    CHECK_FOUND(shell, "pixel", " device:nPhone6CNTRL");

    /* Two new searches as it reads slowly: the second waits for the first's read, held. */
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"read_delay\": 0.2}") == 200);
    holds = w->holds;
    releases = w->releases;
    start_search(shell, NULL, "laptop", &a);
    start_search(shell, NULL, "home router", &b);
    while (w->holds < holds + 2 && !(a.done && b.done))
        g_main_context_iteration(NULL, TRUE);
    CHECK(w->holds == holds + 2 && w->releases == releases && !a.done && !b.done);
    while (!a.done || !b.done)
        g_main_context_iteration(NULL, TRUE);
    CHECK_STR(first_id(&a), "device:nLaptop2CNTRL");
    CHECK_STR(first_id(&b), "device:nRouter5CNTRL");
    CHECK(status_reads(fake) == 1);
    CHECK(w->holds == w->releases);
    g_clear_pointer(&a.reply, g_variant_unref);
    g_clear_pointer(&b.reply, g_variant_unref);

    /* A read that fails, or of a device that isn't connected, whose window lists no devices, finds
     * nothing; a search that narrows one whose read found no devices so reads again, as tailscaled
     * may be back, or connected, since. */
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"broken_status\": true}") == 200);
    CHECK_FOUND(shell, "laptop", "");
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
    CHECK_NARROWED(shell, NULL, "laptop", " device:nLaptop2CNTRL");
    CHECK(status_reads(fake) == 1);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"state\": \"starting\"}") == 200);
    CHECK_FOUND(shell, "la", "");
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
    CHECK_NARROWED(shell, NULL, "laptop", " device:nLaptop2CNTRL");
    CHECK(status_reads(fake) == 1);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"state\": \"stopped\"}") == 200);
    CHECK_FOUND(shell, "workstation", "");
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
    CHECK_FOUND(shell, "laptop", " device:nLaptop2CNTRL");

    /* Once a window shows the state, it's what's searched, read or not. */
    w->open = TRUE;
    w->state.snapshot = NULL;
    CHECK_FOUND(shell, "laptop", "");
    w->state.snapshot = w->snapshot;
    CHECK_FOUND(shell, "laptop", " device:nLaptop2CNTRL");
    CHECK(status_reads(fake) == 1);
    CHECK(w->holds == w->releases);
    free(account);
}

/*
 * Without a window, a search that narrows another reads tailscaled's state when the provider has
 * read nothing yet: GNOME Shell narrows the results another Tailspin found, which may have quit
 * since, and D-Bus starts this one for that call. One that narrows a search whose read is under way
 * waits for that read. Tried on another provider, on app at another path, which has read nothing.
 */
static void test_narrowed_first(GDBusConnection *app, const Shell *shell, Window *w,
                                const fake_daemon *fake)
{
    const char *const laptop[] = {"device:nLaptop2CNTRL", "copy:device:nLaptop2CNTRL", NULL};
    Shell other = {shell->connection, shell->name, (char *)"/test/SearchProvider"};
    Reply a = {FALSE, NULL, NULL, NULL}, b = {FALSE, NULL, NULL, NULL};
    TsSearchProvider *provider;
    GError *error = NULL;
    int holds, releases;

    provider = ts_search_provider_new(app, other.path, &fake->addr, NULL, &callbacks, w, &error);
    CHECK(provider != NULL && error == NULL);
    g_clear_error(&error);
    if (provider == NULL)
        return;
    w->open = FALSE;
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
    CHECK_NARROWED(&other, laptop, "laptop", " device:nLaptop2CNTRL");
    CHECK(status_reads(fake) == 1);
    CHECK_META(&other, "copy:device:nLaptop2CNTRL", "copy:device:nLaptop2CNTRL|Copy Address|"
                                                    "100.100.2.2|edit-copy-symbolic|100.100.2.2");
    CHECK(w->holds == w->releases);

    /* A new search as it reads slowly, then one that narrows it: both wait for that read, held. */
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"read_delay\": 0.2}") == 200);
    holds = w->holds;
    releases = w->releases;
    start_search(&other, NULL, "laptop", &a);
    start_search(&other, laptop, "laptop 100.100.2", &b);
    while (w->holds < holds + 2 && !(a.done && b.done))
        g_main_context_iteration(NULL, TRUE);
    CHECK(w->holds == holds + 2 && w->releases == releases && !a.done && !b.done);
    while (!a.done || !b.done)
        g_main_context_iteration(NULL, TRUE);
    CHECK_STR(first_id(&a), "device:nLaptop2CNTRL");
    CHECK_STR(first_id(&b), "device:nLaptop2CNTRL");
    CHECK(status_reads(fake) == 1);
    CHECK(w->holds == w->releases);
    g_clear_pointer(&a.reply, g_variant_unref);
    g_clear_pointer(&b.reply, g_variant_unref);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
    ts_search_provider_free(provider);
    w->open = TRUE;
}

/* Another provider, on app at another path, without settings, finds the devices offline though
 * settings hide them, as it has none; freed as a search waits for its read, it answers that with
 * an error, and releases it. */
static void test_freed_waiting(GDBusConnection *app, const Shell *shell, Window *w,
                               const fake_daemon *fake, TsSettings *settings)
{
    Shell other = {shell->connection, shell->name, (char *)"/test/SearchProvider"};
    Reply r = {FALSE, NULL, NULL, NULL};
    TsSearchProvider *provider;
    GError *error = NULL;
    int holds;

    provider = ts_search_provider_new(app, other.path, &fake->addr, NULL, &callbacks, w, &error);
    CHECK(provider != NULL && error == NULL);
    g_clear_error(&error);
    if (provider == NULL)
        return;
    w->open = FALSE;
    CHECK(ts_settings_set_show_offline(settings, FALSE, &error));
    g_clear_error(&error);
    CHECK_FOUND(&other, "pixel", " device:nPhone6CNTRL");
    CHECK_FOUND(shell, "pixel", "");
    CHECK(ts_settings_set_show_offline(settings, TRUE, &error));
    g_clear_error(&error);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{\"read_delay\": 0.2}") == 200);
    holds = w->holds;
    start_search(&other, NULL, "laptop", &r);
    while (w->holds == holds && !r.done)
        g_main_context_iteration(NULL, TRUE);
    CHECK(!r.done && w->holds == w->releases + 1);
    ts_search_provider_free(provider);
    CHECK(w->holds == w->releases);
    while (!r.done)
        g_main_context_iteration(NULL, TRUE);
    CHECK(r.reply == NULL && g_error_matches(r.error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED));
    g_clear_error(&r.error);
    /* Its read, cancelled, ends, calling nothing back. */
    spin(1500);
    CHECK(w->holds == w->releases);
    CHECK(fake_control(fake, "POST", "/fake/scenario", "{}") == 200);
    w->open = TRUE;
}

/* Takes Tailspin's name on the test's bus, as the Tailspin running does. */
static gboolean own_name(GDBusConnection *connection, const char *name)
{
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_sync(
        connection, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "RequestName", g_variant_new("(su)", name, 4 /* don't queue */), G_VARIANT_TYPE("(u)"),
        G_DBUS_CALL_FLAGS_NONE, CALL_TIMEOUT_MS, NULL, &error);
    guint32 result = 0;

    if (reply == NULL) {
        fprintf(stderr, SUITE ": RequestName %s: %s\n", name, error->message);
        g_error_free(error);
        return FALSE;
    }
    g_variant_get(reply, "(u)", &result);
    g_variant_unref(reply);
    return result == 1; /* the primary owner */
}

int main(int argc, char **argv)
{
    GDBusConnection *app = NULL;
    TsSearchProvider *provider = NULL;
    Window w = {TRUE, {NULL, {NULL, 0}, FALSE}, NULL, 0, 0, 0, 0, NULL, NULL, NULL};
    Shell shell = {NULL, NULL, NULL};
    GSubprocess *bus;
    GError *error = NULL;
    TsSettings *settings;
    char *address, *dir, *path;
    gboolean missing;
    fake_daemon fake;

    setvbuf(stdout, NULL, _IOLBF, 0); /* keep stdout in step with stderr in logs */
    if (argc != 5) {
        fprintf(stderr, "usage: %s PYTHON FAKE_SCRIPT DBUS_CONFIG SEARCH_PROVIDER_INI\n", argv[0]);
        return 2;
    }
    /* A GLib warning or critical ends the test, as it fails CI's window run. */
    g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    test_ini(argv[4], &shell);
    bus = test_bus_start(SUITE, argv[3], &address, &missing);
    if (bus == NULL && missing && getenv("TAILSPIN_REQUIRE_DBUS") == NULL) {
        printf(SUITE ": skipped the tests on a bus: dbus-daemon isn't installed\n");
        goto out;
    }
    CHECK(bus != NULL);
    if (bus == NULL)
        goto out;
    if (fake_start(&fake, argv[1], argv[2], "tcp:127.0.0.1:0") != 1) {
        fprintf(stderr, SUITE ": couldn't start the fake tailscaled\n");
        test_bus_stop(bus);
        g_free(address);
        g_free(shell.name);
        g_free(shell.path);
        return 1;
    }
    /* Tailspin's settings, which the provider reads without a window, in a folder of the test's. */
    dir = g_dir_make_tmp("tailspin-search-provider-XXXXXX", NULL);
    path = g_build_filename(dir, "settings.ini", NULL);
    settings = ts_settings_new(path);
    app = test_bus_connect(SUITE, address);
    shell.connection = test_bus_connect(SUITE, address);
    CHECK(app != NULL && shell.connection != NULL);
    if (app != NULL && shell.connection != NULL) {
        CHECK(own_name(app, shell.name));
        provider = ts_search_provider_new(app, shell.path, &fake.addr, settings, &callbacks, &w,
                                          &error);
        CHECK(provider != NULL && error == NULL);
        g_clear_error(&error);
    }
    if (provider != NULL) {
        test_found(&shell, &w, &fake);
        test_copies(&shell, &w);
        test_metas(&shell, &w);
        test_narrowed(&shell, &w, &fake);
        test_offline_and_pins(&shell, &w);
        test_twice(&shell, &w);
        test_nothing(&shell, &w, &fake);
        test_windowless(&shell, &w, &fake, settings);
        test_narrowed_first(app, &shell, &w, &fake);
        test_freed_waiting(app, &shell, &w, &fake, settings);
        test_activate(&shell, &w);
        test_calls(&shell, &w);
        /* Each call held the application till it was answered. */
        CHECK(w.holds > 0 && w.holds == w.releases);

        /* Another can't go at the same path on the same connection. */
        CHECK(ts_search_provider_new(app, shell.path, &fake.addr, settings, &callbacks, &w,
                                     &error) == NULL);
        CHECK(g_error_matches(error, G_IO_ERROR, G_IO_ERROR_EXISTS));
        g_clear_error(&error);

        /* Freed, it's off the bus, and asks and shows nothing. */
        ts_search_provider_free(provider);
        {
            int states = w.states, holds = w.holds;
            char *f = found(&shell, TRUE, NULL, "laptop", FALSE);

            CHECK_STR(f, "(failed)");
            g_free(f);
            CHECK(!activate(&shell, "device:nLaptop2CNTRL"));
            CHECK(w.states == states && w.shown == 5 && w.holds == holds);
        }
    }
    if (shell.connection != NULL)
        g_object_unref(shell.connection);
    if (app != NULL)
        g_object_unref(app);
    fake_stop(&fake);
    test_bus_stop(bus);
    if (w.snapshot != NULL)
        ts_snapshot_free(w.snapshot);
    forget_shown(&w);
    ts_settings_free(settings);
    g_remove(path);
    g_rmdir(dir);
    g_free(path);
    g_free(dir);
out:
    g_free(address);
    g_free(shell.name);
    g_free(shell.path);
    return check_report(SUITE);
}
