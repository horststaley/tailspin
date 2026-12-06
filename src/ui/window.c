#include "ui/window.h"

#include <glib/gi18n.h>
#include <stdlib.h>
#include <string.h>

#include "core/drive.h"
#include "core/format.h"
#include "core/notices.h"
#include "core/pins.h"
#include "core/sidebar.h"
#include "core/ssh.h"
#include "core/status.h"
#include "core/taildrop.h"
#include "core/watch.h"
#include "ui/about.h"
#include "ui/accounts.h"
#include "ui/actions.h"
#include "ui/automatic-page.h"
#include "ui/bus.h"
#include "ui/client.h"
#include "ui/control-server.h"
#include "ui/exit-node-menu.h"
#include "ui/file-sharing-page.h"
#include "ui/files.h"
#include "ui/flatpak.h"
#include "ui/mini-window.h"
#include "ui/mullvad-page.h"
#include "ui/networks.h"
#include "ui/notifier.h"
#include "ui/offer-route.h"
#include "ui/peer-page.h"
#include "ui/preferences.h"
#include "ui/rename-share.h"
#include "ui/search.h"
#include "ui/service-page.h"
#include "ui/settings.h"
#include "ui/share-port.h"
#include "ui/sharing-page.h"
#include "ui/tray-status.h"
#include "ui/tray.h"
#include "ui/watcher.h"

#define LOGIN_POLL_SECONDS 1
#define LOGIN_WAIT_SECONDS 30
/* A login URL tailscaled hasn't replaced within this long is one it still trusts. */
#define LOGIN_REUSE_SECONDS 3
/* tailscaled waits for the control server as it logs out, and a logout cut
 * short can't be tried again until tailscaled restarts, so this is long;
 * tailscale's own command waits as long as it takes. */
#define LOGOUT_TIMEOUT_MS (2 * 60 * 1000)
/* The main menu's sections, in order: the view, the accounts while tailscaled
 * shows them, then this device's tailnet and the application. */
#define ACCOUNTS_SECTION 1
/* How long This Device waits for the window to have the focus, which a
 * Wayland desktop asks of an app that sets the clipboard, to copy the address. */
#define COPY_WAIT_SECONDS 3
/* How long a window started hidden waits for a tray to show the icon, as one
 * may come up after Tailspin, at login, before it shows itself. */
#define START_HIDDEN_WAIT_SECONDS 10
/* How long a watched device's change lasts before a notification tells it; the tests' build makes
 * it shorter. */
#ifndef TS_WATCH_HOLD_SECONDS
#define TS_WATCH_HOLD_SECONDS 60
#endif
/* How long a watched device stays online, with no traffic to it, before a notification tells it
 * came online, so that a sleeping laptop's brief wakes aren't told; the tests' build makes it
 * shorter. */
#ifndef TS_WATCH_IDLE_HOLD_SECONDS
#define TS_WATCH_IDLE_HOLD_SECONDS (15 * 60)
#endif
/* Taken off that, as reads a minute apart are timed by when tailscaled answers, which may come a
 * little sooner after a read's start than the read before's did: the read a minute on still tells
 * a change. */
#define WATCH_SLACK_US (G_USEC_PER_SEC / 2)
/* The notifications of a watched device are of this kind, then its stable ID. */
#define WATCH_KIND "watch "
/* How long the window waits after a message of tailscaled's event stream to read what it says
 * changed, so that messages that come together, as a switch's, are read together. */
#define READ_SOON_MS 100

struct _TsWindow {
    AdwApplicationWindow parent_instance;

    ts_localapi_addr addr;
    TsActions *actions; /* connect, use exit nodes and switch accounts, whoever asks */
    GCancellable *cancellable;
    guint poll_id;
    guint poll_seconds;
    gboolean fetching;
    gboolean fetch_again;
    unsigned again_reads; /* what to read once the read under way ends, with fetch_again */
    TsBus *bus;           /* tailscaled's event stream, till the window leaves the application */
    gboolean live;        /* the stream is up: what it says changed is read as it says so */
    gboolean policy_streamed; /* it says as tailscaled's system policy changes, from 1.102 on */
    char *live_error;     /* why it's down, for people, once it went down, or couldn't come up */
    guint soon_id;        /* reads what the stream said changed, at soon_when */
    unsigned soon_reads;
    gint64 soon_when;
    gboolean soon_devices; /* messages of devices alone called for some of soon_reads */
    gint64 devices_read_at; /* when the last read messages of devices alone called for began */
    /* This device's drive:share attribute, as the status had it at the last read of Taildrive's
     * shares. */
    gboolean drive_shareable;
    unsigned stale_reads; /* what messages said changed since the read under way began */
    gint64 unstreamed_at; /* when the last read of what the stream doesn't carry began */
    gint64 full_at;       /* when the last read of everything began */
    guint watch_due_id;   /* reads again as a watched device's change will have lasted */
    guint edits_pending; /* changes sent to tailscaled and not yet answered */
    guint edit_changes;  /* bumped as each change is sent and answered */
    guint shown_changes; /* edit_changes as the fetch the window shows began */
    gboolean action_running; /* one of the actions started, counted among the changes */
    /* Tailspin connected, disconnected, logged out or switched accounts since the last fetch
     * shown, which the notifications then don't tell of: see notify_changes. */
    gboolean tailspin_changed;
    gboolean login_told;  /* the connection's notification shown last tells of a login needed */
    TsNotifier *notifier; /* once one is to be shown, while the application has a bus */
    GPtrArray *files_told; /* the names the notification of files tells of */
    TsWatcher *watcher;    /* the devices watched, followed from read to read */
    gboolean updating;
    gboolean login_pending;
    gboolean logout_pending; /* until a fetch after the logout's answer shows its result */
    gboolean logout_sent;    /* until the logout's answer: closing the window waits for it */
    gboolean switch_pending; /* until a fetch after an account switch's answer shows its result */
    gboolean switched;       /* tailscaled switched accounts, and no fetch has shown it yet */
    gint64 login_started; /* monotonic microseconds */
    char *login_url;      /* the login URL tailscaled had when the user asked to log in */
    TsSnapshot *snapshot;  /* the last successful fetch, or NULL */
    ts_suggestion_asked suggestion_asked; /* when a fetch last asked which exit node to recommend */
    AdwDialog *permission_dialog;

    AdwToastOverlay *toasts;
    GMenu *menu;          /* the main menu, which both menu buttons show */
    GMenu *menu_view;     /* its first section: Use Exit Node, Show Offline Devices */
    GMenu *menu_tailnet;  /* its tailnet's: the admin console, Log Out */
    GMenu *accounts;      /* its accounts section, in it while tailscaled shows the accounts */
    char *accounts_shown; /* what that section lists, or NULL while it's out of the menu */
    GMenu *tray_menu;     /* the tray icon's menu */
    GMenu *tray_state;    /* its section: Connected, Use Exit Node, and This Device last */
    GMenu *tray_accounts; /* its section with the accounts as a submenu, while the main menu has them */
    char *device_label;   /* the This Device item's label */
    TsPolicy *policy;     /* the administrator's, as last read */
    ts_item_state item_states[TS_POLICY_N_ITEMS]; /* by it, and tailscaled's, as last read */
    char *item_reasons[TS_POLICY_N_ITEMS];        /* why each locked one is, or NULL */
    char *menus_shown;    /* what the menus' sections the policies change show, or NULL before */
    char *banner;         /* why everything is locked, when the policy can't be used, or NULL */
    char *fetch_error;    /* why the last fetch shown failed, or NULL after one that didn't */
    GtkWidget *message_banner; /* says it over the messages */
    GtkWidget *content_banner; /* over the page shown */
    GtkWidget *sidebar_banner; /* and over the list, while the window is too narrow for both */
    TsSettings *settings; /* Tailspin's own, which outlive the window */
    TsTray *tray;         /* the icon in the desktop's tray, or NULL without one */
    char *tray_bus;       /* the session bus's address, or NULL without one or once the window has left */
    char *tray_id;        /* the icon's ID */
    AdwDialog *preferences; /* the preferences window, while it's open */
    AdwDialog *about;       /* the About window, while it's open */
    AdwDialog *offer_route; /* the dialog that offers a subnet route, while it's open */
    AdwDialog *share_port;  /* the dialog that shares a port, while it's open */
    AdwDialog *control_server_dialog; /* the dialog that changes the control server, while it's open */
    TsFiles *files;       /* Taildrop: NULL once the window left the application */
    TsNetworks *networks; /* exit node by network: see ts_window_follow_networks */
    TsNetcheck *netcheck; /* the last network check's result, or NULL */
    gboolean netchecking; /* a network check is under way */
    char *self_node;      /* this device's node ID, as the last fetch that had it said, or NULL */
    guint node_changes;   /* bumped as it changes, as another account's node has another ID */
    ts_netcheck_options netcheck_options; /* for --screenshot, where the router's probes go; zeros else */
    TsPingRun *ping;      /* the ping of the device shown, from its page, or NULL */
    TsConnectionCheck *connection; /* the check of its connection, from its page, or NULL */
    char *ping_peer;      /* that device's stable ID, while either is there */
    ts_traffic *traffic;  /* each device's traffic, as each read samples it, or NULL */
    TsTrafficClock traffic_clock; /* for --screenshot, the samples' clock, or NULL */
    gpointer traffic_clock_data;
    TsTerminalLaunch terminal_launch; /* for --screenshot, in place of a terminal, or NULL */
    gpointer terminal_launch_data;
    char *traffic_account; /* whose devices traffic has, as ts_pins_account names it, or NULL */
    TsMiniWindow *mini;   /* the mini window, once made, till this one goes */
    gboolean mini_in_use; /* the mini window is the one Tailspin shows, in this one's place */
    gboolean quitting;    /* closing the window ends Tailspin, though the tray shows the icon */
    gboolean close_on_logout; /* closed while a logout waits, and not into the tray */
    guint start_timeout;  /* started hidden, the wait for a tray to show the icon */
    guint copy_timeout;   /* This Device copies the address once the window has the focus */
    GtkStack *stack;
    GtkWidget *message_menu_button;
    GtkWidget *message_switch;
    AdwStatusPage *message;
    GtkWidget *spinner;
    GtkWidget *login_box;
    GtkWidget *login_button;
    GtkWidget *auth_url; /* the login page's address, for copying into a browser */
    GtkWidget *control_server;        /* the login page's control server, which Log In uses */
    GtkWidget *control_server_change; /* its Change… */
    GtkWidget *control_server_why;    /* why Change… is locked, if it is */

    AdwNavigationSplitView *split;
    GtkWidget *peers_menu_button;
    GtkWidget *peers_switch;
    AdwWindowTitle *sidebar_title;
    GtkSearchBar *search_bar;
    GtkWidget *search_entry;
    char *query;            /* the search entry's text, folded */
    gboolean searching;     /* the query has words: the pinned found show first, as Pinned */
    gboolean show_offline;  /* the devices offline are shown */
    GtkListBox *sidebar;
    GtkWidget *placeholder; /* says that no device or service matches the search */
    AdwNavigationPage *content;
    GtkStack *content_stack; /* a device's page, the Automatic choice, Mullvad's exit nodes, or a
                              * service's page */
    GtkWidget *pin_button;   /* pins the device or service shown */
    char *pins_account;      /* whose pins, and devices watched, the pages change (see update_pins),
                              * or NULL */
    TsPeerPage *page;
    TsAutomaticPage *automatic_page;
    TsMullvadPage *mullvad_page;
    TsServicePage *service_page;
    TsSharingPage *sharing_page;
    TsFileSharingPage *file_sharing_page;
    char *selected_id; /* "" for this device */
    GHashTable *rows;  /* stable ID ("" for this device) to sidebar row */
    GtkListBoxRow *automatic_row; /* leads to the Automatic choice, while there are exit nodes */
    gboolean automatic_shown;     /* the content shows the Automatic choice, not selected_id's page */
    GtkListBoxRow *mullvad_row; /* leads to Mullvad's exit nodes, while the status lists any */
    gboolean mullvad_shown;     /* the content shows Mullvad's exit nodes, not selected_id's page */
    /* leads to the Web Sharing page, unless the policies hide sharing */
    GtkListBoxRow *sharing_row;
    gboolean sharing_shown;     /* the content shows the Web Sharing page, not selected_id's page */
    /* leads to the File Sharing page, unless the policies hide Taildrive */
    GtkListBoxRow *file_sharing_row;
    gboolean file_sharing_shown; /* the content shows the File Sharing page, not selected_id's */
    GHashTable *service_rows;   /* service name to sidebar row */
    GHashTable *group_rows;     /* a group's key (see group_key) to its heading's row */
    char *service_shown; /* the service whose page the content shows, not selected_id's, or NULL */
};

G_DEFINE_FINAL_TYPE(TsWindow, ts_window, ADW_TYPE_APPLICATION_WINDOW)

static guint updated_signal;
static guint network_checked_signal;
static guint pinged_signal;
static guint connection_checked_signal;

static void ts_window_refresh(TsWindow *self);
static void drop_ping(TsWindow *self);
static TsMiniWindow *get_mini(TsWindow *self);
static void switch_window(TsWindow *self, gboolean mini);
static gboolean window_active(TsWindow *self);
static void toast_error(TsWindow *self, const char *what, GError *error);

gboolean ts_window_is_updating(TsWindow *self)
{
    return self->updating;
}

const TsSnapshot *ts_window_get_snapshot(TsWindow *self)
{
    return self->snapshot;
}

const TsPolicy *ts_window_get_policy(TsWindow *self)
{
    return self->policy;
}

ts_item_state ts_window_get_item_state(TsWindow *self, ts_policy_item item)
{
    g_return_val_if_fail((unsigned)item < TS_POLICY_N_ITEMS, TS_ITEM_LOCKED);
    return self->item_states[item];
}

const char *ts_window_get_item_reason(TsWindow *self, ts_policy_item item)
{
    g_return_val_if_fail((unsigned)item < TS_POLICY_N_ITEMS, NULL);
    return self->item_reasons[item];
}

/* The window in use, which Tailspin shows: the mini window, or this one. */
static GtkWindow *front(TsWindow *self)
{
    TsMiniWindow *mini = self->mini_in_use ? get_mini(self) : NULL;

    return mini != NULL ? GTK_WINDOW(mini) : GTK_WINDOW(self);
}

void ts_window_toast(TsWindow *self, const char *text)
{
    AdwToast *toast;
    AdwDialog *dialog;
    GtkWindow *window;

    if (self->toasts == NULL) /* the window is closing */
        return;
    toast = adw_toast_new("");
    adw_toast_set_use_markup(toast, FALSE);
    adw_toast_set_title(toast, text);
    window = front(self);
    if (window != GTK_WINDOW(self)) {
        ts_mini_window_add_toast(TS_MINI_WINDOW(window), toast);
        return;
    }
    /* On the preferences window while it's shown, as it dims the window's own, and blocks it. */
    dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(self));
    if (ADW_IS_PREFERENCES_DIALOG(dialog))
        adw_preferences_dialog_add_toast(ADW_PREFERENCES_DIALOG(dialog), toast);
    else
        adw_toast_overlay_add_toast(self->toasts, toast);
}

static gboolean tray_shown(TsWindow *self)
{
    return self->tray != NULL && ts_tray_get_state(self->tray) == TS_TRAY_SHOWN;
}

/* Shows the window in use, the mini window or this one, raised with the activation token a tray
 * gave, if any. */
static void present(TsWindow *self, const char *token)
{
    GtkWindow *window = front(self);

    self->quitting = FALSE;
    self->close_on_logout = FALSE; /* shown again: see on_logout_sent */
    g_clear_handle_id(&self->start_timeout, g_source_remove); /* shown: no more hidden start */
    if (token != NULL)
        gtk_window_set_startup_id(window, token);
    gtk_window_present(window);
}

/* Shows the window for a click in the tray's menu, with the activation token
 * the tray gave for it, which a Wayland desktop needs to raise it. */
static void present_from_tray(TsWindow *self)
{
    char *token = self->tray != NULL ? ts_tray_take_token(self->tray) : NULL;

    present(self, token);
    g_free(token);
}

/* Brings the window forward, as hidden in the tray, minimized or behind
 * another, to show something a change made from the tray's menu came to: a
 * failure, or a dialog. Hidden, it isn't active, whatever GTK says: see
 * window_active. */
static void reveal(TsWindow *self)
{
    if (!window_active(self) && !self->quitting)
        present_from_tray(self);
}

static void on_permission_dialog_closed(AdwDialog *dialog, gpointer data)
{
    TsWindow *self = data;

    (void)dialog;
    self->permission_dialog = NULL;
}

/* A command for the user to run, which they can select and copy. */
static GtkWidget *command_label(const char *text)
{
    GtkWidget *label = gtk_label_new(text);

    gtk_label_set_selectable(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_widget_add_css_class(label, "monospace");
    return label;
}

/* tailscaled lets only root and the operator the current account's settings
 * name change them: says so, and gives the command that makes the user it. */
static void show_operator_dialog(TsWindow *self, const char *heading, const char *body)
{
    char *text;

    reveal(self);
    if (self->permission_dialog != NULL)
        return;
    self->permission_dialog = adw_alert_dialog_new(heading, NULL);
    adw_alert_dialog_set_body(ADW_ALERT_DIALOG(self->permission_dialog), body);
    text = ts_operator_command(g_get_user_name());
    adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(self->permission_dialog),
                                     command_label(text));
    adw_alert_dialog_add_response(ADW_ALERT_DIALOG(self->permission_dialog), "close", _("_Close"));
    g_signal_connect(self->permission_dialog, "closed", G_CALLBACK(on_permission_dialog_closed),
                     self);
    adw_dialog_present(self->permission_dialog, GTK_WIDGET(front(self)));
    g_free(text);
}

static void show_permission_dialog(TsWindow *self)
{
    show_operator_dialog(self, _("Permission Needed"),
                         _("Only root and Tailscale's operator can change its settings, and each "
                           "account on this device names its own operator. To make your user the "
                           "operator of the account in use, run this command in a terminal:"));
}

/* Tells the user why something, what, didn't happen, as tailscaled says. */
static void tell_failure(TsWindow *self, const ts_localapi_response *resp, const char *what)
{
    char reason[512];
    char *text;

    reveal(self);
    ts_localapi_describe_failure(&self->addr, resp, reason, sizeof reason);
    text = g_strdup_printf(_("%s: %s"), what, reason);
    ts_window_toast(self, text);
    g_free(text);
}

/* Tells the user why a change didn't happen. */
static void report_failure(TsWindow *self, const ts_localapi_response *resp, const char *what)
{
    if (resp->error == TS_LOCALAPI_OK && resp->status == 403)
        show_permission_dialog(self);
    else
        tell_failure(self, resp, what);
}

void ts_window_report_files_refused(TsWindow *self)
{
    show_operator_dialog(self, _("Permission Needed"),
                         _("Only root and Tailscale's operator can send and receive files, and "
                           "each account on this device names its own operator. To make your user "
                           "the operator of the account in use, run this command in a terminal:"));
}

void ts_window_report_failure(TsWindow *self, const ts_localapi_response *resp, const char *what)
{
    if (resp->error == TS_LOCALAPI_OK && resp->status == 403 &&
        ts_taildrop_access_denied(resp->status, resp->body, resp->body_len))
        ts_window_report_files_refused(self);
    else /* any other 403, as the receiving device's, relayed through file-put, too */
        tell_failure(self, resp, what);
}

TsFiles *ts_window_get_files(TsWindow *self)
{
    return self->files;
}

void ts_window_send_opened(TsWindow *self, GFile *const *files, guint n)
{
    if (self->files != NULL)
        ts_files_send_opened(self->files, files, n);
}

/*
 * Once tailscaled has begun logging out, a failure leaves this device
 * disconnected but still logged in at the control server, and tailscaled's
 * control client without the login: trying again fails until tailscaled
 * restarts.
 */
static void show_logout_failure(TsWindow *self, const ts_localapi_response *resp)
{
    AdwDialog *dialog = adw_alert_dialog_new(_("Couldn't Log Out"), NULL);
    char reason[512];
    char *body;

    ts_localapi_describe_failure(&self->addr, resp, reason, sizeof reason);
    /* Translators: %s is why logging out failed. */
    body = g_strdup_printf(_("%s\n\n"
                             "Tailscale may have disconnected this device without logging it out "
                             "of your tailnet. If so, tailscaled has to restart before it can try "
                             "again; then log out with the tailscale command, for example:"),
                           reason);
    adw_alert_dialog_set_body(ADW_ALERT_DIALOG(dialog), body); /* plain text, not markup */
    adw_alert_dialog_set_extra_child(
        ADW_ALERT_DIALOG(dialog),
        command_label("sudo systemctl restart tailscaled && sudo tailscale logout"));
    adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "close", _("_Close"));
    adw_dialog_present(dialog, GTK_WIDGET(self));
    g_free(body);
}

/* Counts a change as sent: see send_change. */
static void change_sent(TsWindow *self)
{
    self->edits_pending++;
    self->edit_changes++;
}

/* Counts a change as answered, and fetches again: see send_change. */
static void change_answered(TsWindow *self)
{
    self->edits_pending--;
    self->edit_changes++;
    ts_window_refresh(self);
}

static void on_change_sent(GObject *source, GAsyncResult *result, gpointer data)
{
    char *what = data;
    ts_localapi_response *resp = ts_client_send_finish(result);

    if (resp != NULL) { /* NULL: cancelled, as the window is closing */
        if (!ts_localapi_succeeded(resp))
            report_failure(TS_WINDOW(source), resp, what);
        ts_client_response_free(resp);
        change_answered(TS_WINDOW(source));
    }
    g_free(what);
}

static void on_logout_sent(GObject *source, GAsyncResult *result, gpointer data)
{
    ts_localapi_response *resp = ts_client_send_finish(result);
    TsWindow *self = TS_WINDOW(source);
    gboolean hidden;

    (void)data;
    self->logout_sent = FALSE;
    if (resp == NULL)
        return;
    /* Closed while the logout waited, the window was only hidden: see
     * on_close_request and close_hidden. It finishes closing now, unless
     * there's a failure to show, or it went into the tray. Hidden behind the
     * mini window, it shows a failure in the mini window's place. */
    hidden = !gtk_widget_get_visible(GTK_WIDGET(self));
    if (hidden && ts_localapi_succeeded(resp) && self->close_on_logout) {
        ts_client_response_free(resp);
        gtk_window_destroy(GTK_WINDOW(self));
        return;
    }
    if (hidden && !ts_localapi_succeeded(resp)) {
        gboolean quitting = self->quitting;

        /* The full window shows it, in the mini window's place; quitting, Tailspin still ends
         * once it's closed. */
        if (self->mini_in_use)
            switch_window(self, FALSE);
        else
            gtk_window_present(GTK_WINDOW(self));
        self->quitting = quitting;
    }
    if (resp->error == TS_LOCALAPI_OK && resp->status == 403)
        show_permission_dialog(self);
    else if (!ts_localapi_succeeded(resp))
        show_logout_failure(self, resp);
    ts_client_response_free(resp);
    change_answered(self);
}

/* Sends a change, waiting up to timeout_ms for its answer, which goes to
 * callback, which calls change_answered. Fetches begun before the answer may
 * not show the change, so they are dropped until the answer brings a new one. */
static void send_change(TsWindow *self, const char *method, const char *path, const char *body,
                        int timeout_ms, GAsyncReadyCallback callback, gpointer data)
{
    change_sent(self);
    ts_client_send_async(&self->addr, method, path, body, timeout_ms, self, self->cancellable,
                         callback, data);
}

/* Sends a prefs edit made by ts_prefs_edit_*, NULL meaning memory ran out, its answer going to
 * callback with data, which is g_free'd if the edit isn't sent. */
static void send_edit_to(TsWindow *self, char *body, GAsyncReadyCallback callback, char *data)
{
    if (body == NULL) {
        ts_window_toast(self, _("Out of memory."));
        g_free(data);
        return;
    }
    send_change(self, "PATCH", "/localapi/v0/prefs", body, TS_LOCALAPI_TIMEOUT_MS, callback, data);
    free(body);
}

/* Sends a prefs edit made by ts_prefs_edit_*; NULL means memory ran out. */
static void send_edit(TsWindow *self, char *body, const char *what)
{
    send_edit_to(self, body, on_change_sent, g_strdup(what));
}

static void update_content(TsWindow *self);

/* Shows the page again after a refused change, the switch the user turned among it. */
static gboolean on_refused(gpointer data)
{
    TsWindow *self = data;

    if (self->snapshot != NULL && self->page != NULL)
        update_content(self);
    return G_SOURCE_REMOVE;
}

/*
 * Whether the administrator's policy, read again now, lets the user change the
 * item; else says why, after what, and shows the page again once the handler
 * that asked has returned, as a switch set back within its own handler would
 * ask again.
 */
static gboolean allowed(TsWindow *self, ts_policy_item item, const char *what)
{
    char *why, *text;

    if (ts_policy_allows(&ts_window_read_policy(self)->policy, item))
        return TRUE;
    why = ts_policy_refusal(self->policy);
    text = g_strdup_printf(_("%s: %s"), what, why);
    ts_window_toast(self, text);
    g_free(text);
    g_free(why);
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, on_refused, g_object_ref(self), g_object_unref);
    return FALSE;
}

/* The policy's item for a setting of this device's page. */
static ts_policy_item flag_item(ts_pref_flag flag)
{
    switch (flag) {
    case TS_PREF_ROUTE_ALL:
        return TS_POLICY_SUBNET_ROUTES;
    case TS_PREF_CORP_DNS:
        return TS_POLICY_TAILSCALE_DNS;
    case TS_PREF_EXIT_NODE_ALLOW_LAN_ACCESS:
        return TS_POLICY_LAN_ACCESS;
    case TS_PREF_WANT_RUNNING:
    default:
        return TS_POLICY_N_ITEMS; /* none: the actions connect and disconnect */
    }
}

void ts_window_set_flag(TsWindow *self, ts_pref_flag flag, gboolean value)
{
    ts_policy_item item = flag_item(flag);

    if (flag == TS_PREF_WANT_RUNNING)
        return;
    if (item != TS_POLICY_N_ITEMS && !allowed(self, item, _("Couldn't change the setting")))
        return;
    send_edit(self, ts_prefs_edit_flag(flag, value), _("Couldn't change the setting"));
}

void ts_window_use_exit_node(TsWindow *self, const char *id)
{
    if (id == NULL || id[0] == '\0')
        ts_actions_run(self->actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL, NULL, NULL);
    else
        ts_actions_run(self->actions, TS_ACTION_EXIT_NODE, id, NULL, NULL);
}

void ts_window_set_auto_exit_node(TsWindow *self, gboolean on)
{
    if (on)
        ts_actions_run(self->actions, TS_ACTION_EXIT_NODE, TS_AUTO_EXIT_NODE, NULL, NULL);
    else
        ts_actions_run(self->actions, TS_ACTION_STOP_USING_EXIT_NODE, NULL, NULL, NULL);
}

/*
 * Sends body, an edit of the routes this device offers, which it takes, once the window shows
 * tailscaled's state as it is after every change the window sent, or counted, was answered.
 * Built from the list shown, it would else undo a change not yet shown, so it's dropped, and a
 * toast says so: not_now. what is what fails, for the toast that says why, as "Couldn't offer
 * 10.0.0.0/8".
 */
static void send_routes_edit(TsWindow *self, char *body, const char *what, const char *not_now)
{
    if (ts_window_shows_last_change(self)) {
        send_edit(self, body, what);
    } else {
        free(body);
        ts_window_toast(self, not_now);
    }
}

void ts_window_advertise_exit_node(TsWindow *self, gboolean advertise)
{
    const char *what = advertise ? _("Couldn't offer this device as exit node")
                                 : _("Couldn't stop offering this device as exit node");

    if (self->snapshot == NULL || !allowed(self, TS_POLICY_RUN_EXIT_NODE, what))
        return;
    send_routes_edit(self, ts_prefs_edit_advertise_exit_node(&self->snapshot->prefs, advertise),
                     what,
                     advertise ? _("Didn't offer this device as exit node: the last change isn't "
                                   "shown yet. Try again in a moment.")
                               : _("Didn't stop offering this device as exit node: the last change "
                                   "isn't shown yet. Try again in a moment."));
}

