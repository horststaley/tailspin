#include "ui/peer-page.h"

#include <adwaita.h>
#include <string.h>

#include "core/format.h"

/* Rows of one group that are rebuilt together when their contents change. */
typedef struct {
    AdwPreferencesGroup *group;
    GPtrArray *rows; /* owned by the group */
    char *key;       /* the contents shown */
} RowList;

struct _TsPeerPage {
    TsWindow *window;
    GtkWidget *scroller;
    GtkWidget *title;
    GtkWidget *dns_box;
    GtkWidget *dns_name;
    RowList addresses;

    AdwPreferencesGroup *settings;
    GtkWidget *exit_node_row;
    GtkWidget *exit_node_value;
    GtkWidget *exit_node_arrow;
    char *exit_node_id; /* the peer the exit node row leads to, or NULL */
    GtkWidget *advertise_exit;
    GtkWidget *allow_lan;
    GtkWidget *accept_routes;
    GtkWidget *accept_dns;

    AdwPreferencesGroup *exit_group;
    GtkWidget *use_exit;

    AdwPreferencesGroup *details;
    GtkWidget *online;
    GtkWidget *os;
    GtkWidget *owner_row;
    GtkWidget *owner;
    GtkWidget *connection;
    GtkWidget *created;
    GtkWidget *last_seen_row;
    GtkWidget *last_seen;
    GtkWidget *handshake;
    GtkWidget *received;
    GtkWidget *sent;

    RowList routes;
    RowList health;

    char *peer_id; /* "" for this device; NULL before the first update */
};

static void row_list_init(RowList *list, AdwPreferencesGroup *group)
{
    list->group = group;
    list->rows = g_ptr_array_new();
    list->key = NULL;
}

/* Joins the items into a key; FALSE if the list already shows them. */
static gboolean row_list_needs_rebuild(RowList *list, char *const *items, size_t n)
{
    GString *key = g_string_new(NULL);

    for (size_t i = 0; i < n; i++) {
        g_string_append(key, items[i]);
        g_string_append_c(key, '\n');
    }
    if (list->key != NULL && strcmp(list->key, key->str) == 0) {
        g_string_free(key, TRUE);
        return FALSE;
    }
    g_free(list->key);
    list->key = g_string_free(key, FALSE);
    for (guint i = 0; i < list->rows->len; i++)
        adw_preferences_group_remove(list->group, g_ptr_array_index(list->rows, i));
    g_ptr_array_set_size(list->rows, 0);
    return TRUE;
}

static void row_list_add(RowList *list, GtkWidget *row)
{
    adw_preferences_group_add(list->group, row);
    g_ptr_array_add(list->rows, row);
}

static void row_list_finalize(RowList *list)
{
    g_ptr_array_unref(list->rows);
    g_free(list->key);
}

static AdwPreferencesGroup *add_group(GtkWidget *box, const char *title)
{
    GtkWidget *group = adw_preferences_group_new();

    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), title);
    gtk_box_append(GTK_BOX(box), group);
    return ADW_PREFERENCES_GROUP(group);
}

/* A row whose title is text from tailscaled, so not markup. */
static GtkWidget *text_row(const char *text, gboolean selectable)
{
    GtkWidget *row = adw_action_row_new();

    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), text);
    adw_preferences_row_set_title_selectable(ADW_PREFERENCES_ROW(row), selectable);
    return row;
}

/* A row with a title and a value label after it. */
static GtkWidget *value_row(AdwPreferencesGroup *group, const char *title, GtkWidget **value)
{
    GtkWidget *row = adw_action_row_new();
    GtkWidget *label = gtk_label_new(NULL);

    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(label), 1.0f);
    gtk_widget_add_css_class(label, "dim-label");
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), label);
    adw_preferences_group_add(group, row);
    *value = label;
    return row;
}

static GtkWidget *switch_row(TsPeerPage *page, AdwPreferencesGroup *group, const char *title,
                             const char *subtitle, GCallback handler)
{
    GtkWidget *row = adw_switch_row_new();

    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
    g_signal_connect(row, "notify::active", handler, page);
    adw_preferences_group_add(group, row);
    return row;
}

