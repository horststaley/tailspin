#include "ui/window.h"

#include <stdlib.h>
#include <string.h>

#include "core/sidebar.h"
#include "core/status.h"
#include "ui/client.h"
#include "ui/peer-page.h"

#define POLL_SECONDS 5
#define LOGIN_POLL_SECONDS 1
#define LOGIN_WAIT_SECONDS 30

struct _TsWindow {
    AdwApplicationWindow parent_instance;

    ts_localapi_addr addr;
    GCancellable *cancellable;
    guint poll_id;
    guint poll_seconds;
    gboolean fetching;
    gboolean fetch_again;
    guint edits_pending; /* prefs edits sent and not yet answered */
    gboolean updating;
    gboolean login_pending;
    gint64 login_deadline; /* monotonic microseconds */
    TsSnapshot *snapshot;  /* the last successful fetch, or NULL */
    AdwDialog *permission_dialog;

    AdwToastOverlay *toasts;
    GtkStack *stack;
    GtkWidget *message_switch;
    AdwStatusPage *message;
    GtkWidget *spinner;
    GtkWidget *login_box;
    GtkWidget *login_button;
    GtkWidget *auth_link;

    AdwNavigationSplitView *split;
    GtkWidget *peers_switch;
    AdwWindowTitle *sidebar_title;
    GtkListBox *sidebar;
    AdwNavigationPage *content;
    TsPeerPage *page;
    char *selected_id; /* "" for this device */
    char *sidebar_key; /* what the sidebar shows */
};

G_DEFINE_FINAL_TYPE(TsWindow, ts_window, ADW_TYPE_APPLICATION_WINDOW)

static void ts_window_refresh(TsWindow *self);

gboolean ts_window_is_updating(TsWindow *self)
{
    return self->updating;
}

void ts_window_toast(TsWindow *self, const char *text)
{
    AdwToast *toast = adw_toast_new("");

    adw_toast_set_use_markup(toast, FALSE);
    adw_toast_set_title(toast, text);
    adw_toast_overlay_add_toast(self->toasts, toast);
}

static void on_permission_dialog_closed(AdwDialog *dialog, gpointer data)
{
    TsWindow *self = data;

    (void)dialog;
    self->permission_dialog = NULL;
}

/* tailscaled lets only root and its operator change settings. */
static void show_permission_dialog(TsWindow *self)
{
    GtkWidget *command;
    char *text;

    if (self->permission_dialog != NULL)
        return;
    self->permission_dialog = adw_alert_dialog_new("Permission Needed", NULL);
    adw_alert_dialog_set_body(ADW_ALERT_DIALOG(self->permission_dialog),
                              "Only root and Tailscale's operator can change its settings. To make "
                              "your user the operator, run this command once in a terminal:");
    text = g_strdup_printf("sudo tailscale set --operator=%s", g_get_user_name());
    command = gtk_label_new(text);
    gtk_label_set_selectable(GTK_LABEL(command), TRUE);
    gtk_label_set_wrap(GTK_LABEL(command), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(command), PANGO_WRAP_WORD_CHAR);
    gtk_widget_add_css_class(command, "monospace");
    adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(self->permission_dialog), command);
    adw_alert_dialog_add_response(ADW_ALERT_DIALOG(self->permission_dialog), "close", "_Close");
    g_signal_connect(self->permission_dialog, "closed", G_CALLBACK(on_permission_dialog_closed),
                     self);
    adw_dialog_present(self->permission_dialog, GTK_WIDGET(self));
    g_free(text);
}

/* Tells the user why a change didn't happen. */
static void report_failure(TsWindow *self, const ts_localapi_response *resp, const char *what)
{
    char reason[512];
    char *text;

    if (resp->error == TS_LOCALAPI_OK && resp->status == 403) {
        show_permission_dialog(self);
        return;
    }
    ts_localapi_describe_failure(&self->addr, resp, reason, sizeof reason);
    text = g_strdup_printf("%s: %s", what, reason);
    ts_window_toast(self, text);
    g_free(text);
}

