#include "ui/mini-window.h"

#include <glib/gi18n.h>
#include <string.h>

#include "core/status.h"
#include "ui/accounts.h"
#include "ui/exit-node-menu.h"
#include "ui/tray-status.h"

struct _TsMiniWindow {
    AdwWindow parent_instance;

    TsWindow *window; /* the full window, whose models and actions this one shows */
    AdwToastOverlay *toasts;
    GtkWidget *state_row; /* the connection's state, with the switch */
    GtkWidget *device_row;
    GtkWidget *exit_node_row;
    GtkWidget *exit_node_button; /* opens the picker */
    char *exit_node_shape;       /* what the picker lists: see ts_menu_shape */
    guint exit_nodes_idle;       /* brings a picker that closed up to date: see on_exit_nodes_active */
    gboolean disposed;
    GtkWidget *account_row;
    GtkWidget *account_button; /* opens the account switcher */
};

G_DEFINE_FINAL_TYPE(TsMiniWindow, ts_mini_window, ADW_TYPE_WINDOW)

/* What the menu buttons say they do, while they open their menus. */
static const char *const exit_node_tooltip = N_("Choose an Exit Node");
static const char *const account_tooltip = N_("Switch Accounts");
#define EXIT_NODE_TOOLTIP _(exit_node_tooltip)
#define ACCOUNT_TOOLTIP _(account_tooltip)

static void update_menus(TsMiniWindow *self);

/*
 * Shows title over subtitle in a row, and gives them to screen readers as its
 * name and description, which GTK doesn't take from a list's row on its own:
 * the name is name_format, with title for its %s, or else title; the
 * description is subtitle, then why, while the policies lock what the row's menu
 * does, which then doesn't open (see set_menu). Only when they change, as a
 * screen reader may say them again each time.
 */
static void set_row(GtkWidget *row, const char *name_format, const char *title, const char *subtitle,
                    const char *why)
{
    /* Translators: a row's subtitle, then why it's locked, two sentences for screen readers. */
    char *description = why != NULL ? g_strdup_printf(_("%s. %s"), subtitle, why) : g_strdup(subtitle);
    char *name;

    if (g_strcmp0(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(row)), title) == 0 &&
        g_strcmp0(adw_action_row_get_subtitle(ADW_ACTION_ROW(row)), subtitle) == 0 &&
        g_strcmp0(g_object_get_data(G_OBJECT(row), "description"), description) == 0) {
        g_free(description);
        return;
    }
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
    name = name_format != NULL ? g_strdup_printf(name_format, title) : g_strdup(title);
    gtk_accessible_update_property(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_LABEL, name,
                                   GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, description, -1);
    g_object_set_data_full(G_OBJECT(row), "description", description, g_free);
    g_free(name);
}

/* The nearest row above row that shows: the state's, which always does, at least. */
static GtkWidget *row_above(TsMiniWindow *self, GtkWidget *row)
{
    GtkWidget *rows[] = {self->account_row, self->exit_node_row, self->device_row, self->state_row};
    gboolean above = FALSE;

    for (size_t i = 0; i < G_N_ELEMENTS(rows); i++) {
        if (rows[i] == row)
            above = TRUE;
        else if (above && gtk_widget_get_visible(rows[i]))
            return rows[i];
    }
    return self->state_row;
}

/*
 * Shows or hides a row. Hidden with the keyboard's focus in it, it first gives the focus to the
 * nearest row above that shows: GTK would move the focus only at the window's next frame, to the
 * list rather than a row, and a dialog opening before then, as the full window opens one in the
 * mini window when an account switch picked from it ends, keeps the hidden row as the focus it
 * gives back as it closes.
 */
static void show_row(TsMiniWindow *self, GtkWidget *row, gboolean shown)
{
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(self));

    if (!shown && focus != NULL && (focus == row || gtk_widget_is_ancestor(focus, row)))
        gtk_widget_grab_focus(row_above(self, row));
    gtk_widget_set_visible(row, shown);
}