void ts_window_offer_route(TsWindow *self, const char *text, const char *account)
{
    const TsSnapshot *snapshot = self->snapshot;
    char route[TS_PREFIX_TEXT_SIZE];
    ts_route_check verdict;
    gboolean exit_node_locked;
    char *what, *not_now;

    /* Tailscale may have switched accounts, begun logging out, or gone out of reach since the
     * dialog opened, and the route was meant for the account it showed then. */
    if (snapshot == NULL || self->logout_pending || self->switch_pending ||
        !ts_account_is_current(account, snapshot->have_profiles ? &snapshot->profile : NULL)) {
        ts_window_toast(self, _("Didn't offer the route: Tailscale's state changed meanwhile."));
        return;
    }
    if (!allowed(self, TS_POLICY_OFFER_ROUTES, _("Couldn't offer the route")))
        return;
    /* As the policy just read has Run as Exit Node, which may have come to lock it since the
     * dialog last checked. */
    exit_node_locked = !ts_policy_allows(&self->policy->policy, TS_POLICY_RUN_EXIT_NODE);
    verdict = ts_prefs_check_route(&snapshot->prefs, text, exit_node_locked, route);
    if (verdict == TS_ROUTE_OFFERED) {
        what = g_strdup_printf(_("Didn't offer %s: this device offers it already."), route);
        ts_window_toast(self, what);
        g_free(what);
        return;
    }
    if (verdict == TS_ROUTE_EXIT_LOCKED) {
        char *why = ts_policy_refusal(self->policy);

        what = g_strdup_printf(_("Couldn't offer %s, which would make this device an exit node: %s"),
                               route, why);
        ts_window_toast(self, what);
        g_free(what);
        g_free(why);
        /* As allowed does: the page shows Run as Exit Node locked, if it came to be just now. */
        g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, on_refused, g_object_ref(self), g_object_unref);
        return;
    }
    if (verdict != TS_ROUTE_OK) /* the dialog lets no other through */
        return;
    /* Translators: %s is a route, as 10.0.0.0/8. */
    what = g_strdup_printf(_("Couldn't offer %s"), route);
    not_now = g_strdup_printf(_("Didn't offer %s: the last change isn't shown yet. Try again in a "
                                "moment."),
                              route);
    send_routes_edit(self, ts_prefs_edit_add_route(&snapshot->prefs, route), what, not_now);
    g_free(not_now);
    g_free(what);
}

void ts_window_stop_offering_route(TsWindow *self, const char *route)
{
    char *what, *not_now;

    if (self->snapshot == NULL ||
        !allowed(self, TS_POLICY_OFFER_ROUTES, _("Couldn't stop offering the route")))
        return;
    /* Translators: %s is a route, as 10.0.0.0/8. */
    what = g_strdup_printf(_("Couldn't stop offering %s"), route);
    not_now = g_strdup_printf(_("Didn't stop offering %s: the last change isn't shown yet. Try "
                                "again in a moment."),
                              route);
    send_routes_edit(self, ts_prefs_edit_remove_route(&self->snapshot->prefs, route), what, not_now);
    g_free(not_now);
    g_free(what);
}

static void on_offer_route_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    TsWindow *self = data;

    (void)action;
    (void)parameter;
    /* The policy may lock it since the action was last enabled: see allowed. */
    if (!allowed(self, TS_POLICY_OFFER_ROUTES, _("Couldn't offer a route")))
        return;
    /* One at a time: asked again while it's open, it stays as it is. */
    if (self->offer_route == NULL) {
        self->offer_route = ts_offer_route_dialog_new(self);
        g_object_add_weak_pointer(G_OBJECT(self->offer_route), (gpointer *)&self->offer_route);
    }
    ts_window_present_dialog(self, self->offer_route);
}

/* Says why a change to what this device shares didn't happen, what being what didn't: tailscaled's
 * refusal, as one for not being root or its operator, or why the configuration read couldn't be
 * changed. Nothing for one that went, or a share stopped already, as by another app. */
static void report_share_change(TsWindow *self, const TsShareChange *change, const char *what)
{
    const ts_localapi_response *resp = &change->response;
    const char *why;
    char *text;

    switch (change->edit) {
    case TS_SERVE_EDITED:
        if (ts_localapi_succeeded(resp))
            return;
        if (resp->error == TS_LOCALAPI_OK && resp->status == 403) {
            show_operator_dialog(self, _("Permission Needed"),
                                 _("Only root and Tailscale's operator can share ports, and each "
                                   "account on this device names its own operator. To make your "
                                   "user the operator of the account in use, run this command in a "
                                   "terminal:"));
            return;
        }
        if (resp->error != TS_LOCALAPI_OK || resp->status != 412) {
            tell_failure(self, resp, what);
            return;
        }
        /* Translators: why sharing failed, after "Couldn't share port 3000 at HTTPS port 443: ". */
        why = _("another app kept changing what this device shares. Try again.");
        break;
    case TS_SERVE_GONE:
        return;
    case TS_SERVE_CHANGED:
        why = _("another app changed it meanwhile.");
        break;
    case TS_SERVE_TAKEN:
        why = _("something else took the HTTPS port meanwhile.");
        break;
    case TS_SERVE_HELD:
        why = _("a tailscale command that runs in a terminal holds it.");
        break;
    case TS_SERVE_MALFORMED:
        why = _("tailscaled's answer couldn't be read.");
        break;
    case TS_SERVE_INVALID:
        why = _("this device has no MagicDNS name.");
        break;
    case TS_SERVE_NOMEM:
    default:
        why = _("out of memory.");
        break;
    }
    reveal(self);
    text = g_strdup_printf(_("%s: %s"), what, why);
    ts_window_toast(self, text);
    g_free(text);
}

static void on_share_changed(GObject *source, GAsyncResult *result, gpointer data)
{
    char *what = data;
    TsShareChange *change = ts_client_share_finish(result);

    if (change != NULL) { /* NULL: cancelled, as the window is closing */
        report_share_change(TS_WINDOW(source), change, what);
        ts_share_change_free(change);
        change_answered(TS_WINDOW(source));
    }
    g_free(what);
}

void ts_window_share_port(TsWindow *self, guint16 local_port, guint16 port, gboolean funnel,
                          const char *account)
{
    const TsSnapshot *snapshot = self->snapshot;
    char *what;

    /* Tailscale may have switched accounts, begun logging out, or gone out of reach since the
     * dialog opened, and the port was meant for the account it showed then. */
    if (snapshot == NULL || self->logout_pending || self->switch_pending ||
        !ts_account_is_current(account, snapshot->have_profiles ? &snapshot->profile : NULL)) {
        ts_window_toast(self, _("Didn't share the port: Tailscale's state changed meanwhile."));
        return;
    }
    what = g_strdup_printf(_("Couldn't share port %u at HTTPS port %u"), (unsigned)local_port,
                           (unsigned)port);
    if (allowed(self, TS_POLICY_SERVE, what) && (!funnel || allowed(self, TS_POLICY_FUNNEL, what))) {
        change_sent(self);
        ts_client_share_port_async(&self->addr, snapshot->status.self.dns_name, port, local_port,
                                   funnel, self, self->cancellable, on_share_changed, what);
        return;
    }
    g_free(what);
}

void ts_window_stop_share(TsWindow *self, const ts_share *share)
{
    char *link, *what;

    /* The page listed the share as the account it read had it, which a logout or a switch under
     * way, or done but not yet shown, changes: another account's share at the port would go. */
    if (self->snapshot == NULL || self->logout_pending || self->switch_pending) {
        ts_window_toast(self, _("Didn't stop sharing: Tailscale's state changed meanwhile."));
        return;
    }
    link = ts_share_link(share, self->snapshot->status.self.dns_name);
    /* Translators: %s is the share's link, as https://laptop.example.ts.net. */
    what = link != NULL ? g_strdup_printf(_("Couldn't stop sharing %s"), link)
                        : g_strdup(_("Couldn't stop sharing it"));
    free(link);
    if (allowed(self, TS_POLICY_SERVE, what) &&
        (!share->funnel || allowed(self, TS_POLICY_FUNNEL, what))) {
        change_sent(self);
        ts_client_stop_share_async(&self->addr, share, self, self->cancellable, on_share_changed,
                                   what);
        return;
    }
    g_free(what);
}

static void on_share_port_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    TsWindow *self = data;

    (void)action;
    (void)parameter;
    /* The policy may lock it since the action was last enabled: see allowed. */
    if (!allowed(self, TS_POLICY_SERVE, _("Couldn't share a port")))
        return;
    /* One at a time: asked again while it's open, it stays as it is. */
    if (self->share_port == NULL) {
        self->share_port = ts_share_port_dialog_new(self);
        g_object_add_weak_pointer(G_OBJECT(self->share_port), (gpointer *)&self->share_port);
    }
    ts_window_present_dialog(self, self->share_port);
}

static void on_uri_launched(GObject *source, GAsyncResult *result, gpointer data)
{
    TsWindow *self = data;
    GError *error = NULL;

    if (!gtk_uri_launcher_launch_finish(GTK_URI_LAUNCHER(source), result, &error)) {
        if (!g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED)) {
            char *text = g_strdup_printf(_("%s: %s"), (const char *)g_object_get_data(source, "what"),
                                         error->message);
            ts_window_toast(self, text);
            g_free(text);
        }
        g_error_free(error);
    }
    g_object_unref(self);
}

/* Opens a web page in the user's browser; what says what failed if it can't. */
static void open_web_page(TsWindow *self, const char *url, const char *what)
{
    GtkUriLauncher *launcher = gtk_uri_launcher_new(url);

    g_object_set_data_full(G_OBJECT(launcher), "what", g_strdup(what), g_free);
    gtk_uri_launcher_launch(launcher, GTK_WINDOW(self), NULL, on_uri_launched, g_object_ref(self));
    g_object_unref(launcher);
}

static void open_login_page(TsWindow *self, const char *url)
{
    if (!g_str_has_prefix(url, "https://") && !g_str_has_prefix(url, "http://")) {
        ts_window_toast(self, _("tailscaled sent a login link that isn't a web address."));
        return;
    }
    open_web_page(self, url, _("Couldn't open the login page"));
}

/* ---- The folders this device shares through Taildrive ---- */

/* Says why a change to the folders this device shares didn't happen, what being what didn't, as
 * tailscaled says: refused while it isn't connected, or the tailnet's policy doesn't let this
 * device share, which any user may, operator or not. Nothing for a share stopped already, as by
 * another app. */
static void report_drive_change(TsWindow *self, const ts_localapi_response *resp, const char *what,
                                gboolean stopping)
{
    char *text;

    if (ts_localapi_succeeded(resp) ||
        (stopping && resp->error == TS_LOCALAPI_OK && resp->status == 404))
        return;
    if (resp->error != TS_LOCALAPI_OK || resp->status != 403) {
        tell_failure(self, resp, what);
        return;
    }
    reveal(self);
    text = g_strdup_printf(_("%s: %s"), what,
                           ts_file_sharing_problem_text(ts_file_sharing_refusal(self->snapshot)));
    ts_window_toast(self, text);
    g_free(text);
}

static void on_folder_shared(GObject *source, GAsyncResult *result, gpointer data)
{
    TsWindow *self = TS_WINDOW(source);
    char *what = data;
    TsDriveShared *shared = ts_client_drive_share_finish(result);

    if (shared != NULL) { /* NULL: cancelled, as the window is closing */
        if (shared->malformed || shared->nomem) {
            char *text = g_strdup_printf(_("%s: %s"), what,
                                         shared->malformed
                                             ? _("tailscaled's answer couldn't be read, or "
                                                 "memory ran out.")
                                             : _("out of memory."));

            reveal(self);
            ts_window_toast(self, text);
            g_free(text);
        } else {
            report_drive_change(self, &shared->response, what, FALSE);
        }
        ts_drive_shared_free(shared);
        change_answered(self);
    }
    g_free(what);
}

void ts_window_share_folder(TsWindow *self, GFile *folder, const char *account)
{
    const TsSnapshot *snapshot = self->snapshot;
    char *name, *shown, *path, *what;

    if (snapshot == NULL || self->logout_pending || self->switch_pending ||
        !ts_account_is_current(account, snapshot->have_profiles ? &snapshot->profile : NULL)) {
        ts_window_toast(self, _("Didn't share the folder: Tailscale's state changed meanwhile."));
        return;
    }
    name = g_file_get_basename(folder);
    path = g_file_get_path(folder);
    shown = path != NULL ? g_filename_display_basename(path) : g_file_get_parse_name(folder);
    /* Translators: %s is a folder's name. */
    what = g_strdup_printf(_("Couldn't share %s"), shown);
    if (!allowed(self, TS_POLICY_TAILDRIVE, what)) {
        g_free(what);
    } else if (path == NULL || name == NULL) {
        /* Translators: what failed, as "Couldn't share Documents", then why. */
        char *text = g_strdup_printf(_("%s: it isn't a folder on this computer."), what);

        ts_window_toast(self, text);
        g_free(text);
        g_free(what);
    } else {
        GError *error = NULL;
        /* In a Flatpak, the portal lends the folder chosen at a path of its own, which tailscaled,
         * outside the sandbox, can't read: it shares the folder's own. */
        char *host = ts_flatpak_sandboxed() ? ts_flatpak_host_path(path, &error) : g_strdup(path);

        if (host == NULL) {
            toast_error(self, what, error);
            g_free(what);
        } else if (!g_utf8_validate(host, -1, NULL)) {
            /* Translators: what failed, as "Couldn't share Documents", then why. */
            char *text =
                g_strdup_printf(_("%s: its path isn't UTF-8, which tailscaled needs."), what);

            ts_window_toast(self, text);
            g_free(text);
            g_free(what);
        } else {
            change_sent(self);
            ts_client_drive_share_async(&self->addr, host, name, self, self->cancellable,
                                        on_folder_shared, what);
        }
        g_free(host);
    }
    g_free(shown);
    g_free(path);
    g_free(name);
}

/* What Add Folder…'s dialog was opened for: the window, which it keeps, and its account. */
typedef struct {
    TsWindow *window;
    char *account;
} FolderAsk;

static void on_folder_chosen(GObject *source, GAsyncResult *result, gpointer data)
{
    FolderAsk *ask = data;
    GFile *folder = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), result, NULL);

    /* Not once the window has left the application, which cancels its requests. */
    if (folder != NULL && !g_cancellable_is_cancelled(ask->window->cancellable))
        ts_window_share_folder(ask->window, folder, ask->account);
    g_clear_object(&folder);
    g_object_unref(ask->window);
    g_free(ask->account);
    g_free(ask);
}

static void on_share_folder_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    TsWindow *self = data;
    const TsSnapshot *snapshot = self->snapshot;
    GtkFileDialog *dialog;
    FolderAsk *ask;

    (void)action;
    (void)parameter;
    /* The policy may lock it since the action was last enabled: see allowed. */
    if (snapshot == NULL || !allowed(self, TS_POLICY_TAILDRIVE, _("Couldn't share a folder")))
        return;
    dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, _("Share a Folder"));
    gtk_file_dialog_set_accept_label(dialog, _("_Share"));
    gtk_file_dialog_set_modal(dialog, TRUE);
    /* The account it's asked for, as the account may switch meanwhile. */
    ask = g_new0(FolderAsk, 1);
    ask->window = g_object_ref(self);
    if (snapshot->have_profiles)
        ask->account = g_strdup(snapshot->profile.id);
    gtk_file_dialog_select_folder(dialog, GTK_WINDOW(self), NULL, on_folder_chosen, ask);
    g_object_unref(dialog);
}

static void drive_change_sent(GObject *source, GAsyncResult *result, char *what, gboolean stopping)
{
    ts_localapi_response *resp = ts_client_send_finish(result);

    if (resp != NULL) { /* NULL: cancelled, as the window is closing */
        report_drive_change(TS_WINDOW(source), resp, what, stopping);
        ts_client_response_free(resp);
        change_answered(TS_WINDOW(source));
    }
    g_free(what);
}

static void on_share_renamed(GObject *source, GAsyncResult *result, gpointer data)
{
    drive_change_sent(source, result, data, FALSE);
}

static void on_folder_unshared(GObject *source, GAsyncResult *result, gpointer data)
{
    drive_change_sent(source, result, data, TRUE);
}

void ts_window_ask_rename_share(TsWindow *self, const char *name)
{
    if (!allowed(self, TS_POLICY_TAILDRIVE, _("Couldn't rename the share")))
        return;
    ts_window_present_dialog(self, ts_rename_share_dialog_new(self, name));
}

void ts_window_rename_share(TsWindow *self, const char *from, const char *to,
                            const char *account)
{
    const TsSnapshot *snapshot = self->snapshot;
    char *what, *body;

    /* Renamed on another account, another share of that name would be. */
    if (snapshot == NULL || self->logout_pending || self->switch_pending ||
        !ts_account_is_current(account, snapshot->have_profiles ? &snapshot->profile : NULL)) {
        ts_window_toast(self, _("Didn't rename the share: Tailscale's state changed meanwhile."));
        return;
    }
    /* Translators: %s is a shared folder's name. */
    what = g_strdup_printf(_("Couldn't rename %s"), from);
    if (!allowed(self, TS_POLICY_TAILDRIVE, what)) {
        g_free(what);
        return;
    }
    body = ts_drive_rename_body(from, to);
    if (body == NULL) {
        ts_window_toast(self, _("Out of memory."));
        g_free(what);
        return;
    }
    send_change(self, "POST", TS_DRIVE_SHARES_PATH, body, TS_LOCALAPI_TIMEOUT_MS, on_share_renamed,
                what);
    free(body);
}

void ts_window_stop_sharing_folder(TsWindow *self, const char *name)
{
    char *what;

    /* The page listed the share as the account it read had it, which a logout or a switch under
     * way, or done but not yet shown, changes: another account's share of that name would go. */
    if (self->snapshot == NULL || self->logout_pending || self->switch_pending) {
        ts_window_toast(self, _("Didn't stop sharing: Tailscale's state changed meanwhile."));
        return;
    }
    /* Translators: %s is a shared folder's name. */
    what = g_strdup_printf(_("Couldn't stop sharing %s"), name);
    if (!allowed(self, TS_POLICY_TAILDRIVE, what)) {
        g_free(what);
        return;
    }
    /* tailscaled takes the whole body as the share's name. */
    send_change(self, "DELETE", TS_DRIVE_SHARES_PATH, name, TS_LOCALAPI_TIMEOUT_MS,
                on_folder_unshared, what);
}

#define OPEN_FOLDERS_FAILED _("Couldn't open other devices' folders")

static void on_shared_folders_launched(GObject *source, GAsyncResult *result, gpointer data)
{
    TsWindow *self = data;
    GError *error = NULL;

    (void)source;
    if (!g_app_info_launch_default_for_uri_finish(result, &error)) {
        if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            char *text = g_strdup_printf(_("%s: %s"), OPEN_FOLDERS_FAILED, error->message);

            reveal(self);
            ts_window_toast(self, text);
            g_free(text);
        }
        g_error_free(error);
    }
    g_object_unref(self);
}

static void on_shared_folders_mounted(GObject *source, GAsyncResult *result, gpointer data)
{
    TsWindow *self = data;
    GFile *folder = G_FILE(source);
    GError *error = NULL;

    if (g_file_mount_enclosing_volume_finish(folder, result, &error) ||
        g_error_matches(error, G_IO_ERROR, G_IO_ERROR_ALREADY_MOUNTED)) {
        GdkAppLaunchContext *context =
            gdk_display_get_app_launch_context(gtk_widget_get_display(GTK_WIDGET(self)));
        char *uri = g_file_get_uri(folder);

        /* Through GIO, which opens the mounted folder with the app for folders, the file manager:
         * GTK 4.14's URI launcher hands it to the desktop's portal, which looks for an app for
         * dav: addresses, as no file manager is. */
        g_app_info_launch_default_for_uri_async(uri, G_APP_LAUNCH_CONTEXT(context),
                                                self->cancellable, on_shared_folders_launched,
                                                g_object_ref(self));
        g_object_unref(context);
        g_free(uri);
    } else if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
               !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED)) {
        /* Without GVfs's WebDAV backend, GIO can't mount the address at all. */
        char *text = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED)
                         /* Translators: %s is why GIO couldn't open them. */
                         ? g_strdup_printf(_("Couldn't open other devices' folders, which needs "
                                             "GVfs's WebDAV support: %s"),
                                           error->message)
                         : g_strdup_printf(_("%s: %s"), OPEN_FOLDERS_FAILED, error->message);

        reveal(self);
        ts_window_toast(self, text);
        g_free(text);
    }
    g_clear_error(&error);
    g_object_unref(self);
}

/* Open in Files' request to the file manager, in a Flatpak: the window, and the launch context
 * and activation token the file manager was given, to end its startup notification if it fails. */
typedef struct {
    TsWindow *window;
    GAppLaunchContext *context;
    char *token;
} FoldersShow;

static void on_shared_folders_shown(GObject *source, GAsyncResult *result, gpointer data)
{
    FoldersShow *show = data;
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);

    if (reply != NULL) {
        g_variant_unref(reply);
    } else {
        if (show->token != NULL)
            g_app_launch_context_launch_failed(show->context, show->token);
        if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            g_dbus_error_strip_remote_error(error);
            reveal(show->window);
            toast_error(show->window, OPEN_FOLDERS_FAILED, g_steal_pointer(&error));
        }
    }
    g_clear_error(&error);
    g_object_unref(show->window);
    g_object_unref(show->context);
    g_free(show->token);
    g_free(show);
}

/* In a Flatpak, where no portal opens a dav: address, as no app claims them: the file manager
 * opens it, mounting it through GVfs itself, raised with an activation token from the window's
 * display, which GDK names for a stand-in for it, through bus, the application's session bus. */
static void show_shared_folders(TsWindow *self, GDBusConnection *bus, const char *uri)
{
    const char *uris[] = {uri, NULL};
    FoldersShow *show = g_new0(FoldersShow, 1);
    GAppInfo *info = g_app_info_create_from_commandline(
        "files", _("Files"), G_APP_INFO_CREATE_SUPPORTS_STARTUP_NOTIFICATION, NULL);

    show->window = g_object_ref(self);
    show->context = G_APP_LAUNCH_CONTEXT(
        gdk_display_get_app_launch_context(gtk_widget_get_display(GTK_WIDGET(self))));
    if (info != NULL)
        show->token = g_app_launch_context_get_startup_notify_id(show->context, info, NULL);
    g_clear_object(&info);
    g_dbus_connection_call(bus, "org.freedesktop.FileManager1", "/org/freedesktop/FileManager1",
                           "org.freedesktop.FileManager1", "ShowFolders",
                           g_variant_new("(^ass)", uris, show->token != NULL ? show->token : ""),
                           NULL, G_DBUS_CALL_FLAGS_NONE, -1, self->cancellable,
                           on_shared_folders_shown, show);
}

/* Mounts Taildrive's address through GVfs, at the tailnet's folder, and opens it in the file
 * manager, which lists a folder for each device that shares with this one; in a Flatpak, the file
 * manager does both. */
static void on_open_shared_folders_action(GSimpleAction *action, GVariant *parameter,
                                          gpointer data)
{
    TsWindow *self = data;
    const char *problem;
    char *uri, *text;
    GtkApplication *app;
    GDBusConnection *bus;
    GFile *folder;
    GMountOperation *operation;

    (void)action;
    (void)parameter;
    if (self->snapshot == NULL)
        return;
    problem = ts_drive_access_problem(self->snapshot);
    if (problem != NULL) {
        text = g_strdup_printf(_("%s: %s"), OPEN_FOLDERS_FAILED, problem);
        ts_window_toast(self, text);
        g_free(text);
        return;
    }
    uri = ts_drive_folder_uri(self->snapshot->status.tailnet);
    if (uri == NULL) {
        ts_window_toast(self, _("Out of memory."));
        return;
    }
    app = gtk_window_get_application(GTK_WINDOW(self));
    bus = app != NULL ? g_application_get_dbus_connection(G_APPLICATION(app)) : NULL;
    if (ts_flatpak_sandboxed() && bus != NULL) {
        show_shared_folders(self, bus, uri);
        free(uri);
        return;
    }
    folder = g_file_new_for_uri(uri);
    operation = gtk_mount_operation_new(GTK_WINDOW(self));
    g_file_mount_enclosing_volume(folder, G_MOUNT_MOUNT_NONE, operation, self->cancellable,
                                  on_shared_folders_mounted, g_object_ref(self));
    g_object_unref(operation);
    g_object_unref(folder);
    free(uri);
}

static void set_action_enabled(TsWindow *self, const char *name, gboolean enabled)
{
    GAction *action = g_action_map_lookup_action(G_ACTION_MAP(self), name);

    g_simple_action_set_enabled(G_SIMPLE_ACTION(action), enabled);
}

/* login shows the login controls. They are never hidden and shown again in
 * one go, as that would take keyboard focus away from them on every poll. */
static void show_message(TsWindow *self, const char *icon, const char *title,
                         const char *description, gboolean busy, gboolean login)
{
    char *markup = g_markup_escape_text(description, -1);

    drop_ping(self); /* the device's page is gone */
    adw_status_page_set_icon_name(self->message, icon);
    adw_status_page_set_title(self->message, title);
    adw_status_page_set_description(self->message, markup);
    gtk_widget_set_visible(self->spinner, busy);
    gtk_widget_set_visible(self->login_box, login);
    gtk_stack_set_visible_child_name(self->stack, "message");
    set_action_enabled(self, "search", FALSE);
    set_action_enabled(self, "pin", FALSE);
    g_free(markup);
}

/* What the window says as it doesn't change the control server. */
#define SERVER_NOT_CHANGED \
    _("Didn't change the control server: Tailscale's state changed meanwhile.")
#define SERVER_CHANGE_FAILED _("Couldn't change the control server")

/* Whether this device is logged out (ts_logged_out), and the window awaits no login link, logout
 * or switch: as the control server may be changed, the policies aside. */
static gboolean logged_out_idle(TsWindow *self)
{
    return self->snapshot != NULL &&
           ts_logged_out(self->snapshot->status.backend_state, &self->snapshot->prefs) &&
           !self->login_pending && !self->logout_pending && !self->switch_pending;
}

/* Whether the snapshot shows this device holding a login (ts_logged_in), as one waiting for a
 * login does when its key expired: its account keeps its server. */
static gboolean holds_login(const TsSnapshot *snapshot)
{
    return snapshot != NULL && ts_logged_in(snapshot->status.backend_state, &snapshot->prefs);
}

/*
 * Whether the login page's Change… may change the control server now: while this device is
 * logged out, as tailscale up won't change a running device's server without logging it in again,
 * waiting for no login link, logout or switch, and as the policies let it.
 */
static gboolean can_change_control_server(TsWindow *self)
{
    return logged_out_idle(self) && self->item_states[TS_POLICY_CONTROL_SERVER] == TS_ITEM_SHOWN;
}

/* The login page's control server: which Log In uses, and Change… as the policies have it. */
static void show_control_server(TsWindow *self)
{
    const ts_prefs *prefs = self->snapshot != NULL ? &self->snapshot->prefs : NULL;
    ts_item_state state = self->item_states[TS_POLICY_CONTROL_SERVER];
    /* Why either policy locks it, if one does; else why a login held keeps its server. */
    const char *why = self->item_reasons[TS_POLICY_CONTROL_SERVER];
    char *uses;

    if (prefs == NULL || ts_prefs_tailscale_control(prefs))
        uses = g_strdup(_("Log In uses Tailscale's control server."));
    else
        uses = g_strdup_printf(_("Log In uses the control server at %s."), prefs->control_url);
    gtk_label_set_text(GTK_LABEL(self->control_server), uses);
    gtk_widget_set_visible(self->control_server_change, state != TS_ITEM_HIDDEN);
    if (why == NULL && state == TS_ITEM_SHOWN && holds_login(self->snapshot))
        why = TS_CONTROL_SERVER_HELD;
    gtk_label_set_text(GTK_LABEL(self->control_server_why), why != NULL ? why : "");
    gtk_widget_set_visible(self->control_server_why, why != NULL);
    set_action_enabled(self, "control-server", can_change_control_server(self));
    g_free(uses);
}

static void show_login(TsWindow *self)
{
    const char *url = self->snapshot != NULL ? self->snapshot->status.auth_url : "";
    const char *description;

    if (self->login_pending && url[0] != '\0')
        description = _("Checking with tailscaled that this login link is still valid…");
    else if (self->login_pending)
        description = _("Waiting for tailscaled to provide a login link…");
    else if (url[0] != '\0')
        description = _("Finish logging in in your web browser. If none opened, open this address in one:");
    else if (holds_login(self->snapshot))
        description = _("This device needs to log in to its tailnet again.");
    else
        description = _("This device isn't logged in to a tailnet.");
    show_message(self, "avatar-default-symbolic", _("Log In to Tailscale"), description, FALSE, TRUE);
    gtk_widget_set_sensitive(self->login_button, !self->login_pending);
    gtk_button_set_label(GTK_BUTTON(self->login_button),
                         url[0] != '\0' ? _("_Open the Login Page") : _("_Log In…"));
    gtk_label_set_text(GTK_LABEL(self->auth_url), url);
    gtk_widget_set_visible(self->auth_url, url[0] != '\0');
    show_control_server(self);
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
        report_failure(self, resp, _("Couldn't start logging in"));
    }
    ts_client_response_free(resp);
    ts_window_refresh(self);
}

static void on_login_clicked(GtkButton *button, gpointer data)
{
    TsWindow *self = data;

    (void)button;
    g_free(self->login_url);
    self->login_url = g_strdup(self->snapshot != NULL ? self->snapshot->status.auth_url : "");
    self->login_pending = TRUE;
    self->login_started = g_get_monotonic_time();
    ts_client_send_async(&self->addr, "POST", "/localapi/v0/login-interactive", NULL,
                         TS_LOCALAPI_TIMEOUT_MS, self, self->cancellable, on_login_sent, NULL);
    show_login(self);
}

