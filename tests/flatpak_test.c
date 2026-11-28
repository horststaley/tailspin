/* Tailspin in a Flatpak: whether it takes itself to run in one, as the tests' build reads it from
 * TAILSPIN_TEST_FLATPAK, and the path on the host of a folder the desktop's document portal lends
 * it, as the portal's attribute gives it, in a runtime folder of the test's own. */
#include <errno.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <sys/xattr.h>

#include "check.h"
#include "ui/flatpak.h"

#define ATTRIBUTE "user.document-portal.host-path"

/* A folder the portal lends at runtime/doc/ID/NAME, with the attribute set to value, size bytes
 * of it, unless value is NULL: its path, or NULL if the file system holds no such attribute. */
static char *lend(const char *runtime, const char *id, const char *value, size_t size)
{
    char *folder = g_build_filename(runtime, "doc", id, "Projects", NULL);

    CHECK(g_mkdir_with_parents(folder, 0700) == 0);
    if (value != NULL && setxattr(folder, ATTRIBUTE, value, size, 0) != 0) {
        CHECK(errno == ENOTSUP);
        g_free(folder);
        return NULL;
    }
    return folder;
}

/* The host path of path, or what failed: its error's code, and that its message isn't empty. */
static char *host_path(const char *path, int *code)
{
    GError *error = NULL;
    char *host = ts_flatpak_host_path(path, &error);

    *code = -1;
    if (host == NULL) {
        CHECK(error != NULL && error->domain == G_IO_ERROR && error->message[0] != '\0');
        *code = error != NULL ? error->code : -1;
        g_clear_error(&error);
    }
    return host;
}

static void test_host_path(const char *runtime)
{
    static const char with_nul[] = "/home/alex/Shared\0";
    char *path, *host, *outside, *folder;
    int code;

    /* Outside the portal's folder, the path is the host's too, there or not. */
    outside = g_build_filename(runtime, "docs", "Projects", NULL);
    host = host_path(outside, &code);
    CHECK_STR(host, outside);
    g_free(host);
    g_free(outside);
    host = host_path("/home/alex/Music", &code);
    CHECK_STR(host, "/home/alex/Music");
    g_free(host);
    path = g_build_filename(runtime, "doc", NULL);
    host = host_path(path, &code);
    CHECK_STR(host, path);
    g_free(host);
    g_free(path);

    /* Lent, the attribute's path, as later portals give it, and as those before 1.19.3 do, which
     * count its NUL. */
    folder = lend(runtime, "a1b2c3d4", "/home/alex/Projects", strlen("/home/alex/Projects"));
    if (folder == NULL) {
        printf("flatpak: skipped the portal's attribute: the file system holds no user "
               "attributes\n");
        return;
    }
    host = host_path(folder, &code);
    CHECK_STR(host, "/home/alex/Projects");
    g_free(host);
    /* Shown to people by that path in a Flatpak, and by its own outside one. */
    g_setenv("TAILSPIN_TEST_FLATPAK", "1", TRUE);
    host = ts_flatpak_display_name(folder);
    CHECK_STR(host, "/home/alex/Projects");
    g_free(host);
    g_setenv("TAILSPIN_TEST_FLATPAK", "0", TRUE);
    host = ts_flatpak_display_name(folder);
    CHECK_STR(host, folder);
    g_free(host);
    g_unsetenv("TAILSPIN_TEST_FLATPAK");
    g_free(folder);
    folder = lend(runtime, "e5f6", with_nul, sizeof with_nul - 1);
    host = host_path(folder, &code);
    CHECK_STR(host, "/home/alex/Shared");
    g_free(host);
    g_free(folder);

    /* Without the attribute, as from a portal before 1.19, or one that isn't a path: no path, and
     * shown by the one the portal lends it at. */
    folder = lend(runtime, "0001", NULL, 0);
    CHECK(host_path(folder, &code) == NULL && code == G_IO_ERROR_NOT_SUPPORTED);
    g_setenv("TAILSPIN_TEST_FLATPAK", "1", TRUE);
    host = ts_flatpak_display_name(folder);
    CHECK_STR(host, folder);
    g_free(host);
    g_unsetenv("TAILSPIN_TEST_FLATPAK");
    g_free(folder);
    folder = lend(runtime, "0002", "relative/Projects", strlen("relative/Projects"));
    CHECK(host_path(folder, &code) == NULL && code == G_IO_ERROR_INVALID_DATA);
    g_free(folder);
    folder = lend(runtime, "0003", "/a\0b", 4);
    CHECK(host_path(folder, &code) == NULL && code == G_IO_ERROR_INVALID_DATA);
    g_free(folder);
    folder = lend(runtime, "0004", "", 0);
    CHECK(host_path(folder, &code) == NULL && code == G_IO_ERROR_INVALID_DATA);
    g_free(folder);
    /* Lent no more, as when the portal's folder went: not there. */
    path = g_build_filename(runtime, "doc", "0005", "Projects", NULL);
    CHECK(host_path(path, &code) == NULL && code == G_IO_ERROR_NOT_FOUND);
    g_free(path);
}

