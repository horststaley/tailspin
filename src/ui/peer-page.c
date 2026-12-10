#include "ui/peer-page.h"

#include <adwaita.h>
#include <glib/gi18n.h>
#include <stdlib.h>
#include <string.h>

#include "core/format.h"
#include "core/ping.h"
#include "core/pins.h"
#include "core/relay.h"
#include "core/services.h"
#include "core/ssh.h"
#include "core/taildrop.h"
#include "ui/accounts.h"
#include "ui/exit-node-menu.h"
#include "ui/files.h"
#include "ui/flatpak.h"
#include "ui/traffic-graph.h"

/* What another device's Watch switch does, under it, while notifications tell it. */
#define WATCH_SUBTITLE                                                                             \
    _("Notify when it comes online or goes offline, or its connection changes between direct "     \
      "and relayed")

/* Rows of one group that are rebuilt together when their contents change. */
typedef struct {
    AdwPreferencesGroup *group;
    GPtrArray *rows; /* owned by the group */
    char *key;       /* the contents shown */
} RowList;

struct _TsPeerPage {
    TsWindow *window;
    GtkWidget *scroller;
    GtkWidget *title;
    GtkWidget *dns_box;
    GtkWidget *dns_name;
    RowList addresses;

    AdwPreferencesGroup *settings;
    GtkWidget *exit_node_row;
    GtkWidget *exit_node_value;
    GtkWidget *exit_node_arrow;
    char *exit_node_id; /* the peer the exit node row leads to, or NULL */
    GtkWidget *advertise_exit;
    GtkWidget *allow_lan;
    GtkWidget *accept_routes;
    GtkWidget *accept_dns;

    AdwPreferencesGroup *exit_group;
    GtkWidget *use_exit;

    /* SSH, on the page of another device that runs Tailscale SSH. */
    AdwPreferencesGroup *ssh_group;
    GtkWidget *open_terminal; /* opens the desktop's terminal with ssh to the device, or, in a
                               * Flatpak, Copy Command, which copies ssh's command */
    GtkWidget *ssh_user;      /* the user ssh logs in as: an AdwEntryRow */
    char *ssh_host;           /* where ssh goes, as the page last showed it */
    char *ssh_account;        /* the account whose user the row was set to (ts_pins_account) */
    gboolean ssh_online;      /* the device is online, as the status last said */
    char *ssh_problem;        /* why the terminal didn't open, or the command wasn't copied, or
                               * the user won't do, or NULL */

    AdwPreferencesGroup *watch_group;
    GtkWidget *watch; /* another device's Watch switch */

    AdwPreferencesGroup *details;
    GtkWidget *online;
    GtkWidget *os;
    GtkWidget *owner_row;
    GtkWidget *owner;
    GtkWidget *connection;
    GtkWidget *created;
    GtkWidget *last_seen_row;
    GtkWidget *last_seen;
    GtkWidget *handshake;
    GtkWidget *received;
    GtkWidget *sent;

    AdwPreferencesGroup *traffic_group; /* another device's traffic over the last hour */
    TsTrafficGraph *traffic;

    RowList routes;
    GtkWidget *offer_route; /* the routes' Offer…, on this device's page */
    GPtrArray *route_stops; /* the routes' Stop Offering buttons, which their rows own */
    RowList health;

    /* Taildrop: sending to another device, and this device's received files. */
    AdwPreferencesGroup *send_group;
    GtkWidget *send_files;
    GtkWidget *send_folders;
    GHashTable *send_rows; /* transfer ID -> FileRow, sends to the peer shown */
    gboolean can_send;     /* the peer shown takes files, dropped ones too */
    AdwPreferencesGroup *received_group;
    GtkWidget *save_all;
    GtkWidget *auto_save;
    GtkWidget *refused_row;
    GtkWidget *none_row;
    GHashTable *file_rows; /* waiting file's name -> FileRow */

    /* The network check, on this device's page. */
    AdwPreferencesGroup *network_group;
    GtkWidget *check_network;
    GtkWidget *network_error;   /* why the last check has no result */
    GtkWidget *network_rows[7]; /* the result's rows, shown with one, but the captive portal's */
    GtkWidget *captive_row;     /* shown only when the captive portal check ran */
    GtkWidget *udp;
    GtkWidget *ipv4;
    GtkWidget *ipv6;
    GtkWidget *varies;
    GtkWidget *port_mapping;
    GtkWidget *captive;
    GtkWidget *nearest;
    GtkWidget *latency_row;
    GPtrArray *latency_rows; /* its rows, one for each region */
    gint64 network_shown;    /* when the check shown ended */

    /* Checking the connection to the device shown, from another device's page. */
    AdwPreferencesGroup *connection_group;
    GtkWidget *check_connection;
    GtkWidget *path_row;     /* which way the reply came, once the pings ended */
    GtkWidget *path_latency;
    GtkWidget *reason_row;   /* why through a relay, once this device's network was checked */
    gboolean checking;       /* the button stops the check under way */

    /* Pinging the device shown, from another device's page. */
    AdwPreferencesGroup *ping_group;
    GtkWidget *ping_button;
    GPtrArray *ping_rows; /* a row for each ping that ended, in order */
    gboolean pinging;     /* the button stops the run under way */
    gboolean peer_online; /* as the status last said */
    char *ping_ip;        /* the address a ping goes to: the first, if it's one; else NULL */
    const char *no_ping;  /* why the device can't be pinged, or NULL */

    GtkWidget *scroll_to; /* the group the page scrolls to once it's laid out */
    guint scroll_tick;    /* scrolls there, or 0 */
    guint scroll_frames;

    char *peer_id; /* "" for this device; NULL before the first update */
};

/* A transfer's row, or a waiting file's; the group owns the widgets. */
typedef struct {
    GtkWidget *row;
    GtkWidget *progress;
    GtkWidget *save;   /* a waiting file's */
    GtkWidget *remove; /* its delete button */
    GtkWidget *cancel; /* its send's; or its save's, while one is under way or waiting its turn */
    gboolean waiting;  /* a send's: all of it went, and the device's answer is awaited */
} FileRow;

static void row_list_init(RowList *list, AdwPreferencesGroup *group)
{
    list->group = group;
    list->rows = g_ptr_array_new();
    list->key = NULL;
}

/* Joins the items into a key; FALSE if the list already shows them. */
static gboolean row_list_needs_rebuild(RowList *list, char *const *items, size_t n)
{
    GString *key = g_string_new(NULL);

    for (size_t i = 0; i < n; i++) {
        g_string_append(key, items[i]);
        g_string_append_c(key, '\n');
    }
    if (list->key != NULL && strcmp(list->key, key->str) == 0) {
        g_string_free(key, TRUE);
        return FALSE;
    }
    g_free(list->key);
    list->key = g_string_free(key, FALSE);
    for (guint i = 0; i < list->rows->len; i++)
        adw_preferences_group_remove(list->group, g_ptr_array_index(list->rows, i));
    g_ptr_array_set_size(list->rows, 0);
    return TRUE;
}

static void row_list_add(RowList *list, GtkWidget *row)
{
    adw_preferences_group_add(list->group, row);
    g_ptr_array_add(list->rows, row);
}

static void row_list_finalize(RowList *list)
{
    g_ptr_array_unref(list->rows);
    g_free(list->key);
}

static AdwPreferencesGroup *add_group(GtkWidget *box, const char *title)
{
    GtkWidget *group = adw_preferences_group_new();

    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), title);
    gtk_box_append(GTK_BOX(box), group);
    return ADW_PREFERENCES_GROUP(group);
}

/* A row whose title is text from tailscaled, so not markup. */
static GtkWidget *text_row(const char *text, gboolean selectable)
{
    GtkWidget *row = adw_action_row_new();

    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), text);
    adw_preferences_row_set_title_selectable(ADW_PREFERENCES_ROW(row), selectable);
    return row;
}

/* A row with a title and a value label after it. */
static GtkWidget *value_row(AdwPreferencesGroup *group, const char *title, GtkWidget **value)
{
    GtkWidget *row = adw_action_row_new();
    GtkWidget *label = gtk_label_new(NULL);

    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(label), 1.0f);
    gtk_widget_add_css_class(label, "dim-label");
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), label);
    adw_preferences_group_add(group, row);
    *value = label;
    return row;
}

/* A switch; its subtitle is kept, for when a policy's lock no longer says why in its place. */
static GtkWidget *switch_row(TsPeerPage *page, AdwPreferencesGroup *group, const char *title,
                             const char *subtitle, GCallback handler)
{
    GtkWidget *row = adw_switch_row_new();

    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
    g_object_set_data_full(G_OBJECT(row), "subtitle", g_strdup(subtitle), g_free);
    g_signal_connect(row, "notify::active", handler, page);
    adw_preferences_group_add(group, row);
    return row;
}

static void copy_text(TsPeerPage *page, GtkWidget *widget, const char *text)
{
    /* Translators: %s is what was copied, as an address. */
    char *message = g_strdup_printf(_("Copied %s"), text);

    gdk_clipboard_set_text(gtk_widget_get_clipboard(widget), text);
    ts_window_toast(page->window, message);
    g_free(message);
}

static void on_copy_clicked(GtkButton *button, gpointer data)
{
    copy_text(data, GTK_WIDGET(button), g_object_get_data(G_OBJECT(button), "text"));
}

static void on_copy_dns_name_clicked(GtkButton *button, gpointer data)
{
    TsPeerPage *page = data;

    copy_text(page, GTK_WIDGET(button), gtk_label_get_text(GTK_LABEL(page->dns_name)));
}

/* A flat button with a copy icon; label says what it copies, for screen readers. */
static GtkWidget *icon_button(const char *icon, const char *tooltip, const char *label)
{
    GtkWidget *button = gtk_button_new_from_icon_name(icon);

    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(button, "flat");
    gtk_widget_set_tooltip_text(button, tooltip);
    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    return button;
}

