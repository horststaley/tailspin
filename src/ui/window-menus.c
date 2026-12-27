#include "ui/window-menus.h"

#include <glib/gi18n.h>
#include <string.h>

#include "ui/accounts.h"
#include "ui/tray-status.h"
#include "ui/window.h"

/* The main menu's sections, in order: the view, the accounts while tailscaled
 * shows them, then this device's tailnet and the application. */
#define ACCOUNTS_SECTION 1

struct _TsWindowMenus {
    GMenu *menu;          /* the main menu, which both menu buttons show */
    GMenu *menu_view;     /* its first section: Use Exit Node, Show Offline Devices */
    GMenu *menu_tailnet;  /* its tailnet's: the admin console, Log Out */
    GMenu *accounts;      /* its accounts section, in it while tailscaled shows the accounts */
    char *accounts_shown; /* what that section lists, or NULL while it's out of the menu */
    GMenu *tray_menu;     /* the tray icon's menu */
    GMenu *tray_state;    /* its section: Connected, Use Exit Node, and This Device last */
    GMenu *tray_accounts; /* its section with the accounts as a submenu, while the main menu has them */
    char *device_label;   /* the This Device item's label */
    char *menus_shown;    /* what the menus' sections the policies change show, or NULL before */
    TsTray *tray;         /* the icon in the desktop's tray, or NULL without one */
    char *tray_bus;       /* the session bus's address, or NULL without one or once the window has left */
    char *tray_id;        /* the icon's ID */
};

/* Builds the main menu, without its accounts section (see ts_window_menus_update_accounts), and
 * its view and tailnet sections empty (see ts_window_menus_update_items). */
static void build_menu(TsWindowMenus *menus)
{
    GMenu *app = g_menu_new();

    menus->menu = g_menu_new();
    menus->menu_view = g_menu_new();
    menus->menu_tailnet = g_menu_new();
    menus->accounts = g_menu_new();
    g_menu_append(app, _("_Preferences"), "win.preferences");
    g_menu_append(app, _("_Refresh"), "win.refresh");
    /* B, as Open the Admin Console has A. */
    g_menu_append(app, _("A_bout Tailspin"), "win.about");
    g_menu_append(app, _("_Quit"), "app.quit");
    g_menu_append_section(menus->menu, NULL, G_MENU_MODEL(menus->menu_view));
    g_menu_append_section(menus->menu, NULL, G_MENU_MODEL(menus->menu_tailnet));
    g_menu_append_section(menus->menu, NULL, G_MENU_MODEL(app));
    g_object_unref(app);
}

/*
 * Builds the tray icon's menu: Open Tailspin and Mini Window; Connected, Use
 * Exit Node and This Device (see ts_window_menus_update_items and
 * ts_window_menus_update_device); the accounts, as in the main menu; Quit.
 */
static void build_tray_menu(TsWindowMenus *menus)
{
    GMenu *open = g_menu_new();
    GMenu *app = g_menu_new();

    menus->tray_menu = g_menu_new();
    menus->tray_state = g_menu_new();
    menus->tray_accounts = g_menu_new();
    g_menu_append(open, _("_Open Tailspin"), "win.present");
    g_menu_append(open, _("_Mini Window"), "win.mini-window");
    g_menu_append(app, _("_Quit"), "app.quit");
    g_menu_append_section(menus->tray_menu, NULL, G_MENU_MODEL(open));
    g_menu_append_section(menus->tray_menu, NULL, G_MENU_MODEL(menus->tray_state));
    g_menu_append_section(menus->tray_menu, NULL, G_MENU_MODEL(menus->tray_accounts));
    g_menu_append_section(menus->tray_menu, NULL, G_MENU_MODEL(app));
    g_object_unref(app);
    g_object_unref(open);
}

TsWindowMenus *ts_window_menus_new(void)
{
    TsWindowMenus *menus = g_new0(TsWindowMenus, 1);

    build_menu(menus);
    build_tray_menu(menus);
    return menus;
}