static void copy_text(TsPeerPage *page, GtkWidget *widget, const char *text)
{
    char *message = g_strdup_printf("Copied %s", text);

    gdk_clipboard_set_text(gtk_widget_get_clipboard(widget), text);
    ts_window_toast(page->window, message);
    g_free(message);
}

static void on_copy_clicked(GtkButton *button, gpointer data)
{
    copy_text(data, GTK_WIDGET(button), g_object_get_data(G_OBJECT(button), "text"));
}

static void on_copy_dns_name_clicked(GtkButton *button, gpointer data)
{
    TsPeerPage *page = data;

    copy_text(page, GTK_WIDGET(button), gtk_label_get_text(GTK_LABEL(page->dns_name)));
}

/* A flat button with a copy icon; label says what it copies, for screen readers. */
static GtkWidget *copy_button(const char *label)
{
    GtkWidget *copy = gtk_button_new_from_icon_name("edit-copy-symbolic");

    gtk_widget_set_valign(copy, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(copy, "flat");
    gtk_widget_set_tooltip_text(copy, "Copy");
    gtk_accessible_update_property(GTK_ACCESSIBLE(copy), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    return copy;
}

static GtkWidget *address_row(TsPeerPage *page, const char *address)
{
    GtkWidget *row = text_row(address, TRUE);
    char *label = g_strdup_printf("Copy %s", address);
    GtkWidget *copy = copy_button(label);

    g_object_set_data_full(G_OBJECT(copy), "text", g_strdup(address), g_free);
    g_signal_connect(copy, "clicked", G_CALLBACK(on_copy_clicked), page);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), copy);
    g_free(label);
    return row;
}

