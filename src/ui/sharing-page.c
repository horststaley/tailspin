#include "ui/sharing-page.h"

#include <adwaita.h>
#include <glib/gi18n.h>
#include <stdlib.h>
#include <string.h>

#include "core/serve.h"
#include "ui/accounts.h"

struct _TsSharingPage {
    TsWindow *window;
    GtkWidget *widget; /* an AdwPreferencesPage */
    AdwPreferencesGroup *group;
    GtkWidget *share;  /* Share a Port… */
    GPtrArray *rows;   /* the group's rows, which it owns */
    GPtrArray *stops;  /* the shares' stop buttons, which their rows own */
    char *key;         /* what the rows show */
};

#define INTRO                                                                                      \
    _("Share a web server that runs on this device: devices on your tailnet reach it over HTTPS "  \
      "at this device's name, through Tailscale Serve, and with Funnel, anyone on the internet "   \
      "does.")

ts_sharing_problem ts_sharing_unavailable(const TsSnapshot *snapshot)
{
    if (snapshot->serve_missing)
        return TS_SHARING_UNSUPPORTED;
    /* Before tailscaled 1.36, root and its operator alone can read what's shared. */
    if (snapshot->serve_refused)
        return TS_SHARING_NOT_OPERATOR;
    if (!snapshot->have_shares)
        return TS_SHARING_UNREAD;
    if (snapshot->profiles_refused)
        return TS_SHARING_NOT_OPERATOR;
    switch (ts_share_allowed(&snapshot->status, false, ts_serve_ports[0])) {
    case TS_SHARE_NO_NAME:
        return TS_SHARING_NO_NAME;
    case TS_SHARE_NO_HTTPS:
        return TS_SHARING_NO_HTTPS;
    case TS_SHARE_ALLOWED:
    case TS_SHARE_NO_FUNNEL:
    case TS_SHARE_FUNNEL_PORT:
    default:
        return TS_SHARING_AVAILABLE;
    }
}

const char *ts_sharing_problem_text(ts_sharing_problem problem)
{
    switch (problem) {
    case TS_SHARING_UNSUPPORTED:
        return _("This tailscaled can't share ports: it's older than 1.34, or was built without "
                 "Tailscale Serve.");
    case TS_SHARING_NOT_OPERATOR:
        return _("Only root and Tailscale's operator can share ports");
    case TS_SHARING_UNREAD:
        return _("What this device shares couldn't be read from tailscaled.");
    case TS_SHARING_NO_NAME:
        return _("This device has no MagicDNS name, which sharing needs: an admin of the tailnet "
                 "turns MagicDNS on in the admin console's DNS settings.");
    case TS_SHARING_NO_HTTPS:
        return _("HTTPS certificates are off for this tailnet, which sharing needs: an admin of "
                 "the tailnet turns them on in the admin console's DNS settings.");
    case TS_SHARING_AVAILABLE:
    default:
        return NULL;
    }
}

static void copy_text(TsSharingPage *page, GtkWidget *widget, const char *text)
{
    char *message = g_strdup_printf(_("Copied %s"), text);

    gdk_clipboard_set_text(gtk_widget_get_clipboard(widget), text);
    ts_window_toast(page->window, message);
    g_free(message);
}

static void on_copy_clicked(GtkButton *button, gpointer data)
{
    copy_text(data, GTK_WIDGET(button), g_object_get_data(G_OBJECT(button), "text"));
}

static void on_stop_clicked(GtkButton *button, gpointer data)
{
    TsSharingPage *page = data;

    ts_window_stop_share(page->window, g_object_get_data(G_OBJECT(button), "share"));
}

/* A flat icon button; label says what it does, for screen readers. */
static GtkWidget *icon_button(const char *icon, const char *tooltip, const char *label)
{
    GtkWidget *button = gtk_button_new_from_icon_name(icon);

    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(button, "flat");
    gtk_widget_set_tooltip_text(button, tooltip);
    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    return button;
}

/* A row whose title and subtitle aren't markup, as they come from tailscaled. */
static GtkWidget *text_row(const char *title, const char *subtitle, gboolean selectable)
{
    GtkWidget *row = adw_action_row_new();

    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_preferences_row_set_title_selectable(ADW_PREFERENCES_ROW(row), selectable);
    if (subtitle != NULL)
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
    return row;
}

/* Whom a share is shared with, and what it serves, for people: "With the tailnet:
 * http://127.0.0.1:3000", and how long, for a terminal's. */