static void on_edit_sent(GObject *source, GAsyncResult *result, gpointer data)
{
    char *what = data;
    ts_localapi_response *resp = ts_client_send_finish(result);
    TsWindow *self;

    if (resp == NULL) { /* cancelled: the window is closing */
        g_free(what);
        return;
    }
    self = TS_WINDOW(source);
    self->edits_pending--;
    if (!ts_localapi_succeeded(resp))
        report_failure(self, resp, what);
    ts_client_response_free(resp);
    g_free(what);
    ts_window_refresh(self);
}

/* Sends a prefs edit made by ts_prefs_edit_*; NULL means memory ran out. */
static void send_edit(TsWindow *self, char *body, const char *what)
{
    if (body == NULL) {
        ts_window_toast(self, "Out of memory.");
        return;
    }
    self->edits_pending++;
    ts_client_send_async(&self->addr, "PATCH", "/localapi/v0/prefs", body, self, self->cancellable,
                         on_edit_sent, g_strdup(what));
    free(body);
}

void ts_window_set_flag(TsWindow *self, ts_pref_flag flag, gboolean value)
{
    const char *what = "Couldn't change the setting";

    if (flag == TS_PREF_WANT_RUNNING)
        what = value ? "Couldn't connect" : "Couldn't disconnect";
    send_edit(self, ts_prefs_edit_flag(flag, value), what);
}

void ts_window_use_exit_node(TsWindow *self, const char *id)
{
    send_edit(self, ts_prefs_edit_exit_node(id), "Couldn't change the exit node");
}

void ts_window_advertise_exit_node(TsWindow *self, gboolean advertise)
{
    if (self->snapshot == NULL)
        return;
    send_edit(self, ts_prefs_edit_advertise_exit_node(&self->snapshot->prefs, advertise),
              advertise ? "Couldn't offer this device as exit node"
                        : "Couldn't stop offering this device as exit node");
}

static void on_uri_launched(GObject *source, GAsyncResult *result, gpointer data)
{
    TsWindow *self = data;
    GError *error = NULL;

    if (!gtk_uri_launcher_launch_finish(GTK_URI_LAUNCHER(source), result, &error)) {
        if (!g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED)) {
            char *text = g_strdup_printf("Couldn't open the login page: %s", error->message);
            ts_window_toast(self, text);
            g_free(text);
        }
        g_error_free(error);
    }
    g_object_unref(self);
}

static void open_login_page(TsWindow *self, const char *url)
{
    GtkUriLauncher *launcher;

    if (!g_str_has_prefix(url, "https://") && !g_str_has_prefix(url, "http://")) {
        ts_window_toast(self, "tailscaled sent a login link that isn't a web address.");
        return;
    }
    launcher = gtk_uri_launcher_new(url);
    gtk_uri_launcher_launch(launcher, GTK_WINDOW(self), NULL, on_uri_launched, g_object_ref(self));
    g_object_unref(launcher);
}

static void show_message(TsWindow *self, const char *icon, const char *title,
                         const char *description, gboolean busy)
{
    char *markup = g_markup_escape_text(description, -1);

    adw_status_page_set_icon_name(self->message, icon);
    adw_status_page_set_title(self->message, title);
    adw_status_page_set_description(self->message, markup);
    gtk_widget_set_visible(self->spinner, busy);
    gtk_widget_set_visible(self->login_box, FALSE);
    gtk_stack_set_visible_child_name(self->stack, "message");
    g_free(markup);
}

static void show_login(TsWindow *self)
{
    const char *url = self->snapshot != NULL ? self->snapshot->status.auth_url : "";
    const char *description;

    if (self->login_pending)
        description = "Waiting for tailscaled to provide a login link…";
    else if (url[0] != '\0')
        description = "Finish logging in in your web browser. If no browser opened, use the link.";
    else
        description = "This device isn't logged in to a tailnet.";
    show_message(self, "avatar-default-symbolic", "Log In to Tailscale", description, FALSE);
    gtk_widget_set_visible(self->login_box, TRUE);
    gtk_widget_set_sensitive(self->login_button, !self->login_pending);
    gtk_widget_set_visible(self->auth_link, url[0] != '\0');
    if (url[0] != '\0')
        gtk_link_button_set_uri(GTK_LINK_BUTTON(self->auth_link), url);
}

