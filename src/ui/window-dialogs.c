#include "ui/window-dialogs.h"

#include <glib/gi18n.h>
#include <string.h>

#include "ui/about.h"
#include "ui/accounts.h"
#include "ui/control-server.h"
#include "ui/offer-route.h"
#include "ui/preferences.h"
#include "ui/share-port.h"

struct _TsWindowDialogs {
    AdwDialog *permission_dialog; /* says who may change tailscaled's settings, while it's open */
    AdwDialog *about;             /* the About window, while it's open */
    AdwDialog *preferences;       /* the preferences window, while it's open */
    AdwDialog *offer_route;       /* the dialog that offers a subnet route, while it's open */
    AdwDialog *share_port;        /* the dialog that shares a port, while it's open */
    AdwDialog *control_server;    /* the dialog that changes the control server, while it's open */
};

TsWindowDialogs *ts_window_dialogs_new(void)
{
    return g_new0(TsWindowDialogs, 1);
}

/* Stops a dialog still open clearing its pointer here, which goes. */
static void forget(AdwDialog **dialog)
{
    if (*dialog != NULL)
        g_object_remove_weak_pointer(G_OBJECT(*dialog), (gpointer *)dialog);
}

/* Keeps a dialog just made in *dialog till it goes. */
static AdwDialog *keep(AdwDialog **dialog, AdwDialog *made)
{
    *dialog = made;
    g_object_add_weak_pointer(G_OBJECT(made), (gpointer *)dialog);
    return made;
}

void ts_window_dialogs_free(TsWindowDialogs *dialogs)
{
    /* The About window outlives the window, kept as long as the application runs. */
    if (dialogs->about != NULL)
        g_signal_handlers_disconnect_by_data(dialogs->about, dialogs);
    /* A permission dialog still open mustn't tell this struct, freed, that it closed. Its pointer
     * is the dialog's or NULL here, as keep() has it: libadwaita drops a dialog whose window goes
     * without emitting "closed". */
    if (dialogs->permission_dialog != NULL)
        g_signal_handlers_disconnect_by_data(dialogs->permission_dialog, dialogs);
    forget(&dialogs->permission_dialog);
    forget(&dialogs->preferences);
    forget(&dialogs->offer_route);
    forget(&dialogs->share_port);
    forget(&dialogs->control_server);
    g_free(dialogs);
}

GtkWidget *ts_window_command_label(const char *text)
{
    GtkWidget *label = gtk_label_new(text);

    gtk_label_set_selectable(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_widget_add_css_class(label, "monospace");
    return label;
}

static void on_permission_dialog_closed(AdwDialog *dialog, gpointer data)
{
    TsWindowDialogs *dialogs = data;

    (void)dialog;
    forget(&dialogs->permission_dialog);
    dialogs->permission_dialog = NULL;
}

void ts_window_dialogs_show_operator(TsWindowDialogs *dialogs, GtkWidget *parent,
                                     const char *heading, const char *body)
{
    char *text;

    if (dialogs->permission_dialog != NULL)
        return;
    keep(&dialogs->permission_dialog, adw_alert_dialog_new(heading, NULL));
    adw_alert_dialog_set_body(ADW_ALERT_DIALOG(dialogs->permission_dialog), body);
    text = ts_operator_command(g_get_user_name());
    adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(dialogs->permission_dialog),
                                     ts_window_command_label(text));
    adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialogs->permission_dialog), "close",
                                  _("_Close"));
    g_signal_connect(dialogs->permission_dialog, "closed",
                     G_CALLBACK(on_permission_dialog_closed), dialogs);
    adw_dialog_present(dialogs->permission_dialog, parent);
    g_free(text);
}

static void on_logout_response(AdwAlertDialog *dialog, const char *response, gpointer data)
{
    if (strcmp(response, "logout") == 0)
        ts_window_logout_confirmed(TS_WINDOW(data),
                                   g_object_get_data(G_OBJECT(dialog), "account"));
}

