#include "ui/traffic-graph.h"

#include <glib/gi18n.h>
#include <pango/pangocairo.h>
#include <stdlib.h>
#include <string.h>

#include "core/format.h"

/* The two series' colours, GNOME's blue 3 and orange 4, which tell apart on the light style's rows
 * and the dark style's, and to the colour blind. */
static const GdkRGBA RECEIVED_COLOR = {0x35 / 255.0f, 0x84 / 255.0f, 0xe4 / 255.0f, 1.0f};
static const GdkRGBA SENT_COLOR = {0xe6 / 255.0f, 0x61 / 255.0f, 0x00 / 255.0f, 1.0f};

/* The graph's height, in pixels, its scale's label above the plot and the times under it. */
#define GRAPH_HEIGHT 136
#define LINE_WIDTH 2.0
/* The washes under the lines, the grid's hairlines and the labels, as alphas of their colours:
 * the labels' is libadwaita's dim-label's. */
#define FILL_ALPHA 0.12
#define GRID_ALPHA 0.15
#define LABEL_ALPHA 0.55
/* The room between a label and the plot. */
#define LABEL_GAP 4
/* The latest summary, as the graph's row holds it for when the keyboard's focus leaves it. */
#define SUMMARY_KEY "tailspin-traffic-summary"

struct _TsTrafficGraph {
    GtkWidget *row;  /* the graph's, which the keyboard's focus goes to */
    GtkWidget *plot;
    GtkWidget *receiving; /* the legend's values */
    GtkWidget *sending;
    ts_traffic_hour hour; /* the hour shown */
    char *id;             /* the device whose hour it is, or NULL */
};

static void draw_dot(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    (void)area;
    gdk_cairo_set_source_rgba(cr, data);
    cairo_arc(cr, width / 2.0, height / 2.0, MIN(width, height) / 2.0, 0, 2 * G_PI);
    cairo_fill(cr);
}

/* A row of the legend: a dot of the series' colour, its title, and how fast it goes now. */
static void legend_row(AdwPreferencesGroup *group, const char *title, const GdkRGBA *color,
                       GtkWidget **value)
{
    GtkWidget *row = adw_action_row_new();
    GtkWidget *dot = g_object_new(GTK_TYPE_DRAWING_AREA, "accessible-role",
                                  GTK_ACCESSIBLE_ROLE_PRESENTATION, NULL);

    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(dot), 10);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(dot), 10);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(dot), draw_dot, (gpointer)color, NULL);
    gtk_widget_set_valign(dot, GTK_ALIGN_CENTER);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_add_prefix(ADW_ACTION_ROW(row), dot);
    *value = gtk_label_new(NULL);
    gtk_widget_add_css_class(*value, "dim-label");
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), *value);
    adw_preferences_group_add(group, row);
}

/* Where time falls across the plot, the hour's end at its right edge. */
static double x_of(const ts_traffic_hour *hour, int64_t time, int width)
{
    return (double)(time - (hour->end - TS_TRAFFIC_SPAN)) / (double)TS_TRAFFIC_SPAN * width;
}

/*
 * Traces a series: a line through each slice's rate at the middle of its time, along each run of
 * slices that have one, out to the run's ends; with fill, each run closed down to the baseline,
 * bottom, the scale's top being top.
 */
static void trace(cairo_t *cr, const ts_traffic_hour *hour, gboolean sent, double scale,
                  int width, double top, double bottom, gboolean fill)
{
    gboolean in_run = FALSE;
    double run_start = 0, run_end = 0, y = bottom;

    for (size_t i = 0; i <= hour->n_slices; i++) {
        const ts_traffic_slice *s = i < hour->n_slices ? &hour->slices[i] : NULL;

        if (s != NULL && ts_traffic_slice_has_rate(s)) {
            y = bottom - MIN(ts_traffic_slice_rate(s, sent) / scale, 1.0) * (bottom - top);
            if (!in_run) {
                run_start = x_of(hour, s->start, width);
                cairo_move_to(cr, run_start, y);
                in_run = TRUE;
            }
            cairo_line_to(cr, x_of(hour, s->start + (s->end - s->start) / 2, width), y);
            run_end = x_of(hour, s->end, width);
            continue;
        }
        if (!in_run)
            continue;
        cairo_line_to(cr, run_end, y);
        if (fill) {
            cairo_line_to(cr, run_end, bottom);
            cairo_line_to(cr, run_start, bottom);
            cairo_close_path(cr);
        }
        in_run = FALSE;
    }
}

