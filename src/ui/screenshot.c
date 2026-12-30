#include "ui/screenshot.h"

#include <stdlib.h>
#include <string.h>

#include "core/mullvad.h"
#include "core/sidebar.h"
#include "core/ssh.h"
#include "ui/about.h"
#include "ui/accounts.h"
#include "ui/client.h"
#include "ui/control-server.h"
#include "ui/dbusmenu.h"
#include "ui/exit-node-menu.h"
#include "ui/file-sharing-page.h"
#include "ui/flatpak.h"
#include "ui/mini-window.h"
#include "ui/offer-route.h"
#include "ui/peer-page.h"
#include "ui/preferences.h"
#include "ui/rename-share.h"
#include "ui/search.h"
#include "ui/share-port.h"
#include "ui/sharing-page.h"
#include "ui/tray-icon.h"
#include "ui/tray-status.h"
#include "ui/watcher.h"
#include "ui/window-notify.h"

/* How long tailscaled's state and then every page may take to appear. */
#define TIMEOUT_SECONDS 30
#define MAX_PAGES 36
/* The window's height in the pictures. This device's page can be taller, and its pictures then
 * miss the page's end. */
#define WINDOW_HEIGHT 1100
/* Half of every IPv4 address, which this device offers in the policy run that locks Run as Exit
 * Node alone, and the other half, which that run tries, as with it this device would be an exit
 * node all the same. */
#define OFFERED_HALF "0.0.0.0/1"
#define SPLIT_EXIT_ROUTE "128.0.0.0/1"
/* Connected, the window reads tailscaled's state this many times before it shows a page, each
 * read's traffic sampled a minute after the one before, so that each device's graph has an hour
 * of the traffic the fake makes up between reads (its scenario's "traffic"); later reads are
 * sampled at the last one's time, which changes no graph. */
#define TRAFFIC_READS 61
#define TRAFFIC_READ_GAP (60 * G_USEC_PER_SEC)
/* The user the ssh page types into a device's SSH group, as the user would. */
#define SSH_USER "alex"

/* What a page saves. */
typedef enum {
    SAVE_WINDOW,
    SAVE_MAIN_MENU, /* the main menu, open over the window */
    SAVE_TRAY_MENU, /* the tray icon's menu, as GTK draws it */
    SAVE_MINI,      /* the mini window, in the full window's place */
    SAVE_MINI_EXIT_NODES, /* the mini window's exit node picker, open over it */
    SAVE_MINI_ACCOUNTS,   /* the mini window's account switcher, open over it */
    SAVE_NOTIFICATIONS,   /* notifications Tailspin sends, as GTK draws them */
} Saved;

typedef struct {
    const char *name; /* the file's name, without .png */
    char *peer_id;    /* the device to show: "" for this device, NULL to keep the page shown */
    char *search;     /* what to search the sidebar for, or NULL */
    Saved saved;
    char *switch_to;  /* the account to switch to first, through the window's action, or NULL */
    const char *dialog_action;  /* a window action that presents a dialog first, or NULL */
    const char *dialog_heading; /* that dialog's heading, or an AdwPreferencesDialog's title */
    gboolean send_opened;       /* shows the device chooser for report.pdf, named on the command line */
    gboolean check_network;     /* checks the network, and shows its result */
    gboolean ping;              /* pings the device with its page's button, and shows the replies */
    gboolean no_ping;           /* the device's Ping button can't be pressed, as Mullvad's can't */
    gboolean check_connection;  /* checks the device's connection with its page's Check */
    gboolean mullvad;           /* shows Mullvad's exit nodes, every country open */
    gboolean automatic;         /* shows the Automatic choice */
    gboolean sharing;           /* shows the Web Sharing page: sharing_matches */
    gboolean file_sharing;      /* shows the File Sharing page: file_sharing_matches */
    char *rename;               /* opens this share's Rename dialog over it, typing names into it,
                                 * rename_to last: rename_follows */
    const char *rename_to;
    gboolean change_shares;     /* through the window: presses the open Rename dialog's Rename,
                                 * shares the root folder, and stops the second share, then waits
                                 * for the page to show them: on_shares_changed */
    const char *share_with;     /* types 3000 into Share a Port's dialog, sharing it with "tailnet"
                                 * or "internet": share_port_follows; NULL types nothing */
    gboolean use_recommended;   /* the sidebar offers the exit node recommended, with its Use button */
    char *service;              /* the service whose page to show, or NULL */
    char *pin[2]; /* devices to pin first, in order, with their pages' Pin button, or NULL */
    char *pinned_group[2]; /* the devices the search's Pinned group lists, in order, or NULL */
    gboolean watch;             /* turns the device's Watch switch on, as a click does */
    gboolean ssh;               /* types SSH_USER as its SSH group's user, and presses Open
                                 * Terminal, or Copy Command as in a Flatpak: ssh_opens */
    gboolean policy_rows;       /* checks its rows show what the policies lock or hide */
    gboolean login;             /* checks the login page's Change… is offered as it should be */
    gboolean try_addresses;     /* types addresses into the control server dialog it shows */
    gboolean try_exit_routes;   /* types routes into its route dialog: exit_routes_refused */
    gboolean change_control_server; /* then types the address, and presses Use This Server */
    gboolean about;             /* checks the About window's troubleshooting text: about_follows */
    gboolean traffic;           /* scrolls the device's page to its traffic: traffic_follows */
    char *collapse[2]; /* the groups to collapse through their headings, by their titles, or NULL:
                        * groups_follow */
    char *person;      /* the person a search finds the devices of, by name: person_found */
} Page;

typedef struct {
    TsWindow *window;
    char *folder;
    gboolean switch_account; /* also switch accounts: see ts_screenshot_start */
    gboolean check_network;  /* also check the network: see ts_screenshot_start */
    gboolean ping;           /* also ping a device: see ts_screenshot_start */
    char *policy;            /* the pages show the policies, named after this: see ts_screenshot_start */
    char *control_server;    /* the one page, after changing the control server: see ts_screenshot_start */
    char *connection;        /* the one page, after checking a connection: see ts_screenshot_start */
    char *sharing;           /* the Web Sharing pages alone, named after this: see ts_screenshot_start */
    char *file_sharing;      /* the File Sharing page alone, so named: see ts_screenshot_start */
    gboolean file_sharing_change; /* changes its shares then: see ts_screenshot_start */
    char *groups;            /* the devices by person alone, so named: see ts_screenshot_start */
    gboolean groups_scrolled; /* the sidebar scrolled to its groups, once a frame laid them out */
    GPtrArray *names;        /* the pages' names made for them */
    char *pinged_peer;       /* the device pinged, whose ping goes once its page closes, or NULL */
    char *watched_peer;      /* the device watched, whose notification the notifications show */
    char **launched;         /* the command line the terminal opened last would have run, or NULL */
    int *status;
    Page pages[MAX_PAGES];
    guint n_pages;
    guint next; /* the page being drawn */
    gulong updated_handler;
    gulong network_handler;
    gulong ping_handler;
    gulong connection_handler;
    gulong menus_handler;  /* while an account switch is under way: see on_menus_enabled_changed */
    guint menus_disabled;  /* the mini window's menus whose rows said, as it started, they can't open */
    gboolean menus_wrong;  /* a row that didn't */
    guint traffic_reads;   /* the reads whose traffic was sampled: see TRAFFIC_READS */
    guint network_checks; /* the network page's checks done: two, so its list is rebuilt once */
    gboolean mini_shown;   /* the mini window shows, in the full window's place */
    GtkWidget *target;     /* what the page saves: a window, a menu's popover, or notifications */
    GtkWidget *side_window; /* the window that opens the tray's menu, or shows the notifications,
                             * while its page shows */
    guint frames_to_wait;   /* frames to let pass before saving: see draw_page */
    GdkFrameClock *clock;  /* the target's */
    gint64 shown_in_frame; /* the frame counter when the page was shown */
    gulong paint_handler;
    guint dialog_tick;     /* waits for a dialog to open: see on_dialog_tick */
    guint timeout;
} Screenshots;

/* Destroys the window, which quits the application, as its close button does;
 * closing it while a dialog is open would only close the dialog. */
static void close_window(gpointer window)
{
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
}

/* Closes the menu, or the notifications' window, the page before opened, as the user would. */
static void close_menus(Screenshots *s)
{
    if (s->target != NULL && GTK_IS_POPOVER(s->target))
        gtk_popover_popdown(GTK_POPOVER(s->target));
    s->target = NULL;
    if (s->side_window != NULL) {
        gtk_window_destroy(GTK_WINDOW(s->side_window));
        s->side_window = NULL;
        /* It took the focus, which X gives back to no window: else the window
         * would draw as one in the background. */
        gtk_window_present(GTK_WINDOW(s->window));
    }
}

/* Opens no terminal: keeps the command line one would run, for ssh_opens. */
static void launch_recorded(char *const *argv, gpointer data)
{
    Screenshots *s = data;

    g_strfreev(s->launched);
    s->launched = g_strdupv((char **)argv);
}

/* Opens no terminal, once the run is done. */
static void launch_nothing(char *const *argv, gpointer data)
{
    (void)argv;
    (void)data;
}

/* Whether the window's clipboard holds the text want, as the window put it there. */
static gboolean clipboard_holds(Screenshots *s, const char *want)
{
    GdkContentProvider *content =
        gdk_clipboard_get_content(gtk_widget_get_clipboard(GTK_WIDGET(s->window)));
    GValue value = G_VALUE_INIT;
    gboolean holds;

    g_value_init(&value, G_TYPE_STRING);
    holds = content != NULL && gdk_content_provider_get_value(content, &value, NULL) &&
            g_strcmp0(g_value_get_string(&value), want) == 0;
    g_value_unset(&value);
    return holds;
}

/*
 * Copies the command that logs in to the device with this stable ID, as a Flatpak's Copy Command
 * does in Open Terminal's place, as a user with a space, which the command quotes; checks the
 * clipboard holds that command, saying why if not.
 */
static gboolean ssh_copies(Screenshots *s, const char *id)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(s->window);
    const ts_peer *peer = snapshot != NULL ? ts_status_find_peer(&snapshot->status, id) : NULL;
    const char *host = peer != NULL ? ts_ssh_host(&snapshot->status, &snapshot->prefs, peer) : NULL;
    char *want = g_strdup_printf("ssh -l 'Alex Example' -- %s", host != NULL ? host : "");
    char *why = NULL;
    gboolean ok;

    ok = host != NULL && ts_window_copy_ssh_command(s->window, id, "Alex Example", &why) &&
         clipboard_holds(s, want);
    if (!ok)
        g_printerr("tailspin: Copy Command didn't copy ssh's command to the device, the user "
                   "quoted: %s\n",
                   why != NULL ? why : "the clipboard doesn't hold it");
    g_free(why);
    g_free(want);
    return ok;
}

/* Ends with the window, and so the application. */
static void finish(Screenshots *s, gboolean saved_all)
{
    g_clear_handle_id(&s->timeout, g_source_remove);
    ts_window_set_traffic_clock(s->window, NULL, NULL); /* as s goes before the window */
    ts_window_set_terminal_launch(s->window, launch_nothing, NULL); /* never a terminal */
    if (s->dialog_tick != 0)
        gtk_widget_remove_tick_callback(GTK_WIDGET(s->window), s->dialog_tick);
    close_menus(s);
    g_clear_signal_handler(&s->updated_handler, s->window);
    g_clear_signal_handler(&s->network_handler, s->window);
    g_clear_signal_handler(&s->ping_handler, s->window);
    g_clear_signal_handler(&s->connection_handler, s->window);
    g_clear_signal_handler(&s->menus_handler, s->window);
    if (s->clock != NULL)
        g_clear_signal_handler(&s->paint_handler, s->clock);
    g_clear_object(&s->clock);
    /* After the last picture, as the toast it shows would be in the next, for the device ssh_opens
     * opened a terminal on or copied the command for; not once the run switched to another account,
     * whose devices the device may not be among. */
    for (guint i = 0; saved_all && !s->switch_account && i < s->n_pages; i++) {
        if (s->pages[i].ssh && !ssh_copies(s, s->pages[i].peer_id))
            saved_all = FALSE;
    }
    if (saved_all)
        *s->status = EXIT_SUCCESS;
    for (guint i = 0; i < s->n_pages; i++) {
        g_free(s->pages[i].peer_id);
        g_free(s->pages[i].search);
        g_free(s->pages[i].switch_to);
        g_free(s->pages[i].service);
        g_free(s->pages[i].rename);
        for (size_t j = 0; j < G_N_ELEMENTS(s->pages[i].pin); j++) {
            g_free(s->pages[i].pin[j]);
            g_free(s->pages[i].pinned_group[j]);
            g_free(s->pages[i].collapse[j]);
        }
        g_free(s->pages[i].person);
    }
    g_free(s->pinged_peer);
    g_free(s->watched_peer);
    g_strfreev(s->launched);
    g_free(s->policy);
    g_free(s->control_server);
    g_free(s->connection);
    g_free(s->sharing);
    g_free(s->file_sharing);
    g_free(s->groups);
    g_ptr_array_unref(s->names);
    g_free(s->folder);
    /* From an idle, as the window may be in the middle of a fetch or a frame. */
    g_idle_add_once(close_window, s->window);
    g_free(s);
}

static void fail(Screenshots *s, const char *message)
{
    g_printerr("tailspin: %s\n", message);
    finish(s, FALSE);
}

static gboolean on_timeout(gpointer data)
{
    Screenshots *s = data;

    s->timeout = 0;
    fail(s, "the window took too long to show its pages");
    return G_SOURCE_REMOVE;
}

/* Renders the widget as its last frame drew it into a PNG file. */
static gboolean save_png(GtkWidget *widget, const char *path, GError **error)
{
    GskRenderer *renderer = gtk_native_get_renderer(gtk_widget_get_native(widget));
    GdkPaintable *paintable = gtk_widget_paintable_new(widget);
    /* The frame drawn around a window counts too: at any other size, it would be scaled. */
    int width = gdk_paintable_get_intrinsic_width(paintable);
    int height = gdk_paintable_get_intrinsic_height(paintable);
    graphene_rect_t viewport = GRAPHENE_RECT_INIT(0, 0, (float)width, (float)height);
    GtkSnapshot *snapshot;
    GskRenderNode *node;
    GdkTexture *texture;
    GBytes *png;
    gboolean saved;

    if (width <= 0 || height <= 0 || renderer == NULL) {
        g_object_unref(paintable);
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "The window isn't drawn.");
        return FALSE;
    }
    snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, snapshot, width, height);
    g_object_unref(paintable);
    node = gtk_snapshot_free_to_node(snapshot);
    if (node == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "The window drew nothing.");
        return FALSE;
    }
    /* A window drawn past its bounds, with the shadow GTK draws where a compositing manager runs,
     * is saved whole, as its surface has it. */
    if (GTK_IS_WINDOW(widget) && gsk_render_node_get_node_type(node) == GSK_CLIP_NODE) {
        GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(widget));
        GskRenderNode *child = gsk_render_node_ref(gsk_clip_node_get_child(node));
        double x, y;

        gtk_native_get_surface_transform(GTK_NATIVE(widget), &x, &y);
        gsk_render_node_unref(node);
        node = child;
        viewport = GRAPHENE_RECT_INIT((float)-x, (float)-y, (float)gdk_surface_get_width(surface),
                                      (float)gdk_surface_get_height(surface));
    }
    texture = gsk_renderer_render_texture(renderer, node, &viewport);
    gsk_render_node_unref(node);
    png = gdk_texture_save_to_png_bytes(texture);
    g_object_unref(texture);
    saved = g_file_set_contents(path, g_bytes_get_data(png, NULL), (gssize)g_bytes_get_size(png),
                                error);
    g_bytes_unref(png);
    return saved;
}

/* Whether a menu item has this label, this action (NULL: none) and this string
 * target (NULL: none). */
static gboolean item_is(GMenuModel *menu, int i, const char *want_label, const char *want_action,
                        const char *want_target)
{
    char *label = NULL, *action = NULL;
    GVariant *target = g_menu_model_get_item_attribute_value(menu, i, G_MENU_ATTRIBUTE_TARGET,
                                                             NULL);
    gboolean is;

    g_menu_model_get_item_attribute(menu, i, G_MENU_ATTRIBUTE_LABEL, "s", &label);
    g_menu_model_get_item_attribute(menu, i, G_MENU_ATTRIBUTE_ACTION, "s", &action);
    is = g_strcmp0(label, want_label) == 0 && g_strcmp0(action, want_action) == 0 &&
         (want_target == NULL
              ? target == NULL
              : target != NULL && g_variant_is_of_type(target, G_VARIANT_TYPE_STRING) &&
                    strcmp(g_variant_get_string(target, NULL), want_target) == 0);
    g_free(label);
    g_free(action);
    if (target != NULL)
        g_variant_unref(target);
    return is;
}

/* Whether the accounts' items, a menu section or the tray's submenu, list
 * each saved profile with its ID as target, then the offer to add one, then,
 * while the policies lock them, why, in a line that can't be picked. */
static gboolean accounts_listed(GMenuModel *accounts, const TsSnapshot *snapshot, gboolean add,
                                const char *locked)
{
    int n = (int)snapshot->n_profiles + (add ? 1 : 0);
    gboolean ok = g_menu_model_get_n_items(accounts) == n + (locked != NULL ? 1 : 0);

    for (size_t i = 0; ok && i < snapshot->n_profiles; i++) {
        char *label = ts_account_label(&snapshot->profiles[i]);

        ok = item_is(accounts, (int)i, label, "win.account", snapshot->profiles[i].id);
        g_free(label);
    }
    if (ok && add)
        ok = item_is(accounts, (int)snapshot->n_profiles, TS_ADD_ACCOUNT_LABEL, "win.add-account",
                     NULL);
    if (ok && locked != NULL)
        ok = item_is(accounts, n, locked, "win." TS_WINDOW_WHY_LOCKED, NULL);
    return ok;
}

/* Whether the policies show the item, locked or not. */
static gboolean shown(TsWindow *window, ts_policy_item item)
{
    return ts_window_get_item_state(window, item) != TS_ITEM_HIDDEN;
}

/* Whether the window's action can be done just while the policies let the item be changed. */
static gboolean enabled_as_policy(TsWindow *window, const char *action, ts_policy_item item)
{
    return !g_action_group_get_action_enabled(G_ACTION_GROUP(window), action) ||
           ts_window_get_item_state(window, item) == TS_ITEM_SHOWN;
}

/* Whether the menu's section at i holds, of the items given, those the policies show, in order:
 * each a label, an action and the item that holds it, or TS_POLICY_N_ITEMS for none; each the
 * policies lock followed by why, in a line that can't be picked. */
static gboolean section_shows(TsWindow *window, GMenuModel *menu, int i, const char *const *labels,
                              const char *const *actions, const ts_policy_item *items, int n)
{
    GMenuModel *section = g_menu_model_get_item_link(menu, i, G_MENU_LINK_SECTION);
    int at = 0;
    gboolean ok = section != NULL;

    for (int j = 0; ok && j < n; j++) {
        const char *why;

        if (items[j] != TS_POLICY_N_ITEMS && !shown(window, items[j]))
            continue;
        ok = item_is(section, at++, labels[j], actions[j], NULL) &&
             (items[j] == TS_POLICY_N_ITEMS || enabled_as_policy(window, actions[j] + 4, items[j]));
        why = items[j] != TS_POLICY_N_ITEMS ? ts_window_get_item_reason(window, items[j]) : NULL;
        if (ok && why != NULL)
            ok = item_is(section, at++, why, "win." TS_WINDOW_WHY_LOCKED, NULL) &&
                 !g_action_group_get_action_enabled(G_ACTION_GROUP(window), TS_WINDOW_WHY_LOCKED);
    }
    ok = ok && g_menu_model_get_n_items(section) == at;
    g_clear_object(&section);
    return ok;
}

/*
 * Whether the main menu shows what the window read: first Use Exit Node, Show
 * Offline Devices and Mini Window; then an "Accounts" section with an item for each saved
 * profile, the current one checked by the account action's state, then the
 * offer to add one while a saved one is current; or no such section while
 * there's nothing to list; then the admin console and Log Out; then
 * Preferences, Refresh, About Tailspin and Quit. What the policies hide isn't
 * there, and what they lock can't be done.
 */
static gboolean main_menu_matches(TsWindow *window, GtkWidget *popover)
{
    static const char *const view_labels[] = {"Use _Exit Node", "Show _Offline Devices",
                                              "_Mini Window"};
    static const char *const view_actions[] = {"win.use-exit-node", "win.show-offline",
                                               "win.mini-window"};
    static const ts_policy_item view_items[] = {TS_POLICY_EXIT_NODES, TS_POLICY_N_ITEMS,
                                                TS_POLICY_N_ITEMS};
    static const char *const tailnet_labels[] = {"Open the _Admin Console", "_Log Out…"};
    static const char *const tailnet_actions[] = {"win.admin-console", "win.logout"};
    static const ts_policy_item tailnet_items[] = {TS_POLICY_ADMIN_CONSOLE, TS_POLICY_LOG_OUT};
    static const char *const app_labels[] = {"_Preferences", "_Refresh", "A_bout Tailspin",
                                             "_Quit"};
    static const char *const app_actions[] = {"win.preferences", "win.refresh", "win.about",
                                              "app.quit"};
    static const ts_policy_item app_items[] = {TS_POLICY_N_ITEMS, TS_POLICY_N_ITEMS,
                                               TS_POLICY_N_ITEMS, TS_POLICY_N_ITEMS};
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    GMenuModel *menu = gtk_popover_menu_get_menu_model(GTK_POPOVER_MENU(popover));
    gboolean add, listed, ok;
    GMenuModel *section;
    GVariant *state;

    if (menu == NULL || g_menu_model_get_n_items(menu) < 3 || snapshot == NULL)
        return FALSE;
    if (!section_shows(window, menu, 0, view_labels, view_actions, view_items, 3))
        return FALSE;
    listed = item_is(menu, 1, "Accounts", NULL, NULL);
    if (g_menu_model_get_n_items(menu) < (listed ? 4 : 3) ||
        !section_shows(window, menu, listed ? 2 : 1, tailnet_labels, tailnet_actions, tailnet_items,
                       2))
        return FALSE;
    if (!section_shows(window, menu, listed ? 3 : 2, app_labels, app_actions, app_items, 4) ||
        !g_action_group_get_action_enabled(G_ACTION_GROUP(window), "about"))
        return FALSE;
    add = snapshot->have_profiles && ts_accounts_offer_add(&snapshot->profile);
    if (!snapshot->have_profiles || (snapshot->n_profiles == 0 && !add) ||
        !shown(window, TS_POLICY_ACCOUNTS))
        return !listed;
    if (!listed ||
        g_action_group_get_action_enabled(G_ACTION_GROUP(window), "account") !=
            (ts_window_get_item_state(window, TS_POLICY_ACCOUNTS) == TS_ITEM_SHOWN) ||
        !enabled_as_policy(window, "add-account", TS_POLICY_ACCOUNTS))
        return FALSE;
    state = g_action_group_get_action_state(G_ACTION_GROUP(window), "account");
    ok = state != NULL && g_variant_is_of_type(state, G_VARIANT_TYPE_STRING) &&
         strcmp(g_variant_get_string(state, NULL), snapshot->profile.id) == 0;
    if (state != NULL)
        g_variant_unref(state);
    section = g_menu_model_get_item_link(menu, 1, G_MENU_LINK_SECTION);
    ok = ok && section != NULL &&
         accounts_listed(section, snapshot, add,
                         ts_window_get_item_reason(window, TS_POLICY_ACCOUNTS));
    g_clear_object(&section);
    return ok;
}

static gsize layout_n_children(GVariant *item)
{
    GVariant *children = g_variant_get_child_value(item, 2);
    gsize n = g_variant_n_children(children);

    g_variant_unref(children);
    return n;
}

/* The i-th child of an item of a dbusmenu layout, (ia{sv}av), or NULL. */
static GVariant *layout_child(GVariant *item, gsize i)
{
    GVariant *children = g_variant_get_child_value(item, 2);
    GVariant *child = NULL;

    if (i < g_variant_n_children(children)) {
        GVariant *boxed = g_variant_get_child_value(children, i);

        child = g_variant_get_variant(boxed);
        g_variant_unref(boxed);
    }
    g_variant_unref(children);
    return child;
}

/*
 * Whether an item of a dbusmenu layout reads as given: its label, or a
 * separator if label is NULL, whether it can be picked, and its checkbox or
 * radio button ("" for none), with whether that's on.
 */
static gboolean layout_item_is(GVariant *item, const char *label, gboolean enabled,
                               const char *toggle, gboolean on)
{
    GVariant *props;
    const char *s;
    gboolean b, is;
    gint32 state;

    if (item == NULL)
        return FALSE;
    props = g_variant_get_child_value(item, 1);
    if (label == NULL)
        is = g_variant_lookup(props, "type", "&s", &s) && strcmp(s, "separator") == 0;
    else
        is = g_variant_lookup(props, "label", "&s", &s) && strcmp(s, label) == 0 &&
             (g_variant_lookup(props, "enabled", "b", &b) ? b : TRUE) == enabled &&
             (g_variant_lookup(props, "toggle-type", "&s", &s) ? strcmp(s, toggle) == 0
                                                                : toggle[0] == '\0') &&
             (toggle[0] == '\0' || (g_variant_lookup(props, "toggle-state", "i", &state) &&
                                    state == (on ? 1 : 0)));
    g_variant_unref(props);
    return is;
}

