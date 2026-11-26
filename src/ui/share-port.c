#include "ui/share-port.h"

#include <glib/gi18n.h>
#include <stdlib.h>

#include "core/serve.h"
#include "ui/accounts.h"
#include "ui/policy-file.h"
#include "ui/sharing-page.h"

const char *const ts_share_port_heading = N_("Share a Port");

/* The dialog's window, account and rows, kept on it. */
typedef struct {
    TsWindow *window;
    char *account;      /* the account it was opened on, as tailscaled showed it, or NULL */
    GtkWidget *local;   /* the local port */
    GtkWidget *whom;    /* the tailnet, or the internet too */
    GtkWidget *port;    /* the HTTPS port, of ts_serve_ports */
    GtkWidget *link;    /* says where the share will be */
    GtkWidget *problem; /* why it can't be shared, if it can't */
} SharePort;

static void share_port_free(gpointer data)
{
    SharePort *p = data;

    g_free(p->account);
    g_free(p);
}

static SharePort *share_port_of(AdwDialog *dialog)
{
    return g_object_get_data(G_OBJECT(dialog), "share-port");
}

/* Whether the internet is chosen, Funnel's choice showing. */
static gboolean funnel_chosen(SharePort *p)
{
    return gtk_widget_get_visible(p->whom) &&
           adw_combo_row_get_selected(ADW_COMBO_ROW(p->whom)) == 1;
}

static guint16 https_port(SharePort *p)
{
    guint i = adw_combo_row_get_selected(ADW_COMBO_ROW(p->port));

    return ts_serve_ports[i < TS_SERVE_N_PORTS ? i : 0];
}

/* Why sharing with the internet at port isn't allowed by the tailnet, for people, or NULL. */
static char *funnel_problem(const ts_status *status, guint16 port)
{
    char *ports, *text;

    switch (ts_share_allowed(status, true, port)) {
    case TS_SHARE_NO_FUNNEL:
        return g_strdup(_("The tailnet's policy doesn't let this device share with the internet: "
                          "an admin of the tailnet gives it the funnel attribute in the admin "
                          "console's access controls."));
    case TS_SHARE_FUNNEL_PORT:
        ports = ts_funnel_ports(status->self_caps, status->n_self_caps);
        text = ports != NULL ? g_strdup_printf(_("The tailnet lets this device share with the "
                                                 "internet only at ports %s."),
                                               ports)
                             : g_strdup(_("The tailnet lets this device share with the internet at "
                                          "no port."));
        free(ports);
        return text;
    case TS_SHARE_ALLOWED:
    case TS_SHARE_NO_NAME:
    case TS_SHARE_NO_HTTPS:
    default:
        return NULL;
    }
}

/*
 * Whether the local port text names can be shared at port, with the internet too if funnel,
 * against what the window read last, tailscaled's state, the tailnet's policy and the
 * administrator's, on the account the dialog opened on, in *ok; if it can't, why, or NULL while
 * text is blank.
 */
