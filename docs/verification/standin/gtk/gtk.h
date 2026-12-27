/*
 * A stand-in for GTK 4.14's <gtk/gtk.h>, with the GDK, Pango and Graphene names it brings,
 * for the proofs' models alone: it isn't built, and nothing in Tailspin's build includes it.
 * Aristotle's runs for CDT-81 take it in place of the real header, which they don't have, so that
 * they can model Tailspin's code in src/ui. It declares only names that code uses. Each
 * declaration is written from GTK's documented API, its reference documentation, not copied
 * from GTK's own headers, and each function is taken to behave as that documentation says.
 * The layouts of the structs given whole, for the types src/ui derives from, are this file's own,
 * not GTK's: no proof may rely on their sizes or fields.
 */
#ifndef TS_STANDIN_GTK_H
#define TS_STANDIN_GTK_H

#include <gio/gio.h>
typedef struct _GdkDisplay GdkDisplay;
typedef struct _GdkAppLaunchContext GdkAppLaunchContext;
typedef struct _GdkClipboard GdkClipboard;
typedef struct _GdkDrop GdkDrop;
typedef struct _GdkEvent GdkEvent;
typedef struct _GdkFrameClock GdkFrameClock;
typedef struct _GdkSurface GdkSurface;
typedef struct _GdkToplevel GdkToplevel;
typedef struct _GtkAccessible GtkAccessible;
typedef struct _GtkActionable GtkActionable;
typedef struct _GtkEditable GtkEditable;
typedef struct _GtkNative GtkNative;
typedef struct _GtkRoot GtkRoot;
typedef struct _GtkAdjustment GtkAdjustment;
typedef struct _GtkBox GtkBox;
typedef struct _GtkButton GtkButton;
typedef struct _GtkEventController GtkEventController;
typedef struct _GtkEventControllerLegacy GtkEventControllerLegacy;
typedef struct _GtkDropTarget GtkDropTarget;
typedef struct _GtkExpression GtkExpression;
typedef struct _GtkFileDialog GtkFileDialog;
typedef struct _GtkImage GtkImage;
typedef struct _GtkLabel GtkLabel;
typedef struct _GtkListBox GtkListBox;
typedef struct _GtkListBoxRow GtkListBoxRow;
typedef struct _GtkMenuButton GtkMenuButton;
typedef struct _GtkPopover GtkPopover;
typedef struct _GtkProgressBar GtkProgressBar;
typedef struct _GtkScrolledWindow GtkScrolledWindow;
typedef struct _GtkSearchBar GtkSearchBar;
typedef struct _GtkSearchEntry GtkSearchEntry;
typedef struct _GtkSpinner GtkSpinner;
typedef struct _GtkStack GtkStack;
typedef struct _GtkStackPage GtkStackPage;
typedef struct _GtkStringList GtkStringList;
typedef struct _GtkStringObject GtkStringObject;
typedef struct _GtkSwitch GtkSwitch;
typedef struct _GtkUriLauncher GtkUriLauncher;
typedef struct _GtkViewport GtkViewport;
typedef struct _GtkWidget { GInitiallyUnowned parent_instance; gpointer priv; } GtkWidget;
typedef struct { GInitiallyUnownedClass parent_class; gpointer padding[32]; } GtkWidgetClass;
typedef struct _GtkWindow { GtkWidget parent_instance; } GtkWindow;
typedef struct { GtkWidgetClass parent_class; gpointer padding[8]; } GtkWindowClass;
typedef struct _GtkApplicationWindow { GtkWindow parent_instance; } GtkApplicationWindow;
typedef struct { GtkWindowClass parent_class; gpointer padding[8]; } GtkApplicationWindowClass;
typedef struct _GtkApplication { GApplication parent_instance; } GtkApplication;
typedef struct { GApplicationClass parent_class; gpointer padding[8]; } GtkApplicationClass;
GType gdk_display_get_type(void) G_GNUC_CONST;
GType gdk_app_launch_context_get_type(void) G_GNUC_CONST;
GType gdk_clipboard_get_type(void) G_GNUC_CONST;
GType gdk_drop_get_type(void) G_GNUC_CONST;
GType gdk_event_get_type(void) G_GNUC_CONST;
GType gdk_frame_clock_get_type(void) G_GNUC_CONST;
GType gdk_surface_get_type(void) G_GNUC_CONST;
GType gdk_toplevel_get_type(void) G_GNUC_CONST;
#define GDK_TOPLEVEL(o) (G_TYPE_CHECK_INSTANCE_CAST((o), gdk_toplevel_get_type(), GdkToplevel))
GType gtk_widget_get_type(void) G_GNUC_CONST;
#define GTK_WIDGET(o) (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_widget_get_type(), GtkWidget))
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkWidget, g_object_unref)
GType gtk_window_get_type(void) G_GNUC_CONST;
#define GTK_TYPE_WINDOW (gtk_window_get_type())
#define GTK_WINDOW(o) (G_TYPE_CHECK_INSTANCE_CAST((o), GTK_TYPE_WINDOW, GtkWindow))
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkWindow, g_object_unref)
GType gtk_application_window_get_type(void) G_GNUC_CONST;
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkApplicationWindow, g_object_unref)
GType gtk_application_get_type(void) G_GNUC_CONST;
#define GTK_TYPE_APPLICATION (gtk_application_get_type())
#define GTK_APPLICATION(o) (G_TYPE_CHECK_INSTANCE_CAST((o), GTK_TYPE_APPLICATION, GtkApplication))
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkApplication, g_object_unref)
GType gtk_accessible_get_type(void) G_GNUC_CONST;
#define GTK_ACCESSIBLE(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_accessible_get_type(), GtkAccessible))
GType gtk_actionable_get_type(void) G_GNUC_CONST;
#define GTK_ACTIONABLE(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_actionable_get_type(), GtkActionable))
GType gtk_editable_get_type(void) G_GNUC_CONST;
#define GTK_EDITABLE(o) (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_editable_get_type(), GtkEditable))
GType gtk_native_get_type(void) G_GNUC_CONST;
#define GTK_NATIVE(o) (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_native_get_type(), GtkNative))
GType gtk_root_get_type(void) G_GNUC_CONST;
GType gtk_adjustment_get_type(void) G_GNUC_CONST;
GType gtk_box_get_type(void) G_GNUC_CONST;
#define GTK_BOX(o) (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_box_get_type(), GtkBox))
GType gtk_button_get_type(void) G_GNUC_CONST;
#define GTK_BUTTON(o) (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_button_get_type(), GtkButton))
GType gtk_event_controller_get_type(void) G_GNUC_CONST;
#define GTK_EVENT_CONTROLLER(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_event_controller_get_type(), GtkEventController))
GType gtk_event_controller_legacy_get_type(void) G_GNUC_CONST;
GType gtk_drop_target_get_type(void) G_GNUC_CONST;
GType gtk_file_dialog_get_type(void) G_GNUC_CONST;
#define GTK_FILE_DIALOG(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_file_dialog_get_type(), GtkFileDialog))
GType gtk_image_get_type(void) G_GNUC_CONST;
#define GTK_IMAGE(o) (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_image_get_type(), GtkImage))
GType gtk_label_get_type(void) G_GNUC_CONST;
#define GTK_LABEL(o) (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_label_get_type(), GtkLabel))
GType gtk_list_box_get_type(void) G_GNUC_CONST;
#define GTK_LIST_BOX(o) (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_list_box_get_type(), GtkListBox))
GType gtk_list_box_row_get_type(void) G_GNUC_CONST;
#define GTK_LIST_BOX_ROW(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_list_box_row_get_type(), GtkListBoxRow))
GType gtk_menu_button_get_type(void) G_GNUC_CONST;
#define GTK_MENU_BUTTON(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_menu_button_get_type(), GtkMenuButton))
GType gtk_popover_get_type(void) G_GNUC_CONST;
GType gtk_progress_bar_get_type(void) G_GNUC_CONST;
#define GTK_PROGRESS_BAR(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_progress_bar_get_type(), GtkProgressBar))
GType gtk_scrolled_window_get_type(void) G_GNUC_CONST;
#define GTK_SCROLLED_WINDOW(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_scrolled_window_get_type(), GtkScrolledWindow))
GType gtk_search_bar_get_type(void) G_GNUC_CONST;
#define GTK_SEARCH_BAR(o) (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_search_bar_get_type(), GtkSearchBar))
GType gtk_search_entry_get_type(void) G_GNUC_CONST;
#define GTK_SEARCH_ENTRY(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_search_entry_get_type(), GtkSearchEntry))
GType gtk_spinner_get_type(void) G_GNUC_CONST;
#define GTK_SPINNER(o) (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_spinner_get_type(), GtkSpinner))
GType gtk_stack_get_type(void) G_GNUC_CONST;
#define GTK_STACK(o) (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_stack_get_type(), GtkStack))
GType gtk_stack_page_get_type(void) G_GNUC_CONST;
GType gtk_string_list_get_type(void) G_GNUC_CONST;
GType gtk_string_object_get_type(void) G_GNUC_CONST;
#define GTK_TYPE_STRING_OBJECT (gtk_string_object_get_type())
GType gtk_switch_get_type(void) G_GNUC_CONST;
#define GTK_SWITCH(o) (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_switch_get_type(), GtkSwitch))
GType gtk_uri_launcher_get_type(void) G_GNUC_CONST;
#define GTK_URI_LAUNCHER(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_uri_launcher_get_type(), GtkUriLauncher))
GType gtk_viewport_get_type(void) G_GNUC_CONST;
#define GTK_VIEWPORT(o) (G_TYPE_CHECK_INSTANCE_CAST((o), gtk_viewport_get_type(), GtkViewport))
#define GTK_IS_VIEWPORT(o) (G_TYPE_CHECK_INSTANCE_TYPE((o), gtk_viewport_get_type()))

