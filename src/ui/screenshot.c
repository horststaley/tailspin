#include "ui/screenshot.h"

#include <stdlib.h>
#include <string.h>

#include "core/sidebar.h"
#include "ui/accounts.h"
#include "ui/client.h"

/* How long tailscaled's state and then every page may take to appear. */
#define TIMEOUT_SECONDS 30
#define MAX_PAGES 7
/* Tall enough for the longest page, so that each picture shows a whole page. */
#define WINDOW_HEIGHT 1100

typedef struct {
    const char *name; /* the file's name, without .png */
    char *peer_id;    /* the device to show: "" for this device, NULL to keep the page shown */
    char *search;     /* what to search the sidebar for, or NULL */
    gboolean menu;    /* the main menu, open, rather than the window */
    char *switch_to;  /* the account to switch to first, through the window's action, or NULL */
    const char *dialog_action;  /* a window action that presents a dialog first, or NULL */
    const char *dialog_heading; /* that dialog's heading */
} Page;

typedef struct {
    TsWindow *window;
    char *folder;
    gboolean switch_account; /* also switch accounts: see ts_screenshot_start */
    int *status;
    Page pages[MAX_PAGES];
    guint n_pages;
    guint next; /* the page being drawn */
    gulong updated_handler;
    GtkWidget *target;     /* what the page saves: the window, or the main menu's popover */
    GdkFrameClock *clock;  /* the target's */
    gint64 shown_in_frame; /* the frame counter when the page was shown */
    gulong paint_handler;
    guint timeout;
} Screenshots;

/* Destroys the window, which quits the application, as its close button does;
 * closing it while a dialog is open would only close the dialog. */
static void close_window(gpointer window)
{
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
}

/* Ends with the window, and so the application. */
static void finish(Screenshots *s, gboolean saved_all)
{
    g_clear_handle_id(&s->timeout, g_source_remove);
    g_clear_signal_handler(&s->updated_handler, s->window);
    if (s->clock != NULL)
        g_clear_signal_handler(&s->paint_handler, s->clock);
    g_clear_object(&s->clock);
    if (saved_all)
        *s->status = EXIT_SUCCESS;
    for (guint i = 0; i < s->n_pages; i++) {
        g_free(s->pages[i].peer_id);
        g_free(s->pages[i].search);
        g_free(s->pages[i].switch_to);
    }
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
    texture = gsk_renderer_render_texture(renderer, node, &viewport);
    gsk_render_node_unref(node);
    png = gdk_texture_save_to_png_bytes(texture);
    g_object_unref(texture);
    saved = g_file_set_contents(path, g_bytes_get_data(png, NULL), (gssize)g_bytes_get_size(png),
                                error);
    g_bytes_unref(png);
    return saved;
}

/* Whether a menu item has this label and, if want_target isn't NULL, this string target. */
static gboolean item_is(GMenuModel *menu, int i, const char *want_label, const char *want_target)
{
    char *label = NULL;
    GVariant *target = g_menu_model_get_item_attribute_value(menu, i, G_MENU_ATTRIBUTE_TARGET,
                                                             G_VARIANT_TYPE_STRING);
    gboolean is;

    g_menu_model_get_item_attribute(menu, i, G_MENU_ATTRIBUTE_LABEL, "s", &label);
    is = g_strcmp0(label, want_label) == 0 &&
         (want_target == NULL ||
          (target != NULL && strcmp(g_variant_get_string(target, NULL), want_target) == 0));
    g_free(label);
    if (target != NULL)
        g_variant_unref(target);
    return is;
}

/*
 * Whether the main menu lists the accounts as the window read them: after its
 * first section, an "Accounts" one with an item for each saved profile, the
 * current one checked by the account action's state, then the offer to add
 * one while a saved one is current; or no such section while there's nothing
 * to list.
 */