static GtkWidget *copy_button(const char *label)
{
    return icon_button("edit-copy-symbolic", _("Copy"), label);
}

static GtkWidget *address_row(TsPeerPage *page, const char *address)
{
    GtkWidget *row = text_row(address, TRUE);
    char *label = g_strdup_printf(_("Copy %s"), address);
    GtkWidget *copy = copy_button(label);

    g_object_set_data_full(G_OBJECT(copy), "text", g_strdup(address), g_free);
    g_signal_connect(copy, "clicked", G_CALLBACK(on_copy_clicked), page);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), copy);
    g_free(label);
    return row;
}

static void on_flag_toggled(GObject *row, GParamSpec *pspec, gpointer data)
{
    TsPeerPage *page = data;

    (void)pspec;
    if (ts_window_is_updating(page->window))
        return;
    ts_window_set_flag(page->window, (ts_pref_flag)GPOINTER_TO_INT(g_object_get_data(row, "flag")),
                       adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
}

static void on_advertise_toggled(GObject *row, GParamSpec *pspec, gpointer data)
{
    TsPeerPage *page = data;

    (void)pspec;
    if (ts_window_is_updating(page->window))
        return;
    ts_window_advertise_exit_node(page->window, adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
}

static void on_use_exit_toggled(GObject *row, GParamSpec *pspec, gpointer data)
{
    TsPeerPage *page = data;

    (void)pspec;
    if (ts_window_is_updating(page->window) || page->peer_id == NULL)
        return;
    ts_window_use_exit_node(page->window,
                            adw_switch_row_get_active(ADW_SWITCH_ROW(row)) ? page->peer_id : NULL);
}

static void on_watch_toggled(GObject *row, GParamSpec *pspec, gpointer data)
{
    TsPeerPage *page = data;

    (void)pspec;
    if (ts_window_is_updating(page->window) || page->peer_id == NULL)
        return;
    ts_window_set_watched(page->window, page->peer_id,
                          adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
}

static void on_exit_node_activated(AdwActionRow *row, gpointer data)
{
    TsPeerPage *page = data;
    char *id = g_strdup(page->exit_node_id); /* showing the peer updates this page */

    (void)row;
    if (id != NULL)
        ts_window_show_peer(page->window, id);
    g_free(id);
}

static GtkWidget *flag_row(TsPeerPage *page, const char *title, const char *subtitle,
                           ts_pref_flag flag)
{
    GtkWidget *row = switch_row(page, page->settings, title, subtitle, G_CALLBACK(on_flag_toggled));

    g_object_set_data(G_OBJECT(row), "flag", GINT_TO_POINTER(flag));
    return row;
}

static void build_settings(TsPeerPage *page, GtkWidget *box)
{
    page->settings = add_group(box, _("Settings"));

    page->exit_node_row = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(page->exit_node_row), _("Exit Node"));
    page->exit_node_value = gtk_label_new(NULL);
    gtk_label_set_ellipsize(GTK_LABEL(page->exit_node_value), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(page->exit_node_value, "dim-label");
    page->exit_node_arrow = gtk_image_new_from_icon_name("go-next-symbolic");
    adw_action_row_add_suffix(ADW_ACTION_ROW(page->exit_node_row), page->exit_node_value);
    adw_action_row_add_suffix(ADW_ACTION_ROW(page->exit_node_row), page->exit_node_arrow);
    g_signal_connect(page->exit_node_row, "activated", G_CALLBACK(on_exit_node_activated), page);
    adw_preferences_group_add(page->settings, page->exit_node_row);

    page->advertise_exit = switch_row(page, page->settings, _("Run as Exit Node"),
                                      _("Let other devices send their internet traffic through this one"),
                                      G_CALLBACK(on_advertise_toggled));
    page->allow_lan = flag_row(page, _("Allow Local Network Access"),
                               _("Keep reaching your local network while using an exit node"),
                               TS_PREF_EXIT_NODE_ALLOW_LAN_ACCESS);
    page->accept_routes = flag_row(page, _("Use Subnet Routes"),
                                   _("Reach the networks other devices advertise"), TS_PREF_ROUTE_ALL);
    page->accept_dns = flag_row(page, _("Use Tailscale DNS"), _("Use your tailnet's DNS settings"),
                                TS_PREF_CORP_DNS);
}

/* ---- SSH ---- */

/* Shows text as the user ssh logs in as, with no apply button, as nothing typed waits to be
 * applied: the row shows one for a change made while it has the focus. */
static void set_ssh_user_text(TsPeerPage *page, const char *text)
{
    AdwEntryRow *row = ADW_ENTRY_ROW(page->ssh_user);

    gtk_editable_set_text(GTK_EDITABLE(row), text);
    adw_entry_row_set_show_apply_button(row, FALSE);
    adw_entry_row_set_show_apply_button(row, TRUE);
}

/* The SSH group's description: why the policies lock it; else why the terminal didn't open, or
 * the user won't do; else where ssh goes, and whether the device may answer. */
static void show_ssh(TsPeerPage *page)
{
    const char *locked = ts_window_get_item_reason(page->window, TS_POLICY_SSH);
    char *text, *markup;

    if (locked != NULL)
        text = g_strdup(locked);
    else if (page->ssh_problem != NULL)
        text = g_strdup(page->ssh_problem);
    else if (page->ssh_online)
        /* Translators: %s is the device's MagicDNS name, or its address. */
        text = g_strdup_printf(_("Log in to %s in a terminal, through Tailscale SSH."),
                               page->ssh_host);
    else
        /* Translators: %s is the device's MagicDNS name, or its address; the device is offline. */
        text = g_strdup_printf(_("Log in to %s in a terminal, through Tailscale SSH. The device is "
                                 "offline, so it may not answer."),
                               page->ssh_host);
    markup = g_markup_escape_text(text, -1);
    adw_preferences_group_set_description(page->ssh_group, markup);
    g_free(markup);
    g_free(text);
}

/*
 * The user ssh is to log in to the device shown as, from the row, in *user, g_free it: what's typed,
 * without the spaces around it, or, nothing typed, this computer's user name, with *typed FALSE.
 * FALSE, with why in the page's problem, if ssh wouldn't take it.
 */
static gboolean read_ssh_user(TsPeerPage *page, char **user, gboolean *typed)
{
    char *text = g_strstrip(g_strdup(gtk_editable_get_text(GTK_EDITABLE(page->ssh_user))));
    const char *problem;

    *typed = text[0] != '\0';
    if (!*typed) {
        g_free(text);
        text = g_strdup(g_get_user_name());
    }
    problem = ts_ssh_user_problem(text);
    g_free(page->ssh_problem);
    page->ssh_problem = g_strdup(problem);
    *user = problem == NULL ? text : NULL;
    if (problem != NULL)
        g_free(text);
    return problem == NULL;
}

/* Keeps user for the device shown, unless it's the one ssh would log in as anyway, the one kept or
 * else this computer's user name, or forgets the one kept for nothing typed, and shows it; or, as
 * the policy refuses it, or it can't be kept, shows the one kept as it is. */
static void keep_ssh_user(TsPeerPage *page, const char *user, gboolean typed)
{
    const char *kept = ts_window_get_ssh_user(page->window, page->peer_id);
    gboolean change = typed ? strcmp(user, kept != NULL ? kept : g_get_user_name()) != 0
                            : kept != NULL;

    if (change && !ts_window_set_ssh_user(page->window, page->peer_id, typed ? user : NULL))
        set_ssh_user_text(page, kept != NULL ? kept : g_get_user_name());
    else
        set_ssh_user_text(page, user);
}

static void on_ssh_user_applied(AdwEntryRow *row, gpointer data)
{
    TsPeerPage *page = data;
    gboolean typed;
    char *user;

    (void)row;
    if (page->peer_id == NULL || page->peer_id[0] == '\0')
        return;
    if (read_ssh_user(page, &user, &typed))
        keep_ssh_user(page, user, typed);
    g_free(user);
    show_ssh(page);
}

/* Opens the terminal, or in a Flatpak, whose sandbox can't start it, copies ssh's command, then
 * keeps the user, so that a policy that locks SSH, read again as the terminal is asked for, stops
 * both. */
static void on_open_terminal_clicked(GtkButton *button, gpointer data)
{
    TsPeerPage *page = data;
    char *user, *why = NULL;
    gboolean typed, done;

    (void)button;
    if (page->peer_id == NULL || page->peer_id[0] == '\0')
        return;
    if (read_ssh_user(page, &user, &typed)) {
        done = ts_flatpak_sandboxed()
                   ? ts_window_copy_ssh_command(page->window, page->peer_id, user, &why)
                   : ts_window_open_ssh(page->window, page->peer_id, user, &why);
        if (done)
            keep_ssh_user(page, user, typed);
        page->ssh_problem = why; /* NULL once it opened or copied, or as a toast said why */
    }
    g_free(user);
    show_ssh(page);
}

static void build_ssh(TsPeerPage *page, GtkWidget *box)
{
    page->ssh_group = add_group(box, _("SSH"));
    /* No mnemonic, as Check's has none (see CHECK_LABEL). */
    page->open_terminal = gtk_button_new_with_label(
        ts_flatpak_sandboxed() ? TS_COPY_COMMAND_LABEL : TS_OPEN_TERMINAL_LABEL);
    gtk_widget_add_css_class(page->open_terminal, "flat");
    g_signal_connect(page->open_terminal, "clicked", G_CALLBACK(on_open_terminal_clicked), page);
    adw_preferences_group_set_header_suffix(page->ssh_group, page->open_terminal);
    page->ssh_user = adw_entry_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(page->ssh_user), TS_SSH_USER_TITLE);
    adw_entry_row_set_input_hints(ADW_ENTRY_ROW(page->ssh_user),
                                  GTK_INPUT_HINT_NO_SPELLCHECK | GTK_INPUT_HINT_NO_EMOJI);
    adw_entry_row_set_show_apply_button(ADW_ENTRY_ROW(page->ssh_user), TRUE);
    g_signal_connect(page->ssh_user, "apply", G_CALLBACK(on_ssh_user_applied), page);
    adw_preferences_group_add(page->ssh_group, page->ssh_user);
}

/*
 * SSH, on another device's page while it runs Tailscale SSH and Tailspin can reach it, unless the
 * policies hide it; locked, its button and user can't be changed, and it says why. The user is set
 * only as the page shows another device, another, or another account's, which keeps users of its
 * own, so that a read leaves what's typed as it is.
 */
static void update_ssh(TsPeerPage *page, const ts_status *status, const ts_prefs *prefs,
                       const ts_peer *peer, gboolean is_self, gboolean another)
{
    ts_item_state state = ts_window_get_item_state(page->window, TS_POLICY_SSH);
    const char *host = is_self ? NULL : ts_ssh_host(status, prefs, peer);
    char *account = is_self ? NULL : ts_pins_account(status, prefs);

    if (!is_self && (another || g_strcmp0(account, page->ssh_account) != 0)) {
        const char *kept = ts_window_get_ssh_user(page->window, peer->id);

        g_free(page->ssh_account);
        page->ssh_account = g_strdup(account);
        g_clear_pointer(&page->ssh_problem, g_free);
        set_ssh_user_text(page, kept != NULL ? kept : g_get_user_name());
    }
    free(account);
    gtk_widget_set_visible(GTK_WIDGET(page->ssh_group), host != NULL && state != TS_ITEM_HIDDEN);
    if (host == NULL)
        return;
    g_free(page->ssh_host);
    page->ssh_host = g_strdup(host);
    page->ssh_online = peer->online;
    gtk_widget_set_sensitive(page->open_terminal, state == TS_ITEM_SHOWN);
    gtk_widget_set_sensitive(page->ssh_user, state == TS_ITEM_SHOWN);
    show_ssh(page);
}

static void build_details(TsPeerPage *page, GtkWidget *box)
{
    page->exit_group = add_group(box, _("Exit Node"));
    page->use_exit = switch_row(page, page->exit_group, _("Use This Exit Node"),
                                _("Send your internet traffic through this device"),
                                G_CALLBACK(on_use_exit_toggled));

    build_ssh(page, box);

    page->watch_group = add_group(box, _("Notifications"));
    page->watch = switch_row(page, page->watch_group, _("Watch This Device"), WATCH_SUBTITLE,
                             G_CALLBACK(on_watch_toggled));

    page->details = add_group(box, _("Details"));
    value_row(page->details, _("Status"), &page->online);
    value_row(page->details, _("Operating System"), &page->os);
    page->owner_row = value_row(page->details, _("Owner"), &page->owner);
    value_row(page->details, _("Connection"), &page->connection);
    /* Translators: when the device was added to the tailnet. */
    value_row(page->details, _("Added"), &page->created);
    page->last_seen_row = value_row(page->details, _("Last Seen"), &page->last_seen);
    value_row(page->details, _("Last Handshake"), &page->handshake);
    /* Translators: how much traffic came from the device, and below, went to it. */
    value_row(page->details, _("Received"), &page->received);
    value_row(page->details, _("Sent"), &page->sent);

    page->traffic_group = add_group(box, _("Traffic"));
    page->traffic = ts_traffic_graph_new(page->traffic_group);
}

/* ---- Taildrop ---- */

static TsFiles *page_files(TsPeerPage *page)
{
    return ts_window_get_files(page->window);
}

static void on_send_activated(AdwActionRow *row, gpointer data)
{
    TsPeerPage *page = data;
    TsFiles *files = page_files(page);

    if (files != NULL && page->peer_id != NULL && page->can_send)
        ts_files_choose(files, page->peer_id, g_object_get_data(G_OBJECT(row), "folders") != NULL);
}

static void on_cancel_clicked(GtkButton *button, gpointer data)
{
    TsFiles *files = page_files(data);

    if (files != NULL)
        ts_files_cancel(files, GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "id")));
}

