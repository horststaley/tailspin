#include "ui/tray-icon.h"

#include <cairo.h>
#include <math.h>
#include <string.h>

/* The sizes trays draw icons at, up to twice the usual for high-density screens. */
static const int pixmap_sizes[] = {16, 22, 24, 32, 44, 48, 64};

/* The swirl of Tailspin's app icon, in its units, where its disc's radius is 54: its centre line runs
 * clockwise from SWIRL_START, out from SWIRL_R0 to SWIRL_R1 over SWIRL_TURNS turns, its distance
 * growing as a power of the way along, from a little before its start, so that it has a slope
 * there; its width grows from SWIRL_W0 to SWIRL_W1, and its ends are round. */
#define SWIRL_DISC 54.0
#define SWIRL_R0 2.0
#define SWIRL_R1 38.0
#define SWIRL_TURNS 1.85
#define SWIRL_START (-0.9 * G_PI)
#define SWIRL_GROWTH 1.25
#define SWIRL_LEAD 0.05
#define SWIRL_W0 5.0
#define SWIRL_W1 14.0
#define SWIRL_SAMPLES 96

/* The swirl's centre line at t, from 0 to 1. */
static void swirl_centre(double t, double *x, double *y)
{
    double lead = pow(SWIRL_LEAD, SWIRL_GROWTH);
    double way = (pow(t + SWIRL_LEAD, SWIRL_GROWTH) - lead) / (pow(1 + SWIRL_LEAD, SWIRL_GROWTH) - lead);
    double radius = SWIRL_R0 + (SWIRL_R1 - SWIRL_R0) * way;
    double angle = SWIRL_START + t * SWIRL_TURNS * 2 * G_PI;

    *x = radius * cos(angle);
    *y = radius * sin(angle);
}

/* The swirl's edge at t: its left with side 1, its right with -1. */
static void swirl_edge(double t, double side, double *x, double *y)
{
    const double h = 1e-4;
    double x0, y0, x1, y1, length, half = (SWIRL_W0 + (SWIRL_W1 - SWIRL_W0) * t) / 2 * side;

    swirl_centre(MAX(0, t - h), &x0, &y0);
    swirl_centre(MIN(1, t + h), &x1, &y1);
    length = hypot(x1 - x0, y1 - y0);
    swirl_centre(t, x, y);
    *x -= (y1 - y0) / length * half;
    *y += (x1 - x0) / length * half;
}

/* Draws the icon in the square from (0, 0) to (size, size): the app icon's swirl, flat, on a disc
 * of the icon's colour. */
static void draw_icon(cairo_t *cr, ts_tray_icon icon, double size)
{
    static const double discs[TS_TRAY_ICON_COUNT][3] = {
        [TS_TRAY_ICON_OFF] = {0.37, 0.36, 0.39},
        [TS_TRAY_ICON_ON] = {0.11, 0.44, 0.85},
        [TS_TRAY_ICON_EXIT_NODE] = {0.15, 0.64, 0.41},
    };
    double left = G_MAXDOUBLE, right = -G_MAXDOUBLE, top = G_MAXDOUBLE, bottom = -G_MAXDOUBLE;
    double x, y, cx, cy, angle;

    cairo_save(cr);
    cairo_scale(cr, size, size);
    cairo_arc(cr, 0.5, 0.5, 0.48, 0, 2 * G_PI);
    cairo_set_source_rgb(cr, discs[icon][0], discs[icon][1], discs[icon][2]);
    cairo_fill(cr);
    /* The swirl's bounds' middle at the disc's centre, as in the app icon. */
    for (int i = 0; i <= SWIRL_SAMPLES; i++) {
        for (int side = -1; side <= 1; side += 2) {
            swirl_edge((double)i / SWIRL_SAMPLES, side, &x, &y);
            left = MIN(left, x);
            right = MAX(right, x);
            top = MIN(top, y);
            bottom = MAX(bottom, y);
        }
    }
    cairo_translate(cr, 0.5, 0.5);
    cairo_scale(cr, 0.48 / SWIRL_DISC, 0.48 / SWIRL_DISC);
    cairo_translate(cr, -(left + right) / 2, -(top + bottom) / 2);
    /* Out along its left edge, round its outer end, back along its right, round its inner end. */
    swirl_edge(0, 1, &x, &y);
    cairo_move_to(cr, x, y);
    for (int i = 1; i <= SWIRL_SAMPLES; i++) {
        swirl_edge((double)i / SWIRL_SAMPLES, 1, &x, &y);
        cairo_line_to(cr, x, y);
    }
    swirl_centre(1, &cx, &cy);
    angle = atan2(y - cy, x - cx);
    cairo_arc_negative(cr, cx, cy, SWIRL_W1 / 2, angle, angle - G_PI);
    for (int i = SWIRL_SAMPLES; i >= 0; i--) {
        swirl_edge((double)i / SWIRL_SAMPLES, -1, &x, &y);
        cairo_line_to(cr, x, y);
    }
    swirl_centre(0, &cx, &cy);
    angle = atan2(y - cy, x - cx);
    cairo_arc_negative(cr, cx, cy, SWIRL_W0 / 2, angle, angle - G_PI);
    cairo_close_path(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, icon == TS_TRAY_ICON_OFF ? 0.6 : 1);
    cairo_fill(cr);
    cairo_restore(cr);
}

/* One pixmap, (iiay). cairo's pixels are premultiplied 32-bit words in the
 * machine's byte order; trays read straight alpha, red, green, blue bytes. */
static GVariant *pixmap(ts_tray_icon icon, int size)
{
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
    cairo_t *cr = cairo_create(surface);
    gsize n = (gsize)size * (gsize)size * 4;
    guint8 *argb = g_malloc(n);
    const unsigned char *data;
    int stride;

    draw_icon(cr, icon, size);
    cairo_destroy(cr);
    cairo_surface_flush(surface);
    data = cairo_image_surface_get_data(surface);
    stride = cairo_image_surface_get_stride(surface);
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            guint8 *out = argb + ((gsize)y * (gsize)size + (gsize)x) * 4;
            guint32 pixel;
            guint alpha;

            memcpy(&pixel, data + (gsize)y * (gsize)stride + (gsize)x * 4, sizeof pixel);
            alpha = pixel >> 24;
            out[0] = (guint8)alpha;
            for (int c = 0; c < 3; c++) {
                guint value = (pixel >> (16 - 8 * c)) & 0xff;

                out[1 + c] = alpha == 0 ? 0 : (guint8)MIN(255u, (value * 255 + alpha / 2) / alpha);
            }
        }
    }
    cairo_surface_destroy(surface);
    return g_variant_new("(ii@ay)", size, size,
                         g_variant_new_from_data(G_VARIANT_TYPE_BYTESTRING, argb, n, TRUE, g_free,
                                                 argb));
}

GVariant *ts_tray_icon_pixmaps(ts_tray_icon icon)
{
    GVariantBuilder pixmaps;

    g_variant_builder_init(&pixmaps, G_VARIANT_TYPE("a(iiay)"));
    for (size_t i = 0; i < G_N_ELEMENTS(pixmap_sizes); i++)
        g_variant_builder_add_value(&pixmaps, pixmap(icon, pixmap_sizes[i]));
    return g_variant_builder_end(&pixmaps);
}