static gboolean menu_lists_accounts(TsWindow *window, GtkWidget *popover)
{
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);
    GMenuModel *menu = gtk_popover_menu_get_menu_model(GTK_POPOVER_MENU(popover));
    gboolean add, listed, ok;
    GMenuModel *section;
    GVariant *state;

    if (menu == NULL || g_menu_model_get_n_items(menu) < 2 || snapshot == NULL)
        return FALSE;
    listed = item_is(menu, 1, "Accounts", NULL);
    add = snapshot->have_profiles && ts_accounts_offer_add(&snapshot->profile);
    if (!snapshot->have_profiles || (snapshot->n_profiles == 0 && !add))
        return !listed;
    if (!listed || !g_action_group_get_action_enabled(G_ACTION_GROUP(window), "account"))
        return FALSE;
    state = g_action_group_get_action_state(G_ACTION_GROUP(window), "account");
    ok = state != NULL && g_variant_is_of_type(state, G_VARIANT_TYPE_STRING) &&
         strcmp(g_variant_get_string(state, NULL), snapshot->profile.id) == 0;
    if (state != NULL)
        g_variant_unref(state);
    section = g_menu_model_get_item_link(menu, 1, G_MENU_LINK_SECTION);
    ok = ok && section != NULL &&
         g_menu_model_get_n_items(section) == (int)snapshot->n_profiles + (add ? 1 : 0);
    for (size_t i = 0; ok && i < snapshot->n_profiles; i++) {
        char *label = ts_account_label(&snapshot->profiles[i]);

        ok = item_is(section, (int)i, label, snapshot->profiles[i].id);
        g_free(label);
    }
    if (ok && add)
        ok = item_is(section, (int)snapshot->n_profiles, TS_ADD_ACCOUNT_LABEL, NULL);
    g_clear_object(&section);
    return ok;
}

/*
 * Whether the window's last frame drew its page in full. A dialog the window
 * presents opens a frame or two after it's mapped, in libadwaita 1.5 on the
 * second tick, as it takes the focus.
 */
static gboolean page_drawn(Screenshots *s)
{
    AdwDialog *dialog;
    GtkWidget *focus;

    if (s->target != GTK_WIDGET(s->window))
        return TRUE;
    dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(s->window));
    if (dialog == NULL)
        return TRUE;
    focus = gtk_root_get_focus(GTK_ROOT(s->window));
    return focus != NULL &&
           (focus == GTK_WIDGET(dialog) || gtk_widget_is_ancestor(focus, GTK_WIDGET(dialog)));
}

static void show_next(Screenshots *s);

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
    if (!page_drawn(s)) {
        s->shown_in_frame = frame;
        gtk_widget_queue_draw(s->target);
        return;
    }
    g_clear_signal_handler(&s->paint_handler, clock);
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
    if (++s->next < s->n_pages)
        show_next(s);
    else
        finish(s, TRUE);
}

/* Draws the page shown, to be saved once a frame has drawn it. */
static void draw_page(Screenshots *s)
{
    const Page *page = &s->pages[s->next];
    GdkFrameClock *clock;

    s->target = page->menu ? ts_window_popup_menu(s->window) : GTK_WIDGET(s->window);
    if (page->menu && !menu_lists_accounts(s->window, s->target)) {
        fail(s, "the main menu doesn't list the accounts tailscaled showed");
        return;
    }
    /* A popover draws on a surface of its own; GDK's X11 backend gives it the
     * window's frame clock, but the target's is the one to wait on anyway. */
    clock = gtk_widget_get_frame_clock(s->target);
    if (clock == NULL) {
        fail(s, page->menu ? "the main menu didn't open" : "the window isn't shown");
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

/* Whether the dialog on top in the window is the alert with this heading. */
static gboolean dialog_shown(TsWindow *window, const char *heading)
{
    AdwDialog *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window));

    return ADW_IS_ALERT_DIALOG(dialog) &&
           g_strcmp0(adw_alert_dialog_get_heading(ADW_ALERT_DIALOG(dialog)), heading) == 0;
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
    draw_page(s);
}

/* Shows the next page, to be saved once a frame has drawn it. */
static void show_next(Screenshots *s)
{
    const Page *page = &s->pages[s->next];

    if (page->peer_id != NULL)
        ts_window_show_peer(s->window, page->peer_id);
    if (page->search != NULL)
        ts_window_search(s->window, page->search);
    if (page->switch_to != NULL || page->dialog_action != NULL) {
        /* What the page before opened goes, as the user would close it. */
        AdwDialog *open =
            adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(s->window));

        if (GTK_IS_POPOVER(s->target))
            gtk_popover_popdown(GTK_POPOVER(s->target));
        if (open != NULL)
            adw_dialog_force_close(open);
    }
    if (page->switch_to != NULL) {
        /* Switches as picking the account in the menu does; the window drops
         * fetches until the switch's answer, so the next it shows comes after
         * the switch. */
        s->updated_handler = g_signal_connect(s->window, "updated", G_CALLBACK(on_switched), s);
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
    }
    draw_page(s);
}

static void add_page(Screenshots *s, const char *name, const char *peer_id, const char *search)
{
    s->pages[s->n_pages].name = name;
    s->pages[s->n_pages].peer_id = g_strdup(peer_id);
    s->pages[s->n_pages].search = g_strdup(search);
    s->n_pages++;
}