static void on_flag_toggled(GObject *row, GParamSpec *pspec, gpointer data)
{
    TsPeerPage *page = data;

    (void)pspec;
    if (ts_window_is_updating(page->window))
        return;
    ts_window_set_flag(page->window, (ts_pref_flag)GPOINTER_TO_INT(g_object_get_data(row, "flag")),
                       adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
}

static void on_advertise_toggled(GObject *row, GParamSpec *pspec, gpointer data)
{
    TsPeerPage *page = data;

    (void)pspec;
    if (ts_window_is_updating(page->window))
        return;
    ts_window_advertise_exit_node(page->window, adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
}

static void on_use_exit_toggled(GObject *row, GParamSpec *pspec, gpointer data)
{
    TsPeerPage *page = data;

    (void)pspec;
    if (ts_window_is_updating(page->window) || page->peer_id == NULL)
        return;
    ts_window_use_exit_node(page->window,
                            adw_switch_row_get_active(ADW_SWITCH_ROW(row)) ? page->peer_id : NULL);
}

static void on_exit_node_activated(AdwActionRow *row, gpointer data)
{
    TsPeerPage *page = data;
    char *id = g_strdup(page->exit_node_id); /* showing the peer updates this page */

    (void)row;
    if (id != NULL)
        ts_window_show_peer(page->window, id);
    g_free(id);
}

static GtkWidget *flag_row(TsPeerPage *page, const char *title, const char *subtitle,
                           ts_pref_flag flag)
{
    GtkWidget *row = switch_row(page, page->settings, title, subtitle, G_CALLBACK(on_flag_toggled));

    g_object_set_data(G_OBJECT(row), "flag", GINT_TO_POINTER(flag));
    return row;
}

static void build_settings(TsPeerPage *page, GtkWidget *box)
{
    page->settings = add_group(box, "Settings");

    page->exit_node_row = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(page->exit_node_row), "Exit Node");
    page->exit_node_value = gtk_label_new(NULL);
    gtk_label_set_ellipsize(GTK_LABEL(page->exit_node_value), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(page->exit_node_value, "dim-label");
    page->exit_node_arrow = gtk_image_new_from_icon_name("go-next-symbolic");
    adw_action_row_add_suffix(ADW_ACTION_ROW(page->exit_node_row), page->exit_node_value);
    adw_action_row_add_suffix(ADW_ACTION_ROW(page->exit_node_row), page->exit_node_arrow);
    g_signal_connect(page->exit_node_row, "activated", G_CALLBACK(on_exit_node_activated), page);
    adw_preferences_group_add(page->settings, page->exit_node_row);

    page->advertise_exit = switch_row(page, page->settings, "Run as Exit Node",
                                      "Let other devices send their internet traffic through this one",
                                      G_CALLBACK(on_advertise_toggled));
    page->allow_lan = flag_row(page, "Allow Local Network Access",
                               "Keep reaching your local network while using an exit node",
                               TS_PREF_EXIT_NODE_ALLOW_LAN_ACCESS);
    page->accept_routes = flag_row(page, "Use Subnet Routes",
                                   "Reach the networks other devices advertise", TS_PREF_ROUTE_ALL);
    page->accept_dns = flag_row(page, "Use Tailscale DNS", "Use your tailnet's DNS settings",
                                TS_PREF_CORP_DNS);
}

static void build_details(TsPeerPage *page, GtkWidget *box)
{
    page->exit_group = add_group(box, "Exit Node");
    page->use_exit = switch_row(page, page->exit_group, "Use This Exit Node",
                                "Send your internet traffic through this device",
                                G_CALLBACK(on_use_exit_toggled));

    page->details = add_group(box, "Details");
    value_row(page->details, "Status", &page->online);
    value_row(page->details, "Operating System", &page->os);
    page->owner_row = value_row(page->details, "Owner", &page->owner);
    value_row(page->details, "Connection", &page->connection);
    value_row(page->details, "Added", &page->created);
    page->last_seen_row = value_row(page->details, "Last Seen", &page->last_seen);
    value_row(page->details, "Last Handshake", &page->handshake);
    value_row(page->details, "Received", &page->received);
    value_row(page->details, "Sent", &page->sent);
}

TsPeerPage *ts_peer_page_new(TsWindow *window)
{
    TsPeerPage *page = g_new0(TsPeerPage, 1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 24);
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *clamp = adw_clamp_new();
    GtkWidget *copy_dns_name = copy_button("Copy DNS name");

    page->window = window;
    gtk_widget_set_margin_top(box, 24);
    gtk_widget_set_margin_bottom(box, 24);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);

    page->title = gtk_label_new(NULL);
    gtk_label_set_wrap(GTK_LABEL(page->title), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(page->title), PANGO_WRAP_WORD_CHAR);
    gtk_widget_add_css_class(page->title, "title-1");
    page->dns_name = gtk_label_new(NULL);
    gtk_label_set_selectable(GTK_LABEL(page->dns_name), TRUE);
    gtk_label_set_wrap(GTK_LABEL(page->dns_name), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(page->dns_name), PANGO_WRAP_WORD_CHAR);
    /* One line where there's room: beside the button, a wrapping label would
     * otherwise ask for little width, and wrap where it needn't. */
    gtk_label_set_natural_wrap_mode(GTK_LABEL(page->dns_name), GTK_NATURAL_WRAP_NONE);
    gtk_widget_add_css_class(page->dns_name, "dim-label");
    g_signal_connect(copy_dns_name, "clicked", G_CALLBACK(on_copy_dns_name_clicked), page);
    page->dns_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(page->dns_box, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(page->dns_box), page->dns_name);
    gtk_box_append(GTK_BOX(page->dns_box), copy_dns_name);
    gtk_box_append(GTK_BOX(header), page->title);
    gtk_box_append(GTK_BOX(header), page->dns_box);
    gtk_box_append(GTK_BOX(box), header);

    row_list_init(&page->addresses, add_group(box, "Tailscale Addresses"));
    build_settings(page, box);
    build_details(page, box);
    row_list_init(&page->routes, add_group(box, "Subnet Routes"));
    row_list_init(&page->health, add_group(box, "Warnings"));

    adw_clamp_set_child(ADW_CLAMP(clamp), box);
    page->scroller = g_object_ref_sink(gtk_scrolled_window_new());
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(page->scroller), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(page->scroller), clamp);
    return page;
}

