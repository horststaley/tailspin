/*
 * Tailspin's icon in the desktop's tray: a StatusNotifierItem, as KDE's and
 * GNOME's trays (the latter through the AppIndicator extension) read it, with
 * its menu over com.canonical.dbusmenu (see dbusmenu.h). GLib alone, so the
 * tests can drive it on a bus of their own.
 */
#ifndef TAILSPIN_TRAY_H
#define TAILSPIN_TRAY_H

#include <gio/gio.h>

#include "ui/tray-icon.h"

typedef struct _TsTray TsTray;

typedef enum {
    TS_TRAY_UNKNOWN, /* it hasn't found out yet whether a tray shows the icon */
    TS_TRAY_SHOWN,   /* the StatusNotifierWatcher took it, and has a tray to show it in */
    TS_TRAY_HIDDEN,  /* no tray shows it */
} ts_tray_state;

typedef struct {
    /* The user clicked the icon; token is the activation token the tray gave
     * for it, to raise a window with, or NULL. */
    void (*activate)(const char *token, gpointer data);
    /* ts_tray_get_state changed. */
    void (*state_changed)(gpointer data);
} TsTrayCallbacks;

/*
 * Puts the icon, with title and id, on connection, with menu as its menu,
 * whose actions are app's and win's, as for ts_dbus_menu_new, and registers it
 * with the StatusNotifierWatcher whenever one is on the bus: by a name it
 * owns, org.kde.StatusNotifierItem-PID-N, as the specification has it, if
 * named is TRUE; else by connection's unique name, as in a Flatpak, whose
 * sandbox lets it own no such name.
 */
TsTray *ts_tray_new(GDBusConnection *connection, const char *id, const char *title,
                    GMenuModel *menu, GActionGroup *app, GActionGroup *win, gboolean named,
                    const TsTrayCallbacks *callbacks, gpointer data);
void ts_tray_free(TsTray *tray);

/*
 * As ts_tray_new, on a connection of its own to the message bus at address,
 * which ts_tray_free closes: some trays, as GNOME's AppIndicator extension
 * does, follow an icon by its connection's unique name, which goes only with
 * the connection. NULL, with error set, if it can't connect.
 */
TsTray *ts_tray_new_for_address(const char *address, const char *id, const char *title,
                                GMenuModel *menu, GActionGroup *app, GActionGroup *win,
                                gboolean named, const TsTrayCallbacks *callbacks, gpointer data,
                                GError **error);

ts_tray_state ts_tray_get_state(TsTray *tray);

/* How long an activation token the tray gave waits for its click, in
 * milliseconds. GNOME's tray gives one just before each click, the icon's or
 * an item's; KDE's as it opens the menu, so a click in the menu starts the
 * wait again. The tray test makes it shorter. */
#ifndef TS_TRAY_TOKEN_MS
#define TS_TRAY_TOKEN_MS 5000
#endif

/*
 * The activation token the tray gave just now, for raising a window from a
 * click in the icon's menu, as a Wayland desktop raises a window only with
 * one; NULL if it gave none, or if a few seconds have passed since it gave it
 * and since the last click in the menu, as KDE's tray gives it as it opens
 * the menu. Each is for one window.
 */
char *ts_tray_take_token(TsTray *tray);

/* Shows icon, and text as the tooltip's. */
void ts_tray_set_status(TsTray *tray, ts_tray_icon icon, const char *text);

#endif