static void on_save_clicked(GtkButton *button, gpointer data)
{
    TsFiles *files = page_files(data);

    if (files != NULL)
        ts_files_save(files, g_object_get_data(G_OBJECT(button), "name"));
}

static void on_delete_clicked(GtkButton *button, gpointer data)
{
    TsFiles *files = page_files(data);

    if (files != NULL)
        ts_files_delete(files, g_object_get_data(G_OBJECT(button), "name"));
}

static void on_cancel_save_clicked(GtkButton *button, gpointer data)
{
    TsFiles *files = page_files(data);
    const TsFileTransfer *save =
        files != NULL ? ts_files_find_save(files, g_object_get_data(G_OBJECT(button), "name")) : NULL;

    if (save != NULL)
        ts_files_cancel(files, save->id);
}

static void on_save_all_clicked(GtkButton *button, gpointer data)
{
    TsFiles *files = page_files(data);

    (void)button;
    if (files != NULL)
        ts_files_save(files, NULL);
}

static void on_auto_save_toggled(GObject *row, GParamSpec *pspec, gpointer data)
{
    TsPeerPage *page = data;
    TsFiles *files = page_files(page);

    (void)pspec;
    if (files != NULL && !ts_window_is_updating(page->window))
        ts_files_set_auto_save(files, adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
}

static void on_copy_operator_clicked(GtkButton *button, gpointer data)
{
    char *command = ts_operator_command(g_get_user_name());

    copy_text(data, GTK_WIDGET(button), command);
    g_free(command);
}

static GtkWidget *activatable_row(AdwPreferencesGroup *group, const char *title, const char *icon,
                                  GCallback handler, gpointer data)
{
    GtkWidget *row = adw_action_row_new();

    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name(icon));
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
    g_signal_connect(row, "activated", handler, data);
    adw_preferences_group_add(group, row);
    return row;
}

/* A flat icon button; label says what it does, for screen readers. */
static GtkWidget *progress_bar(void)
{
    GtkWidget *bar = gtk_progress_bar_new();

    gtk_widget_set_valign(bar, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(bar, 96, -1);
    return bar;
}

static gboolean on_drop_accept(GtkDropTarget *target, GdkDrop *drop, gpointer data)
{
    TsPeerPage *page = data;

    (void)target;
    return page->can_send && gdk_content_formats_contain_gtype(gdk_drop_get_formats(drop),
                                                               GDK_TYPE_FILE_LIST);
}

static gboolean on_drop(GtkDropTarget *target, const GValue *value, double x, double y,
                        gpointer data)
{
    TsPeerPage *page = data;
    TsFiles *files = page_files(page);
    GSList *list;
    GFile **array;
    guint n;

    (void)target;
    (void)x;
    (void)y;
    if (files == NULL || !page->can_send || page->peer_id == NULL || !G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST))
        return FALSE;
    list = gdk_file_list_get_files(g_value_get_boxed(value));
    array = ts_files_list_array(list, &n); /* the files stay the drop's */
    g_slist_free(list);
    if (array == NULL) /* too many to count: refused, nothing sent */
        return FALSE;
    ts_files_send(files, page->peer_id, array, n);
    g_free(array);
    return TRUE;
}

static void build_files(TsPeerPage *page, GtkWidget *box)
{
    char *command = ts_operator_command(g_get_user_name());
    GtkWidget *copy = copy_button(_("Copy the command"));

    page->send_group = add_group(box, _("Send Files"));
    page->send_files = activatable_row(page->send_group, _("Send Files…"), "document-send-symbolic",
                                       G_CALLBACK(on_send_activated), page);
    page->send_folders = activatable_row(page->send_group, _("Send Folders…"), "folder-symbolic",
                                         G_CALLBACK(on_send_activated), page);
    g_object_set_data(G_OBJECT(page->send_folders), "folders", GINT_TO_POINTER(1));
    page->send_rows = g_hash_table_new_full(NULL, NULL, NULL, g_free);

    page->received_group = add_group(box, _("Received Files"));
    page->save_all = gtk_button_new_with_mnemonic(_("Save _All…"));
    gtk_widget_add_css_class(page->save_all, "flat");
    g_signal_connect(page->save_all, "clicked", G_CALLBACK(on_save_all_clicked), page);
    adw_preferences_group_set_header_suffix(page->received_group, page->save_all);
    page->auto_save = switch_row(page, page->received_group, _("Save Them as They Come"), "",
                                 G_CALLBACK(on_auto_save_toggled));
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(page->auto_save), FALSE);
    page->refused_row = text_row(_("Only root and Tailscale's operator can receive files"), FALSE);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(page->refused_row), command);
    g_signal_connect(copy, "clicked", G_CALLBACK(on_copy_operator_clicked), page);
    adw_action_row_add_suffix(ADW_ACTION_ROW(page->refused_row), copy);
    adw_preferences_group_add(page->received_group, page->refused_row);
    page->none_row = text_row(_("No files waiting"), FALSE);
    gtk_widget_add_css_class(page->none_row, "dim-label");
    adw_preferences_group_add(page->received_group, page->none_row);
    page->file_rows = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    g_free(command);
}

/* ---- The network check ---- */

static void on_check_network_clicked(GtkButton *button, gpointer data)
{
    TsPeerPage *page = data;

    (void)button;
    ts_window_check_network(page->window);
}

/* The network check's button's labels, without a mnemonic: the dialogs over this page take
 * Alt+C, for Cancel or Close, which GTK would otherwise share with this button behind them, and
 * then neither close nor check. */