/* Whether the tray's Accounts submenu lists the accounts, the current one picked, which can be
 * picked while enabled, then, while the policies lock them, why, in a line that can't be. */
static gboolean tray_accounts_listed(GVariant *submenu, const TsSnapshot *snapshot, gboolean add,
                                     gboolean enabled, const char *locked)
{
    gsize n = snapshot->n_profiles + (add ? 1 : 0) + (locked != NULL ? 1 : 0);
    gboolean ok = layout_item_is(submenu, "_Accounts", TRUE, "", FALSE) &&
                  layout_n_children(submenu) == n;

    for (gsize i = 0; ok && i < n; i++) {
        GVariant *item = layout_child(submenu, i);

        if (i < snapshot->n_profiles) {
            char *label = ts_account_label(&snapshot->profiles[i]);

            ok = layout_item_is(item, label, enabled, "radio",
                                strcmp(snapshot->profiles[i].id, snapshot->profile.id) == 0);
            g_free(label);
        } else if (add && i == snapshot->n_profiles) {
            ok = layout_item_is(item, TS_ADD_ACCOUNT_LABEL, enabled, "", FALSE);
        } else {
            ok = layout_item_is(item, locked, FALSE, "", FALSE);
        }
        if (item != NULL)
            g_variant_unref(item);
    }
    return ok;
}

/*
 * Whether the tray's menu, as it goes to the tray over D-Bus, shows what the
 * window read: Open Tailspin and Mini Window; Connected, on while tailscaled wants to run; Use
 * Exit Node, on while an exit node is in use, and offered while there's one to
 * turn on or off; This Device, with its name and address; the accounts in a
 * submenu, as the main menu lists them; Quit. What the policies hide isn't
 * there, and what they lock can't be picked. Prints it, for CI's log.
 */
static gboolean tray_menu_matches(TsWindow *window)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    GtkApplication *app = gtk_window_get_application(GTK_WINDOW(window));
    ts_item_state exit_node = ts_window_get_item_state(window, TS_POLICY_EXIT_NODES);
    const char *exit_why = ts_window_get_item_reason(window, TS_POLICY_EXIT_NODES);
    GVariant *layout, *items[11] = {NULL};
    gboolean accounts, add, ok;
    TsDbusMenu *menu;
    char *device, *printed;
    gsize n, i = 0;

    if (snapshot == NULL || app == NULL)
        return FALSE;
    menu = ts_dbus_menu_new(ts_window_get_tray_menu(window), G_ACTION_GROUP(app),
                            G_ACTION_GROUP(window));
    layout = ts_dbus_menu_get_layout(menu, NULL);
    ts_dbus_menu_free(menu);
    printed = g_variant_print(layout, FALSE);
    g_print("tray menu: %s\n", printed);
    g_free(printed);
    add = snapshot->have_profiles && ts_accounts_offer_add(&snapshot->profile);
    accounts = snapshot->have_profiles && (snapshot->n_profiles > 0 || add) &&
               shown(window, TS_POLICY_ACCOUNTS);
    n = (accounts ? 10 : 8) - (exit_node == TS_ITEM_HIDDEN ? 1 : 0) + (exit_why != NULL ? 1 : 0);
    for (gsize j = 0; j < n; j++)
        items[j] = layout_child(layout, j);
    device = ts_tray_device_label(snapshot);
    ok = layout_n_children(layout) == n &&
         layout_item_is(items[i++], "_Open Tailspin", TRUE, "", FALSE) &&
         layout_item_is(items[i++], "_Mini Window", TRUE, "", FALSE) &&
         layout_item_is(items[i++], NULL, TRUE, "", FALSE) &&
         layout_item_is(items[i++], "_Connected", TRUE, "checkmark", snapshot->prefs.want_running);
    if (ok && exit_node != TS_ITEM_HIDDEN)
        ok = layout_item_is(items[i++], "Use _Exit Node",
                            exit_node == TS_ITEM_SHOWN &&
                                ts_use_exit_node_available(&snapshot->prefs, &snapshot->status,
                                                           &snapshot->suggestion),
                            "checkmark", ts_prefs_uses_exit_node(&snapshot->prefs));
    if (ok && exit_why != NULL) /* why it's locked, which can't be picked */
        ok = layout_item_is(items[i++], exit_why, FALSE, "", FALSE);
    ok = ok && layout_item_is(items[i++], device, ts_tray_device_address(snapshot) != NULL, "", FALSE) &&
         layout_item_is(items[i++], NULL, TRUE, "", FALSE);
    if (ok && accounts) {
        ok = tray_accounts_listed(items[i], snapshot, add,
                                  ts_window_get_item_state(window, TS_POLICY_ACCOUNTS) ==
                                      TS_ITEM_SHOWN,
                                  ts_window_get_item_reason(window, TS_POLICY_ACCOUNTS)) &&
             layout_item_is(items[i + 1], NULL, TRUE, "", FALSE);
        i += 2;
    }
    ok = ok && i == n - 1 && layout_item_is(items[i], "_Quit", TRUE, "", FALSE);
    g_free(device);
    for (gsize j = 0; j < n; j++) {
        if (items[j] != NULL)
            g_variant_unref(items[j]);
    }
    g_variant_unref(layout);
    return ok;
}

/* ---- The mini window ---- */

static GtkWidget *find_action_button(GtkWidget *widget, const char *action);

/* The rows the window draws, in order. */
static void collect_rows(GtkWidget *widget, GPtrArray *rows)
{
    if (!gtk_widget_is_drawable(widget))
        return;
    if (ADW_IS_ACTION_ROW(widget)) {
        g_ptr_array_add(rows, widget);
        return;
    }
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child))
        collect_rows(child, rows);
}

/* The first widget of this type in widget, itself included, or NULL. */
static GtkWidget *find_of_type(GtkWidget *widget, GType type)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE(widget, type))
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_of_type(child, type);
        if (found != NULL)
            return found;
    }
    return NULL;
}

/* Whether the i-th row reads title, then subtitle, and has name, or else title, and subtitle, then
 * why, while the policies lock its menu, as its name and description for screen readers, as
 * GTK_A11Y=test keeps them; prints it for CI's log. */
static gboolean row_reads(GPtrArray *rows, guint i, const char *name, const char *title,
                          const char *subtitle, const char *why)
{
    const char *got_title, *got_subtitle;
    char *description = why != NULL ? g_strdup_printf("%s. %s", subtitle, why) : g_strdup(subtitle);
    char *wrong_name, *wrong_description;
    gboolean reads;

    if (i >= rows->len) {
        g_free(description);
        return FALSE;
    }
    got_title = adw_preferences_row_get_title(ADW_PREFERENCES_ROW(rows->pdata[i]));
    got_subtitle = adw_action_row_get_subtitle(ADW_ACTION_ROW(rows->pdata[i]));
    wrong_name = gtk_test_accessible_check_property(rows->pdata[i], GTK_ACCESSIBLE_PROPERTY_LABEL,
                                                    name != NULL ? name : title);
    wrong_description = gtk_test_accessible_check_property(
        rows->pdata[i], GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, description);
    g_print("mini window: row %u: \"%s\", \"%s\"%s%s%s%s\n", i, got_title, got_subtitle,
            wrong_name != NULL ? ", name: " : "", wrong_name != NULL ? wrong_name : "",
            wrong_description != NULL ? ", description: " : "",
            wrong_description != NULL ? wrong_description : "");
    reads = g_strcmp0(got_title, title) == 0 && g_strcmp0(got_subtitle, subtitle) == 0 &&
            wrong_name == NULL && wrong_description == NULL;
    g_free(wrong_name);
    g_free(wrong_description);
    g_free(description);
    return reads;
}

/* Whether the mini window is as tall as its rows, which come after it first shows, as Tailspin starts:
 * it grew to show them all. */
static gboolean mini_fits(GtkWidget *mini)
{
    GtkWidget *content = adw_window_get_content(ADW_WINDOW(mini));
    int natural = 0;

    gtk_widget_measure(content, GTK_ORIENTATION_VERTICAL, gtk_widget_get_width(content), NULL, &natural,
                       NULL, NULL);
    return gtk_widget_get_height(content) >= natural;
}

/* Whether a row opens its menu with a menu button, and a screen reader reads it as opening a menu,
 * and not as disabled. */
static gboolean row_opens(GPtrArray *rows, guint i)
{
    AdwActionRow *row = i < rows->len ? rows->pdata[i] : NULL;
    GtkWidget *button = row != NULL ? adw_action_row_get_activatable_widget(row) : NULL;
    char *wrong_popup, *wrong_state;
    gboolean opens;

    if (button == NULL)
        return FALSE;
    wrong_popup = gtk_test_accessible_check_property(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_HAS_POPUP,
                                                     TRUE);
    wrong_state = gtk_test_accessible_check_state(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_STATE_DISABLED, FALSE);
    opens = GTK_IS_MENU_BUTTON(button) && gtk_widget_is_sensitive(button) &&
            gtk_list_box_row_get_activatable(GTK_LIST_BOX_ROW(row)) && wrong_popup == NULL &&
            wrong_state == NULL;
    g_free(wrong_popup);
    g_free(wrong_state);
    return opens;
}

/* Whether a row whose menu the policies hide only names what it shows: its menu button hidden, it
 * opens nothing, and a screen reader reads it as opening no menu, and not as disabled. */
static gboolean row_names_only(GPtrArray *rows, guint i)
{
    AdwActionRow *row = i < rows->len ? rows->pdata[i] : NULL;
    GtkWidget *button = row != NULL ? adw_action_row_get_activatable_widget(row) : NULL;
    char *wrong_popup, *wrong_state;
    gboolean names;

    if (button == NULL)
        return FALSE;
    wrong_popup = gtk_test_accessible_check_property(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_HAS_POPUP,
                                                     FALSE);
    wrong_state = gtk_test_accessible_check_state(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_STATE_DISABLED, FALSE);
    names = !gtk_widget_get_visible(button) && !gtk_list_box_row_get_activatable(GTK_LIST_BOX_ROW(row)) &&
            wrong_popup == NULL && wrong_state == NULL;
    g_free(wrong_popup);
    g_free(wrong_state);
    return names;
}

/* Whether a row whose menu the policies lock opens nothing and says why: its menu button shown,
 * greyed, it and the row with why as their tooltips, as the full window's Use buttons say it; the row
 * still the keyboard's stop, read as disabled and as opening no menu; its description says why too
 * (see row_reads). */
static gboolean row_locked(GPtrArray *rows, guint i, const char *why)
{
    AdwActionRow *row = i < rows->len ? rows->pdata[i] : NULL;
    GtkWidget *button = row != NULL ? adw_action_row_get_activatable_widget(row) : NULL;
    char *wrong_popup, *wrong_state;
    gboolean locked;

    if (button == NULL || why == NULL)
        return FALSE;
    wrong_popup = gtk_test_accessible_check_property(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_HAS_POPUP,
                                                     FALSE);
    wrong_state = gtk_test_accessible_check_state(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_STATE_DISABLED, TRUE);
    locked = gtk_widget_get_visible(button) && !gtk_widget_is_sensitive(button) &&
             !gtk_list_box_row_get_activatable(GTK_LIST_BOX_ROW(row)) && gtk_widget_is_sensitive(GTK_WIDGET(row)) &&
             gtk_widget_get_focusable(GTK_WIDGET(row)) &&
             g_strcmp0(gtk_widget_get_tooltip_text(button), why) == 0 &&
             g_strcmp0(gtk_widget_get_tooltip_text(GTK_WIDGET(row)), why) == 0 && wrong_popup == NULL &&
             wrong_state == NULL;
    g_free(wrong_popup);
    g_free(wrong_state);
    return locked;
}

/*
 * Whether the keyboard reaches each of targets in the window, moving the focus with Tab, Shift+Tab
 * and the arrow keys, as GTK moves it for them, from wherever it got to, and round again past the
 * end, as a window does; and stops at nothing in a menu button, whose inner button has no name for
 * screen readers, as the rows that open the menus are the stops.
 */
static gboolean keyboard_reaches(GtkWidget *window, GtkWidget *const *targets, guint n)
{
    static const GtkDirectionType moves[] = {GTK_DIR_TAB_FORWARD, GTK_DIR_TAB_BACKWARD, GTK_DIR_UP,
                                             GTK_DIR_DOWN, GTK_DIR_LEFT, GTK_DIR_RIGHT};
    GtkRoot *root = GTK_ROOT(window);
    GPtrArray *reached = g_ptr_array_new();
    gboolean all = TRUE;

    g_ptr_array_add(reached, NULL); /* nothing focused yet */
    for (guint i = 0; i < reached->len; i++) {
        for (size_t m = 0; m < G_N_ELEMENTS(moves); m++) {
            GtkWidget *focus;

            gtk_root_set_focus(root, reached->pdata[i]);
            if (!gtk_widget_child_focus(window, moves[m])) {
                gtk_root_set_focus(root, NULL);
                gtk_widget_child_focus(window, moves[m]);
            }
            focus = gtk_root_get_focus(root);
            if (focus != NULL && !g_ptr_array_find(reached, focus, NULL))
                g_ptr_array_add(reached, focus);
        }
    }
    gtk_root_set_focus(root, NULL);
    for (guint j = 1; j < reached->len; j++) {
        if (gtk_widget_get_ancestor(reached->pdata[j], GTK_TYPE_MENU_BUTTON) != NULL) {
            g_print("mini window: the keyboard stops in a menu button\n");
            all = FALSE;
        }
    }
    for (guint i = 0; i < n; i++) {
        gboolean found = FALSE;

        for (guint j = 1; j < reached->len && !found; j++)
            found = reached->pdata[j] == targets[i];
        if (!found)
            g_print("mini window: the keyboard doesn't reach a %s\n", G_OBJECT_TYPE_NAME(targets[i]));
        all = all && found;
    }
    g_ptr_array_unref(reached);
    return all;
}

/*
 * Whether the mini window shows what the window read, as the tray does: the connection's state
 * over the tailnet's name, connected, as its switch shows, while tailscaled wants to run; this
 * device's name over its address; the exit node in use, as this device's page names it; the
 * account in use, while the main menu lists the accounts. Each of its controls is a stop for the
 * keyboard, and has a name for screen readers, as GTK_A11Y=test keeps them: the switch, the copy
 * button and the full window's button, and the rows, whose names and descriptions say what they
 * show. As the policies have them, the exit node's and the account's menus open, their actions
 * enabled just while the policies show them as without one, and their rows say why they're
 * locked; the exit node's row, whose menu they hide, still names it.
 */
static gboolean mini_matches(TsWindow *window, GtkWidget *mini)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    const char *address = ts_tray_device_address(snapshot);
    gboolean accounts = ts_window_get_accounts_menu(window) != NULL;
    ts_item_state exit_node = ts_window_get_item_state(window, TS_POLICY_EXIT_NODES);
    ts_item_state account = ts_window_get_item_state(window, TS_POLICY_ACCOUNTS);
    const char *exit_why = ts_window_get_item_reason(window, TS_POLICY_EXIT_NODES);
    const char *account_why = ts_window_get_item_reason(window, TS_POLICY_ACCOUNTS);
    GtkWidget *sw, *copy, *full, *targets[5];
    GPtrArray *rows;
    char *device, *title, *exit_label;
    gboolean ok;
    guint i = 0, n_targets = 0;

    if (snapshot == NULL)
        return FALSE;
    rows = g_ptr_array_new();
    collect_rows(mini, rows);
    device = g_strdup_printf("This device, %s", snapshot->status.self.name);
    /* A new profile, before its login finishes, is no account yet: see the mini window's update_account. */
    title = !snapshot->have_profiles          ? NULL
            : snapshot->profile.id[0] != '\0' ? ts_account_title(&snapshot->profile)
                                              : g_strdup("None");
    exit_label = ts_exit_node_label(&snapshot->status, &snapshot->prefs);
    sw = find_of_type(mini, GTK_TYPE_SWITCH);
    copy = find_action_button(mini, "win.copy-address");
    full = find_action_button(mini, "win.present");
    /* Connected or not, it's in the tailnet: the state's details are its name. */
    ok = row_reads(rows, i++, NULL, ts_tray_state_text(snapshot), snapshot->status.tailnet, NULL) &&
         sw != NULL &&
         gtk_widget_is_ancestor(sw, rows->pdata[0]) &&
         !gtk_switch_get_active(GTK_SWITCH(sw)) == !snapshot->prefs.want_running &&
         gtk_widget_is_sensitive(sw);
    if (address != NULL)
        ok = row_reads(rows, i++, device, snapshot->status.self.name, address, NULL) && ok && copy != NULL &&
             gtk_widget_is_ancestor(copy, rows->pdata[i - 1]) && gtk_widget_is_sensitive(copy);
    ok = row_reads(rows, i, NULL, "Exit Node", exit_label, exit_why) &&
         (exit_node == TS_ITEM_HIDDEN  ? row_names_only(rows, i)
          : exit_node == TS_ITEM_SHOWN ? row_opens(rows, i)
                                       : row_locked(rows, i, exit_why)) &&
         g_action_group_get_action_enabled(G_ACTION_GROUP(window), "exit-node") == (exit_node == TS_ITEM_SHOWN) &&
         ok;
    i++;
    if (accounts) {
        ok = row_reads(rows, i, NULL, "Account", title, account_why) &&
             (account == TS_ITEM_SHOWN ? row_opens(rows, i) : row_locked(rows, i, account_why)) &&
             g_action_group_get_action_enabled(G_ACTION_GROUP(window), "account") == (account == TS_ITEM_SHOWN) &&
             ok;
        i++;
    }
    ok = ok && i == rows->len && full != NULL;
    if (ok) {
        targets[n_targets++] = sw;
        targets[n_targets++] = rows->pdata[address != NULL ? 2 : 1];
        targets[n_targets++] = full;
        if (copy != NULL && address != NULL)
            targets[n_targets++] = copy;
        if (accounts)
            targets[n_targets++] = rows->pdata[rows->len - 1];
        ok = keyboard_reaches(mini, targets, n_targets);
    }
    if (ok && (!gtk_test_accessible_has_relation(GTK_ACCESSIBLE(sw), GTK_ACCESSIBLE_RELATION_LABELLED_BY) ||
               !gtk_test_accessible_has_property(GTK_ACCESSIBLE(full), GTK_ACCESSIBLE_PROPERTY_LABEL) ||
               (address != NULL &&
                !gtk_test_accessible_has_property(GTK_ACCESSIBLE(copy), GTK_ACCESSIBLE_PROPERTY_LABEL)))) {
        g_print("mini window: a control has no name for screen readers\n");
        ok = FALSE;
    }
    g_free(exit_label);
    g_free(title);
    g_free(device);
    g_ptr_array_unref(rows);
    return ok;
}

/* Whether the focus is on an item of an open menu, a popover, as the keyboard picks its items there:
 * not on the popover's own scrolled window, which screen readers have no name for. */
static gboolean menu_has_focus(GtkWidget *popover)
{
    GtkWidget *focus = gtk_root_get_focus(gtk_widget_get_root(popover));
    GtkAccessibleRole role;

    if (focus == NULL || !gtk_widget_is_ancestor(focus, popover))
        return FALSE;
    role = gtk_accessible_get_accessible_role(GTK_ACCESSIBLE(focus));
    return role == GTK_ACCESSIBLE_ROLE_MENU_ITEM || role == GTK_ACCESSIBLE_ROLE_MENU_ITEM_CHECKBOX ||
           role == GTK_ACCESSIBLE_ROLE_MENU_ITEM_RADIO;
}

/* Whether a menu, its sections and submenus, has an item with this string target. */
static gboolean menu_has_target(GMenuModel *menu, const char *target)
{
    gboolean found = FALSE;

    for (int i = 0; i < g_menu_model_get_n_items(menu) && !found; i++) {
        GVariant *value = g_menu_model_get_item_attribute_value(menu, i, G_MENU_ATTRIBUTE_TARGET,
                                                                G_VARIANT_TYPE_STRING);
        GMenuLinkIter *links = g_menu_model_iterate_item_links(menu, i);
        GMenuModel *link;

        found = value != NULL && strcmp(g_variant_get_string(value, NULL), target) == 0;
        while (!found && g_menu_link_iter_get_next(links, NULL, &link)) {
            found = menu_has_target(link, target);
            g_object_unref(link);
        }
        g_object_unref(links);
        if (value != NULL)
            g_variant_unref(value);
    }
    return found;
}

/* Whether the picker offers the exit node tailscaled recommends, if it's online, under Off, alone in
 * a section, saying so; prints it for CI's log. */
static gboolean recommended_offered(const TsSnapshot *snapshot, GMenuModel *shown)
{
    const ts_peer *recommended = ts_suggestion_find(&snapshot->suggestion, &snapshot->status);
    GMenuModel *section;
    GVariant *target;
    char *label = NULL, *escaped, *want;
    gboolean offered;

    if (recommended == NULL) {
        g_print("exit node picker: none recommended\n");
        return TRUE;
    }
    g_print("exit node picker: %s recommended\n", recommended->name);
    section = g_menu_model_get_n_items(shown) > 1 ? g_menu_model_get_item_link(shown, 1, G_MENU_LINK_SECTION)
                                                   : NULL;
    if (section == NULL || g_menu_model_get_n_items(section) != 1) {
        g_clear_object(&section);
        return FALSE;
    }
    g_menu_model_get_item_attribute(section, 0, G_MENU_ATTRIBUTE_LABEL, "s", &label);
    target = g_menu_model_get_item_attribute_value(section, 0, G_MENU_ATTRIBUTE_TARGET, G_VARIANT_TYPE_STRING);
    escaped = ts_menu_escape(recommended->name);
    want = g_strdup_printf("%s (recommended)", escaped);
    offered = g_strcmp0(label, want) == 0 && target != NULL &&
              strcmp(g_variant_get_string(target, NULL), recommended->id) == 0;
    if (target != NULL)
        g_variant_unref(target);
    g_free(want);
    g_free(escaped);
    g_free(label);
    g_object_unref(section);
    return offered;
}

/* Whether the mini window's exit node picker lists what tailscaled showed, the exit node the prefs
 * choose picked: an item has it as target; the one recommended under Off; prints its items for CI's
 * log. */
static gboolean exit_nodes_match(TsWindow *window, GtkWidget *popover)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    GMenuModel *shown = gtk_popover_menu_get_menu_model(GTK_POPOVER_MENU(popover));
    GMenu *want;
    GVariant *state;
    ts_pins pins;
    char *shown_shape, *want_shape;
    gboolean ok;

    if (snapshot == NULL || shown == NULL)
        return FALSE;
    pins = ts_window_get_pins(window);
    want = ts_exit_node_menu_new(snapshot, &pins, "win.exit-node");
    shown_shape = ts_menu_shape(shown);
    want_shape = ts_menu_shape(G_MENU_MODEL(want));
    g_print("exit node picker: %s\n", shown_shape);
    state = g_action_group_get_action_state(G_ACTION_GROUP(window), "exit-node");
    ok = strcmp(shown_shape, want_shape) == 0 &&
         g_action_group_get_action_enabled(G_ACTION_GROUP(window), "exit-node") && state != NULL &&
         strcmp(g_variant_get_string(state, NULL), ts_exit_node_choice(snapshot)) == 0 &&
         menu_has_target(shown, ts_exit_node_choice(snapshot)) && recommended_offered(snapshot, shown);
    if (state != NULL)
        g_variant_unref(state);
    g_free(want_shape);
    g_free(shown_shape);
    g_object_unref(want);
    return ok;
}

/* One of the tailnet's exit nodes, not the one in use, whose going online or offline changes what
 * the picker lists; NULL if there's none. */
static ts_peer *exit_node_to_change(TsSnapshot *snapshot)
{
    for (size_t i = 0; snapshot != NULL && i < snapshot->status.n_peers; i++) {
        ts_peer *peer = &snapshot->status.peers[i];

        if (peer->exit_node_option && !peer->exit_node && !ts_peer_is_mullvad(peer))
            return peer;
    }
    return NULL;
}

/*
 * Whether a change to what the open picker lists leaves it as it is, open, with the focus in it, as
 * replacing its model would close it under the user: one of the tailnet's exit nodes going online
 * or offline, here, in the window's snapshot, put back as it was after.
 */
static gboolean picker_stays_open(TsWindow *window, GtkWidget *popover)
{
    TsSnapshot *snapshot = (TsSnapshot *)ts_window_get_snapshot(window);
    TsMiniWindow *mini = ts_window_get_mini(window);
    ts_peer *node = exit_node_to_change(snapshot);
    gboolean stays;

    if (node == NULL)
        return TRUE; /* nothing to change it with */
    node->online = !node->online;
    ts_mini_window_update(mini, snapshot);
    stays = ts_mini_window_popup_exit_nodes(mini) == popover && gtk_widget_get_visible(popover) &&
            menu_has_focus(popover);
    node->online = !node->online;
    ts_mini_window_update(mini, snapshot);
    return stays;
}

