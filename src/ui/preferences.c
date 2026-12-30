#include "ui/preferences.h"

#include <glib/gi18n.h>
#include <string.h>

#include "core/status.h"
#include "core/suggest.h"
#include "ui/files.h"
#include "ui/flatpak.h"
#include "ui/networks.h"
#include "ui/row-keys.h"

/* The dialog's rows, kept on it. */
typedef struct {
    TsWindow *window;
    TsSettings *settings;
    GtkWidget *tray_icon;
    GtkWidget *refresh;
    GtkWidget *notifications;
    GtkWidget *taildrop; /* its group, which the administrator's policy may hide */
    GtkWidget *auto_save;
    /* Exit node by network, on a page of its own, which the policy may hide, taking it out of the
     * dialog; kept meanwhile. */
    GtkWidget *networks_page;
    gboolean networks_page_added;
    GtkWidget *rules;       /* the group that says what the marks do, or why they don't */
    GtkWidget *exit_node;   /* the exit node for untrusted networks */
    GPtrArray *exit_node_ids; /* what its items choose, in their order: Automatic first */
    char *exit_nodes_shown; /* what it lists, so as to set its items only as they change */
    GtkWidget *wifi;        /* the groups of networks */
    GtkWidget *wired;
    GPtrArray *network_rows;
    char *networks_shown;   /* what they list */
    gboolean updating;      /* the page's rows are set from the settings, not by the user: a row's
                             * items replaced pick the first for a moment */
} Preferences;

static void preferences_free(gpointer data)
{
    Preferences *p = data;

    g_ptr_array_unref(p->exit_node_ids);
    g_free(p->exit_nodes_shown);
    g_ptr_array_unref(p->network_rows);
    g_free(p->networks_shown);
    g_object_unref(p->networks_page);
    g_free(p);
}

static Preferences *preferences_of(AdwDialog *dialog)
{
    return g_object_get_data(G_OBJECT(dialog), "preferences");
}

/*
 * A handler does nothing when its row shows what the settings hold: as the rows are set from them,
 * and as GLib runs a handler again, once it returns, for its row set back within it, as a change
 * that couldn't be kept is (GLib doesn't nest a notification in one of its kind, it starts the first
 * again). ts_files_set_auto_save does the same for saving files as they come.
 */
static void on_tray_icon_toggled(GObject *row, GParamSpec *pspec, gpointer data)
{
    AdwDialog *dialog = data;
    Preferences *p = preferences_of(dialog);
    gboolean shown = adw_switch_row_get_active(ADW_SWITCH_ROW(row));

    (void)pspec;
    if (shown == ts_settings_get_tray_icon(p->settings))
        return;
    ts_window_set_tray_icon(p->window, shown);
    ts_preferences_update(dialog);
}

static void on_notifications_toggled(GObject *row, GParamSpec *pspec, gpointer data)
{
    AdwDialog *dialog = data;
    Preferences *p = preferences_of(dialog);
    gboolean shown = adw_switch_row_get_active(ADW_SWITCH_ROW(row));

    (void)pspec;
    if (shown == ts_settings_get_notifications(p->settings))
        return;
    ts_window_set_notifications(p->window, shown);
    ts_preferences_update(dialog);
}

static void on_refresh_changed(GObject *row, GParamSpec *pspec, gpointer data)
{
    AdwDialog *dialog = data;
    Preferences *p = preferences_of(dialog);
    guint seconds = (guint)adw_spin_row_get_value(ADW_SPIN_ROW(row));

    (void)pspec;
    if (seconds == ts_settings_get_refresh_seconds(p->settings))
        return;
    ts_window_set_refresh_seconds(p->window, seconds);
    ts_preferences_update(dialog);
}