/*
 * The new control server is set: tailscaled's login still goes to the server it started with, so
 * it's started again, on the new one, if tailscaled still holds no login, as the prefs it answers
 * with show. One it got meanwhile keeps its server: previous, which data is, the server the prefs
 * named as the change began, goes back.
 */
static void on_control_url_set(GObject *source, GAsyncResult *result, gpointer data)
{
    ts_localapi_response *resp = ts_client_send_finish(result);
    char *previous = data;
    TsWindow *self;
    ts_prefs after;
    gboolean parsed;

    if (resp == NULL) { /* cancelled, as the window is closing */
        g_free(previous);
        return;
    }
    self = TS_WINDOW(source);
    if (!ts_localapi_succeeded(resp)) {
        report_failure(self, resp, SERVER_CHANGE_FAILED);
    } else {
        parsed = ts_prefs_parse(resp->body, resp->body_len, &after);
        /* Sent before this change counts as answered, so no fetch shows the server half changed. */
        if (parsed && !ts_prefs_hold_login(&after)) {
            send_change(self, "POST", "/localapi/v0/start", "{}", TS_LOCALAPI_TIMEOUT_MS,
                        on_change_sent, g_strdup(_("Couldn't start logging in to the new control server")));
        } else {
            ts_window_toast(self, SERVER_NOT_CHANGED);
            send_edit(self, ts_prefs_edit_control_url(previous),
                      _("Couldn't put the control server back"));
        }
        if (parsed)
            ts_prefs_clear(&after);
    }
    ts_client_response_free(resp);
    change_answered(self);
    g_free(previous);
}

/*
 * The prefs tailscaled has as the change begins, read again, as an account switched to since the
 * window last read them, by another client, may hold a login: the server is set only while they
 * hold none, and the one they name is the one put back if a login comes meanwhile. url, which data
 * is, is the new server's address, malloc'd.
 */
static void on_control_server_read(GObject *source, GAsyncResult *result, gpointer data)
{
    ts_localapi_response *resp = ts_client_send_finish(result);
    char *url = data;
    TsWindow *self;
    ts_prefs before;

    if (resp == NULL) { /* cancelled, as the window is closing */
        free(url);
        return;
    }
    self = TS_WINDOW(source);
    if (!ts_localapi_succeeded(resp)) {
        report_failure(self, resp, SERVER_CHANGE_FAILED);
    } else if (!ts_prefs_parse(resp->body, resp->body_len, &before)) {
        ts_window_toast(self, _("Couldn't change the control server: Tailscale's answer couldn't "
                                "be read, or memory ran out."));
    } else {
        if (ts_prefs_hold_login(&before))
            ts_window_toast(self, SERVER_NOT_CHANGED);
        else /* sent before the read counts as answered, so no fetch shows the change half made */
            send_edit_to(self, ts_prefs_edit_control_url(url), on_control_url_set,
                         g_strdup(before.control_url));
        ts_prefs_clear(&before);
    }
    ts_client_response_free(resp);
    change_answered(self);
    free(url);
}

void ts_window_change_control_server(TsWindow *self, const char *text)
{
    char *url;

    /* tailscaled may have logged in, or begun to, since the dialog opened. */
    if (!logged_out_idle(self)) {
        ts_window_toast(self, SERVER_NOT_CHANGED);
        return;
    }
    if (!allowed(self, TS_POLICY_CONTROL_SERVER, SERVER_CHANGE_FAILED))
        return;
    ts_prefs_check_control_url(text, &url);
    if (url == NULL) /* not a server's address, which the dialog lets none of through */
        return;
    /* Counted as a change, so no fetch is shown until the change it begins is answered. */
    send_change(self, "GET", "/localapi/v0/prefs", NULL, TS_LOCALAPI_TIMEOUT_MS,
                on_control_server_read, url);
}

/*
 * After a fetch: opens the login page once tailscaled has a URL for it, either
 * a new one or, after LOGIN_REUSE_SECONDS, the one it had and still trusts.
 */
static void check_login(TsWindow *self)
{
    const ts_status *status = &self->snapshot->status;
    gint64 elapsed = g_get_monotonic_time() - self->login_started;

    if (!self->login_pending)
        return;
    if (status->backend_state != TS_BACKEND_NEEDS_LOGIN) {
        self->login_pending = FALSE;
    } else if (status->auth_url[0] != '\0' &&
               (strcmp(status->auth_url, self->login_url) != 0 ||
                elapsed >= LOGIN_REUSE_SECONDS * G_USEC_PER_SEC)) {
        self->login_pending = FALSE;
        open_login_page(self, status->auth_url);
    } else if (elapsed >= LOGIN_WAIT_SECONDS * G_USEC_PER_SEC) {
        self->login_pending = FALSE;
        ts_window_toast(self, _("tailscaled didn't provide a login link. Try again."));
    }
}

static void set_switch(GtkWidget *sw, gboolean active, gboolean sensitive)
{
    /* gtk_switch_set_active cancels a toggle the user has just begun, even to
     * the same value, so a switch that already shows the value is left alone. */
    if (!gtk_switch_get_active(GTK_SWITCH(sw)) != !active)
        gtk_switch_set_active(GTK_SWITCH(sw), active);
    gtk_widget_set_sensitive(sw, sensitive);
}

static void set_switches(TsWindow *self, gboolean active, gboolean sensitive)
{
    GAction *connected = g_action_map_lookup_action(G_ACTION_MAP(self), "connected");

    self->updating = TRUE;
    set_switch(self->message_switch, active, sensitive);
    set_switch(self->peers_switch, active, sensitive);
    /* The tray's menu connects as the switches do. */
    g_simple_action_set_state(G_SIMPLE_ACTION(connected), g_variant_new_boolean(active));
    g_simple_action_set_enabled(G_SIMPLE_ACTION(connected), sensitive);
    self->updating = FALSE;
}

/* Connects or disconnects, as the switches and the tray's menu show it already. */
static void set_connected(TsWindow *self, gboolean active)
{
    set_switches(self, active, TRUE);
    ts_actions_run(self->actions, active ? TS_ACTION_CONNECT : TS_ACTION_DISCONNECT, NULL, NULL,
                   NULL);
}

static void on_switch_toggled(GObject *sw, GParamSpec *pspec, gpointer data)
{
    TsWindow *self = data;

    (void)pspec;
    if (!self->updating)
        set_connected(self, gtk_switch_get_active(GTK_SWITCH(sw)));
}

/* The device with this stable ID: a peer, or one of Mullvad's exit nodes the status lists apart,
 * as the sidebar lists the one tailscaled recommends; NULL for "", this device. */
static const ts_peer *find_node(const ts_status *status, const char *id)
{
    const ts_peer *peer = ts_status_find_peer(status, id);

    for (size_t i = 0; peer == NULL && id[0] != '\0' && i < status->n_mullvad; i++) {
        if (strcmp(status->mullvad[i].id, id) == 0)
            peer = &status->mullvad[i];
    }
    return peer;
}

/* What a sidebar row shows, kept on the row so it can be updated in place. */
typedef struct {
    char *id; /* "" for this device; NULL for the rows of Mullvad, Automatic and services */
    char *service; /* a service's row: the service's name; else NULL */
    ts_section section;
    /* Its place in the sidebar's order, by person (see update_sidebar), and in a search's (see
     * ts_sidebar_search_order): odd, a group's heading taking the even place before its first row. */
    size_t position;
    ts_section search_section; /* TS_SECTION_PINNED for a pinned row while searching, else section */
    size_t search_position;
    GtkWidget *icon;
    GtkWidget *names; /* the label, and the note under it */
    GtkWidget *label;
    GtkWidget *note;  /* says that tailscaled recommends the exit node; NULL till it first does */
    GtkWidget *use;   /* uses it as the exit node; NULL with the note */
    GtkWidget *pin;   /* marks a pinned row */
    GtkWidget *check; /* marks the exit node in use, or the Automatic choice */
    char *search_text; /* what a search finds it by: see ts_search_text, ts_search_service_text */
    /* A device's row in a group of the devices, or a group's heading: the group's key (see
     * group_key); else NULL. */
    char *group;
    /* A group's heading, which collapses the group and expands it again: what the settings keep it
     * collapsed by (see collapse_key), whether it is, how many of its rows the filter would show
     * but for that, and the arrow that shows which and the count of its devices online. */
    gboolean heading;
    char *collapse;
    gboolean collapsed;
    guint shown;
    gboolean showing; /* the filter shows it: some of the rows counted in shown */
    int said; /* what screen readers were told: expanded (1), collapsed (0), neither (-1) */
    GtkWidget *arrow;
    GtkWidget *count;
} SidebarRow;

static void sidebar_row_free(gpointer data)
{
    SidebarRow *row = data;

    g_free(row->id);
    g_free(row->service);
    g_free(row->search_text);
    g_free(row->group);
    g_free(row->collapse);
    g_free(row);
}

static SidebarRow *sidebar_row_data(GtkListBoxRow *row)
{
    return g_object_get_data(G_OBJECT(row), "sidebar-row");
}

/* The recommended exit node's Use button: uses it, without leaving the page shown. */
static void on_use_clicked(GtkButton *button, gpointer data)
{
    GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(button));
    const char *id = sidebar_row_data(data)->id;

    if (TS_IS_WINDOW(root) && id != NULL && id[0] != '\0')
        ts_window_use_exit_node(TS_WINDOW(root), id);
}

