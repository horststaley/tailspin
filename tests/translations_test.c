/* Tailspin's translations: ts_translations_init sets its text domain, and in a fake locale, with
 * tests/xx.po's translation, a string comes out translated, from gettext and from Tailspin itself. */
#include <errno.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <libintl.h>
#include <locale.h>
#include <unistd.h>

#include "check.h"
#include "ui/translations.h"

/* The fake locale, whose language, xx, tests/xx.po translates into. */
#define FAKE_LOCALE "xx_XX.UTF-8"

/* The string translated, a message Tailspin says before it starts GTK, and its translation. */
#define ENGLISH "tailspin: can't use \"%s\" as tailscaled's address\n"
#define TRANSLATED "tailspin: XX «%s» isn't an address of tailscaled's XX\n"

/* Where glibc keeps its C.UTF-8 locale, which the fake one is: Debian's and Ubuntu's, and others'. */
static const char *const c_utf8[] = {"/usr/lib/locale/C.utf8", "/usr/lib/locale/C.UTF-8"};

/* Makes a folder for LOCPATH that holds FAKE_LOCALE, a link to C.UTF-8: its path, or NULL. */
static char *make_locales(char **fake)
{
    GError *error = NULL;
    char *dir = g_dir_make_tmp("tailspin-locales-XXXXXX", &error);

    if (dir == NULL) {
        fprintf(stderr, "can't make a folder for the fake locale: %s\n", error->message);
        g_error_free(error);
        return NULL;
    }
    *fake = g_build_filename(dir, FAKE_LOCALE, NULL);
    for (size_t i = 0; i < G_N_ELEMENTS(c_utf8); i++) {
        if (!g_file_test(c_utf8[i], G_FILE_TEST_IS_DIR))
            continue;
        if (symlink(c_utf8[i], *fake) == 0)
            return dir;
        fprintf(stderr, "can't link %s to %s: %s\n", *fake, c_utf8[i], g_strerror(errno));
        break;
    }
    if (!g_file_test(*fake, G_FILE_TEST_EXISTS))
        fprintf(stderr, "can't make the fake locale: glibc's C.UTF-8 isn't in /usr/lib/locale\n");
    g_rmdir(dir);
    g_free(dir);
    g_clear_pointer(fake, g_free);
    return NULL;
}

/* Runs Tailspin with a socket it can't use, in the environment env, which it says on stderr and
 * exits for, before it starts GTK: what it says. */
static char *say_bad_socket(const char *tailspin, char **env)
{
    char *argv[] = {(char *)tailspin, "--socket=relative/path", NULL};
    char *out = NULL, *err = NULL;
    GError *error = NULL;
    int status;

    if (!g_spawn_sync(NULL, argv, env, G_SPAWN_DEFAULT, NULL, NULL, &out, &err, &status, &error)) {
        fprintf(stderr, "can't run %s: %s\n", tailspin, error->message);
        g_error_free(error);
        return NULL;
    }
    CHECK(!g_spawn_check_wait_status(status, &error) &&
          g_error_matches(error, G_SPAWN_EXIT_ERROR, 1));
    g_clear_error(&error);
    CHECK_STR(out, "");
    g_free(out);
    return err;
}

/* Without the fake locale, as in C, Tailspin speaks English; in it, xx. */
static void test_tailspin(const char *tailspin, const char *locales)
{
    char **env = g_environ_unsetenv(g_get_environ(), "LANGUAGE");
    char *said, *want;

    env = g_environ_unsetenv(env, "LC_MESSAGES");
    env = g_environ_setenv(env, "LC_ALL", "C", TRUE);
    said = say_bad_socket(tailspin, env);
    want = g_strdup_printf(ENGLISH, "relative/path");
    CHECK_STR(said, want);
    g_free(want);
    g_free(said);

    env = g_environ_setenv(env, "LOCPATH", locales, TRUE);
    env = g_environ_setenv(env, "LC_ALL", FAKE_LOCALE, TRUE);
    said = say_bad_socket(tailspin, env);
    want = g_strdup_printf(TRANSLATED, "relative/path");
    CHECK_STR(said, want);
    g_free(want);
    g_free(said);
    g_strfreev(env);
}

int main(int argc, char **argv)
{
    char *fake = NULL, *locales;

    if (argc != 2) {
        fprintf(stderr, "usage: %s TAILSPIN\n", argv[0]);
        return 2;
    }
    locales = make_locales(&fake);
    CHECK(locales != NULL);
    if (locales == NULL)
        return check_report("translations");

    /* The test's own process, in the fake locale: the domain set, and the string translated. */
    g_setenv("LOCPATH", locales, TRUE);
    g_setenv("LC_ALL", FAKE_LOCALE, TRUE);
    g_unsetenv("LANGUAGE");
    ts_translations_init();
    CHECK_STR(setlocale(LC_MESSAGES, NULL), FAKE_LOCALE);
    CHECK_STR(textdomain(NULL), TS_GETTEXT_PACKAGE);
    CHECK_STR(bindtextdomain(TS_GETTEXT_PACKAGE, NULL), TS_LOCALEDIR);
    CHECK_STR(bind_textdomain_codeset(TS_GETTEXT_PACKAGE, NULL), "UTF-8");
    CHECK_STR(gettext(ENGLISH), TRANSLATED);
    /* A string tests/xx.po doesn't translate stays as it is. */
    CHECK_STR(gettext("Connected"), "Connected");

    /* Tailspin itself, as it starts. */
    test_tailspin(argv[1], locales);

    g_unlink(fake);
    g_rmdir(locales);
    g_free(fake);
    g_free(locales);
    return check_report("translations");
}
