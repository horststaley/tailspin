#include "ui/about.h"

#include <glib/gi18n.h>
#include <stdlib.h>

#include "core/status.h"

/* The app Tailspin follows in what it does, though it takes no code, icons or text from it. */
static const char *inspired_by[] = {"Trayscale https://github.com/DeedleFake/trayscale", NULL};

/* The troubleshooting text the About window offers to copy or save: Tailspin's version, the GTK,
 * libadwaita and GLib versions it runs with, then tailscaled's line (ts_status_debug_line).
 * g_free'd. */
static char *debug_info(const TsSnapshot *snapshot, const char *error)
{
    char *daemon = ts_status_debug_line(snapshot != NULL ? &snapshot->status : NULL, error);
    char *text = g_strdup_printf("Tailspin %s\nGTK %u.%u.%u\nlibadwaita %u.%u.%u\n"
                                 "GLib %u.%u.%u\n%s",
                                 TS_VERSION, gtk_get_major_version(), gtk_get_minor_version(),
                                 gtk_get_micro_version(), adw_get_major_version(),
                                 adw_get_minor_version(), adw_get_micro_version(),
                                 glib_major_version, glib_minor_version, glib_micro_version,
                                 daemon != NULL ? daemon : "");

    free(daemon);
    return text;
}

AdwDialog *ts_about_dialog_new(const TsSnapshot *snapshot, const char *error)
{
    AdwAboutDialog *about = ADW_ABOUT_DIALOG(adw_about_dialog_new());
    GdkDisplay *display = gdk_display_get_default();
    char *text = debug_info(snapshot, error);

    adw_about_dialog_set_application_name(about, TS_ABOUT_NAME);
    adw_about_dialog_set_version(about, TS_VERSION);
    /* Its icon, once one is installed under its ID, else none rather than a missing one's: the ID
     * the tray's icon has too, not the one the application has for a socket of its own. */
    if (display != NULL &&
        gtk_icon_theme_has_icon(gtk_icon_theme_get_for_display(display), TS_APP_ID))
        adw_about_dialog_set_application_icon(about, TS_APP_ID);
    adw_about_dialog_set_developer_name(about, "horststaley");
    adw_about_dialog_set_comments(about, _("An unofficial graphical interface for Tailscale.\n\n"
                                           "Tailspin is not made by or affiliated with Tailscale."));
    adw_about_dialog_set_website(about, "https://github.com/horststaley/tailspin");
    adw_about_dialog_set_issue_url(about, "https://github.com/horststaley/tailspin/issues");
    adw_about_dialog_set_copyright(about, "© 2026 horststaley");
    adw_about_dialog_set_license_type(about, GTK_LICENSE_MIT_X11);
    adw_about_dialog_add_acknowledgement_section(about, _("Inspired by"), inspired_by);
    /* Translators: your names, one a line, for the About window's credits. */
    adw_about_dialog_set_translator_credits(about, _("translator-credits"));
    adw_about_dialog_set_debug_info(about, text);
    adw_about_dialog_set_debug_info_filename(about, "tailspin-debug-info.txt");
    g_free(text);
    return ADW_DIALOG(about);
}