/*
 * Whether the picker, closing after what it lists changed while it was open, gives the keyboard's
 * focus back to its row at once, while its popover is replaced at once, as when it closes as its
 * action is disabled: GTK, which gives the focus back at its next frame, would then move it on to
 * the next control. The same change as picker_stays_open's, put back after; then opens the picker
 * again, as it was. Returns it, open, with the focus in it, else NULL.
 */
static GtkWidget *picker_gives_focus_back(TsWindow *window, GtkWidget *popover)
{
    TsSnapshot *snapshot = (TsSnapshot *)ts_window_get_snapshot(window);
    TsMiniWindow *mini = ts_window_get_mini(window);
    ts_peer *node = exit_node_to_change(snapshot);
    GtkWidget *row = gtk_widget_get_ancestor(popover, ADW_TYPE_ACTION_ROW);
    gboolean back;

    if (node == NULL)
        return popover; /* nothing to change it with */
    g_object_ref(popover);
    node->online = !node->online;
    ts_mini_window_update(mini, snapshot);
    gtk_popover_popdown(GTK_POPOVER(popover));
    ts_mini_window_update(mini, snapshot);
    /* Replaced, the closed popover has no parent. */
    back = gtk_widget_get_parent(popover) == NULL && row != NULL &&
           gtk_root_get_focus(gtk_widget_get_root(row)) == row;
    g_object_unref(popover);
    node->online = !node->online;
    ts_mini_window_update(mini, snapshot);
    popover = ts_mini_window_popup_exit_nodes(mini);
    return back && popover != NULL && gtk_widget_get_visible(popover) && menu_has_focus(popover) ? popover
                                                                                                 : NULL;
}

/*
 * Whether the picker, offering Off alone, as while no exit node is offered, keeps the keyboard's
 * focus on Off as Down, Up, Tab and Shift+Tab move it: GTK's popover menu moves the focus round its
 * items, and with one, with none to move to, its scrolled window took it, from which the next key
 * left the open menu. Here every exit node in the window's snapshot stops being one, and Mullvad's
 * go, put back as they were after; then opens the picker again, as it was. Returns it, open, with
 * the focus in it, else NULL.
 */
static GtkWidget *lone_item_keeps_focus(TsWindow *window, GtkWidget *popover)
{
    static const GtkDirectionType moves[] = {GTK_DIR_DOWN, GTK_DIR_UP, GTK_DIR_TAB_FORWARD, GTK_DIR_TAB_BACKWARD,
                                             GTK_DIR_DOWN};
    TsSnapshot *snapshot = (TsSnapshot *)ts_window_get_snapshot(window);
    TsMiniWindow *mini = ts_window_get_mini(window);
    size_t n_peers = snapshot->status.n_peers, n_mullvad = snapshot->status.n_mullvad;
    bool *was = g_new(bool, 2 * n_peers + 1);
    GtkWidget *off;
    gboolean kept;

    gtk_popover_popdown(GTK_POPOVER(popover));
    for (size_t i = 0; i < n_peers; i++) {
        ts_peer *peer = &snapshot->status.peers[i];

        was[2 * i] = peer->exit_node;
        was[2 * i + 1] = peer->exit_node_option;
        peer->exit_node = peer->exit_node_option = false;
    }
    snapshot->status.n_mullvad = 0;
    ts_mini_window_update(mini, snapshot);
    popover = ts_mini_window_popup_exit_nodes(mini);
    off = popover != NULL && menu_has_focus(popover) ? gtk_root_get_focus(gtk_widget_get_root(popover)) : NULL;
    kept = off != NULL && g_menu_model_get_n_items(gtk_popover_menu_get_menu_model(GTK_POPOVER_MENU(popover))) == 1;
    for (size_t i = 0; kept && i < G_N_ELEMENTS(moves); i++) {
        gtk_widget_child_focus(popover, moves[i]);
        kept = gtk_root_get_focus(gtk_widget_get_root(popover)) == off;
    }
    if (popover != NULL)
        gtk_popover_popdown(GTK_POPOVER(popover));
    for (size_t i = 0; i < n_peers; i++) {
        snapshot->status.peers[i].exit_node = was[2 * i];
        snapshot->status.peers[i].exit_node_option = was[2 * i + 1];
    }
    snapshot->status.n_mullvad = n_mullvad;
    g_free(was);
    ts_mini_window_update(mini, snapshot);
    popover = ts_mini_window_popup_exit_nodes(mini);
    return kept && popover != NULL && gtk_widget_get_visible(popover) && menu_has_focus(popover) ? popover
                                                                                                 : NULL;
}

/*
 * Whether the account switcher, closing, gives the keyboard's focus back to its row at once, while
 * the menu of accounts is rebuilt in place at once, as the full window rebuilds it when the accounts
 * change, which removes the item that had the focus: GTK, which gives the focus back at its next
 * frame, would then move it on from that item, to nothing past the last row. The same items go back
 * in; then opens the switcher again, as it was. Returns it, open, with the focus in it, else NULL.
 */
static GtkWidget *accounts_give_focus_back(TsWindow *window, GtkWidget *popover)
{
    GMenuModel *accounts = ts_window_get_accounts_menu(window);
    GtkWidget *row = gtk_widget_get_ancestor(popover, ADW_TYPE_ACTION_ROW);
    GPtrArray *items;
    gboolean back;

    if (!G_IS_MENU(accounts))
        return NULL;
    gtk_popover_popdown(GTK_POPOVER(popover));
    items = g_ptr_array_new_with_free_func(g_object_unref);
    for (int i = 0; i < g_menu_model_get_n_items(accounts); i++)
        g_ptr_array_add(items, g_menu_item_new_from_model(accounts, i));
    g_menu_remove_all(G_MENU(accounts));
    for (guint i = 0; i < items->len; i++)
        g_menu_append_item(G_MENU(accounts), items->pdata[i]);
    g_ptr_array_unref(items);
    back = row != NULL && gtk_root_get_focus(gtk_widget_get_root(row)) == row;
    popover = ts_mini_window_popup_accounts(ts_window_get_mini(window));
    return back && popover != NULL && gtk_widget_get_visible(popover) && menu_has_focus(popover) ? popover
                                                                                                 : NULL;
}

/*
 * Whether a row hidden with the keyboard's focus in it first gives the focus to a row that shows, as
 * GTK, which moves it only at the window's next frame, would leave it on the hidden row for a dialog
 * opening before then to keep and give back; and whether the focus given back to the hidden row, as
 * such a dialog gives it back as it closes, goes on to a row that shows: this device's row, here,
 * hidden as the window's snapshot loses this device, put back as it was after.
 */
static gboolean hidden_row_gives_focus_up(TsWindow *window)
{
    TsSnapshot *snapshot = (TsSnapshot *)ts_window_get_snapshot(window);
    TsMiniWindow *mini = ts_window_get_mini(window);
    GPtrArray *rows = g_ptr_array_new();
    GtkWidget *state, *device;
    gboolean up;

    collect_rows(GTK_WIDGET(mini), rows);
    if (ts_tray_device_address(snapshot) == NULL || rows->len < 2) {
        g_ptr_array_unref(rows);
        return TRUE; /* no row of this device to hide */
    }
    state = rows->pdata[0];
    device = rows->pdata[1];
    g_ptr_array_unref(rows);
    gtk_widget_grab_focus(device);
    up = gtk_root_get_focus(GTK_ROOT(mini)) == device;
    snapshot->status.have_self = FALSE;
    ts_mini_window_update(mini, snapshot);
    up = up && !gtk_widget_get_visible(device) && gtk_root_get_focus(GTK_ROOT(mini)) == state;
    /* As libadwaita's dialogs give it back, which don't look whether it shows. */
    gtk_window_set_focus(GTK_WINDOW(mini), device);
    up = up && gtk_root_get_focus(GTK_ROOT(mini)) == state;
    snapshot->status.have_self = TRUE;
    ts_mini_window_update(mini, snapshot);
    return up;
}

/* Whether the mini window's account switcher is the main menu's accounts, the one in use picked. */
static gboolean accounts_match(TsWindow *window, GtkWidget *popover)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    GVariant *state = g_action_group_get_action_state(G_ACTION_GROUP(window), "account");
    gboolean ok = snapshot != NULL && snapshot->have_profiles && state != NULL &&
                  gtk_popover_menu_get_menu_model(GTK_POPOVER_MENU(popover)) ==
                      ts_window_get_accounts_menu(window) &&
                  strcmp(g_variant_get_string(state, NULL), snapshot->profile.id) == 0;

    if (state != NULL)
        g_variant_unref(state);
    return ok;
}

/* Opens the tray's menu as GTK draws it, from a window of its own that has the
 * window's actions: there's no tray here, and a tray draws it its own way. */
static GtkWidget *popup_tray_menu(Screenshots *s)
{
    GtkWidget *button = gtk_menu_button_new();

    s->side_window = gtk_window_new();
    gtk_window_set_application(GTK_WINDOW(s->side_window),
                               gtk_window_get_application(GTK_WINDOW(s->window)));
    gtk_window_set_title(GTK_WINDOW(s->side_window), "Tailspin's Tray Menu");
    gtk_widget_insert_action_group(s->side_window, "win", G_ACTION_GROUP(s->window));
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(button), "open-menu-symbolic");
    /* The model after the button is in the window, whose actions its items then find. */
    gtk_window_set_child(GTK_WINDOW(s->side_window), button);
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(button), ts_window_get_tray_menu(s->window));
    gtk_window_present(GTK_WINDOW(s->side_window));
    gtk_menu_button_popup(GTK_MENU_BUTTON(button));
    return GTK_WIDGET(gtk_menu_button_get_popover(GTK_MENU_BUTTON(button)));
}

/* A notification as a desktop shows one, as GTK draws it: Tailspin's icon, if one is installed,
 * and its name, over the notification's summary and body; with room around it for its shadow. */
static GtkWidget *notification_card(GtkWidget *window, const char *summary, const char *body)
{
    GtkIconTheme *theme = gtk_icon_theme_get_for_display(gtk_widget_get_display(window));
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *name = gtk_label_new(TS_ABOUT_NAME);
    GtkWidget *title = gtk_label_new(summary);
    GtkWidget *text = gtk_label_new(body);

    gtk_widget_add_css_class(card, "card");
    gtk_widget_set_size_request(card, 360, -1);
    gtk_widget_set_margin_start(card, 12);
    gtk_widget_set_margin_end(card, 12);
    gtk_widget_set_margin_top(card, 12);
    gtk_widget_set_margin_bottom(card, 12);
    if (gtk_icon_theme_has_icon(theme, TS_APP_ID)) {
        GtkWidget *icon = gtk_image_new_from_icon_name(TS_APP_ID);

        gtk_image_set_pixel_size(GTK_IMAGE(icon), 16);
        gtk_box_append(GTK_BOX(header), icon);
    }
    gtk_widget_add_css_class(name, "caption");
    gtk_widget_add_css_class(name, "dim-label");
    gtk_box_append(GTK_BOX(header), name);
    gtk_widget_set_margin_start(header, 14);
    gtk_widget_set_margin_end(header, 14);
    gtk_widget_set_margin_top(header, 12);
    gtk_widget_set_margin_bottom(header, 2);
    gtk_box_append(GTK_BOX(card), header);
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    gtk_widget_add_css_class(title, "heading");
    gtk_widget_set_margin_start(title, 14);
    gtk_widget_set_margin_end(title, 14);
    gtk_box_append(GTK_BOX(card), title);
    gtk_label_set_xalign(GTK_LABEL(text), 0);
    gtk_label_set_wrap(GTK_LABEL(text), TRUE);
    /* Else it would ask for all of its line, and the window would give it that. */
    gtk_label_set_max_width_chars(GTK_LABEL(text), 40);
    gtk_widget_set_margin_start(text, 14);
    gtk_widget_set_margin_end(text, 14);
    gtk_widget_set_margin_bottom(text, 14);
    gtk_box_append(GTK_BOX(card), text);
    return card;
}

/* Shows, in a window of their own, the notification Tailspin sends as this device needs to log in
 * again, while files wait for it, the one it sends as they come, and, for the device watched, the
 * one it sends as that comes online, as a desktop stacks them; returns what holds them, to save. */
static GtkWidget *show_notifications(Screenshots *s)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(s->window);
    const ts_notices login = {.login_needed = true};
    const ts_peer *watched = snapshot != NULL && s->watched_peer != NULL
                                 ? ts_watch_find(&snapshot->status, s->watched_peer)
                                 : NULL;
    GtkWidget *list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    const char *summary, *body;

    s->side_window = gtk_window_new();
    gtk_window_set_application(GTK_WINDOW(s->side_window),
                               gtk_window_get_application(GTK_WINDOW(s->window)));
    gtk_window_set_title(GTK_WINDOW(s->side_window), "Tailspin's Notifications");
    /* The window's colour behind the cards, as every other page has its own: a dark style's card is
     * nearly clear. */
    gtk_widget_add_css_class(list, "background");
    ts_window_connection_notice(&login, &summary, &body);
    gtk_box_append(GTK_BOX(list), notification_card(s->side_window, summary, body));
    if (snapshot != NULL && snapshot->have_files && snapshot->n_files > 0) {
        char *files_summary, *files_body;

        ts_window_files_notice(&snapshot->files[0], snapshot->n_files, &files_summary,
                               &files_body);
        gtk_box_append(GTK_BOX(list),
                       notification_card(s->side_window, files_summary, files_body));
        g_free(files_summary);
        g_free(files_body);
    }
    if (watched != NULL) {
        ts_path path = ts_peer_path(watched);
        char *watch_summary, *watch_body;

        ts_watcher_notice(watched, TS_WATCH_ONLINE | (path != TS_PATH_NONE ? TS_WATCH_PATH : 0u),
                          path, &watch_summary, &watch_body);
        gtk_box_append(GTK_BOX(list),
                       notification_card(s->side_window, watch_summary, watch_body));
        g_free(watch_summary);
        g_free(watch_body);
    }
    gtk_window_set_child(GTK_WINDOW(s->side_window), list);
    gtk_window_present(GTK_WINDOW(s->side_window));
    return list;
}

/* Paints a StatusNotifierItem pixmap, (iiay), at (x, y), as a tray reads it. */
static void paint_pixmap(cairo_t *cr, GVariant *pixmap, double x, double y)
{
    GVariant *bytes = g_variant_get_child_value(pixmap, 2);
    cairo_surface_t *surface;
    const guint8 *argb;
    unsigned char *data;
    gint32 width, height;
    int stride;
    gsize n;

    g_variant_get_child(pixmap, 0, "i", &width);
    g_variant_get_child(pixmap, 1, "i", &height);
    argb = g_variant_get_fixed_array(bytes, &n, 1);
    surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    cairo_surface_flush(surface);
    data = cairo_image_surface_get_data(surface);
    stride = cairo_image_surface_get_stride(surface);
    for (gint32 y_ = 0; y_ < height; y_++) {
        for (gint32 x_ = 0; x_ < width && (gsize)(y_ * width + x_ + 1) * 4 <= n; x_++) {
            const guint8 *p = argb + (gsize)(y_ * width + x_) * 4;
            guint32 alpha = p[0];
            guint32 pixel = alpha << 24 | (p[1] * alpha / 255) << 16 | (p[2] * alpha / 255) << 8 |
                            (p[3] * alpha / 255);

            memcpy(data + (gsize)y_ * (gsize)stride + (gsize)x_ * 4, &pixel, sizeof pixel);
        }
    }
    cairo_surface_mark_dirty(surface);
    cairo_set_source_surface(cr, surface, x, y);
    cairo_paint(cr);
    cairo_surface_destroy(surface);
    g_variant_unref(bytes);
}

/* Saves the tray icon's pixmaps, as a tray gets them, at three of their sizes,
 * off, on and through an exit node, on a dark panel and a light one. */
static gboolean save_tray_icons(const char *path, GError **error)
{
    static const int sizes[] = {16, 24, 48};
    static const double panels[2][3] = {{0.14, 0.12, 0.19}, {0.96, 0.96, 0.96}};
    const int gap = 12, row = 72, cell = 16 + 24 + 48 + 2 * gap;
    int width = gap + TS_TRAY_ICON_COUNT * (cell + 2 * gap), height = 2 * row;
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    cairo_t *cr = cairo_create(surface);
    cairo_status_t status;

    for (int panel = 0; panel < 2; panel++) {
        cairo_rectangle(cr, 0, panel * row, width, row);
        cairo_set_source_rgb(cr, panels[panel][0], panels[panel][1], panels[panel][2]);
        cairo_fill(cr);
        for (int icon = 0; icon < TS_TRAY_ICON_COUNT; icon++) {
            GVariant *pixmaps = g_variant_ref_sink(ts_tray_icon_pixmaps((ts_tray_icon)icon));
            int x = gap + icon * (cell + 2 * gap);

            for (size_t i = 0; i < G_N_ELEMENTS(sizes); i++) {
                for (gsize j = 0; j < g_variant_n_children(pixmaps); j++) {
                    GVariant *pixmap = g_variant_get_child_value(pixmaps, j);
                    gint32 size;

                    g_variant_get_child(pixmap, 0, "i", &size);
                    if (size == sizes[i])
                        paint_pixmap(cr, pixmap, x, panel * row + (row - size) / 2);
                    g_variant_unref(pixmap);
                }
                x += sizes[i] + gap;
            }
            g_variant_unref(pixmaps);
        }
    }
    cairo_destroy(cr);
    status = cairo_surface_write_to_png(surface, path);
    cairo_surface_destroy(surface);
    if (status != CAIRO_STATUS_SUCCESS) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", cairo_status_to_string(status));
        return FALSE;
    }
    return TRUE;
}

/*
 * Whether the window's last frame drew its page in full. A dialog the window
 * presents opens a frame or two after it's mapped, in libadwaita 1.5 on the
 * second tick, as it takes the focus; the mini window grows to its rows once
 * they come.
 */
static gboolean page_drawn(Screenshots *s)
{
    AdwDialog *dialog;
    GtkWidget *focus;

    if (s->target != NULL && s->target == GTK_WIDGET(ts_window_get_mini(s->window)))
        return mini_fits(s->target);
    if (s->target != GTK_WIDGET(s->window))
        return TRUE;
    dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(s->window));
    if (dialog == NULL)
        return TRUE;
    focus = gtk_root_get_focus(GTK_ROOT(s->window));
    return focus != NULL &&
           (focus == GTK_WIDGET(dialog) || gtk_widget_is_ancestor(focus, GTK_WIDGET(dialog)));
}

/* The row with this title the window draws, a dialog's in it too, or NULL. */
static GtkWidget *find_row(GtkWidget *widget, const char *title)
{
    if (!gtk_widget_is_drawable(widget))
        return NULL;
    if (ADW_IS_PREFERENCES_ROW(widget) &&
        g_strcmp0(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(widget)), title) == 0)
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_row(child, title);
        if (found != NULL)
            return found;
    }
    return NULL;
}

/* Whether widget, the one found for an item or NULL, is drawn as the policies show the item, and
 * can be changed while they let it be, and usable says it could be without them. */
static gboolean widget_follows(TsWindow *window, GtkWidget *widget, ts_policy_item item,
                               gboolean usable)
{
    ts_item_state state = ts_window_get_item_state(window, item);

    if (state == TS_ITEM_HIDDEN)
        return widget == NULL;
    return widget != NULL && gtk_widget_is_sensitive(widget) == (state == TS_ITEM_SHOWN && usable);
}

/* Whether the row with this title follows the policies: see widget_follows. */
static gboolean row_follows(TsWindow *window, const char *title, ts_policy_item item,
                            gboolean usable)
{
    return widget_follows(window, find_row(GTK_WIDGET(window), title), item, usable);
}

static GtkWidget *find_button(GtkWidget *widget, const char *label);

/* The icon button the window draws with this tooltip, or NULL. */
static GtkWidget *find_icon_button(GtkWidget *widget, const char *tooltip)
{
    if (!gtk_widget_is_drawable(widget))
        return NULL;
    if (GTK_IS_BUTTON(widget) && g_strcmp0(gtk_widget_get_tooltip_text(widget), tooltip) == 0)
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_icon_button(child, tooltip);
        if (found != NULL)
            return found;
    }
    return NULL;
}

/* The group with this title the window draws, or NULL. */
static GtkWidget *find_group(GtkWidget *widget, const char *title)
{
    if (!gtk_widget_is_drawable(widget))
        return NULL;
    if (ADW_IS_PREFERENCES_GROUP(widget) &&
        g_strcmp0(adw_preferences_group_get_title(ADW_PREFERENCES_GROUP(widget)), title) == 0)
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_group(child, title);
        if (found != NULL)
            return found;
    }
    return NULL;
}

/* The graph the window draws, an image to screen readers: a device's traffic. */
static GtkWidget *find_graph(GtkWidget *widget)
{
    if (!gtk_widget_is_drawable(widget))
        return NULL;
    if (GTK_IS_DRAWING_AREA(widget) &&
        gtk_accessible_get_accessible_role(GTK_ACCESSIBLE(widget)) == GTK_ACCESSIBLE_ROLE_IMG)
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_graph(child);
        if (found != NULL)
            return found;
    }
    return NULL;
}

/* Whether the device's page shows its traffic over the whole made-up hour, which the fake made
 * up both ways, its graph and the graph's row, where the keyboard's focus goes, giving screen
 * readers its summary as their description, and its legend how fast each way goes now; prints
 * the summary for CI's log. */
static gboolean traffic_follows(TsWindow *window, const char *id)
{
    GtkWidget *group = find_group(GTK_WIDGET(window), "Traffic");
    GtkWidget *graph = group != NULL ? find_graph(group) : NULL;
    GtkWidget *row = graph != NULL ? gtk_widget_get_ancestor(graph, GTK_TYPE_LIST_BOX_ROW) : NULL;
    const ts_traffic *traffic = ts_window_get_traffic(window);
    ts_traffic_hour hour;
    char *summary, *wrong, *wrong_row;
    gboolean follows;

    if (row == NULL || traffic == NULL || !ts_traffic_get_hour(traffic, id, &hour))
        return FALSE;
    summary = ts_traffic_describe(&hour);
    if (summary == NULL)
        return FALSE;
    wrong = gtk_test_accessible_check_property(GTK_ACCESSIBLE(graph),
                                               GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, summary);
    wrong_row = gtk_test_accessible_check_property(GTK_ACCESSIBLE(row),
                                                   GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, summary);
    g_print("traffic: %s%s%s%s%s\n", summary, wrong != NULL ? " But the graph reads: " : "",
            wrong != NULL ? wrong : "", wrong_row != NULL ? " But its row reads: " : "",
            wrong_row != NULL ? wrong_row : "");
    follows = wrong == NULL && wrong_row == NULL &&
              gtk_test_accessible_has_property(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_LABEL) &&
              hour.since == hour.end - TS_TRAFFIC_SPAN && hour.rx_total > 0 && hour.tx_total > 0 &&
              hour.have_now && find_row(group, "Receiving") != NULL &&
              find_row(group, "Sending") != NULL;
    g_free(wrong);
    g_free(wrong_row);
    free(summary);
    return follows;
}

/*
 * Whether a click on another device's notification, as one watched gets, shows that device's page,
 * the keyboard's focus kept on the traffic graph's row, which then tells screen readers that
 * device's traffic, not the one it told; then shows id's page again, the focus taken off, though
 * without the ping it showed, which the other device's page dropped. Prints that device's summary
 * for CI's log.
 */
static gboolean click_shows_device(TsWindow *window, const char *id)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    const ts_traffic *traffic = ts_window_get_traffic(window);
    GtkWidget *group = find_group(GTK_WIDGET(window), "Traffic");
    GtkWidget *graph = group != NULL ? find_graph(group) : NULL;
    GtkWidget *row = graph != NULL ? gtk_widget_get_ancestor(graph, GTK_TYPE_LIST_BOX_ROW) : NULL;
    const char *other = NULL;
    ts_traffic_hour hour;
    char *kind, *summary, *wrong;
    gboolean shows;

    for (size_t i = 0; snapshot != NULL && traffic != NULL && i < snapshot->status.n_peers; i++) {
        const char *peer = snapshot->status.peers[i].id;

        if (other == NULL && strcmp(peer, id) != 0 && ts_traffic_get_hour(traffic, peer, &hour) &&
            hour.since < hour.end)
            other = peer;
    }
    if (row == NULL || other == NULL)
        return FALSE;
    if (!gtk_widget_grab_focus(row) || !gtk_widget_has_focus(row)) {
        g_printerr("notification's click: the graph's row can't take the keyboard's focus, as the "
                   "window isn't the active one, which this check needs\n");
        return FALSE;
    }
    /* A watched device's notifications are of this kind, as window.c names them. */
    kind = g_strconcat("watch ", other, NULL);
    ts_window_open_notification(window, kind);
    g_free(kind);
    summary = ts_traffic_get_hour(traffic, other, &hour) ? ts_traffic_describe(&hour) : NULL;
    wrong = summary != NULL ? gtk_test_accessible_check_property(
                                  GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, summary)
                            : NULL;
    g_print("notification's click: %s%s%s\n", summary != NULL ? summary : "(no summary)",
            wrong != NULL ? " But the graph's row reads: " : "", wrong != NULL ? wrong : "");
    shows = summary != NULL && wrong == NULL && gtk_widget_has_focus(row);
    gtk_root_set_focus(gtk_widget_get_root(row), NULL);
    ts_window_show_peer(window, id);
    g_free(wrong);
    free(summary);
    return shows;
}

