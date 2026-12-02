#include "ui/search-provider.h"

#include <glib/gi18n.h>
#include <stdlib.h>
#include <string.h>

#include "core/ipnbus.h"
#include "core/sidebar.h"
#include "core/suggest.h"
#include "ui/search.h"

/* A result's ID: a device's, by its stable ID, "" for this device; a service's, by its name; and,
 * before either, the one that copies its address. */
#define DEVICE "device:"
#define SERVICE "service:"
#define COPY "copy:"
/* The fewest characters, spaces aside, that find anything: one finds nearly every device, as
 * their addresses start alike, the IPv6 ones with fd7a:115c:a1e0 and the IPv4 ones with 100, so
 * that typing an app's first letter would list them all. */
#define FEWEST_CHARACTERS 2

static const char introspection_xml[] =
    "<node>"
    "  <interface name='org.gnome.Shell.SearchProvider2'>"
    "    <method name='GetInitialResultSet'>"
    "      <arg name='terms' type='as' direction='in'/>"
    "      <arg name='results' type='as' direction='out'/>"
    "    </method>"
    "    <method name='GetSubsearchResultSet'>"
    "      <arg name='previous_results' type='as' direction='in'/>"
    "      <arg name='terms' type='as' direction='in'/>"
    "      <arg name='results' type='as' direction='out'/>"
    "    </method>"
    "    <method name='GetResultMetas'>"
    "      <arg name='identifiers' type='as' direction='in'/>"
    "      <arg name='metas' type='aa{sv}' direction='out'/>"
    "    </method>"
    "    <method name='ActivateResult'>"
    "      <arg name='identifier' type='s' direction='in'/>"
    "      <arg name='terms' type='as' direction='in'/>"
    "      <arg name='timestamp' type='u' direction='in'/>"
    "    </method>"
    "    <method name='LaunchSearch'>"
    "      <arg name='terms' type='as' direction='in'/>"
    "      <arg name='timestamp' type='u' direction='in'/>"
    "    </method>"
    "  </interface>"
    "</node>";

/* A result, as the desktop shows it. */
typedef struct {
    char *id;
    char *name;
    char *description; /* the addresses, or the one it copies */
    const char *icon;  /* by its name in the icon theme */
    char *copy;        /* the address it copies, or NULL */
} Result;

/* A search that waits for the provider's read of tailscaled's state, without a window. */
typedef struct {
    GDBusMethodInvocation *invocation;
    char **terms;
} Waiting;

struct _TsSearchProvider {
    GDBusConnection *connection;
    guint registration;
    ts_localapi_addr addr;
    TsSettings *settings;
    TsSearchProviderCallbacks callbacks;
    gpointer data;
    /* The results found since the search's first words, by ID, which their metas are told from,
     * as they were found, though the device or service is gone by then. */
    GHashTable *found;
    /* Without a window: what the provider read of tailscaled's state last, or NULL; whether it
     * reads it now, and the searches that wait for that read, Waiting. */
    TsSnapshot *snapshot;
    gboolean reading;
    GQueue waiting;
    GCancellable *cancellable;
};

static void result_free(gpointer data)
{
    Result *result = data;

    g_free(result->id);
    g_free(result->name);
    g_free(result->description);
    g_free(result->copy);
    g_free(result);
}

/* The address a result copies: the first IPv4 one, as This Device in the tray copies, else the
 * first; NULL for none. */
static const char *address_to_copy(char *const *addresses, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (strchr(addresses[i], '.') != NULL)
            return addresses[i];
    }
    return n > 0 ? addresses[0] : NULL;
}

/* Adds the result of a device or service whose ID is id, which it takes, and the one that copies
 * its address, unless one of that ID is there already, as a status may list a device twice. */
