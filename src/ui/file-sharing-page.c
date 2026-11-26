#include "ui/file-sharing-page.h"

#include <adwaita.h>
#include <glib/gi18n.h>
#include <stdlib.h>
#include <string.h>

#include "core/drive.h"

struct _TsFileSharingPage {
    TsWindow *window;
    GtkWidget *widget;          /* an AdwPreferencesPage */
    AdwPreferencesGroup *group; /* this device's shares */
    GtkWidget *add;             /* Add Folder… */
    GPtrArray *rows;            /* the group's rows, which it owns */
    GPtrArray *buttons;         /* each share's Rename and Stop Sharing, which their rows own */
    GtkWidget *others_row;      /* where other devices' shares are, or why they can't be opened */
    GtkWidget *open;            /* Open in Files */
    char *key;                  /* what the rows show */
};

#define INTRO                                                                                      \
    _("Share folders on this device with your tailnet: devices the tailnet's policy lets in open " \
      "them in their file managers, through Taildrive.")

/* text, which it frees, as a string that lasts, as a translation does. */
static const char *lasting(char *text)
{
    const char *interned = g_intern_string(text);

    g_free(text);
    return interned;
}

ts_file_sharing_problem ts_file_sharing_refusal(const TsSnapshot *snapshot)
{
    /* Without a network map, as after a restart while disconnected, tailscaled refuses as if the
     * tailnet's policy didn't let this device share: it knows only once connected. */
    return snapshot != NULL && snapshot->status.backend_state == TS_BACKEND_RUNNING
               ? TS_FILE_SHARING_NOT_ALLOWED
               : TS_FILE_SHARING_DISCONNECTED;
}

ts_file_sharing_problem ts_file_sharing_unavailable(const TsSnapshot *snapshot)
{
    if (snapshot->drive_missing)
        return TS_FILE_SHARING_UNSUPPORTED;
    if (snapshot->drive_refused)
        return ts_file_sharing_refusal(snapshot);
    if (!snapshot->have_drive)
        return TS_FILE_SHARING_UNREAD;
    return TS_FILE_SHARING_AVAILABLE;
}

const char *ts_file_sharing_problem_text(ts_file_sharing_problem problem)
{
    switch (problem) {
    case TS_FILE_SHARING_UNSUPPORTED:
        return _("This tailscaled can't share folders: it's older than 1.64, or was built without "
                 "Taildrive.");
    case TS_FILE_SHARING_DISCONNECTED:
        return _("Connect to see the folders this device shares, and to share more.");
    case TS_FILE_SHARING_NOT_ALLOWED:
        /* Translators: an attribute's name, then a grant's, both as they are in the policy. */
        return lasting(g_strdup_printf(_("The tailnet's policy doesn't let this device share "
                                         "folders: an admin of the tailnet gives it the %s "
                                         "attribute in the policy's nodeAttrs, and grants the "
                                         "devices that may open them %s."),
                                       TS_DRIVE_SHARE_ATTR, TS_DRIVE_GRANT));
    case TS_FILE_SHARING_UNREAD:
        return _("The folders this device shares couldn't be read from tailscaled.");
    case TS_FILE_SHARING_AVAILABLE:
    default:
        return NULL;
    }
}

const char *ts_drive_access_problem(const TsSnapshot *snapshot)
{
    if (snapshot->drive_missing)
        return _("This tailscaled has no Taildrive: it's older than 1.64, or was built "
                 "without it.");
    /* Before the attribute, as the status lists none without a network map. */
    if (snapshot->status.backend_state != TS_BACKEND_RUNNING)
        return _("Connect to open other devices' folders.");
    if (!ts_status_self_has_cap(&snapshot->status, TS_DRIVE_ACCESS_ATTR))
        /* Translators: %s is an attribute's name, as it is in the policy. */
        return lasting(g_strdup_printf(_("The tailnet's policy doesn't let this device open other "
                                         "devices' folders: an admin of the tailnet gives it the "
                                         "%s attribute in the policy's nodeAttrs."),
                                       TS_DRIVE_ACCESS_ATTR));
    return NULL;
}

static void on_rename_clicked(GtkButton *button, gpointer data)
{
    TsFileSharingPage *page = data;

    ts_window_ask_rename_share(page->window,
                               g_object_get_data(G_OBJECT(button), TS_FILE_SHARING_SHARE));
}