static void on_login_sent(GObject *source, GAsyncResult *result, gpointer data)
{
    ts_localapi_response *resp = ts_client_send_finish(result);
    TsWindow *self;

    (void)data;
    if (resp == NULL)
        return;
    self = TS_WINDOW(source);
    if (!ts_localapi_succeeded(resp)) {
        self->login_pending = FALSE;
        report_failure(self, resp, "Couldn't start logging in");
    }
    ts_client_response_free(resp);
    ts_window_refresh(self);
}

static void on_login_clicked(GtkButton *button, gpointer data)
{
    TsWindow *self = data;

    (void)button;
    if (self->snapshot != NULL && self->snapshot->status.auth_url[0] != '\0') {
        open_login_page(self, self->snapshot->status.auth_url);
        return;
    }
    self->login_pending = TRUE;
    self->login_deadline = g_get_monotonic_time() + LOGIN_WAIT_SECONDS * G_USEC_PER_SEC;
    ts_client_send_async(&self->addr, "POST", "/localapi/v0/login-interactive", NULL, self,
                         self->cancellable, on_login_sent, NULL);
    show_login(self);
}

/* After a fetch: opens the login page once tailscaled has its URL. */
static void check_login(TsWindow *self)
{
    const ts_status *status = &self->snapshot->status;

    if (!self->login_pending)
        return;
    if (status->backend_state != TS_BACKEND_NEEDS_LOGIN) {
        self->login_pending = FALSE;
    } else if (status->auth_url[0] != '\0') {
        self->login_pending = FALSE;
        open_login_page(self, status->auth_url);
    } else if (g_get_monotonic_time() > self->login_deadline) {
        self->login_pending = FALSE;
        ts_window_toast(self, "tailscaled didn't provide a login link. Try again.");
    }
}

static void set_switches(TsWindow *self, gboolean active, gboolean sensitive)
{
    self->updating = TRUE;
    gtk_switch_set_active(GTK_SWITCH(self->message_switch), active);
    gtk_switch_set_active(GTK_SWITCH(self->peers_switch), active);
    gtk_widget_set_sensitive(self->message_switch, sensitive);
    gtk_widget_set_sensitive(self->peers_switch, sensitive);
    self->updating = FALSE;
}

static void on_switch_toggled(GObject *sw, GParamSpec *pspec, gpointer data)
{
    TsWindow *self = data;
    gboolean active = gtk_switch_get_active(GTK_SWITCH(sw));

    (void)pspec;
    if (self->updating)
        return;
    set_switches(self, active, TRUE);
    ts_window_set_flag(self, TS_PREF_WANT_RUNNING, active);
}

static const ts_peer *row_peer(const ts_status *status, const ts_sidebar_entry *row)
{
    return row->peer == TS_SIDEBAR_SELF ? &status->self : &status->peers[row->peer];
}

static GtkWidget *sidebar_row(const ts_status *status, const ts_sidebar_entry *entry)
{
    const ts_peer *peer = row_peer(status, entry);
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *label = gtk_label_new(peer->name);
    const char *icon, *tooltip;

    if (entry->peer == TS_SIDEBAR_SELF) {
        icon = "computer-symbolic";
        tooltip = "This device";
    } else if (peer->exit_node) {
        icon = "network-vpn-symbolic";
        tooltip = "The exit node in use";
    } else if (peer->exit_node_option) {
        icon = peer->online ? "network-vpn-symbolic" : "network-vpn-disabled-symbolic";
        tooltip = peer->online ? "Offers an exit node" : "Offers an exit node, offline";
    } else {
        icon = peer->online ? "network-wired-symbolic" : "network-offline-symbolic";
        tooltip = peer->online ? "Online" : "Offline";
    }
    gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name(icon));
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(label, TRUE);
    gtk_box_append(GTK_BOX(box), label);
    if (peer->exit_node)
        gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name("object-select-symbolic"));
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    gtk_widget_set_tooltip_text(row, tooltip);
    g_object_set_data_full(G_OBJECT(row), "peer-id",
                           g_strdup(entry->peer == TS_SIDEBAR_SELF ? "" : peer->id), g_free);
    g_object_set_data(G_OBJECT(row), "section", GINT_TO_POINTER(entry->section));
    return row;
}