/* Whether the window still has the traffic of a device whose traffic a page showed. */
static gboolean traffic_kept(Screenshots *s)
{
    const ts_traffic *traffic = ts_window_get_traffic(s->window);
    ts_traffic_hour hour;

    for (guint i = 0; traffic != NULL && i < s->n_pages; i++) {
        if (s->pages[i].traffic && ts_traffic_get_hour(traffic, s->pages[i].peer_id, &hour))
            return TRUE;
    }
    return FALSE;
}

/* Whether this device offers route, as prefs list it. */
static gboolean offers(const ts_prefs *prefs, const char *route)
{
    for (size_t i = 0; i < prefs->n_advertise_routes; i++) {
        if (strcmp(prefs->advertise_routes[i], route) == 0)
            return TRUE;
    }
    return FALSE;
}

/* A subnet route this device offers, not an exit node's default route, or NULL. */
static const char *offered_route(const ts_prefs *prefs)
{
    for (size_t i = 0; i < prefs->n_advertise_routes; i++) {
        if (!ts_route_is_exit(prefs->advertise_routes[i]))
            return prefs->advertise_routes[i];
    }
    return NULL;
}

/*
 * Whether this device's page shows the routes it offers, one at least, as the policies show
 * offering them: every route still listed; Offer… and each route's Stop Offering hidden, or
 * drawn, and usable while the policies let them be, the group saying why they're locked.
 */
static gboolean routes_follow(TsWindow *window, const ts_prefs *prefs)
{
    ts_item_state state = ts_window_get_item_state(window, TS_POLICY_OFFER_ROUTES);
    const char *why = ts_window_get_item_reason(window, TS_POLICY_OFFER_ROUTES);
    GtkWidget *group = find_group(GTK_WIDGET(window), "Offered Subnet Routes");
    GtkWidget *offer, *stop;

    if (offered_route(prefs) == NULL || group == NULL)
        return FALSE;
    offer = find_button(group, "Offer…");
    stop = find_icon_button(group, "Stop Offering");
    for (size_t i = 0; i < prefs->n_advertise_routes; i++) {
        if (!ts_route_is_exit(prefs->advertise_routes[i]) &&
            find_row(group, prefs->advertise_routes[i]) == NULL)
            return FALSE;
    }
    if (state == TS_ITEM_HIDDEN)
        return offer == NULL && stop == NULL;
    return offer != NULL && stop != NULL &&
           gtk_widget_is_sensitive(offer) == (state == TS_ITEM_SHOWN) &&
           gtk_widget_is_sensitive(stop) == (state == TS_ITEM_SHOWN) &&
           (why == NULL ||
            g_strcmp0(adw_preferences_group_get_description(ADW_PREFERENCES_GROUP(group)), why) == 0);
}

/* Whether the login page's Change… shows as the policies have the control server: not at all
 * while they hide it, and usable only while they let it be changed, and this device is logged
 * out, holding no login. */
static gboolean login_follows(TsWindow *window)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);

    return widget_follows(window, find_button(GTK_WIDGET(window), "Change…"),
                          TS_POLICY_CONTROL_SERVER,
                          snapshot != NULL &&
                              ts_logged_out(snapshot->status.backend_state, &snapshot->prefs));
}

static gboolean sidebar_follows(TsWindow *window);

/* Whether a widget the window draws is the sensitive, as the policies have item, and usable says it
 * could be without them. */
static gboolean sensitive_as_policy(TsWindow *window, GtkWidget *widget, ts_policy_item item,
                                    gboolean usable)
{
    return gtk_widget_is_sensitive(widget) ==
           (ts_window_get_item_state(window, item) == TS_ITEM_SHOWN && usable);
}

/* The stop buttons the window draws, in order. */
static void collect_stops(GtkWidget *widget, GPtrArray *stops)
{
    if (!gtk_widget_is_drawable(widget))
        return;
    if (GTK_IS_BUTTON(widget) && g_object_get_data(G_OBJECT(widget), "share") != NULL)
        g_ptr_array_add(stops, widget);
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child))
        collect_stops(child, stops);
}

/*
 * Whether the Web Sharing page lists what tailscaled shares, a row for each share titled with its
 * link, or a row that says nothing is shared, and says why it can't share, if it can't; whether
 * Share a Port… can be pressed just while it can, and the policies let it, and each share's stop
 * button, but a terminal's, follows them, Funnel's for those the internet reaches: drawn but while
 * they hide it, and sensitive just while they let it be, and this user is the operator.
 */
static gboolean sharing_matches(TsWindow *window)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    const char *problem = ts_sharing_problem_text(ts_sharing_unavailable(snapshot));
    GtkWidget *share = find_button(GTK_WIDGET(window), "Share a Port…");
    GPtrArray *stops = g_ptr_array_new();
    guint next = 0;
    gboolean ok = share != NULL &&
                  sensitive_as_policy(window, share, TS_POLICY_SERVE, problem == NULL) &&
                  (problem == NULL || find_row(GTK_WIDGET(window), problem) != NULL) &&
                  (!snapshot->have_shares || snapshot->shares.n_shares > 0 ||
                   find_row(GTK_WIDGET(window), "This device shares nothing") != NULL);

    collect_stops(GTK_WIDGET(window), stops);
    for (size_t i = 0; ok && snapshot->have_shares && i < snapshot->shares.n_shares; i++) {
        const ts_share *share_i = &snapshot->shares.shares[i];
        char *link = ts_share_link(share_i, snapshot->status.self.dns_name);
        ts_policy_item item = share_i->funnel && ts_window_get_item_state(window, TS_POLICY_FUNNEL) !=
                                                     TS_ITEM_SHOWN
                                  ? TS_POLICY_FUNNEL
                                  : TS_POLICY_SERVE;

        ok = link != NULL && find_row(GTK_WIDGET(window), link) != NULL;
        free(link);
        if (share_i->foreground || ts_window_get_item_state(window, item) == TS_ITEM_HIDDEN)
            continue;
        ok = ok && next < stops->len &&
             sensitive_as_policy(window, g_ptr_array_index(stops, next), item,
                                 !snapshot->profiles_refused);
        next++;
    }
    ok = ok && next == stops->len;
    g_ptr_array_unref(stops);
    return ok;
}

/* The File Sharing page's Rename and Stop Sharing buttons, as they're drawn, in order. */
static void collect_share_buttons(GtkWidget *widget, GPtrArray *buttons)
{
    if (!gtk_widget_is_drawable(widget))
        return;
    if (GTK_IS_BUTTON(widget) &&
        g_object_get_data(G_OBJECT(widget), TS_FILE_SHARING_SHARE) != NULL)
        g_ptr_array_add(buttons, widget);
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child))
        collect_share_buttons(child, buttons);
}

/*
 * Whether the File Sharing page lists the folders tailscaled shares, a row for each titled with its
 * name, with its Rename and Stop Sharing, or a row that says none is shared, and says why it can't
 * share, if it can't; whether Add Folder…, Rename and Stop Sharing can be pressed just while it
 * can, and the policies let them; and whether Open in Files can be pressed just while other
 * devices' folders can be opened, the row above it saying why while they can't.
 */
static gboolean file_sharing_matches(TsWindow *window)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    ts_file_sharing_problem problem = ts_file_sharing_unavailable(snapshot);
    const char *text = ts_file_sharing_problem_text(problem);
    const char *access = ts_drive_access_problem(snapshot);
    GtkWidget *add = find_button(GTK_WIDGET(window), "Add Folder…");
    GtkWidget *open = find_button(GTK_WIDGET(window), "Open in Files");
    GtkWidget *others = find_row(GTK_WIDGET(window), "Folders shared with this device");
    GPtrArray *buttons = g_ptr_array_new();
    gboolean usable = problem == TS_FILE_SHARING_AVAILABLE;
    size_t shares = snapshot->have_drive ? snapshot->drive.n_shares : 0;
    gboolean ok = add != NULL && open != NULL && others != NULL &&
                  sensitive_as_policy(window, add, TS_POLICY_TAILDRIVE, usable) &&
                  gtk_widget_is_sensitive(open) == (access == NULL) &&
                  (access == NULL ||
                   g_strcmp0(adw_action_row_get_subtitle(ADW_ACTION_ROW(others)), access) == 0) &&
                  (text == NULL || find_row(GTK_WIDGET(window), text) != NULL) &&
                  (!snapshot->have_drive || shares > 0 ||
                   find_row(GTK_WIDGET(window), "This device shares no folders") != NULL);

    collect_share_buttons(GTK_WIDGET(window), buttons);
    ok = ok && buttons->len == 2 * shares;
    for (size_t i = 0; ok && i < shares; i++) {
        const char *name = snapshot->drive.shares[i].name;

        ok = find_row(GTK_WIDGET(window), name) != NULL;
        for (guint j = 2 * (guint)i; ok && j < 2 * (guint)i + 2; j++) {
            GtkWidget *button = g_ptr_array_index(buttons, j);

            ok = g_strcmp0(g_object_get_data(G_OBJECT(button), TS_FILE_SHARING_SHARE), name) == 0 &&
                 sensitive_as_policy(window, button, TS_POLICY_TAILDRIVE, usable);
        }
    }
    g_ptr_array_unref(buttons);
    return ok;
}

/* The Rename dialog, on top: its name's row, and the label that says why it can't rename, after the
 * note under the list; FALSE if it isn't so. */
static gboolean rename_rows(TsWindow *window, AdwDialog **dialog, GtkWidget **entry,
                            GtkWidget **problem)
{
    GtkWidget *box, *list, *note;

    *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window));
    box = ADW_IS_ALERT_DIALOG(*dialog) ? adw_alert_dialog_get_extra_child(ADW_ALERT_DIALOG(*dialog))
                                       : NULL;
    list = box != NULL ? gtk_widget_get_first_child(box) : NULL;
    if (!GTK_IS_LIST_BOX(list))
        return FALSE;
    *entry = GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 0));
    note = gtk_widget_get_next_sibling(list);
    *problem = note != NULL ? gtk_widget_get_next_sibling(note) : NULL;
    return ADW_IS_ENTRY_ROW(*entry) && GTK_IS_LABEL(*problem);
}

/* Whether the Rename dialog takes text: Rename can be pressed, and says no problem; or, if not,
 * whether it says why, as shown. */
static gboolean rename_takes(AdwDialog *dialog, GtkWidget *entry, GtkWidget *problem,
                             const char *text, gboolean takes, gboolean shown)
{
    gtk_editable_set_text(GTK_EDITABLE(entry), text);
    return adw_alert_dialog_get_response_enabled(ADW_ALERT_DIALOG(dialog), "rename") == takes &&
           gtk_widget_get_visible(problem) == shown;
}

/*
 * Whether the Rename dialog, on top, for the share named name, takes the names tailscaled takes,
 * and the others don't have: it opens with the name as it is, which it can't rename to; it refuses
 * a name with a character tailscaled refuses, and another share's, typed in capitals, which
 * tailscaled keeps in lower case, saying why; it says nothing of a blank name, which it can't
 * rename to either; and it takes to, typed last, a name none has.
 */
static gboolean rename_follows(TsWindow *window, const char *name, const char *to)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    AdwDialog *dialog;
    GtkWidget *entry, *problem;
    char *other = NULL;
    gboolean ok;

    if (!rename_rows(window, &dialog, &entry, &problem) ||
        strcmp(gtk_editable_get_text(GTK_EDITABLE(entry)), name) != 0 ||
        adw_alert_dialog_get_response_enabled(ADW_ALERT_DIALOG(dialog), "rename") ||
        gtk_widget_get_visible(problem))
        return FALSE;
    for (size_t i = 0; snapshot->have_drive && i < snapshot->drive.n_shares && other == NULL; i++) {
        if (strcmp(snapshot->drive.shares[i].name, name) != 0)
            other = g_ascii_strup(snapshot->drive.shares[i].name, -1);
    }
    ok = rename_takes(dialog, entry, problem, "my-docs", FALSE, TRUE) &&
         (other == NULL || rename_takes(dialog, entry, problem, other, FALSE, TRUE)) &&
         rename_takes(dialog, entry, problem, "  ", FALSE, FALSE) &&
         rename_takes(dialog, entry, problem, to, TRUE, FALSE);
    g_free(other);
    return ok;
}

/* The name a share's Rename dialog takes in the full run, and in the run that changes the shares,
 * which gives the first share it; and the folder that run shares, the root, which every computer
 * has, and which tailscaled names "folder". */
#define RENAME_TO "My Docs (2)"
#define CHANGE_RENAME_TO "Old Backups"
#define CHANGE_SHARED "/"

/* Changes the shares through the window, as the user would: presses the Rename dialog's Rename,
 * open with CHANGE_RENAME_TO typed, shares CHANGE_SHARED as Add Folder… would, on the account
 * shown, and stops the second share as its Stop Sharing would. Returns what went wrong, or NULL. */
static const char *change_shares(TsWindow *window)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    const char *account = snapshot->have_profiles ? snapshot->profile.id : NULL;
    AdwDialog *dialog;
    GtkWidget *entry, *problem, *rename;
    GFile *folder;
    char *second;

    if (!snapshot->have_drive || snapshot->drive.n_shares < 2 ||
        !rename_rows(window, &dialog, &entry, &problem) ||
        strcmp(gtk_editable_get_text(GTK_EDITABLE(entry)), CHANGE_RENAME_TO) != 0)
        return "the Rename dialog wasn't open, with the new name typed, over two shares";
    rename = find_button(GTK_WIDGET(dialog), "_Rename");
    if (rename == NULL || !gtk_widget_is_sensitive(rename))
        return "the Rename dialog's Rename can't be pressed";
    /* Copied, as the changes may have the window show what it reads in place of what it shows. */
    second = g_strdup(snapshot->drive.shares[1].name);
    /* As a click does, at once: the dialog closes, and answers "rename". */
    g_signal_emit_by_name(rename, "clicked");
    folder = g_file_new_for_path(CHANGE_SHARED);
    ts_window_share_folder(window, folder, account);
    g_object_unref(folder);
    ts_window_stop_sharing_folder(window, second);
    g_free(second);
    return NULL;
}

/* The dialog that shares a port, on top: its rows, through its extra child, a box of a list of
 * the local port, whom to share with and the HTTPS port, then the link's label, then the
 * problem's; FALSE if it isn't so. */
static gboolean share_port_rows(TsWindow *window, AdwDialog **dialog, GtkWidget **local,
                                GtkWidget **whom, guint16 *port, GtkWidget **link,
                                GtkWidget **problem)
{
    GtkWidget *port_row;

    GtkWidget *box, *list;

    *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window));
    box = ADW_IS_ALERT_DIALOG(*dialog) ? adw_alert_dialog_get_extra_child(ADW_ALERT_DIALOG(*dialog))
                                       : NULL;
    list = box != NULL ? gtk_widget_get_first_child(box) : NULL;
    if (!GTK_IS_LIST_BOX(list))
        return FALSE;
    *local = GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 0));
    *whom = GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 1));
    port_row = GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 2));
    *link = gtk_widget_get_next_sibling(list);
    *problem = *link != NULL ? gtk_widget_get_next_sibling(*link) : NULL;
    if (!ADW_IS_ENTRY_ROW(*local) || !ADW_IS_COMBO_ROW(*whom) || !ADW_IS_COMBO_ROW(port_row) ||
        !GTK_IS_LABEL(*link) || !GTK_IS_LABEL(*problem) ||
        adw_combo_row_get_selected(ADW_COMBO_ROW(port_row)) >= TS_SERVE_N_PORTS)
        return FALSE;
    *port = ts_serve_ports[adw_combo_row_get_selected(ADW_COMBO_ROW(port_row))];
    return TRUE;
}

/*
 * Whether Share a Port's dialog, on top, offers an HTTPS port nothing takes, refuses what isn't a
 * port, and, with 3000 typed and shared with whom, "tailnet" or "internet", enables Share as the
 * tailnet's policy lets this device share with the internet, saying why not, and names the link
 * the share will have; it's left with 3000 typed, shared with whom, as its page is drawn.
 */
static gboolean share_port_follows(TsWindow *window, const char *whom)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    gboolean internet = strcmp(whom, "internet") == 0;
    AdwDialog *dialog;
    GtkWidget *local, *whom_row, *link, *problem;
    guint16 port;
    gboolean allowed;

    if (!share_port_rows(window, &dialog, &local, &whom_row, &port, &link, &problem) ||
        ts_shares_port_taken(&snapshot->shares, port))
        return FALSE;
    gtk_editable_set_text(GTK_EDITABLE(local), "port 3000");
    if (adw_alert_dialog_get_response_enabled(ADW_ALERT_DIALOG(dialog), "share") ||
        !gtk_widget_get_visible(problem))
        return FALSE;
    gtk_editable_set_text(GTK_EDITABLE(local), "3000");
    adw_combo_row_set_selected(ADW_COMBO_ROW(whom_row), internet ? 1 : 0);
    allowed = ts_share_allowed(&snapshot->status, internet, port) == TS_SHARE_ALLOWED;
    return adw_alert_dialog_get_response_enabled(ADW_ALERT_DIALOG(dialog), "share") == allowed &&
           gtk_widget_get_visible(problem) == !allowed && gtk_widget_get_visible(link) &&
           strstr(gtk_label_get_text(GTK_LABEL(link)), snapshot->status.self.dns_name) != NULL;
}

/* The SSH group's button: Copy Command as in a Flatpak, as TAILSPIN_TEST_FLATPAK has the tests'
 * build take itself to run in one, else Open Terminal. */
static const char *ssh_button_label(void)
{
    return ts_flatpak_sandboxed() ? TS_COPY_COMMAND_LABEL : TS_OPEN_TERMINAL_LABEL;
}

/* Whether another device's SSH group follows the policies: while it runs Tailscale SSH, its button
 * and its user drawn but while they hide SSH, and sensitive just while they let it be; else not
 * drawn at all. */
static gboolean ssh_follows(TsWindow *window, const ts_peer *peer)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    GtkWidget *button = find_button(GTK_WIDGET(window), ssh_button_label());

    if (ts_ssh_host(&snapshot->status, &snapshot->prefs, peer) == NULL)
        return button == NULL && find_row(GTK_WIDGET(window), TS_SSH_USER_TITLE) == NULL;
    return widget_follows(window, button, TS_POLICY_SSH, TRUE) &&
           row_follows(window, TS_SSH_USER_TITLE, TS_POLICY_SSH, TRUE);
}

/* Whether the page's rows show what the policies lock or hide: the login page's control
 * server; this device's settings, its routes' buttons, and the sidebar's Automatic choice and
 * Use button; another device's exit node, Taildrop and SSH; the Automatic choice's switch; or the
 * preferences' Taildrop. */
static gboolean policy_rows_match(Screenshots *s)
{
    static const struct {
        const char *title;
        ts_policy_item item;
    } settings[] = {
        {"Run as Exit Node", TS_POLICY_RUN_EXIT_NODE},
        {"Allow Local Network Access", TS_POLICY_LAN_ACCESS},
        {"Use Subnet Routes", TS_POLICY_SUBNET_ROUTES},
        {"Use Tailscale DNS", TS_POLICY_TAILSCALE_DNS},
    };
    const Page *page = &s->pages[s->next];
    const TsSnapshot *snapshot = ts_window_get_snapshot(s->window);
    const ts_peer *peer;

    if (snapshot->status.backend_state == TS_BACKEND_NEEDS_LOGIN)
        return login_follows(s->window);
    if (page->peer_id != NULL && page->peer_id[0] == '\0') {
        for (size_t i = 0; i < G_N_ELEMENTS(settings); i++) {
            if (!row_follows(s->window, settings[i].title, settings[i].item, TRUE))
                return FALSE;
        }
        return routes_follow(s->window, &snapshot->prefs) && sidebar_follows(s->window);
    }
    if (page->peer_id != NULL) {
        peer = ts_status_find_peer(&snapshot->status, page->peer_id);
        return peer != NULL && row_follows(s->window, "Use This Exit Node", TS_POLICY_EXIT_NODES, TRUE) &&
               row_follows(s->window, "Send Files…", TS_POLICY_TAILDROP,
                           !snapshot->files_refused &&
                               ts_taildrop_can_send(peer->taildrop_target)) &&
               ssh_follows(s->window, peer);
    }
    if (page->sharing)
        return sharing_matches(s->window);
    if (page->file_sharing)
        return file_sharing_matches(s->window);
    if (page->automatic) {
        peer = ts_suggestion_find(&snapshot->suggestion, &snapshot->status);
        return row_follows(s->window, "Choose Automatically", TS_POLICY_EXIT_NODES,
                           ts_prefs_uses_auto_exit_node(&snapshot->prefs) ||
                               (peer != NULL && !ts_prefs_advertises_exit_node(&snapshot->prefs)));
    }
    return row_follows(s->window, "Save Received Files as They Come", TS_POLICY_TAILDROP, TRUE);
}

/* Looks through the banners the window draws: whether one shows text, and whether one shows
 * anything else. */
static void find_banners(GtkWidget *widget, const char *text, gboolean *shown, gboolean *other)
{
    if (!gtk_widget_is_drawable(widget))
        return;
    if (ADW_IS_BANNER(widget) && adw_banner_get_revealed(ADW_BANNER(widget))) {
        if (text != NULL && g_strcmp0(adw_banner_get_title(ADW_BANNER(widget)), text) == 0)
            *shown = TRUE;
        else
            *other = TRUE;
    }
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child))
        find_banners(child, text, shown, other);
}

/* Whether the window shows a banner just while the administrator's policy can't be used, saying
 * which file, and what's wrong with it. */
static gboolean banner_matches(TsWindow *window)
{
    char *text = ts_policy_banner(ts_window_get_policy(window));
    gboolean shown = FALSE, other = FALSE, ok;

    find_banners(GTK_WIDGET(window), text, &shown, &other);
    ok = !other && shown == (text != NULL);
    g_free(text);
    return ok;
}

static gboolean dialog_shown(TsWindow *window, const char *heading);

/*
 * Tries, through the window, what Tailspin's policy locks or hides, as its
 * menus, switches and a file named on the command line would, and a change of
 * WantRunning, which ts_window_set_flag leaves to the actions: the fake
 * tailscaled then shows that nothing was asked of it. What tailscaled's
 * policy sets, Tailspin leaves to tailscaled to refuse. Returns what wasn't
 * refused, or NULL.
 */
