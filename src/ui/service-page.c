#include "ui/service-page.h"

#include <adwaita.h>
#include <glib/gi18n.h>
#include <stdlib.h>
#include <string.h>

/* Rows of one group, rebuilt together when what they show changes. */
typedef struct {
    AdwPreferencesGroup *group;
    GPtrArray *rows; /* owned by the group */
    char *key;       /* what they show */
} RowList;

struct _TsServicePage {
    TsWindow *window;
    GtkWidget *scroller;
    GtkWidget *title;
    GtkWidget *dns_name; /* its DNS name, else its name */
    GtkWidget *copy_name;
    RowList addresses;
    RowList ports;
    RowList hosts;
    char *name; /* the service shown, or NULL before the first update */
};

static void row_list_init(RowList *list, GtkWidget *box, const char *title)
{
    GtkWidget *group = adw_preferences_group_new();

    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), title);
    gtk_box_append(GTK_BOX(box), group);
    list->group = ADW_PREFERENCES_GROUP(group);
    list->rows = g_ptr_array_new();
    list->key = NULL;
}

/* Takes key, what the rows are to show: FALSE if they show it already, else removes them, for the
 * caller to add the new ones. */
static gboolean row_list_reset(RowList *list, GString *key)
{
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

/* Each string with its length before it, so that no two lists give the same key. */
static GString *strings_key(char *const *strings, size_t n)
{
    GString *key = g_string_new(NULL);

    for (size_t i = 0; i < n; i++)
        g_string_append_printf(key, "%zu:%s", strlen(strings[i]), strings[i]);
    return key;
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

static void copy_text(TsServicePage *page, GtkWidget *widget, const char *text)
{
    char *message = g_strdup_printf(_("Copied %s"), text);

    gdk_clipboard_set_text(gtk_widget_get_clipboard(widget), text);
    ts_window_toast(page->window, message);
    g_free(message);
}

static void on_copy_clicked(GtkButton *button, gpointer data)
{
    copy_text(data, GTK_WIDGET(button), g_object_get_data(G_OBJECT(button), "text"));
}

static void on_copy_name_clicked(GtkButton *button, gpointer data)
{
    TsServicePage *page = data;

    copy_text(page, GTK_WIDGET(button), gtk_label_get_text(GTK_LABEL(page->dns_name)));
}

/* A flat button with a copy icon; label says what it copies, for screen readers. */
static GtkWidget *copy_button(const char *label)
{
    GtkWidget *button = gtk_button_new_from_icon_name("edit-copy-symbolic");

    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(button, "flat");
    gtk_widget_set_tooltip_text(button, _("Copy"));
    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    return button;
}

static GtkWidget *address_row(TsServicePage *page, const char *address)
{
    GtkWidget *row = text_row(address, TRUE);
    char *label = g_strdup_printf(_("Copy %s"), address);
    GtkWidget *copy = copy_button(label);

    g_object_set_data_full(G_OBJECT(copy), "text", g_strdup(address), g_free);
    g_signal_connect(copy, "clicked", G_CALLBACK(on_copy_clicked), page);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), copy);
    g_free(label);
    return row;
}

static void on_host_activated(AdwActionRow *row, gpointer data)
{
    TsServicePage *page = data;
    /* Showing the device replaces this page, and may rebuild its rows. */
    char *id = g_strdup(g_object_get_data(G_OBJECT(row), "id"));

    ts_window_show_peer(page->window, id);
    g_free(id);
}

/* A host's row, which shows its page: id is its stable ID, "" for this device. */
static GtkWidget *host_row(TsServicePage *page, const ts_peer *peer, const char *id)
{
    GtkWidget *row = text_row(peer->name, FALSE);

    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), id[0] == '\0'   ? _("This device")
                                                     : peer->online ? _("Online")
                                                                    : _("Offline"));
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("go-next-symbolic"));
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
    g_object_set_data_full(G_OBJECT(row), "id", g_strdup(id), g_free);
    g_signal_connect(row, "activated", G_CALLBACK(on_host_activated), page);
    return row;
}