typedef enum { GTK_ALIGN_FILL, GTK_ALIGN_START, GTK_ALIGN_END, GTK_ALIGN_CENTER,
               GTK_ALIGN_BASELINE_FILL,
               GTK_ALIGN_BASELINE_CENTER } GtkAlign;
typedef enum { GTK_ORIENTATION_HORIZONTAL, GTK_ORIENTATION_VERTICAL } GtkOrientation;
typedef enum { GTK_JUSTIFY_LEFT, GTK_JUSTIFY_RIGHT, GTK_JUSTIFY_CENTER,
               GTK_JUSTIFY_FILL } GtkJustification;
typedef enum { GTK_NATURAL_WRAP_INHERIT, GTK_NATURAL_WRAP_NONE,
               GTK_NATURAL_WRAP_WORD } GtkNaturalWrapMode;
typedef enum { GTK_POLICY_ALWAYS, GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER,
               GTK_POLICY_EXTERNAL } GtkPolicyType;
typedef enum { GTK_SELECTION_NONE, GTK_SELECTION_SINGLE, GTK_SELECTION_BROWSE,
               GTK_SELECTION_MULTIPLE } GtkSelectionMode;
typedef enum { GTK_STACK_TRANSITION_TYPE_NONE,
               GTK_STACK_TRANSITION_TYPE_CROSSFADE } GtkStackTransitionType;