static void on_auto_save_toggled(GObject *row, GParamSpec *pspec, gpointer data)
{
    TsFiles *files = ts_window_get_files(preferences_of(data)->window);

    (void)pspec;
    if (files != NULL)
        ts_files_set_auto_save(files, adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
}

/* A network's row: its mark, by ts_trust, as its items are in that order. */
static void on_trust_changed(GObject *row, GParamSpec *pspec, gpointer data)
{
    AdwDialog *dialog = data;
    Preferences *p = preferences_of(dialog);
    guint selected = adw_combo_row_get_selected(ADW_COMBO_ROW(row));
    ts_trust trust = (ts_trust)selected;
    char *key;

    (void)pspec;
    if (p->updating || selected > TS_TRUST_UNTRUSTED ||
        trust == ts_settings_get_trust(p->settings, g_object_get_data(row, "key")))
        return;
    /* A copy: the window reads the policy again first, which sets the page's rows again. */
    key = g_strdup(g_object_get_data(row, "key"));
    ts_window_set_network_trust(p->window, key, trust);
    g_free(key);
    ts_preferences_update(dialog);
}

static void on_exit_node_changed(GObject *row, GParamSpec *pspec, gpointer data)
{
    AdwDialog *dialog = data;
    Preferences *p = preferences_of(dialog);
    guint selected = adw_combo_row_get_selected(ADW_COMBO_ROW(row));
    char *id;

    (void)pspec;
    if (p->updating || selected >= p->exit_node_ids->len)
        return;
    if (strcmp(g_ptr_array_index(p->exit_node_ids, selected),
               ts_settings_get_untrusted_exit_node(p->settings)) == 0)
        return;
    /* A copy: the window reads the policy again first, which lists the exit nodes again. */
    id = g_strdup(g_ptr_array_index(p->exit_node_ids, selected));
    ts_window_set_untrusted_exit_node(p->window, id);
    g_free(id);
    ts_preferences_update(dialog);
}

static GtkWidget *switch_row(AdwPreferencesGroup *group, const char *title, const char *subtitle,
                             GCallback handler, AdwDialog *dialog)
{
    GtkWidget *row = adw_switch_row_new();

    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
    g_signal_connect(row, "notify::active", handler, dialog);
    adw_preferences_group_add(group, row);
    return row;
}

static AdwPreferencesGroup *add_group(AdwPreferencesPage *page, const char *title)
{
    GtkWidget *group = adw_preferences_group_new();

    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), title);
    adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(group));
    return ADW_PREFERENCES_GROUP(group);
}

/* A row whose items are strings, the list searched by them. */
static GtkWidget *combo_row(const char *title)
{
    GtkWidget *row = adw_combo_row_new();
    GtkExpression *expression = gtk_property_expression_new(GTK_TYPE_STRING_OBJECT, NULL, "string");

    /* A network's name, from NetworkManager, is text, not markup: said first, as the title is
     * read as it's set. */
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_combo_row_set_expression(ADW_COMBO_ROW(row), expression); /* which takes its own */
    gtk_expression_unref(expression);
    return row;
}

/* The Networks page: what the marks do, the exit node for untrusted networks, and the networks,
 * which ts_preferences_update lists. */
static GtkWidget *networks_page(AdwDialog *dialog, Preferences *p)
{
    GtkWidget *page = adw_preferences_page_new();
    AdwPreferencesGroup *group;

    adw_preferences_page_set_title(ADW_PREFERENCES_PAGE(page), TS_PREFERENCES_NETWORKS);
    adw_preferences_page_set_icon_name(ADW_PREFERENCES_PAGE(page), "network-wireless-symbolic");
    group = add_group(ADW_PREFERENCES_PAGE(page), _("Exit Node by Network"));
    p->rules = GTK_WIDGET(group);
    p->exit_node = combo_row(TS_PREFERENCES_EXIT_NODE);
    adw_combo_row_set_enable_search(ADW_COMBO_ROW(p->exit_node), TRUE);
    g_signal_connect(p->exit_node, "notify::selected", G_CALLBACK(on_exit_node_changed), dialog);
    adw_preferences_group_add(group, p->exit_node);
    p->wifi = GTK_WIDGET(add_group(ADW_PREFERENCES_PAGE(page), _("Wi-Fi")));
    p->wired = GTK_WIDGET(add_group(ADW_PREFERENCES_PAGE(page), _("Wired")));
    return page;
}

