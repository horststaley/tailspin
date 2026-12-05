/*
 * Popovers that close on a press outside them where GTK's own check for one
 * fails: on X11 with GTK before 4.16, once its GL failed part way.
 */
#ifndef TAILSPIN_POPOVER_GRAB_H
#define TAILSPIN_POPOVER_GRAB_H

#include <gtk/gtk.h>

/* Has every popover close on a press, a touch or a touchpad gesture outside it from now on, if
 * display shows GTK's fault; returns whether it does. */
gboolean ts_popover_grab_fix(GdkDisplay *display);

#endif