void ts_window_menus_free(TsWindowMenus *menus)
{
    g_clear_pointer(&menus->tray, ts_tray_free);
    g_free(menus->tray_bus);
    g_free(menus->tray_id);
    g_free(menus->accounts_shown);
    g_free(menus->menus_shown);
    g_clear_object(&menus->accounts);
    g_clear_object(&menus->menu_view);
    g_clear_object(&menus->menu_tailnet);
    g_clear_object(&menus->menu);
    g_free(menus->device_label);
    g_clear_object(&menus->tray_accounts);
    g_clear_object(&menus->tray_state);
    g_clear_object(&menus->tray_menu);
    g_free(menus);
}

GMenuModel *ts_window_menus_get_main(TsWindowMenus *menus)
{
    return G_MENU_MODEL(menus->menu);
}

GMenuModel *ts_window_menus_get_tray(TsWindowMenus *menus)
{
    return G_MENU_MODEL(menus->tray_menu);
}

GMenuModel *ts_window_menus_get_accounts(TsWindowMenus *menus)
{
    return menus->accounts_shown != NULL ? G_MENU_MODEL(menus->accounts) : NULL;
}

void ts_window_menus_update_accounts(TsWindowMenus *menus, const TsSnapshot *snapshot,
                                     const TsWindowPolicy *policy, GSimpleAction *account)
{
    gboolean add = snapshot != NULL && snapshot->have_profiles &&
                   ts_accounts_offer_add(&snapshot->profile);
    const char *locked = ts_window_policy_reason(policy, TS_POLICY_ACCOUNTS);
    GString *shown;

    if (snapshot == NULL || !snapshot->have_profiles || (snapshot->n_profiles == 0 && !add) ||
        ts_window_policy_state(policy, TS_POLICY_ACCOUNTS) == TS_ITEM_HIDDEN) {
        if (menus->accounts_shown != NULL) {
            g_menu_remove(menus->menu, ACCOUNTS_SECTION);
            g_menu_remove_all(menus->tray_accounts);
            g_clear_pointer(&menus->accounts_shown, g_free);
        }
        return;
    }
    g_simple_action_set_state(account, g_variant_new_string(snapshot->profile.id));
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
    if (menus->accounts_shown != NULL && strcmp(shown->str, menus->accounts_shown) == 0) {
        g_string_free(shown, TRUE);
        return;
    }
    g_menu_remove_all(menus->accounts);
    for (size_t i = 0; i < snapshot->n_profiles; i++) {
        char *label = ts_account_label(&snapshot->profiles[i]);
        GMenuItem *item = g_menu_item_new(label, NULL);

        g_menu_item_set_action_and_target_value(item, "win.account",
                                                g_variant_new_string(snapshot->profiles[i].id));
        g_menu_append_item(menus->accounts, item);
        g_object_unref(item);
        g_free(label);
    }
    if (add)
        g_menu_append(menus->accounts, TS_ADD_ACCOUNT_LABEL, "win.add-account");
    if (locked != NULL) /* a line that says why, which can't be picked */
        g_menu_append(menus->accounts, locked, "win." TS_WINDOW_WHY_LOCKED);
    if (menus->accounts_shown == NULL) {
        g_menu_insert_section(menus->menu, ACCOUNTS_SECTION, _("Accounts"),
                              G_MENU_MODEL(menus->accounts));
        g_menu_append_submenu(menus->tray_accounts, _("_Accounts"),
                              G_MENU_MODEL(menus->accounts));
    }
    g_free(menus->accounts_shown);
    menus->accounts_shown = g_string_free(shown, FALSE);
}

/* Adds an item, unless the policies hide it, and, while they lock it, a line after it that says
 * why, whose action is never enabled, so that the menus show it greyed, and it can't be picked. */
static void append_item(const TsWindowPolicy *policy, GMenu *menu, const char *label,
                        const char *action, ts_policy_item item)
{
    const char *why = ts_window_policy_reason(policy, item);

    if (ts_window_policy_state(policy, item) == TS_ITEM_HIDDEN)
        return;
    g_menu_append(menu, label, action);
    if (why != NULL)
        g_menu_append(menu, why, "win." TS_WINDOW_WHY_LOCKED);
}

