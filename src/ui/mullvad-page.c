#include "ui/mullvad-page.h"

#include <adwaita.h>
#include <glib/gi18n.h>
#include <string.h>

#include "core/mullvad.h"

/* What the page's group says, but while the policies lock the exit node. */
#define DESCRIPTION \
    _("Send your internet traffic through one of Mullvad VPN's servers, in the city you choose.")

struct _TsMullvadPage {
    TsWindow *window;
    GtkWidget *widget; /* an AdwPreferencesPage */
    AdwPreferencesGroup *group;
    GPtrArray *countries; /* their rows, in order; the group owns them */
    GPtrArray *cities;    /* their rows, in the list's order; the countries' rows own them */
    char *shape;          /* the countries and cities the rows show, or NULL before any */
};

static void on_city_toggled(GObject *row, GParamSpec *pspec, gpointer data)
{
    TsMullvadPage *page = data;
    gboolean active = adw_switch_row_get_active(ADW_SWITCH_ROW(row));
    const char *id = active ? g_object_get_data(row, "node-id") : NULL;

    (void)pspec;
    /* Turned on without a node, as after an update that couldn't build the list, it uses none. */
    if (ts_window_is_updating(page->window) || (active && id == NULL))
        return;
    ts_window_use_exit_node(page->window, id);
}

TsMullvadPage *ts_mullvad_page_new(TsWindow *window)
{
    TsMullvadPage *page = g_new0(TsMullvadPage, 1);
    GtkWidget *group = adw_preferences_group_new();

    page->window = window;
    page->widget = adw_preferences_page_new();
    g_object_ref_sink(page->widget);
    adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(group), DESCRIPTION);
    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page->widget), ADW_PREFERENCES_GROUP(group));
    page->group = ADW_PREFERENCES_GROUP(group);
    page->countries = g_ptr_array_new();
    page->cities = g_ptr_array_new();
    return page;
}

void ts_mullvad_page_free(TsMullvadPage *page)
{
    g_ptr_array_unref(page->countries);
    g_ptr_array_unref(page->cities);
    g_free(page->shape);
    g_object_unref(page->widget);
    g_free(page);
}

GtkWidget *ts_mullvad_page_get_widget(TsMullvadPage *page)
{
    return page->widget;
}

/* The countries and cities a list has, each name with its length before it, so that no two lists
 * give the same text. */
static char *list_shape(const ts_mullvad_list *list)
{
    GString *shape = g_string_new(NULL);

    for (size_t i = 0; i < list->n_countries; i++) {
        const ts_mullvad_country *country = &list->countries[i];

        g_string_append_printf(shape, "C%zu:%s", strlen(country->name), country->name);
        for (size_t j = 0; j < country->n_cities; j++) {
            const char *city = list->cities[country->first_city + j].name;

            g_string_append_printf(shape, "c%zu:%s", strlen(city), city);
        }
    }
    return g_string_free(shape, FALSE);
}

/* Makes the rows again, for a list with other countries or cities. */
static void make_rows(TsMullvadPage *page, const ts_mullvad_list *list)
{
    GHashTable *open = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    gboolean first = page->shape == NULL;

    for (guint i = 0; i < page->countries->len; i++) {
        AdwExpanderRow *row = g_ptr_array_index(page->countries, i);

        if (adw_expander_row_get_expanded(row))
            g_hash_table_add(open, g_strdup(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(row))));
        adw_preferences_group_remove(page->group, GTK_WIDGET(row));
    }
    g_ptr_array_set_size(page->countries, 0);
    g_ptr_array_set_size(page->cities, 0);

    for (size_t i = 0; i < list->n_countries; i++) {
        const ts_mullvad_country *country = &list->countries[i];
        GtkWidget *row = adw_expander_row_new();

        /* Names come from tailscaled: text, not markup. */
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), country->name);
        adw_expander_row_set_expanded(ADW_EXPANDER_ROW(row),
                                      g_hash_table_contains(open, country->name) ||
                                          (first && country->in_use_city != TS_MULLVAD_NONE));
        for (size_t j = 0; j < country->n_cities; j++) {
            GtkWidget *city = adw_switch_row_new();

            adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(city), FALSE);
            adw_preferences_row_set_title(ADW_PREFERENCES_ROW(city),
                                          list->cities[country->first_city + j].name);
            g_signal_connect(city, "notify::active", G_CALLBACK(on_city_toggled), page);
            adw_expander_row_add_row(ADW_EXPANDER_ROW(row), city);
            g_ptr_array_add(page->cities, city);
        }
        adw_preferences_group_add(page->group, row);
        g_ptr_array_add(page->countries, row);
    }
    g_hash_table_unref(open);
}