static char *problem_with(SharePort *p, const char *text, gboolean funnel, guint16 port,
                          gboolean *ok)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(p->window);
    const TsPolicy *policy = ts_window_get_policy(p->window);
    ts_sharing_problem unavailable;
    char *problem, *trimmed;
    guint16 local;
    gboolean blank;

    *ok = FALSE;
    /* Without what the window read, what's shared isn't known. */
    if (snapshot == NULL)
        return g_strdup(_("Tailscale can't be reached now."));
    /* Shared on another account, it would be shared where the user didn't mean it. */
    if (!ts_account_is_current(p->account, snapshot->have_profiles ? &snapshot->profile : NULL))
        return g_strdup(_("Tailscale has switched to another account since this opened."));
    if (!ts_policy_allows(&policy->policy, TS_POLICY_SERVE))
        /* Translators: a reason, as "Locked by this computer's administrator", as a sentence. */
        return g_strdup_printf(_("%s."), ts_policy_lock_reason(policy));
    if (funnel && !ts_policy_allows(&policy->policy, TS_POLICY_FUNNEL))
        /* Translators: why it's locked, as "Locked by this computer's administrator". */
        return g_strdup_printf(_("%s: sharing with the internet."), ts_policy_lock_reason(policy));
    unavailable = ts_sharing_unavailable(snapshot);
    /* The page's line for the operator is a heading; here it ends a sentence. */
    if (unavailable != TS_SHARING_AVAILABLE)
        return unavailable == TS_SHARING_NOT_OPERATOR
                   ? g_strdup_printf(_("%s."), ts_sharing_problem_text(unavailable))
                   : g_strdup(ts_sharing_problem_text(unavailable));
    if (funnel && (problem = funnel_problem(&snapshot->status, port)) != NULL)
        return problem;
    if (ts_shares_port_taken(&snapshot->shares, port))
        return g_strdup_printf(_("Something takes HTTPS port %u already: choose another."),
                               (unsigned)port);
    trimmed = g_strstrip(g_strdup(text));
    blank = trimmed[0] == '\0';
    g_free(trimmed);
    if (blank)
        return NULL;
    if (!ts_serve_parse_port(text, &local))
        return g_strdup(_("Give the local port as a number from 1 to 65535, such as 3000."));
    *ok = TRUE;
    return NULL;
}

/* Where the share would be, and who reaches it, for people; NULL without a name to share at. */
static char *link_text(const TsSnapshot *snapshot, gboolean funnel, guint16 port)
{
    ts_share share = {.kind = TS_SHARE_PROXY, .port = port, .https = true};
    char *link, *text;

    if (snapshot == NULL || snapshot->status.self.dns_name == NULL ||
        snapshot->status.self.dns_name[0] == '\0')
        return NULL;
    share.host = snapshot->status.self.dns_name;
    share.mount = (char *)"/";
    link = ts_share_link(&share, share.host);
    text = link != NULL ? g_strdup_printf(funnel ? _("At %s, for anyone on the internet")
                                                 : _("At %s, for devices on the tailnet"),
                                          link)
                        : NULL;
    free(link);
    return text;
}

/* Says why the port can't be shared, if it can't, and where it would be, and enables Share if it
 * can. */
static void update(AdwDialog *dialog)
{
    SharePort *p = share_port_of(dialog);
    ts_item_state funnel_state = ts_window_get_item_state(p->window, TS_POLICY_FUNNEL);
    gboolean ok, funnel;
    char *problem, *link;

    /* Hidden, Funnel isn't offered: the tailnet alone. */
    gtk_widget_set_visible(p->whom, funnel_state != TS_ITEM_HIDDEN);
    funnel = funnel_chosen(p);
    problem = problem_with(p, gtk_editable_get_text(GTK_EDITABLE(p->local)), funnel, https_port(p),
                           &ok);
    link = link_text(ts_window_get_snapshot(p->window), funnel, https_port(p));
    gtk_label_set_text(GTK_LABEL(p->problem), problem != NULL ? problem : "");
    gtk_widget_set_visible(p->problem, problem != NULL);
    gtk_label_set_text(GTK_LABEL(p->link), link != NULL ? link : "");
    gtk_widget_set_visible(p->link, link != NULL);
    adw_alert_dialog_set_response_enabled(ADW_ALERT_DIALOG(dialog), "share", ok);
    g_free(link);
    g_free(problem);
}

static void on_changed(GtkEditable *entry, gpointer data)
{
    (void)entry;
    update(data);
}

static void on_selected(GObject *row, GParamSpec *pspec, gpointer data)
{
    (void)row;
    (void)pspec;
    update(data);
}

/* The window read tailscaled's state again: the port is checked against it. */
static void on_updated(TsWindow *window, gpointer data)
{
    (void)window;
    update(data);
}

static void on_share(AdwAlertDialog *dialog, const char *response, gpointer data)
{
    SharePort *p = share_port_of(ADW_DIALOG(dialog));
    guint16 local;

    (void)response;
    (void)data;
    if (ts_serve_parse_port(gtk_editable_get_text(GTK_EDITABLE(p->local)), &local))
        ts_window_share_port(p->window, local, https_port(p), funnel_chosen(p), p->account);
}