static GtkListBoxRow *sidebar_row_new(const char *id)
{
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    SidebarRow *data = g_new0(SidebarRow, 1);

    data->id = g_strdup(id);
    data->icon = gtk_image_new();
    data->names = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    data->label = gtk_label_new(NULL);
    data->pin = gtk_image_new_from_icon_name("view-pin-symbolic");
    data->check = gtk_image_new_from_icon_name("object-select-symbolic");
    gtk_label_set_xalign(GTK_LABEL(data->label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(data->label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(data->names, TRUE);
    gtk_widget_set_valign(data->names, GTK_ALIGN_CENTER);
    gtk_accessible_update_property(GTK_ACCESSIBLE(data->pin), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Pinned"),
                                   -1);
    gtk_widget_set_visible(data->pin, FALSE);
    gtk_box_append(GTK_BOX(data->names), data->label);
    gtk_box_append(GTK_BOX(box), data->icon);
    gtk_box_append(GTK_BOX(box), data->names);
    gtk_box_append(GTK_BOX(box), data->pin);
    gtk_box_append(GTK_BOX(box), data->check);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    g_object_set_data_full(G_OBJECT(row), "sidebar-row", data, sidebar_row_free);
    return GTK_LIST_BOX_ROW(row);
}

/* Says, in the button's own name, which device the row's Use button uses. */
static void name_use_button(SidebarRow *data, const char *name)
{
    char *label = g_strdup_printf(_("Use %s as the exit node"), name);

    gtk_accessible_update_property(GTK_ACCESSIBLE(data->use), GTK_ACCESSIBLE_PROPERTY_LABEL, label,
                                   -1);
    g_free(label);
}

/*
 * Marks the row as the exit node tailscaled recommends, under its name, with a
 * Use button, but while it's in use, or the policies hide choosing the exit
 * node (exit_nodes); while they lock it, the button can't be pressed, and its
 * tooltip says why. The note and the button are made the first time, as few
 * rows ever need them.
 */
static void show_recommended(GtkListBoxRow *row, const ts_peer *peer, gboolean recommended,
                             ts_item_state exit_nodes, const char *why)
{
    SidebarRow *data = sidebar_row_data(row);
    const char *tooltip = why != NULL ? why : _("Use this exit node");

    if (data->note == NULL) {
        if (!recommended)
            return;
        data->note = gtk_label_new(_("Recommended"));
        gtk_label_set_xalign(GTK_LABEL(data->note), 0.0f);
        gtk_widget_add_css_class(data->note, "caption");
        gtk_widget_add_css_class(data->note, "dim-label");
        gtk_box_append(GTK_BOX(data->names), data->note);
        /* Translators: a button that uses this exit node. */
        data->use = gtk_button_new_with_label(_("Use"));
        gtk_widget_set_valign(data->use, GTK_ALIGN_CENTER);
        g_signal_connect(data->use, "clicked", G_CALLBACK(on_use_clicked), row);
        gtk_box_insert_child_after(GTK_BOX(gtk_widget_get_parent(data->names)), data->use,
                                   data->names);
        name_use_button(data, peer->name);
    }
    gtk_widget_set_visible(data->note, recommended);
    gtk_widget_set_visible(data->use,
                           recommended && !peer->exit_node && exit_nodes != TS_ITEM_HIDDEN);
    gtk_widget_set_sensitive(data->use, exit_nodes == TS_ITEM_SHOWN);
    if (g_strcmp0(gtk_widget_get_tooltip_text(data->use), tooltip) != 0)
        gtk_widget_set_tooltip_text(data->use, tooltip);
}

/* The row that leads to the Automatic choice; its check shows while it's on. */
static GtkListBoxRow *automatic_row_new(void)
{
    GtkListBoxRow *row = sidebar_row_new(NULL);
    SidebarRow *data = sidebar_row_data(row);

    gtk_image_set_from_icon_name(GTK_IMAGE(data->icon), "emblem-synchronizing-symbolic");
    gtk_label_set_text(GTK_LABEL(data->label), _("Automatic"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(row), _("Tailscale chooses the exit node it recommends"));
    data->search_text = ts_search_fold(_("Automatic"));
    return row;
}

/* The row that leads to Mullvad's exit nodes. */
static GtkListBoxRow *mullvad_row_new(void)
{
    GtkListBoxRow *row = sidebar_row_new(NULL);
    SidebarRow *data = sidebar_row_data(row);

    gtk_image_set_from_icon_name(GTK_IMAGE(data->icon), "mark-location-symbolic");
    gtk_label_set_text(GTK_LABEL(data->label), _("Mullvad"));
    gtk_widget_set_visible(data->check, FALSE);
    gtk_widget_set_tooltip_text(GTK_WIDGET(row), _("Mullvad's exit nodes, by country and city"));
    data->search_text = ts_search_fold(_("Mullvad"));
    return row;
}

/* The row that leads to the Web Sharing page, under this device's. */
static GtkListBoxRow *sharing_row_new(void)
{
    GtkListBoxRow *row = sidebar_row_new(NULL);
    SidebarRow *data = sidebar_row_data(row);

    gtk_image_set_from_icon_name(GTK_IMAGE(data->icon), "emblem-shared-symbolic");
    gtk_label_set_text(GTK_LABEL(data->label), _("Web Sharing"));
    gtk_widget_set_visible(data->check, FALSE);
    gtk_widget_set_tooltip_text(GTK_WIDGET(row),
                                _("The web servers this device shares with the tailnet or the "
                                  "internet"));
    data->search_text = ts_search_fold(_("Web Sharing"));
    return row;
}

/* The row that leads to the File Sharing page, under the Web Sharing page's. */
static GtkListBoxRow *file_sharing_row_new(void)
{
    GtkListBoxRow *row = sidebar_row_new(NULL);
    SidebarRow *data = sidebar_row_data(row);

    gtk_image_set_from_icon_name(GTK_IMAGE(data->icon), "folder-remote-symbolic");
    gtk_label_set_text(GTK_LABEL(data->label), _("File Sharing"));
    gtk_widget_set_visible(data->check, FALSE);
    gtk_widget_set_tooltip_text(GTK_WIDGET(row),
                                _("The folders this device shares with the tailnet, and other "
                                  "devices' folders"));
    data->search_text = ts_search_fold(_("File Sharing"));
    return row;
}

/* A service's row. */
static GtkListBoxRow *service_row_new(const char *name)
{
    GtkListBoxRow *row = sidebar_row_new(NULL);
    SidebarRow *data = sidebar_row_data(row);

    data->service = g_strdup(name);
    gtk_image_set_from_icon_name(GTK_IMAGE(data->icon), TS_SEARCH_SERVICE_ICON);
    gtk_widget_set_visible(data->check, FALSE);
    return row;
}

/* A group's key, which tells it from the others in the window: a person's name, login name and user
 * ID, or the tagged devices', or the unknown group's. Newly allocated. */
static char *group_key(const ts_status *status, const ts_group *group)
{
    const ts_peer *peer = &status->peers[group->peer];

    if (group->kind == TS_GROUP_TAGGED)
        return g_strdup("tagged");
    if (group->kind == TS_GROUP_UNKNOWN)
        return g_strdup("unknown");
    return g_strdup_printf("person %" G_GINT64_FORMAT "\n%s\n%s", peer->user_id, peer->owner,
                           ts_person_name(peer));
}

/* What the settings keep a group collapsed by: a person's user ID, "tagged" or "unknown" (see
 * ts_settings_get_collapsed). Newly allocated. */
static char *collapse_key(const ts_status *status, const ts_group *group)
{
    if (group->kind == TS_GROUP_TAGGED)
        return g_strdup("tagged");
    if (group->kind == TS_GROUP_UNKNOWN)
        return g_strdup("unknown");
    return g_strdup_printf("%" G_GINT64_FORMAT, status->peers[group->peer].user_id);
}

/* A group's heading: its name, over the login name that tells a person apart from another going by
 * the same name, if any, how many of its devices are online, and an arrow, which shows whether
 * it's collapsed. Activating it collapses the group, or expands it. Its tooltip gives its whole
 * title, and the group-heading style class marks it. */
static GtkListBoxRow *group_row_new(const char *key)
{
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    SidebarRow *data = g_new0(SidebarRow, 1);

    data->group = g_strdup(key);
    data->heading = TRUE;
    data->said = -1;
    data->names = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    data->label = gtk_label_new(NULL);
    data->note = gtk_label_new(NULL);
    data->count = gtk_label_new(NULL);
    data->arrow = gtk_image_new_from_icon_name("pan-down-symbolic");
    gtk_label_set_xalign(GTK_LABEL(data->label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(data->label), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(data->note), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(data->note), PANGO_ELLIPSIZE_END);
    gtk_widget_set_visible(data->note, FALSE);
    gtk_widget_set_hexpand(data->names, TRUE);
    gtk_widget_set_valign(data->names, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(data->label, "heading");
    gtk_widget_add_css_class(data->label, "dim-label");
    gtk_widget_add_css_class(data->note, "caption");
    gtk_widget_add_css_class(data->note, "dim-label");
    gtk_widget_add_css_class(data->count, "caption");
    gtk_widget_add_css_class(data->count, "dim-label");
    gtk_widget_add_css_class(data->arrow, "dim-label");
    gtk_box_append(GTK_BOX(data->names), data->label);
    gtk_box_append(GTK_BOX(data->names), data->note);
    gtk_box_append(GTK_BOX(box), data->names);
    gtk_box_append(GTK_BOX(box), data->count);
    gtk_box_append(GTK_BOX(box), data->arrow);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
    gtk_widget_add_css_class(row, "group-heading");
    gtk_widget_set_margin_top(row, 6);
    g_object_set_data_full(G_OBJECT(row), "sidebar-row", data, sidebar_row_free);
    return GTK_LIST_BOX_ROW(row);
}

/* Shows a group's heading as collapsed or not, its arrow too; sync_heading says so to screen
 * readers. */
static void show_collapsed(GtkListBoxRow *row, gboolean collapsed)
{
    SidebarRow *data = sidebar_row_data(row);

    data->collapsed = collapsed;
    gtk_image_set_from_icon_name(GTK_IMAGE(data->arrow),
                                 collapsed ? "pan-end-symbolic" : "pan-down-symbolic");
}

/* Fills a group's heading, as ts_sidebar_groups wrote the group for status: its name, its login
 * name if any, and how many of its total devices are online. Screen readers hear its whole title,
 * as its tooltip gives it, as its name, and the count as its description, which GTK would
 * otherwise take from the tooltip, saying the title twice. */
static void group_row_fill(GtkListBoxRow *row, const ts_status *status, const ts_group *group,
                           guint online, guint total)
{
    SidebarRow *data = sidebar_row_data(row);
    char *shown = ts_search_group_name(status, group), *title = ts_search_group_title(status, group);
    const char *login = ts_search_group_login(status, group);
    /* Translators: how many of a person's devices are online, as "2 of 5 online". */
    char *count = g_strdup_printf(ngettext("%u of %u online", "%u of %u online", total), online,
                                  total);

    if (strcmp(gtk_label_get_text(GTK_LABEL(data->label)), shown) != 0)
        gtk_label_set_text(GTK_LABEL(data->label), shown);
    if (strcmp(gtk_label_get_text(GTK_LABEL(data->note)), login != NULL ? login : "") != 0)
        gtk_label_set_text(GTK_LABEL(data->note), login != NULL ? login : "");
    gtk_widget_set_visible(data->note, login != NULL);
    if (strcmp(gtk_label_get_text(GTK_LABEL(data->count)), count) != 0) {
        gtk_label_set_text(GTK_LABEL(data->count), count);
        gtk_accessible_update_property(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                       count, -1);
    }
    if (g_strcmp0(gtk_widget_get_tooltip_text(GTK_WIDGET(row)), title) != 0) {
        gtk_widget_set_tooltip_text(GTK_WIDGET(row), title);
        gtk_accessible_update_property(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_LABEL, title,
                                       -1);
    }
    g_free(count);
    g_free(title);
    g_free(shown);
}

/* Marks a row pinned or not, and says so in its tooltip, which otherwise says what it is. */
static void set_pinned(GtkListBoxRow *row, gboolean pinned, const char *tooltip)
{
    SidebarRow *data = sidebar_row_data(row);
    /* Translators: a row's tooltip, as "Online, pinned". */
    char *text = pinned ? g_strdup_printf(_("%s, pinned"), tooltip) : g_strdup(tooltip);

    gtk_widget_set_visible(data->pin, pinned);
    if (g_strcmp0(gtk_widget_get_tooltip_text(GTK_WIDGET(row)), text) != 0)
        gtk_widget_set_tooltip_text(GTK_WIDGET(row), text);
    g_free(text);
}

/* Returns whether what a search finds the service by changed. */
static gboolean service_row_fill(GtkListBoxRow *row, const ts_service *service,
                                 const char *magic_dns_suffix, gboolean pinned)
{
    SidebarRow *data = sidebar_row_data(row);
    char *dns_name = ts_service_dns_name(service, magic_dns_suffix);
    char *search_text = ts_search_service_text(service, dns_name);
    gboolean search_changed = g_strcmp0(data->search_text, search_text) != 0;

    if (strcmp(gtk_label_get_text(GTK_LABEL(data->label)), service->label) != 0)
        gtk_label_set_text(GTK_LABEL(data->label), service->label);
    set_pinned(row, pinned, _("A Tailscale Service"));
    g_free(data->search_text);
    data->search_text = search_text;
    free(dns_name);
    return search_changed;
}

/* Returns whether what a search finds the device by changed. recommended: tailscaled recommends
 * it as the exit node, as its tooltip says (see show_recommended for its note and Use button). */
static gboolean sidebar_row_fill(GtkListBoxRow *row, const ts_peer *peer, gboolean is_self,
                                 gboolean pinned, gboolean recommended)
{
    SidebarRow *data = sidebar_row_data(row);
    const char *icon = ts_search_device_icon(peer, is_self), *tooltip;
    char *search_text = ts_search_text(peer);
    gboolean search_changed = g_strcmp0(data->search_text, search_text) != 0;

    if (is_self)
        tooltip = _("This device");
    else if (peer->exit_node)
        tooltip = recommended ? _("The exit node in use, which Tailscale recommends")
                              : _("The exit node in use");
    else if (peer->exit_node_option)
        tooltip = recommended    ? _("The exit node Tailscale recommends")
                  : peer->online ? _("Offers an exit node")
                                 : _("Offers an exit node, offline");
    else
        tooltip = peer->online ? _("Online") : _("Offline");
    if (g_strcmp0(gtk_image_get_icon_name(GTK_IMAGE(data->icon)), icon) != 0)
        gtk_image_set_from_icon_name(GTK_IMAGE(data->icon), icon);
    if (strcmp(gtk_label_get_text(GTK_LABEL(data->label)), peer->name) != 0) {
        gtk_label_set_text(GTK_LABEL(data->label), peer->name);
        if (data->use != NULL)
            name_use_button(data, peer->name);
    }
    gtk_widget_set_visible(data->check, !is_self && peer->exit_node);
    /* Online or not, read at a glance among a group's devices. */
    if (!is_self && ts_sidebar_section(peer) == TS_SECTION_OFFLINE)
        gtk_widget_add_css_class(data->label, "dim-label");
    else
        gtk_widget_remove_css_class(data->label, "dim-label");
    set_pinned(row, pinned, tooltip);
    g_free(data->search_text);
    data->search_text = search_text;
    return search_changed;
}

/* Whether a row's group is collapsed, which leaves its devices out but while searching. */
static gboolean in_collapsed_group(const TsWindow *self, const SidebarRow *r)
{
    GtkListBoxRow *heading = r->group != NULL ? g_hash_table_lookup(self->group_rows, r->group)
                                              : NULL;

    return heading != NULL && sidebar_row_data(heading)->collapsed;
}

/* Whether the filter shows a row, but for its group being collapsed. */
static gboolean row_matches(const TsWindow *self, const SidebarRow *r)
{
    if (!self->show_offline && r->section == TS_SECTION_OFFLINE)
        return FALSE;
    return ts_search_matches(r->search_text, self->query);
}

static gboolean filter_sidebar_row(GtkListBoxRow *row, gpointer data)
{
    TsWindow *self = data;
    const SidebarRow *r = sidebar_row_data(row);

    if (r->heading)
        return r->showing;
    if (!self->searching && in_collapsed_group(self, r))
        return FALSE;
    return row_matches(self, r);
}

/*
 * Counts, for each group's heading, the rows of its devices the filter would
 * show but for the group being collapsed, and those a search lists under
 * Pinned aside, so that a heading shows while its group would show any: a
 * collapsed group's too. Returns whether a heading's count went from none to
 * some, or back, which the filter must then see.
 */
static gboolean count_group_rows(TsWindow *self)
{
    GHashTableIter iter;
    gpointer value;
    gboolean changed = FALSE;

    g_hash_table_iter_init(&iter, self->group_rows);
    while (g_hash_table_iter_next(&iter, NULL, &value))
        sidebar_row_data(value)->shown = 0;
    g_hash_table_iter_init(&iter, self->rows);
    while (g_hash_table_iter_next(&iter, NULL, &value)) {
        const SidebarRow *r = sidebar_row_data(value);
        GtkListBoxRow *heading = r->group != NULL ? g_hash_table_lookup(self->group_rows, r->group)
                                                  : NULL;

        if (heading != NULL && row_matches(self, r) &&
            !(self->searching && r->search_section == TS_SECTION_PINNED))
            sidebar_row_data(heading)->shown++;
    }
    g_hash_table_iter_init(&iter, self->group_rows);
    while (g_hash_table_iter_next(&iter, NULL, &value)) {
        SidebarRow *heading = sidebar_row_data(value);

        if (heading->showing != (heading->shown > 0)) {
            heading->showing = heading->shown > 0;
            changed = TRUE;
        }
    }
    return changed;
}

/* The section a row shows in: the Pinned one for a pinned row while searching. */
static ts_section shown_section(const TsWindow *self, GtkListBoxRow *row)
{
    const SidebarRow *data = sidebar_row_data(row);

    return self->searching ? data->search_section : data->section;
}

static int compare_sidebar_rows(GtkListBoxRow *a, GtkListBoxRow *b, gpointer data)
{
    const TsWindow *self = data;
    const SidebarRow *ra = sidebar_row_data(a), *rb = sidebar_row_data(b);
    size_t x = self->searching ? ra->search_position : ra->position;
    size_t y = self->searching ? rb->search_position : rb->position;

    return x < y ? -1 : x > y ? 1 : 0;
}

static void section_header(GtkListBoxRow *row, GtkListBoxRow *before, gpointer data)
{
    ts_section section = shown_section(data, row);
    const char *title = ts_section_title(section);
    GtkWidget *label;

    /* A group's devices go under its heading, a row of its own, but in a search's Pinned group. */
    if (title == NULL || sidebar_row_data(row)->heading ||
        (before != NULL && shown_section(data, before) == section)) {
        gtk_list_box_row_set_header(row, NULL);
        return;
    }
    label = gtk_list_box_row_get_header(row);
    if (label == NULL || strcmp(gtk_label_get_text(GTK_LABEL(label)), title) != 0) {
        label = gtk_label_new(title);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        gtk_widget_add_css_class(label, "heading");
        gtk_widget_add_css_class(label, "dim-label");
        gtk_widget_set_margin_start(label, 12);
        gtk_widget_set_margin_end(label, 12);
        gtk_widget_set_margin_bottom(label, 6);
        gtk_list_box_row_set_header(row, label);
    }
    gtk_widget_set_margin_top(label, before != NULL ? 18 : 6);
}

/*
 * Brings the rows in line with the filter: the row of the device shown, of
 * Mullvad's exit nodes or of the service shown, is selected only while the
 * filter shows it, and rows the filter hides can't be selected, activated or
 * focused. GtkListBox would otherwise still reach a hidden row: a selected
 * one with Tab, and the one that last had the focus with Enter or Space. The
 * page shown stays the same.
 */
static void sync_row(GtkListBoxRow *row)
{
    gboolean shown = gtk_widget_get_child_visible(GTK_WIDGET(row));

    if (gtk_list_box_row_get_selectable(row) != shown) {
        gtk_list_box_row_set_selectable(row, shown);
        gtk_list_box_row_set_activatable(row, shown);
        gtk_widget_set_focusable(GTK_WIDGET(row), shown);
    }
}

/* A group's heading takes the keyboard's focus while the filter shows it, as the list's other rows
 * do, but is never selected. It collapses and expands the group then, and shows its arrow, but
 * while searching, which shows each group's devices it finds, and without an account to keep that
 * for. Screen readers hear it expanded or collapsed only while it can be. */
static void sync_heading(const TsWindow *self, GtkListBoxRow *row)
{
    SidebarRow *data = sidebar_row_data(row);
    gboolean shown = gtk_widget_get_child_visible(GTK_WIDGET(row));
    gboolean can = !self->searching && self->pins_account != NULL;
    gboolean active = shown && can;
    int said = active ? !data->collapsed : -1;

    if (gtk_widget_get_focusable(GTK_WIDGET(row)) != shown)
        gtk_widget_set_focusable(GTK_WIDGET(row), shown);
    if (gtk_list_box_row_get_activatable(row) != active)
        gtk_list_box_row_set_activatable(row, active);
    gtk_widget_set_visible(data->arrow, can);
    if (data->said != said) {
        if (said < 0)
            gtk_accessible_reset_state(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_STATE_EXPANDED);
        else
            gtk_accessible_update_state(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_STATE_EXPANDED,
                                        (gboolean)said, -1);
        data->said = said;
    }
}

static void sync_rows(TsWindow *self)
{
    GtkListBoxRow *row = self->sharing_shown        ? self->sharing_row
                         : self->file_sharing_shown ? self->file_sharing_row
                         : self->mullvad_shown      ? self->mullvad_row
                         : self->automatic_shown    ? self->automatic_row
                         : self->service_shown != NULL
                             ? g_hash_table_lookup(self->service_rows, self->service_shown)
                             : g_hash_table_lookup(self->rows, self->selected_id);
    GtkListBoxRow *selected = gtk_list_box_get_selected_row(self->sidebar);
    gboolean was_updating = self->updating;
    GHashTableIter iter;
    gpointer value;

    if (row != NULL && !gtk_widget_get_child_visible(GTK_WIDGET(row)))
        row = NULL;
    self->updating = TRUE;
    if (row == NULL && selected != NULL)
        gtk_list_box_unselect_all(self->sidebar);
    g_hash_table_iter_init(&iter, self->rows);
    while (g_hash_table_iter_next(&iter, NULL, &value))
        sync_row(value);
    g_hash_table_iter_init(&iter, self->service_rows);
    while (g_hash_table_iter_next(&iter, NULL, &value))
        sync_row(value);
    if (self->mullvad_row != NULL)
        sync_row(self->mullvad_row);
    if (self->automatic_row != NULL)
        sync_row(self->automatic_row);
    if (self->sharing_row != NULL)
        sync_row(self->sharing_row);
    if (self->file_sharing_row != NULL)
        sync_row(self->file_sharing_row);
    g_hash_table_iter_init(&iter, self->group_rows);
    while (g_hash_table_iter_next(&iter, NULL, &value))
        sync_heading(self, value);
    if (row != NULL && selected != row)
        gtk_list_box_select_row(self->sidebar, row);
    self->updating = was_updating;
}

/* The device or service whose page shows, which the Pin button pins: none on this device's page,
 * Mullvad's, the Automatic choice's, the Web Sharing page or the File Sharing page, while the
 * window shows a message in the pages' stead, or while the account isn't known. */
static gboolean shown_pin(TsWindow *self, const char **id)
{
    if (self->snapshot == NULL || self->pins_account == NULL || self->mullvad_shown ||
        self->automatic_shown || self->sharing_shown || self->file_sharing_shown ||
        g_strcmp0(gtk_stack_get_visible_child_name(self->stack), "peers") != 0)
        return FALSE;
    *id = self->service_shown != NULL ? self->service_shown : self->selected_id;
    return (*id)[0] != '\0'; /* not this device's page */
}

/* Offers the Pin button on the page shown if it can be pinned, pressed while it's pinned. */
static void update_pin(TsWindow *self)
{
    GAction *action = g_action_map_lookup_action(G_ACTION_MAP(self), "pin");
    const char *id = NULL;
    gboolean pinnable = shown_pin(self, &id);
    gboolean pinned =
        pinnable && g_strv_contains(ts_settings_get_pins(self->settings, self->pins_account), id);

    g_simple_action_set_enabled(G_SIMPLE_ACTION(action), pinnable);
    g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(pinned));
    gtk_widget_set_visible(self->pin_button, pinnable);
}

static void update_content(TsWindow *self)
{
    const ts_status *status = &self->snapshot->status;
    const ts_peer *peer = find_node(status, self->selected_id);
    const ts_service *service = ts_services_find(&self->snapshot->services, self->service_shown);
    gboolean is_self = peer == NULL;

    update_pin(self);
    /* The ping's page closes as another device's, this device's, Mullvad's, the Automatic choice's,
     * a service's, the Web Sharing page or the File Sharing page shows. */
    if (service != NULL || self->mullvad_shown || self->automatic_shown || self->sharing_shown ||
        self->file_sharing_shown || is_self || g_strcmp0(self->ping_peer, self->selected_id) != 0)
        drop_ping(self);
    if (service != NULL) {
        adw_navigation_page_set_title(self->content, service->label);
        self->updating = TRUE;
        ts_service_page_update(self->service_page, status, service);
        self->updating = FALSE;
        gtk_stack_set_visible_child(self->content_stack,
                                    ts_service_page_get_widget(self->service_page));
        return;
    }
    if (self->sharing_shown) {
        adw_navigation_page_set_title(self->content, _("Web Sharing"));
        self->updating = TRUE;
        ts_sharing_page_update(self->sharing_page, self->snapshot);
        self->updating = FALSE;
        gtk_stack_set_visible_child(self->content_stack,
                                    ts_sharing_page_get_widget(self->sharing_page));
        return;
    }
    if (self->file_sharing_shown) {
        adw_navigation_page_set_title(self->content, _("File Sharing"));
        self->updating = TRUE;
        ts_file_sharing_page_update(self->file_sharing_page, self->snapshot);
        self->updating = FALSE;
        gtk_stack_set_visible_child(self->content_stack,
                                    ts_file_sharing_page_get_widget(self->file_sharing_page));
        return;
    }
    if (self->automatic_shown) {
        adw_navigation_page_set_title(self->content, _("Automatic"));
        self->updating = TRUE;
        ts_automatic_page_update(self->automatic_page, status, &self->snapshot->prefs,
                                 &self->snapshot->suggestion);
        self->updating = FALSE;
        gtk_stack_set_visible_child(self->content_stack,
                                    ts_automatic_page_get_widget(self->automatic_page));
        return;
    }
    if (self->mullvad_shown) {
        adw_navigation_page_set_title(self->content, _("Mullvad"));
        self->updating = TRUE;
        ts_mullvad_page_update(self->mullvad_page, status, &self->snapshot->prefs);
        self->updating = FALSE;
        gtk_stack_set_visible_child(self->content_stack,
                                    ts_mullvad_page_get_widget(self->mullvad_page));
        return;
    }
    gtk_stack_set_visible_child(self->content_stack, ts_peer_page_get_widget(self->page));
    if (is_self && !status->have_self)
        return;
    if (is_self)
        peer = &status->self;
    adw_navigation_page_set_title(self->content, peer->name);
    self->updating = TRUE;
    ts_peer_page_update(self->page, status, &self->snapshot->prefs, peer, is_self,
                        g_get_real_time() / G_USEC_PER_SEC);
    if (self->files != NULL)
        ts_peer_page_update_files(self->page, self->files, self->snapshot);
    ts_peer_page_update_network(self->page, self->netcheck, self->netchecking);
    ts_peer_page_update_ping(self->page, self->ping);
    ts_peer_page_update_connection(self->page, self->connection);
    self->updating = FALSE;
}

static void on_network_checked(GObject *source, GAsyncResult *result, gpointer data)
{
    TsWindow *self = TS_WINDOW(source);
    TsNetcheck *check = ts_client_netcheck_finish(result);

    if (check == NULL) /* cancelled: the window has gone */
        return;
    self->netchecking = FALSE;
    /* Begun on another account, it measured that tailnet's DERP servers: not shown on this one's. */
    if (GPOINTER_TO_UINT(data) != self->node_changes) {
        ts_netcheck_free(check);
    } else {
        ts_netcheck_free(self->netcheck);
        self->netcheck = check;
    }
    if (self->page != NULL)
        ts_peer_page_update_network(self->page, self->netcheck, FALSE);
    g_signal_emit(self, network_checked_signal, 0);
}

void ts_window_check_network(TsWindow *self)
{
    if (self->netchecking || self->page == NULL)
        return;
    self->netchecking = TRUE;
    ts_peer_page_update_network(self->page, self->netcheck, TRUE);
    ts_client_netcheck_async(&self->addr, &self->netcheck_options,
                             self, self->cancellable, on_network_checked,
                             GUINT_TO_POINTER(self->node_changes));
}

gboolean ts_window_has_network_check(TsWindow *self)
{
    return self->netcheck != NULL;
}

void ts_window_set_netcheck_options(TsWindow *self, const ts_netcheck_options *options)
{
    self->netcheck_options = *options;
}

void ts_window_show_network(TsWindow *self)
{
    if (self->page != NULL)
        ts_peer_page_show_network(self->page);
}

/* Stops the ping and the connection check, if any, and forgets them, as their page has closed. */
static void drop_ping(TsWindow *self)
{
    if (self->ping == NULL && self->connection == NULL)
        return;
    g_clear_pointer(&self->ping, ts_ping_run_free);
    g_clear_pointer(&self->connection, ts_connection_check_free);
    g_clear_pointer(&self->ping_peer, g_free);
    if (self->page != NULL) {
        ts_peer_page_update_ping(self->page, NULL);
        ts_peer_page_update_connection(self->page, NULL);
    }
}

static void on_ping_changed(TsPingRun *run, gpointer data)
{
    TsWindow *self = data;

    if (self->page != NULL)
        ts_peer_page_update_ping(self->page, run);
    if (ts_ping_run_get_state(run) != TS_PING_RUNNING)
        g_signal_emit(self, pinged_signal, 0);
}

void ts_window_ping(TsWindow *self, const char *ip)
{
    if (self->page == NULL || self->mullvad_shown || self->automatic_shown || self->sharing_shown ||
        self->file_sharing_shown || self->service_shown != NULL ||
        self->selected_id[0] == '\0' ||
        (self->ping != NULL && ts_ping_run_get_state(self->ping) == TS_PING_RUNNING))
        return;
    g_clear_pointer(&self->ping, ts_ping_run_free); /* the last, ended; a connection check stays */
    self->ping = ts_ping_run_start(&self->addr, ip, on_ping_changed, self);
    g_free(self->ping_peer);
    self->ping_peer = g_strdup(self->selected_id);
    ts_peer_page_update_ping(self->page, self->ping);
}

void ts_window_stop_ping(TsWindow *self)
{
    if (self->ping == NULL || ts_ping_run_get_state(self->ping) != TS_PING_RUNNING)
        return;
    ts_ping_run_stop(self->ping);
    if (self->page != NULL)
        ts_peer_page_update_ping(self->page, self->ping);
    g_signal_emit(self, pinged_signal, 0);
}

const TsPingRun *ts_window_get_ping(TsWindow *self)
{
    return self->ping;
}

void ts_window_show_ping(TsWindow *self)
{
    if (self->page != NULL)
        ts_peer_page_show_ping(self->page);
}

const ts_traffic *ts_window_get_traffic(TsWindow *self)
{
    return self->traffic;
}

void ts_window_set_traffic_clock(TsWindow *self, TsTrafficClock clock, gpointer data)
{
    self->traffic_clock = clock;
    self->traffic_clock_data = data;
}

void ts_window_show_traffic(TsWindow *self)
{
    if (self->page != NULL)
        ts_peer_page_show_traffic(self->page);
}

static void on_connection_changed(TsConnectionCheck *check, gpointer data)
{
    TsWindow *self = data;

    if (self->page != NULL)
        ts_peer_page_update_connection(self->page, check);
    if (!ts_connection_check_running(check))
        g_signal_emit(self, connection_checked_signal, 0);
}

void ts_window_check_connection(TsWindow *self, const char *ip)
{
    if (self->page == NULL || self->mullvad_shown || self->automatic_shown || self->sharing_shown ||
        self->file_sharing_shown || self->service_shown != NULL || self->selected_id[0] == '\0' ||
        (self->connection != NULL && ts_connection_check_running(self->connection)))
        return;
    g_clear_pointer(&self->connection, ts_connection_check_free); /* the last, ended */
    /* The network's probes go where a network check's go. */
    self->connection = ts_connection_check_start(&self->addr, &self->netcheck_options, ip,
                                                 on_connection_changed, self);
    g_free(self->ping_peer);
    self->ping_peer = g_strdup(self->selected_id);
    ts_peer_page_update_connection(self->page, self->connection);
}

void ts_window_stop_connection_check(TsWindow *self)
{
    if (self->connection == NULL || !ts_connection_check_running(self->connection))
        return;
    ts_connection_check_stop(self->connection);
    if (self->page != NULL)
        ts_peer_page_update_connection(self->page, self->connection);
    g_signal_emit(self, connection_checked_signal, 0);
}

const TsConnectionCheck *ts_window_get_connection_check(TsWindow *self)
{
    return self->connection;
}

void ts_window_show_connection(TsWindow *self)
{
    if (self->page != NULL)
        ts_peer_page_show_connection(self->page);
}

/* The window hidden, as in the tray, or the narrow window's list shown in the page's stead: the
 * page is closed. */
static void on_hidden(GtkWidget *widget, gpointer data)
{
    (void)data;
    drop_ping(TS_WINDOW(widget));
}

static void update_sidebar_banner(TsWindow *self);

static void on_split_changed(GObject *split, GParamSpec *pspec, gpointer data)
{
    (void)pspec;
    if (TS_WINDOW(data)->sidebar_banner != NULL) /* not while the window is being built */
        update_sidebar_banner(data);
    if (adw_navigation_split_view_get_collapsed(ADW_NAVIGATION_SPLIT_VIEW(split)) &&
        !adw_navigation_split_view_get_show_content(ADW_NAVIGATION_SPLIT_VIEW(split)))
        drop_ping(data);
}

void ts_window_files_changed(TsWindow *self)
{
    if (self->preferences != NULL)
        ts_preferences_update(self->preferences);
    if (self->snapshot == NULL || self->files == NULL)
        return;
    self->updating = TRUE;
    ts_peer_page_update_files(self->page, self->files, self->snapshot);
    self->updating = FALSE;
}

/*
 * Brings the sidebar in line with the status and the services: updates rows in
 * place, adds and removes rows only for devices and services that come and go,
 * so selection and keyboard focus stay put.
 */
static void update_sidebar(TsWindow *self)
{
    const ts_status *status = &self->snapshot->status;
    const ts_services *services = &self->snapshot->services;
    const ts_peer *recommended = ts_suggestion_find(&self->snapshot->suggestion, status);
    ts_item_state exit_nodes = self->item_states[TS_POLICY_EXIT_NODES];
    const char *exit_why = self->item_reasons[TS_POLICY_EXIT_NODES];
    /* And the Web Sharing and File Sharing rows. */
    size_t cap = status->n_peers + services->n_services + TS_SIDEBAR_EXTRA_ROWS + 2;
    ts_sidebar_entry *entries = g_new(ts_sidebar_entry, cap);
    size_t *search_places = g_new(size_t, cap);
    size_t *row_groups = g_new(size_t, cap);
    ts_group *groups = g_new(ts_group, MAX(status->n_peers, 1));
    char **group_keys;
    ts_pins pins = ts_window_get_pins(self);
    const char *const *collapsed =
        self->pins_account != NULL ? ts_settings_get_collapsed(self->settings, self->pins_account)
                                   : NULL;
    size_t n, n_groups;
    GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
    GHashTable *services_seen = g_hash_table_new(g_str_hash, g_str_equal);
    GHashTable *groups_seen = g_hash_table_new(g_str_hash, g_str_equal);
    gboolean reorder = FALSE, refilter = FALSE, mullvad_listed = FALSE, automatic_listed = FALSE,
             sharing_listed = FALSE, file_sharing_listed = FALSE;
    size_t under_self = 1; /* where the next row under this device's goes */
    GHashTableIter iter;
    gpointer key, value;
    GtkListBoxRow *row;

    /* Hidden, choosing the exit node keeps the list, but not the Automatic choice, whose page only
     * chooses it. */
    n = ts_sidebar_build(status, services, &pins, recommended != NULL ? recommended->id : NULL,
                         exit_nodes != TS_ITEM_HIDDEN, entries, cap - 2);
    /* The Web Sharing row, under this device's, unless the policies hide sharing, then the File
     * Sharing row, unless they hide Taildrive. */
    if (n > 0 && entries[0].peer == TS_SIDEBAR_SELF &&
        self->item_states[TS_POLICY_SERVE] != TS_ITEM_HIDDEN) {
        memmove(&entries[under_self + 1], &entries[under_self], (n - under_self) * sizeof *entries);
        entries[under_self++] = (ts_sidebar_entry){TS_SECTION_SELF, TS_SIDEBAR_SHARING, 0,
                                                   TS_PINS_NONE, 0, false};
        n++;
    }
    if (n > 0 && entries[0].peer == TS_SIDEBAR_SELF &&
        self->item_states[TS_POLICY_TAILDRIVE] != TS_ITEM_HIDDEN) {
        memmove(&entries[under_self + 1], &entries[under_self], (n - under_self) * sizeof *entries);
        entries[under_self++] = (ts_sidebar_entry){TS_SECTION_SELF, TS_SIDEBAR_FILE_SHARING, 0,
                                                   TS_PINS_NONE, 0, false};
        n++;
    }
    /* The devices by the person who owns each. */
    n_groups = ts_sidebar_groups(status, groups, status->n_peers);
    ts_sidebar_group_rows(status, groups, n_groups, entries, n, row_groups);
    ts_sidebar_search_order(entries, n, search_places);
    group_keys = g_new0(char *, n_groups + 1);
    for (size_t g = 0; g < n_groups; g++)
        group_keys[g] = group_key(status, &groups[g]);
    self->updating = TRUE;
    for (size_t i = 0; i < n; i++) {
        gboolean is_self = entries[i].peer == TS_SIDEBAR_SELF;
        gboolean pinned = entries[i].pin != TS_PINS_NONE;
        const ts_peer *peer = NULL;
        const ts_service *service = NULL;
        gboolean added = FALSE;
        SidebarRow *data;

        if (entries[i].peer == TS_SIDEBAR_MULLVAD && exit_nodes == TS_ITEM_HIDDEN) {
            continue; /* its page only chooses an exit node */
        } else if (entries[i].peer == TS_SIDEBAR_SHARING) {
            if (self->sharing_row == NULL) {
                self->sharing_row = sharing_row_new();
                added = TRUE;
            }
            row = self->sharing_row;
            sharing_listed = TRUE;
        } else if (entries[i].peer == TS_SIDEBAR_FILE_SHARING) {
            if (self->file_sharing_row == NULL) {
                self->file_sharing_row = file_sharing_row_new();
                added = TRUE;
            }
            row = self->file_sharing_row;
            file_sharing_listed = TRUE;
        } else if (entries[i].peer == TS_SIDEBAR_MULLVAD) {
            if (self->mullvad_row == NULL) {
                self->mullvad_row = mullvad_row_new();
                added = TRUE;
            }
            row = self->mullvad_row;
            mullvad_listed = TRUE;
        } else if (entries[i].peer == TS_SIDEBAR_AUTOMATIC) {
            if (self->automatic_row == NULL) {
                self->automatic_row = automatic_row_new();
                added = TRUE;
            }
            row = self->automatic_row;
            automatic_listed = TRUE;
            gtk_widget_set_visible(sidebar_row_data(row)->check,
                                   ts_prefs_uses_auto_exit_node(&self->snapshot->prefs));
        } else if (entries[i].peer == TS_SIDEBAR_SERVICE) {
            service = &services->services[entries[i].service];
            row = g_hash_table_lookup(self->service_rows, service->name);
            if (row == NULL) {
                row = service_row_new(service->name);
                g_hash_table_insert(self->service_rows, g_strdup(service->name), row);
                added = TRUE;
            }
        } else {
            const char *id;

            peer = ts_search_row_device(status, &entries[i]);
            id = is_self ? "" : peer->id;
            row = g_hash_table_lookup(self->rows, id);
            if (row == NULL) {
                row = sidebar_row_new(id);
                g_hash_table_insert(self->rows, g_strdup(id), row);
                added = TRUE;
            }
        }
        data = sidebar_row_data(row);
        /* Odd places: a group's heading goes at the even one before its first row's. */
        if (added || data->position != 2 * i + 1 || data->section != entries[i].section ||
            data->search_position != 2 * search_places[i] + 1 ||
            data->search_section != (pinned ? TS_SECTION_PINNED : entries[i].section))
            reorder = TRUE;
        if (!added && data->section != entries[i].section)
            refilter = TRUE;
        data->position = 2 * i + 1;
        data->section = entries[i].section;
        data->search_position = 2 * search_places[i] + 1;
        data->search_section = pinned ? TS_SECTION_PINNED : entries[i].section;
        if (g_strcmp0(data->group, row_groups[i] < n_groups ? group_keys[row_groups[i]] : NULL) !=
            0) {
            g_free(data->group);
            data->group = row_groups[i] < n_groups ? g_strdup(group_keys[row_groups[i]]) : NULL;
            refilter = TRUE;
        }
        if (peer != NULL &&
            sidebar_row_fill(row, peer, is_self, pinned, entries[i].recommended) && !added)
            refilter = TRUE;
        if (peer != NULL)
            show_recommended(row, peer, entries[i].recommended, exit_nodes, exit_why);
        if (service != NULL &&
            service_row_fill(row, service, status->magic_dns_suffix, pinned) && !added)
            refilter = TRUE;
        if (added) /* the list box filters a row as it is added */
            gtk_list_box_append(self->sidebar, GTK_WIDGET(row));
        if (peer != NULL)
            g_hash_table_add(seen, data->id);
        if (service != NULL)
            g_hash_table_add(services_seen, data->service);
    }
    for (size_t g = 0; g < n_groups; g++) {
        size_t first = SIZE_MAX, searched = SIZE_MAX;
        guint online = 0, total = 0;
        char *collapse;
        gboolean added = FALSE, now_collapsed;
        SidebarRow *data;

        /* Its place before its first row, and in a search, before its first row not pinned. */
        for (size_t i = 0; i < n; i++) {
            if (row_groups[i] != g)
                continue;
            first = MIN(first, i);
            if (entries[i].pin == TS_PINS_NONE)
                searched = MIN(searched, search_places[i]);
            total++;
            online += entries[i].section == TS_SECTION_ONLINE;
        }
        if (first == SIZE_MAX)
            continue;
        row = g_hash_table_lookup(self->group_rows, group_keys[g]);
        if (row == NULL) {
            row = group_row_new(group_keys[g]);
            g_hash_table_insert(self->group_rows, g_strdup(group_keys[g]), row);
            added = TRUE;
        }
        data = sidebar_row_data(row);
        if (added || data->position != 2 * first ||
            data->search_position != (searched != SIZE_MAX ? 2 * searched : SIZE_MAX))
            reorder = TRUE;
        data->position = 2 * first;
        data->search_position = searched != SIZE_MAX ? 2 * searched : SIZE_MAX;
        data->section = data->search_section = TS_SECTION_ONLINE;
        collapse = collapse_key(status, &groups[g]);
        g_free(data->collapse);
        data->collapse = collapse;
        now_collapsed = collapsed != NULL && g_strv_contains(collapsed, collapse);
        if (added || data->collapsed != now_collapsed) {
            show_collapsed(row, now_collapsed);
            refilter = TRUE;
        }
        group_row_fill(row, status, &groups[g], online, total);
        if (added) /* the list box filters a row as it is added */
            gtk_list_box_append(self->sidebar, GTK_WIDGET(row));
        g_hash_table_add(groups_seen, data->group);
    }
    g_hash_table_iter_init(&iter, self->group_rows);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        if (!g_hash_table_contains(groups_seen, key)) {
            gtk_list_box_remove(self->sidebar, GTK_WIDGET(value));
            g_hash_table_iter_remove(&iter);
            reorder = TRUE;
        }
    }
    g_hash_table_iter_init(&iter, self->rows);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        if (!g_hash_table_contains(seen, key)) {
            gtk_list_box_remove(self->sidebar, GTK_WIDGET(value));
            g_hash_table_iter_remove(&iter);
            reorder = TRUE;
        }
    }
    if (!mullvad_listed && self->mullvad_row != NULL) {
        gtk_list_box_remove(self->sidebar, GTK_WIDGET(self->mullvad_row));
        self->mullvad_row = NULL;
        reorder = TRUE;
        if (self->mullvad_shown) { /* the tailnet no longer has them: this device's page shows */
            self->mullvad_shown = FALSE;
            g_free(self->selected_id);
            self->selected_id = g_strdup("");
        }
    }
    if (!automatic_listed && self->automatic_row != NULL) {
        gtk_list_box_remove(self->sidebar, GTK_WIDGET(self->automatic_row));
        self->automatic_row = NULL;
        reorder = TRUE;
        /* No exit node left to choose from, or the policies hide choosing one: this device's page
         * shows. */
        if (self->automatic_shown) {
            self->automatic_shown = FALSE;
            g_free(self->selected_id);
            self->selected_id = g_strdup("");
        }
    }
    if (!sharing_listed && self->sharing_row != NULL) {
        gtk_list_box_remove(self->sidebar, GTK_WIDGET(self->sharing_row));
        self->sharing_row = NULL;
        reorder = TRUE;
        /* The policies hide sharing now: this device's page shows. */
        if (self->sharing_shown) {
            self->sharing_shown = FALSE;
            g_free(self->selected_id);
            self->selected_id = g_strdup("");
        }
    }
    if (!file_sharing_listed && self->file_sharing_row != NULL) {
        gtk_list_box_remove(self->sidebar, GTK_WIDGET(self->file_sharing_row));
        self->file_sharing_row = NULL;
        reorder = TRUE;
        /* The policies hide Taildrive now: this device's page shows. */
        if (self->file_sharing_shown) {
            self->file_sharing_shown = FALSE;
            g_free(self->selected_id);
            self->selected_id = g_strdup("");
        }
    }
    g_hash_table_iter_init(&iter, self->service_rows);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        if (!g_hash_table_contains(services_seen, key)) {
            gtk_list_box_remove(self->sidebar, GTK_WIDGET(value));
            g_hash_table_iter_remove(&iter);
            reorder = TRUE;
        }
    }
    if (self->service_shown != NULL &&
        !g_hash_table_contains(self->service_rows, self->service_shown)) {
        /* This device can't reach it any more: its own page shows. */
        g_clear_pointer(&self->service_shown, g_free);
        g_free(self->selected_id);
        self->selected_id = g_strdup("");
    }
    if (count_group_rows(self))
        refilter = TRUE;
    if (reorder) {
        gtk_list_box_invalidate_sort(self->sidebar);
        gtk_list_box_invalidate_headers(self->sidebar);
    }
    if (refilter) /* this also brings the headers up to date */
        gtk_list_box_invalidate_filter(self->sidebar);

    if (!g_hash_table_contains(self->rows, self->selected_id)) {
        g_free(self->selected_id);
        self->selected_id = g_strdup("");
    }
    sync_rows(self);
    self->updating = FALSE;
    g_hash_table_unref(groups_seen);
    g_hash_table_unref(services_seen);
    g_hash_table_unref(seen);
    g_strfreev(group_keys);
    g_free(groups);
    g_free(row_groups);
    g_free(search_places);
    g_free(entries);
}

static void on_row_selected(GtkListBox *box, GtkListBoxRow *row, gpointer data)
{
    TsWindow *self = data;

    (void)box;
    if (self->updating || row == NULL || self->snapshot == NULL)
        return;
    self->mullvad_shown = row == self->mullvad_row;
    self->automatic_shown = row == self->automatic_row;
    self->sharing_shown = row == self->sharing_row;
    self->file_sharing_shown = row == self->file_sharing_row;
    g_clear_pointer(&self->service_shown, g_free);
    if (sidebar_row_data(row)->service != NULL) {
        self->service_shown = g_strdup(sidebar_row_data(row)->service);
    } else if (!self->mullvad_shown && !self->automatic_shown && !self->sharing_shown &&
               !self->file_sharing_shown) {
        g_free(self->selected_id);
        self->selected_id = g_strdup(sidebar_row_data(row)->id);
    }
    update_content(self);
}

/* Collapses a group, or expands it, and keeps that for the account; but not while searching, nor
 * without the account, nor, saying why, if it can't be kept. */
static void collapse_group(TsWindow *self, GtkListBoxRow *row, gboolean collapsed)
{
    SidebarRow *data = sidebar_row_data(row);
    GError *error = NULL;

    if (self->searching || self->pins_account == NULL)
        return;
    if (!ts_settings_set_collapsed(self->settings, self->pins_account, data->collapse, collapsed,
                                   &error)) {
        toast_error(self, collapsed ? _("Couldn't collapse it") : _("Couldn't expand it"), error);
        return;
    }
    show_collapsed(row, collapsed);
    gtk_list_box_invalidate_filter(self->sidebar);
    sync_rows(self);
}

static void on_row_activated(GtkListBox *box, GtkListBoxRow *row, gpointer data)
{
    TsWindow *self = data;
    const SidebarRow *r = sidebar_row_data(row);

    (void)box;
    if (r->heading)
        collapse_group(self, row, !r->collapsed);
    else
        adw_navigation_split_view_set_show_content(self->split, TRUE);
}

void ts_window_show_peer(TsWindow *self, const char *id)
{
    if (self->snapshot != NULL && !g_hash_table_contains(self->rows, id))
        return;
    self->mullvad_shown = FALSE;
    self->automatic_shown = FALSE;
    self->sharing_shown = FALSE;
    self->file_sharing_shown = FALSE;
    g_clear_pointer(&self->service_shown, g_free);
    g_free(self->selected_id);
    self->selected_id = g_strdup(id);
    if (self->snapshot != NULL) { /* else the next read that works shows it, if it lists it */
        update_content(self);
        sync_rows(self);
    }
    adw_navigation_split_view_set_show_content(self->split, TRUE);
}

void ts_window_show_mullvad(TsWindow *self)
{
    if (self->snapshot == NULL || self->mullvad_row == NULL)
        return;
    self->mullvad_shown = TRUE;
    self->automatic_shown = FALSE;
    self->sharing_shown = FALSE;
    self->file_sharing_shown = FALSE;
    g_clear_pointer(&self->service_shown, g_free);
    update_content(self);
    sync_rows(self);
    adw_navigation_split_view_set_show_content(self->split, TRUE);
}

void ts_window_show_automatic(TsWindow *self)
{
    if (self->snapshot == NULL || self->automatic_row == NULL)
        return;
    self->automatic_shown = TRUE;
    self->mullvad_shown = FALSE;
    self->sharing_shown = FALSE;
    self->file_sharing_shown = FALSE;
    g_clear_pointer(&self->service_shown, g_free);
    update_content(self);
    sync_rows(self);
    adw_navigation_split_view_set_show_content(self->split, TRUE);
}

void ts_window_show_sharing(TsWindow *self)
{
    if (self->snapshot == NULL || self->sharing_row == NULL)
        return;
    self->sharing_shown = TRUE;
    self->file_sharing_shown = FALSE;
    self->mullvad_shown = FALSE;
    self->automatic_shown = FALSE;
    g_clear_pointer(&self->service_shown, g_free);
    update_content(self);
    sync_rows(self);
    adw_navigation_split_view_set_show_content(self->split, TRUE);
}

void ts_window_show_file_sharing(TsWindow *self)
{
    if (self->snapshot == NULL || self->file_sharing_row == NULL)
        return;
    self->file_sharing_shown = TRUE;
    self->sharing_shown = FALSE;
    self->mullvad_shown = FALSE;
    self->automatic_shown = FALSE;
    g_clear_pointer(&self->service_shown, g_free);
    update_content(self);
    sync_rows(self);
    adw_navigation_split_view_set_show_content(self->split, TRUE);
}

gboolean ts_window_show_service(TsWindow *self, const char *name)
{
    if (self->snapshot != NULL && !g_hash_table_contains(self->service_rows, name))
        return FALSE;
    self->mullvad_shown = FALSE;
    self->automatic_shown = FALSE;
    self->sharing_shown = FALSE;
    self->file_sharing_shown = FALSE;
    g_free(self->service_shown);
    self->service_shown = g_strdup(name);
    adw_navigation_split_view_set_show_content(self->split, TRUE);
    if (self->snapshot == NULL) /* the next read that works shows it, if it lists it */
        return FALSE;
    update_content(self);
    sync_rows(self);
    return TRUE;
}

/* Whether what's pinned as id is still in the tailnet; services only when tailscaled listed them. */
static gboolean pin_listed(const char *id, gconstpointer data)
{
    const TsSnapshot *snapshot = data;

    return ts_pins_listed(&snapshot->status, snapshot->have_services ? &snapshot->services : NULL,
                          id);
}

/* Whether a device watched as id may stay watched (ts_watch_listed). */
static gboolean watch_listed(const char *id, gconstpointer data)
{
    const TsSnapshot *snapshot = data;

    return ts_watch_listed(&snapshot->status, id);
}

/* Reads whose pins, and devices watched, to show, and unpins, or stops watching, quietly the
 * devices that left the tailnet, forgetting their SSH users too, and unpins the services tailscaled
 * no longer lists. */
static void update_pins(TsWindow *self)
{
    g_free(self->pins_account);
    self->pins_account = ts_pins_account(&self->snapshot->status, &self->snapshot->prefs);
    if (self->pins_account != NULL) {
        ts_settings_drop_pins(self->settings, self->pins_account, pin_listed, self->snapshot);
        ts_settings_drop_watched(self->settings, self->pins_account, watch_listed, self->snapshot);
        ts_settings_drop_ssh_users(self->settings, self->pins_account, watch_listed, self->snapshot);
    }
}

static void show_peers(TsWindow *self)
{
    const ts_status *status = &self->snapshot->status;

    adw_window_title_set_subtitle(self->sidebar_title, status->tailnet);
    update_pins(self);
    update_sidebar(self);
    update_content(self);
    gtk_stack_set_visible_child_name(self->stack, "peers");
    set_action_enabled(self, "search", TRUE);
    update_pin(self); /* now that the pages show */
}

static void schedule_poll(TsWindow *self, gboolean again);

/* Enables the menu's actions that apply to what the last fetch found. */
static void update_actions(TsWindow *self)
{
    const TsSnapshot *snapshot = self->snapshot;
    gboolean changing = self->logout_pending || self->switch_pending;
    const ts_item_state *states = self->item_states;

    /* What the policies lock, or hide, can't be done. */
    set_action_enabled(self, "logout",
                       snapshot != NULL && !changing &&
                           states[TS_POLICY_LOG_OUT] == TS_ITEM_SHOWN &&
                           ts_can_log_out(snapshot->status.backend_state, &snapshot->prefs));
    set_action_enabled(self, "account", snapshot != NULL && snapshot->have_profiles && !changing &&
                                            states[TS_POLICY_ACCOUNTS] == TS_ITEM_SHOWN);
    set_action_enabled(self, "add-account", states[TS_POLICY_ACCOUNTS] == TS_ITEM_SHOWN);
    set_action_enabled(self, "admin-console",
                       snapshot != NULL && states[TS_POLICY_ADMIN_CONSOLE] == TS_ITEM_SHOWN &&
                           ts_prefs_admin_console_url(&snapshot->prefs) != NULL);
    set_action_enabled(self, "use-exit-node",
                       snapshot != NULL && !changing &&
                           states[TS_POLICY_EXIT_NODES] == TS_ITEM_SHOWN &&
                           ts_use_exit_node_available(&snapshot->prefs, &snapshot->status,
                                                      &snapshot->suggestion));
    g_simple_action_set_state(
        G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(self), "use-exit-node")),
        g_variant_new_boolean(snapshot != NULL && ts_prefs_uses_exit_node(&snapshot->prefs)));
    set_action_enabled(self, "show-this-device", ts_tray_device_address(snapshot) != NULL);
    set_action_enabled(self, "copy-address", ts_tray_device_address(snapshot) != NULL);
    set_action_enabled(self, "exit-node", ts_exit_node_can_pick(snapshot) && !changing &&
                                              states[TS_POLICY_EXIT_NODES] == TS_ITEM_SHOWN);
    g_simple_action_set_state(
        G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(self), "exit-node")),
        g_variant_new_string(ts_exit_node_choice(snapshot)));
    set_action_enabled(self, "offer-route", snapshot != NULL && !changing &&
                                                states[TS_POLICY_OFFER_ROUTES] == TS_ITEM_SHOWN);
    set_action_enabled(self, "share-port", snapshot != NULL && !changing &&
                                               states[TS_POLICY_SERVE] == TS_ITEM_SHOWN &&
                                               ts_sharing_unavailable(snapshot) ==
                                                   TS_SHARING_AVAILABLE);
    set_action_enabled(self, "share-folder", snapshot != NULL && !changing &&
                                                 states[TS_POLICY_TAILDRIVE] == TS_ITEM_SHOWN &&
                                                 ts_file_sharing_unavailable(snapshot) ==
                                                     TS_FILE_SHARING_AVAILABLE);
    set_action_enabled(self, "open-shared-folders",
                       snapshot != NULL && states[TS_POLICY_TAILDRIVE] != TS_ITEM_HIDDEN &&
                           ts_drive_access_problem(snapshot) == NULL);
    set_action_enabled(self, "control-server", can_change_control_server(self));
}

