#include "ui/exit-node-menu.h"

#include <glib/gi18n.h>
#include <string.h>

#include "core/mullvad.h"
#include "core/prefs.h"
#include "core/sidebar.h"
#include "core/status.h"
#include "ui/accounts.h"

gboolean ts_exit_node_can_pick(const TsSnapshot *snapshot)
{
    if (snapshot == NULL || !snapshot->ok)
        return FALSE;
    switch (snapshot->status.backend_state) {
    case TS_BACKEND_RUNNING:
    case TS_BACKEND_STARTING:
    case TS_BACKEND_STOPPED:
        return TRUE;
    case TS_BACKEND_UNKNOWN:
    case TS_BACKEND_NO_STATE:
    case TS_BACKEND_NEEDS_LOGIN:
    case TS_BACKEND_NEEDS_MACHINE_AUTH:
    default:
        return FALSE;
    }
}

const char *ts_exit_node_choice(const TsSnapshot *snapshot)
{
    if (snapshot == NULL || !snapshot->ok)
        return "";
    return snapshot->prefs.exit_node_id[0] != '\0' ? snapshot->prefs.exit_node_id
                                                   : snapshot->prefs.exit_node_ip;
}

char *ts_exit_node_label(const ts_status *status, const ts_prefs *prefs)
{
    const ts_peer *exit = ts_status_find_peer(status, prefs->exit_node_id);

    if (exit != NULL && ts_prefs_uses_auto_exit_node(prefs))
        /* Translators: the exit node Tailscale chose itself, with Automatic. */
        return g_strdup_printf(_("Automatic: %s"), exit->name); /* the one tailscaled chose */
    if (exit != NULL)
        return g_strdup(exit->name);
    if (prefs->exit_node_ip[0] != '\0')
        return g_strdup(prefs->exit_node_ip);
    if (g_str_has_prefix(prefs->exit_node_id, "auto:"))
        return g_strdup(_("Automatic")); /* tailscaled picks the node, and hasn't found one yet */
    if (prefs->exit_node_id[0] != '\0')
        return g_strdup(_("Not in your tailnet"));
    /* Translators: the exit node in use: none. */
    return g_strdup(_("Off"));
}

/* Appends an item that picks the exit node with this stable ID, "" for none, named name, then
 * note in parentheses, unless it's NULL. */
static void append_choice(GMenu *menu, const char *name, const char *note, const char *action,
                          const char *id)
{
    char *escaped = ts_menu_escape(name);
    /* Translators: a menu item, an exit node's name, then a note, as "home-server (offline)". */
    char *label = note != NULL ? g_strdup_printf(_("%s (%s)"), escaped, note) : g_strdup(escaped);
    GMenuItem *item = g_menu_item_new(label, NULL);

    g_menu_item_set_action_and_target_value(item, action, g_variant_new_string(id));
    g_menu_append_item(menu, item);
    g_object_unref(item);
    g_free(label);
    g_free(escaped);
}

/* The exit node a sidebar row lists: a peer, or one of Mullvad's the status lists apart, as the
 * one tailscaled recommends; NULL for the rows of this device, of Mullvad's exit nodes, of the
 * Automatic choice, and of services. */
static const ts_peer *row_node(const ts_status *status, const ts_sidebar_entry *row)
{
    if (row->section != TS_SECTION_EXIT_NODES)
        return NULL;
    if (row->peer == TS_SIDEBAR_MULLVAD_NODE)
        return &status->mullvad[row->node];
    return row->peer < status->n_peers ? &status->peers[row->peer] : NULL;
}

/*
 * The exit nodes the sidebar lists, in its order (see ts_sidebar_build): the one tailscaled
 * recommends, if it's online (see ts_suggestion_find), into recommended, marked so, as the sidebar
 * lists it first, and only there; the tailnet's others into tailnet, but Mullvad's, which their
 * own submenu lists.
 */
static void exit_node_menus(const TsSnapshot *snapshot, const ts_pins *pins, const char *action,
                            GMenu *recommended, GMenu *tailnet)
{
    const ts_status *status = &snapshot->status;
    const ts_peer *suggested = ts_suggestion_find(&snapshot->suggestion, status);
    size_t cap = status->n_peers + TS_SIDEBAR_EXTRA_ROWS;
    ts_sidebar_entry *rows = g_new(ts_sidebar_entry, cap);
    size_t n = ts_sidebar_build(status, NULL, pins, suggested != NULL ? suggested->id : NULL, FALSE,
                                rows, cap);

    for (size_t i = 0; i < n; i++) {
        const ts_peer *node = row_node(status, &rows[i]);

        if (node == NULL)
            continue;
        if (rows[i].recommended)
            /* Translators: what "%s (%s)" says of the exit node Tailscale recommends. */
            append_choice(recommended, node->name, _("recommended"), action, node->id);
        else if (!ts_peer_is_mullvad(node))
            /* Translators: what "%s (%s)" says of an exit node that's offline. */
            append_choice(tailnet, node->name, node->online ? NULL : _("offline"), action, node->id);
    }
    g_free(rows);
}