static char *describe(const ts_share *share)
{
    const char *whom = share->funnel ? _("With the internet") : _("With the tailnet");
    /* Translators: what the formats below end with, for a share a terminal's command holds. */
    const char *held = share->foreground ? _(", while a tailscale command runs in a terminal") : "";

    switch (share->kind) {
    case TS_SHARE_FILES:
        /* Translators: whom, as "With the tailnet", a folder, then a terminal's note or nothing. */
        return g_strdup_printf(_("%s: the files at %s%s"), whom, share->target, held);
    case TS_SHARE_TEXT:
        /* Translators: whom, as "With the tailnet", then a terminal's note or nothing. */
        return g_strdup_printf(_("%s: text%s"), whom, held);
    case TS_SHARE_REDIRECT:
        /* Translators: whom, as "With the tailnet", an address, then a note or nothing. */
        return g_strdup_printf(_("%s: a redirect to %s%s"), whom, share->target, held);
    case TS_SHARE_TCP:
        /* Translators: whom, "TCP" or "TLS, decrypted, then TCP", where, and a note or nothing. */
        return g_strdup_printf(_("%s: %s to %s%s"), whom,
                               share->https ? _("TLS, decrypted, then TCP") : "TCP", share->target,
                               held);
    case TS_SHARE_PROXY:
    default:
        /* Translators: whom, as "With the tailnet", an address, then a note or nothing. */
        return g_strdup_printf(_("%s: %s%s"), whom, share->target, held);
    }
}

/* A share's row: its link, with a copy button, and a stop button but for one a terminal holds. */
static GtkWidget *share_row(TsSharingPage *page, const ts_share *share, const char *dns_name)
{
    char *link = ts_share_link(share, dns_name);
    char *about = describe(share);
    char *label = g_strdup_printf(_("Copy %s"), link != NULL ? link : "");
    GtkWidget *row = text_row(link != NULL ? link : "", about, TRUE);
    GtkWidget *copy = icon_button("edit-copy-symbolic", _("Copy"), label);

    g_object_set_data_full(G_OBJECT(copy), "text", g_strdup(link != NULL ? link : ""), g_free);
    g_signal_connect(copy, "clicked", G_CALLBACK(on_copy_clicked), page);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), copy);
    if (!share->foreground) {
        char *stop_label = g_strdup_printf(_("Stop sharing %s"), link != NULL ? link : "");
        GtkWidget *stop = icon_button("list-remove-symbolic", _("Stop Sharing"), stop_label);

        g_object_set_data_full(G_OBJECT(stop), "share", ts_client_share_copy(share),
                               ts_client_share_free);
        g_signal_connect(stop, "clicked", G_CALLBACK(on_stop_clicked), page);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), stop);
        g_ptr_array_add(page->stops, stop);
        g_free(stop_label);
    }
    g_free(label);
    g_free(about);
    free(link);
    return row;
}

static void on_copy_operator_clicked(GtkButton *button, gpointer data)
{
    char *command = ts_operator_command(g_get_user_name());

    copy_text(data, GTK_WIDGET(button), command);
    g_free(command);
}

/* Says why the page can't share, as a row: with the command that makes this user the operator,
 * when that's why. */
static GtkWidget *problem_row(TsSharingPage *page, ts_sharing_problem problem)
{
    const char *text = ts_sharing_problem_text(problem);
    GtkWidget *row;

    if (problem == TS_SHARING_NOT_OPERATOR) {
        char *command = ts_operator_command(g_get_user_name());
        GtkWidget *copy = icon_button("edit-copy-symbolic", _("Copy"), _("Copy the command"));

        row = text_row(text, command, FALSE);
        g_signal_connect(copy, "clicked", G_CALLBACK(on_copy_operator_clicked), page);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), copy);
        g_free(command);
        return row;
    }
    row = text_row(text, NULL, FALSE);
    /* Several lines, rather than cut short. */
    adw_action_row_set_title_lines(ADW_ACTION_ROW(row), 0);
    return row;
}

/* What the rows show, as a key: the problem, then each share. */
static char *rows_key(const TsSnapshot *snapshot, const char *problem)
{
    const char *name = snapshot->status.self.dns_name; /* NULL without this device's details */
    GString *key = g_string_new(problem != NULL ? problem : "");

    g_string_append_printf(key, "\n%s\n%d\n", name != NULL ? name : "", snapshot->have_shares);
    for (size_t i = 0; snapshot->have_shares && i < snapshot->shares.n_shares; i++) {
        const ts_share *s = &snapshot->shares.shares[i];

        g_string_append_printf(key, "%d %u %d %d %d %s %s %s\n", (int)s->kind, (unsigned)s->port,
                               s->https, s->funnel, s->foreground, s->host, s->mount, s->target);
    }
    return g_string_free(key, FALSE);
}