/*
 * The focus given to a row that hid meanwhile, as a dialog that opened before the row hid gives
 * back the focus it kept as it closes, without looking whether it still shows: it goes on to the
 * nearest row above that shows, as show_row gives it.
 */
static void on_focus_widget(GObject *object, GParamSpec *pspec, gpointer data)
{
    TsMiniWindow *self = TS_MINI_WINDOW(object);
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(self));
    GtkWidget *rows[] = {self->device_row, self->exit_node_row, self->account_row};

    (void)pspec;
    (void)data;
    if (self->disposed || focus == NULL)
        return;
    for (size_t i = 0; i < G_N_ELEMENTS(rows); i++) {
        if (!gtk_widget_get_visible(rows[i]) && (focus == rows[i] || gtk_widget_is_ancestor(focus, rows[i]))) {
            gtk_widget_grab_focus(row_above(self, rows[i]));
            return;
        }
    }
}

/*
 * Gives a row's menu button its menu, in a new popover, whose scrolled window takes no focus of its
 * own: GTK 4.14's popover menu moves the keyboard's focus round its items with Up, Down and Tab,
 * but with one item, as the picker has while no exit node is offered, there's none to move it to,
 * and the scrolled window took it, unnamed for screen readers, the next key taking it out of the
 * open menu. Taking none, it leaves the focus on the item.
 */
static void set_menu_model(GtkWidget *button, GMenuModel *model)
{
    GtkPopover *popover;
    GtkWidget *scroller;

    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(button), model);
    popover = gtk_menu_button_get_popover(GTK_MENU_BUTTON(button));
    scroller = popover != NULL ? gtk_popover_get_child(popover) : NULL;
    if (GTK_IS_SCROLLED_WINDOW(scroller))
        gtk_widget_set_focusable(scroller, FALSE);
}

/* What the state row says under the state: the tailnet, or why there's none to show. */
static const char *state_detail(const TsSnapshot *snapshot)
{
    if (snapshot == NULL)
        return "";
    if (!snapshot->ok)
        return snapshot->error;
    if (snapshot->status.backend_state == TS_BACKEND_NEEDS_LOGIN)
        return _("Log in from the full window.");
    return snapshot->status.tailnet;
}

/*
 * Replaces the picker's menu, only when what it lists changed, and not while it's open: replacing it
 * then would close it under the user, and GTK 4.14 trips on the old popover, which a timer of its
 * tooltips still points at. It's brought up to date once it closes (see on_exit_nodes_active).
 */
static void update_exit_nodes(TsMiniWindow *self, const TsSnapshot *snapshot)
{
    ts_pins pins;
    GMenu *menu;
    char *shape;

    if (gtk_menu_button_get_active(GTK_MENU_BUTTON(self->exit_node_button)))
        return;
    pins = ts_window_get_pins(self->window);
    menu = ts_exit_node_menu_new(snapshot, &pins, "win.exit-node");
    shape = ts_menu_shape(G_MENU_MODEL(menu));
    if (g_strcmp0(shape, self->exit_node_shape) != 0) {
        set_menu_model(self->exit_node_button, G_MENU_MODEL(menu));
        g_free(self->exit_node_shape);
        self->exit_node_shape = shape;
    } else {
        g_free(shape);
    }
    g_object_unref(menu);
}

static gboolean on_exit_nodes_idle(gpointer data)
{
    TsMiniWindow *self = data;

    self->exit_nodes_idle = 0;
    update_exit_nodes(self, ts_window_get_snapshot(self->window));
    return G_SOURCE_REMOVE;
}

/*
 * A row's menu closed: with the keyboard's focus in it, it gives the focus back to the row at once,
 * if the row shows. GTK would only at the window's next frame, walking up from the menu's popover;
 * but if by then the popover, or the item that had the focus, had left the window, it would move
 * the focus on instead, to the next control, or to nothing past the last row. The picker's popover
 * is replaced once what it lists changed (see on_exit_nodes_active), and the menu of accounts, which
 * the full window updates in place as the accounts change, loses its items then.
 */
