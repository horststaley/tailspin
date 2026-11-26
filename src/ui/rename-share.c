#include "ui/rename-share.h"

#include <glib/gi18n.h>
#include <string.h>

#include "core/drive.h"
#include "ui/accounts.h"
#include "ui/file-sharing-page.h"
#include "ui/policy-file.h"

/* The dialog's window, account and rows, kept on it. */
typedef struct {
    TsWindow *window;
    char *account;      /* the account it was opened on, as tailscaled showed it, or NULL */
    char *name;         /* the share's name */
    GtkWidget *entry;   /* the new name */
    GtkWidget *problem; /* why it can't be renamed so, if it can't */
} RenameShare;

static void rename_share_free(gpointer data)
{
    RenameShare *r = data;

    g_free(r->account);
    g_free(r->name);
    g_free(r);
}

static RenameShare *rename_share_of(AdwDialog *dialog)
{
    return g_object_get_data(G_OBJECT(dialog), "rename-share");
}

/*
 * Whether the share can be renamed as text says, against what the window read last, tailscaled's
 * state and the administrator's policy, on the account the dialog opened on, in *ok, the name
 * tailscaled would keep written to name, which has room for strlen(text) + 1 bytes; if it can't,
 * why, or NULL while text is blank or names the share as it is.
 */
static char *problem_with(RenameShare *r, const char *text, char *name, gboolean *ok)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(r->window);
    const TsPolicy *policy = ts_window_get_policy(r->window);
    ts_file_sharing_problem unavailable;

    *ok = FALSE;
    name[0] = '\0';
    if (snapshot == NULL)
        return g_strdup(_("Tailscale can't be reached now."));
    /* Renamed on another account, another share of the same name would be. */
    if (!ts_account_is_current(r->account, snapshot->have_profiles ? &snapshot->profile : NULL))
        return g_strdup(_("Tailscale has switched to another account since this opened."));
    if (!ts_policy_allows(&policy->policy, TS_POLICY_TAILDRIVE))
        /* Translators: a reason, as "Locked by this computer's administrator", as a sentence. */
        return g_strdup_printf(_("%s."), ts_policy_lock_reason(policy));
    unavailable = ts_file_sharing_unavailable(snapshot);
    if (unavailable != TS_FILE_SHARING_AVAILABLE)
        return g_strdup(ts_file_sharing_problem_text(unavailable));
    if (ts_drive_shares_find(&snapshot->drive, r->name) == NULL)
        /* Translators: %s is a shared folder's name. */
        return g_strdup_printf(_("This device no longer shares %s."), r->name);
    switch (ts_drive_name_normalize(text, name)) {
    case TS_DRIVE_NAME_EMPTY:
        return NULL;
    case TS_DRIVE_NAME_INVALID:
        return g_strdup(_("A share's name holds only the letters a to z, digits, spaces, "
                          "underscores and parentheses."));
    case TS_DRIVE_NAME_OK:
    default:
        break;
    }
    if (strcmp(name, r->name) == 0)
        return NULL;
    if (ts_drive_shares_find(&snapshot->drive, name) != NULL)
        return g_strdup_printf(_("Another folder is shared as %s."), name);
    *ok = TRUE;
    return NULL;
}

/* Says why the share can't be renamed so, if it can't, and enables Rename if it can. */
static void update(AdwDialog *dialog)
{
    RenameShare *r = rename_share_of(dialog);
    const char *text = gtk_editable_get_text(GTK_EDITABLE(r->entry));
    char *name = g_malloc(strlen(text) + 1);
    gboolean ok;
    char *problem = problem_with(r, text, name, &ok);

    gtk_label_set_text(GTK_LABEL(r->problem), problem != NULL ? problem : "");
    gtk_widget_set_visible(r->problem, problem != NULL);
    adw_alert_dialog_set_response_enabled(ADW_ALERT_DIALOG(dialog), "rename", ok);
    g_free(problem);
    g_free(name);
}

static void on_changed(GtkEditable *entry, gpointer data)
{
    (void)entry;
    update(data);
}

/* The window read tailscaled's state again: the name is checked against it. */
static void on_updated(TsWindow *window, gpointer data)
{
    (void)window;
    update(data);
}

static void on_rename(AdwAlertDialog *dialog, const char *response, gpointer data)
{
    RenameShare *r = rename_share_of(ADW_DIALOG(dialog));
    const char *text = gtk_editable_get_text(GTK_EDITABLE(r->entry));
    char *name = g_malloc(strlen(text) + 1);

    (void)response;
    (void)data;
    if (ts_drive_name_normalize(text, name) == TS_DRIVE_NAME_OK)
        ts_window_rename_share(r->window, r->name, name, r->account);
    g_free(name);
}

static GtkWidget *note_label(const char *text, const char *css_class)
{
    GtkWidget *label = gtk_label_new(text);

    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    /* As wide as the dialog's body at most, which the dialog follows. */
    gtk_label_set_max_width_chars(GTK_LABEL(label), 40);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_widget_add_css_class(label, css_class);
    return label;
}

AdwDialog *ts_rename_share_dialog_new(TsWindow *window, const char *name)
{
    /* Translators: %s is a shared folder's name, which the dialog's Name changes. */
    char *body = g_strdup_printf(_("Other devices open the folder shared as %s by this name."),
                                 name);
    AdwDialog *dialog = adw_alert_dialog_new(TS_RENAME_SHARE_HEADING, body);
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    RenameShare *r = g_new0(RenameShare, 1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget *list = gtk_list_box_new();

    r->window = window;
    r->name = g_strdup(name);
    if (snapshot != NULL && snapshot->have_profiles)
        r->account = g_strdup(snapshot->profile.id);
    g_object_set_data_full(G_OBJECT(dialog), "rename-share", r, rename_share_free);
    r->entry = adw_entry_row_new();
    /* Translators: a shared folder's name, as other devices see it. */
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r->entry), _("Name"));
    adw_entry_row_set_activates_default(ADW_ENTRY_ROW(r->entry), TRUE);
    gtk_editable_set_text(GTK_EDITABLE(r->entry), name);
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(list, "boxed-list");
    gtk_list_box_append(GTK_LIST_BOX(list), r->entry);
    r->problem = note_label(NULL, "error");
    gtk_box_append(GTK_BOX(box), list);
    gtk_box_append(GTK_BOX(box),
                   note_label(_("The letters a to z, digits, spaces, underscores and parentheses, "
                                "in lower case."),
                              "dim-label"));
    gtk_box_append(GTK_BOX(box), r->problem);
    adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(dialog), box);
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", _("_Cancel"), "rename",
                                   _("_Rename"), NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "rename",
                                             ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "rename");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
    adw_dialog_set_focus(dialog, r->entry);
    update(dialog);
    g_signal_connect(r->entry, "changed", G_CALLBACK(on_changed), dialog);
    g_signal_connect_object(window, "updated", G_CALLBACK(on_updated), dialog, 0);
    g_signal_connect(dialog, "response::rename", G_CALLBACK(on_rename), NULL);
    g_free(body);
    return dialog;
}