/* Shows in the tray's icon and menu what the window shows; snapshot is NULL
 * before the first fetch. */
static void update_tray(TsWindow *self, const TsSnapshot *snapshot)
{
    char *label = ts_tray_device_label(snapshot);

    if (g_strcmp0(label, self->device_label) != 0) {
        if (self->device_label != NULL) /* This Device, the section's last */
            g_menu_remove(self->tray_state,
                          g_menu_model_get_n_items(G_MENU_MODEL(self->tray_state)) - 1);
        g_menu_append(self->tray_state, label, "win.show-this-device");
        g_free(self->device_label);
        self->device_label = label;
    } else {
        g_free(label);
    }
    if (self->tray != NULL) {
        char *text = ts_tray_status_text(snapshot);

        ts_tray_set_status(self->tray, ts_tray_status_icon(snapshot), text);
        g_free(text);
    }
}

/*
 * Lists the accounts in the main menu, the current one checked, while
 * tailscaled shows them, which it does only to root and its operator, and
 * offers to add one while a saved one is current: on a new one, the login
 * page adds it. The section is rebuilt only when what it lists changes, as an
 * open menu redraws its items then.
 */
static void update_accounts(TsWindow *self)
{
    const TsSnapshot *snapshot = self->snapshot;
    GAction *action = g_action_map_lookup_action(G_ACTION_MAP(self), "account");
    gboolean add = snapshot != NULL && snapshot->have_profiles &&
                   ts_accounts_offer_add(&snapshot->profile);
    const char *locked = self->item_reasons[TS_POLICY_ACCOUNTS];
    GString *shown;

    if (snapshot == NULL || !snapshot->have_profiles || (snapshot->n_profiles == 0 && !add) ||
        self->item_states[TS_POLICY_ACCOUNTS] == TS_ITEM_HIDDEN) {
        if (self->accounts_shown != NULL) {
            g_menu_remove(self->menu, ACCOUNTS_SECTION);
            g_menu_remove_all(self->tray_accounts);
            g_clear_pointer(&self->accounts_shown, g_free);
        }
        return;
    }
    g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string(snapshot->profile.id));
    shown = g_string_new(add ? "+" : "-");
    /* Why they're locked, after its length, so no two lists read the same. */
    g_string_append_printf(shown, "%zu:%s", locked != NULL ? strlen(locked) : 0,
                           locked != NULL ? locked : "");
    for (size_t i = 0; i < snapshot->n_profiles; i++) {
        const ts_profile *p = &snapshot->profiles[i];
        /* Each string after its length, so no two lists read the same. */
        g_string_append_printf(shown, "%zu:%s%zu:%s%zu:%s", strlen(p->id), p->id, strlen(p->name),
                               p->name, strlen(p->tailnet), p->tailnet);
    }
    if (self->accounts_shown != NULL && strcmp(shown->str, self->accounts_shown) == 0) {
        g_string_free(shown, TRUE);
        return;
    }
    g_menu_remove_all(self->accounts);
    for (size_t i = 0; i < snapshot->n_profiles; i++) {
        char *label = ts_account_label(&snapshot->profiles[i]);
        GMenuItem *item = g_menu_item_new(label, NULL);

        g_menu_item_set_action_and_target_value(item, "win.account",
                                                g_variant_new_string(snapshot->profiles[i].id));
        g_menu_append_item(self->accounts, item);
        g_object_unref(item);
        g_free(label);
    }
    if (add)
        g_menu_append(self->accounts, TS_ADD_ACCOUNT_LABEL, "win.add-account");
    if (locked != NULL) /* a line that says why, which can't be picked */
        g_menu_append(self->accounts, locked, "win." TS_WINDOW_WHY_LOCKED);
    if (self->accounts_shown == NULL) {
        g_menu_insert_section(self->menu, ACCOUNTS_SECTION, _("Accounts"),
                              G_MENU_MODEL(self->accounts));
        g_menu_append_submenu(self->tray_accounts, _("_Accounts"), G_MENU_MODEL(self->accounts));
    }
    g_free(self->accounts_shown);
    self->accounts_shown = g_string_free(shown, FALSE);
}

/* Adds an item, unless the policies hide it, and, while they lock it, a line after it that says
 * why, whose action is never enabled, so that the menus show it greyed, and it can't be picked. */
static void append_item(TsWindow *self, GMenu *menu, const char *label, const char *action,
                        ts_policy_item item)
{
    if (self->item_states[item] == TS_ITEM_HIDDEN)
        return;
    g_menu_append(menu, label, action);
    if (self->item_reasons[item] != NULL)
        g_menu_append(menu, self->item_reasons[item], "win." TS_WINDOW_WHY_LOCKED);
}

/*
 * Fills the menus' sections whose items the policies may hide or lock: the
 * main menu's view and tailnet, and the tray's state, whose This Device keeps
 * its label. They're made again only when what they show changes, as an open
 * menu redraws its items then.
 */
static void update_menus(TsWindow *self)
{
    static const ts_policy_item items[] = {TS_POLICY_EXIT_NODES, TS_POLICY_ADMIN_CONSOLE,
                                           TS_POLICY_LOG_OUT};
    GString *shown = g_string_new(NULL);

    for (size_t i = 0; i < G_N_ELEMENTS(items); i++) {
        const char *why = self->item_reasons[items[i]];

        /* Each reason after its length, so no two read the same. */
        g_string_append_printf(shown, "%d%zu:%s", (int)self->item_states[items[i]],
                               why != NULL ? strlen(why) : 0, why != NULL ? why : "");
    }
    if (self->menus_shown != NULL && strcmp(shown->str, self->menus_shown) == 0) {
        g_string_free(shown, TRUE);
        return;
    }
    g_free(self->menus_shown);
    self->menus_shown = g_string_free(shown, FALSE);
    g_menu_remove_all(self->menu_view);
    append_item(self, self->menu_view, _("Use _Exit Node"), "win.use-exit-node", TS_POLICY_EXIT_NODES);
    g_menu_append(self->menu_view, _("Show _Offline Devices"), "win.show-offline");
    g_menu_append(self->menu_view, _("_Mini Window"), "win.mini-window");
    g_menu_remove_all(self->menu_tailnet);
    append_item(self, self->menu_tailnet, _("Open the _Admin Console"), "win.admin-console",
                TS_POLICY_ADMIN_CONSOLE);
    append_item(self, self->menu_tailnet, _("_Log Out…"), "win.logout", TS_POLICY_LOG_OUT);
    g_menu_remove_all(self->tray_state);
    g_menu_append(self->tray_state, _("_Connected"), "win.connected");
    append_item(self, self->tray_state, _("Use _Exit Node"), "win.use-exit-node",
                TS_POLICY_EXIT_NODES);
    if (self->device_label != NULL)
        g_menu_append(self->tray_state, self->device_label, "win.show-this-device");
}

static void set_banner(GtkWidget *banner, const char *text)
{
    adw_banner_set_title(ADW_BANNER(banner), text != NULL ? text : "");
    adw_banner_set_revealed(ADW_BANNER(banner), text != NULL);
}

/* Shows the banner over the list too while the window is too narrow to show the page beside it. */
static void update_sidebar_banner(TsWindow *self)
{
    set_banner(self->sidebar_banner,
               adw_navigation_split_view_get_collapsed(self->split) ? self->banner : NULL);
}

/*
 * Reads the administrator's policy again, and works out how each item shows,
 * by it and by tailscaled's policy as the snapshot shown, if any, read it, and
 * why; then shows it in the menus, the preferences and the banners, which say
 * why everything is locked when the policy can't be used. The actions, the
 * accounts and the pages follow.
 */
static void update_policy(TsWindow *self)
{
    static const ts_prefs no_prefs;
    const ts_daemon_policy *daemon = self->snapshot != NULL ? &self->snapshot->daemon_policy : NULL;
    const ts_prefs *prefs = self->snapshot != NULL ? &self->snapshot->prefs : &no_prefs;

    ts_policy_free(self->policy);
    self->policy = ts_policy_read(ts_policy_file_path());
    for (int i = 0; i < TS_POLICY_N_ITEMS; i++) {
        ts_policy_item item = (ts_policy_item)i;
        const char *key = daemon != NULL ? ts_daemon_policy_sets(daemon, item, prefs) : NULL;

        self->item_states[i] = ts_policy_item_state(&self->policy->policy, daemon, item, prefs);
        g_clear_pointer(&self->item_reasons[i], g_free);
        if (self->item_states[i] == TS_ITEM_LOCKED)
            self->item_reasons[i] = g_strdup(ts_policy_lock_reason(self->policy));
        else if (self->item_states[i] == TS_ITEM_ENFORCED && key != NULL)
            self->item_reasons[i] = ts_policy_enforced_reason(item, key);
    }
    update_menus(self);
    if (self->preferences != NULL)
        ts_preferences_update(self->preferences);
    g_free(self->banner);
    self->banner = ts_policy_banner(self->policy);
    set_banner(self->message_banner, self->banner);
    set_banner(self->content_banner, self->banner);
    update_sidebar_banner(self);
}

const TsPolicy *ts_window_read_policy(TsWindow *self)
{
    update_policy(self);
    update_actions(self);
    update_accounts(self);
    /* The mini window's menus too, shown after a read that worked: see apply_snapshot. */
    if (self->mini != NULL && self->snapshot != NULL)
        ts_mini_window_update(self->mini, self->snapshot);
    return self->policy;
}

GMenuModel *ts_window_get_accounts_menu(TsWindow *self)
{
    return self->accounts_shown != NULL ? G_MENU_MODEL(self->accounts) : NULL;
}

/* The pins of the last read's account, for the sidebar and the mini window's picker alike: not
 * pins_account, which update_pins sets only as the sidebar shows a read, after the mini window has
 * shown it, and never while disconnected. */
ts_pins ts_window_get_pins(TsWindow *self)
{
    ts_pins pins = {NULL, 0};
    char *account = self->snapshot != NULL
                        ? ts_pins_account(&self->snapshot->status, &self->snapshot->prefs)
                        : NULL;

    if (account != NULL) {
        pins.pinned = ts_settings_get_pins(self->settings, account);
        pins.n = g_strv_length((char **)pins.pinned);
        g_free(account);
    }
    return pins;
}

gboolean ts_window_shows_offline(TsWindow *self)
{
    return self->show_offline;
}

/* A notification was clicked: the window in use shows, raised with the click's activation token,
 * which a Wayland desktop needs, else as from the tray; for files received, the full window, at
 * them, in the mini window's place, and for a login needed, the full window, which logs in. */
static void on_notification_clicked(const char *kind, const char *token, gpointer data)
{
    TsWindow *self = data;
    gboolean files = strcmp(kind, "files") == 0;
    const char *watched = g_str_has_prefix(kind, WATCH_KIND) ? kind + strlen(WATCH_KIND) : NULL;
    /* What the mini window doesn't show: the files, logging in, and the devices' pages. */
    gboolean full =
        files || watched != NULL || (strcmp(kind, "connection") == 0 && self->login_told);

    if (full && self->mini_in_use && !self->quitting)
        switch_window(self, FALSE);
    if (token != NULL)
        present(self, token);
    else
        present_from_tray(self);
    if (files) {
        ts_window_show_peer(self, "");
        if (self->page != NULL)
            ts_peer_page_show_received(self->page);
    }
    if (watched != NULL) {
        char *id = g_strdup(watched); /* the notifier's, which may go */

        ts_window_show_peer(self, id);
        g_free(id);
    }
}

/* The window's notifications, as first needed: through the desktop's portal in a Flatpak. */
static void make_notifier(TsWindow *self, GDBusConnection *bus)
{
    if (self->notifier == NULL)
        self->notifier = ts_notifier_new(bus, TS_APP_ID, ts_flatpak_sandboxed(),
                                         on_notification_clicked, self);
}

void ts_window_open_notification(TsWindow *self, const char *kind)
{
    if (self->notifier != NULL)
        ts_notifier_clicked(self->notifier, kind);
    else /* one sent before Tailspin started, as a click starts it */
        on_notification_clicked(kind, NULL, self);
}

static void reading_of(const TsSnapshot *snapshot, ts_reading *r)
{
    r->account =
        ts_notices_account(snapshot->have_profiles ? snapshot->profile.id : NULL, &snapshot->prefs);
    r->status = &snapshot->status;
    r->prefs = &snapshot->prefs;
    r->have_files = snapshot->have_files;
    r->files = snapshot->files;
    r->n_files = snapshot->n_files;
}

/* Whether the desktop says the window's surface is focused. */
static gboolean surface_focused(GdkSurface *surface)
{
    return surface != NULL &&
           (gdk_toplevel_get_state(GDK_TOPLEVEL(surface)) & GDK_TOPLEVEL_STATE_FOCUSED) != 0;
}

/* Set on a window, the full or the mini one, once the desktop has said it's focused, which some
 * never say. */
#define FOCUS_TOLD "tailspin-focus-told"

static void on_surface_state(GdkSurface *surface, GParamSpec *pspec, gpointer data)
{
    (void)pspec;
    if (surface_focused(surface))
        g_object_set_data(G_OBJECT(data), FOCUS_TOLD, GINT_TO_POINTER(TRUE));
}

/* Follows what the desktop says of a window's focus, the full or the mini one, on each surface it
 * has. */
static void on_realize(GtkWidget *widget, gpointer data)
{
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(widget));

    (void)data;
    g_signal_connect_object(surface, "notify::state", G_CALLBACK(on_surface_state), widget, 0);
    on_surface_state(surface, NULL, widget);
}

/*
 * Whether the window in use, the full or the mini one, is active, as it then shows what changes
 * itself, needn't come forward to show a failure, and may set the clipboard: shown, as one hidden
 * in the tray isn't, nor a mini window not made yet, and active, and focused, as the desktop says,
 * once it has said so. GTK before 4.18 keeps a window that hides while it has the focus active
 * (GTK issue 6755), shown again or not, till it has the focus again; the desktop's focused state
 * is read anew as the window's surface changes, but some never say it (X11 with no window manager,
 * or dwm or xmonad, which don't give _NET_WM_STATE_FOCUSED), which leaves it to GTK's. The tests'
 * build can be told whether a shown window is active, "0" or "1", whatever its focus: "1" as GTK
 * before 4.18 has it.
 */
static gboolean window_active(TsWindow *self)
{
    /* Not front, which makes the mini window if it isn't yet. */
    GtkWindow *window = !self->mini_in_use ? GTK_WINDOW(self)
                        : self->mini != NULL ? GTK_WINDOW(self->mini)
                                             : NULL;

    if (window == NULL || !gtk_widget_get_visible(GTK_WIDGET(window)))
        return FALSE;
#ifdef TS_TEST_ACTIVE_ENV
    const char *active = g_getenv(TS_TEST_ACTIVE_ENV);

    if (active != NULL)
        return strcmp(active, "1") == 0;
#endif
    if (g_object_get_data(G_OBJECT(window), FOCUS_TOLD) != NULL &&
        !surface_focused(gtk_native_get_surface(GTK_NATIVE(window))))
        return FALSE;
    return gtk_window_is_active(window);
}

gboolean ts_window_connection_notice(const ts_notices *notices, const char **summary,
                                     const char **body)
{
    if (notices->connected) {
        *summary = _("Tailscale Connected");
        *body = _("Another app, or tailscaled itself, connected this device to its tailnet.");
    } else if (notices->disconnected) {
        *summary = _("Tailscale Disconnected");
        *body = _("Another app, or tailscaled itself, disconnected this device from its tailnet.");
    } else if (notices->login_needed) {
        *summary = _("Tailscale Needs a Login");
        *body = _("This device needs to log in to its tailnet again.");
    } else {
        return FALSE;
    }
    return TRUE;
}

void ts_window_files_notice(const ts_waiting_file *first, size_t n, char **summary, char **body)
{
    if (n == 1) {
        char size[TS_FORMAT_SIZE];

        ts_format_bytes(first->size, size, sizeof size); /* as this device's page has it */
        *summary = g_strdup(_("File Received"));
        *body = g_strdup_printf(_("“%s” (%s) waits on this device's page."), first->name, size);
    } else {
        *summary = g_strdup_printf(ngettext("%zu File Received", "%zu Files Received", n), n);
        /* Translators: a file's name, then how many more came with it. */
        *body = g_strdup_printf(ngettext("“%s” and %zu more wait on this device's page.",
                                         "“%s” and %zu more wait on this device's page.", n - 1),
                                first->name, n - 1);
    }
}

/*
 * Tells in the desktop's notifications what changed from before to after, the fetches shown, that
 * Tailspin didn't change itself (ts_notices_find), while the settings let it and no Tailspin window
 * is active, as one shows it: files received too, but while they're saved as they come, or the
 * administrator's policy hides Taildrop, and they're told while the mini window is the active one
 * too, as it doesn't show them. Only while the application has a bus.
 */
static void notify_changes(TsWindow *self, const TsSnapshot *before, const TsSnapshot *after)
{
    GtkApplication *app = gtk_window_get_application(GTK_WINDOW(self));
    GDBusConnection *bus =
        app != NULL ? g_application_get_dbus_connection(G_APPLICATION(app)) : NULL;
    ts_reading b, a;
    ts_notices n;
    gboolean active = window_active(self);
    const char *connection_summary, *connection_body;

    /* The full window, active, shows it all; the mini window, the connection and a login needed,
     * but not the files. */
    if (before == NULL || bus == NULL || !ts_settings_get_notifications(self->settings) ||
        (active && !self->mini_in_use))
        return;
    reading_of(before, &b);
    reading_of(after, &a);
    ts_notices_find(&b, &a, self->tailspin_changed, &n);
    if (active)
        n.connected = n.disconnected = n.login_needed = false;
    if (!ts_window_tells_of_files(self))
        n.n_received = 0;
    if (!n.connected && !n.disconnected && !n.login_needed && n.n_received == 0)
        return;
    make_notifier(self, bus);
    if (n.connected || n.disconnected || n.login_needed)
        self->login_told = !n.connected && !n.disconnected;
    if (ts_window_connection_notice(&n, &connection_summary, &connection_body))
        ts_notifier_show(self->notifier, "connection", connection_summary, connection_body);
    if (n.n_received > 0) {
        size_t *told = g_new(size_t, a.n_files);
        size_t n_told;
        char *summary, *body;

        /* While one shows already, it tells of these too, with those it told of that still wait. */
        if (!ts_notifier_is_shown(self->notifier, "files"))
            g_ptr_array_set_size(self->files_told, 0);
        n_told = ts_notices_told((const char *const *)self->files_told->pdata,
                                 self->files_told->len, &b, &a, told);
        g_ptr_array_set_size(self->files_told, 0);
        for (size_t i = 0; i < n_told; i++)
            g_ptr_array_add(self->files_told, g_strdup(a.files[told[i]].name));
        ts_window_files_notice(&a.files[told[0]], n_told, &summary, &body);
        ts_notifier_show(self->notifier, "files", summary, body);
        g_free(told);
        g_free(body);
        g_free(summary);
    }
}

static void read_parts(TsWindow *self, unsigned reads);
static void read_soon(TsWindow *self, unsigned reads, gboolean spaced);

static gboolean on_watch_due(gpointer data)
{
    TsWindow *self = data;

    self->watch_due_id = 0;
    read_parts(self, 0); /* the status, which tells the change, if it lasted */
    return G_SOURCE_REMOVE;
}

/* Reads tailscaled's status again once the soonest change awaited of the devices watched has
 * lasted its time in full, as reads that follow tailscaled's event stream come only as it says
 * something changed. */
static void schedule_watch_due(TsWindow *self)
{
    gint64 due = ts_watcher_due(self->watcher, (gint64)TS_WATCH_HOLD_SECONDS * G_USEC_PER_SEC,
                                (gint64)TS_WATCH_IDLE_HOLD_SECONDS * G_USEC_PER_SEC);
    gint64 wait_ms;

    g_clear_handle_id(&self->watch_due_id, g_source_remove);
    if (due == G_MAXINT64)
        return;
    wait_ms = (due - g_get_monotonic_time() + 999) / 1000;
    self->watch_due_id = g_timeout_add((guint)CLAMP(wait_ms, 0, (gint64)G_MAXUINT), on_watch_due,
                                       self);
}

