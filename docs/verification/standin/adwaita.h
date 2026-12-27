/*
 * A stand-in for libadwaita 1.5's <adwaita.h>,
 * for the proofs' models alone: it isn't built, and nothing in Tailspin's build includes it.
 * Aristotle's runs for CDT-81 take it in place of the real header, which they don't have, so that
 * they can model Tailspin's code in src/ui. It declares only names that code uses. Each
 * declaration is written from libadwaita's documented API, its reference documentation, not copied
 * from libadwaita's own headers, and each function is taken to behave as that documentation says.
 * The layouts of the structs given whole, for the types src/ui derives from, are this file's own,
 * not libadwaita's: no proof may rely on their sizes or fields.
 */
#ifndef TS_STANDIN_ADWAITA_H
#define TS_STANDIN_ADWAITA_H

#include <gtk/gtk.h>
typedef struct _AdwActionRow AdwActionRow;
typedef struct _AdwDialog AdwDialog;
typedef struct _AdwAlertDialog AdwAlertDialog;
typedef struct _AdwBanner AdwBanner;
typedef struct _AdwBreakpoint AdwBreakpoint;
typedef struct _AdwClamp AdwClamp;
typedef struct _AdwComboRow AdwComboRow;
typedef struct _AdwEntryRow AdwEntryRow;
typedef struct _AdwExpanderRow AdwExpanderRow;
typedef struct _AdwHeaderBar AdwHeaderBar;
typedef struct _AdwNavigationPage AdwNavigationPage;
typedef struct _AdwNavigationSplitView AdwNavigationSplitView;
typedef struct _AdwPreferencesDialog AdwPreferencesDialog;
typedef struct _AdwPreferencesGroup AdwPreferencesGroup;
typedef struct _AdwPreferencesPage AdwPreferencesPage;
typedef struct _AdwPreferencesRow AdwPreferencesRow;
typedef struct _AdwSpinRow AdwSpinRow;
typedef struct _AdwStatusPage AdwStatusPage;
typedef struct _AdwSwitchRow AdwSwitchRow;
typedef struct _AdwToast AdwToast;
typedef struct _AdwToastOverlay AdwToastOverlay;
typedef struct _AdwToolbarView AdwToolbarView;
typedef struct _AdwWindowTitle AdwWindowTitle;
typedef struct _AdwApplication { GtkApplication parent_instance; } AdwApplication;
typedef struct { GtkApplicationClass parent_class; gpointer padding[4]; } AdwApplicationClass;
typedef struct _AdwWindow { GtkWindow parent_instance; } AdwWindow;
typedef struct { GtkWindowClass parent_class; gpointer padding[4]; } AdwWindowClass;
typedef struct _AdwApplicationWindow { GtkApplicationWindow parent_instance; } AdwApplicationWindow;
typedef struct { GtkApplicationWindowClass parent_class; gpointer padding[4]; } AdwApplicationWindowClass;
GType adw_application_get_type(void) G_GNUC_CONST;
#define ADW_TYPE_APPLICATION (adw_application_get_type())
#define ADW_APPLICATION(o) (G_TYPE_CHECK_INSTANCE_CAST((o), ADW_TYPE_APPLICATION, AdwApplication))
G_DEFINE_AUTOPTR_CLEANUP_FUNC(AdwApplication, g_object_unref)
GType adw_window_get_type(void) G_GNUC_CONST;
#define ADW_WINDOW(o) (G_TYPE_CHECK_INSTANCE_CAST((o), adw_window_get_type(), AdwWindow))
G_DEFINE_AUTOPTR_CLEANUP_FUNC(AdwWindow, g_object_unref)
GType adw_application_window_get_type(void) G_GNUC_CONST;
#define ADW_TYPE_APPLICATION_WINDOW (adw_application_window_get_type())
#define ADW_APPLICATION_WINDOW(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), ADW_TYPE_APPLICATION_WINDOW, AdwApplicationWindow))
G_DEFINE_AUTOPTR_CLEANUP_FUNC(AdwApplicationWindow, g_object_unref)
GType adw_action_row_get_type(void) G_GNUC_CONST;
#define ADW_ACTION_ROW(o) (G_TYPE_CHECK_INSTANCE_CAST((o), adw_action_row_get_type(), AdwActionRow))
GType adw_combo_row_get_type(void) G_GNUC_CONST;
#define ADW_COMBO_ROW(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), adw_combo_row_get_type(), AdwComboRow))
GType adw_dialog_get_type(void) G_GNUC_CONST;
#define ADW_DIALOG(o) (G_TYPE_CHECK_INSTANCE_CAST((o), adw_dialog_get_type(), AdwDialog))
GType adw_alert_dialog_get_type(void) G_GNUC_CONST;
#define ADW_ALERT_DIALOG(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), adw_alert_dialog_get_type(), AdwAlertDialog))
GType adw_banner_get_type(void) G_GNUC_CONST;
#define ADW_BANNER(o) (G_TYPE_CHECK_INSTANCE_CAST((o), adw_banner_get_type(), AdwBanner))
GType adw_breakpoint_get_type(void) G_GNUC_CONST;
GType adw_clamp_get_type(void) G_GNUC_CONST;
#define ADW_CLAMP(o) (G_TYPE_CHECK_INSTANCE_CAST((o), adw_clamp_get_type(), AdwClamp))
GType adw_entry_row_get_type(void) G_GNUC_CONST;
#define ADW_ENTRY_ROW(o) (G_TYPE_CHECK_INSTANCE_CAST((o), adw_entry_row_get_type(), AdwEntryRow))
GType adw_expander_row_get_type(void) G_GNUC_CONST;
#define ADW_EXPANDER_ROW(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), adw_expander_row_get_type(), AdwExpanderRow))
GType adw_header_bar_get_type(void) G_GNUC_CONST;
#define ADW_HEADER_BAR(o) (G_TYPE_CHECK_INSTANCE_CAST((o), adw_header_bar_get_type(), AdwHeaderBar))
GType adw_navigation_page_get_type(void) G_GNUC_CONST;
#define ADW_NAVIGATION_PAGE(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), adw_navigation_page_get_type(), AdwNavigationPage))
GType adw_navigation_split_view_get_type(void) G_GNUC_CONST;
#define ADW_NAVIGATION_SPLIT_VIEW(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), adw_navigation_split_view_get_type(), AdwNavigationSplitView))
GType adw_preferences_dialog_get_type(void) G_GNUC_CONST;
#define ADW_PREFERENCES_DIALOG(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), adw_preferences_dialog_get_type(), AdwPreferencesDialog))
#define ADW_IS_PREFERENCES_DIALOG(o) \
    (G_TYPE_CHECK_INSTANCE_TYPE((o), adw_preferences_dialog_get_type()))
