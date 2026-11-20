/*
 * A GMenuModel shown over D-Bus as com.canonical.dbusmenu, the protocol the
 * desktop's tray reads a status icon's menu with. GLib alone, so the tests can
 * drive it.
 */
#ifndef TAILSPIN_DBUSMENU_H
#define TAILSPIN_DBUSMENU_H

#include <gio/gio.h>

typedef struct _TsDbusMenu TsDbusMenu;

/*
 * Shows menu's items, whose actions are app's ("app." names) and win's ("win."
 * names), as GTK's menus show them: an item whose action has a boolean state
 * and which has no target is a checkbox, one whose action's state has the
 * target's type a radio item, picked while the state is its target; one whose
 * action is missing, disabled, or takes another parameter can't be picked.
 * Sections are set apart by separators; submenus nest. It follows changes to
 * the menu and to the actions.
 */
TsDbusMenu *ts_dbus_menu_new(GMenuModel *menu, GActionGroup *app, GActionGroup *win);
void ts_dbus_menu_free(TsDbusMenu *menu);

/* Exports it at path on connection, where it then also announces its changes. A menu exports
 * once: exported already, it fails with G_IO_ERROR_EXISTS. */
gboolean ts_dbus_menu_export(TsDbusMenu *menu, GDBusConnection *connection, const char *path,
                             GError **error);

/*
 * The whole layout, as GetLayout(0, -1, []) answers it: (ia{sv}av), its root
 * the item 0, with the revision it has. It's rebuilt from the menu and its
 * actions when they change, from an idle callback, or now if it's out of date,
 * until it's current; but while the menu reads its model in a rebuild, as
 * when code a model runs then asks for it, it's the layout from before.
 */
GVariant *ts_dbus_menu_get_layout(TsDbusMenu *menu, guint *revision);

/* Acts as Event(id, "clicked") does, the item picked: activates its action
 * with its target, if it can be picked. False if there's no item with this ID,
 * or the menu is reading its model in a rebuild, as when code a model runs
 * then clicks: nothing is done. */
gboolean ts_dbus_menu_click(TsDbusMenu *menu, gint32 id);

/* Calls func(data) whenever an item is clicked, before its action runs. */
void ts_dbus_menu_set_click_func(TsDbusMenu *menu, void (*func)(gpointer data), gpointer data);

#endif