/* Draws text, smaller, in color, its top left at x and y, or its top right with right; returns
 * its height. */
static int draw_label(GtkWidget *widget, cairo_t *cr, const GdkRGBA *color, const char *text,
                      double x, double y, gboolean right)
{
    PangoLayout *layout = gtk_widget_create_pango_layout(widget, text);
    PangoAttrList *attrs = pango_attr_list_new();
    int width, height;

    pango_attr_list_insert(attrs, pango_attr_scale_new(PANGO_SCALE_SMALL));
    pango_layout_set_attributes(layout, attrs);
    pango_layout_get_pixel_size(layout, &width, &height);
    if (text[0] != '\0') {
        cairo_set_source_rgba(cr, color->red, color->green, color->blue, color->alpha * LABEL_ALPHA);
        cairo_move_to(cr, right ? x - width : x, y);
        pango_cairo_show_layout(cr, layout);
    }
    pango_attr_list_unref(attrs);
    g_object_unref(layout);
    return height;
}

static void draw_plot(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    TsTrafficGraph *graph = data;
    const ts_traffic_hour *hour = &graph->hour;
    gboolean measured = hour->since < hour->end;
    double scale = ts_traffic_scale(MAX(hour->rx_peak, hour->tx_peak));
    char text[TS_FORMAT_SIZE] = "";
    GdkRGBA fg;
    int band;
    double top, bottom;

    gtk_widget_get_color(GTK_WIDGET(area), &fg);
    /* The scale's top, over the plot; the hour's times, under it. */
    if (measured)
        ts_traffic_format_scale(scale, text, sizeof text);
    band = draw_label(GTK_WIDGET(area), cr, &fg, text, 0, 0, FALSE) + LABEL_GAP;
    top = band + 0.5;
    bottom = height - band - 0.5;
    draw_label(GTK_WIDGET(area), cr, &fg, _("1 hour ago"), 0, bottom + LABEL_GAP, FALSE);
    draw_label(GTK_WIDGET(area), cr, &fg, _("Now"), width, bottom + LABEL_GAP, TRUE);

    /* Hairlines at the scale's top, its middle and the baseline. */
    cairo_set_line_width(cr, 1);
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, fg.alpha * GRID_ALPHA);
    for (int i = 0; i < 3; i++) {
        double y = (int)(top + (bottom - top) * i / 2) + 0.5;

        cairo_move_to(cr, 0, y);
        cairo_line_to(cr, width, y);
    }
    cairo_stroke(cr);
    if (!measured || hour->n_slices == 0)
        return;

    /* Washes first, then the lines, so that neither line goes under the other's wash. */
    for (int sent = 0; sent < 2; sent++) {
        const GdkRGBA *color = sent ? &SENT_COLOR : &RECEIVED_COLOR;

        trace(cr, hour, sent, scale, width, top, bottom, TRUE);
        cairo_set_source_rgba(cr, color->red, color->green, color->blue, FILL_ALPHA);
        cairo_fill(cr);
    }
    cairo_set_line_width(cr, LINE_WIDTH);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    for (int sent = 0; sent < 2; sent++) {
        trace(cr, hour, sent, scale, width, top, bottom, FALSE);
        gdk_cairo_set_source_rgba(cr, sent ? &SENT_COLOR : &RECEIVED_COLOR);
        cairo_stroke(cr);
    }
}

/* The keyboard's focus left the graph's row, which kept what it said while it had the focus: it
 * says the latest summary, which the focus finds as it comes back. */