void ts_window_menus_update_items(TsWindowMenus *menus, const TsWindowPolicy *policy)
{
    static const ts_policy_item items[] = {TS_POLICY_EXIT_NODES, TS_POLICY_ADMIN_CONSOLE,
                                           TS_POLICY_LOG_OUT};
    GString *shown = g_string_new(NULL);

    for (size_t i = 0; i < G_N_ELEMENTS(items); i++) {
        const char *why = ts_window_policy_reason(policy, items[i]);

        /* Each reason after its length, so no two read the same. */
        g_string_append_printf(shown, "%d%zu:%s", (int)ts_window_policy_state(policy, items[i]),
                               why != NULL ? strlen(why) : 0, why != NULL ? why : "");
    }
    if (menus->menus_shown != NULL && strcmp(shown->str, menus->menus_shown) == 0) {
        g_string_free(shown, TRUE);
        return;
    }
    g_free(menus->menus_shown);
    menus->menus_shown = g_string_free(shown, FALSE);
    g_menu_remove_all(menus->menu_view);
    append_item(policy, menus->menu_view, _("Use _Exit Node"), "win.use-exit-node",
                TS_POLICY_EXIT_NODES);
    g_menu_append(menus->menu_view, _("Show _Offline Devices"), "win.show-offline");
    g_menu_append(menus->menu_view, _("_Mini Window"), "win.mini-window");
    g_menu_remove_all(menus->menu_tailnet);
    append_item(policy, menus->menu_tailnet, _("Open the _Admin Console"), "win.admin-console",
                TS_POLICY_ADMIN_CONSOLE);
    append_item(policy, menus->menu_tailnet, _("_Log Out…"), "win.logout", TS_POLICY_LOG_OUT);
    g_menu_remove_all(menus->tray_state);
    g_menu_append(menus->tray_state, _("_Connected"), "win.connected");
    append_item(policy, menus->tray_state, _("Use _Exit Node"), "win.use-exit-node",
                TS_POLICY_EXIT_NODES);
    if (menus->device_label != NULL)
        g_menu_append(menus->tray_state, menus->device_label, "win.show-this-device");
}

void ts_window_menus_update_device(TsWindowMenus *menus, const TsSnapshot *snapshot)
{
    char *label = ts_tray_device_label(snapshot);

    if (g_strcmp0(label, menus->device_label) != 0) {
        if (menus->device_label != NULL) /* This Device, the section's last */
            g_menu_remove(menus->tray_state,
                          g_menu_model_get_n_items(G_MENU_MODEL(menus->tray_state)) - 1);
        g_menu_append(menus->tray_state, label, "win.show-this-device");
        g_free(menus->device_label);
        menus->device_label = label;
    } else {
        g_free(label);
    }
}

void ts_window_menus_add_tray(TsWindowMenus *menus, const char *bus, const char *id)
{
    g_return_if_fail(menus->tray_bus == NULL);
    menus->tray_bus = g_strdup(bus);
    g_free(menus->tray_id); /* left by a stopped tray, or by a call without a bus */
    menus->tray_id = g_strdup(id);
}

gboolean ts_window_menus_make_tray(TsWindowMenus *menus, GActionGroup *app, GActionGroup *win,
                                   gboolean named, const TsTrayCallbacks *callbacks,
                                   gpointer data, GError **error)
{
    if (menus->tray != NULL || menus->tray_bus == NULL || app == NULL)
        return FALSE;
    menus->tray = ts_tray_new_for_address(menus->tray_bus, menus->tray_id, "Tailspin",
                                          G_MENU_MODEL(menus->tray_menu), app, win, named,
                                          callbacks, data, error);
    return menus->tray != NULL;
}

TsTray *ts_window_menus_get_tray_icon(TsWindowMenus *menus)
{
    return menus->tray;
}

void ts_window_menus_drop_tray(TsWindowMenus *menus)
{
    g_clear_pointer(&menus->tray, ts_tray_free);
}

void ts_window_menus_stop_tray(TsWindowMenus *menus)
{
    g_clear_pointer(&menus->tray, ts_tray_free);
    g_clear_pointer(&menus->tray_bus, g_free); /* not made again */
}
