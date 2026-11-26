/* Strings for people, translated with libintl in Tailspin's text domain, which main sets: the
 * core's own _() and N_(), as GLib's <glib/gi18n.h> defines them for the interface. */
#ifndef TAILSPIN_I18N_H
#define TAILSPIN_I18N_H

#include <libintl.h>

#define _(String) gettext (String)
#define N_(String) (String)

#endif