static void section_header(GtkListBoxRow *row, GtkListBoxRow *before, gpointer data)
{
    int section = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "section"));
    GtkWidget *label;

    (void)data;
    if (before != NULL &&
        GPOINTER_TO_INT(g_object_get_data(G_OBJECT(before), "section")) == section) {
        gtk_list_box_row_set_header(row, NULL);
        return;
    }
    label = gtk_label_new(ts_section_title((ts_section)section));
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_widget_add_css_class(label, "heading");
    gtk_widget_add_css_class(label, "dim-label");
    gtk_widget_set_margin_start(label, 12);
    gtk_widget_set_margin_end(label, 12);
    gtk_widget_set_margin_top(label, before != NULL ? 18 : 6);
    gtk_widget_set_margin_bottom(label, 6);
    gtk_list_box_row_set_header(row, label);
}

static void update_content(TsWindow *self)
{
    const ts_status *status = &self->snapshot->status;
    const ts_peer *peer = ts_status_find_peer(status, self->selected_id);
    gboolean is_self = peer == NULL;

    if (is_self)
        peer = &status->self;
    adw_navigation_page_set_title(self->content, peer->name);
    self->updating = TRUE;
    ts_peer_page_update(self->page, status, &self->snapshot->prefs, peer, is_self,
                        g_get_real_time() / G_USEC_PER_SEC);
    self->updating = FALSE;
}

/* Rebuilds the sidebar when its rows changed, keeping the selection. */
static void update_sidebar(TsWindow *self)
{
    const ts_status *status = &self->snapshot->status;
    size_t cap = status->n_peers + 1;
    ts_sidebar_entry *rows = g_new(ts_sidebar_entry, cap);
    size_t n = ts_sidebar_build(status, rows, cap);
    GString *key = g_string_new(NULL);
    GtkListBoxRow *selected = NULL;

    for (size_t i = 0; i < n; i++) {
        const ts_peer *peer = row_peer(status, &rows[i]);
        g_string_append_printf(key, "%d %d %d %d %s\n%s\n", rows[i].section, peer->online,
                               peer->exit_node, peer->exit_node_option, peer->id, peer->name);
    }
    if (self->sidebar_key != NULL && strcmp(self->sidebar_key, key->str) == 0) {
        g_string_free(key, TRUE);
        g_free(rows);
        return;
    }
    g_free(self->sidebar_key);
    self->sidebar_key = g_string_free(key, FALSE);

    self->updating = TRUE;
    gtk_list_box_remove_all(self->sidebar);
    for (size_t i = 0; i < n; i++) {
        GtkWidget *row = sidebar_row(status, &rows[i]);
        gtk_list_box_append(self->sidebar, row);
        if (strcmp(g_object_get_data(G_OBJECT(row), "peer-id"), self->selected_id) == 0)
            selected = GTK_LIST_BOX_ROW(row);
    }
    if (selected == NULL) {
        g_free(self->selected_id);
        self->selected_id = g_strdup("");
        selected = gtk_list_box_get_row_at_index(self->sidebar, 0);
    }
    gtk_list_box_select_row(self->sidebar, selected);
    self->updating = FALSE;
    g_free(rows);
}

static void on_row_selected(GtkListBox *box, GtkListBoxRow *row, gpointer data)
{
    TsWindow *self = data;

    (void)box;
    if (self->updating || row == NULL || self->snapshot == NULL)
        return;
    g_free(self->selected_id);
    self->selected_id = g_strdup(g_object_get_data(G_OBJECT(row), "peer-id"));
    update_content(self);
}

static void on_row_activated(GtkListBox *box, GtkListBoxRow *row, gpointer data)
{
    TsWindow *self = data;

    (void)box;
    (void)row;
    adw_navigation_split_view_set_show_content(self->split, TRUE);
}

