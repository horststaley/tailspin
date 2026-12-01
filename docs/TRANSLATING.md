# Translating Tailspin

Tailspin's window, mini window, tray menu, notifications, command line and GNOME's search results,
its desktop file and its AppStream metainfo are translated with gettext, from the files in `po`:

- `po/tailspin.pot`, the template: every string to translate, with notes for translators.
  `make pot` makes it again from the files `po/POTFILES` lists.
- `po/LANGUAGE.po`, one for each language, as `po/de.po` for German.
- `po/LINGUAS`, the languages `make` builds and `make install` installs, by their codes.

No language comes with Tailspin yet: it has the framework and the English template alone, and
`po/LINGUAS` is empty. Translations are welcome; [Sending it](#sending-it) says how.

What isn't translated: this documentation; the troubleshooting text in the About window, but for
why `tailscaled` couldn't be read, which it quotes as the window says it; the screenshot mode,
which the tests' build alone has, its options and the pages it saves, which it checks by their
English text; and what scripts and the system read, as
Tailspin's D-Bus names, its settings and its policy's keys.

The tools come with gettext; `make` and `make pot` read the metainfo with AppStream's rules,
without which its release notes go untranslated. On Debian and Ubuntu:
`sudo apt install gettext appstream`.

## A new language

```sh
msginit --input=po/tailspin.pot --locale=de --output=po/de.po
```

Then add its code to `po/LINGUAS`, on a line of its own, and translate `po/de.po` in a PO editor,
such as Poedit or GNOME's Translation Editor, or by hand.

## A language that's there

The template changes as Tailspin does. Bring a translation up to date with it, then translate what
it marks new or fuzzy:

```sh
msgmerge --update po/de.po po/tailspin.pot
```

## Notes for translators

- Keep each `%s`, `%d` and the like, which Tailspin fills in: `make check-po` refuses a
  translation that drops one or adds another. A comment in the template says what each stands
  for. Write `%2$s` and `%1$s` to take them in another order.
- An underscore in a label, as in `_Quit`, marks the key that goes with Alt. Keep one in each such
  label, before a letter of your translation.
- Most labels, as rows' and groups' titles and descriptions, are read as Pango markup: write
  `&amp;` for `&`, `&lt;` for `<` and `&gt;` for `>`, or GTK can't show the label.
- Leave the names of Tailscale's parts as they are: Tailscale, tailscaled, Taildrop, Taildrive,
  MagicDNS, DERP, Serve, Funnel, Tailscale SSH, Mullvad, Headscale, NetworkManager, GVfs, OpenSSH;
  commands, options and paths, as `sudo tailscale set --operator=$USER`, and the tailnet policy's
  keys, as `nodeAttrs`; and what an administrator writes in Tailspin's policy file: its group,
  `Policy`, and its values, `show`, `lock` and `hide`.
- `translator-credits` takes your names, one a line, for the About window's credits.

## Trying a translation

`make install` installs the translations below `PREFIX`, where Tailspin reads them. To try one
without root, quit Tailspin first if it runs, in the tray too, as a Tailspin started again for the
same `tailscaled` only shows the window of the one running:

```sh
make check-po
make install PREFIX="$HOME/.local"
LANGUAGE=de "$HOME/.local/bin/tailspin"
```

`LANGUAGE` picks the translation, but only in a locale other than C and C.UTF-8, such as
`en_US.UTF-8`.

## Sending it

Send a translation as a pull request that adds or changes `po/LANGUAGE.po`, and `po/LINGUAS` for a
new language. CI checks that each translation compiles. Once Tailspin's repository is public, you
can translate it on Weblate too, which hosts libre projects' translations for free and sends them
as pull requests here. Each is reviewed like any other pull request.

## For developers

- Mark each string people read with `_()`, as GLib's `<glib/gi18n.h>` has it, or, in `src/core`,
  `src/core/i18n.h`'s, and leave out what programs read. A string in a table or a constant takes
  `N_()`, and `_()` where it's shown; a count takes `ngettext`, for languages with more forms than
  English. Mark a macro's string in the `#define` itself: `xgettext` reads it there, but not
  through the macro's name, as in `_(MACRO)`.
- A comment that starts `Translators:` goes in the template when it ends on the line right before
  the one that holds the string's `_(`: give one where a string is part of another, or isn't clear
  alone.
- A source that marks strings, a header too, goes in `po/POTFILES`.
- After a change to the strings, `make pot`, and commit `po/tailspin.pot`: CI checks that it's up to
  date, with `make check-po`, as for the translations.
