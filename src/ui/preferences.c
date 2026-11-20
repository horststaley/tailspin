#include "ui/preferences.h"

#include "ui/files.h"

/* The dialog's rows, kept on it. */
typedef struct {
    TsWindow *window;
    TsSettings *settings;
    GtkWidget *tray_icon;
    GtkWidget *refresh;
    GtkWidget *auto_save;
    gboolean updating; /* rows are being set from the settings, not by the user */
} Preferences;

static Preferences *preferences_of(AdwDialog *dialog)
{
    return g_object_get_data(G_OBJECT(dialog), "preferences");
}

/*
 * A row set back within its own handler, as a change that couldn't be kept is, has the handler run
 * again once it returns, with the value set back: GLib doesn't nest a notification in one of its
 * kind, it starts the first again. So a handler does nothing when its row shows what the settings
 * hold (and ts_files_set_auto_save nothing when saving as files come is so already).
 */
static void on_tray_icon_toggled(GObject *row, GParamSpec *pspec, gpointer data)
{
    AdwDialog *dialog = data;
    Preferences *p = preferences_of(dialog);
    gboolean shown = adw_switch_row_get_active(ADW_SWITCH_ROW(row));

    (void)pspec;
    if (p->updating || shown == ts_settings_get_tray_icon(p->settings))
        return;
    ts_window_set_tray_icon(p->window, shown);
    ts_preferences_update(dialog);
}

static void on_refresh_changed(GObject *row, GParamSpec *pspec, gpointer data)
{
    AdwDialog *dialog = data;
    Preferences *p = preferences_of(dialog);
    guint seconds = (guint)adw_spin_row_get_value(ADW_SPIN_ROW(row));

    (void)pspec;
    if (p->updating || seconds == ts_settings_get_refresh_seconds(p->settings))
        return;
    ts_window_set_refresh_seconds(p->window, seconds);
    ts_preferences_update(dialog);
}

static void on_auto_save_toggled(GObject *row, GParamSpec *pspec, gpointer data)
{
    AdwDialog *dialog = data;
    Preferences *p = preferences_of(dialog);
    TsFiles *files = ts_window_get_files(p->window);

    (void)pspec;
    if (p->updating || files == NULL)
        return;
    /* Turned on, it asks for the folder, and stays on meanwhile, on this device's page too. */
    ts_files_set_auto_save(files, adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
    ts_window_files_changed(p->window);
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

AdwDialog *ts_preferences_new(TsWindow *window, TsSettings *settings)
{
    AdwDialog *dialog = adw_preferences_dialog_new();
    GtkWidget *page = adw_preferences_page_new();
    Preferences *p = g_new0(Preferences, 1);
    AdwPreferencesGroup *group;

    p->window = window;
    p->settings = settings;
    g_object_set_data_full(G_OBJECT(dialog), "preferences", p, g_free);
    adw_dialog_set_title(dialog, TS_PREFERENCES_TITLE);

    group = add_group(ADW_PREFERENCES_PAGE(page), "Window");
    p->tray_icon = switch_row(group, "Show the Icon in the Tray",
                              "While a tray shows it, closing the window leaves Tailspin running there",
                              G_CALLBACK(on_tray_icon_toggled), dialog);
    p->refresh = adw_spin_row_new_with_range(TS_SETTINGS_REFRESH_MIN, TS_SETTINGS_REFRESH_MAX, 1);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(p->refresh), "Refresh Every");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(p->refresh),
                                "Seconds between readings of Tailscale's state");
    g_signal_connect(p->refresh, "notify::value", G_CALLBACK(on_refresh_changed), dialog);
    adw_preferences_group_add(group, p->refresh);

    group = add_group(ADW_PREFERENCES_PAGE(page), "Taildrop");
    p->auto_save = switch_row(group, "Save Received Files as They Come", "",
                              G_CALLBACK(on_auto_save_toggled), dialog);
    /* The folder's name, from the disk, is text, not markup. */
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(p->auto_save), FALSE);

    adw_preferences_dialog_add(ADW_PREFERENCES_DIALOG(dialog), ADW_PREFERENCES_PAGE(page));
    ts_preferences_update(dialog);
    return dialog;
}

void ts_preferences_update(AdwDialog *dialog)
{
    Preferences *p = preferences_of(dialog);
    TsFiles *files = ts_window_get_files(p->window);
    const char *folder = files != NULL ? ts_files_get_receive_folder(files) : NULL;
    char *where = folder != NULL ? g_filename_display_name(folder) : g_strdup("Into a folder you choose");

    p->updating = TRUE;
    adw_switch_row_set_active(ADW_SWITCH_ROW(p->tray_icon), ts_settings_get_tray_icon(p->settings));
    /* Set only when it changed, as setting it rewrites what the user may be typing in it. */
    if (adw_spin_row_get_value(ADW_SPIN_ROW(p->refresh)) != ts_settings_get_refresh_seconds(p->settings))
        adw_spin_row_set_value(ADW_SPIN_ROW(p->refresh), ts_settings_get_refresh_seconds(p->settings));
    /* On while its folder is asked for, as the user turned it on. */
    adw_switch_row_set_active(ADW_SWITCH_ROW(p->auto_save),
                              folder != NULL || (files != NULL && ts_files_choosing_receive_folder(files)));
    adw_action_row_set_subtitle(ADW_ACTION_ROW(p->auto_save), where);
    gtk_widget_set_sensitive(p->auto_save, files != NULL);
    p->updating = FALSE;
    g_free(where);
}