static void give_focus_back(TsMiniWindow *self, GtkWidget *button, GtkWidget *row)
{
    GtkWidget *popover = GTK_WIDGET(gtk_menu_button_get_popover(GTK_MENU_BUTTON(button)));
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(self));

    if (popover != NULL && focus != NULL && gtk_widget_is_ancestor(focus, popover) &&
        gtk_widget_get_visible(row))
        gtk_widget_grab_focus(row);
}

/*
 * The picker opened or closed. Closed, it gives the focus back to its row (see give_focus_back),
 * and shows what changed while it was open, from an idle, as its popover is still on its way out;
 * after a close as the picker's action is disabled, the update that follows shows it at once (see
 * update_exit_nodes).
 */
static void on_exit_nodes_active(GObject *button, GParamSpec *pspec, gpointer data)
{
    TsMiniWindow *self = data;

    (void)pspec;
    if (self->disposed || gtk_menu_button_get_active(GTK_MENU_BUTTON(button)))
        return;
    give_focus_back(self, GTK_WIDGET(button), self->exit_node_row);
    if (self->exit_nodes_idle == 0)
        self->exit_nodes_idle = g_idle_add(on_exit_nodes_idle, self);
}

/* The menu of accounts opened or closed: closed, it gives the focus back to its row (see
 * give_focus_back). */
static void on_accounts_active(GObject *button, GParamSpec *pspec, gpointer data)
{
    TsMiniWindow *self = data;

    (void)pspec;
    if (!self->disposed && !gtk_menu_button_get_active(GTK_MENU_BUTTON(button)))
        give_focus_back(self, GTK_WIDGET(button), self->account_row);
}

/* The current account and the window's menu of accounts, while the window lists them. */
static void update_account(TsMiniWindow *self, const TsSnapshot *snapshot)
{
    GMenuModel *accounts = ts_window_get_accounts_menu(self->window);
    char *title;

    show_row(self, self->account_row, accounts != NULL && snapshot != NULL);
    if (accounts == NULL || snapshot == NULL)
        return;
    if (gtk_menu_button_get_menu_model(GTK_MENU_BUTTON(self->account_button)) != accounts)
        set_menu_model(self->account_button, accounts);
    /* A new profile, before its login finishes, is no account yet. */
    title = snapshot->profile.id[0] != '\0' ? ts_account_title(&snapshot->profile)
                                            /* Translators: no account is in use. */
                                            : g_strdup(C_("account", "None"));
    set_row(self->account_row, NULL, _("Account"), title,
            ts_window_get_item_reason(self->window, TS_POLICY_ACCOUNTS));
    g_free(title);
}

void ts_mini_window_update(TsMiniWindow *self, const TsSnapshot *snapshot)
{
    const char *address = ts_tray_device_address(snapshot);
    gboolean pick = ts_exit_node_can_pick(snapshot);

    set_row(self->state_row, NULL, ts_tray_state_text(snapshot), state_detail(snapshot), NULL);
    show_row(self, self->device_row, address != NULL);
    if (address != NULL)
        /* Translators: what screen readers call the row; %s is this device's name. */
        set_row(self->device_row, _("This device, %s"), snapshot->status.self.name, address, NULL);
    /* Shown while the policies hide the picker too, as this device's page names the exit node. */
    show_row(self, self->exit_node_row, pick);
    if (pick) {
        char *label = ts_exit_node_label(&snapshot->status, &snapshot->prefs);

        set_row(self->exit_node_row, NULL, _("Exit Node"), label,
                ts_window_get_item_reason(self->window, TS_POLICY_EXIT_NODES));
        g_free(label);
    }
    update_exit_nodes(self, snapshot);
    update_account(self, snapshot);
    update_menus(self);
}

void ts_mini_window_add_toast(TsMiniWindow *self, AdwToast *toast)
{
    adw_toast_overlay_add_toast(self->toasts, toast);
}