void ts_window_show_peer(TsWindow *self, const char *id)
{
    GtkListBoxRow *row;

    for (int i = 0; (row = gtk_list_box_get_row_at_index(self->sidebar, i)) != NULL; i++) {
        if (g_strcmp0(g_object_get_data(G_OBJECT(row), "peer-id"), id) == 0) {
            gtk_list_box_select_row(self->sidebar, row);
            adw_navigation_split_view_set_show_content(self->split, TRUE);
            return;
        }
    }
}

static void show_peers(TsWindow *self)
{
    const ts_status *status = &self->snapshot->status;

    adw_window_title_set_subtitle(self->sidebar_title, status->tailnet);
    update_sidebar(self);
    update_content(self);
    gtk_stack_set_visible_child_name(self->stack, "peers");
}

static void schedule_poll(TsWindow *self, guint seconds);

/* Shows what a fetch found; takes the snapshot. */
static void apply_snapshot(TsWindow *self, TsSnapshot *snapshot)
{
    const ts_status *status;

    g_clear_pointer(&self->snapshot, ts_snapshot_free);
    if (!snapshot->ok) {
        show_message(self, "network-offline-symbolic", "Can't Reach Tailscale", snapshot->error, FALSE);
        set_switches(self, FALSE, FALSE);
        ts_snapshot_free(snapshot);
        return;
    }
    self->snapshot = snapshot;
    status = &snapshot->status;
    set_switches(self, snapshot->prefs.want_running, TRUE);
    check_login(self);

    switch (status->backend_state) {
    case TS_BACKEND_RUNNING:
        if (status->have_self)
            show_peers(self);
        else
            show_message(self, "network-vpn-acquiring-symbolic", "Connecting",
                         "Waiting for this device's details.", TRUE);
        break;
    case TS_BACKEND_STARTING:
        show_message(self, "network-vpn-acquiring-symbolic", "Connecting",
                     "Tailscale is connecting to your tailnet.", TRUE);
        break;
    case TS_BACKEND_STOPPED:
        show_message(self, "network-vpn-disabled-symbolic", "Disconnected",
                     "Turn on the switch at the top to connect to your tailnet.", FALSE);
        break;
    case TS_BACKEND_NEEDS_LOGIN:
        show_login(self);
        break;
    case TS_BACKEND_NEEDS_MACHINE_AUTH:
        show_message(self, "dialog-password-symbolic", "Waiting for Approval",
                     "An admin of your tailnet has to approve this device before it can connect.",
                     FALSE);
        break;
    case TS_BACKEND_NO_STATE:
    case TS_BACKEND_UNKNOWN:
    default:
        show_message(self, "network-vpn-acquiring-symbolic", "Starting",
                     "Waiting for tailscaled to start.", TRUE);
        break;
    }
}

static void on_fetched(GObject *source, GAsyncResult *result, gpointer data)
{
    TsSnapshot *snapshot = ts_client_fetch_finish(result);
    TsWindow *self;

    (void)data;
    if (snapshot == NULL) /* cancelled: the window is closing */
        return;
    self = TS_WINDOW(source);
    self->fetching = FALSE;
    /* While an edit is on its way this may predate it; the refresh after the edit follows. */
    if (self->edits_pending > 0)
        ts_snapshot_free(snapshot);
    else
        apply_snapshot(self, snapshot);
    schedule_poll(self, self->login_pending ? LOGIN_POLL_SECONDS : POLL_SECONDS);
    if (self->fetch_again) {
        self->fetch_again = FALSE;
        ts_window_refresh(self);
    }
}

static void ts_window_refresh(TsWindow *self)
{
    if (self->fetching) {
        self->fetch_again = TRUE;
        return;
    }
    self->fetching = TRUE;
    ts_client_fetch_async(&self->addr, self, self->cancellable, on_fetched, NULL);
}

static gboolean on_poll(gpointer data)
{
    ts_window_refresh(TS_WINDOW(data));
    return G_SOURCE_CONTINUE;
}

static void schedule_poll(TsWindow *self, guint seconds)
{
    if (self->poll_id != 0 && self->poll_seconds == seconds)
        return;
    g_clear_handle_id(&self->poll_id, g_source_remove);
    self->poll_seconds = seconds;
    self->poll_id = g_timeout_add_seconds(seconds, on_poll, self);
}