static void rebuild(TsSharingPage *page, const TsSnapshot *snapshot, ts_sharing_problem problem)
{
    char *key = rows_key(snapshot, ts_sharing_problem_text(problem));

    if (page->key != NULL && strcmp(page->key, key) == 0) {
        g_free(key);
        return;
    }
    g_free(page->key);
    page->key = key;
    for (guint i = 0; i < page->rows->len; i++)
        adw_preferences_group_remove(page->group, g_ptr_array_index(page->rows, i));
    g_ptr_array_set_size(page->rows, 0);
    g_ptr_array_set_size(page->stops, 0); /* gone with their rows */
    if (problem != TS_SHARING_AVAILABLE)
        g_ptr_array_add(page->rows, problem_row(page, problem));
    for (size_t i = 0; snapshot->have_shares && i < snapshot->shares.n_shares; i++)
        g_ptr_array_add(page->rows, share_row(page, &snapshot->shares.shares[i],
                                              snapshot->status.self.dns_name));
    if (snapshot->have_shares && snapshot->shares.n_shares == 0) {
        GtkWidget *none = text_row(_("This device shares nothing"), NULL, FALSE);

        gtk_widget_add_css_class(none, "dim-label");
        g_ptr_array_add(page->rows, none);
    }
    for (guint i = 0; i < page->rows->len; i++)
        adw_preferences_group_add(page->group, g_ptr_array_index(page->rows, i));
}

void ts_sharing_page_update(TsSharingPage *page, const TsSnapshot *snapshot)
{
    ts_item_state serve = ts_window_get_item_state(page->window, TS_POLICY_SERVE);
    ts_item_state funnel = ts_window_get_item_state(page->window, TS_POLICY_FUNNEL);
    ts_sharing_problem problem = ts_sharing_unavailable(snapshot);
    const char *locked = ts_window_get_item_reason(page->window, TS_POLICY_SERVE);

    rebuild(page, snapshot, problem);
    adw_preferences_group_set_description(page->group, locked != NULL ? locked : INTRO);
    gtk_widget_set_visible(page->share, serve != TS_ITEM_HIDDEN);
    gtk_widget_set_sensitive(page->share,
                             serve == TS_ITEM_SHOWN && problem == TS_SHARING_AVAILABLE);
    /* As the policies have it now, which may change while the shares stay as they were. */
    for (guint i = 0; i < page->stops->len; i++) {
        GtkWidget *stop = g_ptr_array_index(page->stops, i);
        const ts_share *share = g_object_get_data(G_OBJECT(stop), "share");
        ts_item_state state = share->funnel && funnel != TS_ITEM_SHOWN ? funnel : serve;
        const char *why = share->funnel && funnel != TS_ITEM_SHOWN
                              ? ts_window_get_item_reason(page->window, TS_POLICY_FUNNEL)
                              : locked;

        gtk_widget_set_visible(stop, state != TS_ITEM_HIDDEN);
        /* Stopping needs neither HTTPS certificates nor a MagicDNS name: only the operator's
         * rights. */
        gtk_widget_set_sensitive(stop, state == TS_ITEM_SHOWN && !snapshot->profiles_refused);
        gtk_widget_set_tooltip_text(stop, why != NULL ? why : _("Stop Sharing"));
    }
}

TsSharingPage *ts_sharing_page_new(TsWindow *window)
{
    TsSharingPage *page = g_new0(TsSharingPage, 1);

    page->window = window;
    page->widget = adw_preferences_page_new();
    g_object_ref_sink(page->widget);
    page->group = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_description(page->group, INTRO);
    page->share = gtk_button_new_with_label(_("Share a Port…"));
    gtk_widget_add_css_class(page->share, "flat");
    gtk_widget_set_valign(page->share, GTK_ALIGN_END);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(page->share), "win.share-port");
    adw_preferences_group_set_header_suffix(page->group, page->share);
    page->rows = g_ptr_array_new();
    page->stops = g_ptr_array_new();
    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page->widget), page->group);
    return page;
}

void ts_sharing_page_free(TsSharingPage *page)
{
    g_ptr_array_unref(page->rows);
    g_ptr_array_unref(page->stops);
    g_free(page->key);
    g_object_unref(page->widget);
    g_free(page);
}

GtkWidget *ts_sharing_page_get_widget(TsSharingPage *page)
{
    return page->widget;
}