typedef enum { GTK_PHASE_NONE, GTK_PHASE_CAPTURE, GTK_PHASE_BUBBLE,
               GTK_PHASE_TARGET } GtkPropagationPhase;
typedef enum {
    GTK_INPUT_HINT_NONE = 0,
    GTK_INPUT_HINT_SPELLCHECK = 1 << 0,
    GTK_INPUT_HINT_NO_SPELLCHECK = 1 << 1,
    GTK_INPUT_HINT_WORD_COMPLETION = 1 << 2,
    GTK_INPUT_HINT_LOWERCASE = 1 << 3,
    GTK_INPUT_HINT_UPPERCASE_CHARS = 1 << 4,
    GTK_INPUT_HINT_UPPERCASE_WORDS = 1 << 5,
    GTK_INPUT_HINT_UPPERCASE_SENTENCES = 1 << 6,
    GTK_INPUT_HINT_INHIBIT_OSK = 1 << 7,
    GTK_INPUT_HINT_VERTICAL_WRITING = 1 << 8,
    GTK_INPUT_HINT_EMOJI = 1 << 9,
    GTK_INPUT_HINT_NO_EMOJI = 1 << 10,
    GTK_INPUT_HINT_PRIVATE = 1 << 11
} GtkInputHints;
typedef enum { GTK_ACCESSIBLE_PROPERTY_AUTOCOMPLETE, GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
               GTK_ACCESSIBLE_PROPERTY_HAS_POPUP, GTK_ACCESSIBLE_PROPERTY_KEY_SHORTCUTS,
               GTK_ACCESSIBLE_PROPERTY_LABEL } GtkAccessibleProperty;
