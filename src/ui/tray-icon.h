/* Tailspin's status icon, drawn with cairo: a spiral, a tailspin seen from above, on a disc. */
#ifndef TAILSPIN_TRAY_ICON_H
#define TAILSPIN_TRAY_ICON_H

#include <cairo.h>
#include <glib.h>

/* What the icon shows, by its disc's colour. */
typedef enum {
    TS_TRAY_ICON_OFF,       /* grey: not connected, or tailscaled out of reach */
    TS_TRAY_ICON_ON,        /* blue: connected */
    TS_TRAY_ICON_EXIT_NODE, /* green: connected, through an exit node */
} ts_tray_icon;

#define TS_TRAY_ICON_COUNT 3

/* Draws the icon in the square from (0, 0) to (size, size). */
void ts_tray_icon_draw(cairo_t *cr, ts_tray_icon icon, double size);

/* The icon as a StatusNotifierItem's pixmaps, a(iiay): drawn at each size trays
 * ask for, each pixel's alpha, red, green and blue in that order, not
 * premultiplied. Floating. */
GVariant *ts_tray_icon_pixmaps(ts_tray_icon icon);

#endif