/*
 * Follows the devices watched on the account a fetch read, and tells what changed of them in the
 * desktop's notifications, while the settings let it, and the full window isn't active, as it
 * shows them; the mini window doesn't. A fetch that failed, or that doesn't show the devices as they
 * are (ts_watch_shows), as while this device is disconnected, drops the changes awaited. Only
 * while the application has a bus.
 */
static void watch_devices(TsWindow *self, const TsSnapshot *snapshot)
{
    GtkApplication *app = gtk_window_get_application(GTK_WINDOW(self));
    GDBusConnection *bus =
        app != NULL ? g_application_get_dbus_connection(G_APPLICATION(app)) : NULL;
    char *account = snapshot->ok ? ts_pins_account(&snapshot->status, &snapshot->prefs) : NULL;
    GPtrArray *notices;

    if (account == NULL) {
        ts_watcher_pause(self->watcher);
        schedule_watch_due(self);
        return;
    }
    notices = ts_watcher_read(self->watcher, account, &snapshot->status,
                              ts_settings_get_watched(self->settings, account),
                              g_get_monotonic_time(),
                              TS_WATCH_HOLD_SECONDS * G_USEC_PER_SEC - WATCH_SLACK_US,
                              (gint64)TS_WATCH_IDLE_HOLD_SECONDS * G_USEC_PER_SEC - WATCH_SLACK_US);
    schedule_watch_due(self);
    if (notices->len > 0 && bus != NULL && ts_settings_get_notifications(self->settings) &&
        (self->mini_in_use || !window_active(self))) {
        make_notifier(self, bus);
        for (guint i = 0; i < notices->len; i++) {
            TsWatchNotice *notice = g_ptr_array_index(notices, i);
            char *kind = g_strconcat(WATCH_KIND, notice->id, NULL);

            ts_notifier_show(self->notifier, kind, notice->summary, notice->body);
            g_free(kind);
        }
    }
    g_ptr_array_unref(notices);
    g_free(account);
}

/* Shows what a fetch found; takes the snapshot. */
static void apply_snapshot(TsWindow *self, TsSnapshot *snapshot)
{
    const ts_status *status;
    gboolean switched;

    if (snapshot->ok)
        notify_changes(self, self->snapshot, snapshot);
    watch_devices(self, snapshot);
    self->tailspin_changed = FALSE;
    g_clear_pointer(&self->snapshot, ts_snapshot_free);
    /* Fetches are only shown once every change is answered, so this one shows
     * what a logout or an account switch did. */
    self->logout_pending = FALSE;
    self->switch_pending = FALSE;
    g_clear_pointer(&self->fetch_error, g_free);
    if (!snapshot->ok) {
        const char *hint = ts_flatpak_unreachable_hint(&self->addr);
        char *text = hint != NULL ? g_strconcat(snapshot->error, "\n\n", hint, NULL)
                                  : g_strdup(snapshot->error);

        show_message(self, "network-offline-symbolic", _("Can't Reach Tailscale"), text, FALSE,
                     FALSE);
        g_free(text);
        set_switches(self, FALSE, FALSE);
        update_policy(self);
        update_actions(self);
        update_accounts(self);
        update_tray(self, snapshot);
        if (self->mini != NULL)
            ts_mini_window_update(self->mini, snapshot);
        if (self->files != NULL)
            ts_files_update(self->files, snapshot);
        /* Kept for the About window's troubleshooting text. */
        self->fetch_error = g_steal_pointer(&snapshot->error);
        ts_snapshot_free(snapshot);
        return;
    }
    self->snapshot = snapshot;
    /* tailscaled 1.74 and newer say nothing on their event stream as the tailnet's policy comes to
     * let this device share folders, or stops, while it shares none: the shares are read again as
     * the drive:share attribute in the status changes. */
    if ((snapshot->reads & TS_READ_DRIVE) != 0)
        self->drive_shareable = ts_status_self_has_cap(&snapshot->status, TS_DRIVE_SHARE_ATTR);
    else if (ts_status_self_has_cap(&snapshot->status, TS_DRIVE_SHARE_ATTR) !=
             self->drive_shareable)
        read_soon(self, TS_READ_DRIVE, FALSE);
    if (snapshot->asked_suggestion)
        ts_suggestion_asked_set(&self->suggestion_asked, &snapshot->status, &snapshot->suggestion,
                                g_get_monotonic_time());
    status = &snapshot->status;
    update_policy(self);
    /* Another account, however it came: the last network check measured its tailnet's DERP servers,
     * which this one's may not be. Not a node without an ID, as before a netmap. */
    if (status->have_self && status->self.id[0] != '\0' &&
        g_strcmp0(self->self_node, status->self.id) != 0) {
        g_free(self->self_node);
        self->self_node = g_strdup(status->self.id);
        self->node_changes++;
        g_clear_pointer(&self->netcheck, ts_netcheck_free);
    }
    /* Whether this is the first fetch read since a switch; one that failed
     * left that to this one, for the dialog below. */
    switched = self->switched;
    self->switched = FALSE;
    set_switches(self, snapshot->prefs.want_running, TRUE);
    update_actions(self);
    update_accounts(self);
    update_tray(self, snapshot);
    if (self->mini != NULL)
        ts_mini_window_update(self->mini, snapshot);
    check_login(self);

    switch (status->backend_state) {
    case TS_BACKEND_RUNNING:
        if (status->have_self)
            show_peers(self);
        else
            show_message(self, "network-vpn-acquiring-symbolic", _("Connecting"),
                         _("Waiting for this device's details."), TRUE, FALSE);
        break;
    case TS_BACKEND_STARTING:
        show_message(self, "network-vpn-acquiring-symbolic", _("Connecting"),
                     _("Tailscale is connecting to your tailnet."), TRUE, FALSE);
        break;
    case TS_BACKEND_STOPPED:
        show_message(self, "network-vpn-disabled-symbolic", _("Disconnected"),
                     _("Turn on the switch at the top to connect to your tailnet."), FALSE,
                     FALSE);
        break;
    case TS_BACKEND_NEEDS_LOGIN:
        show_login(self);
        break;
    case TS_BACKEND_NEEDS_MACHINE_AUTH:
        show_message(self, "dialog-password-symbolic", _("Waiting for Approval"),
                     _("An admin of your tailnet has to approve this device before it can connect."),
                     FALSE, FALSE);
        break;
    case TS_BACKEND_NO_STATE:
    case TS_BACKEND_UNKNOWN:
    default:
        show_message(self, "network-vpn-acquiring-symbolic", _("Starting"),
                     _("Waiting for tailscaled to start."), TRUE, FALSE);
        break;
    }
    if (self->files != NULL)
        ts_files_update(self->files, snapshot);
    /* A switch loads the other account's settings, its operator among them. If
     * they don't name the user, tailscaled now hides the accounts, and the
     * menu with them, so say why, and how to switch from Tailspin again. */
    if (switched && snapshot->profiles_refused)
        show_operator_dialog(self, TS_NOT_OPERATOR_HEADING,
                             _("This account's settings don't name you Tailscale's operator, so "
                               "Tailspin can't change them or switch accounts while it's in use. "
                               "To make your user its operator, run this command in a terminal:"));
}

/*
 * Samples the traffic of the devices a read that worked lists, prefs being the ones it goes with.
 * A read of another account than the one sampled forgets every device first, the page's graph's
 * too, as its devices can have the other's IDs, where control servers such as Headscale number
 * their devices from 1; a read that names no account, as before a network map, forgets none, so
 * that a restart keeps the hour. A sample memory can't hold is lost.
 */
static void sample_traffic(TsWindow *self, const TsSnapshot *snapshot, const ts_prefs *prefs)
{
    char *account = ts_pins_account(&snapshot->status, prefs);

    if (account != NULL && g_strcmp0(account, self->traffic_account) != 0) {
        ts_traffic_keep(self->traffic, NULL, 0);
        ts_peer_page_forget_traffic(self->page);
        g_free(self->traffic_account);
        self->traffic_account = account;
    } else {
        g_free(account);
    }
    ts_traffic_read_status(self->traffic, &snapshot->status,
                           self->traffic_clock != NULL
                               ? self->traffic_clock(self->traffic_clock_data)
                               : snapshot->read_at);
}

static void on_fetched(GObject *source, GAsyncResult *result, gpointer data)
{
    TsSnapshot *snapshot = ts_client_fetch_finish(result);
    TsWindow *self;
    gboolean stale, dropped;

    if (snapshot == NULL) /* cancelled: the window is closing */
        return;
    self = TS_WINDOW(source);
    self->fetching = FALSE;
    /* A fetch begun before an edit was sent or answered may predate the edit.
     * The refresh each edit's answer asks for shows the result instead. So does one that would
     * keep a part a message of the event stream said changed since it began, which would show a
     * mix of before and after, such as one account's prefs with another's status: the read the
     * message called for comes soon, and reads what this one read again. The exit node
     * recommended is asked for only as it's due, and kept between. */
    stale = (self->stale_reads & ~snapshot->reads & ~(unsigned)TS_READ_SUGGESTION) != 0;
    dropped = self->edits_pending > 0 || GPOINTER_TO_UINT(data) != self->edit_changes || stale;
    /* A read of some parts goes with the snapshot shown, which has the rest, and its prefs; one
     * dropped samples the traffic too: its counters were as it read them all the same. */
    if (snapshot->ok && self->traffic != NULL)
        sample_traffic(self, snapshot,
                       (snapshot->reads & TS_READ_PREFS) != 0 || self->snapshot == NULL
                           ? &snapshot->prefs
                           : &self->snapshot->prefs);
    /* tailscaled answers again: its event stream may be there too. */
    if (snapshot->ok && self->fetch_error != NULL && self->bus != NULL && !self->live)
        ts_bus_retry(self->bus);
    if (dropped) {
        if (stale)
            read_soon(self, snapshot->reads, FALSE);
        ts_snapshot_free(snapshot);
    } else {
        if (self->snapshot != NULL)
            ts_snapshot_keep_unread(snapshot, self->snapshot);
        self->shown_changes = GPOINTER_TO_UINT(data);
        apply_snapshot(self, snapshot);
        g_signal_emit(self, updated_signal, 0);
    }
    schedule_poll(self, FALSE);
    if (self->fetch_again) {
        unsigned reads = self->again_reads;

        self->fetch_again = FALSE;
        self->again_reads = 0;
        read_parts(self, reads);
    }
}

/* Whether Refresh Every's seconds have gone by since a read began at then, or nearly, as a read
 * just before the poll's time reads what it would. */
static gboolean refresh_due(TsWindow *self, gint64 then, gint64 now)
{
    return now - then >= (gint64)ts_settings_get_refresh_seconds(self->settings) * G_USEC_PER_SEC -
                             TS_IPNBUS_SLACK_US;
}

/*
 * Reads tailscaled's status, and the other parts reads names (TS_READ_*), keeping the rest from
 * the snapshot shown: everything without one, or while the event stream is down, as no message
 * says what changed meanwhile, or once TS_IPNBUS_FULL_READ_US has gone by since it was read while
 * the stream is up, or would before the poll's next read; what the stream doesn't carry, once
 * Refresh Every's seconds have; and what the stream's messages called for that's still to be read.
 * A read under way reads again once it ends.
 */
static void read_parts(TsWindow *self, unsigned reads)
{
    gint64 now = g_get_monotonic_time();
    gint64 refresh_us = (gint64)ts_settings_get_refresh_seconds(self->settings) * G_USEC_PER_SEC;
    unsigned unstreamed = ts_ipnbus_unstreamed_reads(self->policy_streamed);

    if (self->fetching) {
        self->fetch_again = TRUE;
        self->again_reads |= reads;
        return;
    }
    if (self->soon_id != 0) {
        g_clear_handle_id(&self->soon_id, g_source_remove);
        reads |= self->soon_reads;
        if (self->soon_devices)
            self->devices_read_at = now;
        self->soon_reads = 0;
        self->soon_devices = FALSE;
    }
    if (self->snapshot == NULL || !self->live || ts_ipnbus_read_all(self->full_at, now, 0))
        reads = TS_READ_ALL;
    else if (refresh_due(self, self->unstreamed_at, now))
        reads |= unstreamed;
    /* A read of what the stream doesn't carry, which the poll's next comes Refresh Every after,
     * reads everything too if the minute would go by before that, so that everything is read
     * within the minute. */
    if ((reads & unstreamed) == unstreamed && ts_ipnbus_read_all(self->full_at, now, refresh_us))
        reads = TS_READ_ALL;
    if (reads == TS_READ_ALL)
        self->full_at = now;
    if ((reads & unstreamed) == unstreamed) {
        self->unstreamed_at = now;
        if (self->poll_id != 0) /* not once the window has left the application */
            schedule_poll(self, TRUE);
    }
    self->stale_reads = 0;
    /* The window asks which exit node tailscaled recommends only as often as it may have changed:
     * each answer can cost a line in tailscaled's log. */
    if ((reads & TS_READ_SUGGESTION) != 0 && self->snapshot != NULL &&
        !ts_suggestion_due(&self->suggestion_asked, &self->snapshot->status,
                           &self->snapshot->suggestion, now))
        reads &= ~(unsigned)TS_READ_SUGGESTION;
    self->fetching = TRUE;
    ts_client_fetch_some_async(&self->addr, reads, self, self->cancellable, on_fetched,
                               GUINT_TO_POINTER(self->edit_changes));
}

static void ts_window_refresh(TsWindow *self)
{
    read_parts(self, TS_READ_ALL);
}

void ts_window_changed(TsWindow *self)
{
    self->edit_changes++;
    ts_window_refresh(self);
}

/* While tailscaled's event stream is up, the poll reads only what the stream doesn't say as it
 * changes (ts_ipnbus_unstreamed_reads), with the status, which has each device's connection and
 * traffic, as each read of those starts the poll's count again (schedule_poll); while the stream
 * is down, or a login link is awaited, or the last read failed, everything. */
static gboolean on_poll(gpointer data)
{
    TsWindow *self = data;

    if (!self->live || self->login_pending || self->snapshot == NULL)
        ts_window_refresh(self);
    else if (refresh_due(self, self->unstreamed_at, g_get_monotonic_time()))
        read_parts(self, 0);
    return G_SOURCE_CONTINUE;
}

static gboolean on_read_soon(gpointer data)
{
    TsWindow *self = data;
    unsigned reads = self->soon_reads;

    self->soon_id = 0;
    self->soon_reads = 0;
    if (self->soon_devices)
        self->devices_read_at = g_get_monotonic_time();
    self->soon_devices = FALSE;
    read_parts(self, reads);
    return G_SOURCE_REMOVE;
}

/* Reads the status, and the parts reads names, soon; or, for messages of devices alone (spaced,
 * ts_notify_spaced), once Refresh Every's seconds have gone by since the last read such messages
 * called for began, those that come meanwhile read together then, so that devices that change all
 * the time are read no more often than the poll would read them. A read that begins first reads
 * these too. */
static void read_soon(TsWindow *self, unsigned reads, gboolean spaced)
{
    gint64 now = g_get_monotonic_time();
    gint64 when = now + READ_SOON_MS * 1000;

    if (spaced && self->devices_read_at != 0)
        when = MAX(when, self->devices_read_at +
                             (gint64)ts_settings_get_refresh_seconds(self->settings) *
                                 G_USEC_PER_SEC);
    self->soon_reads |= reads;
    self->soon_devices |= spaced;
    if (self->soon_id != 0 && self->soon_when <= when)
        return;
    g_clear_handle_id(&self->soon_id, g_source_remove);
    self->soon_when = when;
    self->soon_id = g_timeout_add((guint)((when - now + 999) / 1000), on_read_soon, self);
}

/* Each message of tailscaled's event stream: what it says changed is read soon (read_soon). */
static void on_bus_notified(const ts_notify *notify, gpointer data)
{
    TsWindow *self = data;
    const TsSnapshot *shown = self->snapshot;
    unsigned tells = notify->tells;
    gboolean spaced;
    unsigned reads;

    if ((tells & TS_NOTIFY_POLICY) != 0)
        self->policy_streamed = TRUE;
    /* Files said to wait, as every message says while they do, are news only while none shows. */
    if ((tells & TS_NOTIFY_FILES_WAITING) != 0 && shown != NULL && shown->have_files &&
        shown->n_files == 0)
        tells |= TS_NOTIFY_FILES;
    /* tailscaled recommends another exit node: it's asked, though it was asked lately; one the
     * window has, as tailscaled says as it answers the window's own question, is no news. */
    if ((tells & TS_NOTIFY_SUGGESTION) != 0) {
        if (shown != NULL && g_strcmp0(shown->suggestion.id, notify->suggested) == 0)
            tells &= ~(unsigned)TS_NOTIFY_SUGGESTION;
        else
            ts_suggestion_asked_clear(&self->suggestion_asked);
    }
    spaced = ts_notify_spaced(tells);
    if (!ts_notify_reads(tells, &reads))
        return;
    if (self->fetching)
        self->stale_reads |= reads;
    read_soon(self, reads, spaced);
}

/* The stream came up, its first message, which says tailscaled's state, read as it comes; or it
 * went down, or couldn't come up: the window reads everything then, and as often as the settings
 * say, till it's up again. */
static void on_bus_changed(gboolean up, const char *why, gpointer data)
{
    TsWindow *self = data;
    gboolean was_live = self->live;

    self->live = up;
    if (up) {
        self->policy_streamed = FALSE; /* till its first message says otherwise */
        g_clear_pointer(&self->live_error, g_free);
    } else {
        g_free(self->live_error);
        self->live_error = g_strdup(why);
    }
    if (self->preferences != NULL)
        ts_preferences_update(self->preferences);
    if (was_live && !up)
        ts_window_refresh(self);
}

gboolean ts_window_is_live(TsWindow *self, const char **why)
{
    if (why != NULL)
        *why = self->live ? NULL : self->live_error;
    return self->live;
}

/* Reads tailscaled's state every second while a login link is awaited, else as often as the
 * settings say; a poll that far apart already goes on, unless again, as a read of what tailscaled's
 * event stream doesn't carry has just begun, which the poll counts from. */
static void schedule_poll(TsWindow *self, gboolean again)
{
    guint seconds =
        self->login_pending ? LOGIN_POLL_SECONDS : ts_settings_get_refresh_seconds(self->settings);

    if (self->poll_id != 0 && self->poll_seconds == seconds && !again)
        return;
    g_clear_handle_id(&self->poll_id, g_source_remove);
    self->poll_seconds = seconds;
    self->poll_id = g_timeout_add_seconds(seconds, on_poll, self);
}

static void on_refresh_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    TsWindow *self = data;

    (void)action;
    (void)parameter;
    /* Asked to, it asks which exit node tailscaled recommends too, though it asked lately. */
    ts_suggestion_asked_clear(&self->suggestion_asked);
    ts_window_refresh(self);
}

static void on_search_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    TsWindow *self = data;

    (void)action;
    (void)parameter;
    if (self->mini_in_use) /* as with its shortcut there */
        switch_window(self, FALSE);
    adw_navigation_split_view_set_show_content(self->split, FALSE);
    gtk_search_bar_set_search_mode(self->search_bar, TRUE);
    gtk_widget_grab_focus(self->search_entry);
}

/* Says in a toast what didn't happen, and why: error, which it frees. */
static void toast_error(TsWindow *self, const char *what, GError *error)
{
    char *text = g_strdup_printf(_("%s: %s"), what, error->message);

    ts_window_toast(self, text);
    g_free(text);
    g_error_free(error);
}

/* Shows or hides the devices offline. */
static void show_offline(TsWindow *self, gboolean shown)
{
    self->show_offline = shown;
    gtk_label_set_text(GTK_LABEL(self->placeholder),
                       shown ? _("No matching devices or services")
                             : _("No matching devices or services. Offline devices are hidden."));
    count_group_rows(self);
    gtk_list_box_invalidate_filter(self->sidebar);
    sync_rows(self);
}

static void on_show_offline_changed(GSimpleAction *action, GVariant *value, gpointer data)
{
    TsWindow *self = data;
    GError *error = NULL;

    g_simple_action_set_state(action, value);
    show_offline(self, g_variant_get_boolean(value));
    if (!ts_settings_set_show_offline(self->settings, self->show_offline, &error))
        toast_error(self, _("Couldn't keep the setting"), error);
}

/* Pins the device or service shown to the top of its section, or of its group's devices online or
 * offline, or unpins it. The action's state also changes from elsewhere, such as over D-Bus, where
 * GTK exports the window's actions, and not only while it's enabled. */
static void on_pin_changed(GSimpleAction *action, GVariant *value, gpointer data)
{
    TsWindow *self = data;
    gboolean pinned = g_variant_get_boolean(value);
    const char *id;
    GError *error = NULL;

    if (!g_action_get_enabled(G_ACTION(action)) || !shown_pin(self, &id))
        return;
    if (!ts_settings_set_pinned(self->settings, self->pins_account, id, pinned, &error))
        toast_error(self, pinned ? _("Couldn't pin it") : _("Couldn't unpin it"), error);
    update_sidebar(self);
    update_pin(self);
}

static void on_admin_console_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    TsWindow *self = data;
    const char *url = self->snapshot != NULL ? ts_prefs_admin_console_url(&self->snapshot->prefs)
                                             : NULL;

    (void)action;
    (void)parameter;
    if (url != NULL && allowed(self, TS_POLICY_ADMIN_CONSOLE, _("Couldn't open the admin console")))
        open_web_page(self, url, _("Couldn't open the admin console"));
}

static void on_logout_response(AdwAlertDialog *dialog, const char *response, gpointer data)
{
    TsWindow *self = data;
    const char *account = g_object_get_data(G_OBJECT(dialog), "account");
    const TsSnapshot *snapshot = self->snapshot;

    if (strcmp(response, "logout") != 0 || self->logout_pending || self->switch_pending ||
        !allowed(self, TS_POLICY_LOG_OUT, _("Didn't log out"))) /* locked while the dialog was open */
        return;
    /* Another client may have begun a logout, or switched accounts, while the
     * dialog was open; it spoke of the account current when it opened, and a
     * logout ends whichever is current. */
    if (snapshot == NULL || !ts_can_log_out(snapshot->status.backend_state, &snapshot->prefs) ||
        !ts_account_is_current(account, snapshot->have_profiles ? &snapshot->profile : NULL)) {
        ts_window_toast(self, _("Didn't log out: Tailscale's state changed meanwhile."));
        return;
    }
    self->logout_pending = TRUE;
    /* A login asked for before can't finish once tailscaled has logged out. */
    self->login_pending = FALSE;
    update_actions(self);
    /* Fetches are dropped until the answer, which a fetch then shows. */
    show_message(self, "system-log-out-symbolic", _("Logging Out"),
                 _("Waiting for tailscaled to log this device out."), TRUE, FALSE);
    /* tailscaled takes a closed connection as cancelling the logout, which it
     * can't try again until it restarts. So closing the window only hides it
     * until the answer (see on_close_request), which keeps Tailspin running,
     * as quitting only closes windows. Starting Tailspin meanwhile with the
     * same address shows this window again; one given another address for this
     * tailscaled runs apart, and ts_can_log_out keeps it from logging out too. */
    self->logout_sent = TRUE;
    self->tailspin_changed = TRUE;
    send_change(self, "POST", "/localapi/v0/logout", NULL, LOGOUT_TIMEOUT_MS, on_logout_sent, NULL);
}

/* Whether tailscaled showed a saved profile other than the current one. */
static gboolean has_other_accounts(const TsSnapshot *snapshot)
{
    for (size_t i = 0; snapshot->have_profiles && i < snapshot->n_profiles; i++) {
        if (strcmp(snapshot->profiles[i].id, snapshot->profile.id) != 0)
            return TRUE;
    }
    return FALSE;
}

/*
 * What logging out does. tailscaled deletes this device's profile as it logs
 * out, so every setting goes back to its default, the operator and the
 * control server too, and switches to a new profile, not to another account.
 */
static char *logout_body(const TsSnapshot *snapshot)
{
    const ts_prefs *prefs = &snapshot->prefs;
    gboolean others = has_other_accounts(snapshot);
    GString *body = g_string_new(_("This device will leave your tailnet, and Tailscale will reset "
                                   "its settings on this device."));

    if (strcmp(prefs->operator_user, g_get_user_name()) == 0) {
        char *command = ts_operator_command(prefs->operator_user);

        g_string_append_printf(body,
                               /* Translators: after a sentence, with its space; %s is a command. */
                               others ? _(" That makes you no longer Tailscale's operator, so "
                                          "before logging in again or switching accounts from "
                                          "Tailspin, run %s again.")
                                      /* Translators: as the sentence above. */
                                      : _(" That makes you no longer Tailscale's operator, so "
                                          "before logging in again from Tailspin, run %s again."),
                               command);
        g_free(command);
    }
    if (ts_prefs_admin_console_url(prefs) == NULL)
        g_string_append_printf(body,
                               /* Translators: after a sentence, with its space; %s is a URL. */
                               _(" Logging in again from Tailspin will use Tailscale's control "
                                 "server, not %s."),
                               prefs->control_url);
    if (others)
        g_string_append(body, _(" Your other accounts stay on this device."));
    return g_string_free(body, FALSE);
}

static void on_logout_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    TsWindow *self = data;
    AdwDialog *dialog;
    char *body;

    (void)action;
    (void)parameter;
    if (self->snapshot == NULL || !allowed(self, TS_POLICY_LOG_OUT, _("Couldn't log out")))
        return;
    dialog = adw_alert_dialog_new(_("Log Out?"), NULL);
    body = logout_body(self->snapshot);
    adw_alert_dialog_set_body(ADW_ALERT_DIALOG(dialog), body); /* plain text, not markup */
    g_free(body);
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", _("_Cancel"), "logout",
                                   _("_Log Out"), NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "logout",
                                             ADW_RESPONSE_DESTRUCTIVE);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "cancel");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
    if (self->snapshot->have_profiles)
        g_object_set_data_full(G_OBJECT(dialog), "account", g_strdup(self->snapshot->profile.id),
                               g_free);
    g_signal_connect_object(dialog, "response", G_CALLBACK(on_logout_response), self, 0);
    ts_window_present_dialog(self, dialog);
}

/* Whether tailscaled showed a saved profile with this ID. */
static gboolean has_account(const TsSnapshot *snapshot, const char *id)
{
    for (size_t i = 0; snapshot->have_profiles && i < snapshot->n_profiles; i++) {
        if (strcmp(snapshot->profiles[i].id, id) == 0)
            return TRUE;
    }
    return FALSE;
}

/*
 * Switches to the account picked in the menu. The action's state also changes
 * from elsewhere, such as over D-Bus, where GTK exports the window's actions,
 * and not only while it's enabled, so the account must be one tailscaled showed.
 */
static void on_account_changed(GSimpleAction *action, GVariant *value, gpointer data)
{
    TsWindow *self = data;
    const char *id = g_variant_get_string(value, NULL);

    (void)action;
    if (self->snapshot == NULL || self->logout_pending || self->switch_pending ||
        !has_account(self->snapshot, id) || strcmp(id, self->snapshot->profile.id) == 0)
        return;
    ts_actions_run(self->actions, TS_ACTION_SWITCH_ACCOUNT, id, NULL, NULL);
}

/*
 * One of the actions starts, whoever asked for it: until it ends, it's counted
 * as a change, so fetches begun before its answer are dropped, as for the
 * window's own (see send_change).
 */
static void on_action_started(TsActions *actions, int action, GVariant *platform_data,
                              gpointer data)
{
    TsWindow *self = data;

    (void)actions;
    (void)action;
    (void)platform_data;
    self->action_running = TRUE; /* the actions run one at a time: "done" ends this one */
    change_sent(self);
}

/* An action's change goes to tailscaled: counted from now if the window was made after the
 * action started. While an account switch waits, the device pages are hidden, and the connect
 * switches are off limits, as a change would apply to whichever account is current when it
 * arrives. */
static void on_action_sent(TsActions *actions, int action, gpointer data)
{
    TsWindow *self = data;

    (void)actions;
    if (!self->action_running) {
        self->action_running = TRUE;
        change_sent(self);
    }
    if (action == TS_ACTION_CONNECT || action == TS_ACTION_DISCONNECT ||
        action == TS_ACTION_SWITCH_ACCOUNT)
        self->tailspin_changed = TRUE;
    if (action != TS_ACTION_SWITCH_ACCOUNT)
        return;
    self->switch_pending = TRUE;
    /* A login asked for before can't finish under another account. */
    self->login_pending = FALSE;
    update_actions(self);
    show_message(self, "system-switch-user-symbolic", _("Switching Accounts"),
                 _("Waiting for tailscaled to switch accounts."), TRUE, FALSE);
    set_switches(self, self->snapshot != NULL && self->snapshot->prefs.want_running, FALSE);
}