typedef enum { GTK_ACCESSIBLE_STATE_BUSY, GTK_ACCESSIBLE_STATE_CHECKED,
               GTK_ACCESSIBLE_STATE_DISABLED,
               GTK_ACCESSIBLE_STATE_EXPANDED, GTK_ACCESSIBLE_STATE_HIDDEN,
    GTK_ACCESSIBLE_STATE_INVALID,
               GTK_ACCESSIBLE_STATE_PRESSED, GTK_ACCESSIBLE_STATE_SELECTED } GtkAccessibleState;
typedef enum { GTK_DIALOG_ERROR_FAILED, GTK_DIALOG_ERROR_CANCELLED,
               GTK_DIALOG_ERROR_DISMISSED } GtkDialogError;
GQuark gtk_dialog_error_quark(void);
#define GTK_DIALOG_ERROR (gtk_dialog_error_quark())
typedef enum { PANGO_ELLIPSIZE_NONE, PANGO_ELLIPSIZE_START, PANGO_ELLIPSIZE_MIDDLE,
               PANGO_ELLIPSIZE_END } PangoEllipsizeMode;
typedef enum { PANGO_WRAP_WORD, PANGO_WRAP_CHAR, PANGO_WRAP_WORD_CHAR } PangoWrapMode;
typedef enum { GDK_ACTION_COPY = 1 << 0, GDK_ACTION_MOVE = 1 << 1, GDK_ACTION_LINK = 1 << 2,
               GDK_ACTION_ASK = 1 << 3 } GdkDragAction;
typedef enum { GDK_DELETE, GDK_MOTION_NOTIFY, GDK_BUTTON_PRESS, GDK_BUTTON_RELEASE, GDK_KEY_PRESS,
               GDK_KEY_RELEASE, GDK_ENTER_NOTIFY, GDK_LEAVE_NOTIFY, GDK_FOCUS_CHANGE } GdkEventType;
typedef enum { GDK_TOPLEVEL_STATE_MINIMIZED = 1 << 0, GDK_TOPLEVEL_STATE_MAXIMIZED = 1 << 1,
               GDK_TOPLEVEL_STATE_STICKY = 1 << 2, GDK_TOPLEVEL_STATE_FULLSCREEN = 1 << 3,
               GDK_TOPLEVEL_STATE_ABOVE = 1 << 4, GDK_TOPLEVEL_STATE_BELOW = 1 << 5,
               GDK_TOPLEVEL_STATE_FOCUSED = 1 << 6 } GdkToplevelState;
#define GDK_EVENT_PROPAGATE (FALSE)
#define GDK_EVENT_STOP (TRUE)
typedef struct _GdkContentFormats GdkContentFormats;
typedef struct _GdkFileList GdkFileList;
GType gdk_file_list_get_type(void) G_GNUC_CONST;
#define GDK_TYPE_FILE_LIST (gdk_file_list_get_type())
typedef struct { float x; float y; } graphene_point_t;
#define GRAPHENE_POINT_INIT(_x, _y) (graphene_point_t) { .x = (_x), .y = (_y) }
typedef gboolean (*GtkTickCallback)(GtkWidget *widget, GdkFrameClock *frame_clock,
                  gpointer user_data);
typedef gboolean (*GtkListBoxFilterFunc)(GtkListBoxRow *row, gpointer user_data);
typedef int (*GtkListBoxSortFunc)(GtkListBoxRow *row1, GtkListBoxRow *row2, gpointer user_data);
typedef void (*GtkListBoxUpdateHeaderFunc)(GtkListBoxRow *row, GtkListBoxRow *before,
              gpointer user_data);


GdkDisplay *gdk_display_get_default(void);
GdkAppLaunchContext *gdk_display_get_app_launch_context(GdkDisplay *display);
void gdk_clipboard_set_text(GdkClipboard *clipboard, const char *text);
gboolean gdk_content_formats_contain_gtype(const GdkContentFormats *formats, GType type);
GdkContentFormats *gdk_drop_get_formats(GdkDrop *self);
GdkEventType gdk_event_get_event_type(GdkEvent *event);
gboolean gdk_focus_event_get_in(GdkEvent *event);
GSList *gdk_file_list_get_files(GdkFileList *file_list);
GdkToplevelState gdk_toplevel_get_state(GdkToplevel *toplevel);

