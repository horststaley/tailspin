/*
 * The window's menus, the main one and the tray icon's, and the icon itself: only these functions
 * change them.
 */
#ifndef TAILSPIN_WINDOW_MENUS_H
#define TAILSPIN_WINDOW_MENUS_H

#include <gio/gio.h>

#include "ui/client.h"
#include "ui/tray.h"
#include "ui/window-policy.h"

typedef struct _TsWindowMenus TsWindowMenus;

/*
 * Builds the main menu, without its accounts section and its view and tailnet sections empty, and
 * the tray icon's: Open Tailspin and Mini Window; Connected, Use Exit Node and This Device; the
 * accounts, as in the main menu; Quit. No icon yet.
 */
TsWindowMenus *ts_window_menus_new(void);
void ts_window_menus_free(TsWindowMenus *menus);

GMenuModel *ts_window_menus_get_main(TsWindowMenus *menus);
GMenuModel *ts_window_menus_get_tray(TsWindowMenus *menus);

/* The accounts section, while the main menu shows it, else NULL. */
GMenuModel *ts_window_menus_get_accounts(TsWindowMenus *menus);

/*
 * Lists the accounts in the main menu, the current one checked as account's state, while snapshot,
 * the last read that worked, or NULL, shows them, which tailscaled does only to root and its
 * operator, and the policy doesn't hide them, and offers to add one while a saved one is current:
 * on a new one, the login page adds it. The section is rebuilt only when what it lists changes,
 * as an open menu redraws its items then.
 */
void ts_window_menus_update_accounts(TsWindowMenus *menus, const TsSnapshot *snapshot,
                                     const TsWindowPolicy *policy, GSimpleAction *account);

/*
 * Fills the menus' sections whose items the policies may hide or lock: the main menu's view and
 * tailnet, and the tray's state, whose This Device keeps its label. They're made again only when
 * what they show changes, as an open menu redraws its items then.
 */
void ts_window_menus_update_items(TsWindowMenus *menus, const TsWindowPolicy *policy);

/* Labels the tray's This Device as snapshot, or NULL before the first read, has this device. */
void ts_window_menus_update_device(TsWindowMenus *menus, const TsSnapshot *snapshot);

/* Keeps the session bus's address and the icon's ID: once a window. */
void ts_window_menus_add_tray(TsWindowMenus *menus, const char *bus, const char *id);

/*
 * Puts the icon in the tray, on a connection of its own to the session bus, with the tray's menu
 * and app's and win's actions, unless it's there, or there's no session bus, or app is NULL, as
 * once the window has left the application: TRUE if it did. FALSE with *error set if it couldn't.
 */
gboolean ts_window_menus_make_tray(TsWindowMenus *menus, GActionGroup *app, GActionGroup *win,
                                   gboolean named, const TsTrayCallbacks *callbacks,
                                   gpointer data, GError **error);

/* The icon, or NULL without one. */
TsTray *ts_window_menus_get_tray_icon(TsWindowMenus *menus);

/* Takes the icon out of the tray, as the settings ask. */
void ts_window_menus_drop_tray(TsWindowMenus *menus);

/* Takes the icon out of the tray, for good, as the window leaves the application. */
void ts_window_menus_stop_tray(TsWindowMenus *menus);

#endif