AdwDialog *ts_preferences_new(TsWindow *window, TsSettings *settings)
{
    AdwDialog *dialog = adw_preferences_dialog_new();
    GtkWidget *page = adw_preferences_page_new();
    Preferences *p = g_new0(Preferences, 1);
    AdwPreferencesGroup *group;

    p->window = window;
    p->settings = settings;
    p->exit_node_ids = g_ptr_array_new_with_free_func(g_free);
    p->network_rows = g_ptr_array_new();
    g_object_set_data_full(G_OBJECT(dialog), "preferences", p, preferences_free);
    adw_dialog_set_title(dialog, TS_PREFERENCES_TITLE);

    group = add_group(ADW_PREFERENCES_PAGE(page), _("Window"));
    p->tray_icon = switch_row(group, _("Show the Icon in the Tray"),
                              _("While a tray shows it, closing the window leaves Tailspin running there"),
                              G_CALLBACK(on_tray_icon_toggled), dialog);
    p->refresh = adw_spin_row_new_with_range(TS_SETTINGS_REFRESH_MIN, TS_SETTINGS_REFRESH_MAX, 1);
    /* Its subtitle can quote tailscaled's error, which is text, not markup: said first, as the title
     * is read as it's set. */
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(p->refresh), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(p->refresh), _("Refresh Every"));
    /* Its subtitle, which says what it reads, follows tailscaled's event stream: see
     * ts_preferences_update. */
    g_signal_connect(p->refresh, "notify::value", G_CALLBACK(on_refresh_changed), dialog);
    adw_preferences_group_add(group, p->refresh);

    group = add_group(ADW_PREFERENCES_PAGE(page), _("Notifications"));
    p->notifications = switch_row(group, _("Show Notifications"), "",
                                  G_CALLBACK(on_notifications_toggled), dialog);

    group = add_group(ADW_PREFERENCES_PAGE(page), _("Taildrop"));
    p->taildrop = GTK_WIDGET(group);
    p->auto_save = switch_row(group, _("Save Received Files as They Come"), "",
                              G_CALLBACK(on_auto_save_toggled), dialog);
    /* The folder's name, from the disk, is text, not markup. */
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(p->auto_save), FALSE);

    adw_preferences_page_set_title(ADW_PREFERENCES_PAGE(page), _("General"));
    adw_preferences_page_set_icon_name(ADW_PREFERENCES_PAGE(page), "preferences-system-symbolic");
    adw_preferences_dialog_add(ADW_PREFERENCES_DIALOG(dialog), ADW_PREFERENCES_PAGE(page));
    p->networks_page = g_object_ref_sink(networks_page(dialog, p));
    ts_preferences_update(dialog);
    return dialog;
}

/* ---- The Networks page ---- */

/* An exit node the row offers: its label, and what choosing it keeps. */
typedef struct {
    char *label;
    const char *id;
} Choice;

static int compare_choices(gconstpointer a, gconstpointer b)
{
    const Choice *x = a, *y = b;
    char *fx = g_utf8_casefold(x->label, -1), *fy = g_utf8_casefold(y->label, -1);
    int order = g_utf8_collate(fx, fy);

    g_free(fx);
    g_free(fy);
    return order;
}

/* Adds an exit node to choices: its name, or Mullvad's city and country before it, with whether
 * it's offline. */