static const char *refusals_fail(TsWindow *window)
{
    /* A copy, as each refusal reads the policy again, and frees the one read before. */
    const ts_policy read = ts_window_get_policy(window)->policy;
    const ts_policy *policy = &read;
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    const ts_prefs *prefs = &snapshot->prefs;
    GActionGroup *win = G_ACTION_GROUP(window);
    AdwDialog *open = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window));

    if (open != NULL)
        adw_dialog_force_close(open);
    /*
     * The routes' edits first, as they go only while the window shows every change it counted
     * answered, and an action tried below, such as the switch of accounts, counts one that no
     * fetch shows before this returns: tried after it, they'd be held back whatever the policy.
     */
    if ((!ts_policy_allows(policy, TS_POLICY_RUN_EXIT_NODE) ||
         !ts_policy_allows(policy, TS_POLICY_OFFER_ROUTES)) &&
        !ts_window_shows_last_change(window))
        return "the window held back the routes' edits, so their refusals couldn't be tried";
    if (!ts_policy_allows(policy, TS_POLICY_RUN_EXIT_NODE))
        ts_window_advertise_exit_node(window, !ts_prefs_advertises_exit_node(prefs));
    if (!ts_policy_allows(policy, TS_POLICY_OFFER_ROUTES)) {
        const char *route = offered_route(prefs);

        g_action_group_activate_action(win, "offer-route", NULL);
        if (dialog_shown(window, TS_OFFER_ROUTE_HEADING))
            return "the window offered to offer a route, which the policy locks";
        /* As the dialog's Offer would, on the account it showed, and a route's Stop Offering. */
        ts_window_offer_route(window, "10.40.0.0/16",
                              snapshot->have_profiles ? snapshot->profile.id : NULL);
        if (route != NULL)
            ts_window_stop_offering_route(window, route);
    } else if (!ts_policy_allows(policy, TS_POLICY_RUN_EXIT_NODE) && offers(prefs, OFFERED_HALF)) {
        /* As the dialog's Offer would, though it refuses it too: a route that would make this
         * device an exit node all the same. */
        ts_window_offer_route(window, SPLIT_EXIT_ROUTE,
                              snapshot->have_profiles ? snapshot->profile.id : NULL);
    }
    if (!ts_policy_allows(policy, TS_POLICY_LOG_OUT)) {
        g_action_group_activate_action(win, "logout", NULL);
        if (dialog_shown(window, "Log Out?"))
            return "the window offered to log out, which the policy locks";
    }
    if (!ts_policy_allows(policy, TS_POLICY_ACCOUNTS)) {
        g_action_group_activate_action(win, "add-account", NULL);
        if (dialog_shown(window, TS_ADD_ACCOUNT_HEADING))
            return "the window offered to add an account, which the policy locks";
        for (size_t i = 0; snapshot->have_profiles && i < snapshot->n_profiles; i++) {
            if (strcmp(snapshot->profiles[i].id, snapshot->profile.id) != 0) {
                g_action_group_change_action_state(win, "account",
                                                   g_variant_new_string(snapshot->profiles[i].id));
                break;
            }
        }
    }
    if (!ts_policy_allows(policy, TS_POLICY_ADMIN_CONSOLE))
        g_action_group_activate_action(win, "admin-console", NULL);
    if (!ts_policy_allows(policy, TS_POLICY_EXIT_NODES)) {
        g_action_group_change_action_state(win, "use-exit-node",
                                           g_variant_new_boolean(!ts_prefs_uses_exit_node(prefs)));
        ts_window_use_exit_node(window, NULL); /* as a device's switch, turned off */
        for (size_t i = 0; i < snapshot->status.n_peers; i++) {
            if (snapshot->status.peers[i].exit_node_option) { /* and another's, turned on */
                ts_window_use_exit_node(window, snapshot->status.peers[i].id);
                /* and as the mini window's picker picks it */
                g_action_group_change_action_state(win, "exit-node",
                                                   g_variant_new_string(snapshot->status.peers[i].id));
                break;
            }
        }
        ts_window_set_auto_exit_node(window, TRUE); /* as the Automatic choice's switch */
    }
    if (!ts_policy_allows(policy, TS_POLICY_LAN_ACCESS))
        ts_window_set_flag(window, TS_PREF_EXIT_NODE_ALLOW_LAN_ACCESS, !prefs->exit_node_allow_lan_access);
    if (!ts_policy_allows(policy, TS_POLICY_SUBNET_ROUTES))
        ts_window_set_flag(window, TS_PREF_ROUTE_ALL, !prefs->route_all);
    if (!ts_policy_allows(policy, TS_POLICY_TAILSCALE_DNS))
        ts_window_set_flag(window, TS_PREF_CORP_DNS, !prefs->corp_dns);
    /* Whatever the policy, as only the actions connect and disconnect. */
    ts_window_set_flag(window, TS_PREF_WANT_RUNNING, !prefs->want_running);
    if (!ts_policy_allows(policy, TS_POLICY_CONTROL_SERVER)) {
        g_action_group_activate_action(win, "control-server", NULL);
        if (dialog_shown(window, TS_CONTROL_SERVER_HEADING))
            return "the window offered to change the control server, which the policy locks";
        ts_window_change_control_server(window, CHANGED_CONTROL_URL); /* as its dialog would */
    }
    if (!ts_policy_allows(policy, TS_POLICY_SERVE) || !ts_policy_allows(policy, TS_POLICY_FUNNEL)) {
        const char *account = snapshot->have_profiles ? snapshot->profile.id : NULL;
        gboolean serve = ts_policy_allows(policy, TS_POLICY_SERVE);

        if (!serve) {
            g_action_group_activate_action(win, "share-port", NULL);
            if (dialog_shown(window, TS_SHARE_PORT_HEADING))
                return "the window offered to share a port, which the policy locks";
        }
        /* As the dialog's Share would, on the account it showed, and each share's stop button. */
        ts_window_share_port(window, 3000, ts_serve_ports[TS_SERVE_N_PORTS - 1], serve, account);
        for (size_t i = 0; snapshot->have_shares && i < snapshot->shares.n_shares; i++) {
            if (!serve || snapshot->shares.shares[i].funnel)
                ts_window_stop_share(window, &snapshot->shares.shares[i]);
        }
    }
    if (!ts_policy_allows(policy, TS_POLICY_SSH)) {
        for (size_t i = 0; i < snapshot->status.n_peers; i++) {
            const ts_peer *peer = &snapshot->status.peers[i];
            char *why = NULL;
            gboolean opened;

            if (ts_ssh_host(&snapshot->status, prefs, peer) == NULL)
                continue;
            /* As its page's Open Terminal would, and its user's apply button. */
            opened = ts_window_open_ssh(window, peer->id, SSH_USER, &why);
            g_free(why);
            if (opened)
                return "the window opened a terminal with ssh, though the policy locks SSH";
            if (ts_window_set_ssh_user(window, peer->id, SSH_USER) ||
                g_strcmp0(ts_window_get_ssh_user(window, peer->id), SSH_USER) == 0)
                return "the window kept a user for ssh, though the policy locks SSH";
            break;
        }
    }
    if (!ts_policy_allows(policy, TS_POLICY_TAILDRIVE)) {
        const char *account = snapshot->have_profiles ? snapshot->profile.id : NULL;
        guint windows = g_list_model_get_n_items(gtk_window_get_toplevels());
        GFile *folder = g_file_new_for_path(g_get_home_dir());

        /* Add Folder…'s dialog would be a window of its own. */
        g_action_group_activate_action(win, "share-folder", NULL);
        if (g_list_model_get_n_items(gtk_window_get_toplevels()) != windows) {
            g_object_unref(folder);
            return "the window asked for a folder to share, which the policy locks";
        }
        /* As the dialog would share the folder chosen, on the account it showed. */
        ts_window_share_folder(window, folder, account);
        g_object_unref(folder);
        /* As each share's Rename would, and its dialog's Rename, and its Stop Sharing. */
        for (size_t i = 0; snapshot->have_drive && i < snapshot->drive.n_shares; i++) {
            const char *name = snapshot->drive.shares[i].name;

            ts_window_ask_rename_share(window, name);
            if (dialog_shown(window, TS_RENAME_SHARE_HEADING))
                return "the window offered to rename a share, which the policy locks";
            ts_window_rename_share(window, name, "renamed", account);
            ts_window_stop_sharing_folder(window, name);
        }
    }
    if (!ts_policy_allows(policy, TS_POLICY_TAILDROP)) {
        GFile *file = g_file_new_for_path("report.pdf");

        ts_window_send_opened(window, &file, 1);
        g_object_unref(file);
        if (dialog_shown(window, "Send “report.pdf”"))
            return "the window asked where to send a file, though the policy locks Taildrop";
    }
    return NULL;
}

static void show_next(Screenshots *s);
static gboolean scroll_to_groups(TsWindow *window);

/* The window has read tailscaled's state again since it tried what the policy locks: done. */
static void on_refusals_read(TsWindow *window, gpointer data)
{
    Screenshots *s = data;

    g_clear_signal_handler(&s->updated_handler, window);
    finish(s, TRUE);
}

static void on_after_paint(GdkFrameClock *clock, gpointer data)
{
    Screenshots *s = data;
    gint64 frame = gdk_frame_clock_get_frame_counter(clock);
    char *file, *path;
    GError *error = NULL;
    gboolean saved;

    /* A frame begun before the page was shown may not have laid it out: where the
     * compositor paces frames, its after-paint can come after the page changed. */
    if (frame <= s->shown_in_frame)
        return;
    if (s->frames_to_wait > 0 || !page_drawn(s)) {
        if (s->frames_to_wait > 0)
            s->frames_to_wait--;
        s->shown_in_frame = frame;
        gtk_widget_queue_draw(s->target);
        return;
    }
    /* The groups' page, laid out now, scrolls to them, and is saved two frames on. */
    if (s->pages[s->next].collapse[0] != NULL && !s->groups_scrolled) {
        s->groups_scrolled = TRUE;
        if (!scroll_to_groups(s->window)) {
            fail(s, "the sidebar has no group's heading to scroll to");
            return;
        }
        s->frames_to_wait = 2;
        s->shown_in_frame = frame;
        gtk_widget_queue_draw(s->target);
        return;
    }
    g_clear_signal_handler(&s->paint_handler, clock);
    if (s->pages[s->next].login && !login_follows(s->window)) {
        fail(s, "the login page doesn't offer to change the control server as it should");
        return;
    }
    if (s->pages[s->next].policy_rows && !policy_rows_match(s)) {
        fail(s, "the page doesn't show what the policies lock or hide");
        return;
    }
    if (s->pages[s->next].policy_rows && !banner_matches(s->window)) {
        fail(s, "the window's banner doesn't say why the policy can't be used, or shows without it");
        return;
    }
    file = g_strconcat(s->pages[s->next].name, ".png", NULL);
    path = g_build_filename(s->folder, file, NULL);
    saved = save_png(s->target, path, &error);
    if (saved) {
        g_print("%s\n", path);
    } else {
        char *message = g_strdup_printf("couldn't save %s: %s", path, error->message);
        fail(s, message);
        g_free(message);
        g_error_free(error);
    }
    g_free(path);
    g_free(file);
    if (!saved)
        return;
    /* Once its picture is saved, as another device's page drops the ping the page shows. */
    if (s->pages[s->next].traffic && !click_shows_device(s->window, s->pages[s->next].peer_id)) {
        fail(s, "a click on another device's notification didn't show that device's page, its "
                "traffic told to screen readers though the keyboard's focus was on the graph");
        return;
    }
    if (++s->next < s->n_pages) {
        show_next(s);
    } else if (s->policy != NULL) {
        const char *problem = refusals_fail(s->window);

        if (problem != NULL) {
            fail(s, problem);
            return;
        }
        /* An attempt that wasn't refused may still be on its way to tailscaled, an action after
         * its reads: the window shows what it reads only once every change it, or an action,
         * made is answered, which the fake then has. */
        s->updated_handler = g_signal_connect(s->window, "updated", G_CALLBACK(on_refusals_read), s);
        ts_window_changed(s->window);
    } else {
        finish(s, TRUE);
    }
}

/* Draws the page shown, to be saved once a frame has drawn it. */
static void draw_page(Screenshots *s)
{
    const Page *page = &s->pages[s->next];
    GdkFrameClock *clock;

    switch (page->saved) {
    case SAVE_MAIN_MENU:
        s->target = ts_window_popup_menu(s->window);
        if (!main_menu_matches(s->window, s->target)) {
            fail(s, "the main menu doesn't show what tailscaled showed");
            return;
        }
        break;
    case SAVE_TRAY_MENU:
        s->target = popup_tray_menu(s);
        /* A new menu sets its separators apart after it first lays out its items. */
        s->frames_to_wait = 2;
        break;
    case SAVE_NOTIFICATIONS:
        s->target = show_notifications(s);
        /* A new window lays out its labels, then wraps their lines to fit. */
        s->frames_to_wait = 2;
        break;
    case SAVE_MINI:
        s->target = GTK_WIDGET(ts_window_get_mini(s->window));
        if (s->target == NULL || !mini_matches(s->window, s->target)) {
            fail(s, "the mini window doesn't show what tailscaled showed");
            return;
        }
        /* A window just shown lays out its page, then fits its height to it. */
        s->frames_to_wait = 2;
        break;
    case SAVE_MINI_EXIT_NODES:
    case SAVE_MINI_ACCOUNTS:
        /* The mini window first, its rows as the policies have them, before its menu opens. */
        if (ts_window_get_mini(s->window) == NULL ||
            !mini_matches(s->window, GTK_WIDGET(ts_window_get_mini(s->window)))) {
            fail(s, "the mini window doesn't show what tailscaled showed");
            return;
        }
        if (page->saved == SAVE_MINI_EXIT_NODES && !hidden_row_gives_focus_up(s->window)) {
            fail(s, "the mini window's row, hidden with the keyboard's focus in it, kept the focus");
            return;
        }
        s->target = page->saved == SAVE_MINI_EXIT_NODES
                        ? ts_mini_window_popup_exit_nodes(ts_window_get_mini(s->window))
                        : ts_mini_window_popup_accounts(ts_window_get_mini(s->window));
        if (s->target == NULL ||
            !(page->saved == SAVE_MINI_EXIT_NODES ? exit_nodes_match(s->window, s->target)
                                                  : accounts_match(s->window, s->target))) {
            fail(s, "the mini window's menu doesn't show what tailscaled showed");
            return;
        }
        /* Opened, the menu has the focus, for the keyboard to pick an item. */
        if (!menu_has_focus(s->target)) {
            fail(s, "the mini window's menu doesn't take the keyboard's focus");
            return;
        }
        if (page->saved == SAVE_MINI_EXIT_NODES && !picker_stays_open(s->window, s->target)) {
            fail(s, "the mini window's picker closed as what it lists changed");
            return;
        }
        if (page->saved == SAVE_MINI_EXIT_NODES &&
            (s->target = picker_gives_focus_back(s->window, s->target)) == NULL) {
            fail(s, "the mini window's picker, closed after what it lists changed, didn't give the focus "
                    "back to its row");
            return;
        }
        if (page->saved == SAVE_MINI_EXIT_NODES &&
            (s->target = lone_item_keeps_focus(s->window, s->target)) == NULL) {
            fail(s, "the mini window's picker, offering Off alone, let the keyboard's focus off it");
            return;
        }
        if (page->saved == SAVE_MINI_ACCOUNTS &&
            (s->target = accounts_give_focus_back(s->window, s->target)) == NULL) {
            fail(s, "the mini window's account switcher, closed as the accounts changed, didn't give the "
                    "focus back to its row");
            return;
        }
        s->frames_to_wait = 2;
        break;
    case SAVE_WINDOW:
    default:
        s->target = GTK_WIDGET(s->window);
        /* The network check's list, the ping's, or the connection check's rows, lay out, then
         * the page scrolls to them, or to the traffic, two frames on. */
        if (page->check_network || page->ping || page->check_connection || page->traffic)
            s->frames_to_wait = 4;
        break;
    }
    /* A popover draws on a surface of its own; GDK's X11 backend gives it its
     * window's frame clock, but the target's is the one to wait on anyway. */
    clock = gtk_widget_get_frame_clock(s->target);
    if (clock == NULL) {
        fail(s, page->saved == SAVE_WINDOW || page->saved == SAVE_MINI ||
                        page->saved == SAVE_NOTIFICATIONS
                    ? "the window isn't shown"
                    : "the menu didn't open");
        return;
    }
    if (clock != s->clock) {
        g_clear_object(&s->clock);
        s->clock = g_object_ref(clock);
    }
    s->shown_in_frame = gdk_frame_clock_get_frame_counter(s->clock);
    s->paint_handler = g_signal_connect(s->clock, "after-paint", G_CALLBACK(on_after_paint), s);
    gtk_widget_queue_draw(s->target);
}

/* Whether the dialog on top in the window is the alert with this heading, the preferences
 * dialog with this title, or the About window of the application so named. */
static gboolean dialog_shown(TsWindow *window, const char *heading)
{
    AdwDialog *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window));

    if (ADW_IS_PREFERENCES_DIALOG(dialog))
        return g_strcmp0(adw_dialog_get_title(dialog), heading) == 0;
    if (ADW_IS_ABOUT_DIALOG(dialog))
        return g_strcmp0(adw_about_dialog_get_application_name(ADW_ABOUT_DIALOG(dialog)),
                         heading) == 0;
    return ADW_IS_ALERT_DIALOG(dialog) &&
           g_strcmp0(adw_alert_dialog_get_heading(ADW_ALERT_DIALOG(dialog)), heading) == 0;
}

/* The row of widget titled title, shown or not, unlike find_row, or NULL. */
static GtkWidget *find_any_row(GtkWidget *widget, const char *title)
{
    if (ADW_IS_ACTION_ROW(widget))
        return g_strcmp0(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(widget)), title) == 0 ? widget
                                                                                                 : NULL;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_any_row(child, title);

        if (found != NULL)
            return found;
    }
    return NULL;
}

/*
 * As an account switch starts, the actions the mini window's menus run are disabled till it's
 * done: whether each menu's row, behind the full window, then says so to screen readers and opens
 * nothing, while it stays the keyboard's stop.
 */
static void on_menus_enabled_changed(GActionGroup *group, const char *name, gboolean enabled,
                                     gpointer data)
{
    Screenshots *s = data;
    guint menu = strcmp(name, "exit-node") == 0 ? 1 : strcmp(name, "account") == 0 ? 2 : 0;
    TsMiniWindow *mini = ts_window_get_mini(s->window);
    GtkWidget *row, *button;
    char *wrong;

    (void)group;
    if (menu == 0 || enabled)
        return;
    row = mini != NULL ? find_any_row(GTK_WIDGET(mini), menu == 1 ? "Exit Node" : "Account") : NULL;
    button = row != NULL ? adw_action_row_get_activatable_widget(ADW_ACTION_ROW(row)) : NULL;
    if (button == NULL) {
        s->menus_wrong = TRUE;
        return;
    }
    wrong = gtk_test_accessible_check_state(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_STATE_DISABLED, TRUE);
    if (wrong != NULL || gtk_widget_is_sensitive(button) ||
        gtk_list_box_row_get_activatable(GTK_LIST_BOX_ROW(row)) || !gtk_widget_is_sensitive(row) ||
        !gtk_widget_get_focusable(row))
        s->menus_wrong = TRUE;
    else
        s->menus_disabled |= menu;
    g_free(wrong);
}

/* The dialog on top, the control server's or the one that offers a route, its entry and the label
 * under it, through its extra child: a box of a list holding the entry, then the label; FALSE if
 * it isn't so. */
static gboolean entry_rows(TsWindow *window, AdwDialog **dialog, GtkWidget **entry,
                           GtkWidget **problem)
{
    GtkWidget *box, *list;

    *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window));
    box = ADW_IS_ALERT_DIALOG(*dialog) ? adw_alert_dialog_get_extra_child(ADW_ALERT_DIALOG(*dialog))
                                       : NULL;
    list = box != NULL ? gtk_widget_get_first_child(box) : NULL;
    if (!GTK_IS_LIST_BOX(list))
        return FALSE;
    *entry = GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 0));
    *problem = gtk_widget_get_next_sibling(list);
    return ADW_IS_ENTRY_ROW(*entry) && GTK_IS_LABEL(*problem);
}

/*
 * Whether the control server dialog on top, opened while logged out on Tailscale's server, enables
 * Use This Server for another server's address alone, with nothing said under the entry, and says
 * why not for Tailscale's, in use, and for an http:// address; its entry is left empty, as it
 * opened, and as its page is drawn.
 */
static gboolean control_server_dialog_follows(TsWindow *window)
{
    static const struct {
        const char *text;
        gboolean use;
    } tries[] = {
        {CHANGED_CONTROL_URL, TRUE},
        {TS_TAILSCALE_CONTROL_URL, FALSE},
        {"http://headscale.example.com", FALSE},
        {"", FALSE},
    };
    AdwDialog *dialog;
    GtkWidget *entry, *problem;

    if (!entry_rows(window, &dialog, &entry, &problem))
        return FALSE;
    for (size_t i = 0; i < G_N_ELEMENTS(tries); i++) {
        gtk_editable_set_text(GTK_EDITABLE(entry), tries[i].text);
        if (adw_alert_dialog_get_response_enabled(ADW_ALERT_DIALOG(dialog), "use") != tries[i].use ||
            gtk_widget_get_visible(problem) != (!tries[i].use && tries[i].text[0] != '\0'))
            return FALSE;
    }
    return TRUE;
}

/*
 * Whether the dialog that offers a route, on top while Tailspin's policy locks Run as Exit Node
 * but not Offer…, and this device offers OFFERED_HALF, enables Offer for routes that leave an
 * address of their family out, and refuses a default route and SPLIT_EXIT_ROUTE, saying why as a
 * lock does; its entry is left with SPLIT_EXIT_ROUTE, as its page is drawn.
 */
static gboolean exit_routes_refused(TsWindow *window)
{
    static const struct {
        const char *text;
        gboolean offer;
    } tries[] = {
        {"10.40.0.0/16", TRUE},
        {"128.0.0.0/2", TRUE},
        {"8000::/1", TRUE},
        {"0.0.0.0/0", FALSE},
        {"::/0", FALSE},
        {SPLIT_EXIT_ROUTE, FALSE},
    };
    const char *reason = ts_policy_lock_reason(ts_window_get_policy(window));
    AdwDialog *dialog;
    GtkWidget *entry, *problem;

    if (!entry_rows(window, &dialog, &entry, &problem))
        return FALSE;
    for (size_t i = 0; i < G_N_ELEMENTS(tries); i++) {
        gtk_editable_set_text(GTK_EDITABLE(entry), tries[i].text);
        if (adw_alert_dialog_get_response_enabled(ADW_ALERT_DIALOG(dialog), "offer") !=
                tries[i].offer ||
            gtk_widget_get_visible(problem) == tries[i].offer ||
            (!tries[i].offer &&
             !g_str_has_prefix(gtk_label_get_text(GTK_LABEL(problem)), reason)))
            return FALSE;
    }
    return TRUE;
}

/* Types url into the control server dialog on top and presses Use This Server, as the user would
 * once the dialog shows: FALSE, pressing nothing, unless that button is drawn and enabled. */
static gboolean use_control_server(TsWindow *window, const char *url)
{
    AdwDialog *dialog;
    GtkWidget *entry, *problem, *use;

    if (!entry_rows(window, &dialog, &entry, &problem))
        return FALSE;
    gtk_editable_set_text(GTK_EDITABLE(entry), url);
    use = find_button(GTK_WIDGET(dialog), "_Use This Server");
    if (use == NULL || !gtk_widget_is_sensitive(use))
        return FALSE;
    /* As a click does, at once: the dialog closes, and answers "use". */
    g_signal_emit_by_name(use, "clicked");
    return TRUE;
}

/* Whether the About window on top shows Tailspin's version, and offers to copy the troubleshooting
 * text of what the window read last, while connected: Tailspin's version, the GTK, libadwaita and
 * GLib versions it runs with, then tailscaled's version and state. */
static gboolean about_follows(TsWindow *window)
{
    AdwDialog *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window));
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    char *expected;
    gboolean follows;

    if (!ADW_IS_ABOUT_DIALOG(dialog) || snapshot == NULL ||
        g_strcmp0(adw_about_dialog_get_version(ADW_ABOUT_DIALOG(dialog)), TS_VERSION) != 0)
        return FALSE;
    expected = g_strdup_printf("Tailspin %s\nGTK %u.%u.%u\nlibadwaita %u.%u.%u\nGLib %u.%u.%u\n"
                               "tailscaled %s, %s\n",
                               TS_VERSION, gtk_get_major_version(), gtk_get_minor_version(),
                               gtk_get_micro_version(), adw_get_major_version(),
                               adw_get_minor_version(), adw_get_micro_version(), glib_major_version,
                               glib_minor_version, glib_micro_version, snapshot->status.version,
                               snapshot->status.backend_state_text);
    follows = g_strcmp0(adw_about_dialog_get_debug_info(ADW_ABOUT_DIALOG(dialog)), expected) == 0;
    g_free(expected);
    return follows;
}

/*
 * After a switch, the first fetch the window shows: the other account is
 * current, or tailscaled refused this user the accounts, as their settings
 * don't name them its operator, and the window says so.
 */
static void on_switched(TsWindow *window, gpointer data)
{
    Screenshots *s = data;
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    gboolean shown;

    g_clear_signal_handler(&s->updated_handler, window);
    g_clear_signal_handler(&s->menus_handler, window);
    if (snapshot == NULL)
        shown = FALSE;
    else if (snapshot->have_profiles)
        shown = strcmp(snapshot->profile.id, s->pages[s->next].switch_to) == 0;
    else
        shown = snapshot->profiles_refused && dialog_shown(window, TS_NOT_OPERATOR_HEADING);
    if (!shown) {
        fail(s, "the window didn't show the switch to another account");
        return;
    }
    /* The network check measured the account switched from, whose tailnet's DERP servers this one's
     * may not be. */
    if (ts_window_has_network_check(window)) {
        fail(s, "the window kept the network check of the account it switched from");
        return;
    }
    /* Nor the traffic of its devices, whose IDs this account's devices can have too. */
    if (traffic_kept(s)) {
        fail(s, "the window kept the traffic of the account it switched from");
        return;
    }
    if (s->menus_wrong || s->menus_disabled != 3) {
        fail(s, "the mini window's menus didn't say they can't open while the switch was under way");
        return;
    }
    draw_page(s);
}

/* Whether the shares are as change_shares makes them of the run's: the first renamed, the root
 * shared as "folder", and the second stopped, the third kept. */
static gboolean shares_changed(const TsSnapshot *snapshot)
{
    static const char *const names[] = {"folder", "old backups", "photos"};
    static const char *const paths[] = {CHANGE_SHARED, "/srv/backups", "/home/alex/Pictures"};

    if (!snapshot->have_drive || snapshot->drive.n_shares != G_N_ELEMENTS(names))
        return FALSE;
    for (size_t i = 0; i < G_N_ELEMENTS(names); i++) {
        if (strcmp(snapshot->drive.shares[i].name, names[i]) != 0 ||
            strcmp(snapshot->drive.shares[i].path, paths[i]) != 0)
            return FALSE;
    }
    return TRUE;
}