static void add_result(GPtrArray *results, GHashTable *ids, char *id, const char *name,
                       char *const *addresses, size_t n, const char *icon)
{
    const char *copy = address_to_copy(addresses, n);
    GString *description = g_string_new(NULL);
    Result *result;

    if (g_hash_table_contains(ids, id)) {
        g_free(id);
        g_string_free(description, TRUE);
        return;
    }
    for (size_t i = 0; i < n; i++)
        g_string_append_printf(description, "%s%s", i > 0 ? ", " : "", addresses[i]);
    result = g_new0(Result, 1);
    result->id = id;
    result->name = g_strdup(name);
    result->description = g_string_free(description, FALSE);
    result->icon = icon;
    g_hash_table_add(ids, result->id);
    g_ptr_array_add(results, result);
    if (copy == NULL)
        return;
    result = g_new0(Result, 1);
    result->id = g_strconcat(COPY, id, NULL);
    /* Translators: a result of GNOME's search, under a device's, which copies its address. */
    result->name = g_strdup(_("Copy Address"));
    result->description = g_strdup(copy);
    result->icon = "edit-copy-symbolic";
    result->copy = g_strdup(copy);
    g_ptr_array_add(results, result);
}

/* Whether the words typed, text, have enough characters to find anything: counted as typed, as
 * folding splits some characters in several, as é in e and its accent, or a Hangul syllable in its
 * letters. */
static gboolean long_enough(const char *text)
{
    glong n = 0;

    for (const char *p = text; *p != '\0' && n < FEWEST_CHARACTERS; p = g_utf8_next_char(p)) {
        if (!g_unichar_isspace(g_utf8_get_char(p)))
            n++;
    }
    return n >= FEWEST_CHARACTERS;
}

/* Whether a read of tailscaled's state lists devices to find: one that worked, while connected, with
 * this device's details, as the window lists them only then. */
static gboolean lists_devices(const TsSnapshot *snapshot)
{
    return snapshot != NULL && snapshot->ok &&
           snapshot->status.backend_state == TS_BACKEND_RUNNING && snapshot->status.have_self;
}

/*
 * The devices and services a folded query finds in state, as the sidebar's search finds them and
 * lists them, the pinned first, each followed by the result that copies its address: Result
 * pointers, which the array frees. The sidebar's rows for the Automatic choice, Mullvad's exit
 * nodes, Web Sharing and File Sharing lead to pages that are neither, and aren't found.
 */
static GPtrArray *find(const TsSearchState *state, const char *query)
{
    GPtrArray *results = g_ptr_array_new_with_free_func(result_free);
    const TsSnapshot *snapshot = state->snapshot;
    const ts_status *status;
    const ts_services *services;
    const ts_peer *recommended;
    ts_sidebar_entry *entries;
    ts_group *groups;
    size_t cap, n, n_groups, *places, *order, *row_groups;
    GHashTable *ids;

    if (!lists_devices(snapshot))
        return results;
    status = &snapshot->status;
    services = &snapshot->services;
    recommended = ts_suggestion_find(&snapshot->suggestion, status);
    cap = status->n_peers + services->n_services + TS_SIDEBAR_EXTRA_ROWS;
    entries = g_new(ts_sidebar_entry, cap);
    places = g_new(size_t, cap);
    order = g_new(size_t, cap);
    row_groups = g_new(size_t, cap);
    groups = g_new(ts_group, MAX(status->n_peers, 1));
    n = ts_sidebar_build(status, services, &state->pins,
                         recommended != NULL ? recommended->id : NULL, FALSE, entries, cap);
    /* The devices by the person who owns each, as the sidebar lists them. */
    n_groups = ts_sidebar_groups(status, groups, status->n_peers);
    ts_sidebar_group_rows(status, groups, n_groups, entries, n, row_groups);
    ts_sidebar_search_order(entries, n, places);
    for (size_t i = 0; i < n; i++)
        order[i] = SIZE_MAX;
    for (size_t i = 0; i < n; i++) {
        if (places[i] < n)
            order[places[i]] = i;
    }
    ids = g_hash_table_new(g_str_hash, g_str_equal);
    for (size_t k = 0; k < n; k++) {
        const ts_sidebar_entry *entry = order[k] != SIZE_MAX ? &entries[order[k]] : NULL;
        char *text;

        if (entry == NULL || entry->peer == TS_SIDEBAR_AUTOMATIC ||
            entry->peer == TS_SIDEBAR_MULLVAD || entry->peer == TS_SIDEBAR_SHARING ||
            entry->peer == TS_SIDEBAR_FILE_SHARING)
            continue;
        if (entry->peer == TS_SIDEBAR_SERVICE) {
            const ts_service *service = &services->services[entry->service];
            char *dns_name = ts_service_dns_name(service, status->magic_dns_suffix);

            text = ts_search_service_text(service, dns_name);
            free(dns_name);
            if (ts_search_matches(text, query))
                add_result(results, ids, g_strconcat(SERVICE, service->name, NULL),
                           service->label, service->addrs, service->n_addrs,
                           TS_SEARCH_SERVICE_ICON);
        } else {
            gboolean is_self = entry->peer == TS_SIDEBAR_SELF;
            const ts_peer *peer = ts_search_row_device(status, entry);

            if (!state->show_offline && entry->section == TS_SECTION_OFFLINE)
                continue;
            text = ts_search_text(peer);
            if (ts_search_matches(text, query))
                add_result(results, ids, g_strconcat(DEVICE, is_self ? "" : peer->id, NULL),
                           peer->name, peer->ips, peer->n_ips,
                           ts_search_device_icon(peer, is_self));
        }
        g_free(text);
    }
    g_hash_table_unref(ids);
    g_free(groups);
    g_free(row_groups);
    g_free(order);
    g_free(places);
    g_free(entries);
    return results;
}