static void add_menu_page(Screenshots *s, const char *name)
{
    s->pages[s->n_pages].name = name;
    s->pages[s->n_pages].menu = TRUE;
    s->n_pages++;
}

static void add_switch_page(Screenshots *s, const char *name, const char *id)
{
    s->pages[s->n_pages].name = name;
    s->pages[s->n_pages].switch_to = g_strdup(id);
    s->n_pages++;
}

static void add_dialog_page(Screenshots *s, const char *name, const char *action,
                            const char *heading)
{
    s->pages[s->n_pages].name = name;
    s->pages[s->n_pages].dialog_action = action;
    s->pages[s->n_pages].dialog_heading = heading;
    s->n_pages++;
}

/* The device listed first in a section of the sidebar, or NULL. */
static const ts_peer *first_in_section(const ts_status *status, const ts_sidebar_entry *rows,
                                       size_t n, ts_section section)
{
    for (size_t i = 0; i < n; i++) {
        if (rows[i].section == section && rows[i].peer != TS_SIDEBAR_SELF)
            return &status->peers[rows[i].peer];
    }
    return NULL;
}

/*
 * The pages tailscaled's state lets the window show: the login page; or this
 * device, the exit node in use or else the first one listed, and the first
 * device listed online or else offline, then the search for that device's
 * name, the main menu open over it, the dialog that says how to add an
 * account, and then, if asked to switch accounts and another is saved, the
 * window switched to it.
 */
static void plan_pages(Screenshots *s, const TsSnapshot *snapshot)
{
    const ts_status *status = &snapshot->status;
    const ts_peer *exit_node = NULL, *peer;
    ts_sidebar_entry *rows;
    size_t n;

    if (status->backend_state == TS_BACKEND_NEEDS_LOGIN) {
        add_page(s, status->auth_url[0] != '\0' ? "needs-login" : "logged-out", NULL, NULL);
        return;
    }
    if (status->backend_state != TS_BACKEND_RUNNING || !status->have_self)
        return;
    rows = g_new(ts_sidebar_entry, status->n_peers + 1);
    n = ts_sidebar_build(status, rows, status->n_peers + 1);
    for (size_t i = 0; i < status->n_peers && exit_node == NULL; i++) {
        if (status->peers[i].exit_node)
            exit_node = &status->peers[i];
    }
    if (exit_node == NULL)
        exit_node = first_in_section(status, rows, n, TS_SECTION_EXIT_NODES);
    peer = first_in_section(status, rows, n, TS_SECTION_ONLINE);
    if (peer == NULL)
        peer = first_in_section(status, rows, n, TS_SECTION_OFFLINE);
    add_page(s, "connected", "", NULL);
    if (exit_node != NULL)
        add_page(s, "exit-nodes", exit_node->id, NULL);
    if (peer != NULL) {
        add_page(s, "peer", peer->id, NULL);
        add_page(s, "search", NULL, peer->name);
    }
    add_menu_page(s, "menu");
    add_dialog_page(s, "add-account", "add-account", TS_ADD_ACCOUNT_HEADING);
    for (size_t i = 0; s->switch_account && snapshot->have_profiles && i < snapshot->n_profiles;
         i++) {
        if (strcmp(snapshot->profiles[i].id, snapshot->profile.id) != 0) {
            add_switch_page(s, "switched", snapshot->profiles[i].id);
            break;
        }
    }
    g_free(rows);
}

static void on_updated(TsWindow *window, gpointer data)
{
    Screenshots *s = data;
    const TsSnapshot *snapshot = ts_window_get_snapshot(window);

    g_clear_signal_handler(&s->updated_handler, window);
    if (snapshot == NULL) {
        fail(s, "tailscaled's state couldn't be read, so there are no pages to save");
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
                         int *status)
{
    Screenshots *s = g_new0(Screenshots, 1);
    int width;

    *status = EXIT_FAILURE;
    s->window = g_object_ref(window);
    s->folder = g_strdup(folder);
    s->switch_account = switch_account;
    s->status = status;
    gtk_window_get_default_size(GTK_WINDOW(window), &width, NULL);
    gtk_window_set_default_size(GTK_WINDOW(window), width, WINDOW_HEIGHT);
    /* A page is saved as soon as a frame draws it, so nothing may still be animating. */
    g_object_set(gtk_widget_get_settings(GTK_WIDGET(window)), "gtk-enable-animations", FALSE, NULL);
    s->updated_handler = g_signal_connect(window, "updated", G_CALLBACK(on_updated), s);
    s->timeout = g_timeout_add_seconds(TIMEOUT_SECONDS, on_timeout, s);
}