/* A row that picks one of choices. */
static GtkWidget *choice_row(const char *title, const char *const *choices)
{
    GtkWidget *row = adw_combo_row_new();
    GtkStringList *list = gtk_string_list_new(choices);

    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(list));
    g_object_unref(list);
    return row;
}

static GtkWidget *note_label(const char *css_class)
{
    GtkWidget *label = gtk_label_new(NULL);

    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    /* As wide as the dialog's body at most, which the dialog follows. */
    gtk_label_set_max_width_chars(GTK_LABEL(label), 40);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_widget_add_css_class(label, css_class);
    return label;
}

AdwDialog *ts_share_port_dialog_new(TsWindow *window)
{
    const char *const whom[] = {_("The Tailnet"), _("The Internet"), NULL};
    const char *ports[TS_SERVE_N_PORTS + 1];
    char texts[TS_SERVE_N_PORTS][8];
    AdwDialog *dialog = adw_alert_dialog_new(
        TS_SHARE_PORT_HEADING, _("Share a web server that runs on this device, at a port of its "
                                 "own, over HTTPS at this device's name."));
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    SharePort *p = g_new0(SharePort, 1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget *list = gtk_list_box_new();
    guint free_port = 0;

    p->window = window;
    if (snapshot != NULL && snapshot->have_profiles)
        p->account = g_strdup(snapshot->profile.id);
    g_object_set_data_full(G_OBJECT(dialog), "share-port", p, share_port_free);
    for (guint i = 0; i < TS_SERVE_N_PORTS; i++) {
        g_snprintf(texts[i], sizeof texts[i], "%u", (unsigned)ts_serve_ports[i]);
        ports[i] = texts[i];
    }
    ports[TS_SERVE_N_PORTS] = NULL;
    /* The first HTTPS port nothing takes. */
    while (snapshot != NULL && free_port < TS_SERVE_N_PORTS - 1 &&
           ts_shares_port_taken(&snapshot->shares, ts_serve_ports[free_port]))
        free_port++;

    p->local = adw_entry_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(p->local), _("Local Port, such as 3000"));
    adw_entry_row_set_activates_default(ADW_ENTRY_ROW(p->local), TRUE);
    gtk_editable_set_max_width_chars(GTK_EDITABLE(p->local), 5);
    p->whom = choice_row(_("Share With"), whom);
    p->port = choice_row(_("HTTPS Port"), ports);
    adw_combo_row_set_selected(ADW_COMBO_ROW(p->port), free_port);
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(list, "boxed-list");
    gtk_list_box_append(GTK_LIST_BOX(list), p->local);
    gtk_list_box_append(GTK_LIST_BOX(list), p->whom);
    gtk_list_box_append(GTK_LIST_BOX(list), p->port);
    p->link = note_label("dim-label");
    gtk_label_set_selectable(GTK_LABEL(p->link), TRUE);
    p->problem = note_label("error");
    gtk_box_append(GTK_BOX(box), list);
    gtk_box_append(GTK_BOX(box), p->link);
    gtk_box_append(GTK_BOX(box), p->problem);
    adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(dialog), box);
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", _("_Cancel"), "share", _("_Share"),
                                   NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "share",
                                             ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "share");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
    adw_dialog_set_focus(dialog, p->local);
    update(dialog);
    g_signal_connect(p->local, "changed", G_CALLBACK(on_changed), dialog);
    g_signal_connect(p->whom, "notify::selected", G_CALLBACK(on_selected), dialog);
    g_signal_connect(p->port, "notify::selected", G_CALLBACK(on_selected), dialog);
    g_signal_connect_object(window, "updated", G_CALLBACK(on_updated), dialog, 0);
    g_signal_connect(dialog, "response::share", G_CALLBACK(on_share), NULL);
    return dialog;
}