GType adw_preferences_group_get_type(void) G_GNUC_CONST;
#define ADW_TYPE_PREFERENCES_GROUP (adw_preferences_group_get_type())
#define ADW_PREFERENCES_GROUP(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), adw_preferences_group_get_type(), AdwPreferencesGroup))
GType adw_preferences_page_get_type(void) G_GNUC_CONST;
#define ADW_PREFERENCES_PAGE(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), adw_preferences_page_get_type(), AdwPreferencesPage))
GType adw_preferences_row_get_type(void) G_GNUC_CONST;
#define ADW_PREFERENCES_ROW(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), adw_preferences_row_get_type(), AdwPreferencesRow))
GType adw_spin_row_get_type(void) G_GNUC_CONST;
#define ADW_SPIN_ROW(o) (G_TYPE_CHECK_INSTANCE_CAST((o), adw_spin_row_get_type(), AdwSpinRow))
GType adw_status_page_get_type(void) G_GNUC_CONST;
#define ADW_STATUS_PAGE(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), adw_status_page_get_type(), AdwStatusPage))
GType adw_switch_row_get_type(void) G_GNUC_CONST;
#define ADW_SWITCH_ROW(o) (G_TYPE_CHECK_INSTANCE_CAST((o), adw_switch_row_get_type(), AdwSwitchRow))
GType adw_toast_get_type(void) G_GNUC_CONST;
GType adw_toast_overlay_get_type(void) G_GNUC_CONST;
#define ADW_TOAST_OVERLAY(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), adw_toast_overlay_get_type(), AdwToastOverlay))
GType adw_toolbar_view_get_type(void) G_GNUC_CONST;
#define ADW_TOOLBAR_VIEW(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), adw_toolbar_view_get_type(), AdwToolbarView))
GType adw_window_title_get_type(void) G_GNUC_CONST;
#define ADW_WINDOW_TITLE(o) \
    (G_TYPE_CHECK_INSTANCE_CAST((o), adw_window_title_get_type(), AdwWindowTitle))

typedef enum { ADW_RESPONSE_DEFAULT, ADW_RESPONSE_SUGGESTED,
               ADW_RESPONSE_DESTRUCTIVE } AdwResponseAppearance;