/*
 * An action ended, whoever asked for it. If it failed, the window says why, as
 * for a change from its menus, but not for one who says why itself, as the
 * command line does. Once a change it counted is answered, it fetches again; one
 * sent before the window was made isn't counted, but ends its fetches begun
 * before, all the same. The next fetch shows where a switch left tailscaled:
 * see apply_snapshot. A failure may come after the switch, as tailscaled
 * answers 500 when starting the other account fails, or when the answer
 * itself times out.
 */
static void on_action_done(TsActions *actions, int action, gboolean sent, const GError *error,
                           GVariant *platform_data, gpointer data)
{
    TsWindow *self = data;
    gboolean reported = FALSE, ruled = FALSE;

    (void)actions;
    if (platform_data != NULL) {
        g_variant_lookup(platform_data, "reports-failures", "b", &reported);
        /* A network's rule, which the window tells of as the networks say: see on_network_ruled. */
        g_variant_lookup(platform_data, "network-rule", "b", &ruled);
    }
    if (sent && action == TS_ACTION_SWITCH_ACCOUNT)
        self->switched = TRUE;
    if (error != NULL && !reported && !ruled) {
        if (g_error_matches(error, TS_ACTIONS_ERROR, TS_ACTIONS_ERROR_NOT_OPERATOR)) {
            show_permission_dialog(self);
        } else {
            reveal(self);
            ts_window_toast(self, error->message);
        }
    }
    if (self->action_running) {
        self->action_running = FALSE;
        change_answered(self);
    } else {
        ts_window_changed(self);
    }
}

/*
 * tailscaled starts a new account with the default settings, which name no
 * operator, so only root may log in to it, and Tailspin can't add one. The
 * tailscale command, run as root, can, and make the user its operator. It
 * logs in to Tailscale's control server unless told another, so it's told the
 * account in use's when that isn't Tailscale's.
 */
static void on_add_account_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    TsWindow *self = data;
    const ts_prefs *prefs = self->snapshot != NULL ? &self->snapshot->prefs : NULL;
    const char *server =
        prefs != NULL && ts_prefs_admin_console_url(prefs) == NULL ? prefs->control_url : NULL;
    AdwDialog *dialog;
    char *command;

    (void)action;
    (void)parameter;
    reveal(self); /* picked in the tray's menu */
    if (!allowed(self, TS_POLICY_ACCOUNTS, _("Couldn't add an account")))
        return;
    dialog = adw_alert_dialog_new(TS_ADD_ACCOUNT_HEADING, NULL);
    command = ts_add_account_command(g_get_user_name(), server);
    adw_alert_dialog_set_body(
        ADW_ALERT_DIALOG(dialog),
        server == NULL
            ? _("Tailscale starts a new account with the default settings, which name no "
                "operator, so Tailspin can't log in to one. To add an account and stay its "
                "operator, log in to it with this command in a terminal; this device then "
                "switches to it:")
            : _("Tailscale starts a new account with the default settings, which name no "
                "operator, so Tailspin can't log in to one. To add an account on the control "
                "server this one uses and stay its operator, log in to it with this command in "
                "a terminal, or leave out --login-server for Tailscale's; this device then "
                "switches to it:"));
    adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(dialog), command_label(command));
    adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "close", _("_Close"));
    adw_dialog_present(dialog, GTK_WIDGET(front(self)));
    g_free(command);
}

void ts_window_present(TsWindow *self)
{
    present(self, NULL);
}

/* Open Tailspin, in the tray's menu, and the mini window's button: the full window, in place of the
 * mini window. */
static void on_present_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    (void)action;
    (void)parameter;
    switch_window(data, FALSE);
}

static void on_mini_window_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    (void)action;
    (void)parameter;
    switch_window(data, TRUE);
}

void ts_window_present_mini(TsWindow *self)
{
    switch_window(self, TRUE);
}

void ts_window_present_full(TsWindow *self)
{
    switch_window(self, FALSE);
}

TsMiniWindow *ts_window_get_mini(TsWindow *self)
{
    return self->mini;
}

/*
 * Uses the exit node picked in the mini window, or stops using one. The
 * action's state also changes from elsewhere, such as over D-Bus, where GTK
 * exports the window's actions, and not only while it's enabled; the actions
 * use only a device that offers an exit node.
 */
static void on_exit_node_changed(GSimpleAction *action, GVariant *value, gpointer data)
{
    TsWindow *self = data;
    const char *id = g_variant_get_string(value, NULL);

    if (g_action_get_enabled(G_ACTION(action)) && strcmp(id, ts_exit_node_choice(self->snapshot)) != 0)
        ts_window_use_exit_node(self, id);
}

/* The tray's menu connects or disconnects, as the switches do. The action's
 * state also changes from elsewhere, such as over D-Bus, where GTK exports the
 * window's actions, and not only while it's enabled. */
static void on_connected_changed(GSimpleAction *action, GVariant *value, gpointer data)
{
    if (g_action_get_enabled(G_ACTION(action)))
        set_connected(data, g_variant_get_boolean(value));
}

/* Use Exit Node, in the main menu and the tray's: turns the exit node off,
 * which tailscaled then remembers, or back on, the one it remembers or else
 * the one it recommends; the next fetch shows which is in use. */
static void on_use_exit_node_changed(GSimpleAction *action, GVariant *value, gpointer data)
{
    TsWindow *self = data;
    gboolean use = g_variant_get_boolean(value);

    if (!g_action_get_enabled(G_ACTION(action)))
        return;
    g_simple_action_set_state(action, value);
    ts_actions_run(self->actions, use ? TS_ACTION_USE_EXIT_NODE : TS_ACTION_STOP_USING_EXIT_NODE,
                   NULL, NULL, NULL);
}

static void copy_address(TsWindow *self)
{
    const char *address = ts_tray_device_address(self->snapshot);
    char *text;

    g_clear_handle_id(&self->copy_timeout, g_source_remove);
    if (address == NULL)
        return;
    gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(self)), address);
    text = g_strdup_printf(_("Copied %s"), address);
    ts_window_toast(self, text);
    g_free(text);
}

static gboolean on_copy_timeout(gpointer data)
{
    TsWindow *self = data;

    self->copy_timeout = 0;
    return G_SOURCE_REMOVE;
}

static void on_copy_address_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    (void)action;
    (void)parameter;
    copy_address(data);
}

/* An event came to this window or the mini window, before GTK has it: the focus coming, which GDK
 * tells though GTK before 4.18 may have kept the window active all along (see window_active), lets
 * This Device copy the address it waits to copy. */
static gboolean on_window_event(GtkEventControllerLegacy *controller, GdkEvent *event,
                                gpointer data)
{
    TsWindow *self = data;

    (void)controller;
    if (self->copy_timeout != 0 && gdk_event_get_event_type(event) == GDK_FOCUS_CHANGE &&
        gdk_focus_event_get_in(event))
        copy_address(self);
    return GDK_EVENT_PROPAGATE;
}

/* Has window, this one or the mini one, tell self of each event that comes to it, before GTK has
 * it: see on_window_event. */
static void follow_events(TsWindow *self, GtkWidget *window)
{
    GtkEventController *controller = gtk_event_controller_legacy_new();

    gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
    g_signal_connect_object(controller, "event", G_CALLBACK(on_window_event), self, 0);
    gtk_widget_add_controller(window, controller);
}

/*
 * The tray menu's This Device: shows the window in use, the full one on this
 * device's page while it shows the devices, and copies this device's address,
 * which the mini window shows too. A Wayland desktop
 * lets only the app that has the focus set the clipboard, which an app picked
 * from the tray hasn't yet, so the address is copied once the window has it,
 * if that comes soon; else the page's own copy buttons are there. Hidden, the
 * window hadn't the focus, whatever GTK says (see window_active).
 */
static void on_show_this_device_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    TsWindow *self = data;
    gboolean active = window_active(self);

    (void)action;
    (void)parameter;
    present_from_tray(self);
    ts_window_show_peer(self, "");
    if (active) {
        copy_address(self);
        return;
    }
    g_clear_handle_id(&self->copy_timeout, g_source_remove);
    self->copy_timeout = g_timeout_add_seconds(COPY_WAIT_SECONDS, on_copy_timeout, self);
}

/*
 * Closing the window leaves Tailspin running, hidden, while a tray shows its
 * icon, unless it's quitting, and while a logout waits for its answer (see
 * on_logout_response), which then closes it, or not: see on_logout_sent. Else
 * the window closes, and Tailspin ends. A dialog open in the window takes the
 * close first: libadwaita's handler, which comes before this one, only closes
 * the dialog.
 */
static gboolean on_close_request(GtkWindow *window, gpointer data)
{
    TsWindow *self = TS_WINDOW(window);
    gboolean to_tray = !self->quitting && tray_shown(self);

    (void)data;
    if (!self->logout_sent && !to_tray)
        return FALSE;
    self->close_on_logout = !to_tray; /* see on_logout_sent */
    gtk_widget_set_visible(GTK_WIDGET(self), FALSE);
    return TRUE;
}

/* Closes every dialog open in a window, the full one or the mini one, the top
 * one first, as nobody would see them. */
static void close_dialogs(TsWindow *self, GtkWindow *window)
{
    GListModel *dialogs = window == GTK_WINDOW(self)
                              ? adw_application_window_get_dialogs(ADW_APPLICATION_WINDOW(self))
                              : adw_window_get_dialogs(ADW_WINDOW(window));
    GPtrArray *open = g_ptr_array_new_with_free_func(g_object_unref);

    for (guint i = 0; i < g_list_model_get_n_items(dialogs); i++)
        g_ptr_array_add(open, g_list_model_get_item(dialogs, i));
    g_object_unref(dialogs);
    for (guint i = open->len; i > 0; i--)
        adw_dialog_force_close(g_ptr_array_index(open, i - 1));
    g_ptr_array_unref(open);
}

/*
 * Closes the window for good, as closing it does without a tray, while it's
 * hidden, behind the mini window or in the tray, or was never shown: so no
 * dialog it has, which nobody sees, keeps it, not even one presented while it
 * was hidden, which never opened and can't be closed. A logout under way hides
 * the mini window too, till its answer: see on_logout_sent.
 */
static void close_hidden(TsWindow *self)
{
    if (!self->logout_sent) {
        gtk_window_destroy(GTK_WINDOW(self));
        return;
    }
    self->close_on_logout = TRUE;
    if (self->mini != NULL)
        gtk_widget_set_visible(GTK_WIDGET(self->mini), FALSE);
}

/* Closing the mini window closes Tailspin's window as closing the full one
 * does: into the tray while a tray shows the icon, else for good. */
static gboolean on_mini_close_request(GtkWindow *mini, gpointer data)
{
    TsWindow *self = data;

    gtk_widget_set_visible(GTK_WIDGET(mini), FALSE);
    if (self->quitting || !tray_shown(self))
        close_hidden(self);
    return TRUE;
}

/* The mini window, made the first time it's needed, unless this window has
 * left the application. */
static TsMiniWindow *get_mini(TsWindow *self)
{
    if (self->mini != NULL || gtk_window_get_application(GTK_WINDOW(self)) == NULL)
        return self->mini;
    self->mini = ts_mini_window_new(self);
    g_object_add_weak_pointer(G_OBJECT(self->mini), (gpointer *)&self->mini);
    g_signal_connect_object(self->mini, "close-request", G_CALLBACK(on_mini_close_request), self, 0);
    follow_events(self, GTK_WIDGET(self->mini));
    g_signal_connect(self->mini, "realize", G_CALLBACK(on_realize), NULL);
    /* What the window read last may have failed, which it doesn't keep: a read now shows why. */
    if (self->snapshot == NULL && !self->fetching)
        ts_window_refresh(self);
    return self->mini;
}

static void drop_mini(TsWindow *self)
{
    TsMiniWindow *mini = self->mini;

    if (mini == NULL)
        return;
    g_object_remove_weak_pointer(G_OBJECT(mini), (gpointer *)&self->mini);
    self->mini = NULL;
    gtk_window_destroy(GTK_WINDOW(mini));
}

/* The dialog on top in a window, the full one or the mini one, or NULL. */
static AdwDialog *visible_dialog(TsWindow *self, GtkWindow *window)
{
    if (window == GTK_WINDOW(self))
        return adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(self));
    return adw_window_get_visible_dialog(ADW_WINDOW(window));
}

/*
 * Shows the mini window in place of the full one, or the full one in place of
 * the mini window, as for a click in the tray's menu, and keeps which, for
 * Tailspin to show that one as it starts; one that can't be kept is told in a
 * toast, and shows all the same. Dialogs open in the window that hides close
 * first, as nobody would see them.
 */
static void switch_window(TsWindow *self, gboolean mini)
{
    GtkWindow *from = front(self);
    GError *error = NULL;
    gboolean kept = TRUE;

    if (self->mini_in_use != mini) {
        close_dialogs(self, from);
        self->mini_in_use = mini;
        kept = ts_settings_set_mini_window(self->settings, mini, &error);
    }
    /* Shown again, it shows what changed meanwhile in the full window too, as a pin. */
    if (mini && self->mini != NULL && self->snapshot != NULL)
        ts_mini_window_update(self->mini, self->snapshot);
    present_from_tray(self);
    if (from != front(self))
        gtk_widget_set_visible(GTK_WIDGET(from), FALSE);
    if (!kept)
        toast_error(self, _("Couldn't keep the setting"), error);
}

gboolean ts_window_shows_last_change(TsWindow *self)
{
    return self->edits_pending == 0 && self->shown_changes == self->edit_changes;
}

void ts_window_present_dialog(TsWindow *self, AdwDialog *dialog)
{
    /* Not while Tailspin quits, its windows hidden till a logout's answer, as reveal doesn't. */
    if (self->mini_in_use && !self->quitting)
        switch_window(self, FALSE);
    else
        reveal(self);
    adw_dialog_present(dialog, GTK_WIDGET(self));
}

void ts_window_quit(TsWindow *self)
{
    GtkWindow *mini = self->mini_in_use && self->mini != NULL ? GTK_WINDOW(self->mini) : NULL;
    AdwDialog *dialog = mini != NULL && gtk_widget_get_visible(GTK_WIDGET(mini))
                            ? visible_dialog(self, mini)
                            : NULL;

    /* As in the full window, a dialog open in the mini window only closes. */
    if (dialog != NULL) {
        adw_dialog_close(dialog);
        return;
    }
    self->quitting = TRUE;
    if (!gtk_widget_get_visible(GTK_WIDGET(self))) {
        close_hidden(self);
        return;
    }
    g_object_ref(self);
    gtk_window_close(GTK_WINDOW(self));
    /* A close that only closed a dialog leaves the window, and Tailspin, going. */
    if (gtk_widget_get_visible(GTK_WIDGET(self)))
        self->quitting = FALSE;
    g_object_unref(self);
}

static void on_tray_activate(const char *token, gpointer data)
{
    present(data, token);
}

/*
 * Once a tray shows the icon, a window started hidden stays so. A tray that
 * goes and comes back, as GNOME's does around a screen lock and KDE's when its
 * panel restarts, leaves a hidden window hidden: starting Tailspin again shows
 * it.
 */
static void on_tray_state_changed(gpointer data)
{
    TsWindow *self = data;

    if (ts_tray_get_state(self->tray) == TS_TRAY_SHOWN)
        g_clear_handle_id(&self->start_timeout, g_source_remove);
}

/* No tray showed the icon soon after a hidden start: the window shows itself. */
static gboolean on_start_timeout(gpointer data)
{
    TsWindow *self = data;

    self->start_timeout = 0;
    reveal(self);
    return G_SOURCE_REMOVE;
}

/* Ends what the window has under way: its requests, its poll and timers, and
 * its icon. */
static void stop_work(TsWindow *self)
{
    g_signal_handlers_disconnect_by_data(self->actions, self);
    drop_ping(self);
    drop_mini(self);
    g_clear_pointer(&self->files, ts_files_free);
    g_cancellable_cancel(self->cancellable);
    g_clear_pointer(&self->bus, ts_bus_free);
    g_clear_handle_id(&self->poll_id, g_source_remove);
    g_clear_handle_id(&self->soon_id, g_source_remove);
    g_clear_handle_id(&self->watch_due_id, g_source_remove);
    g_clear_handle_id(&self->copy_timeout, g_source_remove);
    g_clear_handle_id(&self->start_timeout, g_source_remove);
    g_clear_pointer(&self->tray, ts_tray_free);
    g_clear_pointer(&self->tray_bus, g_free); /* not made again */
    g_clear_pointer(&self->notifier, ts_notifier_free);
    if (self->networks != NULL) {
        /* It stops following NetworkManager now, though a request of its own may hold it. */
        g_signal_handlers_disconnect_by_data(self->networks, self);
        g_object_run_dispose(G_OBJECT(self->networks));
        g_clear_object(&self->networks);
    }
}

/*
 * gtk_window_destroy takes the window out of the application, but in GTK 4.14
 * doesn't dispose of it, and a request in flight, or the icon's menu, which
 * holds the window as its actions, would keep it going. So the requests and
 * the icon end with the window then: an answer has no window left to show
 * itself in, and the window can go.
 */
static void on_window_removed(GtkApplication *app, GtkWindow *window, gpointer data)
{
    (void)app;
    if (window == GTK_WINDOW(data))
        stop_work(data);
}

/* Puts the icon in the tray, on a connection of its own to the session bus, unless it's there, or
 * the window has no session bus or has left the application. */
static void make_tray(TsWindow *self)
{
    static const TsTrayCallbacks callbacks = {on_tray_activate, on_tray_state_changed};
    GtkApplication *app = gtk_window_get_application(GTK_WINDOW(self));
    GError *error = NULL;

    if (self->tray != NULL || self->tray_bus == NULL || app == NULL)
        return;
    self->tray = ts_tray_new_for_address(self->tray_bus, self->tray_id, "Tailspin",
                                         G_MENU_MODEL(self->tray_menu), G_ACTION_GROUP(app),
                                         G_ACTION_GROUP(self), !ts_flatpak_sandboxed(), &callbacks,
                                         self, &error);
    if (self->tray == NULL) {
        toast_error(self, _("Couldn't put the icon in the tray"), error);
        return;
    }
    update_tray(self, self->snapshot);
}

void ts_window_add_tray(TsWindow *self, const char *bus, const char *id)
{
    g_return_if_fail(self->tray_bus == NULL);
    self->tray_bus = g_strdup(bus);
    self->tray_id = g_strdup(id);
    if (ts_settings_get_tray_icon(self->settings))
        make_tray(self);
}

void ts_window_set_tray_icon(TsWindow *self, gboolean shown)
{
    GError *error = NULL;

    if (!ts_settings_set_tray_icon(self->settings, shown, &error)) {
        toast_error(self, _("Couldn't keep the setting"), error);
        return;
    }
    if (shown) {
        make_tray(self);
        /* What the window last read may have failed, leaving no snapshot to show: the icon
         * follows the next read. */
        ts_window_refresh(self);
    } else {
        g_clear_pointer(&self->tray, ts_tray_free);
    }
}

gboolean ts_window_tells_of_files(TsWindow *self)
{
    return self->files != NULL && !ts_files_get_auto_save(self->files) &&
           self->item_states[TS_POLICY_TAILDROP] != TS_ITEM_HIDDEN;
}

/* Shows the page of the device shown again, while it shows, for its Watch switch. */
static void update_watch(TsWindow *self)
{
    if (self->snapshot != NULL &&
        g_strcmp0(gtk_stack_get_visible_child_name(self->stack), "peers") == 0)
        update_content(self);
}

void ts_window_set_notifications(TsWindow *self, gboolean shown)
{
    GError *error = NULL;

    if (!ts_settings_set_notifications(self->settings, shown, &error))
        toast_error(self, _("Couldn't keep the setting"), error);
    update_watch(self); /* a device's page says whether its Watch switch tells anything */
}

gboolean ts_window_tells_of_watched(TsWindow *self)
{
    return ts_settings_get_notifications(self->settings);
}

gboolean ts_window_can_watch(TsWindow *self)
{
    return self->pins_account != NULL;
}

gboolean ts_window_is_watched(TsWindow *self, const char *id)
{
    return self->pins_account != NULL &&
           g_strv_contains(ts_settings_get_watched(self->settings, self->pins_account), id);
}

void ts_window_set_watched(TsWindow *self, const char *id, gboolean watched)
{
    GError *error = NULL;

    if (self->pins_account == NULL || id[0] == '\0')
        return;
    if (!ts_settings_set_watched(self->settings, self->pins_account, id, watched, &error)) {
        toast_error(self, watched ? _("Couldn't watch it") : _("Couldn't stop watching it"), error);
        update_watch(self); /* the switch as the setting is */
    }
}

/* The account of what the window read last, as its pages show it (ts_pins_account), malloc'd: not
 * pins_account, which only the sidebar's reads set. NULL for none. */
static char *read_account(TsWindow *self)
{
    return self->snapshot != NULL ? ts_pins_account(&self->snapshot->status, &self->snapshot->prefs)
                                  : NULL;
}

const char *ts_window_get_ssh_user(TsWindow *self, const char *id)
{
    char *account = id[0] != '\0' ? read_account(self) : NULL;
    const char *user = account != NULL ? ts_settings_get_ssh_user(self->settings, account, id) : NULL;

    free(account);
    return user;
}

gboolean ts_window_set_ssh_user(TsWindow *self, const char *id, const char *user)
{
    char *account = id[0] != '\0' ? read_account(self) : NULL;
    GError *error = NULL;
    gboolean kept = FALSE;

    if (account != NULL && allowed(self, TS_POLICY_SSH, _("Didn't keep the user name"))) {
        kept = ts_settings_set_ssh_user(self->settings, account, id, user, &error);
        if (!kept)
            toast_error(self, _("Couldn't keep the user name"), error);
    }
    free(account);
    return kept;
}

void ts_window_set_terminal_launch(TsWindow *self, TsTerminalLaunch launch, gpointer data)
{
    self->terminal_launch = launch;
    self->terminal_launch_data = data;
}

/* Finds a program in PATH, for ts_terminal_find, as an absolute path, malloc'd; or, for
 * --screenshot, takes it to be in /usr/bin, looking for nothing. */
static char *find_program(const char *program, void *data)
{
    TsWindow *self = data;
    char *found = self->terminal_launch != NULL ? g_build_filename("/usr/bin", program, NULL)
                                                : g_find_program_in_path(program);
    char *absolute = found != NULL ? g_canonicalize_filename(found, NULL) : NULL;
    char *path = absolute != NULL ? strdup(absolute) : NULL;

    g_free(absolute);
    g_free(found);
    return path;
}

/* Starts the terminal's command line, argv, as the desktop starts an app: for a terminal that ends a
 * startup notification, as GLib starts one only for an app that says it does, with an activation
 * token from the window's display, which brings the terminal's window to the front, and a startup
 * notification on X11. */
static gboolean start_terminal(TsWindow *self, const ts_terminal *terminal, char **argv,
                               GError **error)
{
    GdkAppLaunchContext *context =
        gdk_display_get_app_launch_context(gtk_widget_get_display(GTK_WIDGET(self)));
    GAppInfo *info = terminal->startup_notify
                         ? g_app_info_create_from_commandline(
                               terminal->program, terminal->name,
                               G_APP_INFO_CREATE_SUPPORTS_STARTUP_NOTIFICATION, NULL)
                         : NULL;
    char *token = info != NULL ? g_app_launch_context_get_startup_notify_id(
                                     G_APP_LAUNCH_CONTEXT(context), info, NULL)
                               : NULL;
    char **envp = g_app_launch_context_get_environment(G_APP_LAUNCH_CONTEXT(context));
    gboolean ok;

    if (token != NULL) {
        envp = g_environ_setenv(envp, "XDG_ACTIVATION_TOKEN", token, TRUE);
        envp = g_environ_setenv(envp, "DESKTOP_STARTUP_ID", token, TRUE);
    }
    /* No shell, nor a search of PATH: argv[0] is the terminal's absolute path. GLib starts it
     * through a child that ends at once, so that the terminal is no child of Tailspin's. */
    ok = g_spawn_async(NULL, argv, envp, G_SPAWN_DEFAULT, NULL, NULL, NULL, error);
    if (!ok && token != NULL)
        g_app_launch_context_launch_failed(G_APP_LAUNCH_CONTEXT(context), token);
    g_strfreev(envp);
    g_free(token);
    g_clear_object(&info);
    g_object_unref(context);
    return ok;
}

/* Where ssh goes to log in to the device id as user, pointing into the snapshot; or NULL, with why
 * in *why, or, as the policies refuse it, a toast that says what didn't happen, what. */
static const char *ssh_host_for(TsWindow *self, const char *id, const char *user, const char *what,
                                char **why)
{
    const ts_peer *peer;
    const char *host;

    *why = NULL;
    if (!allowed(self, TS_POLICY_SSH, what))
        return NULL;
    peer = self->snapshot != NULL ? ts_status_find_peer(&self->snapshot->status, id) : NULL;
    host = peer != NULL ? ts_ssh_host(&self->snapshot->status, &self->snapshot->prefs, peer) : NULL;
    if (host == NULL) {
        *why = g_strdup(_("The device doesn't run Tailscale SSH now."));
        return NULL;
    }
    if (ts_ssh_user_problem(user) != NULL) {
        *why = g_strdup(ts_ssh_user_problem(user));
        return NULL;
    }
    return host;
}

gboolean ts_window_open_ssh(TsWindow *self, const char *id, const char *user, char **why)
{
    const char *host = ssh_host_for(self, id, user, _("Didn't open a terminal"), why);
    const ts_terminal *terminal;
    char *terminal_path = NULL, *ssh_path = NULL, **argv = NULL;
    GError *error = NULL;
    gboolean ok = FALSE;

    if (host == NULL)
        return FALSE;
    terminal = ts_terminal_find(find_program, self, &terminal_path);
    if (terminal != NULL)
        ssh_path = find_program("ssh", self);
    if (terminal == NULL) {
        char *missing = ts_terminals_missing();

        *why = g_strdup(missing != NULL ? missing : _("Out of memory."));
        free(missing);
    } else if (ssh_path == NULL) {
        /* Translators: ssh is the command, which stays as it is. */
        *why = g_strdup(_("ssh isn't installed: install OpenSSH's client."));
    } else if ((argv = ts_ssh_command(terminal, terminal_path, ssh_path, user, host)) == NULL) {
        *why = g_strdup(_("Out of memory."));
    } else if (self->terminal_launch != NULL) {
        self->terminal_launch(argv, self->terminal_launch_data);
        ok = TRUE;
    } else if (!(ok = start_terminal(self, terminal, argv, &error))) {
        /* Translators: a terminal's name, as "GNOME Console", then why it didn't open. */
        *why = g_strdup_printf(_("Couldn't open %s: %s"), terminal->name, error->message);
        g_error_free(error);
    }
    ts_ssh_command_free(argv);
    free(ssh_path);
    free(terminal_path);
    return ok;
}

gboolean ts_window_copy_ssh_command(TsWindow *self, const char *id, const char *user, char **why)
{
    const char *host = ssh_host_for(self, id, user, _("Didn't copy the command"), why);
    char *text;

    if (host == NULL)
        return FALSE;
    text = ts_ssh_command_text(user, host);
    if (text == NULL) { /* it takes the user and the host ssh_host_for took */
        *why = g_strdup(_("Out of memory."));
        return FALSE;
    }
    gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(self)), text);
    ts_window_toast(self, _("Copied the command: paste it in a terminal."));
    free(text);
    return TRUE;
}

/* A rule turned the exit node on or off, or failed to: see ts_window_follow_networks. */
static void on_network_ruled(TsNetworks *networks, gboolean failed, const char *summary,
                             const char *body, gpointer data)
{
    TsWindow *self = data;
    GtkApplication *app = gtk_window_get_application(GTK_WINDOW(self));
    GDBusConnection *bus =
        app != NULL ? g_application_get_dbus_connection(G_APPLICATION(app)) : NULL;
    /* Not front, which makes the mini window if it isn't yet. */
    GtkWidget *shown = !self->mini_in_use ? GTK_WIDGET(self)
                       : self->mini != NULL ? GTK_WIDGET(self->mini)
                                            : NULL;

    (void)networks;
    if (shown != NULL && gtk_widget_get_visible(shown))
        ts_window_toast(self, body);
    if (bus == NULL || window_active(self) ||
        (!failed && !ts_settings_get_notifications(self->settings)))
        return;
    make_notifier(self, bus);
    ts_notifier_show(self->notifier, "network", summary, body);
}

static void on_networks_changed(TsNetworks *networks, gpointer data)
{
    TsWindow *self = data;

    (void)networks;
    if (self->preferences != NULL)
        ts_preferences_update(self->preferences);
}

static void on_system_bus(GObject *source, GAsyncResult *result, gpointer data)
{
    GDBusConnection *bus = g_bus_get_finish(result, NULL);
    TsWindow *self = data;

    (void)source;
    /* None, or the window has left the application, cancelling it. */
    if (bus != NULL && !g_cancellable_is_cancelled(self->cancellable) && self->networks == NULL) {
        /* GIO's shared connection ends the process as it closes: the networks go without
         * NetworkManager then instead, as when it stops. */
        g_dbus_connection_set_exit_on_close(bus, FALSE);
        self->networks = ts_networks_new(bus, self->settings, self->actions, &self->addr);
        g_signal_connect(self->networks, "ruled", G_CALLBACK(on_network_ruled), self);
        g_signal_connect(self->networks, "changed", G_CALLBACK(on_networks_changed), self);
        on_networks_changed(self->networks, self);
    }
    g_clear_object(&bus);
    g_object_unref(self);
}