#define CHECK_LABEL _("Check")
#define CHECKING_LABEL _("Checking…")

static void build_network(TsPeerPage *page, GtkWidget *box)
{
    page->network_group = add_group(box, _("Network"));
    page->check_network = gtk_button_new_with_label(CHECK_LABEL);
    gtk_widget_add_css_class(page->check_network, "flat");
    g_signal_connect(page->check_network, "clicked", G_CALLBACK(on_check_network_clicked), page);
    adw_preferences_group_set_header_suffix(page->network_group, page->check_network);
    page->network_error = text_row("", FALSE);
    adw_preferences_group_add(page->network_group, page->network_error);
    page->network_rows[0] = value_row(page->network_group, _("UDP"), &page->udp);
    page->network_rows[1] = value_row(page->network_group, _("IPv4"), &page->ipv4);
    page->network_rows[2] = value_row(page->network_group, _("IPv6"), &page->ipv6);
    page->network_rows[3] = value_row(page->network_group, _("Address Varies by Destination"), &page->varies);
    page->network_rows[4] = value_row(page->network_group, _("Port Mapping"), &page->port_mapping);
    page->captive_row = value_row(page->network_group, _("Captive Portal"), &page->captive);
    page->network_rows[5] = value_row(page->network_group, _("Nearest DERP Region"), &page->nearest);
    page->latency_row = adw_expander_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(page->latency_row), _("Latency to Each Region"));
    adw_preferences_group_add(page->network_group, page->latency_row);
    page->network_rows[6] = page->latency_row;
    page->latency_rows = g_ptr_array_new();
}

/* A region's name, else its code, else its ID. */
static char *region_label(const ts_derp_map *map, int64_t id)
{
    const ts_derp_region *r = ts_derp_map_find(map, id);

    if (r != NULL && r->name[0] != '\0')
        return g_strdup(r->name);
    if (r != NULL && r->code[0] != '\0')
        return g_strdup(r->code);
    /* Translators: a DERP region known only by its number. */
    return g_strdup_printf(_("Region %lld"), (long long)id);
}

/* A connection's time alone may be answered by something on the way: said so. */
static char *latency_text(const ts_netcheck_latency *lat)
{
    if (lat->latency_us < 0)
        return g_strdup(_("No answer"));
    /* Translators: a latency in milliseconds; "to connect" when it's a connection's time alone. */
    return g_strdup_printf(lat->by_connect ? _("%.1f ms to connect") : _("%.1f ms"), (double)lat->latency_us / 1000.0);
}

static const char *found_text(ts_found found)
{
    return found == TS_FOUND_YES ? _("Yes") : found == TS_FOUND_NO ? _("No") : _("Unknown");
}

/* The latencies' list, rebuilt for a new result. */
static void show_latencies(TsPeerPage *page, const TsNetcheck *check)
{
    const ts_netcheck_report *r = &check->report;

    for (guint i = 0; i < page->latency_rows->len; i++)
        adw_expander_row_remove(ADW_EXPANDER_ROW(page->latency_row), page->latency_rows->pdata[i]);
    g_ptr_array_set_size(page->latency_rows, 0);
    adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(page->latency_row),
                                  r->over_tcp ? _("Over TCP, as no answer came over UDP") : "");
    for (size_t i = 0; i < r->n_latencies; i++) {
        const ts_netcheck_latency *lat = &r->latencies[i];
        const ts_derp_region *region = ts_derp_map_find(&check->map, lat->region_id);
        char *name = region_label(&check->map, lat->region_id), *text = latency_text(lat);
        GtkWidget *row = text_row(name, FALSE), *label = gtk_label_new(text);

        if (region != NULL && region->code[0] != '\0') {
            adw_action_row_set_subtitle(ADW_ACTION_ROW(row), region->code);
            adw_action_row_set_subtitle_selectable(ADW_ACTION_ROW(row), FALSE);
        }
        gtk_widget_add_css_class(label, "dim-label");
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), label);
        adw_expander_row_add_row(ADW_EXPANDER_ROW(page->latency_row), row);
        g_ptr_array_add(page->latency_rows, row);
        g_free(name);
        g_free(text);
    }
}

void ts_peer_page_update_network(TsPeerPage *page, const TsNetcheck *check, gboolean checking)
{
    gboolean is_self = page->peer_id != NULL && page->peer_id[0] == '\0';
    gboolean have = check != NULL && check->error == NULL;
    const ts_netcheck_report *r;
    const ts_netcheck_latency *nearest = NULL;
    GString *found;
    char *text;

    gtk_widget_set_visible(GTK_WIDGET(page->network_group), is_self);
    gtk_widget_set_sensitive(page->check_network, !checking);
    gtk_button_set_label(GTK_BUTTON(page->check_network), checking ? CHECKING_LABEL : CHECK_LABEL);
    gtk_widget_set_visible(page->network_error, check != NULL && check->error != NULL);
    if (check != NULL && check->error != NULL)
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(page->network_error), check->error);
    for (size_t i = 0; i < G_N_ELEMENTS(page->network_rows); i++)
        gtk_widget_set_visible(page->network_rows[i], have);
    /* The captive portal check runs only when STUN answers are slow to come. */
    gtk_widget_set_visible(page->captive_row, have && check->report.captive_portal != TS_FOUND_UNKNOWN);
    if (check == NULL) {
        adw_preferences_group_set_description(
            page->network_group,
            _("How this device reaches the tailnet's DERP servers, which relay its traffic when "
              "devices can't connect directly."));
    } else {
        GDateTime *when = g_date_time_new_from_unix_local(check->when / G_USEC_PER_SEC);
        char *time = when != NULL ? g_date_time_format(when, "%X") : g_strdup("");
        char *escaped = g_markup_escape_text(time != NULL ? time : "", -1);

        /* Translators: %s is a time of day. */
        text = g_strdup_printf(_("Checked at %s."), escaped);
        adw_preferences_group_set_description(page->network_group, text);
        g_free(text);
        g_free(escaped);
        g_free(time);
        if (when != NULL)
            g_date_time_unref(when);
    }
    if (!have || check->when == page->network_shown)
        return;
    page->network_shown = check->when;
    r = &check->report;
    /* Translators: whether UDP works, on this device's network. */
    gtk_label_set_text(GTK_LABEL(page->udp), r->udp ? _("Works") : _("Blocked"));
    gtk_label_set_text(GTK_LABEL(page->ipv4), r->global_v4[0] != '\0' ? r->global_v4 : _("None found"));
    gtk_label_set_text(GTK_LABEL(page->ipv6), r->global_v6[0] != '\0' ? r->global_v6
                                              : r->os_has_ipv6       ? _("None found")
                                                                     : _("Not on this system"));
    gtk_label_set_text(GTK_LABEL(page->varies), found_text(ts_relay_address_varies(r)));
    found = g_string_new(NULL);
    if (r->upnp == TS_FOUND_YES)
        g_string_append(found, "UPnP");
    if (r->nat_pmp == TS_FOUND_YES)
        g_string_append(found, found->len > 0 ? ", NAT-PMP" : "NAT-PMP");
    if (r->pcp == TS_FOUND_YES)
        g_string_append(found, found->len > 0 ? ", PCP" : "PCP");
    gtk_label_set_text(GTK_LABEL(page->port_mapping), found->len > 0                ? found->str
                                                      : r->upnp == TS_FOUND_UNKNOWN ? _("Unknown")
                                                                                    : _("None found"));
    g_string_free(found, TRUE);
    gtk_label_set_text(GTK_LABEL(page->captive),
                       /* Translators: whether a captive portal was found. */
                       r->captive_portal == TS_FOUND_YES ? _("Found") : _("None found"));
    for (size_t i = 0; i < r->n_latencies; i++) {
        if (r->latencies[i].region_id == r->preferred_region)
            nearest = &r->latencies[i];
    }
    if (nearest != NULL) {
        char *name = region_label(&check->map, nearest->region_id), *latency = latency_text(nearest);

        /* Translators: a DERP region's name, then its latency, as "Frankfurt, 12.3 ms". */
        text = g_strdup_printf(_("%s, %s"), name, latency);
        gtk_label_set_text(GTK_LABEL(page->nearest), text);
        g_free(text);
        g_free(latency);
        g_free(name);
    } else {
        gboolean any = FALSE;
        for (size_t i = 0; i < r->n_latencies; i++)
            any = any || r->latencies[i].latency_us >= 0;
        /* connections' times alone don't tell the nearest */
        gtk_label_set_text(GTK_LABEL(page->nearest), any ? _("Not known") : _("None answered"));
    }
    show_latencies(page, check);
}

/* Two frames on, once the page is laid out, puts the group it scrolls to at its top. */
static gboolean on_scroll_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
    TsPeerPage *page = data;
    GtkWidget *viewport = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(page->scroller));
    graphene_point_t at;

    (void)widget;
    (void)clock;
    if (++page->scroll_frames < 2)
        return G_SOURCE_CONTINUE;
    page->scroll_tick = 0;
    if (GTK_IS_VIEWPORT(viewport) &&
        gtk_widget_compute_point(page->scroll_to,
                                 gtk_viewport_get_child(GTK_VIEWPORT(viewport)), &GRAPHENE_POINT_INIT(0, 0),
                                 &at))
        gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(page->scroller)),
                                 at.y);
    return G_SOURCE_REMOVE;
}

static void scroll_to(TsPeerPage *page, AdwPreferencesGroup *group)
{
    page->scroll_to = GTK_WIDGET(group);
    if (page->scroll_tick == 0) {
        page->scroll_frames = 0;
        page->scroll_tick = gtk_widget_add_tick_callback(page->scroller, on_scroll_tick, page, NULL);
    }
}