typedef struct _AdwBreakpointCondition AdwBreakpointCondition;


GtkWidget *adw_action_row_new(void);
void adw_action_row_add_suffix(AdwActionRow *self, GtkWidget *widget);
const char *adw_action_row_get_subtitle(AdwActionRow *self);
void adw_action_row_set_subtitle(AdwActionRow *self, const char *subtitle);
void adw_action_row_set_subtitle_selectable(AdwActionRow *self, gboolean subtitle_selectable);
void adw_action_row_set_title_lines(AdwActionRow *self, int title_lines);
AdwDialog *adw_alert_dialog_new(const char *heading, const char *body);
void adw_alert_dialog_add_response(AdwAlertDialog *self, const char *id, const char *label);
void adw_alert_dialog_add_responses(AdwAlertDialog *self, const char *first_id,
                                    ...) G_GNUC_NULL_TERMINATED;
void adw_alert_dialog_set_body(AdwAlertDialog *self, const char *body);
void adw_alert_dialog_set_close_response(AdwAlertDialog *self, const char *response);
void adw_alert_dialog_set_default_response(AdwAlertDialog *self, const char *response);
void adw_alert_dialog_set_extra_child(AdwAlertDialog *self, GtkWidget *child);
void adw_alert_dialog_set_response_appearance(AdwAlertDialog *self, const char *response,
                                              AdwResponseAppearance appearance);
void adw_alert_dialog_set_response_enabled(AdwAlertDialog *self, const char *response,
                                           gboolean enabled);
void adw_application_window_add_breakpoint(AdwApplicationWindow *self, AdwBreakpoint *breakpoint);
GListModel *adw_application_window_get_dialogs(AdwApplicationWindow *self);
AdwDialog *adw_application_window_get_visible_dialog(AdwApplicationWindow *self);
void adw_application_window_set_content(AdwApplicationWindow *self, GtkWidget *content);
GtkWidget *adw_banner_new(const char *title);
void adw_banner_set_revealed(AdwBanner *self, gboolean revealed);
void adw_banner_set_title(AdwBanner *self, const char *title);
void adw_banner_set_use_markup(AdwBanner *self, gboolean use_markup);
AdwBreakpointCondition *adw_breakpoint_condition_parse(const char *str);
AdwBreakpoint *adw_breakpoint_new(AdwBreakpointCondition *condition);
void adw_breakpoint_add_setter(AdwBreakpoint *self, GObject *object, const char *property,
                               const GValue *value);
GtkWidget *adw_clamp_new(void);
void adw_clamp_set_child(AdwClamp *self, GtkWidget *child);
GtkWidget *adw_combo_row_new(void);
guint adw_combo_row_get_selected(AdwComboRow *self);
void adw_combo_row_set_enable_search(AdwComboRow *self, gboolean enable_search);
void adw_combo_row_set_expression(AdwComboRow *self, GtkExpression *expression);
void adw_combo_row_set_model(AdwComboRow *self, GListModel *model);
void adw_combo_row_set_selected(AdwComboRow *self, guint position);
gboolean adw_dialog_close(AdwDialog *self);
void adw_dialog_force_close(AdwDialog *self);
GtkWidget *adw_dialog_get_default_widget(AdwDialog *self);
void adw_dialog_present(AdwDialog *self, GtkWidget *parent);
void adw_dialog_set_title(AdwDialog *self, const char *title);
GtkWidget *adw_entry_row_new(void);
void adw_entry_row_set_input_hints(AdwEntryRow *self, GtkInputHints hints);
void adw_entry_row_set_show_apply_button(AdwEntryRow *self, gboolean show_apply_button);
GtkWidget *adw_expander_row_new(void);
void adw_expander_row_add_row(AdwExpanderRow *self, GtkWidget *child);
gboolean adw_expander_row_get_expanded(AdwExpanderRow *self);
void adw_expander_row_remove(AdwExpanderRow *self, GtkWidget *child);
void adw_expander_row_set_expanded(AdwExpanderRow *self, gboolean expanded);
void adw_expander_row_set_subtitle(AdwExpanderRow *self, const char *subtitle);
GtkWidget *adw_header_bar_new(void);
void adw_header_bar_pack_end(AdwHeaderBar *self, GtkWidget *child);
void adw_header_bar_pack_start(AdwHeaderBar *self, GtkWidget *child);
void adw_header_bar_set_title_widget(AdwHeaderBar *self, GtkWidget *title_widget);
AdwNavigationPage *adw_navigation_page_new(GtkWidget *child, const char *title);
void adw_navigation_page_set_title(AdwNavigationPage *self, const char *title);
GtkWidget *adw_navigation_split_view_new(void);
gboolean adw_navigation_split_view_get_collapsed(AdwNavigationSplitView *self);
gboolean adw_navigation_split_view_get_show_content(AdwNavigationSplitView *self);
void adw_navigation_split_view_set_content(AdwNavigationSplitView *self,
                                           AdwNavigationPage *content);