void ts_window_follow_networks(TsWindow *self)
{
    g_bus_get(G_BUS_TYPE_SYSTEM, self->cancellable, on_system_bus, g_object_ref(self));
}

TsNetworks *ts_window_get_networks(TsWindow *self)
{
    return self->networks;
}

void ts_window_set_network_trust(TsWindow *self, const char *key, ts_trust trust)
{
    GError *error = NULL;

    if (self->networks == NULL ||
        !allowed(self, TS_POLICY_TRUSTED_NETWORKS, _("Couldn't keep the setting")))
        return;
    if (!ts_networks_set_trust(self->networks, key, trust, &error))
        toast_error(self, _("Couldn't keep the setting"), error);
}

void ts_window_set_untrusted_exit_node(TsWindow *self, const char *id)
{
    GError *error = NULL;

    if (self->networks == NULL ||
        !allowed(self, TS_POLICY_TRUSTED_NETWORKS, _("Couldn't keep the setting")))
        return;
    if (!ts_networks_set_exit_node(self->networks, id, &error))
        toast_error(self, _("Couldn't keep the setting"), error);
}

void ts_window_set_refresh_seconds(TsWindow *self, guint seconds)
{
    guint was = ts_settings_get_refresh_seconds(self->settings);
    GError *error = NULL;

    if (!ts_settings_set_refresh_seconds(self->settings, seconds, &error)) {
        toast_error(self, _("Couldn't keep the setting"), error);
        return;
    }
    if (self->poll_id == 0 || seconds == was) /* not once the window has left the application */
        return;
    /* The poll counts the new seconds from now: while tailscaled's event stream is up, everything
     * is read now if its minute would go by before the poll's next read. */
    if (self->live && self->snapshot != NULL &&
        ts_ipnbus_read_all(self->full_at, g_get_monotonic_time(),
                           (gint64)seconds * G_USEC_PER_SEC))
        read_parts(self, TS_READ_ALL);
    else
        schedule_poll(self, FALSE);
}

static void on_control_server_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    TsWindow *self = data;

    (void)action;
    (void)parameter;
    /* The policy, read again, may lock it since the window last read it. */
    if (!allowed(self, TS_POLICY_CONTROL_SERVER, SERVER_CHANGE_FAILED))
        return;
    /* One at a time: asked again while it's open, it stays as it is. */
    if (self->control_server_dialog == NULL) {
        self->control_server_dialog = ts_control_server_dialog_new(self);
        g_object_add_weak_pointer(G_OBJECT(self->control_server_dialog),
                                  (gpointer *)&self->control_server_dialog);
    }
    ts_window_present_dialog(self, self->control_server_dialog);
}

static void on_preferences_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    TsWindow *self = data;

    (void)action;
    (void)parameter;
    if (self->preferences == NULL) {
        self->preferences = ts_preferences_new(self, self->settings);
        g_object_add_weak_pointer(G_OBJECT(self->preferences), (gpointer *)&self->preferences);
    }
    ts_window_present_dialog(self, self->preferences);
}

/*
 * Keeps an About window as long as the application runs: libadwaita's Save As… on its
 * troubleshooting page holds no reference to it while the file chooser is open, and the tray's
 * menu can close it meanwhile, and the window too, while an action keeps Tailspin running.
 */
static void keep_about(TsWindow *self, AdwDialog *about)
{
    GApplication *app = g_application_get_default();
    GObject *holder = app != NULL ? G_OBJECT(app) : G_OBJECT(self);
    GPtrArray *abouts = g_object_get_data(holder, "tailspin-abouts");

    if (abouts == NULL) {
        abouts = g_ptr_array_new_with_free_func(g_object_unref);
        g_object_set_data_full(holder, "tailspin-abouts", abouts,
                               (GDestroyNotify)g_ptr_array_unref);
    }
    g_ptr_array_add(abouts, g_object_ref_sink(about));
}

static void on_about_closed(AdwDialog *dialog, gpointer data)
{
    TsWindow *self = data;

    if (self->about == dialog)
        self->about = NULL;
}

/* About Tailspin, its troubleshooting text from what the window read last, or why it couldn't. */
static void on_about_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    TsWindow *self = data;

    (void)action;
    (void)parameter;
    /* One at a time: asked again while it's open, it stays as it is. */
    if (self->about == NULL) {
        self->about = ts_about_dialog_new(self->snapshot, self->fetch_error);
        keep_about(self, self->about);
        g_signal_connect_object(self->about, "closed", G_CALLBACK(on_about_closed), self, 0);
    }
    ts_window_present_dialog(self, self->about);
}

void ts_window_start_hidden(TsWindow *self)
{
    if (self->tray == NULL) {
        present(self, NULL);
        return;
    }
    if (ts_tray_get_state(self->tray) != TS_TRAY_SHOWN)
        self->start_timeout =
            g_timeout_add_seconds(START_HIDDEN_WAIT_SECONDS, on_start_timeout, self);
}

GMenuModel *ts_window_get_tray_menu(TsWindow *self)
{
    return G_MENU_MODEL(self->tray_menu);
}

/* Builds the main menu, without its accounts section (see update_accounts), and its view and
 * tailnet sections empty (see update_menus). */
static void build_menu(TsWindow *self)
{
    GMenu *app = g_menu_new();

    self->menu = g_menu_new();
    self->menu_view = g_menu_new();
    self->menu_tailnet = g_menu_new();
    self->accounts = g_menu_new();
    g_menu_append(app, _("_Preferences"), "win.preferences");
    g_menu_append(app, _("_Refresh"), "win.refresh");
    /* B, as Open the Admin Console has A. */
    g_menu_append(app, _("A_bout Tailspin"), "win.about");
    g_menu_append(app, _("_Quit"), "app.quit");
    g_menu_append_section(self->menu, NULL, G_MENU_MODEL(self->menu_view));
    g_menu_append_section(self->menu, NULL, G_MENU_MODEL(self->menu_tailnet));
    g_menu_append_section(self->menu, NULL, G_MENU_MODEL(app));
    g_object_unref(app);
}

/*
 * Builds the tray icon's menu: Open Tailspin and Mini Window; Connected, Use
 * Exit Node and This Device (see update_menus and update_tray); the accounts,
 * as in the main menu; Quit.
 */
static void build_tray_menu(TsWindow *self)
{
    GMenu *open = g_menu_new();
    GMenu *app = g_menu_new();

    self->tray_menu = g_menu_new();
    self->tray_state = g_menu_new();
    self->tray_accounts = g_menu_new();
    g_menu_append(open, _("_Open Tailspin"), "win.present");
    g_menu_append(open, _("_Mini Window"), "win.mini-window");
    g_menu_append(app, _("_Quit"), "app.quit");
    g_menu_append_section(self->tray_menu, NULL, G_MENU_MODEL(open));
    g_menu_append_section(self->tray_menu, NULL, G_MENU_MODEL(self->tray_state));
    g_menu_append_section(self->tray_menu, NULL, G_MENU_MODEL(self->tray_accounts));
    g_menu_append_section(self->tray_menu, NULL, G_MENU_MODEL(app));
    g_object_unref(app);
    g_object_unref(open);
}

static GtkWidget *menu_button(TsWindow *self)
{
    GtkWidget *button = gtk_menu_button_new();

    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(button), "open-menu-symbolic");
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(button), G_MENU_MODEL(self->menu));
    gtk_menu_button_set_primary(GTK_MENU_BUTTON(button), TRUE);
    gtk_widget_set_tooltip_text(button, _("Main Menu"));
    return button;
}

static GtkWidget *connect_switch(TsWindow *self)
{
    GtkWidget *sw = gtk_switch_new();

    gtk_widget_set_valign(sw, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(sw, _("Connect to the tailnet"));
    gtk_accessible_update_property(GTK_ACCESSIBLE(sw), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Connected"),
                                   -1);
    g_signal_connect(sw, "notify::active", G_CALLBACK(on_switch_toggled), self);
    return sw;
}

/* A banner that says why everything is locked, while the policy can't be used: see
 * update_policy. */
static GtkWidget *policy_banner(void)
{
    GtkWidget *banner = adw_banner_new("");

    adw_banner_set_use_markup(ADW_BANNER(banner), FALSE); /* it quotes the policy file */
    return banner;
}

static GtkWidget *build_message_view(TsWindow *self)
{
    GtkWidget *view = adw_toolbar_view_new();
    GtkWidget *header = adw_header_bar_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);

    self->message_switch = connect_switch(self);
    adw_header_bar_pack_start(ADW_HEADER_BAR(header), self->message_switch);
    self->message_menu_button = menu_button(self);
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), self->message_menu_button);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
    self->message_banner = policy_banner();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), self->message_banner);

    self->spinner = gtk_spinner_new();
    gtk_spinner_set_spinning(GTK_SPINNER(self->spinner), TRUE);
    gtk_widget_set_size_request(self->spinner, 32, 32);

    self->login_button = gtk_button_new_with_mnemonic(_("_Log In…"));
    gtk_widget_set_halign(self->login_button, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(self->login_button, "suggested-action");
    gtk_widget_add_css_class(self->login_button, "pill");
    g_signal_connect(self->login_button, "clicked", G_CALLBACK(on_login_clicked), self);
    self->auth_url = gtk_label_new(NULL);
    gtk_label_set_selectable(GTK_LABEL(self->auth_url), TRUE);
    gtk_label_set_wrap(GTK_LABEL(self->auth_url), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(self->auth_url), PANGO_WRAP_CHAR);
    gtk_label_set_justify(GTK_LABEL(self->auth_url), GTK_JUSTIFY_CENTER);
    self->control_server = gtk_label_new(NULL);
    gtk_label_set_wrap(GTK_LABEL(self->control_server), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(self->control_server), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_justify(GTK_LABEL(self->control_server), GTK_JUSTIFY_CENTER);
    gtk_widget_add_css_class(self->control_server, "dim-label");
    /* No mnemonic, as its dialog's Cancel and Use take Alt+C and Alt+U over it. */
    self->control_server_change = gtk_button_new_with_label(_("Change…"));
    gtk_widget_set_halign(self->control_server_change, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(self->control_server_change, "flat");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(self->control_server_change), "win.control-server");
    self->control_server_why = gtk_label_new(NULL);
    gtk_label_set_wrap(GTK_LABEL(self->control_server_why), TRUE);
    gtk_label_set_justify(GTK_LABEL(self->control_server_why), GTK_JUSTIFY_CENTER);
    gtk_widget_add_css_class(self->control_server_why, "dim-label");
    gtk_widget_add_css_class(self->control_server_why, "caption");
    self->login_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_box_append(GTK_BOX(self->login_box), self->auth_url);
    gtk_box_append(GTK_BOX(self->login_box), self->login_button);
    gtk_box_append(GTK_BOX(self->login_box), self->control_server);
    gtk_box_append(GTK_BOX(self->login_box), self->control_server_change);
    gtk_box_append(GTK_BOX(self->login_box), self->control_server_why);

    gtk_box_append(GTK_BOX(box), self->spinner);
    gtk_box_append(GTK_BOX(box), self->login_box);
    self->message = ADW_STATUS_PAGE(adw_status_page_new());
    adw_status_page_set_child(self->message, box);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), GTK_WIDGET(self->message));
    return view;
}

static void on_search_changed(GtkSearchEntry *entry, gpointer data)
{
    TsWindow *self = data;
    char *query = ts_search_fold(gtk_editable_get_text(GTK_EDITABLE(entry)));

    if (strcmp(query, self->query) == 0) {
        g_free(query);
        return;
    }
    g_free(self->query);
    self->query = query;
    if (self->searching != ts_search_has_words(query)) {
        self->searching = !self->searching;
        gtk_list_box_invalidate_sort(self->sidebar); /* and the headers */
    }
    count_group_rows(self);
    gtk_list_box_invalidate_filter(self->sidebar);
    sync_rows(self);
}

void ts_window_search(TsWindow *self, const char *text)
{
    gtk_search_bar_set_search_mode(self->search_bar, TRUE);
    gtk_editable_set_text(GTK_EDITABLE(self->search_entry), text);
    on_search_changed(GTK_SEARCH_ENTRY(self->search_entry), self); /* now, not after a pause */
}

void ts_window_end_search(TsWindow *self)
{
    gtk_editable_set_text(GTK_EDITABLE(self->search_entry), "");
    on_search_changed(GTK_SEARCH_ENTRY(self->search_entry), self); /* now, not after a pause */
    gtk_search_bar_set_search_mode(self->search_bar, FALSE);
}

GtkWidget *ts_window_popup_menu(TsWindow *self)
{
    gboolean peers = g_strcmp0(gtk_stack_get_visible_child_name(self->stack), "peers") == 0;
    GtkMenuButton *button = GTK_MENU_BUTTON(peers ? self->peers_menu_button
                                                  : self->message_menu_button);

    gtk_menu_button_popup(button);
    return GTK_WIDGET(gtk_menu_button_get_popover(button));
}

/* Enter in the search entry shows the first device or service found. */
static void on_search_activate(GtkSearchEntry *entry, gpointer data)
{
    TsWindow *self = data;
    GtkListBoxRow *row;

    on_search_changed(entry, self); /* the entry reports a change after a pause in typing */
    for (int i = 0; (row = gtk_list_box_get_row_at_index(self->sidebar, i)) != NULL; i++) {
        /* Not filtered out, nor a group's heading, which can't be selected. */
        if (gtk_widget_get_child_visible(GTK_WIDGET(row)) &&
            gtk_list_box_row_get_selectable(row)) {
            gtk_list_box_select_row(self->sidebar, row);
            adw_navigation_split_view_set_show_content(self->split, TRUE);
            return;
        }
    }
}

static GtkWidget *build_search(TsWindow *self)
{
    self->search_entry = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(self->search_entry),
                                          _("Search devices and services"));
    gtk_widget_set_hexpand(self->search_entry, TRUE);
    g_signal_connect(self->search_entry, "search-changed", G_CALLBACK(on_search_changed), self);
    g_signal_connect(self->search_entry, "activate", G_CALLBACK(on_search_activate), self);
    self->search_bar = GTK_SEARCH_BAR(gtk_search_bar_new());
    gtk_search_bar_set_child(self->search_bar, self->search_entry);
    gtk_search_bar_connect_entry(self->search_bar, GTK_EDITABLE(self->search_entry));
    return GTK_WIDGET(self->search_bar);
}

static GtkWidget *search_button(TsWindow *self)
{
    GtkWidget *button = gtk_toggle_button_new();

    gtk_button_set_icon_name(GTK_BUTTON(button), "system-search-symbolic");
    gtk_widget_set_tooltip_text(button, _("Search Devices and Services"));
    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   _("Search devices and services"), -1);
    g_object_bind_property(button, "active", self->search_bar, "search-mode-enabled",
                           G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);
    return button;
}

/* The button that pins the device or service shown: see update_pin. */
static GtkWidget *pin_button(TsWindow *self)
{
    self->pin_button = gtk_toggle_button_new();
    gtk_button_set_icon_name(GTK_BUTTON(self->pin_button), "view-pin-symbolic");
    gtk_widget_set_tooltip_text(self->pin_button, _("Pin to the Top of the List"));
    gtk_accessible_update_property(GTK_ACCESSIBLE(self->pin_button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   _("Pin to the top of the list"), -1);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(self->pin_button), "win.pin");
    gtk_widget_set_visible(self->pin_button, FALSE);
    return self->pin_button;
}

static GtkWidget *build_peers_view(TsWindow *self)
{
    GtkWidget *split = adw_navigation_split_view_new();
    GtkWidget *sidebar_view = adw_toolbar_view_new();
    GtkWidget *sidebar_header = adw_header_bar_new();
    GtkWidget *scroller = gtk_scrolled_window_new();
    GtkWidget *content_view = adw_toolbar_view_new();
    GtkWidget *content_header = adw_header_bar_new();
    GtkWidget *sidebar_page;

    self->split = ADW_NAVIGATION_SPLIT_VIEW(split);
    g_signal_connect(split, "notify::collapsed", G_CALLBACK(on_split_changed), self);
    g_signal_connect(split, "notify::show-content", G_CALLBACK(on_split_changed), self);
    /* Room for the header's title beside the switch and two buttons. */
    adw_navigation_split_view_set_min_sidebar_width(self->split, 220);
    adw_navigation_split_view_set_max_sidebar_width(self->split, 320);
    adw_navigation_split_view_set_sidebar_width_fraction(self->split, 0.3);
    self->peers_switch = connect_switch(self);
    self->sidebar_title = ADW_WINDOW_TITLE(adw_window_title_new("Tailspin", ""));
    adw_header_bar_pack_start(ADW_HEADER_BAR(sidebar_header), self->peers_switch);
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(sidebar_header), GTK_WIDGET(self->sidebar_title));
    self->peers_menu_button = menu_button(self);
    adw_header_bar_pack_end(ADW_HEADER_BAR(sidebar_header), self->peers_menu_button);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(sidebar_view), sidebar_header);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(sidebar_view), build_search(self));
    self->sidebar_banner = policy_banner();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(sidebar_view), self->sidebar_banner);
    adw_header_bar_pack_end(ADW_HEADER_BAR(sidebar_header), search_button(self));

    self->sidebar = GTK_LIST_BOX(gtk_list_box_new());
    gtk_widget_add_css_class(GTK_WIDGET(self->sidebar), "navigation-sidebar");
    gtk_list_box_set_sort_func(self->sidebar, compare_sidebar_rows, self, NULL);
    gtk_list_box_set_header_func(self->sidebar, section_header, self, NULL);
    gtk_list_box_set_filter_func(self->sidebar, filter_sidebar_row, self, NULL);
    self->placeholder = gtk_label_new(_("No matching devices or services"));
    gtk_widget_add_css_class(self->placeholder, "dim-label");
    gtk_label_set_wrap(GTK_LABEL(self->placeholder), TRUE);
    gtk_label_set_justify(GTK_LABEL(self->placeholder), GTK_JUSTIFY_CENTER);
    gtk_widget_set_margin_top(self->placeholder, 24);
    gtk_widget_set_margin_bottom(self->placeholder, 24);
    gtk_widget_set_margin_start(self->placeholder, 12);
    gtk_widget_set_margin_end(self->placeholder, 12);
    gtk_list_box_set_placeholder(self->sidebar, self->placeholder);
    /* Typing while the list has the focus starts a search. */
    gtk_search_bar_set_key_capture_widget(self->search_bar, GTK_WIDGET(self->sidebar));
    g_signal_connect(self->sidebar, "row-selected", G_CALLBACK(on_row_selected), self);
    g_signal_connect(self->sidebar, "row-activated", G_CALLBACK(on_row_activated), self);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), GTK_WIDGET(self->sidebar));
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(sidebar_view), scroller);
    sidebar_page = GTK_WIDGET(adw_navigation_page_new(sidebar_view, "Tailspin"));
    adw_navigation_split_view_set_sidebar(self->split, ADW_NAVIGATION_PAGE(sidebar_page));

    self->page = ts_peer_page_new(self);
    self->automatic_page = ts_automatic_page_new(self);
    self->mullvad_page = ts_mullvad_page_new(self);
    self->service_page = ts_service_page_new(self);
    self->sharing_page = ts_sharing_page_new(self);
    self->file_sharing_page = ts_file_sharing_page_new(self);
    self->content_stack = GTK_STACK(gtk_stack_new());
    gtk_stack_add_child(self->content_stack, ts_peer_page_get_widget(self->page));
    gtk_stack_add_child(self->content_stack, ts_automatic_page_get_widget(self->automatic_page));
    gtk_stack_add_child(self->content_stack, ts_mullvad_page_get_widget(self->mullvad_page));
    gtk_stack_add_child(self->content_stack, ts_service_page_get_widget(self->service_page));
    gtk_stack_add_child(self->content_stack, ts_sharing_page_get_widget(self->sharing_page));
    gtk_stack_add_child(self->content_stack,
                        ts_file_sharing_page_get_widget(self->file_sharing_page));
    adw_header_bar_pack_end(ADW_HEADER_BAR(content_header), pin_button(self));
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(content_view), content_header);
    self->content_banner = policy_banner();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(content_view), self->content_banner);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(content_view), GTK_WIDGET(self->content_stack));
    self->content = adw_navigation_page_new(content_view, "Tailspin");
    adw_navigation_split_view_set_content(self->split, self->content);
    return split;
}

static void ts_window_dispose(GObject *object)
{
    TsWindow *self = TS_WINDOW(object);

    stop_work(self); /* see on_window_removed */
    if (self->page != NULL) {
        adw_application_window_set_content(ADW_APPLICATION_WINDOW(self), NULL);
        self->toasts = NULL;
        self->mullvad_row = NULL;
        self->automatic_row = NULL;
        self->sharing_row = NULL;
        self->file_sharing_row = NULL;
        g_clear_pointer(&self->page, ts_peer_page_free);
        g_clear_pointer(&self->automatic_page, ts_automatic_page_free);
        g_clear_pointer(&self->mullvad_page, ts_mullvad_page_free);
        g_clear_pointer(&self->service_page, ts_service_page_free);
        g_clear_pointer(&self->sharing_page, ts_sharing_page_free);
        g_clear_pointer(&self->file_sharing_page, ts_file_sharing_page_free);
    }
    G_OBJECT_CLASS(ts_window_parent_class)->dispose(object);
}

static void ts_window_finalize(GObject *object)
{
    TsWindow *self = TS_WINDOW(object);

    g_clear_object(&self->cancellable);
    g_clear_object(&self->actions);
    g_clear_pointer(&self->snapshot, ts_snapshot_free);
    ts_suggestion_asked_clear(&self->suggestion_asked);
    g_clear_pointer(&self->netcheck, ts_netcheck_free);
    ts_traffic_free(self->traffic);
    g_free(self->traffic_account);
    g_free(self->self_node);
    g_free(self->tray_bus);
    g_free(self->tray_id);
    g_free(self->selected_id);
    g_free(self->service_shown);
    g_free(self->pins_account);
    g_free(self->login_url);
    g_free(self->query);
    g_free(self->accounts_shown);
    ts_policy_free(self->policy);
    for (int i = 0; i < TS_POLICY_N_ITEMS; i++)
        g_free(self->item_reasons[i]);
    g_free(self->menus_shown);
    g_ptr_array_unref(self->files_told);
    ts_watcher_free(self->watcher);
    g_free(self->banner);
    g_free(self->fetch_error);
    g_free(self->live_error);
    g_clear_object(&self->accounts);
    g_clear_object(&self->menu_view);
    g_clear_object(&self->menu_tailnet);
    g_clear_object(&self->menu);
    g_free(self->device_label);
    g_clear_object(&self->tray_accounts);
    g_clear_object(&self->tray_state);
    g_clear_object(&self->tray_menu);
    g_clear_pointer(&self->rows, g_hash_table_unref);
    g_clear_pointer(&self->service_rows, g_hash_table_unref);
    g_clear_pointer(&self->group_rows, g_hash_table_unref);
    G_OBJECT_CLASS(ts_window_parent_class)->finalize(object);
}

static void ts_window_class_init(TsWindowClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS(klass);

    object_class->dispose = ts_window_dispose;
    object_class->finalize = ts_window_finalize;
    updated_signal = g_signal_new("updated", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                  NULL, NULL, G_TYPE_NONE, 0);
    network_checked_signal = g_signal_new("network-checked", G_TYPE_FROM_CLASS(klass),
                                          G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    pinged_signal = g_signal_new("pinged", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                 NULL, NULL, G_TYPE_NONE, 0);
    connection_checked_signal = g_signal_new("connection-checked", G_TYPE_FROM_CLASS(klass),
                                             G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void ts_window_init(TsWindow *self)
{
    static const GActionEntry actions[] = {
        {"refresh", on_refresh_action, NULL, NULL, NULL, {0}},
        {"preferences", on_preferences_action, NULL, NULL, NULL, {0}},
        /* The login page's Change… */
        {"control-server", on_control_server_action, NULL, NULL, NULL, {0}},
        {"about", on_about_action, NULL, NULL, NULL, {0}},
        {"search", on_search_action, NULL, NULL, NULL, {0}},
        {"show-offline", NULL, NULL, "true", on_show_offline_changed, {0}},
        /* Its state is whether the device or service shown is pinned. */
        {"pin", NULL, NULL, "false", on_pin_changed, {0}},
        {"admin-console", on_admin_console_action, NULL, NULL, NULL, {0}},
        {"logout", on_logout_action, NULL, NULL, NULL, {0}},
        /* Its state is the current profile's ID; a menu item's target picks another. */
        {"account", NULL, "s", "''", on_account_changed, {0}},
        {"add-account", on_add_account_action, NULL, NULL, NULL, {0}},
        /* This device's page's Offer… */
        {"offer-route", on_offer_route_action, NULL, NULL, NULL, {0}},
        /* The Web Sharing page's Share a Port… */
        {"share-port", on_share_port_action, NULL, NULL, NULL, {0}},
        /* The File Sharing page's Add Folder… and Open in Files */
        {"share-folder", on_share_folder_action, NULL, NULL, NULL, {0}},
        {"open-shared-folders", on_open_shared_folders_action, NULL, NULL, NULL, {0}},
        /* For the tray's menu; Use Exit Node is in the main menu too. */
        {"present", on_present_action, NULL, NULL, NULL, {0}},
        {"connected", NULL, NULL, "false", on_connected_changed, {0}},
        {"use-exit-node", NULL, NULL, "false", on_use_exit_node_changed, {0}},
        {"show-this-device", on_show_this_device_action, NULL, NULL, NULL, {0}},
        /* The menus' lines that say why an item is locked: never enabled. */
        {TS_WINDOW_WHY_LOCKED, NULL, NULL, NULL, NULL, {0}},
        /* The main menu's and the tray's Mini Window. */
        {"mini-window", on_mini_window_action, NULL, NULL, NULL, {0}},
        /* For the mini window: its state is the exit node the prefs choose (see
         * ts_exit_node_choice); a menu item's target, a stable ID or "" for none, picks another. */
        {"exit-node", NULL, "s", "''", on_exit_node_changed, {0}},
        {"copy-address", on_copy_address_action, NULL, NULL, NULL, {0}},
    };
    AdwBreakpoint *breakpoint;
    GValue collapsed = G_VALUE_INIT;

    self->cancellable = g_cancellable_new();
    self->selected_id = g_strdup("");
    self->query = g_strdup("");
    self->show_offline = TRUE;
    self->rows = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    self->service_rows = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    self->group_rows = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    self->files_told = g_ptr_array_new_with_free_func(g_free);
    self->watcher = ts_watcher_new();
    self->traffic = ts_traffic_new();
    gtk_window_set_title(GTK_WINDOW(self), "Tailspin");
    gtk_window_set_default_size(GTK_WINDOW(self), 900, 640);
    gtk_widget_set_size_request(GTK_WIDGET(self), 360, 360);
    g_action_map_add_action_entries(G_ACTION_MAP(self), actions, G_N_ELEMENTS(actions), self);
    set_action_enabled(self, TS_WINDOW_WHY_LOCKED, FALSE);
    build_menu(self);
    build_tray_menu(self);
    g_signal_connect(self, "close-request", G_CALLBACK(on_close_request), NULL);
    g_signal_connect(self, "realize", G_CALLBACK(on_realize), NULL);
    g_signal_connect(self, "hide", G_CALLBACK(on_hidden), NULL);
    follow_events(self, GTK_WIDGET(self));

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

    show_message(self, "network-vpn-acquiring-symbolic", _("Starting"),
                 _("Connecting to tailscaled…"), TRUE, FALSE);
    set_switches(self, FALSE, FALSE);
    update_policy(self);
    update_actions(self);
    update_tray(self, NULL);
}

TsWindow *ts_window_new(AdwApplication *app, const ts_localapi_addr *addr, TsSettings *settings,
                        TsActions *actions)
{
    TsWindow *self = g_object_new(TS_TYPE_WINDOW, "application", app, NULL);

    self->addr = *addr;
    self->settings = settings;
    self->mini_in_use = ts_settings_get_mini_window(settings);
    self->actions = g_object_ref(actions);
    g_signal_connect(actions, "started", G_CALLBACK(on_action_started), self);
    g_signal_connect(actions, "sent", G_CALLBACK(on_action_sent), self);
    g_signal_connect(actions, "done", G_CALLBACK(on_action_done), self);
    self->files = ts_files_new(self, addr, settings);
    g_simple_action_set_state(
        G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(self), "show-offline")),
        g_variant_new_boolean(ts_settings_get_show_offline(settings)));
    show_offline(self, ts_settings_get_show_offline(settings));
    g_signal_connect_object(app, "window-removed", G_CALLBACK(on_window_removed), self, 0);
    ts_window_refresh(self);
    schedule_poll(self, FALSE);
    self->bus = ts_bus_new(addr, on_bus_changed, on_bus_notified, self);
    return self;
}