void ts_peer_page_show_network(TsPeerPage *page)
{
    adw_expander_row_set_expanded(ADW_EXPANDER_ROW(page->latency_row), TRUE);
    scroll_to(page, page->network_group);
}

void ts_peer_page_show_received(TsPeerPage *page)
{
    scroll_to(page, page->received_group);
}

void ts_peer_page_show_traffic(TsPeerPage *page)
{
    scroll_to(page, page->traffic_group);
}

void ts_peer_page_forget_traffic(TsPeerPage *page)
{
    ts_traffic_graph_update(page->traffic, NULL, NULL);
}

/* ---- Pings ---- */

static void on_ping_clicked(GtkButton *button, gpointer data)
{
    TsPeerPage *page = data;

    (void)button;
    if (page->pinging)
        ts_window_stop_ping(page->window);
    else if (page->ping_ip != NULL)
        ts_window_ping(page->window, page->ping_ip);
}

static void build_ping(TsPeerPage *page, GtkWidget *box)
{
    page->ping_group = add_group(box, _("Ping"));
    page->ping_button = gtk_button_new_with_mnemonic(_("_Ping"));
    gtk_widget_add_css_class(page->ping_button, "flat");
    g_signal_connect(page->ping_button, "clicked", G_CALLBACK(on_ping_clicked), page);
    adw_preferences_group_set_header_suffix(page->ping_group, page->ping_button);
    page->ping_rows = g_ptr_array_new();
}

/* The address a ping goes to, as tailscale ping takes a device's: its first, if it's one. */
static char *ping_address(const ts_peer *peer)
{
    char *path = peer->n_ips > 0 ? ts_ping_path(peer->ips[0]) : NULL;
    char *ip = path != NULL ? g_strdup(peer->ips[0]) : NULL;

    free(path);
    return ip;
}

/* A DERP reply's region: its name and code, else either, else its ID. */
static char *derp_region(const TsPinged *p)
{
    const char *code = p->result.derp_code;

    if (p->region_name != NULL && code[0] != '\0')
        /* Translators: a DERP region's name, then its code, as "Frankfurt (fra)". */
        return g_strdup_printf(_("%s (%s)"), p->region_name, code);
    if (p->region_name != NULL)
        return g_strdup(p->region_name);
    if (code[0] != '\0')
        return g_strdup(code);
    return g_strdup_printf(_("Region %lld"), (long long)p->result.derp_region);
}

/* Which way a reply came, for its row's title, and from where, for its subtitle, or NULL. */
static const char *reply_way(const TsPinged *p, char **where)
{
    *where = NULL;
    switch (p->result.via) {
    case TS_PING_VIA_DIRECT:
        *where = g_strdup(p->result.endpoint);
        /* Translators: a ping's reply, which came straight from the device. */
        return _("Direct");
    case TS_PING_VIA_PEER_RELAY:
        *where = g_strdup(p->result.endpoint);
        return _("Through a peer relay");
    case TS_PING_VIA_DERP:
        *where = derp_region(p);
        return _("Relayed through DERP");
    case TS_PING_VIA_UNKNOWN:
    default:
        /* Translators: a ping's reply, which came in a way Tailscale doesn't say. */
        return _("Reply");
    }
}

/* A ping's row: which way its reply came, from where, and how long it took; or that none came. */
static GtkWidget *ping_row(const TsPinged *p)
{
    GtkWidget *row = adw_action_row_new();
    const char *title;
    char *where;

    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    if (p->timed_out) {
        title = _("No reply");
        where = g_strdup_printf(ngettext("Timed out after %d second", "Timed out after %d seconds",
                                         TS_PING_TIMEOUT_MS / 1000),
                                TS_PING_TIMEOUT_MS / 1000);
    } else {
        char *latency = g_strdup_printf(_("%.1f ms"), (double)p->result.latency_us / 1000.0);
        GtkWidget *label = gtk_label_new(latency);

        title = reply_way(p, &where);
        gtk_widget_add_css_class(label, "dim-label");
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), label);
        g_free(latency);
    }
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    if (where != NULL)
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), where);
    g_free(where);
    return row;
}

/* What the run came to, or will: the group's description. */
static char *ping_summary(TsPeerPage *page, const TsPingRun *run)
{
    const GPtrArray *pings;
    guint answered = 0;

    if (run == NULL && page->no_ping != NULL)
        return g_strdup(page->no_ping);
    if (run == NULL && !page->peer_online)
        return g_strdup(_("The device is offline, so it may not answer."));
    if (run == NULL)
        return g_strdup(_("How fast the device answers through Tailscale, and whether its answers "
                          "come directly or through a relay."));
    switch (ts_ping_run_get_state(run)) {
    case TS_PING_RUNNING:
        return g_strdup_printf(_("Pinging %s…"), ts_ping_run_get_ip(run));
    case TS_PING_STOPPED:
        return g_strdup(_("Stopped."));
    case TS_PING_FAILED:
        return g_strdup(ts_ping_run_get_error(run));
    case TS_PING_DONE:
    default:
        break;
    }
    pings = ts_ping_run_get_pings(run);
    for (guint i = 0; i < pings->len; i++)
        answered += !((const TsPinged *)pings->pdata[i])->timed_out;
    if (answered == 0)
        return g_strdup(page->peer_online ? _("The device didn't answer.")
                                          : _("The device didn't answer. It's offline."));
    if (answered == pings->len)
        return g_strdup(_("The device answered every ping."));
    return g_strdup_printf(ngettext("The device answered %u of %u ping.",
                                    "The device answered %u of %u pings.", pings->len),
                           answered, pings->len);
}

void ts_peer_page_update_ping(TsPeerPage *page, const TsPingRun *run)
{
    const GPtrArray *pings = run != NULL ? ts_ping_run_get_pings(run) : NULL;
    guint n = pings != NULL ? pings->len : 0;
    char *summary = ping_summary(page, run);
    char *markup = g_markup_escape_text(summary, -1);

    page->pinging = run != NULL && ts_ping_run_get_state(run) == TS_PING_RUNNING;
    gtk_button_set_label(GTK_BUTTON(page->ping_button), page->pinging ? _("_Stop") : _("_Ping"));
    gtk_widget_set_sensitive(page->ping_button, page->pinging || page->ping_ip != NULL);
    adw_preferences_group_set_description(page->ping_group, markup);
    /* Rows are added as pings end; a new run, with fewer, starts the list again. */
    if (page->ping_rows->len > n) {
        for (guint i = 0; i < page->ping_rows->len; i++)
            adw_preferences_group_remove(page->ping_group, page->ping_rows->pdata[i]);
        g_ptr_array_set_size(page->ping_rows, 0);
    }
    for (guint i = page->ping_rows->len; i < n; i++) {
        GtkWidget *row = ping_row(pings->pdata[i]);

        adw_preferences_group_add(page->ping_group, row);
        g_ptr_array_add(page->ping_rows, row);
    }
    g_free(markup);
    g_free(summary);
}

void ts_peer_page_show_ping(TsPeerPage *page)
{
    scroll_to(page, page->ping_group);
}

/* ---- The connection check ---- */

static void on_check_connection_clicked(GtkButton *button, gpointer data)
{
    TsPeerPage *page = data;

    (void)button;
    if (page->checking)
        ts_window_stop_connection_check(page->window);
    else if (page->ping_ip != NULL)
        ts_window_check_connection(page->window, page->ping_ip);
}

static void build_connection(TsPeerPage *page, GtkWidget *box)
{
    page->connection_group = add_group(box, _("Connection"));
    /* No mnemonic, as Check's (see CHECK_LABEL), nor for Stop, which Ping's has. */
    page->check_connection = gtk_button_new_with_label(CHECK_LABEL);
    gtk_widget_add_css_class(page->check_connection, "flat");
    g_signal_connect(page->check_connection, "clicked", G_CALLBACK(on_check_connection_clicked),
                     page);
    adw_preferences_group_set_header_suffix(page->connection_group, page->check_connection);
    page->path_row = text_row("", FALSE);
    page->path_latency = gtk_label_new(NULL);
    gtk_widget_add_css_class(page->path_latency, "dim-label");
    adw_action_row_add_suffix(ADW_ACTION_ROW(page->path_row), page->path_latency);
    adw_preferences_group_add(page->connection_group, page->path_row);
    page->reason_row = text_row("", FALSE);
    adw_preferences_group_add(page->connection_group, page->reason_row);
}

#define CONNECTION_ABOUT \
    _("Whether the connection to the device is direct or relayed, and if relayed, the likely " \
      "reason.")

/* What the check came to, or will, beside what its rows show: the group's description. */
static char *connection_summary(TsPeerPage *page, const TsConnectionCheck *check)
{
    if (check == NULL && !page->peer_online)
        return g_strdup(_("The device is offline, so it may not answer."));
    if (check == NULL)
        return g_strdup(CONNECTION_ABOUT);
    switch (ts_connection_check_get_state(check)) {
    case TS_CONNECTION_PINGING:
        return g_strdup_printf(_("Pinging %s until a reply comes directly…"),
                               ts_connection_check_get_ip(check));
    case TS_CONNECTION_CHECKING_NETWORK:
        return g_strdup(_("No reply came directly: checking this device's network…"));
    case TS_CONNECTION_STOPPED:
        return g_strdup(_("Stopped."));
    case TS_CONNECTION_FAILED:
        return g_strdup(ts_connection_check_get_error(check));
    case TS_CONNECTION_DONE:
    default:
        break;
    }
    if (ts_connection_check_get_reply(check) == NULL)
        return g_strdup(page->peer_online ? _("The device didn't answer.")
                                          : _("The device didn't answer. It's offline."));
    return g_strdup(CONNECTION_ABOUT); /* the rows tell what it found */
}