static void add_choice(GArray *choices, const ts_peer *node)
{
    Choice c = {NULL, node->id};
    /* Translators: after an exit node's name, in a list to choose from. */
    const char *offline = node->online ? "" : _(" (offline)");

    if (node->location.city[0] != '\0' && node->location.country[0] != '\0')
        /* Translators: Mullvad's exit node, by city and country, then its name and " (offline)". */
        c.label = g_strdup_printf(_("%s, %s: %s%s"), node->location.city, node->location.country,
                                  node->name, offline);
    else
        c.label = g_strdup_printf("%s%s", node->name, offline);
    g_array_append_val(choices, c);
}

/*
 * Lists the exit nodes to choose for untrusted networks, as the window last read them: Automatic,
 * then the tailnet's own by name, then Mullvad's by city; the one chosen, if they don't list it,
 * as one not in this tailnet, or by its ID before a read that worked. Sets the row's items only as
 * they change, as setting them closes its list while it's open.
 */
static void update_exit_node(Preferences *p)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(p->window);
    const char *chosen = ts_settings_get_untrusted_exit_node(p->settings);
    GArray *own = g_array_new(FALSE, FALSE, sizeof(Choice));
    GArray *mullvad = g_array_new(FALSE, FALSE, sizeof(Choice));
    GtkStringList *labels = gtk_string_list_new(NULL);
    GString *shape = g_string_new(NULL);
    guint selected = 0;

    g_ptr_array_set_size(p->exit_node_ids, 0);
    g_ptr_array_add(p->exit_node_ids, g_strdup(TS_AUTO_EXIT_NODE));
    gtk_string_list_append(labels, _("Automatic"));
    if (snapshot != NULL && snapshot->ok) {
        const ts_status *status = &snapshot->status;

        for (size_t i = 0; i < status->n_peers; i++) {
            /* An ID listed twice is offered once, as the device the sidebar shows. */
            if (status->peers[i].exit_node_option && !ts_peer_is_mullvad(&status->peers[i]) &&
                ts_status_lists_first(status, &status->peers[i]))
                add_choice(own, &status->peers[i]);
        }
        for (size_t i = 0; i < status->n_mullvad; i++) {
            if (ts_status_lists_first(status, &status->mullvad[i]))
                add_choice(mullvad, &status->mullvad[i]);
        }
    }
    g_array_sort(own, compare_choices);
    g_array_sort(mullvad, compare_choices);
    g_array_append_vals(own, mullvad->data, mullvad->len);
    for (guint i = 0; i < own->len; i++) {
        Choice *c = &g_array_index(own, Choice, i);

        if (strcmp(c->id, chosen) == 0)
            selected = p->exit_node_ids->len;
        g_ptr_array_add(p->exit_node_ids, g_strdup(c->id));
        gtk_string_list_append(labels, c->label);
        g_free(c->label);
    }
    if (selected == 0 && !ts_is_auto_exit_node(chosen)) {
        /* Not listed: not in this tailnet, as the window read it, or, before a read that worked,
         * Tailspin can't tell yet. */
        char *label = snapshot != NULL && snapshot->ok ? g_strdup(_("An exit node not in this tailnet"))
                                                       /* Translators: %s is its ID. */
                                                       : g_strdup_printf(_("Exit node %s"), chosen);

        selected = p->exit_node_ids->len;
        g_ptr_array_add(p->exit_node_ids, g_strdup(chosen));
        gtk_string_list_append(labels, label);
        g_free(label);
    }
    /* Each ID and label after its length, as a peer's name or the ID from the settings file may
     * hold anything. */
    for (guint i = 0; i < p->exit_node_ids->len; i++) {
        const char *id = g_ptr_array_index(p->exit_node_ids, i);
        const char *label = gtk_string_list_get_string(labels, i);

        ts_row_key_add(shape, id);
        ts_row_key_add(shape, label);
    }
    if (g_strcmp0(shape->str, p->exit_nodes_shown) != 0) {
        g_free(p->exit_nodes_shown);
        p->exit_nodes_shown = g_string_free(g_steal_pointer(&shape), FALSE);
        adw_combo_row_set_model(ADW_COMBO_ROW(p->exit_node), G_LIST_MODEL(labels));
    }
    if (adw_combo_row_get_selected(ADW_COMBO_ROW(p->exit_node)) != selected)
        adw_combo_row_set_selected(ADW_COMBO_ROW(p->exit_node), selected);
    if (shape != NULL)
        g_string_free(shape, TRUE);
    g_object_unref(labels);
    g_array_unref(mullvad);
    g_array_unref(own);
}