static void on_refresh_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    (void)action;
    (void)parameter;
    ts_window_refresh(TS_WINDOW(data));
}

static GtkWidget *menu_button(void)
{
    GMenu *menu = g_menu_new();
    GtkWidget *button = gtk_menu_button_new();

    g_menu_append(menu, "_Refresh", "win.refresh");
    g_menu_append(menu, "_Quit", "app.quit");
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(button), "open-menu-symbolic");
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(button), G_MENU_MODEL(menu));
    gtk_menu_button_set_primary(GTK_MENU_BUTTON(button), TRUE);
    gtk_widget_set_tooltip_text(button, "Main Menu");
    g_object_unref(menu);
    return button;
}

static GtkWidget *connect_switch(TsWindow *self)
{
    GtkWidget *sw = gtk_switch_new();

    gtk_widget_set_valign(sw, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(sw, "Connect to the tailnet");
    gtk_accessible_update_property(GTK_ACCESSIBLE(sw), GTK_ACCESSIBLE_PROPERTY_LABEL, "Connected",
                                   -1);
    g_signal_connect(sw, "notify::active", G_CALLBACK(on_switch_toggled), self);
    return sw;
}

static GtkWidget *build_message_view(TsWindow *self)
{
    GtkWidget *view = adw_toolbar_view_new();
    GtkWidget *header = adw_header_bar_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);

    self->message_switch = connect_switch(self);
    adw_header_bar_pack_start(ADW_HEADER_BAR(header), self->message_switch);
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), menu_button());
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);

    self->spinner = gtk_spinner_new();
    gtk_spinner_set_spinning(GTK_SPINNER(self->spinner), TRUE);
    gtk_widget_set_size_request(self->spinner, 32, 32);

    self->login_button = gtk_button_new_with_mnemonic("_Log In…");
    gtk_widget_set_halign(self->login_button, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(self->login_button, "suggested-action");
    gtk_widget_add_css_class(self->login_button, "pill");
    g_signal_connect(self->login_button, "clicked", G_CALLBACK(on_login_clicked), self);
    self->auth_link = gtk_link_button_new("https://login.tailscale.com/");
    gtk_widget_set_halign(self->auth_link, GTK_ALIGN_CENTER);
    self->login_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_box_append(GTK_BOX(self->login_box), self->login_button);
    gtk_box_append(GTK_BOX(self->login_box), self->auth_link);

    gtk_box_append(GTK_BOX(box), self->spinner);
    gtk_box_append(GTK_BOX(box), self->login_box);
    self->message = ADW_STATUS_PAGE(adw_status_page_new());
    adw_status_page_set_child(self->message, box);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), GTK_WIDGET(self->message));
    return view;
}

static GtkWidget *build_peers_view(TsWindow *self)
{
    GtkWidget *split = adw_navigation_split_view_new();
    GtkWidget *sidebar_view = adw_toolbar_view_new();
    GtkWidget *sidebar_header = adw_header_bar_new();
    GtkWidget *scroller = gtk_scrolled_window_new();
    GtkWidget *content_view = adw_toolbar_view_new();
    GtkWidget *sidebar_page;

    self->split = ADW_NAVIGATION_SPLIT_VIEW(split);
    self->peers_switch = connect_switch(self);
    self->sidebar_title = ADW_WINDOW_TITLE(adw_window_title_new("Tailspin", ""));
    adw_header_bar_pack_start(ADW_HEADER_BAR(sidebar_header), self->peers_switch);
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(sidebar_header), GTK_WIDGET(self->sidebar_title));
    adw_header_bar_pack_end(ADW_HEADER_BAR(sidebar_header), menu_button());
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(sidebar_view), sidebar_header);

    self->sidebar = GTK_LIST_BOX(gtk_list_box_new());
    gtk_widget_add_css_class(GTK_WIDGET(self->sidebar), "navigation-sidebar");
    gtk_list_box_set_header_func(self->sidebar, section_header, NULL, NULL);
    g_signal_connect(self->sidebar, "row-selected", G_CALLBACK(on_row_selected), self);
    g_signal_connect(self->sidebar, "row-activated", G_CALLBACK(on_row_activated), self);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), GTK_WIDGET(self->sidebar));
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(sidebar_view), scroller);
    sidebar_page = GTK_WIDGET(adw_navigation_page_new(sidebar_view, "Tailspin"));
    adw_navigation_split_view_set_sidebar(self->split, ADW_NAVIGATION_PAGE(sidebar_page));

    self->page = ts_peer_page_new(self);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(content_view), adw_header_bar_new());
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(content_view), ts_peer_page_get_widget(self->page));
    self->content = adw_navigation_page_new(content_view, "Tailspin");
    adw_navigation_split_view_set_content(self->split, self->content);
    return split;
}