/* The row of the way the reply came, as a ping's row tells it. */
static void show_path(TsPeerPage *page, const TsPinged *reply)
{
    char *where, *latency = g_strdup_printf(_("%.1f ms"), (double)reply->result.latency_us / 1000.0);

    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(page->path_row), reply_way(reply, &where));
    adw_action_row_set_subtitle(ADW_ACTION_ROW(page->path_row), where != NULL ? where : "");
    gtk_label_set_text(GTK_LABEL(page->path_latency), latency);
    g_free(latency);
    g_free(where);
}

/* The row of why the reply came through a relay: the likely reason, and what to try. */
static void show_reason(TsPeerPage *page, const TsConnectionCheck *check)
{
    const TsNetcheck *network = ts_connection_check_get_network(check);
    const ts_relay_text *text = ts_relay_describe(ts_connection_check_get_cause(check));
    char *detail = network != NULL && network->error != NULL
                       ? g_strdup(network->error)
                       /* Translators: a relayed connection's likely cause, then what to try. */
                       : g_strdup_printf(_("%s %s"), _(text->explanation), _(text->suggestion));

    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(page->reason_row), _(text->title));
    adw_action_row_set_subtitle(ADW_ACTION_ROW(page->reason_row), detail);
    g_free(detail);
}

void ts_peer_page_update_connection(TsPeerPage *page, const TsConnectionCheck *check)
{
    TsConnectionState state =
        check != NULL ? ts_connection_check_get_state(check) : TS_CONNECTION_STOPPED;
    const TsPinged *reply = check != NULL ? ts_connection_check_get_reply(check) : NULL;
    char *summary = connection_summary(page, check);
    char *markup = g_markup_escape_text(summary, -1);

    page->checking = check != NULL && ts_connection_check_running(check);
    gtk_button_set_label(GTK_BUTTON(page->check_connection), page->checking ? _("Stop") : CHECK_LABEL);
    gtk_widget_set_sensitive(page->check_connection, page->checking || page->ping_ip != NULL);
    adw_preferences_group_set_description(page->connection_group, markup);
    /* The way, once the pings ended by themselves, kept if the check stops after; why, once this
     * device's network was checked. */
    gtk_widget_set_visible(page->path_row, reply != NULL && ts_connection_check_pings_ended(check));
    if (gtk_widget_get_visible(page->path_row))
        show_path(page, reply);
    gtk_widget_set_visible(page->reason_row,
                           state == TS_CONNECTION_DONE && ts_connection_check_relayed(check));
    if (gtk_widget_get_visible(page->reason_row))
        show_reason(page, check);
    g_free(markup);
    g_free(summary);
}

void ts_peer_page_show_connection(TsPeerPage *page)
{
    scroll_to(page, page->connection_group);
}

TsPeerPage *ts_peer_page_new(TsWindow *window)
{
    TsPeerPage *page = g_new0(TsPeerPage, 1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 24);
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *clamp = adw_clamp_new();
    GtkWidget *copy_dns_name = copy_button(_("Copy DNS name"));

    page->window = window;
    gtk_widget_set_margin_top(box, 24);
    gtk_widget_set_margin_bottom(box, 24);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);

    page->title = gtk_label_new(NULL);
    gtk_label_set_wrap(GTK_LABEL(page->title), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(page->title), PANGO_WRAP_WORD_CHAR);
    gtk_widget_add_css_class(page->title, "title-1");
    page->dns_name = gtk_label_new(NULL);
    gtk_label_set_selectable(GTK_LABEL(page->dns_name), TRUE);
    gtk_label_set_wrap(GTK_LABEL(page->dns_name), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(page->dns_name), PANGO_WRAP_WORD_CHAR);
    /* One line where there's room: beside the button, a wrapping label would
     * otherwise ask for little width, and wrap where it needn't. */
    gtk_label_set_natural_wrap_mode(GTK_LABEL(page->dns_name), GTK_NATURAL_WRAP_NONE);
    gtk_widget_add_css_class(page->dns_name, "dim-label");
    g_signal_connect(copy_dns_name, "clicked", G_CALLBACK(on_copy_dns_name_clicked), page);
    page->dns_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(page->dns_box, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(page->dns_box), page->dns_name);
    gtk_box_append(GTK_BOX(page->dns_box), copy_dns_name);
    gtk_box_append(GTK_BOX(header), page->title);
    gtk_box_append(GTK_BOX(header), page->dns_box);
    gtk_box_append(GTK_BOX(box), header);

    row_list_init(&page->addresses, add_group(box, _("Tailscale Addresses")));
    build_settings(page, box);
    build_details(page, box);
    build_network(page, box);
    build_connection(page, box);
    build_ping(page, box);
    build_files(page, box);
    row_list_init(&page->routes, add_group(box, _("Subnet Routes")));
    /* No mnemonic, as its dialog's Offer takes Alt+O over it (see Check's). */
    page->offer_route = gtk_button_new_with_label(_("Offer…"));
    gtk_widget_add_css_class(page->offer_route, "flat");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(page->offer_route), "win.offer-route");
    adw_preferences_group_set_header_suffix(page->routes.group, page->offer_route);
    page->route_stops = g_ptr_array_new();
    row_list_init(&page->health, add_group(box, _("Warnings")));

    adw_clamp_set_child(ADW_CLAMP(clamp), box);
    page->scroller = g_object_ref_sink(gtk_scrolled_window_new());
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(page->scroller), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(page->scroller), clamp);
    {
        GtkDropTarget *drop = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);

        g_signal_connect(drop, "accept", G_CALLBACK(on_drop_accept), page);
        g_signal_connect(drop, "drop", G_CALLBACK(on_drop), page);
        gtk_widget_add_controller(page->scroller, GTK_EVENT_CONTROLLER(drop));
    }
    return page;
}

void ts_peer_page_free(TsPeerPage *page)
{
    if (page->scroll_tick != 0)
        gtk_widget_remove_tick_callback(page->scroller, page->scroll_tick);
    g_object_unref(page->scroller);
    row_list_finalize(&page->addresses);
    row_list_finalize(&page->routes);
    g_ptr_array_unref(page->route_stops);
    row_list_finalize(&page->health);
    ts_traffic_graph_free(page->traffic);
    g_hash_table_unref(page->send_rows);
    g_hash_table_unref(page->file_rows);
    g_ptr_array_unref(page->latency_rows);
    g_ptr_array_unref(page->ping_rows);
    g_free(page->ping_ip);
    g_free(page->ssh_host);
    g_free(page->ssh_account);
    g_free(page->ssh_problem);
    g_free(page->exit_node_id);
    g_free(page->peer_id);
    g_free(page);
}

GtkWidget *ts_peer_page_get_widget(TsPeerPage *page)
{
    return page->scroller;
}

static void update_addresses(TsPeerPage *page, const ts_peer *peer)
{
    if (!row_list_needs_rebuild(&page->addresses, peer->ips, peer->n_ips))
        return;
    for (size_t i = 0; i < peer->n_ips; i++)
        row_list_add(&page->addresses, address_row(page, peer->ips[i]));
    adw_preferences_group_set_description(page->addresses.group,
                                          peer->n_ips == 0 ? _("No addresses yet.") : NULL);
}

static void on_stop_offering_clicked(GtkButton *button, gpointer data)
{
    TsPeerPage *page = data;

    ts_window_stop_offering_route(page->window, g_object_get_data(G_OBJECT(button), "route"));
}

/*
 * Subnet routes, leaving out the default routes an exit node advertises: the
 * routes a peer serves, but for the addresses of the services it hosts, or the
 * routes this device offers, whether the control server approved them, and a
 * button that stops offering each. The policies may hide that button and
 * Offer…, or lock them, saying why under the group's title, as Taildrop's
 * groups do; the routes still show, as they're the device's state.
 */
static void update_routes(TsPeerPage *page, const ts_peer *peer, char *const *routes, size_t n,
                          gboolean is_self)
{
    ts_item_state state = ts_window_get_item_state(page->window, TS_POLICY_OFFER_ROUTES);
    const char *locked = is_self ? ts_window_get_item_reason(page->window, TS_POLICY_OFFER_ROUTES)
                                 : NULL;
    GPtrArray *shown = g_ptr_array_new();
    GPtrArray *key = g_ptr_array_new_with_free_func(g_free);

    g_ptr_array_add(key, g_strdup(is_self ? "offered" : "served"));
    for (size_t i = 0; i < n; i++) {
        if (ts_route_is_exit(routes[i]) || (!is_self && ts_route_is_tailscale_address(routes[i])))
            continue;
        g_ptr_array_add(shown, routes[i]);
        g_ptr_array_add(key, g_strdup_printf("%s %d", routes[i],
                                             is_self && ts_peer_route_approved(peer, routes[i])));
    }
    if (row_list_needs_rebuild(&page->routes, (char *const *)key->pdata, key->len)) {
        adw_preferences_group_set_title(page->routes.group,
                                        is_self ? _("Offered Subnet Routes") : _("Subnet Routes"));
        g_ptr_array_set_size(page->route_stops, 0); /* gone with their rows */
        for (guint i = 0; i < shown->len; i++) {
            const char *route = g_ptr_array_index(shown, i);
            GtkWidget *row = text_row(route, TRUE);
            if (is_self) {
                char *label = g_strdup_printf(_("Stop offering %s"), route);
                GtkWidget *stop = icon_button("list-remove-symbolic", _("Stop Offering"), label);

                adw_action_row_set_subtitle(ADW_ACTION_ROW(row),
                                            ts_peer_route_approved(peer, route)
                                                ? _("Approved")
                                                : _("Waiting for approval"));
                g_object_set_data_full(G_OBJECT(stop), "route", g_strdup(route), g_free);
                g_signal_connect(stop, "clicked", G_CALLBACK(on_stop_offering_clicked), page);
                adw_action_row_add_suffix(ADW_ACTION_ROW(row), stop);
                g_ptr_array_add(page->route_stops, stop);
                g_free(label);
            }
            row_list_add(&page->routes, row);
        }
    }
    /* As the policies have it now, which may change while the routes stay as they were. */
    gtk_widget_set_visible(page->offer_route, is_self && state != TS_ITEM_HIDDEN);
    for (guint i = 0; i < page->route_stops->len; i++) {
        GtkWidget *stop = g_ptr_array_index(page->route_stops, i);

        gtk_widget_set_visible(stop, state != TS_ITEM_HIDDEN);
        gtk_widget_set_sensitive(stop, state == TS_ITEM_SHOWN);
    }
    adw_preferences_group_set_description(page->routes.group,
                                          locked != NULL ? locked
                                          : shown->len > 0 ? NULL
                                          : is_self        ? _("This device offers no subnet routes.")
                                                           : _("No subnet routes."));
    g_ptr_array_unref(key);
    g_ptr_array_unref(shown);
}