TsServicePage *ts_service_page_new(TsWindow *window)
{
    TsServicePage *page = g_new0(TsServicePage, 1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 24);
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *dns_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *clamp = adw_clamp_new();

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
    /* One line where there's room, as on a device's page. */
    gtk_label_set_natural_wrap_mode(GTK_LABEL(page->dns_name), GTK_NATURAL_WRAP_NONE);
    gtk_widget_add_css_class(page->dns_name, "dim-label");
    page->copy_name = copy_button(_("Copy DNS name"));
    g_signal_connect(page->copy_name, "clicked", G_CALLBACK(on_copy_name_clicked), page);
    gtk_widget_set_halign(dns_box, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(dns_box), page->dns_name);
    gtk_box_append(GTK_BOX(dns_box), page->copy_name);
    gtk_box_append(GTK_BOX(header), page->title);
    gtk_box_append(GTK_BOX(header), dns_box);
    gtk_box_append(GTK_BOX(box), header);

    row_list_init(&page->addresses, box, _("Addresses"));
    row_list_init(&page->ports, box, _("Ports"));
    row_list_init(&page->hosts, box, _("Hosted by"));

    adw_clamp_set_child(ADW_CLAMP(clamp), box);
    page->scroller = g_object_ref_sink(gtk_scrolled_window_new());
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(page->scroller), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(page->scroller), clamp);
    return page;
}

void ts_service_page_free(TsServicePage *page)
{
    g_object_unref(page->scroller);
    row_list_finalize(&page->addresses);
    row_list_finalize(&page->ports);
    row_list_finalize(&page->hosts);
    g_free(page->name);
    g_free(page);
}

GtkWidget *ts_service_page_get_widget(TsServicePage *page)
{
    return page->scroller;
}

static void update_addresses(TsServicePage *page, const ts_service *service)
{
    if (!row_list_reset(&page->addresses, strings_key(service->addrs, service->n_addrs)))
        return;
    for (size_t i = 0; i < service->n_addrs; i++)
        row_list_add(&page->addresses, address_row(page, service->addrs[i]));
    adw_preferences_group_set_description(page->addresses.group,
                                          service->n_addrs == 0 ? _("No addresses.") : NULL);
}

static void update_ports(TsServicePage *page, const ts_service *service)
{
    if (!row_list_reset(&page->ports, strings_key(service->ports, service->n_ports)))
        return;
    for (size_t i = 0; i < service->n_ports; i++)
        row_list_add(&page->ports, text_row(service->ports[i], TRUE));
    adw_preferences_group_set_description(page->ports.group,
                                          service->n_ports == 0 ? _("No ports.") : NULL);
}

/* A host's node, and its stable ID, "" for this device. */
static const ts_peer *host_node(const ts_status *status, size_t host, const char **id)
{
    const ts_peer *peer = host == TS_SERVICE_HOST_SELF ? &status->self : &status->peers[host];

    *id = host == TS_SERVICE_HOST_SELF ? "" : peer->id;
    return peer;
}

static void update_hosts(TsServicePage *page, const ts_status *status, const ts_service *service)
{
    size_t cap = status->n_peers + 1;
    size_t *hosts = g_new(size_t, cap);
    size_t n = MIN(ts_service_hosts(status, service, hosts, cap), cap);
    GString *key = g_string_new(NULL);
    const char *id;

    for (size_t i = 0; i < n; i++) {
        const ts_peer *peer = host_node(status, hosts[i], &id);

        g_string_append_printf(key, "%zu:%s%zu:%s%d", strlen(id), id, strlen(peer->name),
                               peer->name, peer->online);
    }
    if (row_list_reset(&page->hosts, key)) {
        for (size_t i = 0; i < n; i++) {
            const ts_peer *peer = host_node(status, hosts[i], &id);

            row_list_add(&page->hosts, host_row(page, peer, id));
        }
        adw_preferences_group_set_description(
            page->hosts.group, n == 0 ? _("No device hosts it for this device right now.") : NULL);
    }
    g_free(hosts);
}

void ts_service_page_update(TsServicePage *page, const ts_status *status,
                            const ts_service *service)
{
    char *dns_name = ts_service_dns_name(service, status->magic_dns_suffix);

    if (page->name == NULL || strcmp(page->name, service->name) != 0) {
        g_free(page->name);
        page->name = g_strdup(service->name);
        gtk_adjustment_set_value(
            gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(page->scroller)), 0);
    }
    gtk_label_set_text(GTK_LABEL(page->title), service->label);
    gtk_label_set_text(GTK_LABEL(page->dns_name), dns_name != NULL ? dns_name : service->name);
    gtk_accessible_update_property(GTK_ACCESSIBLE(page->copy_name), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   dns_name != NULL ? _("Copy DNS name") : _("Copy name"), -1);
    update_addresses(page, service);
    update_ports(page, service);
    update_hosts(page, status, service);
    free(dns_name);
}