/* A network's row: its name, with whether the computer is on it, or NetworkManager has no
 * connection for it, and its mark. */
static GtkWidget *network_row(AdwDialog *dialog, const TsNetwork *network, gboolean current)
{
    const char *const marks[] = {TS_PREFERENCES_NO_RULE, TS_PREFERENCES_TRUSTED,
                                 TS_PREFERENCES_UNTRUSTED, NULL};
    GtkWidget *row = combo_row(network->name);
    GtkStringList *items = gtk_string_list_new(marks);

    adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(items));
    g_object_unref(items);
    if (current)
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), _("Connected now"));
    else if (!network->saved)
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), _("NetworkManager has no connection for it"));
    g_object_set_data_full(G_OBJECT(row), "key", g_strdup(network->key), g_free);
    g_signal_connect(row, "notify::selected", G_CALLBACK(on_trust_changed), dialog);
    return row;
}

/* Lists the networks again, as they change: rows of their own, Wi-Fi and wired apart. */
static void update_network_rows(AdwDialog *dialog, Preferences *p, TsNetworks *networks)
{
    GPtrArray *list = networks != NULL ? ts_networks_get_list(networks) : NULL;
    const char *current = networks != NULL ? ts_networks_get_current(networks) : NULL;
    GString *shape = g_string_new(NULL);
    gboolean wifi = FALSE, wired = FALSE;

    for (guint i = 0; list != NULL && i < list->len; i++) {
        const TsNetwork *n = g_ptr_array_index(list, i);

        /* Each string after its length, as a network's name may hold anything. */
        ts_row_key_add(shape, n->key);
        ts_row_key_add(shape, n->name);
        g_string_append_printf(shape, "%d %d %d ", (int)n->kind, n->saved,
                               g_strcmp0(n->key, current) == 0);
    }
    if (g_strcmp0(shape->str, p->networks_shown) != 0) {
        for (guint i = 0; i < p->network_rows->len; i++) {
            GtkWidget *row = g_ptr_array_index(p->network_rows, i);

            adw_preferences_group_remove(ADW_PREFERENCES_GROUP(gtk_widget_get_ancestor(
                                             row, ADW_TYPE_PREFERENCES_GROUP)),
                                         row);
        }
        g_ptr_array_set_size(p->network_rows, 0);
        for (guint i = 0; list != NULL && i < list->len; i++) {
            const TsNetwork *n = g_ptr_array_index(list, i);
            GtkWidget *row = network_row(dialog, n, g_strcmp0(n->key, current) == 0);

            adw_preferences_group_add(
                ADW_PREFERENCES_GROUP(n->kind == TS_NETWORK_WIFI ? p->wifi : p->wired), row);
            g_ptr_array_add(p->network_rows, row);
        }
        g_free(p->networks_shown);
        p->networks_shown = g_string_free(g_steal_pointer(&shape), FALSE);
    }
    if (shape != NULL)
        g_string_free(shape, TRUE);
    for (guint i = 0; i < p->network_rows->len; i++) {
        GtkWidget *row = g_ptr_array_index(p->network_rows, i);
        ts_trust trust = ts_settings_get_trust(p->settings, g_object_get_data(G_OBJECT(row), "key"));

        if (adw_combo_row_get_selected(ADW_COMBO_ROW(row)) != (guint)trust)
            adw_combo_row_set_selected(ADW_COMBO_ROW(row), (guint)trust);
        if (gtk_widget_get_ancestor(row, ADW_TYPE_PREFERENCES_GROUP) == p->wifi)
            wifi = TRUE;
        else
            wired = TRUE;
    }
    gtk_widget_set_visible(p->wifi, wifi);
    gtk_widget_set_visible(p->wired, wired);
}