/* Opens a row's menu, if the row shows. */
static GtkWidget *popup(GtkWidget *row, GtkWidget *button)
{
    if (!gtk_widget_get_visible(row))
        return NULL;
    gtk_menu_button_popup(GTK_MENU_BUTTON(button));
    return GTK_WIDGET(gtk_menu_button_get_popover(GTK_MENU_BUTTON(button)));
}

GtkWidget *ts_mini_window_popup_exit_nodes(TsMiniWindow *self)
{
    return popup(self->exit_node_row, self->exit_node_button);
}

GtkWidget *ts_mini_window_popup_accounts(TsMiniWindow *self)
{
    return popup(self->account_row, self->account_button);
}

/* What a row's menu button does. */
typedef enum {
    MENU_OPENS,    /* opens its menu */
    MENU_DISABLED, /* nothing, for now: an account switch or a logout is under way */
    MENU_LOCKED,   /* nothing: the policies lock what its menu does */
    MENU_HIDDEN,   /* nothing: the policies hide what its menu does */
} MenuState;

/*
 * A menu opens while the action its items run is enabled. It doesn't while an account switch or a
 * logout is under way, nor while the policies lock what it does, as the full window's switches and
 * buttons don't, as nothing in it could take the keyboard's focus then. Its row, which libadwaita
 * makes as activatable as the button, tells screen readers so, and stays the keyboard's stop, as
 * GTK would take the focus from a row made insensitive, as when a switch picked from its own menu
 * starts. Locked, the row and its button say why in their tooltips, as the full window's Use
 * buttons do, and the row's description says it too (see set_row). The policies hide it as the
 * full window hides what they hide.
 */
static MenuState menu_state(TsMiniWindow *self, const char *action, ts_policy_item item)
{
    ts_item_state state = ts_window_get_item_state(self->window, item);

    if (state == TS_ITEM_HIDDEN)
        return MENU_HIDDEN;
    if (state != TS_ITEM_SHOWN)
        return MENU_LOCKED;
    return g_action_group_get_action_enabled(G_ACTION_GROUP(self->window), action) ? MENU_OPENS
                                                                                   : MENU_DISABLED;
}

/* Sets a widget's tooltip, only when it changes. */
static void set_tooltip(GtkWidget *widget, const char *text)
{
    if (g_strcmp0(gtk_widget_get_tooltip_text(widget), text) != 0)
        gtk_widget_set_tooltip_text(widget, text);
}

/* tooltip: what the button does while it opens its menu; why: why the policies lock it, or NULL. */
static void set_menu(GtkWidget *row, GtkWidget *button, MenuState state, const char *tooltip,
                     const char *why)
{
    gboolean locked = state == MENU_LOCKED;

    gtk_widget_set_visible(button, state != MENU_HIDDEN);
    gtk_widget_set_sensitive(button, state == MENU_OPENS);
    set_tooltip(button, locked ? why : tooltip);
    set_tooltip(row, locked ? why : NULL);
    gtk_accessible_update_property(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_HAS_POPUP,
                                   state == MENU_OPENS || state == MENU_DISABLED, -1);
    gtk_accessible_update_state(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_STATE_DISABLED,
                                state == MENU_DISABLED || locked, -1);
}

static void update_menus(TsMiniWindow *self)
{
    set_menu(self->exit_node_row, self->exit_node_button,
             menu_state(self, "exit-node", TS_POLICY_EXIT_NODES), EXIT_NODE_TOOLTIP,
             ts_window_get_item_reason(self->window, TS_POLICY_EXIT_NODES));
    set_menu(self->account_row, self->account_button, menu_state(self, "account", TS_POLICY_ACCOUNTS),
             ACCOUNT_TOOLTIP, ts_window_get_item_reason(self->window, TS_POLICY_ACCOUNTS));
}

static void on_action_enabled_changed(GActionGroup *group, const char *name, gboolean enabled,
                                      gpointer data)
{
    (void)group;
    (void)name;
    (void)enabled;
    update_menus(data);
}

