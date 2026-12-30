#include "ui/automatic-page.h"

#include <adwaita.h>
#include <glib/gi18n.h>
#include <string.h>

struct _TsAutomaticPage {
    TsWindow *window;
    GtkWidget *widget; /* an AdwPreferencesPage */
    AdwPreferencesGroup *group;
    GtkWidget *use;
    GtkWidget *recommended;
    GtkWidget *recommended_value;
    GtkWidget *recommended_arrow;
    char *recommended_id; /* the node the Recommended row leads to, or NULL */
};

static void on_use_toggled(GObject *row, GParamSpec *pspec, gpointer data)
{
    TsAutomaticPage *page = data;

    (void)pspec;
    if (ts_window_is_updating(page->window))
        return;
    ts_window_set_auto_exit_node(page->window, adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
}

static void on_recommended_activated(AdwActionRow *row, gpointer data)
{
    TsAutomaticPage *page = data;
    char *id = g_strdup(page->recommended_id); /* showing the node updates this page */

    (void)row;
    if (id != NULL)
        ts_window_show_peer(page->window, id);
    g_free(id);
}

TsAutomaticPage *ts_automatic_page_new(TsWindow *window)
{
    TsAutomaticPage *page = g_new0(TsAutomaticPage, 1);

    page->window = window;
    page->widget = adw_preferences_page_new();
    g_object_ref_sink(page->widget);
    page->group = ADW_PREFERENCES_GROUP(adw_preferences_group_new());

    page->use = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(page->use), _("Choose Automatically"));
    g_signal_connect(page->use, "notify::active", G_CALLBACK(on_use_toggled), page);
    adw_preferences_group_add(page->group, page->use);

    page->recommended = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(page->recommended), _("Recommended"));
    page->recommended_value = gtk_label_new(NULL);
    gtk_label_set_ellipsize(GTK_LABEL(page->recommended_value), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(page->recommended_value, "dim-label");
    page->recommended_arrow = gtk_image_new_from_icon_name("go-next-symbolic");
    adw_action_row_add_suffix(ADW_ACTION_ROW(page->recommended), page->recommended_value);
    adw_action_row_add_suffix(ADW_ACTION_ROW(page->recommended), page->recommended_arrow);
    g_signal_connect(page->recommended, "activated", G_CALLBACK(on_recommended_activated), page);
    adw_preferences_group_add(page->group, page->recommended);

    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page->widget), page->group);
    return page;
}

void ts_automatic_page_free(TsAutomaticPage *page)
{
    g_free(page->recommended_id);
    g_object_unref(page->widget);
    g_free(page);
}

GtkWidget *ts_automatic_page_get_widget(TsAutomaticPage *page)
{
    return page->widget;
}

/* Why the page can't offer the choice, as markup for the group's description: the version
 * tailscaled says, without its build's suffix, escaped, as it's text from tailscaled. */
static char *unsupported(const char *version)
{
    size_t n = strcspn(version, "-");
    char *shown, *escaped, *text;

    if (n == 0)
        return g_strdup(_("Choosing the exit node automatically needs tailscaled 1.86 or newer, "
                          "and this device's tailscaled doesn't say which version it is."));
    shown = g_strndup(version, n);
    escaped = g_markup_escape_text(shown, -1);
    /* A negative precision is taken as none (C11 7.21.6.1): the escaped version is written whole. */
    /* Translators: %.*s is tailscaled's version, as "1.84.0". */
    text = g_strdup_printf(_("Choosing the exit node automatically needs tailscaled 1.86 or newer, "
                             "and this device's is %.*s."),
                           -1, escaped);
    g_free(escaped);
    g_free(shown);
    return text;
}

void ts_automatic_page_update(TsAutomaticPage *page, const ts_status *status, const ts_prefs *prefs,
                              const ts_suggestion *suggestion)
{
    const ts_peer *recommended = ts_suggestion_find(suggestion, status);
    gboolean supported = ts_auto_exit_node_supported(status->version);
    gboolean on = ts_prefs_uses_auto_exit_node(prefs);
    gboolean offered = ts_prefs_advertises_exit_node(prefs);
    gboolean usable = ts_window_get_item_state(page->window, TS_POLICY_EXIT_NODES) == TS_ITEM_SHOWN;
    const char *locked = ts_window_get_item_reason(page->window, TS_POLICY_EXIT_NODES);
    char *description = supported ? g_strdup(_("Tailscale uses the exit node it recommends, and "
                                               "moves to another as conditions change."))
                                   : unsupported(status->version);
    const char *subtitle;

    adw_preferences_group_set_description(page->group, description);
    g_free(description);
    gtk_widget_set_visible(page->use, supported);
    gtk_widget_set_visible(page->recommended, supported);
    if (locked != NULL) /* the switch shows what tailscaled does, but can't change it */
        subtitle = locked;
    else if (on && strncmp(prefs->exit_node_id, "auto:", 5) == 0)
        subtitle = _("Tailscale hasn't chosen one yet, and blocks internet traffic till it has");
    else if (!on && offered)
        subtitle = _("This device offers to be an exit node, so it can't use one");
    else if (!on && recommended == NULL)
        subtitle = _("Tailscale recommends no exit node now");
    else
        subtitle = _("Use the exit node Tailscale recommends, whichever it is");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(page->use), subtitle);
    /* Setting the switch cancels a toggle the user has just begun: it's left alone if it agrees. */
    if (!adw_switch_row_get_active(ADW_SWITCH_ROW(page->use)) != !on)
        adw_switch_row_set_active(ADW_SWITCH_ROW(page->use), on);
    gtk_widget_set_sensitive(page->use, usable && (on || (recommended != NULL && !offered)));

    gtk_label_set_text(GTK_LABEL(page->recommended_value),
                       /* Translators: no exit node is recommended. */
                       recommended != NULL ? recommended->name : C_("exit node", "None"));
    gtk_widget_set_visible(page->recommended_arrow, recommended != NULL);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(page->recommended), recommended != NULL);
    g_free(page->recommended_id);
    page->recommended_id = recommended != NULL ? g_strdup(recommended->id) : NULL;
}