static void on_stop_clicked(GtkButton *button, gpointer data)
{
    TsFileSharingPage *page = data;

    ts_window_stop_sharing_folder(page->window,
                                  g_object_get_data(G_OBJECT(button), TS_FILE_SHARING_SHARE));
}

/* A flat icon button for the share named name, with tooltip, a static string, unless the policy
 * locks it; label says what it does, for screen readers. */
static GtkWidget *share_button(TsFileSharingPage *page, const char *icon, const char *tooltip,
                               const char *label, const char *name, GCallback clicked)
{
    GtkWidget *button = gtk_button_new_from_icon_name(icon);

    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    g_object_set_data(G_OBJECT(button), "tooltip", (gpointer)tooltip);
    gtk_widget_add_css_class(button, "flat");
    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, label,
                                   -1);
    g_object_set_data_full(G_OBJECT(button), TS_FILE_SHARING_SHARE, g_strdup(name), g_free);
    g_signal_connect(button, "clicked", clicked, page);
    g_ptr_array_add(page->buttons, button);
    return button;
}

/* A row whose title and subtitle aren't markup, as they come from tailscaled. */
static GtkWidget *text_row(const char *title, const char *subtitle)
{
    GtkWidget *row = adw_action_row_new();

    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    if (subtitle != NULL)
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
    return row;
}

/* A share's row: its name, its folder, and whose rights tailscaled reads and writes it with when
 * they're another user's, with Rename and Stop Sharing. */
static GtkWidget *share_row(TsFileSharingPage *page, const ts_drive_share *share)
{
    gboolean other = share->as[0] != '\0' && strcmp(share->as, g_get_user_name()) != 0;
    /* Translators: a shared folder's path, then the user whose rights tailscaled uses for it. */
    char *about = other ? g_strdup_printf(_("%s, read and written as %s"), share->path, share->as)
                        : g_strdup(share->path);
    char *rename = g_strdup_printf(_("Rename %s"), share->name);
    char *stop = g_strdup_printf(_("Stop sharing %s"), share->name);
    GtkWidget *row = text_row(share->name, about);

    adw_preferences_row_set_title_selectable(ADW_PREFERENCES_ROW(row), TRUE);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row),
                              share_button(page, "document-edit-symbolic", _("Rename"), rename,
                                           share->name, G_CALLBACK(on_rename_clicked)));
    adw_action_row_add_suffix(ADW_ACTION_ROW(row),
                              share_button(page, "list-remove-symbolic", _("Stop Sharing"), stop,
                                           share->name, G_CALLBACK(on_stop_clicked)));
    g_free(stop);
    g_free(rename);
    g_free(about);
    return row;
}

/* What the rows show, as a key: the problem, then each share, each string after its length, as a
 * path may hold a line break. */
static char *rows_key(const TsSnapshot *snapshot, const char *problem)
{
    GString *key = g_string_new(problem != NULL ? problem : "");

    g_string_append_printf(key, "\n%d\n", snapshot->have_drive);
    for (size_t i = 0; snapshot->have_drive && i < snapshot->drive.n_shares; i++) {
        const ts_drive_share *s = &snapshot->drive.shares[i];

        g_string_append_printf(key, "%zu %s %zu %s %zu %s\n", strlen(s->name), s->name,
                               strlen(s->path), s->path, strlen(s->as), s->as);
    }
    return g_string_free(key, FALSE);
}

static void rebuild(TsFileSharingPage *page, const TsSnapshot *snapshot,
                    ts_file_sharing_problem problem)
{
    const char *text = ts_file_sharing_problem_text(problem);
    char *key = rows_key(snapshot, text);

    if (page->key != NULL && strcmp(page->key, key) == 0) {
        g_free(key);
        return;
    }
    g_free(page->key);
    page->key = key;
    for (guint i = 0; i < page->rows->len; i++)
        adw_preferences_group_remove(page->group, g_ptr_array_index(page->rows, i));
    g_ptr_array_set_size(page->rows, 0);
    g_ptr_array_set_size(page->buttons, 0); /* gone with their rows */
    if (text != NULL) {
        GtkWidget *row = text_row(text, NULL);

        /* Several lines, rather than cut short. */
        adw_action_row_set_title_lines(ADW_ACTION_ROW(row), 0);
        g_ptr_array_add(page->rows, row);
    }
    for (size_t i = 0; snapshot->have_drive && i < snapshot->drive.n_shares; i++)
        g_ptr_array_add(page->rows, share_row(page, &snapshot->drive.shares[i]));
    if (snapshot->have_drive && snapshot->drive.n_shares == 0) {
        GtkWidget *none = text_row(_("This device shares no folders"), NULL);

        gtk_widget_add_css_class(none, "dim-label");
        g_ptr_array_add(page->rows, none);
    }
    for (guint i = 0; i < page->rows->len; i++)
        adw_preferences_group_add(page->group, g_ptr_array_index(page->rows, i));
}

