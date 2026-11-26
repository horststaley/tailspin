#include "ui/control-server.h"

#include <glib/gi18n.h>
#include <stdlib.h>
#include <string.h>

#include "core/prefs.h"

const char *const ts_control_server_heading = N_("Change the Control Server");
const char *const ts_control_server_held = N_("This device's account stays on its server: log out "
                                              "first, or add an account on another server.");

/* The dialog's window and rows, kept on it. */
typedef struct {
    TsWindow *window;
    GtkWidget *entry;
    GtkWidget *problem; /* why the address can't be used, if it can't */
} ControlServer;

static ControlServer *control_server_of(AdwDialog *dialog)
{
    return g_object_get_data(G_OBJECT(dialog), "control-server");
}

/* Whether the address text names can be used, against what the window read last, in *ok; if it
 * can't, why, or NULL while text is blank. */
static const char *problem_with(const TsSnapshot *snapshot, const char *text, gboolean *ok)
{
    char *url = NULL;
    gboolean same;

    *ok = FALSE;
    if (snapshot == NULL)
        return _("Tailscale can't be reached now.");
    if (snapshot->status.backend_state != TS_BACKEND_NEEDS_LOGIN)
        return _("This device isn't logged out any more.");
    if (!ts_logged_out(snapshot->status.backend_state, &snapshot->prefs))
        return TS_CONTROL_SERVER_HELD;
    switch (ts_prefs_check_control_url(text, &url)) {
    case TS_CONTROL_URL_OK:
    case TS_CONTROL_URL_TAILSCALE:
        same = ts_prefs_uses_control_url(&snapshot->prefs, url);
        free(url);
        *ok = !same;
        return same ? _("Log In uses that server already.") : NULL;
    case TS_CONTROL_URL_BLANK:
        return NULL;
    case TS_CONTROL_URL_NOT_HTTPS:
        return _("Give the server's address starting with https://.");
    case TS_CONTROL_URL_BAD:
        return _("That isn't a server's address: give its host name or address, and its port and "
                 "path, if any, without a query or a user name.");
    }
    free(url);
    return NULL;
}

/* Says why the entry's address can't be used, if it can't, and enables Use This Server if it
 * can, and Use Tailscale's while another server is in use. */
static void update(AdwDialog *dialog)
{
    ControlServer *c = control_server_of(dialog);
    const TsSnapshot *snapshot = ts_window_get_snapshot(c->window);
    gboolean ok;
    const char *problem =
        problem_with(snapshot, gtk_editable_get_text(GTK_EDITABLE(c->entry)), &ok);

    gtk_label_set_text(GTK_LABEL(c->problem), problem != NULL ? problem : "");
    gtk_widget_set_visible(c->problem, problem != NULL);
    adw_alert_dialog_set_response_enabled(ADW_ALERT_DIALOG(dialog), "use", ok);
    if (adw_alert_dialog_has_response(ADW_ALERT_DIALOG(dialog), "tailscale"))
        adw_alert_dialog_set_response_enabled(
            ADW_ALERT_DIALOG(dialog), "tailscale",
            snapshot != NULL && ts_logged_out(snapshot->status.backend_state, &snapshot->prefs) &&
                !ts_prefs_tailscale_control(&snapshot->prefs));
}

/* The entry changed, or the window read tailscaled's state again: the address is checked again. */
static void on_update(gpointer instance, gpointer data)
{
    (void)instance;
    update(data);
}

/* Use This Server, or Use Tailscale's: the window changes to that server. */
static void on_response(AdwAlertDialog *dialog, const char *response, gpointer data)
{
    ControlServer *c = control_server_of(ADW_DIALOG(dialog));

    (void)data;
    ts_window_change_control_server(c->window,
                                    strcmp(response, "tailscale") == 0
                                        ? TS_TAILSCALE_CONTROL_URL
                                        : gtk_editable_get_text(GTK_EDITABLE(c->entry)));
}

AdwDialog *ts_control_server_dialog_new(TsWindow *window)
{
    AdwDialog *dialog = adw_alert_dialog_new(
        TS_CONTROL_SERVER_HEADING, _("Log In then logs in to this server, such as your own "
                                     "Headscale, instead of Tailscale's."));
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    ControlServer *c = g_new0(ControlServer, 1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget *list = gtk_list_box_new();
    gboolean other = snapshot != NULL && !ts_prefs_tailscale_control(&snapshot->prefs);

    c->window = window;
    g_object_set_data_full(G_OBJECT(dialog), "control-server", c, g_free);
    c->entry = adw_entry_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(c->entry),
                                  _("Server address, such as https://headscale.example.com"));
    adw_entry_row_set_activates_default(ADW_ENTRY_ROW(c->entry), TRUE);
    adw_entry_row_set_input_purpose(ADW_ENTRY_ROW(c->entry), GTK_INPUT_PURPOSE_URL);
    /* Another server in use is there to edit. */
    if (other)
        gtk_editable_set_text(GTK_EDITABLE(c->entry), snapshot->prefs.control_url);
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(list, "boxed-list");
    gtk_list_box_append(GTK_LIST_BOX(list), c->entry);
    c->problem = gtk_label_new(NULL);
    gtk_label_set_wrap(GTK_LABEL(c->problem), TRUE);
    /* As wide as the dialog's body at most, which the dialog follows. */
    gtk_label_set_max_width_chars(GTK_LABEL(c->problem), 40);
    gtk_label_set_xalign(GTK_LABEL(c->problem), 0);
    gtk_widget_add_css_class(c->problem, "error");
    gtk_box_append(GTK_BOX(box), list);
    gtk_box_append(GTK_BOX(box), c->problem);
    adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(dialog), box);
    adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "cancel", _("_Cancel"));
    if (other)
        adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "tailscale", _("Use _Tailscale's"));
    adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "use", _("_Use This Server"));
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "use", ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "use");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
    adw_dialog_set_focus(dialog, c->entry);
    update(dialog);
    g_signal_connect(c->entry, "changed", G_CALLBACK(on_update), dialog);
    g_signal_connect_object(window, "updated", G_CALLBACK(on_update), dialog, 0);
    g_signal_connect(dialog, "response::use", G_CALLBACK(on_response), NULL);
    g_signal_connect(dialog, "response::tailscale", G_CALLBACK(on_response), NULL);
    return dialog;
}