/* why, a reason that starts as a sentence does, as it goes in the middle of one: its first letter
 * in lower case, if it's UTF-8. g_free'd. */
static char *mid_sentence(const char *why)
{
    char first[6];
    int n;

    if (why[0] == '\0' || !g_utf8_validate(why, -1, NULL))
        return g_strdup(why);
    n = g_unichar_to_utf8(g_unichar_tolower(g_utf8_get_char(why)), first);
    return g_strdup_printf("%.*s%s", n, first, g_utf8_next_char(why));
}

/* What the marks do, or why they don't: NetworkManager isn't there, or a policy keeps them from
 * changing the exit node, or locks them. */
static char *rules_description(Preferences *p, TsNetworks *networks)
{
    ts_item_state exit_nodes = ts_window_get_item_state(p->window, TS_POLICY_EXIT_NODES);
    const char *why = ts_window_get_item_reason(p->window, TS_POLICY_EXIT_NODES);
    const char *locked = ts_window_get_item_reason(p->window, TS_POLICY_TRUSTED_NETWORKS);
    char *reason = why != NULL ? mid_sentence(why) : NULL;
    GString *text = g_string_new(_("As this computer joins a network you don't trust, Tailspin "
                                   "turns on the exit node below; as it joins one you trust, it "
                                   "turns the exit node off. An exit node you choose meanwhile "
                                   "stays till the network changes."));

    if (networks == NULL || !ts_networks_has_manager(networks))
        g_string_append(text, _("\n\nNetworkManager isn't running, or Tailspin can't reach it, so "
                                "it can't tell which network this computer is on."));
    /* Why is "Chosen by tailscaled's system policy (KEY)" or "Locked by this computer's
     * administrator", or another lock's reason, as ts_policy_lock_reason gives it. */
    if (exit_nodes == TS_ITEM_ENFORCED && reason != NULL)
        /* Translators: why, lower-cased first, as "chosen by tailscaled's system policy (…)". */
        g_string_append_printf(text, _("\n\nThe exit node is %s, so no mark changes it."), reason);
    else if (exit_nodes == TS_ITEM_LOCKED && reason != NULL)
        /* Translators: why, lower-cased first, as "locked by this computer's administrator". */
        g_string_append_printf(text, _("\n\nChoosing exit nodes is %s, so no mark changes the "
                                       "exit node."),
                               reason);
    else if (exit_nodes != TS_ITEM_SHOWN)
        g_string_append(text, _("\n\nChoosing exit nodes is hidden by this computer's "
                                "administrator, so no mark changes the exit node."));
    if (locked != NULL)
        /* Translators: a lock's reason, as a sentence after the others. */
        g_string_append_printf(text, _("\n\n%s."), locked);
    g_free(reason);
    return g_string_free(text, FALSE);
}

static void update_networks(AdwDialog *dialog, Preferences *p)
{
    TsNetworks *networks = ts_window_get_networks(p->window);
    ts_item_state state = ts_window_get_item_state(p->window, TS_POLICY_TRUSTED_NETWORKS);
    gboolean can_change = networks != NULL && state == TS_ITEM_SHOWN;
    char *description = rules_description(p, networks);

    if ((state != TS_ITEM_HIDDEN) != p->networks_page_added) {
        p->networks_page_added = state != TS_ITEM_HIDDEN;
        if (p->networks_page_added)
            adw_preferences_dialog_add(ADW_PREFERENCES_DIALOG(dialog),
                                       ADW_PREFERENCES_PAGE(p->networks_page));
        else
            adw_preferences_dialog_remove(ADW_PREFERENCES_DIALOG(dialog),
                                          ADW_PREFERENCES_PAGE(p->networks_page));
    }
    adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(p->rules), description);
    p->updating = TRUE;
    update_exit_node(p);
    update_network_rows(dialog, p, networks);
    p->updating = FALSE;
    gtk_widget_set_sensitive(p->exit_node, can_change);
    for (guint i = 0; i < p->network_rows->len; i++)
        gtk_widget_set_sensitive(g_ptr_array_index(p->network_rows, i), can_change);
    g_free(description);
}