/* The window shows what it read: once that's after every change change_shares sent was answered,
 * it must show the shares as they made them, and the page is drawn. */
static void on_shares_changed(TsWindow *window, gpointer data)
{
    Screenshots *s = data;
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);

    if (snapshot == NULL || !ts_window_shows_last_change(window))
        return;
    g_clear_signal_handler(&s->updated_handler, window);
    if (!shares_changed(snapshot)) {
        fail(s, "the window didn't rename the share, share the folder, or stop the other share, as "
                "it was asked to");
        return;
    }
    ts_window_show_file_sharing(window);
    draw_page(s);
}

/* After changing the control server, the first fetch the window shows, which comes after the
 * login started again or the server put back: the server stays changed only while no login came
 * meanwhile, which kept its own. */
static void on_control_server_changed(TsWindow *window, gpointer data)
{
    Screenshots *s = data;
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);

    g_clear_signal_handler(&s->updated_handler, window);
    if (snapshot == NULL ||
        ts_prefs_uses_control_url(&snapshot->prefs, CHANGED_CONTROL_URL) ==
            ts_prefs_hold_login(&snapshot->prefs)) {
        fail(s, "the window changed the control server though a login came meanwhile, or didn't "
                "though none did");
        return;
    }
    draw_page(s);
}

/* Each frame, till the control server dialog shows, which it does a frame or two after it's
 * presented, its buttons drawn then: uses it, as the user would once they see it. */
static gboolean on_dialog_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
    Screenshots *s = data;
    AdwDialog *dialog =
        adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(s->window));

    (void)widget;
    (void)clock;
    if (dialog == NULL || find_button(GTK_WIDGET(dialog), "_Use This Server") == NULL)
        return G_SOURCE_CONTINUE;
    s->dialog_tick = 0;
    /* The window drops fetches until the change Use This Server makes is answered, so the next
     * it shows comes after it. */
    s->updated_handler =
        g_signal_connect(s->window, "updated", G_CALLBACK(on_control_server_changed), s);
    if (!use_control_server(s->window, CHANGED_CONTROL_URL)) {
        g_clear_signal_handler(&s->updated_handler, s->window);
        fail(s, "the control server dialog couldn't be used to change the server");
    }
    return G_SOURCE_REMOVE;
}

/* The network check has ended, and the page shows its result: checked again once, as Check pressed
 * twice would, so that the page lists the second result in place of the first. */
static void on_network_checked(TsWindow *window, gpointer data)
{
    Screenshots *s = data;

    if (++s->network_checks < 2) {
        ts_window_check_network(window);
        return;
    }
    g_clear_signal_handler(&s->network_handler, window);
    ts_window_show_network(window);
    draw_page(s);
}

/* The button with this label the window draws, as one would look for it, or NULL. */
static GtkWidget *find_button(GtkWidget *widget, const char *label)
{
    if (GTK_IS_BUTTON(widget) && gtk_widget_is_drawable(widget) &&
        g_strcmp0(gtk_button_get_label(GTK_BUTTON(widget)), label) == 0)
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_button(child, label);
        if (found != NULL)
            return found;
    }
    return NULL;
}

/* The version the screenshots' markup run gives the fake tailscaled, up to its first "-": see
 * MARKUP_TEXT in tests/screenshots.py, whose event stream is refused with an error holding
 * markup too. */
#define MARKUP_VERSION "1.64.2<b>&</b>"

/* The group the window draws whose description, as shown, starts with this text. */
static GtkWidget *find_described_group(GtkWidget *widget, const char *start)
{
    if (!gtk_widget_is_drawable(widget))
        return NULL;
    if (ADW_IS_PREFERENCES_GROUP(widget) &&
        g_str_has_prefix(adw_preferences_group_get_description(ADW_PREFERENCES_GROUP(widget)), start))
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_described_group(child, start);

        if (found != NULL)
            return found;
    }
    return NULL;
}

/* Whether the page of the Automatic choice, from a tailscaled that can't choose the exit node
 * itself, quotes the version tailscaled says, without its build's suffix, unchanged: its group's
 * description is markup, and its getter gives the text as shown, which markup would change. */
static gboolean version_told(TsWindow *window, const char *version)
{
    GtkWidget *group =
        find_described_group(GTK_WIDGET(window), "Choosing the exit node automatically needs tailscaled");
    char *told = g_strndup(version, strcspn(version, "-"));
    gboolean quoted =
        group != NULL &&
        strstr(adw_preferences_group_get_description(ADW_PREFERENCES_GROUP(group)), told) != NULL;

    g_free(told);
    return quoted;
}

/* Whether the preferences' Refresh Every quotes tailscaled's error unchanged while the event
 * stream is down, as its subtitle shows it, which markup would change: the row's getter gives the
 * label's text as shown, not as given. Shown or not, as the dialog may not be drawn yet. In the
 * markup run the stream must be down with its error, or the check would pass for want of one. */
static gboolean refresh_told(TsWindow *window)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    GtkWidget *row = find_any_row(GTK_WIDGET(window), "Refresh Every");
    const char *why = NULL;
    gboolean live = ts_window_is_live(window, &why);
    gboolean markup_run = snapshot != NULL && g_str_has_prefix(snapshot->status.version, MARKUP_VERSION);
    const char *shown = row != NULL ? adw_action_row_get_subtitle(ADW_ACTION_ROW(row)) : NULL;

    if (shown == NULL)
        return FALSE;
    if (live || why == NULL)
        return !markup_run;
    return strstr(shown, why) != NULL;
}

/* Whether the page of the Automatic choice shows what tailscaled can do: its switch, on while
 * tailscaled chooses the exit node itself, or, from a tailscaled that can't, no switch, and its
 * version unchanged (see version_told). */
static gboolean automatic_matches(TsWindow *window)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    GtkWidget *row = find_row(GTK_WIDGET(window), "Choose Automatically");

    if (!ts_auto_exit_node_supported(snapshot->status.version))
        return row == NULL && version_told(window, snapshot->status.version);
    return row != NULL && !adw_switch_row_get_active(ADW_SWITCH_ROW(row)) ==
                              !ts_prefs_uses_auto_exit_node(&snapshot->prefs);
}

/* The rows the window draws in its group with this title. */
static guint count_rows(GtkWidget *widget, const char *group, gboolean in_group)
{
    guint rows = 0;

    if (!gtk_widget_is_drawable(widget))
        return 0;
    if (ADW_IS_PREFERENCES_GROUP(widget))
        in_group = g_strcmp0(adw_preferences_group_get_title(ADW_PREFERENCES_GROUP(widget)), group) == 0;
    if (in_group && ADW_IS_ACTION_ROW(widget))
        return 1;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child))
        rows += count_rows(child, group, in_group);
    return rows;
}

/* The ping has ended: every ping answered, as the fake answers them, and the page lists them. */
static void on_pinged(TsWindow *window, gpointer data)
{
    Screenshots *s = data;
    const TsPingRun *run = ts_window_get_ping(window);
    const GPtrArray *pings = run != NULL ? ts_ping_run_get_pings(run) : NULL;
    gboolean answered = pings != NULL && pings->len == TS_PING_COUNT;

    g_clear_signal_handler(&s->ping_handler, window);
    for (guint i = 0; answered && i < pings->len; i++)
        answered = !((const TsPinged *)pings->pdata[i])->timed_out;
    if (run == NULL || ts_ping_run_get_state(run) != TS_PING_DONE || !answered) {
        fail(s, "the device didn't answer every ping");
        return;
    }
    if (count_rows(GTK_WIDGET(window), "Ping", FALSE) != TS_PING_COUNT ||
        find_button(GTK_WIDGET(window), "_Ping") == NULL) {
        fail(s, "the device's page doesn't list its replies");
        return;
    }
    s->pinged_peer = g_strdup(s->pages[s->next].peer_id);
    ts_window_show_ping(window);
    draw_page(s);
}

/* Presses the Ping button of the device's page shown. */
static void press_ping(Screenshots *s)
{
    GtkWidget *button = find_button(GTK_WIDGET(s->window), "_Ping");

    if (button == NULL || !gtk_widget_is_sensitive(button)) {
        fail(s, "the device's page has no Ping button to press");
        return;
    }
    s->ping_handler = g_signal_connect(s->window, "pinged", G_CALLBACK(on_pinged), s);
    g_signal_emit_by_name(button, "clicked"); /* as a click does, without its animation's wait */
    if (g_strcmp0(gtk_button_get_label(GTK_BUTTON(button)), "_Stop") != 0 ||
        ts_window_get_ping(s->window) == NULL) {
        fail(s, "pressing Ping didn't start pinging");
        return;
    }
}

/* The connection check has ended, done: the page shows which way the reply came, and, through a
 * relay, why. */
static void on_connection_checked(TsWindow *window, gpointer data)
{
    Screenshots *s = data;
    const TsConnectionCheck *check = ts_window_get_connection_check(window);

    g_clear_signal_handler(&s->connection_handler, window);
    if (check == NULL || ts_connection_check_get_state(check) != TS_CONNECTION_DONE ||
        ts_connection_check_get_reply(check) == NULL) {
        fail(s, "the device's connection couldn't be checked");
        return;
    }
    if (count_rows(GTK_WIDGET(window), "Connection", FALSE) !=
            (ts_connection_check_relayed(check) ? 2u : 1u) ||
        find_button(GTK_WIDGET(window), "Check") == NULL) {
        fail(s, "the device's page doesn't show what its connection check found");
        return;
    }
    ts_window_show_connection(window);
    draw_page(s);
}

/* Presses the Check button of the device's page shown, its Connection group's. */
static void press_check_connection(Screenshots *s)
{
    GtkWidget *button = find_button(GTK_WIDGET(s->window), "Check");

    if (button == NULL || !gtk_widget_is_sensitive(button)) {
        fail(s, "the device's page has no Check button to press");
        return;
    }
    s->connection_handler =
        g_signal_connect(s->window, "connection-checked", G_CALLBACK(on_connection_checked), s);
    g_signal_emit_by_name(button, "clicked"); /* as a click does, without its animation's wait */
    if (g_strcmp0(gtk_button_get_label(GTK_BUTTON(button)), "Stop") != 0 ||
        ts_window_get_connection_check(s->window) == NULL) {
        fail(s, "pressing Check didn't start checking the connection");
        return;
    }
}

/* Counts the rows of Mullvad's countries the window shows open, and gives the first one's title, or
 * NULL. The page of Mullvad's exit nodes is the window's one preferences page with expander rows. */
static guint count_open_countries(GtkWidget *widget, const char **first)
{
    guint open = 0;

    if (ADW_IS_EXPANDER_ROW(widget) && gtk_widget_get_ancestor(widget, ADW_TYPE_PREFERENCES_PAGE) != NULL) {
        if (!adw_expander_row_get_expanded(ADW_EXPANDER_ROW(widget)))
            return 0;
        if (*first == NULL)
            *first = adw_preferences_row_get_title(ADW_PREFERENCES_ROW(widget));
        return 1;
    }
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child))
        open += count_open_countries(child, first);
    return open;
}

/* Whether the page of Mullvad's exit nodes, as it first makes its rows, opened the country of the exit
 * node in use, and no other: none if none is in use. */
static gboolean opened_country_in_use(TsWindow *window)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    const char *in_use = NULL, *open = NULL;
    guint n_open = count_open_countries(GTK_WIDGET(window), &open);
    ts_mullvad_list list;
    gboolean opened;

    if (!ts_mullvad_build(&snapshot->status, snapshot->prefs.exit_node_id, &list))
        return FALSE;
    for (size_t i = 0; i < list.n_countries; i++) {
        if (list.countries[i].in_use_city != TS_MULLVAD_NONE)
            in_use = list.countries[i].name;
    }
    opened = in_use != NULL ? n_open == 1 && g_strcmp0(open, in_use) == 0 : n_open == 0;
    ts_mullvad_clear(&list);
    return opened;
}

/* Opens every country of Mullvad's exit nodes the window shows, as clicking each would; returns how
 * many it opened. The page of Mullvad's exit nodes is the window's one preferences page with
 * expander rows. */
static guint open_countries(GtkWidget *widget)
{
    guint opened = 0;

    if (ADW_IS_EXPANDER_ROW(widget) && gtk_widget_get_ancestor(widget, ADW_TYPE_PREFERENCES_PAGE) != NULL) {
        adw_expander_row_set_expanded(ADW_EXPANDER_ROW(widget), TRUE);
        return 1;
    }
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child))
        opened += open_countries(child);
    return opened;
}

/* The button for this action the window draws, or NULL. */
static GtkWidget *find_action_button(GtkWidget *widget, const char *action)
{
    if (GTK_IS_BUTTON(widget) && gtk_widget_is_drawable(widget) &&
        g_strcmp0(gtk_actionable_get_action_name(GTK_ACTIONABLE(widget)), action) == 0)
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_action_button(child, action);
        if (found != NULL)
            return found;
    }
    return NULL;
}

/* The sidebar's rows: the window's one list with the navigation-sidebar style. */
static GtkListBox *find_sidebar(GtkWidget *widget)
{
    if (GTK_IS_LIST_BOX(widget) && gtk_widget_has_css_class(widget, "navigation-sidebar"))
        return GTK_LIST_BOX(widget);
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        GtkListBox *found = find_sidebar(child);
        if (found != NULL)
            return found;
    }
    return NULL;
}

/* The name a sidebar row shows after its icon, above the note a recommended exit node has. */
static const char *row_name(GtkListBoxRow *row)
{
    for (GtkWidget *child = gtk_widget_get_first_child(gtk_list_box_row_get_child(row));
         child != NULL; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *label = GTK_IS_BOX(child) ? gtk_widget_get_first_child(child) : child;

        if (GTK_IS_LABEL(label))
            return gtk_label_get_text(GTK_LABEL(label));
    }
    return NULL;
}

/* Whether a sidebar row is the Automatic choice's, by its icon (see the window's
 * automatic_row_new). */
static gboolean is_automatic_row(GtkListBoxRow *row)
{
    GtkWidget *icon = gtk_widget_get_first_child(gtk_list_box_row_get_child(row));

    return GTK_IS_IMAGE(icon) &&
           g_strcmp0(gtk_image_get_icon_name(GTK_IMAGE(icon)), "emblem-synchronizing-symbolic") == 0;
}

/* Whether a sidebar row is the Web Sharing page's, by its icon (see the window's
 * sharing_row_new). */
static gboolean is_sharing_row(GtkListBoxRow *row)
{
    GtkWidget *icon = gtk_widget_get_first_child(gtk_list_box_row_get_child(row));

    return GTK_IS_IMAGE(icon) &&
           g_strcmp0(gtk_image_get_icon_name(GTK_IMAGE(icon)), "emblem-shared-symbolic") == 0;
}

/* Whether a sidebar row is the File Sharing page's, by its icon (see the window's
 * file_sharing_row_new). */
static gboolean is_file_sharing_row(GtkListBoxRow *row)
{
    GtkWidget *icon = gtk_widget_get_first_child(gtk_list_box_row_get_child(row));

    return GTK_IS_IMAGE(icon) &&
           g_strcmp0(gtk_image_get_icon_name(GTK_IMAGE(icon)), "folder-remote-symbolic") == 0;
}

/* Whether a sidebar row stays above the pinned ones in its section, whatever is pinned: the
 * Automatic choice's, and the recommended exit node's, which shows a note under its name. */
static gboolean above_pins(GtkListBoxRow *row)
{
    GtkWidget *icon = gtk_widget_get_first_child(gtk_list_box_row_get_child(row));
    GtkWidget *names = icon != NULL ? gtk_widget_get_next_sibling(icon) : NULL;
    GtkWidget *label = GTK_IS_BOX(names) ? gtk_widget_get_first_child(names) : NULL;
    GtkWidget *note = label != NULL ? gtk_widget_get_next_sibling(label) : NULL;

    return is_automatic_row(row) || (note != NULL && gtk_widget_get_visible(note));
}

/* Whether the sidebar lists the Automatic choice without a policy: while there's an exit node to
 * choose from. */
static gboolean lists_automatic(const ts_status *status)
{
    size_t cap = status->n_peers + TS_SIDEBAR_EXTRA_ROWS;
    ts_sidebar_entry *rows = g_new(ts_sidebar_entry, cap);
    size_t n = ts_sidebar_build(status, NULL, NULL, NULL, TRUE, rows, cap);
    gboolean listed = FALSE;

    for (size_t i = 0; i < n && !listed; i++)
        listed = rows[i].peer == TS_SIDEBAR_AUTOMATIC;
    g_free(rows);
    return listed;
}

/*
 * Whether the sidebar shows choosing the exit node as the policies have it:
 * the Automatic choice listed, and the exit node recommended offered with its
 * Use button, unless it's the one in use, but neither while they hide it; the
 * button can be pressed just while they let the exit node be changed. The
 * Web Sharing page's row is listed, second, unless they hide sharing, then
 * the File Sharing page's, unless they hide Taildrive.
 */
static gboolean sidebar_follows(TsWindow *window)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    const ts_peer *recommended = ts_suggestion_find(&snapshot->suggestion, &snapshot->status);
    ts_item_state state = ts_window_get_item_state(window, TS_POLICY_EXIT_NODES);
    GtkListBox *sidebar = find_sidebar(GTK_WIDGET(window));
    GtkWidget *use = find_button(GTK_WIDGET(window), "Use");
    GtkListBoxRow *row;
    gboolean automatic = FALSE;
    int sharing = -1, file_sharing = -1;
    int under_self = 1;

    for (int i = 0; sidebar != NULL && (row = gtk_list_box_get_row_at_index(sidebar, i)) != NULL;
         i++) {
        automatic = automatic || is_automatic_row(row);
        if (is_sharing_row(row))
            sharing = i;
        if (is_file_sharing_row(row))
            file_sharing = i;
    }
    if (automatic != (state != TS_ITEM_HIDDEN && lists_automatic(&snapshot->status)))
        return FALSE;
    if (sharing != (shown(window, TS_POLICY_SERVE) ? under_self++ : -1))
        return FALSE;
    if (file_sharing != (shown(window, TS_POLICY_TAILDRIVE) ? under_self : -1))
        return FALSE;
    if (state == TS_ITEM_HIDDEN || recommended == NULL || recommended->exit_node)
        return use == NULL;
    return use != NULL && gtk_widget_is_sensitive(use) == (state == TS_ITEM_SHOWN);
}

/* Whether a sidebar row is a group's heading, by its style class (see the window's
 * group_row_new). */
static gboolean is_group_heading(GtkListBoxRow *row)
{
    return gtk_widget_has_css_class(GTK_WIDGET(row), "group-heading");
}

/* The heading above a sidebar row, its section's, or the whole title of a group's heading row
 * itself, which its tooltip gives, or NULL for none. */
static const char *row_heading(GtkListBoxRow *row)
{
    GtkWidget *header = gtk_list_box_row_get_header(row);

    if (is_group_heading(row))
        return gtk_widget_get_tooltip_text(GTK_WIDGET(row));
    return GTK_IS_LABEL(header) ? gtk_label_get_text(GTK_LABEL(header)) : NULL;
}

/* The heading a device's row goes under: its section's, or, outside the exit nodes, its group's
 * title. Newly allocated. */
static char *device_heading(const ts_status *status, const ts_peer *peer)
{
    const char *section = ts_section_title(ts_sidebar_section(peer));
    ts_group *groups;
    ts_sidebar_entry row = {ts_sidebar_section(peer), (size_t)(peer - status->peers), 0,
                            TS_PINS_NONE, 0, false};
    size_t n_groups, place;
    char *heading = NULL;

    if (section != NULL)
        return g_strdup(section);
    groups = g_new(ts_group, MAX(status->n_peers, 1));
    n_groups = ts_sidebar_groups(status, groups, status->n_peers);
    ts_sidebar_group_rows(status, groups, n_groups, &row, 1, &place);
    if (place < n_groups)
        heading = ts_search_group_title(status, &groups[place]);
    g_free(groups);
    return heading;
}

/* The name the sidebar's first row under the heading with this title, a section's or a group's,
 * shows, but for the rows that stay above the pinned ones (see above_pins); NULL if none. */
static const char *first_pinned_in_sidebar(TsWindow *window, const char *section)
{
    GtkListBox *sidebar = find_sidebar(GTK_WIDGET(window));
    GtkListBoxRow *row;
    gboolean in_section = FALSE;

    for (int i = 0; sidebar != NULL && (row = gtk_list_box_get_row_at_index(sidebar, i)) != NULL;
         i++) {
        const char *heading = row_heading(row);

        if (heading != NULL)
            in_section = strcmp(heading, section) == 0;
        if (in_section && !is_group_heading(row) && !above_pins(row))
            return row_name(row);
    }
    return NULL;
}

/*
 * Whether the search shows these devices, in this order, under the Pinned heading, above the
 * others it found, under their sections' or groups' headings, which don't list them again.
 */
static gboolean pinned_group_shown(TsWindow *window, char *const *names, size_t n)
{
    const char *pinned = ts_section_title(TS_SECTION_PINNED);
    GtkListBox *sidebar = find_sidebar(GTK_WIDGET(window));
    GtkListBoxRow *row;
    size_t shown = 0;

    for (int i = 0; sidebar != NULL && (row = gtk_list_box_get_row_at_index(sidebar, i)) != NULL;
         i++) {
        const char *heading = row_heading(row), *name = row_name(row);

        if (!gtk_widget_get_child_visible(GTK_WIDGET(row))) /* the search left it out */
            continue;
        if (shown < n) {
            if (g_strcmp0(name, names[shown]) != 0 ||
                g_strcmp0(heading, shown == 0 ? pinned : NULL) != 0)
                return FALSE;
        } else {
            if (shown == n && (heading == NULL || strcmp(heading, pinned) == 0))
                return FALSE;
            for (size_t j = 0; j < n; j++) {
                if (g_strcmp0(name, names[j]) == 0)
                    return FALSE;
            }
        }
        shown++;
    }
    return shown > n;
}

/* The sidebar's row of the group's heading with this title, or NULL. */
static GtkListBoxRow *find_heading(GtkListBox *sidebar, const char *title)
{
    GtkListBoxRow *row;

    for (int i = 0; (row = gtk_list_box_get_row_at_index(sidebar, i)) != NULL; i++) {
        if (is_group_heading(row) && g_strcmp0(row_heading(row), title) == 0)
            return row;
    }
    return NULL;
}

/* How many rows the sidebar shows under a group's heading, up to the next heading. */
static guint group_rows_shown(GtkListBox *sidebar, GtkListBoxRow *heading)
{
    GtkListBoxRow *row;
    guint shown = 0;

    for (int i = gtk_list_box_row_get_index(heading) + 1;
         (row = gtk_list_box_get_row_at_index(sidebar, i)) != NULL && !is_group_heading(row); i++) {
        if (gtk_widget_get_child_visible(GTK_WIDGET(row)))
            shown++;
    }
    return shown;
}

/* Whether screen readers hear a group's heading by its whole title, as its tooltip gives it, and
 * its count of devices online, as it shows it, as its description, rather than the title again. */
static gboolean heading_named(GtkListBoxRow *heading)
{
    GtkWidget *arrow = gtk_widget_get_last_child(gtk_list_box_row_get_child(heading));
    GtkWidget *count = arrow != NULL ? gtk_widget_get_prev_sibling(arrow) : NULL;
    const char *title = gtk_widget_get_tooltip_text(GTK_WIDGET(heading));
    char *wrong_name, *wrong_description;
    gboolean named;

    if (title == NULL || !GTK_IS_LABEL(count))
        return FALSE;
    wrong_name = gtk_test_accessible_check_property(GTK_ACCESSIBLE(heading),
                                                    GTK_ACCESSIBLE_PROPERTY_LABEL, title);
    wrong_description =
        gtk_test_accessible_check_property(GTK_ACCESSIBLE(heading),
                                           GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                           gtk_label_get_text(GTK_LABEL(count)));
    named = wrong_name == NULL && wrong_description == NULL;
    g_free(wrong_name);
    g_free(wrong_description);
    return named;
}

/* Activates a group's heading, as a click does, and checks that it still shows, and says it's now
 * collapsed, or expanded, to screen readers too, with its arrow pointing on, or down. */
static gboolean heading_toggles(GtkListBoxRow *heading, gboolean collapsed)
{
    GtkWidget *arrow;
    char *wrong;
    gboolean toggled;

    gtk_widget_activate(GTK_WIDGET(heading));
    arrow = gtk_widget_get_last_child(gtk_list_box_row_get_child(heading));
    wrong = gtk_test_accessible_check_state(GTK_ACCESSIBLE(heading), GTK_ACCESSIBLE_STATE_EXPANDED,
                                            !collapsed);
    toggled = wrong == NULL && GTK_IS_IMAGE(arrow) &&
              g_strcmp0(gtk_image_get_icon_name(GTK_IMAGE(arrow)),
                        collapsed ? "pan-end-symbolic" : "pan-down-symbolic") == 0 &&
              gtk_widget_get_child_visible(GTK_WIDGET(heading));
    g_free(wrong);
    return toggled;
}

