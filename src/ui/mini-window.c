#include "ui/mini-window.h"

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
    GtkWidget *account_row;
    GtkWidget *account_button; /* opens the account switcher */
};

G_DEFINE_FINAL_TYPE(TsMiniWindow, ts_mini_window, ADW_TYPE_WINDOW)

/*
 * Shows title over subtitle in a row, and gives them to screen readers as its
 * name and description, which GTK doesn't take from a list's row on its own:
 * the name is name_format, with title for its %s, or else title. Only when they
 * change, as a screen reader may say them again each time.
 */
static void set_row(GtkWidget *row, const char *name_format, const char *title, const char *subtitle)
{
    char *name;

    if (g_strcmp0(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(row)), title) == 0 &&
        g_strcmp0(adw_action_row_get_subtitle(ADW_ACTION_ROW(row)), subtitle) == 0)
        return;
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
    name = name_format != NULL ? g_strdup_printf(name_format, title) : g_strdup(title);
    gtk_accessible_update_property(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_LABEL, name,
                                   GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, subtitle, -1);
    g_free(name);
}

/* What the state row says under the state: the tailnet, or why there's none to show. */
static const char *state_detail(const TsSnapshot *snapshot)
{
    if (snapshot == NULL)
        return "";
    if (!snapshot->ok)
        return snapshot->error;
    if (snapshot->status.backend_state == TS_BACKEND_NEEDS_LOGIN)
        return "Log in from the full window.";
    return snapshot->status.tailnet;
}

/* Replaces the picker's menu, only when what it lists changed, as replacing it closes it while it's
 * open. */
static void update_exit_nodes(TsMiniWindow *self, const TsSnapshot *snapshot)
{
    ts_pins pins = ts_window_get_pins(self->window);
    GMenu *menu = ts_exit_node_menu_new(snapshot, &pins, "win.exit-node");
    char *shape = ts_menu_shape(G_MENU_MODEL(menu));

    if (g_strcmp0(shape, self->exit_node_shape) != 0) {
        gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(self->exit_node_button), G_MENU_MODEL(menu));
        g_free(self->exit_node_shape);
        self->exit_node_shape = shape;
    } else {
        g_free(shape);
    }
    g_object_unref(menu);
}

/* The current account and the window's menu of accounts, while the window lists them. */
static void update_account(TsMiniWindow *self, const TsSnapshot *snapshot)
{
    GMenuModel *accounts = ts_window_get_accounts_menu(self->window);
    char *title;

    gtk_widget_set_visible(self->account_row, accounts != NULL && snapshot != NULL);
    if (accounts == NULL || snapshot == NULL)
        return;
    if (gtk_menu_button_get_menu_model(GTK_MENU_BUTTON(self->account_button)) != accounts)
        gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(self->account_button), accounts);
    /* A new profile, before its login finishes, is no account yet. */
    title = snapshot->profile.id[0] != '\0' ? ts_account_title(&snapshot->profile) : g_strdup("None");
    set_row(self->account_row, NULL, "Account", title);
    g_free(title);
}