void ts_peer_page_free(TsPeerPage *page)
{
    g_object_unref(page->scroller);
    row_list_finalize(&page->addresses);
    row_list_finalize(&page->routes);
    row_list_finalize(&page->health);
    g_free(page->exit_node_id);
    g_free(page->peer_id);
    g_free(page);
}

GtkWidget *ts_peer_page_get_widget(TsPeerPage *page)
{
    return page->scroller;
}

static void update_addresses(TsPeerPage *page, const ts_peer *peer)
{
    if (!row_list_needs_rebuild(&page->addresses, peer->ips, peer->n_ips))
        return;
    for (size_t i = 0; i < peer->n_ips; i++)
        row_list_add(&page->addresses, address_row(page, peer->ips[i]));
    adw_preferences_group_set_description(page->addresses.group,
                                          peer->n_ips == 0 ? "No addresses yet." : NULL);
}

/*
 * Subnet routes, leaving out the default routes an exit node advertises: the
 * routes a peer serves, or the routes this device offers and whether the
 * control server approved them.
 */
static void update_routes(TsPeerPage *page, const ts_peer *peer, char *const *routes, size_t n,
                          gboolean is_self)
{
    GPtrArray *shown = g_ptr_array_new();
    GPtrArray *key = g_ptr_array_new_with_free_func(g_free);

    g_ptr_array_add(key, g_strdup(is_self ? "offered" : "served"));
    for (size_t i = 0; i < n; i++) {
        if (ts_route_is_exit(routes[i]))
            continue;
        g_ptr_array_add(shown, routes[i]);
        g_ptr_array_add(key, g_strdup_printf("%s %d", routes[i],
                                             is_self && ts_peer_route_approved(peer, routes[i])));
    }
    if (row_list_needs_rebuild(&page->routes, (char *const *)key->pdata, key->len)) {
        adw_preferences_group_set_title(page->routes.group,
                                        is_self ? "Offered Subnet Routes" : "Subnet Routes");
        for (guint i = 0; i < shown->len; i++) {
            const char *route = g_ptr_array_index(shown, i);
            GtkWidget *row = text_row(route, TRUE);
            if (is_self)
                adw_action_row_set_subtitle(ADW_ACTION_ROW(row),
                                            ts_peer_route_approved(peer, route)
                                                ? "Approved"
                                                : "Waiting for approval");
            row_list_add(&page->routes, row);
        }
        adw_preferences_group_set_description(
            page->routes.group,
            shown->len > 0 ? NULL
            : is_self      ? "This device offers no subnet routes."
                           : "No subnet routes.");
    }
    g_ptr_array_unref(key);
    g_ptr_array_unref(shown);
}

static void update_health(TsPeerPage *page, const ts_status *status)
{
    if (!row_list_needs_rebuild(&page->health, status->health, status->n_health))
        return;
    for (size_t i = 0; i < status->n_health; i++)
        row_list_add(&page->health, text_row(status->health[i], FALSE));
}

static void update_settings(TsPeerPage *page, const ts_status *status, const ts_prefs *prefs)
{
    const ts_peer *exit = ts_status_find_peer(status, prefs->exit_node_id);
    const char *value;

    if (exit != NULL)
        value = exit->name;
    else if (prefs->exit_node_ip[0] != '\0')
        value = prefs->exit_node_ip;
    else if (g_str_has_prefix(prefs->exit_node_id, "auto:"))
        value = "Automatic"; /* tailscaled picks the node, and hasn't found one yet */
    else if (prefs->exit_node_id[0] != '\0')
        value = "Not in your tailnet";
    else
        value = "Off";
    gtk_label_set_text(GTK_LABEL(page->exit_node_value), value);
    gtk_widget_set_visible(page->exit_node_arrow, exit != NULL);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(page->exit_node_row), exit != NULL);
    g_free(page->exit_node_id);
    page->exit_node_id = exit != NULL ? g_strdup(exit->id) : NULL;

    adw_switch_row_set_active(ADW_SWITCH_ROW(page->advertise_exit),
                              ts_prefs_advertises_exit_node(prefs));
    adw_switch_row_set_active(ADW_SWITCH_ROW(page->allow_lan), prefs->exit_node_allow_lan_access);
    adw_switch_row_set_active(ADW_SWITCH_ROW(page->accept_routes), prefs->route_all);
    adw_switch_row_set_active(ADW_SWITCH_ROW(page->accept_dns), prefs->corp_dns);
}