void ts_window_dialogs_ask_logout(TsWindow *window, const char *body, const char *account)
{
    AdwDialog *dialog = adw_alert_dialog_new(_("Log Out?"), NULL);

    adw_alert_dialog_set_body(ADW_ALERT_DIALOG(dialog), body); /* plain text, not markup */
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", _("_Cancel"), "logout",
                                   _("_Log Out"), NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "logout",
                                             ADW_RESPONSE_DESTRUCTIVE);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "cancel");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
    if (account != NULL)
        g_object_set_data_full(G_OBJECT(dialog), "account", g_strdup(account), g_free);
    g_signal_connect_object(dialog, "response", G_CALLBACK(on_logout_response), window, 0);
    ts_window_present_dialog(window, dialog);
}

/*
 * Keeps an About window as long as the application runs: libadwaita's Save As… on its
 * troubleshooting page holds no reference to it while the file chooser is open, and the tray's
 * menu can close it meanwhile, and the window too, while an action keeps Tailspin running.
 */
static void keep_about(TsWindow *window, AdwDialog *about)
{
    GApplication *app = g_application_get_default();
    GObject *holder = app != NULL ? G_OBJECT(app) : G_OBJECT(window);
    GPtrArray *abouts = g_object_get_data(holder, "tailspin-abouts");

    if (abouts == NULL) {
        abouts = g_ptr_array_new_with_free_func(g_object_unref);
        g_object_set_data_full(holder, "tailspin-abouts", abouts,
                               (GDestroyNotify)g_ptr_array_unref);
    }
    g_ptr_array_add(abouts, g_object_ref_sink(about));
}

/* An About window is kept after it closes (see keep_about), but never shown again. */
static void on_about_closed(AdwDialog *dialog, gpointer data)
{
    TsWindowDialogs *dialogs = data;

    if (dialogs->about == dialog)
        dialogs->about = NULL;
    g_signal_handlers_disconnect_by_data(dialog, dialogs);
}

AdwDialog *ts_window_dialogs_about(TsWindowDialogs *dialogs, TsWindow *window,
                                   const TsSnapshot *snapshot, const char *error)
{
    /* One at a time: asked again while it's open, it stays as it is. */
    if (dialogs->about == NULL) {
        dialogs->about = ts_about_dialog_new(snapshot, error);
        keep_about(window, dialogs->about);
        g_signal_connect(dialogs->about, "closed", G_CALLBACK(on_about_closed), dialogs);
    }
    return dialogs->about;
}

/* One at a time: asked again while it's open, each stays as it is. */

AdwDialog *ts_window_dialogs_preferences(TsWindowDialogs *dialogs, TsWindow *window,
                                         TsSettings *settings)
{
    return dialogs->preferences != NULL
               ? dialogs->preferences
               : keep(&dialogs->preferences, ts_preferences_new(window, settings));
}

AdwDialog *ts_window_dialogs_offer_route(TsWindowDialogs *dialogs, TsWindow *window)
{
    return dialogs->offer_route != NULL
               ? dialogs->offer_route
               : keep(&dialogs->offer_route, ts_offer_route_dialog_new(window));
}

AdwDialog *ts_window_dialogs_share_port(TsWindowDialogs *dialogs, TsWindow *window)
{
    return dialogs->share_port != NULL
               ? dialogs->share_port
               : keep(&dialogs->share_port, ts_share_port_dialog_new(window));
}

AdwDialog *ts_window_dialogs_control_server(TsWindowDialogs *dialogs, TsWindow *window)
{
    return dialogs->control_server != NULL
               ? dialogs->control_server
               : keep(&dialogs->control_server, ts_control_server_dialog_new(window));
}

void ts_window_dialogs_update_preferences(TsWindowDialogs *dialogs)
{
    if (dialogs->preferences != NULL)
        ts_preferences_update(dialogs->preferences);
}
