#include "ui/translations.h"

#include <libintl.h>
#include <locale.h>

/* Where make install puts them, which the Makefile gives; the tests' build reads its own. */
#ifndef TS_LOCALEDIR
#define TS_LOCALEDIR "/usr/local/share/locale"
#endif

void ts_translations_init(void)
{
    setlocale(LC_ALL, "");
    bindtextdomain(TS_GETTEXT_PACKAGE, TS_LOCALEDIR);
    bind_textdomain_codeset(TS_GETTEXT_PACKAGE, "UTF-8");
    textdomain(TS_GETTEXT_PACKAGE);
}