static void update_health(TsPeerPage *page, const ts_status *status)
{
    if (!row_list_needs_rebuild(&page->health, status->health, status->n_health))
        return;
    for (size_t i = 0; i < status->n_health; i++)
        row_list_add(&page->health, text_row(status->health[i], FALSE));
}

/* Shows a switch as the policies have its item: hidden; or locked, saying why in place of its
 * subtitle, with its value as tailscaled has it; or as it is. */
static void show_item(TsPeerPage *page, GtkWidget *row, ts_policy_item item)
{
    ts_item_state state = ts_window_get_item_state(page->window, item);
    const char *why = ts_window_get_item_reason(page->window, item);

    gtk_widget_set_visible(row, state != TS_ITEM_HIDDEN);
    gtk_widget_set_sensitive(row, state == TS_ITEM_SHOWN);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row),
                                why != NULL ? why : g_object_get_data(G_OBJECT(row), "subtitle"));
}

static void update_settings(TsPeerPage *page, const ts_status *status, const ts_prefs *prefs)
{
    const ts_peer *exit = ts_status_find_peer(status, prefs->exit_node_id);
    char *value = ts_exit_node_label(status, prefs);

    gtk_label_set_text(GTK_LABEL(page->exit_node_value), value);
    g_free(value);
    gtk_widget_set_visible(page->exit_node_arrow, exit != NULL);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(page->exit_node_row), exit != NULL);
    g_free(page->exit_node_id);
    page->exit_node_id = exit != NULL ? g_strdup(exit->id) : NULL;

    adw_switch_row_set_active(ADW_SWITCH_ROW(page->advertise_exit),
                              ts_prefs_advertises_exit_node(prefs));
    adw_switch_row_set_active(ADW_SWITCH_ROW(page->allow_lan), prefs->exit_node_allow_lan_access);
    adw_switch_row_set_active(ADW_SWITCH_ROW(page->accept_routes), prefs->route_all);
    adw_switch_row_set_active(ADW_SWITCH_ROW(page->accept_dns), prefs->corp_dns);
    show_item(page, page->advertise_exit, TS_POLICY_RUN_EXIT_NODE);
    show_item(page, page->allow_lan, TS_POLICY_LAN_ACCESS);
    show_item(page, page->accept_routes, TS_POLICY_SUBNET_ROUTES);
    show_item(page, page->accept_dns, TS_POLICY_TAILSCALE_DNS);
}

static void set_date(GtkWidget *label, ts_time t)
{
    GDateTime *date = t != TS_TIME_NONE ? g_date_time_new_from_unix_local(t) : NULL;
    char *text = date != NULL ? g_date_time_format(date, "%x") : NULL;

    gtk_label_set_text(GTK_LABEL(label), text != NULL ? text : _("Unknown"));
    g_free(text);
    if (date != NULL)
        g_date_time_unref(date);
}

static void set_ago(GtkWidget *label, ts_time t, gint64 now)
{
    char text[TS_FORMAT_SIZE];

    ts_format_ago(t, now, text, sizeof text);
    gtk_label_set_text(GTK_LABEL(label), text);
}

static void set_bytes(GtkWidget *label, int64_t bytes)
{
    char text[TS_FORMAT_SIZE];

    ts_format_bytes(bytes, text, sizeof text);
    gtk_label_set_text(GTK_LABEL(label), text);
}

static void update_details(TsPeerPage *page, const ts_peer *peer, gint64 now)
{
    char connection[256];

    ts_peer_describe_connection(peer, connection, sizeof connection);
    gtk_label_set_text(GTK_LABEL(page->online), peer->online ? _("Online") : _("Offline"));
    gtk_label_set_text(GTK_LABEL(page->os), peer->os[0] != '\0' ? peer->os : _("Unknown"));
    gtk_label_set_text(GTK_LABEL(page->owner), peer->owner);
    gtk_widget_set_visible(page->owner_row, peer->owner[0] != '\0');
    gtk_label_set_text(GTK_LABEL(page->connection), connection);
    set_date(page->created, peer->created);
    set_ago(page->last_seen, peer->last_seen, now);
    gtk_widget_set_visible(page->last_seen_row, !peer->online);
    set_ago(page->handshake, peer->last_handshake, now);
    set_bytes(page->received, peer->rx_bytes);
    set_bytes(page->sent, peer->tx_bytes);
    ts_traffic_graph_update(page->traffic, ts_window_get_traffic(page->window), peer->id);
}

void ts_peer_page_update(TsPeerPage *page, const ts_status *status, const ts_prefs *prefs,
                         const ts_peer *peer, gboolean is_self, gint64 now)
{
    const char *id = is_self ? "" : peer->id;
    gboolean another = page->peer_id == NULL || strcmp(page->peer_id, id) != 0;

    if (another) {
        g_free(page->peer_id);
        page->peer_id = g_strdup(id);
        gtk_adjustment_set_value(
            gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(page->scroller)), 0);
    }
    gtk_label_set_text(GTK_LABEL(page->title), peer->name);
    gtk_label_set_text(GTK_LABEL(page->dns_name), peer->dns_name);
    gtk_widget_set_visible(page->dns_box, peer->dns_name[0] != '\0');
    update_addresses(page, peer);

    gtk_widget_set_visible(GTK_WIDGET(page->settings), is_self);
    gtk_widget_set_visible(GTK_WIDGET(page->health.group), is_self && status->n_health > 0);
    gtk_widget_set_visible(GTK_WIDGET(page->details), !is_self);
    /* tailscaled counts traffic for the other devices alone. */
    gtk_widget_set_visible(GTK_WIDGET(page->traffic_group), !is_self);
    gtk_widget_set_visible(GTK_WIDGET(page->exit_group),
                           !is_self && (peer->exit_node_option || peer->exit_node) &&
                               ts_window_get_item_state(page->window, TS_POLICY_EXIT_NODES) !=
                                   TS_ITEM_HIDDEN);
    gtk_widget_set_visible(GTK_WIDGET(page->ping_group), !is_self);
    /* Not Mullvad's exit nodes, which the list shows only while one is in use or recommended. */
    gtk_widget_set_visible(GTK_WIDGET(page->watch_group), !is_self && !ts_peer_is_mullvad(peer) &&
                                                              ts_window_can_watch(page->window));
    page->peer_online = peer->online;
    g_free(page->ping_ip);
    /* Mullvad's servers have no disco key, so tailscaled sends them no ping, and waits forever. */
    page->ping_ip = is_self || ts_peer_is_mullvad(peer) ? NULL : ping_address(peer);
    page->no_ping = ts_peer_is_mullvad(peer)  ? _("Mullvad's exit nodes don't answer Tailscale's pings.")
                    : page->ping_ip == NULL ? _("The device has no Tailscale address to ping.")
                                            : NULL;
    /* Checked with pings: not this device's, nor one that can't be pinged, whose Ping says why. */
    gtk_widget_set_visible(GTK_WIDGET(page->connection_group), page->ping_ip != NULL);
    update_ssh(page, status, prefs, peer, is_self, another);
    if (is_self) {
        update_settings(page, status, prefs);
        update_health(page, status);
        update_routes(page, peer, prefs->advertise_routes, prefs->n_advertise_routes, TRUE);
    } else {
        update_details(page, peer, now);
        adw_switch_row_set_active(ADW_SWITCH_ROW(page->use_exit),
                                  peer->exit_node || strcmp(prefs->exit_node_id, peer->id) == 0);
        show_item(page, page->use_exit, TS_POLICY_EXIT_NODES);
        adw_switch_row_set_active(ADW_SWITCH_ROW(page->watch),
                                  ts_window_is_watched(page->window, peer->id));
        adw_action_row_set_subtitle(ADW_ACTION_ROW(page->watch),
                                    ts_window_tells_of_watched(page->window)
                                        ? WATCH_SUBTITLE
                                        : _("Show Notifications is off, in Preferences"));
        update_routes(page, peer, peer->routes, peer->n_routes, FALSE);
    }
}

static char *progress_text(const TsFileTransfer *t)
{
    char done[TS_FORMAT_SIZE], total[TS_FORMAT_SIZE];

    if (!t->started)
        return g_strdup(_("Waiting its turn"));
    if (t->peer_id != NULL && t->reported && t->done >= t->total)
        return g_strdup(_("Sent, waiting for the device to take it"));
    if (t->total == 0)
        /* Translators: a file's transfer, about to begin. */
        return g_strdup(C_("file transfer", "Starting"));
    if (t->done >= t->total)
        return g_strdup(_("Received, writing it to the disk"));
    ts_format_bytes((int64_t)MIN(t->done, (guint64)G_MAXINT64), done, sizeof done);
    ts_format_bytes((int64_t)MIN(t->total, (guint64)G_MAXINT64), total, sizeof total);
    /* Translators: a transfer's progress, two sizes, as "1.5 MB of 12.3 MB". */
    return g_strdup_printf(_("%s of %s"), done, total);
}

