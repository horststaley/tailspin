#include "ui/tray-icon.h"

#include <cairo.h>
#include <math.h>
#include <string.h>

/* The sizes trays draw icons at, up to twice the usual for high-density screens. */
static const int pixmap_sizes[] = {16, 22, 24, 32, 44, 48, 64};

/* Draws the icon in the square from (0, 0) to (size, size). */
static void draw_icon(cairo_t *cr, ts_tray_icon icon, double size)
{
    static const double discs[TS_TRAY_ICON_COUNT][3] = {
        [TS_TRAY_ICON_OFF] = {0.37, 0.36, 0.39},
        [TS_TRAY_ICON_ON] = {0.11, 0.44, 0.85},
        [TS_TRAY_ICON_EXIT_NODE] = {0.15, 0.64, 0.41},
    };
    const int segments = 96;

    cairo_save(cr);
    cairo_scale(cr, size, size);
    cairo_arc(cr, 0.5, 0.5, 0.48, 0, 2 * G_PI);
    cairo_set_source_rgb(cr, discs[icon][0], discs[icon][1], discs[icon][2]);
    cairo_fill(cr);
    /* A turn and a half outward from the centre, starting upward and turning
     * clockwise, its turns far enough apart to stay apart at 16 pixels. */
    for (int i = 0; i <= segments; i++) {
        double t = (double)i / segments;
        double radius = 0.05 + 0.29 * t;
        double angle = -G_PI / 2 + t * 3 * G_PI;

        if (i == 0)
            cairo_move_to(cr, 0.5 + radius * cos(angle), 0.5 + radius * sin(angle));
        else
            cairo_line_to(cr, 0.5 + radius * cos(angle), 0.5 + radius * sin(angle));
    }
    cairo_set_line_width(cr, 0.095);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_source_rgba(cr, 1, 1, 1, icon == TS_TRAY_ICON_OFF ? 0.6 : 1);
    cairo_stroke(cr);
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