void ts_mullvad_page_update(TsMullvadPage *page, const ts_status *status, const ts_prefs *prefs)
{
    gboolean usable = ts_window_get_item_state(page->window, TS_POLICY_EXIT_NODES) == TS_ITEM_SHOWN;
    const char *locked = ts_window_get_item_reason(page->window, TS_POLICY_EXIT_NODES);
    ts_mullvad_list list;
    char *shape;

    /* Locked, the switches show the exit node in use, but can't change it. */
    adw_preferences_group_set_description(page->group, locked != NULL ? locked : DESCRIPTION);

    /* Without the list, as when memory runs out, no row acts on the one before: each city's switch
     * shows off and can't be turned on, and has no node, until an update that succeeds, and no
     * country tells of a city in use. */
    if (!ts_mullvad_build(status, prefs->exit_node_id, &list)) {
        for (guint i = 0; i < page->countries->len; i++)
            adw_expander_row_set_subtitle(g_ptr_array_index(page->countries, i), "");
        for (guint i = 0; i < page->cities->len; i++) {
            GObject *row = g_ptr_array_index(page->cities, i);

            g_object_set_data(row, "node-id", NULL);
            adw_switch_row_set_active(ADW_SWITCH_ROW(row), FALSE);
            gtk_widget_set_sensitive(GTK_WIDGET(row), FALSE);
        }
        return;
    }
    shape = list_shape(&list);
    if (page->shape == NULL || strcmp(shape, page->shape) != 0) {
        make_rows(page, &list);
        g_free(page->shape);
        page->shape = shape;
    } else {
        g_free(shape);
    }

    for (size_t i = 0; i < list.n_countries; i++) {
        const ts_mullvad_country *country = &list.countries[i];
        char *subtitle;

        if (country->in_use_city != TS_MULLVAD_NONE)
            /* Translators: the city whose server is in use. */
            subtitle = g_strdup_printf(_("In use: %s"), list.cities[country->in_use_city].name);
        else
            subtitle = g_strdup_printf(ngettext("%zu city", "%zu cities", country->n_cities),
                                       country->n_cities);
        adw_expander_row_set_subtitle(g_ptr_array_index(page->countries, i), subtitle);
        g_free(subtitle);
    }
    for (size_t i = 0; i < list.n_cities; i++) {
        const ts_mullvad_city *city = &list.cities[i];
        gboolean in_use = city->in_use_node != TS_MULLVAD_NONE;
        const ts_peer *shown = &status->mullvad[in_use ? city->in_use_node : city->node];
        GObject *row = g_ptr_array_index(page->cities, i);
        char *subtitle = shown->online ? g_strdup(shown->name)
                                       /* Translators: a server, as "se-sto-wg-001, offline". */
                                       : g_strdup_printf(_("%s, offline"), shown->name);

        g_object_set_data_full(row, "node-id", g_strdup(status->mullvad[city->node].id), g_free);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
        adw_switch_row_set_active(ADW_SWITCH_ROW(row), in_use);
        gtk_widget_set_sensitive(GTK_WIDGET(row), usable);
        g_free(subtitle);
    }
    ts_mullvad_clear(&list);
}