void adw_navigation_split_view_set_sidebar(AdwNavigationSplitView *self,
                                           AdwNavigationPage *sidebar);
void adw_navigation_split_view_set_max_sidebar_width(AdwNavigationSplitView *self, double width);
void adw_navigation_split_view_set_min_sidebar_width(AdwNavigationSplitView *self, double width);
void adw_navigation_split_view_set_show_content(AdwNavigationSplitView *self,
                                                gboolean show_content);
void adw_navigation_split_view_set_sidebar_width_fraction(AdwNavigationSplitView *self,
                                                          double fraction);
AdwDialog *adw_preferences_dialog_new(void);
void adw_preferences_dialog_add(AdwPreferencesDialog *self, AdwPreferencesPage *page);
void adw_preferences_dialog_add_toast(AdwPreferencesDialog *self, AdwToast *toast);
void adw_preferences_dialog_remove(AdwPreferencesDialog *self, AdwPreferencesPage *page);
GtkWidget *adw_preferences_group_new(void);
void adw_preferences_group_add(AdwPreferencesGroup *self, GtkWidget *child);
void adw_preferences_group_remove(AdwPreferencesGroup *self, GtkWidget *child);
void adw_preferences_group_set_description(AdwPreferencesGroup *self, const char *description);
void adw_preferences_group_set_header_suffix(AdwPreferencesGroup *self, GtkWidget *suffix);
void adw_preferences_group_set_title(AdwPreferencesGroup *self, const char *title);
GtkWidget *adw_preferences_page_new(void);
void adw_preferences_page_add(AdwPreferencesPage *self, AdwPreferencesGroup *group);
void adw_preferences_page_set_icon_name(AdwPreferencesPage *self, const char *icon_name);
void adw_preferences_page_set_title(AdwPreferencesPage *self, const char *title);
const char *adw_preferences_row_get_title(AdwPreferencesRow *self);
void adw_preferences_row_set_title(AdwPreferencesRow *self, const char *title);
void adw_preferences_row_set_title_selectable(AdwPreferencesRow *self, gboolean title_selectable);
void adw_preferences_row_set_use_markup(AdwPreferencesRow *self, gboolean use_markup);
GtkWidget *adw_spin_row_new_with_range(double min, double max, double step);
double adw_spin_row_get_value(AdwSpinRow *self);
void adw_spin_row_set_value(AdwSpinRow *self, double value);
GtkWidget *adw_status_page_new(void);
void adw_status_page_set_child(AdwStatusPage *self, GtkWidget *child);
void adw_status_page_set_description(AdwStatusPage *self, const char *description);
void adw_status_page_set_icon_name(AdwStatusPage *self, const char *icon_name);
void adw_status_page_set_title(AdwStatusPage *self, const char *title);
GtkWidget *adw_switch_row_new(void);
gboolean adw_switch_row_get_active(AdwSwitchRow *self);
void adw_switch_row_set_active(AdwSwitchRow *self, gboolean is_active);
AdwToast *adw_toast_new(const char *title);
void adw_toast_set_title(AdwToast *self, const char *title);
void adw_toast_set_use_markup(AdwToast *self, gboolean use_markup);
GtkWidget *adw_toast_overlay_new(void);
void adw_toast_overlay_add_toast(AdwToastOverlay *self, AdwToast *toast);
void adw_toast_overlay_set_child(AdwToastOverlay *self, GtkWidget *child);
GtkWidget *adw_toolbar_view_new(void);
void adw_toolbar_view_add_top_bar(AdwToolbarView *self, GtkWidget *widget);
void adw_toolbar_view_set_content(AdwToolbarView *self, GtkWidget *content);
GListModel *adw_window_get_dialogs(AdwWindow *self);
AdwDialog *adw_window_get_visible_dialog(AdwWindow *self);
GtkWidget *adw_window_title_new(const char *title, const char *subtitle);
void adw_window_title_set_subtitle(AdwWindowTitle *self, const char *subtitle);

#endif