static void set_date(GtkWidget *label, ts_time t)
{
    GDateTime *date = t != TS_TIME_NONE ? g_date_time_new_from_unix_local(t) : NULL;
    char *text = date != NULL ? g_date_time_format(date, "%x") : NULL;

    gtk_label_set_text(GTK_LABEL(label), text != NULL ? text : "Unknown");
    g_free(text);
    if (date != NULL)
        g_date_time_unref(date);
}

static void set_ago(GtkWidget *label, ts_time t, gint64 now)
{
    char text[64];

    ts_format_ago(t, now, text, sizeof text);
    gtk_label_set_text(GTK_LABEL(label), text);
}

static void set_bytes(GtkWidget *label, int64_t bytes)
{
    char text[32];

    ts_format_bytes(bytes, text, sizeof text);
    gtk_label_set_text(GTK_LABEL(label), text);
}

static void update_details(TsPeerPage *page, const ts_peer *peer, gint64 now)
{
    char connection[160];

    ts_peer_describe_connection(peer, connection, sizeof connection);
    gtk_label_set_text(GTK_LABEL(page->online), peer->online ? "Online" : "Offline");
    gtk_label_set_text(GTK_LABEL(page->os), peer->os[0] != '\0' ? peer->os : "Unknown");
    gtk_label_set_text(GTK_LABEL(page->owner), peer->owner);
    gtk_widget_set_visible(page->owner_row, peer->owner[0] != '\0');
    gtk_label_set_text(GTK_LABEL(page->connection), connection);
    set_date(page->created, peer->created);
    set_ago(page->last_seen, peer->last_seen, now);
    gtk_widget_set_visible(page->last_seen_row, !peer->online);
    set_ago(page->handshake, peer->last_handshake, now);
    set_bytes(page->received, peer->rx_bytes);
    set_bytes(page->sent, peer->tx_bytes);
}

void ts_peer_page_update(TsPeerPage *page, const ts_status *status, const ts_prefs *prefs,
                         const ts_peer *peer, gboolean is_self, gint64 now)
{
    const char *id = is_self ? "" : peer->id;

    if (page->peer_id == NULL || strcmp(page->peer_id, id) != 0) {
        g_free(page->peer_id);
        page->peer_id = g_strdup(id);
        gtk_adjustment_set_value(
            gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(page->scroller)), 0);
    }
    gtk_label_set_text(GTK_LABEL(page->title), peer->name);
    gtk_label_set_text(GTK_LABEL(page->dns_name), peer->dns_name);
    gtk_widget_set_visible(page->dns_box, peer->dns_name[0] != '\0');
    update_addresses(page, peer);

    gtk_widget_set_visible(GTK_WIDGET(page->settings), is_self);
    gtk_widget_set_visible(GTK_WIDGET(page->health.group), is_self && status->n_health > 0);
    gtk_widget_set_visible(GTK_WIDGET(page->details), !is_self);
    gtk_widget_set_visible(GTK_WIDGET(page->exit_group),
                           !is_self && (peer->exit_node_option || peer->exit_node));
    if (is_self) {
        update_settings(page, status, prefs);
        update_health(page, status);
        update_routes(page, peer, prefs->advertise_routes, prefs->n_advertise_routes, TRUE);
    } else {
        update_details(page, peer, now);
        adw_switch_row_set_active(ADW_SWITCH_ROW(page->use_exit),
                                  peer->exit_node || strcmp(prefs->exit_node_id, peer->id) == 0);
        update_routes(page, peer, peer->routes, peer->n_routes, FALSE);
    }
}