/*
 * Collapses the groups with these titles through their headings, as a click
 * does, expands them, and collapses them again, and checks that their
 * devices' rows hide, up to the next heading, then show again, as many as
 * before, then hide; that each heading says whether it's collapsed, to screen
 * readers too, with its arrow pointing on or down; and that screen readers
 * hear it by its title, its count as its description.
 */
static gboolean groups_follow(TsWindow *window, char *const *titles)
{
    GtkListBox *sidebar = find_sidebar(GTK_WIDGET(window));

    for (size_t t = 0; sidebar != NULL && t < 2 && titles[t] != NULL; t++) {
        GtkListBoxRow *heading = find_heading(sidebar, titles[t]);
        guint shown;

        if (heading == NULL || !gtk_list_box_row_get_activatable(heading) ||
            !heading_named(heading))
            return FALSE;
        shown = group_rows_shown(sidebar, heading);
        if (shown == 0 || !heading_toggles(heading, TRUE) ||
            group_rows_shown(sidebar, heading) != 0 || !heading_toggles(heading, FALSE) ||
            group_rows_shown(sidebar, heading) != shown || !heading_toggles(heading, TRUE) ||
            group_rows_shown(sidebar, heading) != 0)
            return FALSE;
    }
    return sidebar != NULL;
}

/* Scrolls the sidebar to its first group's heading, as far as it goes, once a frame laid it out. */
static gboolean scroll_to_groups(TsWindow *window)
{
    GtkListBox *sidebar = find_sidebar(GTK_WIDGET(window));
    GtkWidget *scroller =
        sidebar != NULL ? gtk_widget_get_ancestor(GTK_WIDGET(sidebar), GTK_TYPE_SCROLLED_WINDOW) : NULL;
    GtkListBoxRow *row;
    graphene_point_t at;

    for (int i = 0; scroller != NULL && (row = gtk_list_box_get_row_at_index(sidebar, i)) != NULL;
         i++) {
        if (!is_group_heading(row) || !gtk_widget_get_child_visible(GTK_WIDGET(row)))
            continue;
        if (!gtk_widget_compute_point(GTK_WIDGET(row), GTK_WIDGET(sidebar), &GRAPHENE_POINT_INIT(0, 0),
                                      &at))
            return FALSE;
        /* Its margin above it too. */
        gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller)),
                                 MAX(at.y - (float)gtk_widget_get_margin_top(GTK_WIDGET(row)), 0.0f));
        return TRUE;
    }
    return FALSE;
}

/*
 * Whether the search shows all the devices of the people with this name, and
 * theirs alone, each in its group under that group's heading, or in its
 * section, each heading shown naming the person, and one heading at least.
 * The run pins none, which a search would list first, under Pinned.
 */
static gboolean person_found(TsWindow *window, const char *name)
{
    const ts_status *status = &ts_window_get_snapshot(window)->status;
    GtkListBox *sidebar = find_sidebar(GTK_WIDGET(window));
    GtkListBoxRow *row;
    const char *heading = NULL;
    guint devices = 0, theirs = 0, headings = 0;

    for (size_t j = 0; j < status->n_peers; j++) {
        if (strcmp(ts_person_name(&status->peers[j]), name) == 0)
            theirs++;
    }
    for (int i = 0; sidebar != NULL && (row = gtk_list_box_get_row_at_index(sidebar, i)) != NULL;
         i++) {
        const char *shown = row_name(row);
        const ts_peer *peer = NULL;
        char *under;
        gboolean placed;

        if (!gtk_widget_get_child_visible(GTK_WIDGET(row)))
            continue;
        if (is_group_heading(row)) {
            if (g_strcmp0(shown, name) != 0)
                return FALSE;
            heading = row_heading(row);
            headings++;
            continue;
        }
        for (size_t j = 0; j < status->n_peers && peer == NULL; j++) {
            if (g_strcmp0(status->peers[j].name, shown) == 0)
                peer = &status->peers[j];
        }
        if (peer == NULL || strcmp(ts_person_name(peer), name) != 0)
            return FALSE;
        under = device_heading(status, peer);
        placed = ts_section_title(ts_sidebar_section(peer)) != NULL ||
                 g_strcmp0(under, heading) == 0;
        g_free(under);
        if (!placed)
            return FALSE;
        devices++;
    }
    return headings > 0 && devices == theirs;
}

/*
 * Whether, while a search shows them, one at least, the groups' headings take
 * the keyboard's focus but can't be activated, say nothing to screen readers
 * of being expanded or collapsed, and show no arrow; and whether Enter in the
 * search entry then selects the first row shown that can be selected, a device
 * or a service, never a heading.
 */
static gboolean search_headings_follow(TsWindow *window)
{
    GtkListBox *sidebar = find_sidebar(GTK_WIDGET(window));
    GtkWidget *bar = find_of_type(GTK_WIDGET(window), GTK_TYPE_SEARCH_BAR);
    GtkWidget *entry = bar != NULL ? find_of_type(bar, GTK_TYPE_SEARCH_ENTRY) : NULL;
    GtkListBoxRow *row, *first = NULL;
    guint headings = 0;

    if (sidebar == NULL || entry == NULL)
        return FALSE;
    for (int i = 0; (row = gtk_list_box_get_row_at_index(sidebar, i)) != NULL; i++) {
        GtkWidget *arrow;

        if (!gtk_widget_get_child_visible(GTK_WIDGET(row)))
            continue;
        if (!is_group_heading(row)) {
            if (first == NULL && gtk_list_box_row_get_selectable(row))
                first = row;
            continue;
        }
        arrow = gtk_widget_get_last_child(gtk_list_box_row_get_child(row));
        if (!gtk_widget_get_focusable(GTK_WIDGET(row)) || gtk_list_box_row_get_activatable(row) ||
            gtk_test_accessible_has_state(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_STATE_EXPANDED) ||
            !GTK_IS_IMAGE(arrow) || gtk_widget_get_visible(arrow))
            return FALSE;
        headings++;
    }
    if (headings == 0)
        return FALSE;
    g_signal_emit_by_name(entry, "activate"); /* as Enter does */
    return first != NULL && gtk_list_box_get_selected_row(sidebar) == first;
}

/* Pins a device as the user would: shows its page and presses its Pin button. */
static gboolean press_pin(Screenshots *s, const char *id)
{
    GtkWidget *button;
    GVariant *state;
    gboolean pinned;

    ts_window_show_peer(s->window, id);
    button = find_action_button(GTK_WIDGET(s->window), "win.pin");
    if (button == NULL || !gtk_widget_is_sensitive(button) ||
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button))) {
        fail(s, "the device's page has no Pin button to press");
        return FALSE;
    }
    g_signal_emit_by_name(button, "clicked"); /* as a click does, without its animation's wait */
    state = g_action_group_get_action_state(G_ACTION_GROUP(s->window), "pin");
    pinned = state != NULL && g_variant_get_boolean(state) &&
             gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button));
    if (state != NULL)
        g_variant_unref(state);
    if (!pinned)
        fail(s, "pressing Pin didn't pin the device");
    return pinned;
}

/* Watches the device shown as the user would, turning its page's Watch switch on, and checks the
 * window keeps it watched. */
static gboolean watch_device(Screenshots *s, const char *id)
{
    GtkWidget *row = find_row(GTK_WIDGET(s->window), "Watch This Device");

    if (row == NULL || !gtk_widget_is_sensitive(row) ||
        adw_switch_row_get_active(ADW_SWITCH_ROW(row))) {
        fail(s, "the device's page has no Watch switch to turn on");
        return FALSE;
    }
    adw_switch_row_set_active(ADW_SWITCH_ROW(row), TRUE);
    if (!ts_window_is_watched(s->window, id)) {
        fail(s, "turning Watch on didn't watch the device");
        return FALSE;
    }
    g_free(s->watched_peer);
    s->watched_peer = g_strdup(id);
    return TRUE;
}

/*
 * Opens a terminal on the device shown as the user would: types SSH_USER, spaces around it, as its
 * SSH group's user, and presses Open Terminal; checks that the window would run the first of
 * ts_terminals with ssh to the device as SSH_USER, at the name or the address ts_ssh_host gives,
 * and keeps SSH_USER for it, unless it's this computer's user name, which needs no keeping. As in a
 * Flatpak, it presses Copy Command instead, and checks that the window opens no terminal but copies
 * the command, `ssh -l SSH_USER -- HOST`, and keeps the user as Open Terminal does.
 */
static gboolean ssh_opens(Screenshots *s, const char *id)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(s->window);
    const ts_peer *peer = ts_status_find_peer(&snapshot->status, id);
    const char *host = peer != NULL ? ts_ssh_host(&snapshot->status, &snapshot->prefs, peer) : NULL;
    gboolean flatpak = ts_flatpak_sandboxed();
    GtkWidget *row = find_row(GTK_WIDGET(s->window), TS_SSH_USER_TITLE);
    GtkWidget *button = find_button(GTK_WIDGET(s->window), ssh_button_label());
    const char *kept = strcmp(SSH_USER, g_get_user_name()) != 0 ? SSH_USER : NULL;
    char *terminal = g_build_filename("/usr/bin", ts_terminals[0].program, NULL);
    GPtrArray *want = g_ptr_array_new();
    char *copied;
    gboolean ok;

    if (host == NULL || row == NULL || button == NULL || !gtk_widget_is_sensitive(button)) {
        g_ptr_array_unref(want);
        g_free(terminal);
        fail(s, "the device's page has no SSH group to open a terminal with");
        return FALSE;
    }
    g_ptr_array_add(want, terminal);
    if (ts_terminals[0].exec != NULL)
        g_ptr_array_add(want, (gpointer)ts_terminals[0].exec);
    g_ptr_array_add(want, "/usr/bin/ssh");
    g_ptr_array_add(want, "-l");
    g_ptr_array_add(want, SSH_USER);
    g_ptr_array_add(want, "--");
    g_ptr_array_add(want, (gpointer)host);
    g_ptr_array_add(want, NULL);
    copied = g_strdup_printf("ssh -l %s -- %s", SSH_USER, host);
    g_clear_pointer(&s->launched, g_strfreev);
    gtk_editable_set_text(GTK_EDITABLE(row), " " SSH_USER " ");
    g_signal_emit_by_name(button, "clicked"); /* as a click does */
    ok = (flatpak ? s->launched == NULL && clipboard_holds(s, copied)
                  : s->launched != NULL && g_strv_equal((const char *const *)s->launched,
                                                        (const char *const *)want->pdata)) &&
         g_strcmp0(ts_window_get_ssh_user(s->window, id), kept) == 0 &&
         g_strcmp0(gtk_editable_get_text(GTK_EDITABLE(row)), SSH_USER) == 0;
    g_ptr_array_unref(want);
    g_free(terminal);
    g_free(copied);
    if (!ok)
        fail(s, flatpak ? "Copy Command, as in a Flatpak, didn't copy ssh's command to the device, "
                          "as the user typed, or opened a terminal, or didn't keep that user for it"
                        : "Open Terminal didn't open the first terminal with ssh to the device, as "
                          "the user typed, or didn't keep that user for it");
    return ok;
}

/* Pins the page's devices, an exit node and a device online, and checks that each is now first in
 * its section of the sidebar, or its group, but for the Automatic choice and the recommended exit
 * node, which stay above it, unless it's that one. */
static gboolean pin_devices(Screenshots *s, const Page *page)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(s->window);
    const ts_peer *recommended = ts_suggestion_find(&snapshot->suggestion, &snapshot->status);

    for (size_t i = 0; i < G_N_ELEMENTS(page->pin) && page->pin[i] != NULL; i++) {
        const ts_peer *peer = ts_status_find_peer(&snapshot->status, page->pin[i]);
        const char *first;
        char *heading;
        gboolean listed;

        if (peer == NULL) {
            fail(s, "the device to pin isn't listed");
            return FALSE;
        }
        if (!press_pin(s, page->pin[i]))
            return FALSE;
        /* Its section's, or its group's, first device: a pinned device online leads its group. */
        heading = device_heading(&snapshot->status, peer);
        first = heading != NULL ? first_pinned_in_sidebar(s->window, heading) : NULL;
        listed = peer == recommended || g_strcmp0(first, peer->name) == 0;
        g_free(heading);
        if (!listed) {
            fail(s, "the sidebar doesn't list the device pinned first in its section or group");
            return FALSE;
        }
    }
    return TRUE;
}

/* Shows the next page, to be saved once a frame has drawn it. */
static void show_next(Screenshots *s)
{
    const Page *page = &s->pages[s->next];
    gboolean mini = page->saved == SAVE_MINI || page->saved == SAVE_MINI_EXIT_NODES ||
                    page->saved == SAVE_MINI_ACCOUNTS;

    close_menus(s);
    if (mini && !s->mini_shown)
        ts_window_present_mini(s->window);
    else if (!mini && s->mini_shown)
        ts_window_present_full(s->window);
    s->mini_shown = mini;
    if (page->pin[0] != NULL && !pin_devices(s, page))
        return;
    if (page->peer_id != NULL)
        ts_window_show_peer(s->window, page->peer_id);
    /* Another device's page offers SSH just while tailscaled lists its host keys. */
    if (page->peer_id != NULL && page->peer_id[0] != '\0') {
        const TsSnapshot *snapshot = ts_window_get_snapshot(s->window);
        const ts_peer *peer = ts_status_find_peer(&snapshot->status, page->peer_id);

        if (peer != NULL && !ssh_follows(s->window, peer)) {
            fail(s, "the device's page offers SSH though tailscaled lists no SSH host keys for it, "
                    "or doesn't offer it as the policies have it");
            return;
        }
    }
    if (page->watch && !watch_device(s, page->peer_id))
        return;
    if (page->ssh && !ssh_opens(s, page->peer_id))
        return;
    if (page->traffic) {
        ts_window_show_traffic(s->window);
        if (!traffic_follows(s->window, page->peer_id)) {
            fail(s, "the device's page doesn't show its traffic over the hour, or doesn't tell "
                    "screen readers what its graph shows");
            return;
        }
    }
    if (page->no_ping) {
        GtkWidget *button = find_button(GTK_WIDGET(s->window), "_Ping");

        if (button == NULL || gtk_widget_is_sensitive(button)) {
            fail(s, "Mullvad's exit node's page offers a ping it can't answer");
            return;
        }
    }
    if (page->mullvad) {
        ts_window_show_mullvad(s->window);
        if (!opened_country_in_use(s->window)) {
            fail(s, "the page of Mullvad's exit nodes didn't open the country in use alone");
            return;
        }
        if (open_countries(GTK_WIDGET(s->window)) == 0) {
            fail(s, "the window didn't show Mullvad's exit nodes");
            return;
        }
    }
    if (page->automatic) {
        ts_window_show_automatic(s->window);
        if (!automatic_matches(s->window)) {
            fail(s, "the page of the Automatic choice doesn't show what tailscaled can do");
            return;
        }
    }
    if (page->sharing) {
        ts_window_show_sharing(s->window);
        if (!page->policy_rows && !sharing_matches(s->window)) {
            fail(s, "the Web Sharing page doesn't show what tailscaled shares, or why it can't "
                    "share");
            return;
        }
    }
    if (page->file_sharing) {
        ts_window_show_file_sharing(s->window);
        if (!page->policy_rows && !file_sharing_matches(s->window)) {
            fail(s, "the File Sharing page doesn't show the folders tailscaled shares, or why it "
                    "can't share them");
            return;
        }
    }
    if (page->use_recommended && find_button(GTK_WIDGET(s->window), "Use") == NULL) {
        fail(s, "the sidebar doesn't offer the exit node recommended");
        return;
    }
    if (page->service != NULL && !ts_window_show_service(s->window, page->service)) {
        fail(s, "the window didn't show the service's page");
        return;
    }
    /* Another device's page, Mullvad's, the Automatic choice's, a service's, the Web Sharing page
     * or the File Sharing page closes the one pinged, and the ping with it. */
    if (s->pinged_peer != NULL &&
        (page->mullvad || page->automatic || page->sharing || page->file_sharing ||
         page->service != NULL ||
         (page->peer_id != NULL && strcmp(page->peer_id, s->pinged_peer) != 0))) {
        g_clear_pointer(&s->pinged_peer, g_free);
        if (ts_window_get_ping(s->window) != NULL) {
            fail(s, "the window kept the ping of a device whose page closed");
            return;
        }
    }
    if (page->collapse[0] != NULL && !groups_follow(s->window, page->collapse)) {
        fail(s, "collapsing a group through its heading didn't hide its devices, or the heading "
                "didn't say so");
        return;
    }
    if (page->search != NULL)
        ts_window_search(s->window, page->search);
    if (page->person != NULL && !person_found(s->window, page->person)) {
        fail(s, "the search for a person's name doesn't find all that person's devices, and "
                "theirs alone, each under its group's heading");
        return;
    }
    if (page->person != NULL && !search_headings_follow(s->window)) {
        fail(s, "while searching, a group's heading can't take the keyboard's focus, can be "
                "collapsed or expanded, or says it is, or Enter in the search entry doesn't show "
                "the first device found");
        return;
    }
    if (page->pinned_group[0] != NULL &&
        !pinned_group_shown(s->window, page->pinned_group,
                            page->pinned_group[1] != NULL ? 2 : 1)) {
        fail(s, "the search doesn't list the pinned devices it found first, as Pinned");
        return;
    }
    if (page->switch_to != NULL || page->dialog_action != NULL || page->send_opened ||
        page->rename != NULL) {
        /* The dialog the page before opened goes, as the user would close it. */
        AdwDialog *open =
            adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(s->window));

        if (open != NULL)
            adw_dialog_force_close(open);
    }
    if (page->switch_to != NULL) {
        /* Switches as picking the account in the menu does; the window drops
         * fetches until the switch's answer, so the next it shows comes after
         * the switch. Meanwhile the mini window's menus can't open. */
        s->updated_handler = g_signal_connect(s->window, "updated", G_CALLBACK(on_switched), s);
        s->menus_handler = g_signal_connect(s->window, "action-enabled-changed",
                                            G_CALLBACK(on_menus_enabled_changed), s);
        g_action_group_activate_action(G_ACTION_GROUP(s->window), "account",
                                       g_variant_new_string(page->switch_to));
        return;
    }
    if (page->dialog_action != NULL) {
        g_action_group_activate_action(G_ACTION_GROUP(s->window), page->dialog_action, NULL);
        if (!dialog_shown(s->window, page->dialog_heading)) {
            fail(s, "the window didn't show the dialog its action presents");
            return;
        }
        if (g_strcmp0(page->dialog_heading, TS_PREFERENCES_TITLE) == 0 && !refresh_told(s->window)) {
            fail(s, "the preferences' Refresh Every doesn't show its subtitle as text");
            return;
        }
        if (page->about && !about_follows(s->window)) {
            fail(s, "the About window doesn't show Tailspin's version, or its troubleshooting text "
                    "doesn't name Tailspin's version, and tailscaled's version and state");
            return;
        }
        if (page->try_addresses && !control_server_dialog_follows(s->window)) {
            fail(s, "the control server dialog doesn't enable Use This Server as the address it's "
                    "given allows");
            return;
        }
        if (page->share_with != NULL && !share_port_follows(s->window, page->share_with)) {
            fail(s, "Share a Port's dialog doesn't refuse what isn't a port, or doesn't take 3000 "
                    "as the tailnet's policy lets this device share, or doesn't name the link");
            return;
        }
        if (page->try_exit_routes && !exit_routes_refused(s->window)) {
            fail(s, "the dialog that offers a route doesn't refuse one that would make this device "
                    "an exit node, though the policy locks Run as Exit Node, or refuses another");
            return;
        }
    }
    if (page->rename != NULL) {
        ts_window_ask_rename_share(s->window, page->rename);
        if (!dialog_shown(s->window, TS_RENAME_SHARE_HEADING)) {
            fail(s, "the window didn't show a share's Rename dialog");
            return;
        }
        if (!rename_follows(s->window, page->rename, page->rename_to)) {
            fail(s, "the Rename dialog doesn't refuse a name tailscaled refuses, or another "
                    "share's, or doesn't take a new one");
            return;
        }
    }
    if (page->change_shares) {
        const char *problem = change_shares(s->window);

        if (problem != NULL) {
            fail(s, problem);
            return;
        }
        s->updated_handler =
            g_signal_connect(s->window, "updated", G_CALLBACK(on_shares_changed), s);
        return;
    }
    if (page->change_control_server) {
        /* The dialog opens a frame or two after it's presented, and only then can be used. */
        s->dialog_tick =
            gtk_widget_add_tick_callback(GTK_WIDGET(s->window), on_dialog_tick, s, NULL);
        return;
    }
    if (page->check_network) {
        s->network_handler =
            g_signal_connect(s->window, "network-checked", G_CALLBACK(on_network_checked), s);
        ts_window_check_network(s->window);
        return;
    }
    if (page->ping) {
        press_ping(s);
        return;
    }
    if (page->check_connection) {
        press_check_connection(s);
        return;
    }
    if (page->send_opened) {
        /* Nothing is read or sent unless Send is pressed, which it isn't. */
        GFile *file = g_file_new_for_path("report.pdf");

        /* The window as files named on the command line find it, searching for nothing. */
        ts_window_end_search(s->window);
        ts_window_send_opened(s->window, &file, 1);
        g_object_unref(file);
        if (!dialog_shown(s->window, "Send “report.pdf”")) {
            fail(s, "the window didn't ask which device to send a file to");
            return;
        }
    }
    draw_page(s);
}

/* Adds a page to save; takes its strings. */
static void add_page(Screenshots *s, Page page)
{
    g_assert(s->n_pages < MAX_PAGES);
    s->pages[s->n_pages++] = page;
}

/* The device of a section listed first in rows, as ts_sidebar_build lists them, by name, the order
 * the sidebar had before it grouped the devices by person, or NULL. */
static const ts_peer *first_in_section(const ts_status *status, const ts_sidebar_entry *rows,
                                       size_t n, ts_section section)
{
    for (size_t i = 0; i < n; i++) {
        if (rows[i].section == section && rows[i].peer < status->n_peers)
            return &status->peers[rows[i].peer];
    }
    return NULL;
}

/* The device of a section listed last in rows, as first_in_section has them, or NULL. */
static const ts_peer *last_in_section(const ts_status *status, const ts_sidebar_entry *rows,
                                      size_t n, ts_section section)
{
    const ts_peer *last = NULL;

    for (size_t i = 0; i < n; i++) {
        if (rows[i].section == section && rows[i].peer < status->n_peers)
            last = &status->peers[rows[i].peer];
    }
    return last;
}

/* The device listed first online that runs Tailscale SSH, which Tailspin can reach, or NULL. */
static const ts_peer *first_with_ssh(const TsSnapshot *snapshot, const ts_sidebar_entry *rows,
                                     size_t n)
{
    const ts_status *status = &snapshot->status;

    for (size_t i = 0; i < n; i++) {
        if (rows[i].section == TS_SECTION_ONLINE && rows[i].peer < status->n_peers &&
            ts_ssh_host(status, &snapshot->prefs, &status->peers[rows[i].peer]) != NULL)
            return &status->peers[rows[i].peer];
    }
    return NULL;
}

/*
 * The pages of the devices by person: the window, showing the device at the
 * top of the second group, with the tagged devices' group and, of the
 * people's groups after the second, the one with the most devices, the first
 * such, collapsed; then a search for that person's name, which finds their
 * devices though their group is collapsed. None without two groups, the second
 * a person's, and a person's after them.
 */
static void plan_groups(Screenshots *s, const ts_status *status)
{
    size_t cap = status->n_peers + TS_SIDEBAR_EXTRA_ROWS;
    ts_group *groups = g_new(ts_group, MAX(status->n_peers, 1));
    ts_sidebar_entry *rows = g_new(ts_sidebar_entry, cap);
    size_t *row_groups = g_new(size_t, cap), *counts;
    size_t n_groups = ts_sidebar_groups(status, groups, status->n_peers), n, most = SIZE_MAX;
    const ts_peer *top = NULL; /* the second group's first row's device */
    char *collapse[2] = {NULL, NULL};

    n = ts_sidebar_build(status, NULL, NULL, NULL, FALSE, rows, cap);
    ts_sidebar_group_rows(status, groups, n_groups, rows, n, row_groups);
    counts = g_new0(size_t, n_groups + 1);
    for (size_t i = 0; i < n; i++) {
        if (row_groups[i] < n_groups)
            counts[row_groups[i]]++;
        if (row_groups[i] == 1 && top == NULL && rows[i].peer < status->n_peers)
            top = &status->peers[rows[i].peer];
    }
    for (size_t g = 1; g < n_groups; g++) {
        if (groups[g].kind == TS_GROUP_TAGGED)
            collapse[1] = ts_search_group_title(status, &groups[g]);
        else if (g > 1 && groups[g].kind == TS_GROUP_PERSON &&
                 (most == SIZE_MAX || counts[g] > counts[most]))
            most = g;
    }
    if (most != SIZE_MAX)
        collapse[0] = ts_search_group_title(status, &groups[most]);
    if (n_groups >= 2 && groups[1].kind == TS_GROUP_PERSON && top != NULL && collapse[0] != NULL) {
        const char *person = ts_person_name(&status->peers[groups[most].peer]);
        char *search = g_strconcat(s->groups, "-search", NULL);

        g_ptr_array_add(s->names, search);
        add_page(s, (Page){.name = s->groups,
                           .peer_id = g_strdup(top->id),
                           .collapse = {collapse[0], collapse[1]}});
        add_page(s, (Page){.name = search, .search = g_strdup(person), .person = g_strdup(person)});
    } else {
        g_free(collapse[0]);
        g_free(collapse[1]);
    }
    g_free(counts);
    g_free(row_groups);
    g_free(rows);
    g_free(groups);
}

