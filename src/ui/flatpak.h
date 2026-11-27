/*
 * Tailspin in a Flatpak: whether it runs in one's sandbox, and the paths it lends. GLib alone, so
 * the tests can stand in for a sandbox.
 */
#ifndef TAILSPIN_FLATPAK_H
#define TAILSPIN_FLATPAK_H

#include <glib.h>

/* Whether Tailspin runs in a Flatpak's sandbox; in the tests' build, whether the environment
 * variable TS_TEST_FLATPAK_ENV names is 1. */
gboolean ts_flatpak_sandboxed(void);

/*
 * The path tailscaled, outside the sandbox, knows the file at path by. A file the desktop's
 * document portal lends the sandbox, as its file chooser does, is in the portal's folder in the
 * user's runtime folder, and xdg-desktop-portal 1.19 and newer give its path on the host in its
 * user.document-portal.host-path attribute; any other file has the same path in and out. NULL,
 * with error set, for a lent file whose host path can't be read.
 */
char *ts_flatpak_host_path(const char *path, GError **error);

/* The name the file at path goes by for people, as g_filename_display_name gives it: in a Flatpak,
 * its path on the host where the document portal lent it (ts_flatpak_host_path), else path. */
char *ts_flatpak_display_name(const char *path);

#endif