/* A row with a title and a subtitle, text from tailscaled, not markup: see set_row. */
static GtkWidget *row_new(AdwPreferencesGroup *group)
{
    GtkWidget *row = adw_action_row_new();

    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_group_add(group, row);
    return row;
}

/* A flat button for a row's end, which says what it does to screen readers in label, and to others
 * in tooltip. */
static GtkWidget *row_button(GtkWidget *button, const char *tooltip, const char *label)
{
    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(button, "flat");
    gtk_widget_set_tooltip_text(button, tooltip);
    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    return button;
}

/*
 * A menu button for a row's end, which the row opens: the keyboard stops at the row, which a screen
 * reader reads by its title and subtitle, as opening a menu, Enter opens it, its items take the
 * focus, and the focus comes back to the row once it closes. The keyboard doesn't stop at the
 * button's inner button, its first child, which GTK 4.14 gives no name for screen readers; the
 * button itself stays focusable, as its menu, a child of its, could take no focus else.
 */
static GtkWidget *menu_row_button(GtkWidget *row, const char *tooltip)
{
    GtkWidget *button = gtk_menu_button_new();
    GtkWidget *inner = gtk_widget_get_first_child(button);

    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(button), "pan-down-symbolic");
    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(button, "flat");
    gtk_widget_set_tooltip_text(button, tooltip);
    if (GTK_IS_TOGGLE_BUTTON(inner))
        gtk_widget_set_focusable(inner, FALSE);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), button);
    adw_action_row_set_activatable_widget(ADW_ACTION_ROW(row), button);
    return button;
}

static void build(TsMiniWindow *self)
{
    GtkWidget *view = adw_toolbar_view_new();
    GtkWidget *header = adw_header_bar_new();
    GtkWidget *clamp = adw_clamp_new();
    GtkWidget *group = adw_preferences_group_new();
    GtkWidget *full = gtk_button_new_from_icon_name("view-fullscreen-symbolic");
    GtkWidget *sw = gtk_switch_new();
    GtkWidget *copy = gtk_button_new_from_icon_name("edit-copy-symbolic");
    /* For the eye: the row's name says it to screen readers. */
    GtkWidget *icon = g_object_new(GTK_TYPE_IMAGE, "icon-name", "computer-symbolic", "accessible-role",
                                   GTK_ACCESSIBLE_ROLE_PRESENTATION, NULL);

    gtk_actionable_set_action_name(GTK_ACTIONABLE(full), "win.present");
    gtk_widget_set_tooltip_text(full, _("Open the Full Window"));
    gtk_accessible_update_property(GTK_ACCESSIBLE(full), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   _("Open the full window"), -1);
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), full);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);

    /* Connecting: the switch runs the full window's action, whose state it shows; a screen reader
     * names it after the state, as the row's title says it. */
    self->state_row = row_new(ADW_PREFERENCES_GROUP(group));
    gtk_widget_set_valign(sw, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(sw, _("Connect to the tailnet"));
    gtk_actionable_set_action_name(GTK_ACTIONABLE(sw), "win.connected");
    adw_action_row_add_suffix(ADW_ACTION_ROW(self->state_row), sw);
    adw_action_row_set_activatable_widget(ADW_ACTION_ROW(self->state_row), sw);

    /* This device: its name, its address and a button that copies it, through the full window's
     * action, which This Device in the tray's menu runs too. */
    self->device_row = row_new(ADW_PREFERENCES_GROUP(group));
    adw_action_row_add_prefix(ADW_ACTION_ROW(self->device_row), icon);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(copy), "win.copy-address");
    adw_action_row_add_suffix(ADW_ACTION_ROW(self->device_row),
                              row_button(copy, _("Copy"), _("Copy this device's address")));

    self->exit_node_row = row_new(ADW_PREFERENCES_GROUP(group));
    self->exit_node_button = menu_row_button(self->exit_node_row, EXIT_NODE_TOOLTIP);

    self->account_row = row_new(ADW_PREFERENCES_GROUP(group));
    self->account_button = menu_row_button(self->account_row, ACCOUNT_TOOLTIP);

    /* As a preferences page lays them out, but not in a scrolled window, so that the rows set the
     * window's height: it grows to show them all as they come, after it first shows. */
    gtk_widget_set_margin_top(group, 24);
    gtk_widget_set_margin_bottom(group, 24);
    gtk_widget_set_margin_start(group, 12);
    gtk_widget_set_margin_end(group, 12);
    adw_clamp_set_child(ADW_CLAMP(clamp), group);
    self->toasts = ADW_TOAST_OVERLAY(adw_toast_overlay_new());
    adw_toast_overlay_set_child(self->toasts, clamp);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), GTK_WIDGET(self->toasts));
    adw_window_set_content(ADW_WINDOW(self), view);
}