static void ts_window_dispose(GObject *object)
{
    TsWindow *self = TS_WINDOW(object);

    if (self->cancellable != NULL)
        g_cancellable_cancel(self->cancellable);
    g_clear_handle_id(&self->poll_id, g_source_remove);
    if (self->page != NULL) {
        adw_application_window_set_content(ADW_APPLICATION_WINDOW(self), NULL);
        g_clear_pointer(&self->page, ts_peer_page_free);
    }
    G_OBJECT_CLASS(ts_window_parent_class)->dispose(object);
}

static void ts_window_finalize(GObject *object)
{
    TsWindow *self = TS_WINDOW(object);

    g_clear_object(&self->cancellable);
    g_clear_pointer(&self->snapshot, ts_snapshot_free);
    g_free(self->selected_id);
    g_free(self->sidebar_key);
    G_OBJECT_CLASS(ts_window_parent_class)->finalize(object);
}

static void ts_window_class_init(TsWindowClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS(klass);

    object_class->dispose = ts_window_dispose;
    object_class->finalize = ts_window_finalize;
}

static void ts_window_init(TsWindow *self)
{
    static const GActionEntry actions[] = {
        {"refresh", on_refresh_action, NULL, NULL, NULL, {0}},
    };
    AdwBreakpoint *breakpoint;
    GValue collapsed = G_VALUE_INIT;

    self->cancellable = g_cancellable_new();
    self->selected_id = g_strdup("");
    gtk_window_set_title(GTK_WINDOW(self), "Tailspin");
    gtk_window_set_default_size(GTK_WINDOW(self), 900, 640);
    gtk_widget_set_size_request(GTK_WIDGET(self), 360, 360);
    g_action_map_add_action_entries(G_ACTION_MAP(self), actions, G_N_ELEMENTS(actions), self);

    self->stack = GTK_STACK(gtk_stack_new());
    gtk_stack_set_transition_type(self->stack, GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_add_named(self->stack, build_message_view(self), "message");
    gtk_stack_add_named(self->stack, build_peers_view(self), "peers");
    self->toasts = ADW_TOAST_OVERLAY(adw_toast_overlay_new());
    adw_toast_overlay_set_child(self->toasts, GTK_WIDGET(self->stack));
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(self), GTK_WIDGET(self->toasts));

    breakpoint = adw_breakpoint_new(adw_breakpoint_condition_parse("max-width: 560sp"));
    g_value_init(&collapsed, G_TYPE_BOOLEAN);
    g_value_set_boolean(&collapsed, TRUE);
    adw_breakpoint_add_setter(breakpoint, G_OBJECT(self->split), "collapsed", &collapsed);
    g_value_unset(&collapsed);
    adw_application_window_add_breakpoint(ADW_APPLICATION_WINDOW(self), breakpoint);

    show_message(self, "network-vpn-acquiring-symbolic", "Starting",
                 "Connecting to tailscaled…", TRUE);
    set_switches(self, FALSE, FALSE);
}

TsWindow *ts_window_new(AdwApplication *app, const ts_localapi_addr *addr)
{
    TsWindow *self = g_object_new(TS_TYPE_WINDOW, "application", app, NULL);

    self->addr = *addr;
    ts_window_refresh(self);
    schedule_poll(self, POLL_SECONDS);
    return self;
}