/* What the provider read itself to search, without a window, as the settings list it. */
static void own_state(TsSearchProvider *provider, TsSearchState *state)
{
    const TsSnapshot *snapshot = provider->snapshot;
    char *account = snapshot != NULL ? ts_pins_account(&snapshot->status, &snapshot->prefs) : NULL;

    state->snapshot = snapshot;
    state->pins = (ts_pins){NULL, 0};
    state->show_offline = TRUE;
    if (provider->settings != NULL) {
        if (account != NULL) {
            state->pins.pinned = ts_settings_get_pins(provider->settings, account);
            state->pins.n = g_strv_length((char **)state->pins.pinned);
        }
        state->show_offline = ts_settings_get_show_offline(provider->settings);
    }
    free(account);
}

/* Answers a search for terms with the IDs of what it finds in state, kept for their metas. */
static void answer(TsSearchProvider *provider, GDBusMethodInvocation *invocation,
                   const TsSearchState *state, char **terms)
{
    char *text = g_strjoinv(" ", terms);
    char *query = ts_search_fold(text);
    GPtrArray *results = long_enough(text) ? find(state, query)
                                           : g_ptr_array_new_with_free_func(result_free);
    GVariantBuilder ids;

    g_variant_builder_init(&ids, G_VARIANT_TYPE("as"));
    for (guint i = 0; i < results->len; i++) {
        Result *result = g_ptr_array_index(results, i);

        g_variant_builder_add(&ids, "s", result->id);
        /* Freeing the one there before, of the same ID, its key with it. */
        g_hash_table_replace(provider->found, result->id, result);
    }
    g_ptr_array_set_free_func(results, NULL);
    g_ptr_array_unref(results);
    g_free(query);
    g_free(text);
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(as)", &ids));
    provider->callbacks.release(provider->data);
}

/* Answers each search that waited for the read, with what it read, or what the window shows, as
 * one may have opened meanwhile. */
static void on_read(GObject *source, GAsyncResult *result, gpointer data)
{
    TsSnapshot *snapshot = ts_client_fetch_finish(result);
    TsSearchProvider *provider = data;
    Waiting *waiting;

    (void)source;
    if (snapshot == NULL) /* cancelled, as the provider went */
        return;
    provider->reading = FALSE;
    if (provider->snapshot != NULL)
        ts_snapshot_free(provider->snapshot);
    provider->snapshot = snapshot;
    while ((waiting = g_queue_pop_head(&provider->waiting)) != NULL) {
        TsSearchState state = {NULL, {NULL, 0}, FALSE};

        if (!provider->callbacks.state(&state, provider->data))
            own_state(provider, &state);
        answer(provider, waiting->invocation, &state, waiting->terms);
        g_object_unref(waiting->invocation);
        g_strfreev(waiting->terms);
        g_free(waiting);
    }
}