/* Before its children go, which may still say the picker closed. */
static void ts_mini_window_dispose(GObject *object)
{
    TsMiniWindow *self = TS_MINI_WINDOW(object);

    self->disposed = TRUE;
    g_clear_handle_id(&self->exit_nodes_idle, g_source_remove);
    G_OBJECT_CLASS(ts_mini_window_parent_class)->dispose(object);
}

static void ts_mini_window_finalize(GObject *object)
{
    g_free(TS_MINI_WINDOW(object)->exit_node_shape);
    G_OBJECT_CLASS(ts_mini_window_parent_class)->finalize(object);
}

/*
 * Shown again, the window keeps the keyboard's focus where it was, on a control it shows. A menu,
 * closing as the window hid, gave it back to its row, but GTK gives the focus of a widget that hid
 * while it had it back at the window's next frame, which comes only now, and would move it on if
 * the menu's popover left the window while the window was hidden (see give_focus_back). The focus,
 * taken again where it's shown, drops that move.
 */
static void ts_mini_window_map(GtkWidget *widget)
{
    GtkWidget *focus;

    GTK_WIDGET_CLASS(ts_mini_window_parent_class)->map(widget);
    focus = gtk_root_get_focus(GTK_ROOT(widget));
    if (focus != NULL && gtk_widget_is_visible(focus))
        gtk_widget_grab_focus(focus);
}

static void ts_mini_window_class_init(TsMiniWindowClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = ts_mini_window_dispose;
    G_OBJECT_CLASS(klass)->finalize = ts_mini_window_finalize;
    GTK_WIDGET_CLASS(klass)->map = ts_mini_window_map;
}

static void ts_mini_window_init(TsMiniWindow *self)
{
    gtk_window_set_title(GTK_WINDOW(self), "Tailspin");
    /* Narrow, and as tall as what it shows first; it grows to show the rows that come, and keeps its
     * height as rows go, rather than jump as tailscaled's state comes and goes. */
    gtk_window_set_default_size(GTK_WINDOW(self), 360, -1);
    build(self);
    g_signal_connect(self, "notify::focus-widget", G_CALLBACK(on_focus_widget), NULL);
}

TsMiniWindow *ts_mini_window_new(TsWindow *window)
{
    TsMiniWindow *self = g_object_new(TS_TYPE_MINI_WINDOW, "application",
                                      gtk_window_get_application(GTK_WINDOW(window)), NULL);

    self->window = window;
    /* Before the actions go in, so that a menu whose action is disabled closes while its items can
     * still take the focus, and GTK gives the focus back to its row: the actions' own handler,
     * connected as they go in, greys the items, and GTK drops the focus of one greyed. */
    g_signal_connect_object(window, "action-enabled-changed", G_CALLBACK(on_action_enabled_changed),
                            self, 0);
    gtk_widget_insert_action_group(GTK_WIDGET(self), "win", G_ACTION_GROUP(window));
    g_signal_connect(self->exit_node_button, "notify::active", G_CALLBACK(on_exit_nodes_active), self);
    g_signal_connect(self->account_button, "notify::active", G_CALLBACK(on_accounts_active), self);
    ts_mini_window_update(self, ts_window_get_snapshot(window));
    return self;
}