/* What Refresh Every reads: while tailscaled's event stream is up, only what it doesn't send as it
 * changes; else everything, and why. */
static void update_refresh(Preferences *p)
{
    const char *why = NULL;
    char *subtitle;

    if (ts_window_is_live(p->window, &why))
        subtitle = g_strdup(_("Seconds between readings of what Tailscale doesn't send as it "
                              "changes: each device's connection and traffic, and what this "
                              "device shares"));
    else if (why != NULL)
        /* Translators: %s says why tailscaled's event stream is down. */
        subtitle = g_strdup_printf(_("Seconds between readings of Tailscale's state. %s"), why);
    else
        subtitle = g_strdup(_("Seconds between readings of Tailscale's state"));
    adw_action_row_set_subtitle(ADW_ACTION_ROW(p->refresh), subtitle);
    g_free(subtitle);
}

void ts_preferences_update(AdwDialog *dialog)
{
    Preferences *p = preferences_of(dialog);
    TsFiles *files = ts_window_get_files(p->window);
    const char *folder = files != NULL ? ts_files_get_receive_folder(files) : NULL;
    char *where = folder != NULL ? ts_flatpak_display_name(folder) : g_strdup(_("Into a folder you choose"));
    ts_item_state taildrop = ts_window_get_item_state(p->window, TS_POLICY_TAILDROP);
    const char *locked = ts_window_get_item_reason(p->window, TS_POLICY_TAILDROP);

    adw_switch_row_set_active(ADW_SWITCH_ROW(p->tray_icon), ts_settings_get_tray_icon(p->settings));
    adw_switch_row_set_active(ADW_SWITCH_ROW(p->notifications),
                              ts_settings_get_notifications(p->settings));
    adw_action_row_set_subtitle(ADW_ACTION_ROW(p->notifications),
                                ts_window_tells_of_files(p->window)
                                    ? _("When another app or tailscaled connects or disconnects, a "
                                        "login is needed again, or a network's mark turns the exit "
                                        "node on or off, while no Tailspin window is active; and "
                                        "when files come, or a device you watch changes, while the "
                                        "full window isn't")
                                    : _("When another app or tailscaled connects or disconnects, a "
                                        "login is needed again, or a network's mark turns the exit "
                                        "node on or off, while no Tailspin window is active; and "
                                        "when a device you watch changes, while the full window "
                                        "isn't"));
    /* Set only when it changed, as setting it rewrites what the user may be typing in it. */
    if (adw_spin_row_get_value(ADW_SPIN_ROW(p->refresh)) != ts_settings_get_refresh_seconds(p->settings))
        adw_spin_row_set_value(ADW_SPIN_ROW(p->refresh), ts_settings_get_refresh_seconds(p->settings));
    update_refresh(p);
    adw_switch_row_set_active(ADW_SWITCH_ROW(p->auto_save), files != NULL && ts_files_get_auto_save(files));
    adw_action_row_set_subtitle(ADW_ACTION_ROW(p->auto_save), locked != NULL ? locked : where);
    gtk_widget_set_sensitive(p->auto_save, files != NULL && taildrop == TS_ITEM_SHOWN);
    gtk_widget_set_visible(p->taildrop, taildrop != TS_ITEM_HIDDEN);
    g_free(where);
    update_networks(dialog, p);
}
