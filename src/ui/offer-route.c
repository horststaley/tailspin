#include "ui/offer-route.h"

#include <glib/gi18n.h>
#include <string.h>

#include "core/prefs.h"
#include "ui/accounts.h"

const char *const ts_offer_route_heading = N_("Offer a Subnet Route");

/* The dialog's window, account and rows, kept on it. */
typedef struct {
    TsWindow *window;
    char *account;      /* the account it was opened on, as tailscaled showed it, or NULL */
    GtkWidget *entry;
    GtkWidget *problem; /* why the network can't be offered, if it can't */
} OfferRoute;

static void offer_route_free(gpointer data)
{
    OfferRoute *o = data;

    g_free(o->account);
    g_free(o);
}

static OfferRoute *offer_route_of(AdwDialog *dialog)
{
    return g_object_get_data(G_OBJECT(dialog), "offer-route");
}

/* Whether the network text names can be offered, against what the window read last, tailscaled's
 * state and the administrator's policy, on account, in *ok; if it can't, why, or NULL while text
 * is blank. */
static char *problem_with(const TsSnapshot *snapshot, const TsPolicy *policy, const char *account,
                          const char *text, gboolean *ok)
{
    gboolean exit_node_locked = !ts_policy_allows(&policy->policy, TS_POLICY_RUN_EXIT_NODE);
    char route[TS_PREFIX_TEXT_SIZE];
    ts_route_check verdict;
    char *trimmed;
    gboolean blank;

    *ok = FALSE;
    /* Without what the window read, the routes offered aren't known. */
    if (snapshot == NULL)
        return g_strdup(_("Tailscale can't be reached now."));
    /* Offered on another account, it would be offered where the user didn't mean it. */
    if (!ts_account_is_current(account, snapshot->have_profiles ? &snapshot->profile : NULL))
        return g_strdup(_("Tailscale has switched to another account since this opened."));
    verdict = ts_prefs_check_route(&snapshot->prefs, text, exit_node_locked, route);
    *ok = verdict == TS_ROUTE_OK;
    switch (verdict) {
    case TS_ROUTE_OK:
        return NULL;
    case TS_ROUTE_NOT_PREFIX:
        trimmed = g_strstrip(g_strdup(text));
        blank = trimmed[0] == '\0';
        g_free(trimmed);
        return blank ? NULL
                     : g_strdup(_("Give the network as an address and a prefix length, such as "
                                  "192.168.1.0/24."));
    case TS_ROUTE_HOST_BITS:
        return g_strdup_printf(_("The address has bits set past the prefix length: the network is "
                                 "%s."),
                               route);
    case TS_ROUTE_DEFAULT:
        if (exit_node_locked)
            /* Translators: why it's locked, as "Locked by this computer's administrator". */
            return g_strdup_printf(_("%s: a default route makes this device an exit node."),
                                   ts_policy_lock_reason(policy));
        return g_strdup(_("That's a default route, which makes this device an exit node, as Run as "
                          "Exit Node does."));
    case TS_ROUTE_BAD_VIA:
        return g_strdup(_("A 4via6 route needs a prefix length of 96 or more, and a site ID of "
                          "0xffff or less."));
    case TS_ROUTE_OFFERED:
        return g_strdup_printf(_("This device offers %s already."), route);
    case TS_ROUTE_EXIT_LOCKED:
        /* As tailscaled writes routes, an IPv6 one has colons, and an IPv4 one none. */
        /* Translators: why it's locked, as "Locked by this computer's administrator", then IPv4
         * or IPv6. */
        return g_strdup_printf(_("%s: with the routes this device offers, that covers every %s "
                                 "address, which makes this device an exit node."),
                               ts_policy_lock_reason(policy),
                               strchr(route, ':') != NULL ? "IPv6" : "IPv4");
    }
    return NULL;
}

/* Says why the entry's network can't be offered, if it can't, and enables Offer if it can. */
static void update(AdwDialog *dialog)
{
    OfferRoute *o = offer_route_of(dialog);
    const TsSnapshot *snapshot = ts_window_get_snapshot(o->window);
    gboolean ok;
    char *problem = problem_with(snapshot, ts_window_get_policy(o->window), o->account,
                                 gtk_editable_get_text(GTK_EDITABLE(o->entry)), &ok);

    gtk_label_set_text(GTK_LABEL(o->problem), problem != NULL ? problem : "");
    gtk_widget_set_visible(o->problem, problem != NULL);
    adw_alert_dialog_set_response_enabled(ADW_ALERT_DIALOG(dialog), "offer", ok);
    g_free(problem);
}

static void on_changed(GtkEditable *entry, gpointer data)
{
    (void)entry;
    update(data);
}

/* The window read tailscaled's state again: the network is checked against it. */
static void on_updated(TsWindow *window, gpointer data)
{
    (void)window;
    update(data);
}

static void on_offer(AdwAlertDialog *dialog, const char *response, gpointer data)
{
    OfferRoute *o = offer_route_of(ADW_DIALOG(dialog));

    (void)response;
    (void)data;
    ts_window_offer_route(o->window, gtk_editable_get_text(GTK_EDITABLE(o->entry)), o->account);
}

AdwDialog *ts_offer_route_dialog_new(TsWindow *window)
{
    AdwDialog *dialog = adw_alert_dialog_new(
        TS_OFFER_ROUTE_HEADING, _("Devices on the tailnet that use subnet routes reach the network "
                                  "through this device, once the route is approved."));
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    OfferRoute *o = g_new0(OfferRoute, 1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget *list = gtk_list_box_new();

    o->window = window;
    if (snapshot != NULL && snapshot->have_profiles)
        o->account = g_strdup(snapshot->profile.id);
    g_object_set_data_full(G_OBJECT(dialog), "offer-route", o, offer_route_free);
    o->entry = adw_entry_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(o->entry), _("Network, such as 192.168.1.0/24"));
    adw_entry_row_set_activates_default(ADW_ENTRY_ROW(o->entry), TRUE);
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(list, "boxed-list");
    gtk_list_box_append(GTK_LIST_BOX(list), o->entry);
    o->problem = gtk_label_new(NULL);
    gtk_label_set_wrap(GTK_LABEL(o->problem), TRUE);
    /* As wide as the dialog's body at most, which the dialog follows. */
    gtk_label_set_max_width_chars(GTK_LABEL(o->problem), 40);
    gtk_label_set_xalign(GTK_LABEL(o->problem), 0);
    gtk_widget_add_css_class(o->problem, "error");
    gtk_box_append(GTK_BOX(box), list);
    gtk_box_append(GTK_BOX(box), o->problem);
    adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(dialog), box);
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", _("_Cancel"), "offer", _("_Offer"),
                                   NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "offer",
                                             ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "offer");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
    adw_dialog_set_focus(dialog, o->entry);
    update(dialog);
    g_signal_connect(o->entry, "changed", G_CALLBACK(on_changed), dialog);
    g_signal_connect_object(window, "updated", G_CALLBACK(on_updated), dialog, 0);
    g_signal_connect(dialog, "response::offer", G_CALLBACK(on_offer), NULL);
    return dialog;
}