/* Mullvad's exit nodes, a submenu of cities for each country; NULL while the status lists none,
 * or if memory runs out. */
static GMenu *mullvad_menu(const TsSnapshot *snapshot, const char *action)
{
    const ts_status *status = &snapshot->status;
    ts_mullvad_list list;
    GMenu *countries;

    if (!ts_mullvad_build(status, snapshot->prefs.exit_node_id, &list))
        return NULL;
    if (list.n_countries == 0) {
        ts_mullvad_clear(&list);
        return NULL;
    }
    countries = g_menu_new();
    for (size_t i = 0; i < list.n_countries; i++) {
        const ts_mullvad_country *country = &list.countries[i];
        GMenu *cities = g_menu_new();
        char *name = ts_menu_escape(country->name);

        for (size_t j = 0; j < country->n_cities; j++) {
            const ts_mullvad_city *city = &list.cities[country->first_city + j];
            const ts_peer *node =
                &status->mullvad[city->in_use_node != TS_MULLVAD_NONE ? city->in_use_node : city->node];

            append_choice(cities, city->name, node->online ? NULL : _("offline"), action, node->id);
        }
        g_menu_append_submenu(countries, name, G_MENU_MODEL(cities));
        g_object_unref(cities);
        g_free(name);
    }
    ts_mullvad_clear(&list);
    return countries;
}

/* Appends menu as a section of sections, unless it's empty. */
static void append_section(GMenu *sections, GMenu *menu)
{
    if (g_menu_model_get_n_items(G_MENU_MODEL(menu)) > 0)
        g_menu_append_section(sections, NULL, G_MENU_MODEL(menu));
    g_object_unref(menu);
}

GMenu *ts_exit_node_menu_new(const TsSnapshot *snapshot, const ts_pins *pins, const char *action)
{
    GMenu *menu = g_menu_new(), *off = g_menu_new();
    GMenuItem *item = g_menu_item_new(_("_Off"), NULL);

    g_menu_item_set_action_and_target_value(item, action, g_variant_new_string(""));
    g_menu_append_item(off, item);
    g_object_unref(item);
    append_section(menu, off);
    if (snapshot != NULL && snapshot->ok) {
        GMenu *recommended = g_menu_new(), *tailnet = g_menu_new();
        GMenu *countries = mullvad_menu(snapshot, action);

        exit_node_menus(snapshot, pins, action, recommended, tailnet);
        append_section(menu, recommended);
        append_section(menu, tailnet);
        if (countries != NULL) {
            GMenu *mullvad = g_menu_new();

            g_menu_append_submenu(mullvad, _("_Mullvad"), G_MENU_MODEL(countries));
            g_object_unref(countries);
            append_section(menu, mullvad);
        }
    }
    return menu;
}

static int compare_texts(gconstpointer a, gconstpointer b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void append_shape(GString *shape, GMenuModel *menu);

/* An item's attributes and links, each after its length, so that no two items read the same, in
 * order of their names, as a menu keeps them in no order. */
static void append_item_shape(GString *shape, GMenuModel *menu, int i)
{
    GMenuAttributeIter *attributes = g_menu_model_iterate_item_attributes(menu, i);
    GMenuLinkIter *links = g_menu_model_iterate_item_links(menu, i);
    GPtrArray *parts = g_ptr_array_new_with_free_func(g_free);
    const char *name;
    GVariant *value;
    GMenuModel *link;

    while (g_menu_attribute_iter_get_next(attributes, &name, &value)) {
        char *printed = g_variant_print(value, TRUE);

        g_ptr_array_add(parts, g_strdup_printf("a%zu:%s%zu:%s", strlen(name), name,
                                               strlen(printed), printed));
        g_free(printed);
        g_variant_unref(value);
    }
    while (g_menu_link_iter_get_next(links, &name, &link)) {
        GString *linked = g_string_new(NULL);

        g_string_append_printf(linked, "l%zu:%s", strlen(name), name);
        append_shape(linked, link);
        g_ptr_array_add(parts, g_string_free(linked, FALSE));
        g_object_unref(link);
    }
    g_ptr_array_sort(parts, compare_texts);
    g_string_append_printf(shape, "[%u", parts->len);
    for (guint j = 0; j < parts->len; j++)
        g_string_append(shape, parts->pdata[j]);
    g_string_append_c(shape, ']');
    g_ptr_array_unref(parts);
    g_object_unref(links);
    g_object_unref(attributes);
}

static void append_shape(GString *shape, GMenuModel *menu)
{
    int n = g_menu_model_get_n_items(menu);

    g_string_append_printf(shape, "(%d", n);
    for (int i = 0; i < n; i++)
        append_item_shape(shape, menu, i);
    g_string_append_c(shape, ')');
}

char *ts_menu_shape(GMenuModel *menu)
{
    GString *shape = g_string_new(NULL);

    append_shape(shape, menu);
    return g_string_free(shape, FALSE);
}