void gtk_disable_setlocale(void);
void gtk_accessible_reset_state(GtkAccessible *self, GtkAccessibleState state);
void gtk_accessible_update_property(GtkAccessible *self, GtkAccessibleProperty first_property, ...);
void gtk_accessible_update_state(GtkAccessible *self, GtkAccessibleState first_state, ...);
void gtk_actionable_set_action_name(GtkActionable *actionable, const char *action_name);
void gtk_adjustment_set_value(GtkAdjustment *adjustment, double value);
GList *gtk_application_get_windows(GtkApplication *application);
void gtk_application_set_accels_for_action(GtkApplication *application,
                                           const char *detailed_action_name,
                                           const char *const *accels);
GtkWidget *gtk_box_new(GtkOrientation orientation, int spacing);
void gtk_box_append(GtkBox *box, GtkWidget *child);
void gtk_box_insert_child_after(GtkBox *box, GtkWidget *child, GtkWidget *sibling);
GtkWidget *gtk_button_new_from_icon_name(const char *icon_name);
GtkWidget *gtk_button_new_with_label(const char *label);
GtkWidget *gtk_button_new_with_mnemonic(const char *label);
void gtk_button_set_icon_name(GtkButton *button, const char *icon_name);
void gtk_button_set_label(GtkButton *button, const char *label);
GtkDropTarget *gtk_drop_target_new(GType type, GdkDragAction actions);
const char *gtk_editable_get_text(GtkEditable *editable);
void gtk_editable_set_text(GtkEditable *editable, const char *text);
GtkEventController *gtk_event_controller_legacy_new(void);
void gtk_event_controller_set_propagation_phase(GtkEventController *controller,
                                                GtkPropagationPhase phase);
GtkFileDialog *gtk_file_dialog_new(void);
void gtk_file_dialog_set_title(GtkFileDialog *self, const char *title);
void gtk_file_dialog_set_modal(GtkFileDialog *self, gboolean modal);
void gtk_file_dialog_set_accept_label(GtkFileDialog *self, const char *accept_label);
void gtk_file_dialog_set_initial_folder(GtkFileDialog *self, GFile *folder);
void gtk_file_dialog_open_multiple(GtkFileDialog *self, GtkWindow *parent,
                                   GCancellable *cancellable,
                                   GAsyncReadyCallback callback, gpointer user_data);
GListModel *gtk_file_dialog_open_multiple_finish(GtkFileDialog *self, GAsyncResult *result,
                                                 GError **error);
void gtk_file_dialog_select_folder(GtkFileDialog *self, GtkWindow *parent,
                                   GCancellable *cancellable,
                                   GAsyncReadyCallback callback, gpointer user_data);
GFile *gtk_file_dialog_select_folder_finish(GtkFileDialog *self, GAsyncResult *result,
                                            GError **error);
void gtk_file_dialog_select_multiple_folders(GtkFileDialog *self, GtkWindow *parent,
                                             GCancellable *cancellable,
    GAsyncReadyCallback callback,
                                             gpointer user_data);
GListModel *gtk_file_dialog_select_multiple_folders_finish(GtkFileDialog *self,
                                                           GAsyncResult *result,
                                                           GError **error);
GtkWidget *gtk_image_new(void);
GtkWidget *gtk_image_new_from_icon_name(const char *icon_name);
const char *gtk_image_get_icon_name(GtkImage *image);
void gtk_image_set_from_icon_name(GtkImage *image, const char *icon_name);
GtkWidget *gtk_label_new(const char *str);
const char *gtk_label_get_text(GtkLabel *self);
void gtk_label_set_text(GtkLabel *self, const char *str);
void gtk_label_set_ellipsize(GtkLabel *self, PangoEllipsizeMode mode);
void gtk_label_set_justify(GtkLabel *self, GtkJustification jtype);
void gtk_label_set_natural_wrap_mode(GtkLabel *self, GtkNaturalWrapMode wrap_mode);
void gtk_label_set_selectable(GtkLabel *self, gboolean setting);
void gtk_label_set_wrap(GtkLabel *self, gboolean wrap);
void gtk_label_set_wrap_mode(GtkLabel *self, PangoWrapMode wrap_mode);
void gtk_label_set_xalign(GtkLabel *self, float xalign);
GtkWidget *gtk_list_box_new(void);
void gtk_list_box_append(GtkListBox *box, GtkWidget *child);
void gtk_list_box_remove(GtkListBox *box, GtkWidget *child);
GtkListBoxRow *gtk_list_box_get_row_at_index(GtkListBox *box, int index_);
GtkListBoxRow *gtk_list_box_get_selected_row(GtkListBox *box);
void gtk_list_box_select_row(GtkListBox *box, GtkListBoxRow *row);
void gtk_list_box_unselect_all(GtkListBox *box);
void gtk_list_box_invalidate_filter(GtkListBox *box);
void gtk_list_box_invalidate_headers(GtkListBox *box);
void gtk_list_box_invalidate_sort(GtkListBox *box);
void gtk_list_box_set_filter_func(GtkListBox *box, GtkListBoxFilterFunc filter_func,
                                  gpointer user_data,
                                  GDestroyNotify destroy);