/*
 * A search for terms, which it takes: a new search's, first, or one that narrows the last, whose
 * results are found again, as tailscaled's state may have changed since. Without a window, a new
 * search reads tailscaled's state, for the searches that narrow it too, unless that read lists no
 * devices, as when it failed or tailscaled wasn't connected yet: they read it again, as tailscaled
 * may be by then. Those that come while it reads wait for it.
 */
static void search(TsSearchProvider *provider, GDBusMethodInvocation *invocation, char **terms,
                   gboolean first)
{
    TsSearchState state = {NULL, {NULL, 0}, FALSE};
    gboolean window;
    Waiting *waiting;

    provider->callbacks.hold(provider->data);
    if (first)
        g_hash_table_remove_all(provider->found);
    window = provider->callbacks.state(&state, provider->data);
    /* What it read is no longer what Tailspin shows, once a window shows it. */
    if (window && !provider->reading)
        g_clear_pointer(&provider->snapshot, ts_snapshot_free);
    if (window || (!first && !provider->reading && lists_devices(provider->snapshot))) {
        if (!window)
            own_state(provider, &state);
        answer(provider, invocation, &state, terms);
        g_strfreev(terms);
        return;
    }
    waiting = g_new(Waiting, 1);
    waiting->invocation = g_object_ref(invocation);
    waiting->terms = terms;
    g_queue_push_tail(&provider->waiting, waiting);
    if (!provider->reading) {
        provider->reading = TRUE;
        /* The prefs name the account its pins are kept for. Not the exit node tailscaled
         * recommends, which it logs a line for each time it's asked (see ts_suggestion_due), and a
         * search may come at each key: the one the window lists first among the exit nodes isn't
         * then, nor one of Mullvad's it lists only while it's recommended. */
        ts_client_fetch_some_async(&provider->addr, TS_READ_PREFS | TS_READ_SERVICES, NULL,
                                   provider->cancellable, on_read, provider);
    }
}

static GVariant *meta(const Result *result)
{
    GIcon *icon = g_themed_icon_new(result->icon);
    GVariant *serialized = g_icon_serialize(icon);
    GVariantBuilder builder;

    g_variant_builder_init(&builder, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&builder, "{sv}", "id", g_variant_new_string(result->id));
    g_variant_builder_add(&builder, "{sv}", "name", g_variant_new_string(result->name));
    g_variant_builder_add(&builder, "{sv}", "description",
                          g_variant_new_string(result->description));
    if (serialized != NULL) {
        g_variant_builder_add(&builder, "{sv}", "icon", serialized);
        g_variant_unref(serialized);
    }
    /* GNOME Shell copies it itself as the result is chosen. */
    if (result->copy != NULL)
        g_variant_builder_add(&builder, "{sv}", "clipboardText",
                              g_variant_new_string(result->copy));
    g_object_unref(icon);
    return g_variant_builder_end(&builder);
}

/* The metas of the results with these IDs, which the search found; those it didn't find are left
 * out. */
static GVariant *metas(TsSearchProvider *provider, char **ids)
{
    GVariantBuilder builder;

    g_variant_builder_init(&builder, G_VARIANT_TYPE("aa{sv}"));
    for (size_t i = 0; ids[i] != NULL; i++) {
        const Result *result = g_hash_table_lookup(provider->found, ids[i]);

        if (result != NULL)
            g_variant_builder_add_value(&builder, meta(result));
    }
    return g_variant_new("(aa{sv})", &builder);
}

/* Shows the page of the result with this ID; one that copies has nothing to show, as GNOME Shell
 * copies its address itself. */
static void activate(TsSearchProvider *provider, const char *id)
{
    if (g_str_has_prefix(id, DEVICE))
        provider->callbacks.show_device(id + strlen(DEVICE), provider->data);
    else if (g_str_has_prefix(id, SERVICE))
        provider->callbacks.show_service(id + strlen(SERVICE), provider->data);
}

