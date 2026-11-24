#include "ui/preferences.h"

#include "ui/files.h"

/* The dialog's rows, kept on it. */
typedef struct {
    TsWindow *window;
    TsSettings *settings;
    GtkWidget *tray_icon;
    GtkWidget *refresh;
    GtkWidget *notifications;
    GtkWidget *taildrop; /* its group, which the administrator's policy may hide */
    GtkWidget *auto_save;
} Preferences;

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

    group = add_group(ADW_PREFERENCES_PAGE(page), "Notifications");
    p->notifications = switch_row(group, "Show Notifications", "",
                                  G_CALLBACK(on_notifications_toggled), dialog);

    group = add_group(ADW_PREFERENCES_PAGE(page), "Taildrop");
    p->taildrop = GTK_WIDGET(group);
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
    ts_item_state taildrop = ts_window_get_item_state(p->window, TS_POLICY_TAILDROP);
    const char *locked = ts_window_get_item_reason(p->window, TS_POLICY_TAILDROP);

    adw_switch_row_set_active(ADW_SWITCH_ROW(p->tray_icon), ts_settings_get_tray_icon(p->settings));
    adw_switch_row_set_active(ADW_SWITCH_ROW(p->notifications),
                              ts_settings_get_notifications(p->settings));
    adw_action_row_set_subtitle(ADW_ACTION_ROW(p->notifications),
                                ts_window_tells_of_files(p->window)
                                    ? "When another app or tailscaled connects or disconnects, or "
                                      "a login is needed again, while no Tailspin window is "
                                      "active; and when files come, or a device you watch "
                                      "changes, while the full window isn't"
                                    : "When another app or tailscaled connects or disconnects, or "
                                      "a login is needed again, while no Tailspin window is "
                                      "active; and when a device you watch changes, while the "
                                      "full window isn't");
    /* Set only when it changed, as setting it rewrites what the user may be typing in it. */
    if (adw_spin_row_get_value(ADW_SPIN_ROW(p->refresh)) != ts_settings_get_refresh_seconds(p->settings))
        adw_spin_row_set_value(ADW_SPIN_ROW(p->refresh), ts_settings_get_refresh_seconds(p->settings));
    adw_switch_row_set_active(ADW_SWITCH_ROW(p->auto_save), files != NULL && ts_files_get_auto_save(files));
    adw_action_row_set_subtitle(ADW_ACTION_ROW(p->auto_save), locked != NULL ? locked : where);
    gtk_widget_set_sensitive(p->auto_save, files != NULL && taildrop == TS_ITEM_SHOWN);
    gtk_widget_set_visible(p->taildrop, taildrop != TS_ITEM_HIDDEN);
    g_free(where);
}