void gtk_list_box_set_header_func(GtkListBox *box, GtkListBoxUpdateHeaderFunc update_header,
                                  gpointer user_data, GDestroyNotify destroy);
void gtk_list_box_set_sort_func(GtkListBox *box, GtkListBoxSortFunc sort_func, gpointer user_data,
                                GDestroyNotify destroy);
void gtk_list_box_set_placeholder(GtkListBox *box, GtkWidget *placeholder);
void gtk_list_box_set_selection_mode(GtkListBox *box, GtkSelectionMode mode);
GtkWidget *gtk_list_box_row_new(void);
gboolean gtk_list_box_row_get_activatable(GtkListBoxRow *row);
gboolean gtk_list_box_row_get_selectable(GtkListBoxRow *row);
GtkWidget *gtk_list_box_row_get_header(GtkListBoxRow *row);
void gtk_list_box_row_set_activatable(GtkListBoxRow *row, gboolean activatable);
void gtk_list_box_row_set_selectable(GtkListBoxRow *row, gboolean selectable);
void gtk_list_box_row_set_child(GtkListBoxRow *row, GtkWidget *child);
void gtk_list_box_row_set_header(GtkListBoxRow *row, GtkWidget *header);
GtkWidget *gtk_menu_button_new(void);
GtkPopover *gtk_menu_button_get_popover(GtkMenuButton *menu_button);
void gtk_menu_button_popup(GtkMenuButton *menu_button);
void gtk_menu_button_set_icon_name(GtkMenuButton *menu_button, const char *icon_name);
void gtk_menu_button_set_menu_model(GtkMenuButton *menu_button, GMenuModel *menu_model);
void gtk_menu_button_set_primary(GtkMenuButton *menu_button, gboolean primary);
GMountOperation *gtk_mount_operation_new(GtkWindow *parent);
GdkSurface *gtk_native_get_surface(GtkNative *self);
GtkWidget *gtk_progress_bar_new(void);
void gtk_progress_bar_set_fraction(GtkProgressBar *pbar, double fraction);
GtkWidget *gtk_scrolled_window_new(void);
GtkWidget *gtk_scrolled_window_get_child(GtkScrolledWindow *scrolled_window);
GtkAdjustment *gtk_scrolled_window_get_vadjustment(GtkScrolledWindow *scrolled_window);
void gtk_scrolled_window_set_child(GtkScrolledWindow *scrolled_window, GtkWidget *child);
void gtk_scrolled_window_set_policy(GtkScrolledWindow *scrolled_window,
                                    GtkPolicyType hscrollbar_policy,
                                    GtkPolicyType vscrollbar_policy);
GtkWidget *gtk_search_bar_new(void);
void gtk_search_bar_connect_entry(GtkSearchBar *bar, GtkEditable *entry);
void gtk_search_bar_set_child(GtkSearchBar *bar, GtkWidget *child);
void gtk_search_bar_set_key_capture_widget(GtkSearchBar *bar, GtkWidget *widget);
void gtk_search_bar_set_search_mode(GtkSearchBar *bar, gboolean search_mode);
GtkWidget *gtk_search_entry_new(void);
void gtk_search_entry_set_placeholder_text(GtkSearchEntry *entry, const char *text);
GtkWidget *gtk_spinner_new(void);
void gtk_spinner_set_spinning(GtkSpinner *spinner, gboolean spinning);
void gtk_expression_unref(GtkExpression *self);
GtkExpression *gtk_property_expression_new(GType this_type, GtkExpression *expression,
                                           const char *property_name);