static void on_method_call(GDBusConnection *connection, const char *sender,
                           const char *object_path, const char *interface_name,
                           const char *method_name, GVariant *parameters,
                           GDBusMethodInvocation *invocation, gpointer data)
{
    TsSearchProvider *provider = data;
    char **terms, **ids;
    const char *id;
    guint32 timestamp;

    (void)connection;
    (void)sender;
    (void)object_path;
    (void)interface_name;
    if (strcmp(method_name, "GetInitialResultSet") == 0) {
        g_variant_get(parameters, "(^as)", &terms);
        search(provider, invocation, terms, TRUE);
        return;
    }
    if (strcmp(method_name, "GetSubsearchResultSet") == 0) {
        g_variant_get(parameters, "(^a&s^as)", &ids, &terms);
        g_free(ids);
        search(provider, invocation, terms, FALSE);
        return;
    }
    provider->callbacks.hold(provider->data);
    if (strcmp(method_name, "GetResultMetas") == 0) {
        g_variant_get(parameters, "(^a&s)", &ids);
        g_dbus_method_invocation_return_value(invocation, metas(provider, ids));
        g_free(ids);
    } else if (strcmp(method_name, "ActivateResult") == 0) {
        g_variant_get(parameters, "(&s^a&su)", &id, &terms, &timestamp);
        /* Answers first, as the window the page shows in may keep the main loop busy. */
        g_dbus_method_invocation_return_value(invocation, NULL);
        activate(provider, id);
        g_free(terms);
    } else if (strcmp(method_name, "LaunchSearch") == 0) {
        char *text;

        g_variant_get(parameters, "(^asu)", &terms, &timestamp);
        text = g_strjoinv(" ", terms);
        g_dbus_method_invocation_return_value(invocation, NULL);
        provider->callbacks.search(text, provider->data);
        g_free(text);
        g_strfreev(terms);
    }
    provider->callbacks.release(provider->data);
}

TsSearchProvider *ts_search_provider_new(GDBusConnection *connection, const char *path,
                                         const ts_localapi_addr *addr, TsSettings *settings,
                                         const TsSearchProviderCallbacks *callbacks,
                                         gpointer data, GError **error)
{
    static const GDBusInterfaceVTable vtable = {on_method_call, NULL, NULL, {0}};
    GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(introspection_xml, NULL);
    TsSearchProvider *provider = g_new0(TsSearchProvider, 1);

    provider->connection = g_object_ref(connection);
    provider->addr = *addr;
    provider->settings = settings;
    provider->callbacks = *callbacks;
    provider->data = data;
    provider->found = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, result_free);
    g_queue_init(&provider->waiting);
    provider->cancellable = g_cancellable_new();
    provider->registration = g_dbus_connection_register_object(
        connection, path, info->interfaces[0], &vtable, provider, NULL, error);
    g_dbus_node_info_unref(info);
    if (provider->registration == 0) {
        ts_search_provider_free(provider);
        return NULL;
    }
    return provider;
}

void ts_search_provider_free(TsSearchProvider *provider)
{
    Waiting *waiting;

    if (provider == NULL)
        return;
    if (provider->registration != 0)
        g_dbus_connection_unregister_object(provider->connection, provider->registration);
    g_cancellable_cancel(provider->cancellable);
    g_object_unref(provider->cancellable);
    while ((waiting = g_queue_pop_head(&provider->waiting)) != NULL) {
        g_dbus_method_invocation_return_error_literal(waiting->invocation, G_DBUS_ERROR,
                                                      G_DBUS_ERROR_FAILED,
                                                      "Tailspin quit before it could search");
        provider->callbacks.release(provider->data);
        g_object_unref(waiting->invocation);
        g_strfreev(waiting->terms);
        g_free(waiting);
    }
    if (provider->snapshot != NULL)
        ts_snapshot_free(provider->snapshot);
    g_hash_table_unref(provider->found);
    g_object_unref(provider->connection);
    g_free(provider);
}