void ts_mini_window_update(TsMiniWindow *self, const TsSnapshot *snapshot)
{
    const char *address = ts_tray_device_address(snapshot);
    gboolean pick = ts_exit_node_can_pick(snapshot);

    set_row(self->state_row, NULL, ts_tray_state_text(snapshot), state_detail(snapshot));
    gtk_widget_set_visible(self->device_row, address != NULL);
    if (address != NULL)
        set_row(self->device_row, "This device, %s", snapshot->status.self.name, address);
    gtk_widget_set_visible(self->exit_node_row, pick);
    if (pick)
        set_row(self->exit_node_row, NULL, "Exit Node",
                ts_exit_node_label(&snapshot->status, &snapshot->prefs));
    update_exit_nodes(self, snapshot);
    update_account(self, snapshot);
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

/*
 * A menu button can open its menu only while the action its items run is enabled, which it isn't
 * while an account switch or a logout is under way. Its row, which libadwaita makes as activatable
 * as the button, tells screen readers so; it stays the keyboard's stop, as GTK would take the focus
 * from a row made insensitive, as when a switch picked from its own menu starts.
 */
static void set_menu_enabled(GtkWidget *row, GtkWidget *button, gboolean enabled)
{
    gtk_widget_set_sensitive(button, enabled);
    gtk_accessible_update_state(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_STATE_DISABLED, !enabled, -1);
}

static void on_action_enabled_changed(GActionGroup *group, const char *name, gboolean enabled,
                                      gpointer data)
{
    TsMiniWindow *self = data;

    (void)group;
    if (strcmp(name, "exit-node") == 0)
        set_menu_enabled(self->exit_node_row, self->exit_node_button, enabled);
    else if (strcmp(name, "account") == 0)
        set_menu_enabled(self->account_row, self->account_button, enabled);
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
    gtk_accessible_update_property(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_HAS_POPUP, TRUE, -1);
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
    gtk_widget_set_tooltip_text(full, "Open the Full Window");
    gtk_accessible_update_property(GTK_ACCESSIBLE(full), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   "Open the full window", -1);
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), full);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);

    /* Connecting: the switch runs the full window's action, whose state it shows; a screen reader
     * names it after the state, as the row's title says it. */
    self->state_row = row_new(ADW_PREFERENCES_GROUP(group));
    gtk_widget_set_valign(sw, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(sw, "Connect to the tailnet");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(sw), "win.connected");
    adw_action_row_add_suffix(ADW_ACTION_ROW(self->state_row), sw);
    adw_action_row_set_activatable_widget(ADW_ACTION_ROW(self->state_row), sw);

    /* This device: its name, its address and a button that copies it, through the full window's
     * action, which This Device in the tray's menu runs too. */
    self->device_row = row_new(ADW_PREFERENCES_GROUP(group));
    adw_action_row_add_prefix(ADW_ACTION_ROW(self->device_row), icon);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(copy), "win.copy-address");
    adw_action_row_add_suffix(ADW_ACTION_ROW(self->device_row),
                              row_button(copy, "Copy", "Copy this device's address"));

    self->exit_node_row = row_new(ADW_PREFERENCES_GROUP(group));
    self->exit_node_button = menu_row_button(self->exit_node_row, "Choose an Exit Node");

    self->account_row = row_new(ADW_PREFERENCES_GROUP(group));
    self->account_button = menu_row_button(self->account_row, "Switch Accounts");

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

static void ts_mini_window_finalize(GObject *object)
{
    g_free(TS_MINI_WINDOW(object)->exit_node_shape);
    G_OBJECT_CLASS(ts_mini_window_parent_class)->finalize(object);
}

static void ts_mini_window_class_init(TsMiniWindowClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = ts_mini_window_finalize;
}

static void ts_mini_window_init(TsMiniWindow *self)
{
    gtk_window_set_title(GTK_WINDOW(self), "Tailspin");
    /* Narrow, and as tall as what it shows first; it grows to show the rows that come, and keeps its
     * height as rows go, rather than jump as tailscaled's state comes and goes. */
    gtk_window_set_default_size(GTK_WINDOW(self), 360, -1);
    build(self);
}

TsMiniWindow *ts_mini_window_new(TsWindow *window)
{
    TsMiniWindow *self = g_object_new(TS_TYPE_MINI_WINDOW, "application",
                                      gtk_window_get_application(GTK_WINDOW(window)), NULL);

    self->window = window;
    gtk_widget_insert_action_group(GTK_WIDGET(self), "win", G_ACTION_GROUP(window));
    g_signal_connect_object(window, "action-enabled-changed", G_CALLBACK(on_action_enabled_changed),
                            self, 0);
    set_menu_enabled(self->exit_node_row, self->exit_node_button,
                     g_action_group_get_action_enabled(G_ACTION_GROUP(window), "exit-node"));
    set_menu_enabled(self->account_row, self->account_button,
                     g_action_group_get_action_enabled(G_ACTION_GROUP(window), "account"));
    ts_mini_window_update(self, ts_window_get_snapshot(window));
    return self;
}