/* Says where other devices' folders are, or why they can't be opened, and lets Open in Files be
 * pressed just while they can. */
static void update_others(TsFileSharingPage *page, const TsSnapshot *snapshot)
{
    const char *problem = ts_drive_access_problem(snapshot);
    char *uri = problem == NULL ? ts_drive_folder_uri(snapshot->status.tailnet) : NULL;
    const char *subtitle = problem != NULL ? problem : uri != NULL ? uri : TS_DRIVE_URI;

    if (g_strcmp0(adw_action_row_get_subtitle(ADW_ACTION_ROW(page->others_row)), subtitle) != 0)
        adw_action_row_set_subtitle(ADW_ACTION_ROW(page->others_row), subtitle);
    gtk_widget_set_sensitive(page->open, problem == NULL);
    free(uri);
}

void ts_file_sharing_page_update(TsFileSharingPage *page, const TsSnapshot *snapshot)
{
    ts_item_state state = ts_window_get_item_state(page->window, TS_POLICY_TAILDRIVE);
    ts_file_sharing_problem problem = ts_file_sharing_unavailable(snapshot);
    const char *locked = ts_window_get_item_reason(page->window, TS_POLICY_TAILDRIVE);
    gboolean can_change = state == TS_ITEM_SHOWN && problem == TS_FILE_SHARING_AVAILABLE;

    rebuild(page, snapshot, problem);
    adw_preferences_group_set_description(page->group, locked != NULL ? locked : INTRO);
    gtk_widget_set_sensitive(page->add, can_change);
    gtk_widget_set_tooltip_text(page->add, locked);
    /* As the policies have it now, which may change while the shares stay as they were. */
    for (guint i = 0; i < page->buttons->len; i++) {
        GtkWidget *button = g_ptr_array_index(page->buttons, i);

        gtk_widget_set_sensitive(button, can_change);
        gtk_widget_set_tooltip_text(button, locked != NULL
                                                ? locked
                                                : g_object_get_data(G_OBJECT(button), "tooltip"));
    }
    update_others(page, snapshot);
}

TsFileSharingPage *ts_file_sharing_page_new(TsWindow *window)
{
    TsFileSharingPage *page = g_new0(TsFileSharingPage, 1);
    AdwPreferencesGroup *others;

    page->window = window;
    page->widget = adw_preferences_page_new();
    g_object_ref_sink(page->widget);
    page->group = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_description(page->group, INTRO);
    page->add = gtk_button_new_with_label(_("Add Folder…"));
    gtk_widget_add_css_class(page->add, "flat");
    gtk_widget_set_valign(page->add, GTK_ALIGN_END);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(page->add), "win.share-folder");
    adw_preferences_group_set_header_suffix(page->group, page->add);
    page->rows = g_ptr_array_new();
    page->buttons = g_ptr_array_new();
    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page->widget), page->group);

    others = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_title(others, _("Other Devices"));
    page->others_row = text_row(_("Folders shared with this device"), NULL);
    adw_action_row_set_subtitle_selectable(ADW_ACTION_ROW(page->others_row), TRUE);
    page->open = gtk_button_new_with_label(_("Open in Files"));
    gtk_widget_set_valign(page->open, GTK_ALIGN_CENTER);
    gtk_accessible_update_property(GTK_ACCESSIBLE(page->open), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   _("Open the folders other devices share with this one in the "
                                     "file manager"),
                                   -1);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(page->open), "win.open-shared-folders");
    adw_action_row_add_suffix(ADW_ACTION_ROW(page->others_row), page->open);
    adw_preferences_group_add(others, page->others_row);
    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page->widget), others);
    return page;
}

void ts_file_sharing_page_free(TsFileSharingPage *page)
{
    g_ptr_array_unref(page->rows);
    g_ptr_array_unref(page->buttons);
    g_free(page->key);
    g_object_unref(page->widget);
    g_free(page);
}

GtkWidget *ts_file_sharing_page_get_widget(TsFileSharingPage *page)
{
    return page->widget;
}