static void set_progress(GtkWidget *bar, const TsFileTransfer *t)
{
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar),
                                  t->total > 0 ? (double)t->done / (double)t->total : 0.0);
}

/* Rows for the sends to the peer shown, updated in place, so a cancel button keeps its focus. */
static void update_sends(TsPeerPage *page, TsFiles *files)
{
    const GPtrArray *transfers = ts_files_get_transfers(files);
    GHashTable *seen = g_hash_table_new(NULL, NULL);
    GHashTableIter iter;
    gpointer key, value;

    for (guint i = 0; i < transfers->len; i++) {
        const TsFileTransfer *t = transfers->pdata[i];
        FileRow *r;
        char *text;

        if (t->peer_id == NULL || g_strcmp0(t->peer_id, page->peer_id) != 0)
            continue;
        g_hash_table_add(seen, GUINT_TO_POINTER(t->id));
        r = g_hash_table_lookup(page->send_rows, GUINT_TO_POINTER(t->id));
        if (r == NULL) {
            char *label = g_strdup_printf(_("Cancel sending %s"), t->name);
            GtkWidget *cancel = icon_button("process-stop-symbolic", _("Cancel"), label);

            r = g_new0(FileRow, 1);
            r->row = text_row(t->name, FALSE);
            r->progress = progress_bar();
            r->cancel = cancel;
            g_object_set_data(G_OBJECT(cancel), "id", GUINT_TO_POINTER(t->id));
            g_signal_connect(cancel, "clicked", G_CALLBACK(on_cancel_clicked), page);
            adw_action_row_add_suffix(ADW_ACTION_ROW(r->row), r->progress);
            adw_action_row_add_suffix(ADW_ACTION_ROW(r->row), cancel);
            adw_preferences_group_add(page->send_group, r->row);
            g_hash_table_insert(page->send_rows, GUINT_TO_POINTER(t->id), r);
            g_free(label);
        }
        text = progress_text(t);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(r->row), text);
        set_progress(r->progress, t);
        g_free(text);
        if (t->started && t->reported && t->done >= t->total && !r->waiting) {
            /* All of it went: the button stops the wait, as the device may still take it. */
            char *label = g_strdup_printf(_("Stop waiting for the device to take %s"), t->name);
            gtk_widget_set_tooltip_text(r->cancel, _("Stop Waiting"));
            gtk_accessible_update_property(GTK_ACCESSIBLE(r->cancel), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                           label, -1);
            r->waiting = TRUE;
            g_free(label);
        }
    }
    g_hash_table_iter_init(&iter, page->send_rows);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        if (!g_hash_table_contains(seen, key)) {
            adw_preferences_group_remove(page->send_group, ((FileRow *)value)->row);
            g_hash_table_iter_remove(&iter);
        }
    }
    g_hash_table_unref(seen);
}

static FileRow *file_row(TsPeerPage *page, const char *name)
{
    FileRow *r = g_new0(FileRow, 1);
    char *save_label = g_strdup_printf(_("Save %s"), name);
    char *delete_label = g_strdup_printf(_("Delete %s"), name);
    char *cancel_label = g_strdup_printf(_("Cancel saving %s"), name);

    r->row = text_row(name, FALSE);
    r->progress = progress_bar();
    r->save = icon_button("document-save-symbolic", _("Save…"), save_label);
    r->remove = icon_button("user-trash-symbolic", _("Delete…"), delete_label);
    r->cancel = icon_button("process-stop-symbolic", _("Cancel"), cancel_label);
    g_object_set_data_full(G_OBJECT(r->save), "name", g_strdup(name), g_free);
    g_object_set_data_full(G_OBJECT(r->remove), "name", g_strdup(name), g_free);
    g_object_set_data_full(G_OBJECT(r->cancel), "name", g_strdup(name), g_free);
    g_signal_connect(r->save, "clicked", G_CALLBACK(on_save_clicked), page);
    g_signal_connect(r->remove, "clicked", G_CALLBACK(on_delete_clicked), page);
    g_signal_connect(r->cancel, "clicked", G_CALLBACK(on_cancel_save_clicked), page);
    adw_action_row_add_suffix(ADW_ACTION_ROW(r->row), r->progress);
    adw_action_row_add_suffix(ADW_ACTION_ROW(r->row), r->save);
    adw_action_row_add_suffix(ADW_ACTION_ROW(r->row), r->remove);
    adw_action_row_add_suffix(ADW_ACTION_ROW(r->row), r->cancel);
    adw_preferences_group_add(page->received_group, r->row);
    g_free(save_label);
    g_free(delete_label);
    g_free(cancel_label);
    return r;
}

/* This device's received files, rows updated in place; a save shows its progress. Locked,
 * they can't be saved or deleted, but a save under way can still be stopped. */
static void update_received(TsPeerPage *page, TsFiles *files, const TsSnapshot *snapshot,
                            gboolean usable)
{
    const char *folder = ts_files_get_receive_folder(files);
    GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
    GHashTableIter iter;
    gpointer key, value;
    char *where;

    gtk_widget_set_visible(page->refused_row, snapshot->files_refused);
    gtk_widget_set_visible(page->auto_save, snapshot->have_files);
    gtk_widget_set_visible(page->none_row, snapshot->have_files && snapshot->n_files == 0);
    gtk_widget_set_visible(page->save_all, snapshot->have_files && snapshot->n_files > 1);
    gtk_widget_set_sensitive(page->save_all, usable);
    gtk_widget_set_sensitive(page->auto_save, usable);
    adw_switch_row_set_active(ADW_SWITCH_ROW(page->auto_save), ts_files_get_auto_save(files));
    where = folder != NULL ? ts_flatpak_display_name(folder) : g_strdup(_("Into a folder you choose"));
    adw_action_row_set_subtitle(ADW_ACTION_ROW(page->auto_save), where);
    g_free(where);
    for (size_t i = 0; snapshot->have_files && i < snapshot->n_files; i++) {
        const ts_waiting_file *w = &snapshot->files[i];
        const TsFileTransfer *save = ts_files_find_save(files, w->name);
        FileRow *r = g_hash_table_lookup(page->file_rows, w->name);
        char *text;

        if (r == NULL) {
            r = file_row(page, w->name);
            g_hash_table_insert(page->file_rows, g_strdup(w->name), r);
        }
        g_hash_table_add(seen, w->name);
        if (save != NULL) {
            text = progress_text(save);
        } else {
            /* Why it wasn't saved as it came stays here, as a toast may have come
             * while the window was hidden. */
            const char *failure = ts_files_get_save_failure(files, w->name);
            char size[TS_FORMAT_SIZE];

            ts_format_bytes(w->size, size, sizeof size);
            /* Translators: a file's size, then why it wasn't saved as it came. */
            text = failure != NULL ? g_strdup_printf(_("%s — %s"), size, failure) : g_strdup(size);
        }
        adw_action_row_set_subtitle(ADW_ACTION_ROW(r->row), text);
        g_free(text);
        gtk_widget_set_visible(r->progress, save != NULL);
        if (save != NULL)
            set_progress(r->progress, save);
        gtk_widget_set_visible(r->save, save == NULL);
        gtk_widget_set_visible(r->remove, save == NULL);
        gtk_widget_set_visible(r->cancel, save != NULL);
        gtk_widget_set_sensitive(r->save, usable);
        gtk_widget_set_sensitive(r->remove, usable);
    }
    g_hash_table_iter_init(&iter, page->file_rows);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        if (!g_hash_table_contains(seen, key)) {
            adw_preferences_group_remove(page->received_group, ((FileRow *)value)->row);
            g_hash_table_iter_remove(&iter);
        }
    }
    g_hash_table_unref(seen);
}

void ts_peer_page_update_files(TsPeerPage *page, TsFiles *files, const TsSnapshot *snapshot)
{
    gboolean is_self = page->peer_id != NULL && page->peer_id[0] == '\0';
    const ts_peer *peer = page->peer_id != NULL && !is_self
                              ? ts_status_find_peer(&snapshot->status, page->peer_id)
                              : NULL;
    ts_item_state taildrop = ts_window_get_item_state(page->window, TS_POLICY_TAILDROP);
    const char *locked = ts_window_get_item_reason(page->window, TS_POLICY_TAILDROP);

    /* Without the operator's rights, tailscaled refuses to send files, as it refuses the list;
     * the administrator's policy may lock Taildrop, or hide it. */
    page->can_send = peer != NULL && !snapshot->files_refused && taildrop == TS_ITEM_SHOWN &&
                     ts_taildrop_can_send(peer->taildrop_target);
    gtk_widget_set_visible(GTK_WIDGET(page->send_group), peer != NULL && taildrop != TS_ITEM_HIDDEN);
    /* A tailscaled without Taildrop, or without a folder for it, lists no files. */
    gtk_widget_set_visible(GTK_WIDGET(page->received_group),
                           is_self && (snapshot->have_files || snapshot->files_refused) &&
                               taildrop != TS_ITEM_HIDDEN);
    adw_preferences_group_set_description(page->received_group, locked);
    if (peer != NULL) {
        adw_preferences_group_set_description(
            page->send_group, locked != NULL          ? locked
                              : page->can_send          ? _("Or drop them on this page.")
                              : snapshot->files_refused ? _("Only root and Tailscale's operator can send files.")
                                                        : ts_taildrop_target_reason(peer->taildrop_target));
        gtk_widget_set_sensitive(page->send_files, page->can_send);
        gtk_widget_set_sensitive(page->send_folders, page->can_send);
    }
    update_sends(page, files);
    if (is_self)
        update_received(page, files, snapshot, taildrop == TS_ITEM_SHOWN);
}
