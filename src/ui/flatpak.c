#include "ui/flatpak.h"

#include <errno.h>
#include <gio/gio.h>
#include <glib/gi18n.h>
#include <string.h>
#include <sys/xattr.h>

/* The attribute the document portal gives a file it lends, its path on the host. */
#define HOST_PATH_ATTRIBUTE "user.document-portal.host-path"

gboolean ts_flatpak_sandboxed(void)
{
#ifdef TS_TEST_FLATPAK_ENV
    const char *flatpak = g_getenv(TS_TEST_FLATPAK_ENV);

    return flatpak != NULL && strcmp(flatpak, "1") == 0;
#else
    return g_file_test("/.flatpak-info", G_FILE_TEST_EXISTS);
#endif
}

/* Whether path is in the document portal's folder, where it lends files to the sandbox. */
static gboolean lent(const char *path)
{
    char *portal = g_build_filename(g_get_user_runtime_dir(), "doc", NULL);
    size_t len = strlen(portal);
    gboolean in = strncmp(path, portal, len) == 0 && path[len] == '/';

    g_free(portal);
    return in;
}

char *ts_flatpak_host_path(const char *path, GError **error)
{
    char *value = NULL;
    ssize_t size;
    int saved = 0;

    if (!lent(path))
        return g_strdup(path);
    /* Its size first; should it grow before it's read, it's asked for again. */
    for (;;) {
        size = getxattr(path, HOST_PATH_ATTRIBUTE, NULL, 0);
        if (size < 0) {
            saved = errno;
            break;
        }
        value = g_malloc((size_t)size + 1);
        size = getxattr(path, HOST_PATH_ATTRIBUTE, value, (size_t)size);
        saved = errno;
        if (size >= 0 || saved != ERANGE)
            break;
        g_clear_pointer(&value, g_free);
    }
    if (size < 0) {
        g_free(value);
        if (saved == ENODATA || saved == ENOTSUP)
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                                _("the desktop's portal doesn't say where it is on this computer, "
                                  "as xdg-desktop-portal 1.19 and newer do."));
        else
            g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                        _("couldn't read where it is on this computer: %s"), g_strerror(saved));
        return NULL;
    }
    /* xdg-desktop-portal 1.19.0 and 1.19.1 count the path's NUL in its size; later ones don't. */
    while (size > 0 && value[size - 1] == '\0')
        size--;
    value[size] = '\0';
    if (value[0] != '/' || strlen(value) != (size_t)size) {
        g_free(value);
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                            _("the desktop's portal gives no path on this computer for it."));
        return NULL;
    }
    return value;
}

char *ts_flatpak_display_name(const char *path)
{
    char *host = ts_flatpak_sandboxed() ? ts_flatpak_host_path(path, NULL) : NULL;
    char *name = g_filename_display_name(host != NULL ? host : path);

    g_free(host);
    return name;
}