static void on_row_left(GtkEventControllerFocus *focus, gpointer data)
{
    GtkWidget *row = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(focus));
    const char *summary = g_object_get_data(G_OBJECT(row), SUMMARY_KEY);

    (void)data;
    gtk_accessible_update_property(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                   summary != NULL ? summary : "", -1);
}

TsTrafficGraph *ts_traffic_graph_new(AdwPreferencesGroup *group)
{
    TsTrafficGraph *graph = g_new0(TsTrafficGraph, 1);
    GtkEventController *focus = gtk_event_controller_focus_new();

    graph->hour.end = INT64_MIN;
    graph->hour.since = INT64_MIN;
    graph->plot =
        g_object_new(GTK_TYPE_DRAWING_AREA, "accessible-role", GTK_ACCESSIBLE_ROLE_IMG, NULL);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(graph->plot), GRAPH_HEIGHT);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(graph->plot), draw_plot, graph, NULL);
    gtk_widget_set_margin_top(graph->plot, 12);
    gtk_widget_set_margin_bottom(graph->plot, 12);
    gtk_widget_set_margin_start(graph->plot, 12);
    gtk_widget_set_margin_end(graph->plot, 12);
    graph->row = adw_preferences_row_new();
    /* Screen readers read the row the keyboard lands on, as the image in it, by the summary. */
    gtk_accessible_update_property(GTK_ACCESSIBLE(graph->plot), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   _("Traffic over the last hour"), -1);
    gtk_accessible_update_property(GTK_ACCESSIBLE(graph->row), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   _("Traffic over the last hour"), -1);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(graph->row), graph->plot);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(graph->row), FALSE);
    g_signal_connect(focus, "leave", G_CALLBACK(on_row_left), NULL);
    gtk_widget_add_controller(graph->row, focus);
    adw_preferences_group_add(group, graph->row);
    legend_row(group, _("Receiving"), &RECEIVED_COLOR, &graph->receiving);
    legend_row(group, _("Sending"), &SENT_COLOR, &graph->sending);
    ts_traffic_graph_update(graph, NULL, NULL);
    return graph;
}

void ts_traffic_graph_free(TsTrafficGraph *graph)
{
    if (graph == NULL)
        return;
    g_free(graph->id);
    g_free(graph);
}

/* How fast a series goes now, or that it's being measured, between a device's first samples
 * or after its counters dropped. */
static void show_rate(GtkWidget *label, gboolean have, double rate)
{
    char text[TS_FORMAT_SIZE];

    if (have)
        ts_format_rate(rate, text, sizeof text);
    gtk_label_set_text(GTK_LABEL(label), have ? text : _("Measuring…"));
}

void ts_traffic_graph_update(TsTrafficGraph *graph, const ts_traffic *traffic, const char *id)
{
    gboolean another = g_strcmp0(id, graph->id) != 0;
    char *summary;

    if (another) {
        g_free(graph->id);
        graph->id = g_strdup(id);
    }
    if (traffic == NULL || id == NULL) {
        memset(&graph->hour, 0, sizeof graph->hour);
        graph->hour.end = INT64_MIN;
        graph->hour.since = INT64_MIN;
    } else {
        ts_traffic_get_hour(traffic, id, &graph->hour);
    }
    summary = ts_traffic_describe(&graph->hour);
    gtk_accessible_update_property(GTK_ACCESSIBLE(graph->plot), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                   summary != NULL ? summary : "", -1);
    /* The row the keyboard's focus is on keeps what it says, which screen readers would read
     * again at each read, till the focus leaves it (on_row_left): but not another device's, as
     * when a notification's click shows another device's page. */
    if (another || !gtk_widget_has_focus(graph->row))
        gtk_accessible_update_property(GTK_ACCESSIBLE(graph->row),
                                       GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                       summary != NULL ? summary : "", -1);
    g_object_set_data_full(G_OBJECT(graph->row), SUMMARY_KEY, summary, free);
    show_rate(graph->receiving, graph->hour.have_now, graph->hour.rx_now);
    show_rate(graph->sending, graph->hour.have_now, graph->hour.tx_now);
    gtk_widget_queue_draw(graph->plot);
}
