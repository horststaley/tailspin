/* Tailspin's translations: its text domain, and where it reads them from. */
#ifndef TAILSPIN_TRANSLATIONS_H
#define TAILSPIN_TRANSLATIONS_H

/* The text domain of Tailspin's translations, which names their .mo files. */
#define TS_GETTEXT_PACKAGE "tailspin"

/* Sets the locale from the environment, and Tailspin's text domain as the default one, its
 * translations read from TS_LOCALEDIR in UTF-8: first thing in main, before any string is
 * translated. */
void ts_translations_init(void);

#endif