/* A page's name made from the policy run's: NAME and suffix. */
static const char *policy_page(Screenshots *s, const char *suffix)
{
    char *name = g_strconcat(s->policy, suffix, NULL);

    g_ptr_array_add(s->names, name);
    return name;
}

/* A page's name made from the File Sharing run's, as policy_page. */
static const char *file_sharing_page(Screenshots *s, const char *suffix)
{
    char *name = g_strconcat(s->file_sharing, suffix, NULL);

    g_ptr_array_add(s->names, name);
    return name;
}

/* A page's name made from the Web Sharing run's, as policy_page. */
static const char *sharing_page(Screenshots *s, const char *suffix)
{
    char *name = g_strconcat(s->sharing, suffix, NULL);

    g_ptr_array_add(s->names, name);
    return name;
}

/*
 * The pages that show what the policies lock or hide, named after the run:
 * this device's, with the routes it offers, and the sidebar; the exit node's,
 * while they lock or hide choosing it, Taildrop or SSH; while the exit node is
 * locked, Mullvad's exit nodes, and the Automatic choice from a tailscaled
 * that can choose it; the Web Sharing page, while they lock sharing, or
 * Funnel, but don't hide sharing; the File Sharing page, while they lock
 * Taildrive; the main menu, while they lock or hide one of its
 * items; while Tailspin's policy locks or hides Run as Exit Node, but not
 * Offer…, and this device offers OFFERED_HALF, the dialog that offers a route,
 * refusing SPLIT_EXIT_ROUTE; the preferences, unless Taildrop is shown
 * as without a policy; the tray's menu, while Tailspin's policy locks or
 * hides what it shows at its top, as the accounts' items show only in their
 * submenu; and the mini window, while they lock or hide its menus. Else
 * they'd show nothing new.
 */
static void plan_policy_pages(Screenshots *s, const TsSnapshot *snapshot, const ts_peer *exit_node)
{
    ts_item_state exit_state = ts_window_get_item_state(s->window, TS_POLICY_EXIT_NODES);
    gboolean locked = exit_state == TS_ITEM_LOCKED || exit_state == TS_ITEM_ENFORCED;

    add_page(s, (Page){.name = policy_page(s, ""), .peer_id = g_strdup(""), .policy_rows = TRUE});
    if (exit_node != NULL &&
        (exit_state != TS_ITEM_SHOWN ||
         ts_window_get_item_state(s->window, TS_POLICY_TAILDROP) != TS_ITEM_SHOWN ||
         ts_window_get_item_state(s->window, TS_POLICY_SSH) != TS_ITEM_SHOWN))
        add_page(s, (Page){.name = policy_page(s, "-peer"),
                           .peer_id = g_strdup(exit_node->id),
                           .policy_rows = TRUE});
    if (snapshot->status.n_mullvad > 0 && locked)
        add_page(s, (Page){.name = policy_page(s, "-mullvad"), .mullvad = TRUE});
    if (locked && lists_automatic(&snapshot->status) &&
        ts_auto_exit_node_supported(snapshot->status.version))
        add_page(s, (Page){.name = policy_page(s, "-automatic"), .automatic = TRUE,
                           .policy_rows = TRUE});
    /* The Web Sharing page, while the policies lock sharing, or Funnel, and don't hide sharing. */
    if (shown(s->window, TS_POLICY_SERVE) &&
        (ts_window_get_item_state(s->window, TS_POLICY_SERVE) != TS_ITEM_SHOWN ||
         ts_window_get_item_state(s->window, TS_POLICY_FUNNEL) == TS_ITEM_LOCKED))
        add_page(s, (Page){.name = policy_page(s, "-sharing"), .sharing = TRUE,
                           .policy_rows = TRUE});
    /* The File Sharing page, while they lock Taildrive. */
    if (ts_window_get_item_state(s->window, TS_POLICY_TAILDRIVE) == TS_ITEM_LOCKED)
        add_page(s, (Page){.name = policy_page(s, "-file-sharing"), .file_sharing = TRUE,
                           .policy_rows = TRUE});
    if (exit_state != TS_ITEM_SHOWN ||
        ts_window_get_item_state(s->window, TS_POLICY_ACCOUNTS) != TS_ITEM_SHOWN ||
        ts_window_get_item_state(s->window, TS_POLICY_ADMIN_CONSOLE) != TS_ITEM_SHOWN ||
        ts_window_get_item_state(s->window, TS_POLICY_LOG_OUT) != TS_ITEM_SHOWN)
        add_page(s, (Page){.name = policy_page(s, "-menu"), .saved = SAVE_MAIN_MENU});
    /* After the window's pages without a dialog, as it would stay open over them: the preferences
     * close it, and the tray's menu and the mini window show in windows of their own. */
    if (!ts_policy_allows(&ts_window_get_policy(s->window)->policy, TS_POLICY_RUN_EXIT_NODE) &&
        ts_window_get_item_state(s->window, TS_POLICY_OFFER_ROUTES) == TS_ITEM_SHOWN &&
        offers(&snapshot->prefs, OFFERED_HALF))
        add_page(s, (Page){.name = policy_page(s, "-offer-route"),
                           .peer_id = g_strdup(""),
                           .dialog_action = "offer-route",
                           .dialog_heading = TS_OFFER_ROUTE_HEADING,
                           .try_exit_routes = TRUE});
    if (ts_window_get_item_state(s->window, TS_POLICY_TAILDROP) != TS_ITEM_SHOWN)
        add_page(s, (Page){.name = policy_page(s, "-preferences"),
                           .dialog_action = "preferences",
                           .dialog_heading = TS_PREFERENCES_TITLE,
                           .policy_rows = TRUE});
    if (!ts_policy_allows(&ts_window_get_policy(s->window)->policy, TS_POLICY_EXIT_NODES) ||
        !shown(s->window, TS_POLICY_ACCOUNTS))
        add_page(s, (Page){.name = policy_page(s, "-tray-menu"), .saved = SAVE_TRAY_MENU});
    if (exit_state != TS_ITEM_SHOWN || ts_window_get_item_state(s->window, TS_POLICY_ACCOUNTS) != TS_ITEM_SHOWN)
        add_page(s, (Page){.name = policy_page(s, "-mini"), .saved = SAVE_MINI});
}

/*
 * The pages tailscaled's state lets the window show: the login page; the mini
 * window, disconnected; or this device, the exit node in use or else the first
 * one listed, with the exit node recommended offered under Automatic in the
 * sidebar, if it's another, when asked the last device listed online with its
 * replies to a ping, that device's traffic over the hour the first reads made
 * up (see TRAFFIC_READS), Mullvad's exit nodes while the tailnet has them
 * (mullvad-in-use while one of them is the exit node in use), the Automatic
 * choice while there are exit nodes (automatic-in-use while tailscaled chooses
 * the exit node itself, automatic-unsupported from a tailscaled that can't),
 * the first service listed, the Web Sharing page, the File Sharing page, the
 * first device listed online or else offline,
 * the first device listed online that runs Tailscale SSH, its terminal opened as SSH_USER,
 * then, with exit nodes and devices online, the last exit node and device
 * online listed pinned with their pages' Pin buttons, the device's page shown,
 * and a search for the tailnet's domain, which lists them as Pinned, then the
 * search for the first device's name, the main menu open over it, while the
 * menu offers it the dialog that says how to add an account, the preferences
 * window, while this device can share, Share a Port's dialog sharing port 3000
 * with the tailnet, while it can share folders, the Rename dialog of the first
 * folder shared, this device's page with the dialog that offers a subnet route
 * from it, the About window, while a device can take files the question of which
 * device to send a file named on the command line to, the tray icon's menu,
 * the notifications Tailspin sends as a login is needed and files come, the
 * mini window (mini-automatic while tailscaled chooses the exit node itself,
 * else mini-mullvad while one of Mullvad's exit nodes is in use), its exit
 * node picker and, while the main menu lists accounts, its account switcher,
 * and then, if asked to switch accounts and another is saved, the window
 * switched to it. Asked for the Web Sharing page alone, connected, it and,
 * while this device can share, Share a Port's dialog, sharing port 3000 with
 * the internet; asked for the File Sharing page alone, connected, it, or, to
 * change its shares, while this device can share folders and shares two, the
 * first share's Rename dialog, then the page once changed; asked for the
 * devices by person alone, connected, the pages plan_groups gives. Listed
 * means, here, in the order first_in_section has the devices, by name, as the
 * list had them before it grouped them by person.
 */
static void plan_pages(Screenshots *s, const TsSnapshot *snapshot)
{
    const ts_status *status = &snapshot->status;
    const ts_peer *recommended = ts_suggestion_find(&snapshot->suggestion, status);
    const ts_peer *exit_node = NULL, *peer, *pinged, *traffic, *ssh, *pinned_exit, *pinned;
    gboolean mullvad_in_use = FALSE;
    ts_sidebar_entry *rows;
    size_t n;

    /* The one page after changing the control server, which Change… asks for while logged out. */
    if (s->control_server != NULL) {
        if (ts_logged_out(status->backend_state, &snapshot->prefs))
            add_page(s, (Page){.name = s->control_server,
                               .dialog_action = "control-server",
                               .dialog_heading = TS_CONTROL_SERVER_HEADING,
                               .change_control_server = TRUE,
                               .login = TRUE});
        return;
    }
    if (status->backend_state == TS_BACKEND_NEEDS_LOGIN) {
        /* The login page, with its control server as the policies have it. */
        if (s->policy != NULL) {
            add_page(s, (Page){.name = policy_page(s, ""), .policy_rows = TRUE});
            return;
        }
        /* Logged out, needing to finish a login, or holding a login whose key expired. */
        if (status->auth_url[0] != '\0') {
            add_page(s, (Page){.name = "needs-login", .login = TRUE});
        } else if (!ts_logged_out(status->backend_state, &snapshot->prefs)) {
            add_page(s, (Page){.name = "login-expired", .login = TRUE});
        } else {
            add_page(s, (Page){.name = "logged-out", .login = TRUE});
            add_page(s, (Page){.name = "control-server",
                               .dialog_action = "control-server",
                               .dialog_heading = TS_CONTROL_SERVER_HEADING,
                               .try_addresses = TRUE});
        }
        return;
    }
    if (status->backend_state == TS_BACKEND_STOPPED) {
        add_page(s, (Page){.name = "mini-disconnected", .saved = SAVE_MINI});
        return;
    }
    if (status->backend_state != TS_BACKEND_RUNNING || !status->have_self)
        return;
    /* The File Sharing page alone; or, to change its shares, while this device can share folders
     * and shares two, the first's Rename dialog over it, then the page once the window has renamed
     * that share, shared the root and stopped the second. */
    if (s->file_sharing != NULL) {
        if (!s->file_sharing_change) {
            add_page(s, (Page){.name = s->file_sharing, .file_sharing = TRUE});
        } else if (snapshot->have_drive && snapshot->drive.n_shares >= 2 &&
                   g_action_group_get_action_enabled(G_ACTION_GROUP(s->window), "share-folder")) {
            add_page(s, (Page){.name = s->file_sharing,
                               .file_sharing = TRUE,
                               .rename = g_strdup(snapshot->drive.shares[0].name),
                               .rename_to = CHANGE_RENAME_TO});
            add_page(s, (Page){.name = file_sharing_page(s, "-changed"),
                               .file_sharing = TRUE,
                               .change_shares = TRUE});
        }
        return;
    }
    if (s->groups != NULL) {
        plan_groups(s, status);
        return;
    }
    /* The Web Sharing page alone, with Share a Port's dialog while it can share, sharing with the
     * internet. */
    if (s->sharing != NULL) {
        add_page(s, (Page){.name = s->sharing, .sharing = TRUE});
        if (g_action_group_get_action_enabled(G_ACTION_GROUP(s->window), "share-port"))
            add_page(s, (Page){.name = sharing_page(s, "-share-port"),
                               .sharing = TRUE,
                               .dialog_action = "share-port",
                               .dialog_heading = TS_SHARE_PORT_HEADING,
                               .share_with = "internet"});
        return;
    }
    rows = g_new(ts_sidebar_entry, status->n_peers + TS_SIDEBAR_EXTRA_ROWS);
    n = ts_sidebar_build(status, NULL, NULL, recommended != NULL ? recommended->id : NULL, TRUE,
                         rows, status->n_peers + TS_SIDEBAR_EXTRA_ROWS);
    for (size_t i = 0; i < status->n_peers && exit_node == NULL; i++) {
        if (status->peers[i].exit_node)
            exit_node = &status->peers[i];
    }
    if (exit_node == NULL)
        exit_node = first_in_section(status, rows, n, TS_SECTION_EXIT_NODES);
    peer = first_in_section(status, rows, n, TS_SECTION_ONLINE);
    if (peer == NULL)
        peer = first_in_section(status, rows, n, TS_SECTION_OFFLINE);
    if (s->policy != NULL) {
        plan_policy_pages(s, snapshot, exit_node);
        g_free(rows);
        return;
    }
    /* The one page after checking a device's connection: the last listed online's. */
    if (s->connection != NULL) {
        const ts_peer *checked = last_in_section(status, rows, n, TS_SECTION_ONLINE);

        if (checked != NULL)
            add_page(s, (Page){.name = s->connection,
                               .peer_id = g_strdup(checked->id),
                               .check_connection = TRUE});
        g_free(rows);
        return;
    }
    /* As in a Flatpak, the one page of the first device online that runs Tailscale SSH, with Copy
     * Command pressed in Open Terminal's place. */
    if (ts_flatpak_sandboxed()) {
        ssh = first_with_ssh(snapshot, rows, n);
        if (ssh != NULL)
            add_page(s, (Page){.name = "ssh-copy", .peer_id = g_strdup(ssh->id), .ssh = TRUE});
        g_free(rows);
        return;
    }
    add_page(s, (Page){.name = "connected", .peer_id = g_strdup("")});
    if (s->check_network)
        add_page(s, (Page){.name = "network", .peer_id = g_strdup(""), .check_network = TRUE});
    if (exit_node != NULL)
        add_page(s, (Page){.name = "exit-nodes",
                           .peer_id = g_strdup(exit_node->id),
                           .no_ping = ts_peer_is_mullvad(exit_node),
                           .use_recommended = recommended != NULL && !recommended->exit_node});
    pinged = s->ping ? last_in_section(status, rows, n, TS_SECTION_ONLINE) : NULL;
    if (pinged != NULL)
        add_page(s, (Page){.name = "ping", .peer_id = g_strdup(pinged->id), .ping = TRUE});
    /* The traffic of the device online listed last, over the hour the first reads made up. */
    traffic = last_in_section(status, rows, n, TS_SECTION_ONLINE);
    if (traffic != NULL)
        add_page(s, (Page){.name = "traffic", .peer_id = g_strdup(traffic->id), .traffic = TRUE});
    for (size_t i = 0; i < status->n_mullvad; i++)
        mullvad_in_use = mullvad_in_use || status->mullvad[i].exit_node;
    if (status->n_mullvad > 0)
        add_page(s, (Page){.name = mullvad_in_use ? "mullvad-in-use" : "mullvad", .mullvad = TRUE});
    if (lists_automatic(status))
        add_page(s, (Page){.name = !ts_auto_exit_node_supported(status->version) ? "automatic-unsupported"
                                   : ts_prefs_uses_auto_exit_node(&snapshot->prefs) ? "automatic-in-use"
                                                                                     : "automatic",
                           .automatic = TRUE});
    if (snapshot->services.n_services > 0)
        add_page(s, (Page){.name = "services",
                           .service = g_strdup(snapshot->services.services[0].name)});
    add_page(s, (Page){.name = "sharing", .sharing = TRUE});
    add_page(s, (Page){.name = "file-sharing", .file_sharing = TRUE});
    if (peer != NULL) {
        add_page(s, (Page){.name = "peer", .peer_id = g_strdup(peer->id)});
        add_page(s, (Page){.name = "watched", .peer_id = g_strdup(peer->id), .watch = TRUE});
    }
    ssh = first_with_ssh(snapshot, rows, n);
    if (ssh != NULL)
        add_page(s, (Page){.name = "ssh", .peer_id = g_strdup(ssh->id), .ssh = TRUE});
    /* The exit node and the device online listed last, which pinning puts first. */
    pinned_exit = last_in_section(status, rows, n, TS_SECTION_EXIT_NODES);
    pinned = last_in_section(status, rows, n, TS_SECTION_ONLINE);
    if (pinned_exit != NULL && pinned != NULL) {
        add_page(s, (Page){.name = "pinned",
                           .peer_id = g_strdup(pinned->id),
                           .pin = {g_strdup(pinned_exit->id), g_strdup(pinned->id)}});
        /* The tailnet's domain finds most of it, both pinned devices among it. */
        if (status->magic_dns_suffix[0] != '\0')
            add_page(s, (Page){.name = "pinned-search",
                               .peer_id = g_strdup(pinned->id),
                               .search = g_strdup(status->magic_dns_suffix),
                               .pinned_group = {g_strdup(pinned_exit->name),
                                                g_strdup(pinned->name)}});
    }
    if (peer != NULL)
        add_page(s, (Page){.name = "search",
                           .peer_id = g_strdup(peer->id),
                           .search = g_strdup(peer->name)});
    add_page(s, (Page){.name = "menu", .saved = SAVE_MAIN_MENU});
    if (snapshot->have_profiles && ts_accounts_offer_add(&snapshot->profile))
        add_page(s, (Page){.name = "add-account",
                           .dialog_action = "add-account",
                           .dialog_heading = TS_ADD_ACCOUNT_HEADING});
    add_page(s, (Page){.name = "preferences",
                       .dialog_action = "preferences",
                       .dialog_heading = TS_PREFERENCES_TITLE});
    /* Before Offer…'s, which shows this device's page again for the pages after it. */
    if (g_action_group_get_action_enabled(G_ACTION_GROUP(s->window), "share-port"))
        add_page(s, (Page){.name = "share-port",
                           .sharing = TRUE,
                           .dialog_action = "share-port",
                           .dialog_heading = TS_SHARE_PORT_HEADING,
                           .share_with = "tailnet"});
    /* The first folder shared's Rename dialog, while this device can share folders. */
    if (snapshot->have_drive && snapshot->drive.n_shares > 0 &&
        g_action_group_get_action_enabled(G_ACTION_GROUP(s->window), "share-folder"))
        add_page(s, (Page){.name = "rename-share",
                           .file_sharing = TRUE,
                           .rename = g_strdup(snapshot->drive.shares[0].name),
                           .rename_to = RENAME_TO});
    add_page(s, (Page){.name = "offer-route",
                       .peer_id = g_strdup(""),
                       .dialog_action = "offer-route",
                       .dialog_heading = TS_OFFER_ROUTE_HEADING});
    add_page(s, (Page){.name = "about",
                       .dialog_action = "about",
                       .dialog_heading = TS_ABOUT_NAME,
                       .about = TRUE});
    for (size_t i = 0; i < status->n_peers; i++) {
        if (ts_taildrop_can_send(status->peers[i].taildrop_target)) {
            add_page(s, (Page){.name = "send-to", .send_opened = TRUE});
            break;
        }
    }
    /* Late, as their windows take the focus for a while. */
    add_page(s, (Page){.name = "tray-menu", .saved = SAVE_TRAY_MENU});
    add_page(s, (Page){.name = "notifications", .saved = SAVE_NOTIFICATIONS});
    add_page(s, (Page){.name = ts_prefs_uses_auto_exit_node(&snapshot->prefs) ? "mini-automatic"
                               : mullvad_in_use                                 ? "mini-mullvad"
                                                                                : "mini",
                       .saved = SAVE_MINI});
    add_page(s, (Page){.name = "mini-exit-node", .saved = SAVE_MINI_EXIT_NODES});
    if (ts_window_get_accounts_menu(s->window) != NULL)
        add_page(s, (Page){.name = "mini-account", .saved = SAVE_MINI_ACCOUNTS});
    for (size_t i = 0; s->switch_account && snapshot->have_profiles && i < snapshot->n_profiles;
         i++) {
        if (strcmp(snapshot->profiles[i].id, snapshot->profile.id) != 0) {
            add_page(s, (Page){.name = "switched", .switch_to = g_strdup(snapshot->profiles[i].id)});
            break;
        }
    }
    g_free(rows);
}

/* The time a read's traffic is sampled at: a minute after the read before, up to TRAFFIC_READS
 * reads, then the last one's. */
static gint64 made_up_time(gpointer data)
{
    Screenshots *s = data;

    if (s->traffic_reads < TRAFFIC_READS)
        s->traffic_reads++;
    return (gint64)s->traffic_reads * TRAFFIC_READ_GAP;
}

static void on_updated(TsWindow *window, gpointer data)
{
    Screenshots *s = data;
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    char *path;
    GError *error = NULL;

    /* Connected, it reads again till the devices' traffic has its hour, as the Refresh action
     * reads. */
    if (snapshot != NULL && snapshot->status.backend_state == TS_BACKEND_RUNNING &&
        snapshot->status.n_peers > 0 && s->traffic_reads < TRAFFIC_READS) {
        g_action_group_activate_action(G_ACTION_GROUP(window), "refresh", NULL);
        return;
    }
    path = g_build_filename(s->folder, "tray-icons.png", NULL);
    g_clear_signal_handler(&s->updated_handler, window);
    if (snapshot == NULL) {
        g_free(path);
        fail(s, "tailscaled's state couldn't be read, so there are no pages to save");
        return;
    }
    /* The tray icon, and its menu in every state, though only one picture shows it. */
    if (!save_tray_icons(path, &error)) {
        char *message = g_strdup_printf("couldn't save %s: %s", path, error->message);

        g_free(path);
        g_error_free(error);
        fail(s, message);
        g_free(message);
        return;
    }
    g_print("%s\n", path);
    g_free(path);
    if (!tray_menu_matches(window)) {
        fail(s, "the tray's menu doesn't show what tailscaled showed");
        return;
    }
    plan_pages(s, snapshot);
    if (s->n_pages == 0) {
        fail(s, "the window has no pages to save while tailscaled is in this state");
        return;
    }
    show_next(s);
}

void ts_screenshot_start(TsWindow *window, const char *folder, gboolean switch_account,
                         const ts_netcheck_options *netcheck, gboolean ping, const char *connection,
                         const char *policy, const char *control_server, const char *sharing,
                         const char *file_sharing, gboolean file_sharing_change,
                         const char *groups, int height, int *status)
{
    Screenshots *s = g_new0(Screenshots, 1);
    int width;

    *status = EXIT_FAILURE;
    s->window = g_object_ref(window);
    s->folder = g_strdup(folder);
    s->switch_account = switch_account;
    s->check_network = netcheck != NULL;
    if (netcheck != NULL)
        ts_window_set_netcheck_options(window, netcheck);
    s->ping = ping;
    s->connection = g_strdup(connection);
    s->policy = g_strdup(policy);
    s->control_server = g_strdup(control_server);
    s->sharing = g_strdup(sharing);
    s->file_sharing = g_strdup(file_sharing);
    s->file_sharing_change = file_sharing_change;
    s->groups = g_strdup(groups);
    s->names = g_ptr_array_new_with_free_func(g_free);
    s->status = status;
    ts_window_set_traffic_clock(window, made_up_time, s);
    ts_window_set_terminal_launch(window, launch_recorded, s);
    gtk_window_get_default_size(GTK_WINDOW(window), &width, NULL);
    gtk_window_set_default_size(GTK_WINDOW(window), width, height > 0 ? height : WINDOW_HEIGHT);
    /* A page is saved as soon as a frame draws it, so nothing may still be animating. */
    g_object_set(gtk_widget_get_settings(GTK_WIDGET(window)), "gtk-enable-animations", FALSE, NULL);
    s->updated_handler = g_signal_connect(window, "updated", G_CALLBACK(on_updated), s);
    s->timeout = g_timeout_add_seconds(TIMEOUT_SECONDS, on_timeout, s);
    /* As Tailspin starts when the mini window was open last: it shows before tailscaled's state is
     * read, and its rows come after; its pages wait for it to fit them. */
    ts_window_present_mini(window);
    s->mini_shown = TRUE;
}