GtkStringList *gtk_string_list_new(const char *const *strings);
void gtk_string_list_append(GtkStringList *self, const char *string);
const char *gtk_string_list_get_string(GtkStringList *self, guint position);
GtkWidget *gtk_stack_new(void);
GtkStackPage *gtk_stack_add_child(GtkStack *stack, GtkWidget *child);
GtkStackPage *gtk_stack_add_named(GtkStack *stack, GtkWidget *child, const char *name);
const char *gtk_stack_get_visible_child_name(GtkStack *stack);
void gtk_stack_set_transition_type(GtkStack *stack, GtkStackTransitionType transition);
void gtk_stack_set_visible_child(GtkStack *stack, GtkWidget *child);
void gtk_stack_set_visible_child_name(GtkStack *stack, const char *name);
GtkWidget *gtk_switch_new(void);
gboolean gtk_switch_get_active(GtkSwitch *self);
void gtk_switch_set_active(GtkSwitch *self, gboolean is_active);
GtkWidget *gtk_toggle_button_new(void);
GtkUriLauncher *gtk_uri_launcher_new(const char *uri);
void gtk_uri_launcher_launch(GtkUriLauncher *self, GtkWindow *parent, GCancellable *cancellable,
                             GAsyncReadyCallback callback, gpointer user_data);
gboolean gtk_uri_launcher_launch_finish(GtkUriLauncher *self, GAsyncResult *result, GError **error);
GtkWidget *gtk_viewport_get_child(GtkViewport *viewport);
void gtk_widget_add_controller(GtkWidget *widget, GtkEventController *controller);
void gtk_widget_add_css_class(GtkWidget *widget, const char *css_class);
void gtk_widget_remove_css_class(GtkWidget *widget, const char *css_class);
guint gtk_widget_add_tick_callback(GtkWidget *widget, GtkTickCallback callback, gpointer user_data,
                                   GDestroyNotify notify);
void gtk_widget_remove_tick_callback(GtkWidget *widget, guint id);
gboolean gtk_widget_compute_point(GtkWidget *widget, GtkWidget *target,
                                  const graphene_point_t *point,
                                  graphene_point_t *out_point);
gboolean gtk_widget_get_child_visible(GtkWidget *widget);
GdkClipboard *gtk_widget_get_clipboard(GtkWidget *widget);
GdkDisplay *gtk_widget_get_display(GtkWidget *widget);
GtkWidget *gtk_widget_get_ancestor(GtkWidget *widget, GType widget_type);
GtkWidget *gtk_widget_get_first_child(GtkWidget *widget);
GtkWidget *gtk_widget_get_next_sibling(GtkWidget *widget);
GtkWidget *gtk_widget_get_parent(GtkWidget *widget);
GtkRoot *gtk_widget_get_root(GtkWidget *widget);
gboolean gtk_widget_get_focusable(GtkWidget *widget);
const char *gtk_widget_get_tooltip_text(GtkWidget *widget);
gboolean gtk_widget_get_visible(GtkWidget *widget);
gboolean gtk_widget_grab_focus(GtkWidget *widget);
void gtk_widget_set_focusable(GtkWidget *widget, gboolean focusable);
void gtk_widget_set_halign(GtkWidget *widget, GtkAlign align);
void gtk_widget_set_valign(GtkWidget *widget, GtkAlign align);
void gtk_widget_set_hexpand(GtkWidget *widget, gboolean expand);
void gtk_widget_set_margin_bottom(GtkWidget *widget, int margin);
void gtk_widget_set_margin_end(GtkWidget *widget, int margin);
void gtk_widget_set_margin_start(GtkWidget *widget, int margin);
void gtk_widget_set_margin_top(GtkWidget *widget, int margin);
void gtk_widget_set_sensitive(GtkWidget *widget, gboolean sensitive);
void gtk_widget_set_size_request(GtkWidget *widget, int width, int height);
void gtk_widget_set_tooltip_text(GtkWidget *widget, const char *text);
void gtk_widget_set_visible(GtkWidget *widget, gboolean visible);
void gtk_window_close(GtkWindow *window);
void gtk_window_destroy(GtkWindow *window);
GtkApplication *gtk_window_get_application(GtkWindow *window);
gboolean gtk_window_is_active(GtkWindow *window);
void gtk_window_present(GtkWindow *window);
void gtk_window_set_default_size(GtkWindow *window, int width, int height);
void gtk_window_set_startup_id(GtkWindow *window, const char *startup_id);
void gtk_window_set_title(GtkWindow *window, const char *title);

#endif
