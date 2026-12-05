#include "ui/popover-grab.h"

#ifdef GDK_WINDOWING_X11
#include <gdk/x11/gdkx.h>
#endif

/* Marks a popover given the controller below. */
#define FIXED_KEY "tailspin-popover-grab-fix"

/*
 * Whether GTK's X11 backend opened the display twice over: when its GL fails
 * after it chose a visual, GTK before 4.16 makes a second seat, whose devices
 * events then come from, while a popover grabs the first's, so GDK never takes
 * a press for one outside the popover, which stays open, holding the pointer
 * and keyboard (https://gitlab.gnome.org/GNOME/gtk/-/issues/6840).
 */
static gboolean seats_doubled(GdkDisplay *display)
{
#ifdef GDK_WINDOWING_X11
    GList *seats;
    gboolean doubled;

    if (display == NULL || !GDK_IS_X11_DISPLAY(display) || gtk_get_major_version() != 4 ||
        gtk_get_minor_version() >= 16)
        return FALSE;
    seats = gdk_display_list_seats(display);
    doubled = g_list_length(seats) > 1;
    g_list_free(seats);
    return doubled;
#else
    (void)display;
    return FALSE;
#endif
}

/* Whether a press, which GTK hands the popover while it holds the grab, is outside it, as GDK
 * would take it: on another surface than the popover's and its popups', or on the popover's away
 * from its contents. */
static gboolean outside(GtkWidget *popover, GdkEvent *event)
{
    GdkSurface *own = gtk_native_get_surface(GTK_NATIVE(popover));
    GdkSurface *surface = gdk_event_get_surface(event);
    GtkWidget *picked;
    double x, y, dx, dy;

    if (surface != own) {
        while (GDK_IS_POPUP(surface)) {
            surface = gdk_popup_get_parent(GDK_POPUP(surface));
            if (surface == own)
                return FALSE;
        }
        return TRUE;
    }
    if (!gdk_event_get_position(event, &x, &y))
        return FALSE;
    gtk_native_get_surface_transform(GTK_NATIVE(popover), &dx, &dy);
    picked = gtk_widget_pick(popover, x - dx, y - dy, GTK_PICK_DEFAULT);
    return picked == NULL || picked == popover;
}

static gboolean on_popover_event(GtkEventControllerLegacy *controller, GdkEvent *event,
                                 gpointer data)
{
    GtkWidget *popover = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
    GdkEventType type = gdk_event_get_event_type(event);

    (void)data;
    if ((type != GDK_BUTTON_PRESS && type != GDK_TOUCH_BEGIN) ||
        !gtk_popover_get_autohide(GTK_POPOVER(popover)) || !outside(popover, event))
        return GDK_EVENT_PROPAGATE;
    gtk_popover_popdown(GTK_POPOVER(popover));
    return GDK_EVENT_STOP;
}

/* Gives each popover, as it first shows, the controller that closes it. */
static gboolean on_map(GSignalInvocationHint *hint, guint n_values, const GValue *values,
                       gpointer data)
{
    GObject *widget = g_value_get_object(&values[0]);
    GtkEventController *controller;

    (void)hint;
    (void)n_values;
    (void)data;
    if (!GTK_IS_POPOVER(widget) || g_object_get_data(widget, FIXED_KEY) != NULL)
        return TRUE;
    controller = gtk_event_controller_legacy_new();
    /* Before the popover's items; and the presses GTK hands it, for its grab, from the window's
     * surface too. */
    gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
    gtk_event_controller_set_propagation_limit(controller, GTK_LIMIT_NONE);
    g_signal_connect(controller, "event", G_CALLBACK(on_popover_event), NULL);
    gtk_widget_add_controller(GTK_WIDGET(widget), controller);
    g_object_set_data(widget, FIXED_KEY, controller);
    return TRUE;
}

gboolean ts_popover_grab_fix(GdkDisplay *display)
{
    static gboolean fixed;

    if (fixed)
        return TRUE;
    if (!seats_doubled(display))
        return FALSE;
    /* Its signals are made with its class, which no widget may have needed yet. */
    g_type_class_unref(g_type_class_ref(GTK_TYPE_WIDGET));
    g_signal_add_emission_hook(g_signal_lookup("map", GTK_TYPE_WIDGET), 0, on_map, NULL, NULL);
    g_debug("GTK %u.%u made two seats on X11: Tailspin closes popovers on presses outside them",
            gtk_get_major_version(), gtk_get_minor_version());
    fixed = TRUE;
    return TRUE;
}
