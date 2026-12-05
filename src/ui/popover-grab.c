#include "ui/popover-grab.h"

#ifdef GDK_WINDOWING_X11
#include <gdk/x11/gdkx.h>
#endif

/* Marks a popover given the controller below. */
#define FIXED_KEY "tailspin-popover-grab-fix"

/* How far a popover's arrow reaches out of its contents, as GTK 4.14 draws it (TAIL_HEIGHT). */
#define ARROW_PIXELS 12

#ifdef GDK_WINDOWING_X11
/* The X device of the seat's pointer, or -1. */
static int pointer_id(GdkSeat *seat)
{
    GdkDevice *pointer = gdk_seat_get_pointer(seat);

    return pointer != NULL ? gdk_x11_device_get_id(pointer) : -1;
}
#endif

/*
 * Whether GTK's X11 backend opened the display twice over: when its GL fails
 * after it chose a visual, GTK before 4.16 makes a second seat of the same X
 * devices, whose events then come from it, while a popover grabs the first's,
 * so GDK never takes a press for one outside the popover, which stays open,
 * holding the pointer and keyboard
 * (https://gitlab.gnome.org/GNOME/gtk/-/issues/6840). Seats of other X
 * devices, as a server with more than one pointer has, aren't that.
 */
static gboolean seats_doubled(GdkDisplay *display)
{
#ifdef GDK_WINDOWING_X11
    GList *seats;
    gboolean doubled = FALSE;

    if (display == NULL || !GDK_IS_X11_DISPLAY(display) || gtk_get_major_version() != 4 ||
        gtk_get_minor_version() >= 16)
        return FALSE;
    seats = gdk_display_list_seats(display);
    for (GList *a = seats; a != NULL && !doubled; a = a->next)
        for (GList *b = a->next; b != NULL && !doubled; b = b->next)
            doubled = pointer_id(a->data) >= 0 && pointer_id(a->data) == pointer_id(b->data);
    g_list_free(seats);
    return doubled;
#else
    (void)display;
    return FALSE;
#endif
}

/* Whether a press, which GTK hands the popover while it holds the grab, is outside it, as GDK
 * would take it: on another surface than the popover's and its popups', or on the popover's away
 * from its contents and its arrow. */
static gboolean outside(GtkWidget *popover, GdkEvent *event)
{
    GdkSurface *own = gtk_native_get_surface(GTK_NATIVE(popover));
    GdkSurface *surface = gdk_event_get_surface(event);
    GtkWidget *picked, *contents;
    graphene_rect_t bounds;
    double x, y, dx, dy, left, top;

    if (surface != own) {
        while (GDK_IS_POPUP(surface)) {
            surface = gdk_popup_get_parent(GDK_POPUP(surface));
            if (surface == own)
                return FALSE;
        }
        return TRUE;
    }
    /* Not judged before GTK has laid the popover out, as a press just after it shows can come,
     * when nothing in it can be picked yet. */
    if (!gdk_event_get_position(event, &x, &y) || gtk_widget_get_width(popover) <= 0)
        return FALSE;
    gtk_native_get_surface_transform(GTK_NATIVE(popover), &dx, &dy);
    picked = gtk_widget_pick(popover, x - dx, y - dy, GTK_PICK_DEFAULT);
    if (picked != popover)
        return picked == NULL;
    /* On the popover itself: its arrow, around its contents, or the margin past it. */
    contents = gtk_widget_get_first_child(popover);
    if (contents == NULL || !gtk_widget_compute_bounds(contents, popover, &bounds))
        return FALSE;
    /* By the bounds' fields, not graphene's functions, which Tailspin doesn't link to. */
    left = bounds.origin.x - ARROW_PIXELS;
    top = bounds.origin.y - ARROW_PIXELS;
    return x - dx < left || x - dx > left + bounds.size.width + 2 * ARROW_PIXELS ||
           y - dy < top || y - dy > top + bounds.size.height + 2 * ARROW_PIXELS;
}

/*
 * Hides the popover, then the popovers it's in that close on presses outside
 * them, up to the one whose surface was pressed, if any, as GDK does: not
 * gtk_popover_popdown, which would also close those that cascade, though the
 * press was on them.
 */
static void hide_up_to(GtkWidget *popover, GdkSurface *pressed)
{
    GtkWidget *above;

    while (GTK_IS_POPOVER(popover) && gtk_popover_get_autohide(GTK_POPOVER(popover)) &&
           gtk_native_get_surface(GTK_NATIVE(popover)) != pressed) {
        above = gtk_widget_get_parent(popover);
        gtk_widget_set_visible(popover, FALSE);
        popover = above != NULL ? GTK_WIDGET(gtk_widget_get_native(above)) : NULL;
    }
}

static gboolean on_popover_event(GtkEventControllerLegacy *controller, GdkEvent *event,
                                 gpointer data)
{
    GtkWidget *popover = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
    GdkEventType type = gdk_event_get_event_type(event);
    GdkSurface *surface;

    (void)data;
    /* The events GDK's own check takes. */
    if ((type != GDK_BUTTON_PRESS && type != GDK_TOUCH_BEGIN && type != GDK_TOUCHPAD_SWIPE &&
         type != GDK_TOUCHPAD_PINCH) ||
        !gtk_popover_get_autohide(GTK_POPOVER(popover)) || !outside(popover, event))
        return GDK_EVENT_PROPAGATE;
    surface = gdk_event_get_surface(event);
    /* A press on its own surface, away from its contents, is on none of them. */
    hide_up_to(popover, surface != gtk_native_get_surface(GTK_NATIVE(popover)) ? surface : NULL);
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
    /* The presses GTK hands it as their target, holding the grab, the innermost popover's: not
     * those on its items, nor those that only pass through it to a popover in it; from the
     * window's surface too. */
    gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_TARGET);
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