/* What to do once the sandbox finds no socket, as after tailscaled restarted: said in a Flatpak
 * alone, for a socket alone, and while none is at its path alone. */
static void test_unreachable_hint(const char *runtime)
{
    ts_localapi_addr socket_addr = {.kind = TS_ADDR_UNIX}, tcp = {.kind = TS_ADDR_TCP};
    char *there = g_build_filename(runtime, "tailscaled.sock", NULL);
    const char *hint;

    g_strlcpy(socket_addr.path, "/run/tailscale/no-such.sock", sizeof socket_addr.path);
    g_strlcpy(tcp.host, "127.0.0.1", sizeof tcp.host);
    g_strlcpy(tcp.port, "41112", sizeof tcp.port);
    g_unsetenv("TAILSPIN_TEST_FLATPAK");
    CHECK(ts_flatpak_unreachable_hint(&socket_addr) == NULL);
    g_setenv("TAILSPIN_TEST_FLATPAK", "1", TRUE);
    hint = ts_flatpak_unreachable_hint(&socket_addr);
    CHECK(hint != NULL && strstr(hint, "start it again") != NULL);
    CHECK(ts_flatpak_unreachable_hint(&tcp) == NULL);
    /* A file there, as the socket would be. */
    CHECK(g_file_set_contents(there, "", 0, NULL));
    g_strlcpy(socket_addr.path, there, sizeof socket_addr.path);
    CHECK(ts_flatpak_unreachable_hint(&socket_addr) == NULL);
    g_unsetenv("TAILSPIN_TEST_FLATPAK");
    g_free(there);
}

/* Removes what the test made in its runtime folder. */
static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    const char *name;

    if (dir != NULL) {
        while ((name = g_dir_read_name(dir)) != NULL) {
            char *child = g_build_filename(path, name, NULL);

            remove_tree(child);
            g_free(child);
        }
        g_dir_close(dir);
    }
    g_remove(path);
}

int main(void)
{
    GError *error = NULL;
    char *runtime = g_dir_make_tmp("tailspin-runtime-XXXXXX", &error);

    if (runtime == NULL) {
        fprintf(stderr, "flatpak: can't make a runtime folder: %s\n", error->message);
        g_error_free(error);
        return 1;
    }
    /* Before GLib first reads it, which it keeps. */
    g_setenv("XDG_RUNTIME_DIR", runtime, TRUE);

    g_unsetenv("TAILSPIN_TEST_FLATPAK");
    CHECK(!ts_flatpak_sandboxed());
    g_setenv("TAILSPIN_TEST_FLATPAK", "1", TRUE);
    CHECK(ts_flatpak_sandboxed());
    g_setenv("TAILSPIN_TEST_FLATPAK", "0", TRUE);
    CHECK(!ts_flatpak_sandboxed());
    g_unsetenv("TAILSPIN_TEST_FLATPAK");

    test_host_path(runtime);
    test_unreachable_hint(runtime);
    remove_tree(runtime);
    g_free(runtime);
    return check_report("flatpak");
}
