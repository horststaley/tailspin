# Tailspin: an unofficial graphical interface for the Tailscale daemon.
#
#   make              builds ./tailspin, its translations, and its desktop file and AppStream
#                     metainfo with theirs, in build
#   make install      installs it, with its translations, its desktop file, its icons, its
#                     AppStream metainfo, its search provider for GNOME Shell's search and the
#                     D-Bus service file that starts it for that search, under PREFIX,
#                     /usr/local unless set, and below DESTDIR, if set, as a package's build does
#   make uninstall    removes what make install installed, given the same PREFIX and DESTDIR
#   make check-install
#                     installs into build/install-test, as a package's build does, lists what
#                     it installed, validates the desktop file and the metainfo, with
#                     desktop-file-validate and appstreamcli, runs tailspin --version, checks
#                     that tailspin hasn't the screenshot mode, and that make uninstall removes
#                     it all
#   make check        builds everything and runs the tests against a fake tailscaled
#   make pot          makes po/tailspin.pot again, the template of the translations, from the
#                     files po/POTFILES lists
#   make check-po     checks that po/tailspin.pot is up to date, that po/POTFILES lists each
#                     source that marks strings for translation, that po/LINGUAS names each
#                     translation, and that each compiles
#   make check-daemon TAILSCALED=unix:PATH
#                     runs the tests against a real tailscaled that has never logged in:
#                     a throwaway one, as CI starts, never this machine's own
#   make screenshots  saves the window's pages as PNG files in build/screenshots, or in
#                     SCREENSHOTS=FOLDER, against the fake tailscaled; it needs an X display,
#                     such as Xvfb's, where its window can take the focus. Like the actions'
#                     test, it runs build/test/tailspin, which reads the administrator's policy
#                     from build/test/policy.ini, not /etc, and alone has the screenshot mode
#   make readme-images
#                     saves the pictures README.md shows in docs/images, in the light style and
#                     the dark one, against the fake tailscaled, with build/test/tailspin too;
#                     it needs an X display, such as Xvfb's, where its window can take the focus
#   make metainfo-screenshots
#                     saves the AppStream metainfo's screenshots in docs/screenshots, as GNOME
#                     shows the window, with its shadow, its title bar with close alone and
#                     Adwaita Sans, from ADWAITA_FONTS=FOLDER, if set, or from the fonts
#                     installed, against the fake tailscaled, with build/test/tailspin too; it
#                     needs an X display that no window manager or compositing manager runs on,
#                     such as Xvfb's
#   make check-window closes the window while an action is under way, and checks the
#                     notification that says why one failed then, and those that tell of
#                     changes while no window is active, or files while the mini one is, and
#                     that the window, closed into the tray, shows again for This Device, which
#                     copies the address once it has the focus, and when an action from the
#                     tray's menu fails, and the notifications that tell of the exit node a
#                     network's mark turns on or off, and, as in a Flatpak, the tray icon, Open in
#                     Files and a notification's click, against the fake tailscaled and a
#                     stand-in for NetworkManager, with build/test/tailspin too; it needs an X
#                     display that no window manager runs on, such as Xvfb's, and dbus-daemon
#   make check-menu   clicks and taps the window's menu button, through XTest, and checks that a
#                     second click or tap closes the main menu, as a click elsewhere, Escape and a
#                     click outside the window do, and that none leaves the pointer or the
#                     keyboard held, with GTK's GL failing part way and as it is, against the fake
#                     tailscaled, with build/test/tailspin too; it needs an X display with GLX
#                     that no window manager runs on, such as Xvfb's, and dbus-daemon
#   make check-flatpak
#                     checks that the Flatpak's manifest for the checkout, which CI builds, is
#                     the release's but for its source, and that the release's is this version's
#   make clean        removes what the build made

# Tailspin's version, which tailspin --version prints and the About window shows.
VERSION := 0.3.2

CC ?= cc
PKG_CONFIG ?= pkg-config
PYTHON ?= python3
MSGFMT ?= msgfmt
XGETTEXT ?= xgettext
CFLAGS ?= -O2 -g

# Where make install puts Tailspin, below DESTDIR, the folder a package's build installs into.
PREFIX ?= /usr/local
BINDIR = $(PREFIX)/bin
DATADIR = $(PREFIX)/share
LOCALEDIR = $(DATADIR)/locale
APP_ID := io.github.horststaley.Tailspin

BUILD := build
SCREENSHOTS ?= $(BUILD)/screenshots
# A folder that has Adwaita Sans's files, for make metainfo-screenshots, if they aren't installed.
ADWAITA_FONTS ?=

# -Werror=implicit-function-declaration: a function a header leaves out under COMMON's feature
# macros is an error, as in GCC 14, not a pointer cut to an int.
WARNINGS := -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes \
	-Werror=implicit-function-declaration
CORE_WARNINGS := $(WARNINGS) -Wconversion -Wsign-conversion
# _FILE_OFFSET_BITS: files of 2 GiB and more, on 32-bit systems too.
STD := -std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64 -DTS_VERSION='"$(VERSION)"' -Isrc
COMMON := $(STD) -MMD -MP
SANITIZE := -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
# -U_FORTIFY_SOURCE: some compilers define it as they optimize, and its headers declare functions
# COMMON's feature macros leave out, which would hide them from the error above; the tests are built
# without it, and check compiles every source without it too (declarations).
TEST_CFLAGS := -O1 -g -U_FORTIFY_SOURCE $(SANITIZE)

# -isystem: warnings in the libraries' headers aren't ours to fix.
GTK_CFLAGS = $(patsubst -I%,-isystem %,$(shell $(PKG_CONFIG) --cflags gtk4 libadwaita-1))
GTK_LIBS = $(shell $(PKG_CONFIG) --libs gtk4 libadwaita-1)
GIO_CFLAGS = $(patsubst -I%,-isystem %,$(shell $(PKG_CONFIG) --cflags gio-2.0 cairo))
GIO_LIBS = $(shell $(PKG_CONFIG) --libs gio-2.0)
CAIRO_LIBS = $(shell $(PKG_CONFIG) --libs cairo) -lm

CORE_SRC := $(wildcard src/core/*.c)
UI_SRC := $(wildcard src/ui/*.c)
# The screenshot mode is the tests' build's alone (see $(BUILD)/test/tailspin).
APP_OBJ := $(CORE_SRC:src/%.c=$(BUILD)/app/%.o) \
	$(filter-out $(BUILD)/app/ui/screenshot.o,$(UI_SRC:src/%.c=$(BUILD)/app/%.o))
TEST_CORE_OBJ := $(CORE_SRC:src/%.c=$(BUILD)/test/%.o)
FAKE := tests/fake_tailscaled.py
# The tests' Tailspin, and the tests, read the administrator's policy here, never under /etc.
TEST_POLICY := $(abspath $(BUILD))/test/policy.ini
TEST_POLICY_DEFINE := -DTS_POLICY_FILE='"$(TEST_POLICY)"'
# And their translations here, never where make install puts them: the translations test's alone.
TEST_LOCALEDIR := $(abspath $(BUILD))/test/locale
TEST_LOCALEDIR_DEFINE := -DTS_LOCALEDIR='"$(TEST_LOCALEDIR)"'
# And whether they run in a Flatpak's sandbox from this environment variable, never from the
# machine's.
TEST_FLATPAK_DEFINE := -DTS_TEST_FLATPAK_ENV='"TAILSPIN_TEST_FLATPAK"'

# The translations: po/LINGUAS names their languages, each translated in po/LANGUAGE.po from
# po/tailspin.pot, the template, which make pot makes from the files po/POTFILES lists. The desktop
# file and the metainfo get theirs from the same files.
GETTEXT_PACKAGE := tailspin
LINGUAS := $(shell sed -e 's/\#.*//' po/LINGUAS)
PO := $(LINGUAS:%=po/%.po)
MO := $(LINGUAS:%=$(BUILD)/locale/%/LC_MESSAGES/$(GETTEXT_PACKAGE).mo)
DESKTOP := $(BUILD)/data/$(APP_ID).desktop
METAINFO := $(BUILD)/data/$(APP_ID).metainfo.xml
POT := po/$(GETTEXT_PACKAGE).pot
# GLib's _(), N_(), C_() and NC_(), and the formats of the functions that take them.
XGETTEXT_FLAGS := --from-code=UTF-8 --add-comments=Translators: --add-location=file \
	--package-name=Tailspin --copyright-holder=horststaley \
	--msgid-bugs-address=https://github.com/horststaley/tailspin/issues \
	--keyword=_ --keyword=N_ --keyword=C_:1c,2 --keyword=NC_:1c,2 \
	--flag=N_:1:pass-c-format --flag=C_:2:pass-c-format --flag=NC_:2:pass-c-format \
	--flag=g_strdup_printf:1:c-format --flag=g_string_printf:2:c-format \
	--flag=g_string_append_printf:2:c-format --flag=g_set_error:4:c-format \
	--flag=g_error_new:3:c-format --flag=g_markup_printf_escaped:1:c-format \
	--flag=g_printerr:1:c-format --flag=g_print:1:c-format

.PHONY: all install uninstall check-install check declarations pot check-po check-daemon \
	screenshots readme-images metainfo-screenshots check-window check-menu check-flatpak clean FORCE

all: tailspin $(MO) $(DESKTOP) $(METAINFO)

tailspin: $(APP_OBJ)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(GTK_LIBS) -lm

# A file named by the version, made again as it changes, as with VERSION=... on the command line:
# Tailspin is built again then, so that what it shows is the version it's built as.
VERSION_STAMP := $(BUILD)/version-$(VERSION)
$(VERSION_STAMP):
	@mkdir -p $(@D)
	@rm -f $(BUILD)/version-*
	@touch $@

$(APP_OBJ): $(VERSION_STAMP)

# A file that holds LOCALEDIR, written again as it changes, as with PREFIX=... on the command
# line: Tailspin is built again then, so that it reads its translations where they're installed.
LOCALEDIR_STAMP := $(BUILD)/localedir
$(LOCALEDIR_STAMP): FORCE
	@mkdir -p $(@D)
	@if [ "$$(cat $@ 2>/dev/null)" != '$(LOCALEDIR)' ]; then printf '%s\n' '$(LOCALEDIR)' >$@; fi

$(BUILD)/app/ui/translations.o: src/ui/translations.c $(LOCALEDIR_STAMP)
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GTK_CFLAGS) -DTS_LOCALEDIR='"$(LOCALEDIR)"' $(CPPFLAGS) \
		$(CFLAGS) -c -o $@ $<

$(BUILD)/locale/%/LC_MESSAGES/$(GETTEXT_PACKAGE).mo: po/%.po
	@mkdir -p $(@D)
	$(MSGFMT) --check --output-file=$@ $<

$(DESKTOP): data/$(APP_ID).desktop po/LINGUAS $(PO)
	@mkdir -p $(@D)
	$(MSGFMT) --desktop --template=$< -d po --output-file=$@

$(METAINFO): data/$(APP_ID).metainfo.xml po/LINGUAS $(PO)
	@mkdir -p $(@D)
	$(MSGFMT) --xml --template=$< -d po --output-file=$@

$(BUILD)/po/$(GETTEXT_PACKAGE).pot: po/POTFILES $(shell sed -e 's/\#.*//' po/POTFILES)
	@mkdir -p $(@D)
	$(XGETTEXT) $(XGETTEXT_FLAGS) --files-from=po/POTFILES --output=$@

# Its creation date alone isn't a change.
pot: $(BUILD)/po/$(GETTEXT_PACKAGE).pot
	@if diff -I '^"POT-Creation-Date: ' $(POT) $< >/dev/null 2>&1; then \
		echo "$(POT) is up to date."; else cp $< $(POT) && echo "Made $(POT) again."; fi

# The sources that may mark strings, but for the core's header that defines its marks.
MARKED_SRC := $(filter-out src/core/i18n.h,$(wildcard src/*/*.c src/*/*.h))
check-po: $(BUILD)/po/$(GETTEXT_PACKAGE).pot
	@diff -u -I '^"POT-Creation-Date: ' $(POT) $< || { \
		echo "$(POT) is out of date: run make pot, and commit it." >&2; exit 1; }
	@grep -l -E '(^|[^[:alnum:]_])(N?C?_|ngettext)\(' $(MARKED_SRC) | LC_ALL=C sort \
		>$(BUILD)/po/marked
	@sed -e 's/\#.*//' po/POTFILES | grep '^src/' | LC_ALL=C sort | \
		diff -u - $(BUILD)/po/marked || { echo "po/POTFILES must list each source that marks" \
		"strings for translation, and no other." >&2; exit 1; }
	@test "$(sort $(LINGUAS))" = "$(sort $(patsubst po/%.po,%,$(wildcard po/*.po)))" || { \
		echo "po/LINGUAS must name the language of each po/LANGUAGE.po, and no other." >&2; \
		exit 1; }
	@for po in $(wildcard po/*.po); do $(MSGFMT) --check --output-file=/dev/null $$po || exit 1; done
	@echo "The translations are up to date, and each compiles."

# GTK reads an icon theme's cache, where it finds one, in place of the theme's folders: install and
# uninstall bring one that's there up to date, as packages do, but leave it alone below DESTDIR,
# whose package does that as it installs.
ICON_THEME = $(DATADIR)/icons/hicolor
# GNOME Shell reads its search providers from the system's data folders alone, not the user's.
SEARCH_PROVIDER = $(DATADIR)/gnome-shell/search-providers/$(APP_ID).search-provider.ini
# D-Bus starts Tailspin with this for that search while it isn't running; it runs the program as
# installed, whose path install writes in, quoted as D-Bus reads it if it needs to be, as for a
# PREFIX with a space, but not else, as Flatpak's export, which splits the line at its spaces,
# would take the quotes for the program's name; and straight into place, as a file left in the
# build folder would be root's after sudo make install.
DBUS_SERVICES = $(DATADIR)/dbus-1/services
DBUS_SERVICE = $(DBUS_SERVICES)/$(APP_ID).service
DBUS_PROGRAM = $(shell program='$(subst ','\'',$(BINDIR))/tailspin'; \
	case "$$program" in (*[!A-Za-z0-9_./+-]*) \
		program="'$$(printf '%s' "$$program" | sed "s/'/'\\\\''/g")'" ;; esac; \
	printf '%s' "$$program")
UPDATE_ICON_CACHE = if [ -z "$(DESTDIR)" ] && [ -f "$(ICON_THEME)/icon-theme.cache" ]; then \
		for tool in gtk4-update-icon-cache gtk-update-icon-cache; do \
			if command -v $$tool >/dev/null; then exec $$tool -q -t -f "$(ICON_THEME)"; fi; \
		done; \
		echo "Couldn't update $(ICON_THEME)/icon-theme.cache: install gtk4-update-icon-cache," \
			"then run it on that folder, or Tailspin's icon may not show." >&2; \
	fi

install: tailspin $(MO) $(DESKTOP) $(METAINFO)
	install -D -m 755 tailspin "$(DESTDIR)$(BINDIR)/tailspin"
	install -D -m 644 $(DESKTOP) "$(DESTDIR)$(DATADIR)/applications/$(APP_ID).desktop"
	install -D -m 644 $(METAINFO) "$(DESTDIR)$(DATADIR)/metainfo/$(APP_ID).metainfo.xml"
	install -D -m 644 data/$(APP_ID).search-provider.ini "$(DESTDIR)$(SEARCH_PROVIDER)"
	install -d "$(DESTDIR)$(DBUS_SERVICES)"
	sed "s|@PROGRAM@|$$(printf '%s' "$(DBUS_PROGRAM)" | sed 's/[\\&|]/\\&/g')|" \
		data/$(APP_ID).service.in >"$(DESTDIR)$(DBUS_SERVICE)"
	chmod 644 "$(DESTDIR)$(DBUS_SERVICE)"
	install -D -m 644 data/icons/hicolor/scalable/apps/$(APP_ID).svg \
		"$(DESTDIR)$(ICON_THEME)/scalable/apps/$(APP_ID).svg"
	install -D -m 644 data/icons/hicolor/symbolic/apps/$(APP_ID)-symbolic.svg \
		"$(DESTDIR)$(ICON_THEME)/symbolic/apps/$(APP_ID)-symbolic.svg"
	for lang in $(LINGUAS); do \
		install -D -m 644 $(BUILD)/locale/$$lang/LC_MESSAGES/$(GETTEXT_PACKAGE).mo \
			"$(DESTDIR)$(LOCALEDIR)/$$lang/LC_MESSAGES/$(GETTEXT_PACKAGE).mo" || exit 1; \
	done
	@$(UPDATE_ICON_CACHE)

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/tailspin" "$(DESTDIR)$(DATADIR)/applications/$(APP_ID).desktop" \
		"$(DESTDIR)$(DATADIR)/metainfo/$(APP_ID).metainfo.xml" "$(DESTDIR)$(SEARCH_PROVIDER)" \
		"$(DESTDIR)$(DBUS_SERVICE)" \
		"$(DESTDIR)$(ICON_THEME)/scalable/apps/$(APP_ID).svg" \
		"$(DESTDIR)$(ICON_THEME)/symbolic/apps/$(APP_ID)-symbolic.svg"
	for lang in $(LINGUAS); do \
		rm -f "$(DESTDIR)$(LOCALEDIR)/$$lang/LC_MESSAGES/$(GETTEXT_PACKAGE).mo"; \
	done
	@$(UPDATE_ICON_CACHE)

# desktop-file-validate must say nothing, as it passes a file it warns of. The desktop file must
# name the program and the icon as installed, the search provider's file the desktop file, the
# D-Bus service file Tailspin's ID and the program as installed, and the metainfo's newest release
# must be this version, which software centres show.
INSTALL_TEST := $(abspath $(BUILD))/install-test
check-install: tailspin
	rm -rf "$(INSTALL_TEST)"
	$(MAKE) --no-print-directory install DESTDIR="$(INSTALL_TEST)"
	cd "$(INSTALL_TEST)" && find . ! -type d | sort
	said="$$(desktop-file-validate "$(INSTALL_TEST)$(DATADIR)/applications/$(APP_ID).desktop" 2>&1)" \
		&& [ -z "$$said" ] || { echo "$$said"; exit 1; }
	appstreamcli validate --no-net --strict "$(INSTALL_TEST)$(DATADIR)/metainfo/$(APP_ID).metainfo.xml"
	test "$$(sed -n 's/^Exec=\([^ ]*\).*/\1/p' \
		"$(INSTALL_TEST)$(DATADIR)/applications/$(APP_ID).desktop" | sort -u)" = tailspin
	grep -qx 'Icon=$(APP_ID)' "$(INSTALL_TEST)$(DATADIR)/applications/$(APP_ID).desktop"
	test -f "$(INSTALL_TEST)$(ICON_THEME)/scalable/apps/$(APP_ID).svg"
	test -f "$(INSTALL_TEST)$(ICON_THEME)/symbolic/apps/$(APP_ID)-symbolic.svg"
	grep -qx 'DesktopId=$(APP_ID).desktop' "$(INSTALL_TEST)$(SEARCH_PROVIDER)"
	grep -Fqx 'Name=$(APP_ID)' "$(INSTALL_TEST)$(DBUS_SERVICE)"
	exec_line="$$(sed -n 's/^Exec=//p' "$(INSTALL_TEST)$(DBUS_SERVICE)")" && \
		eval "set -- $$exec_line" && [ "$$#" = 2 ] && [ "$$1" = "$(BINDIR)/tailspin" ] && \
		[ "$$2" = --gapplication-service ]
	test "$$(sed -n 's/.*<release version="\([^"]*\)".*/\1/p' \
		"$(INSTALL_TEST)$(DATADIR)/metainfo/$(APP_ID).metainfo.xml" | head -n 1)" = "$(VERSION)"
	test "$$("$(INSTALL_TEST)$(BINDIR)/tailspin" --version)" = "Tailspin $(VERSION)"
	for help in --help --help-all; do \
		said="$$("$(INSTALL_TEST)$(BINDIR)/tailspin" $$help)" || exit 1; \
		case "$$said" in (*--screenshot*) echo "tailspin $$help lists --screenshot." >&2; exit 1;; esac; \
	done
	test "$$(LC_ALL=C "$(INSTALL_TEST)$(BINDIR)/tailspin" --screenshot "$(INSTALL_TEST)/shots" 2>&1)" = \
		"Unknown option --screenshot"
	$(MAKE) --no-print-directory uninstall DESTDIR="$(INSTALL_TEST)"
	@left="$$(cd "$(INSTALL_TEST)" && find . ! -type d)"; \
	if [ -n "$$left" ]; then echo "make uninstall left:" $$left >&2; exit 1; fi

# The Flatpak's manifests: the release's, which builds its tagged tarball, and the checkout's, which
# CI builds. Each up to its last module's sources, the checkout's own, must be the same, and the
# release's tarball this version's.
FLATPAK_MANIFEST := packaging/flatpak/$(APP_ID).yml
FLATPAK_LOCAL_MANIFEST := packaging/flatpak/local/$(APP_ID).yml
FLATPAK_TARBALL := https://github.com/horststaley/tailspin/archive/refs/tags/v$(VERSION).tar.gz
BEFORE_SOURCES := awk '{ line[NR] = $$0 } /^    sources:$$/ { last = NR } \
	END { for (i = 1; i <= last; i++) print line[i] }'
check-flatpak:
	@mkdir -p $(BUILD)/flatpak-check
	@$(BEFORE_SOURCES) $(FLATPAK_MANIFEST) >$(BUILD)/flatpak-check/release.yml
	@$(BEFORE_SOURCES) $(FLATPAK_LOCAL_MANIFEST) >$(BUILD)/flatpak-check/local.yml
	@test -s $(BUILD)/flatpak-check/release.yml || { \
		echo "$(FLATPAK_MANIFEST) has no module with sources." >&2; exit 1; }
	@diff -u $(BUILD)/flatpak-check/release.yml $(BUILD)/flatpak-check/local.yml || { \
		echo "$(FLATPAK_LOCAL_MANIFEST) must be $(FLATPAK_MANIFEST) but for its sources." >&2; \
		exit 1; }
	@grep -Fqx '        url: $(FLATPAK_TARBALL)' $(FLATPAK_MANIFEST) || { \
		echo "$(FLATPAK_MANIFEST) must build $(FLATPAK_TARBALL)." >&2; exit 1; }
	@echo "The Flatpak's manifests agree, and the release's builds $(VERSION)."

# Tailspin again, for the tests: it reads its policy from TEST_POLICY, and its translations from
# TEST_LOCALEDIR, and its window, while shown, takes itself for active or not as
# TAILSPIN_TEST_ACTIVE says, 1 or 0, as the window's test needs for notifications, and tells a
# watched device's change once it has lasted 4 seconds, not a minute, or its coming online with no
# traffic to it once that has lasted 20 seconds, not 15 minutes; and it takes itself to run in a
# Flatpak's sandbox, or not, as TAILSPIN_TEST_FLATPAK says, 1 or not. It alone has the
# screenshot mode, --screenshot and its options, which make screenshots, make readme-images and make
# metainfo-screenshots run against the fake tailscaled, and which refuses any other.
$(BUILD)/test-app/ui/policy-file.o: src/ui/policy-file.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GTK_CFLAGS) $(TEST_POLICY_DEFINE) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/test-app/ui/window.o: src/ui/window.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GTK_CFLAGS) -DTS_TEST_ACTIVE_ENV='"TAILSPIN_TEST_ACTIVE"' \
		-DTS_WATCH_HOLD_SECONDS=4 -DTS_WATCH_IDLE_HOLD_SECONDS=20 $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/test-app/ui/translations.o: src/ui/translations.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GTK_CFLAGS) $(TEST_LOCALEDIR_DEFINE) $(CPPFLAGS) $(CFLAGS) -c \
		-o $@ $<

$(BUILD)/test-app/ui/flatpak.o: src/ui/flatpak.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GTK_CFLAGS) $(TEST_FLATPAK_DEFINE) $(CPPFLAGS) $(CFLAGS) -c \
		-o $@ $<

$(BUILD)/test-app/ui/main.o: src/ui/main.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GTK_CFLAGS) -DTS_TEST_SCREENSHOTS $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/test-app/ui/screenshot.o: src/ui/screenshot.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GTK_CFLAGS) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

TEST_APP_OBJ := $(BUILD)/test-app/ui/policy-file.o $(BUILD)/test-app/ui/window.o \
	$(BUILD)/test-app/ui/translations.o $(BUILD)/test-app/ui/flatpak.o \
	$(BUILD)/test-app/ui/main.o $(BUILD)/test-app/ui/screenshot.o
$(TEST_APP_OBJ): $(VERSION_STAMP)
$(BUILD)/test/tailspin: $(filter-out $(TEST_APP_OBJ:$(BUILD)/test-app/%=$(BUILD)/app/%),$(APP_OBJ)) \
		$(TEST_APP_OBJ)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(GTK_LIBS) -lm

$(BUILD)/app/core/%.o: src/core/%.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(CORE_WARNINGS) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/app/ui/%.o: src/ui/%.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GTK_CFLAGS) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

# The tests build the core again with sanitizers.
$(BUILD)/test/core/%.o: src/core/%.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(CORE_WARNINGS) $(CPPFLAGS) $(TEST_CFLAGS) -c -o $@ $<

# The client, the pings, the search, the desktop's search provider, the accounts' labels and
# commands, the pages' keys of their rows, the tray icon, the actions, the mini window's exit node
# picker and the devices watched are tested with GLib alone, and cairo for the icon.
$(BUILD)/test/ui/%.o: src/ui/%.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GIO_CFLAGS) $(TEST_DEFINES) $(CPPFLAGS) $(TEST_CFLAGS) -c -o $@ $<

GLIB_TEST_OBJ := $(BUILD)/test/tests/client_test.o $(BUILD)/test/tests/daemon_test.o \
	$(BUILD)/test/tests/search_test.o $(BUILD)/test/tests/accounts_test.o \
	$(BUILD)/test/tests/row_keys_test.o $(BUILD)/test/tests/tray_test.o \
	$(BUILD)/test/tests/ping_test.o \
	$(BUILD)/test/tests/actions_test.o $(BUILD)/test/tests/policy_test.o \
	$(BUILD)/test/tests/exit_node_menu_test.o $(BUILD)/test/tests/notifier_test.o \
	$(BUILD)/test/tests/bus.o $(BUILD)/test/tests/watcher_test.o \
	$(BUILD)/test/tests/networks_test.o $(BUILD)/test/tests/networkmanager.o \
	$(BUILD)/test/tests/search_provider_test.o $(BUILD)/test/tests/translations_test.o \
	$(BUILD)/test/tests/portal.o $(BUILD)/test/tests/flatpak_test.o
$(GLIB_TEST_OBJ): $(BUILD)/test/tests/%.o: tests/%.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GIO_CFLAGS) $(TEST_DEFINES) $(CPPFLAGS) $(TEST_CFLAGS) -c -o $@ $<

# The window's Taildrop is tested with a stand-in for its window: it builds with GTK's headers
# and links GTK, but the test never starts GTK. A list of 4 files is refused there, not one of
# 2^32 - 1.
FILES_TEST_DEFINES := -DTS_FILES_MAX=4
$(BUILD)/test/ui/files.o: src/ui/files.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GTK_CFLAGS) $(FILES_TEST_DEFINES) $(CPPFLAGS) $(TEST_CFLAGS) -c -o $@ $<

$(BUILD)/test/tests/files_test.o: tests/files_test.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GTK_CFLAGS) $(FILES_TEST_DEFINES) $(CPPFLAGS) $(TEST_CFLAGS) -c -o $@ $<

# The tray test waits out an activation token's time: half a second there, not 5; and its
# menus' item IDs start again from 1 after 200, not after 2^31 - 1.
$(BUILD)/test/ui/tray.o: TEST_DEFINES := -DTS_TRAY_TOKEN_MS=500
$(BUILD)/test/ui/dbusmenu.o: TEST_DEFINES := -DTS_DBUS_MENU_MAX_ID=200
$(BUILD)/test/tests/tray_test.o: TEST_DEFINES := -DTS_TRAY_TOKEN_MS=500 -DTS_DBUS_MENU_MAX_ID=200
# The ping test's pings go a quarter of a second apart, not a second, and give up after a second,
# not 5; and a connection check sends 3 at most, not 10.
PING_TEST_DEFINES := -DTS_PING_INTERVAL_MS=250 -DTS_PING_TIMEOUT_MS=1000 -DTS_CONNECTION_PINGS=3
$(BUILD)/test/ui/ping-run.o: TEST_DEFINES := $(PING_TEST_DEFINES)
$(BUILD)/test/ui/connection-check.o: TEST_DEFINES := $(PING_TEST_DEFINES)
$(BUILD)/test/tests/ping_test.o: TEST_DEFINES := $(PING_TEST_DEFINES)
# The client's test watches tailscaled's event stream again ten times sooner after it fails.
$(BUILD)/test/ui/bus.o: TEST_DEFINES := -DTS_BUS_RETRY_SCALE=10
# The networks' test tries a rule that failed again after 300 ms, not 10 seconds.
NETWORKS_TEST_DEFINES := -DTS_NETWORKS_RETRY_MS=300
$(BUILD)/test/ui/networks.o: TEST_DEFINES := $(NETWORKS_TEST_DEFINES)
$(BUILD)/test/tests/networks_test.o: TEST_DEFINES := $(NETWORKS_TEST_DEFINES)
# The tests read the administrator's policy from TEST_POLICY.
$(BUILD)/test/ui/policy-file.o: TEST_DEFINES := $(TEST_POLICY_DEFINE)
# And the translations test its translations from TEST_LOCALEDIR.
$(BUILD)/test/ui/translations.o: TEST_DEFINES := $(TEST_LOCALEDIR_DEFINE)
$(BUILD)/test/tests/translations_test.o: TEST_DEFINES := $(TEST_LOCALEDIR_DEFINE)
# Whether they run in a Flatpak's sandbox, as TAILSPIN_TEST_FLATPAK says.
$(BUILD)/test/ui/flatpak.o: TEST_DEFINES := $(TEST_FLATPAK_DEFINE)

$(BUILD)/test/tests/%.o: tests/%.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(CPPFLAGS) $(TEST_CFLAGS) -c -o $@ $<

# The unit test makes allocations fail one at a time, to check that reads fail when memory runs
# out, snprintf fail, as C lets it, and strerror speak another charset than UTF-8: it's linked
# with these wrapped, and its wrappers pass them on to the C library's.
UNIT_WRAP := -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=strdup,--wrap=strndup \
	-Wl,--wrap=snprintf,--wrap=strerror
$(BUILD)/test/unit: $(BUILD)/test/tests/unit.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) $(UNIT_WRAP) -o $@ $^

# The integration test makes the network check's cancel come at one moment: it's linked with poll
# wrapped, and its wrapper passes it on to the C library's.
$(BUILD)/test/integration: $(BUILD)/test/tests/integration.o $(BUILD)/test/tests/fake.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -Wl,--wrap=poll -o $@ $^

$(BUILD)/test/client: $(BUILD)/test/tests/client_test.o $(BUILD)/test/tests/fake.o \
		$(BUILD)/test/ui/client.o $(BUILD)/test/ui/bus.o $(BUILD)/test/ui/settings.o \
		$(BUILD)/test/ui/flatpak.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

# The client again, saving as on a file system without O_TMPFILE or hard links, and as on one
# that can't refuse a rename's replacing a file either, so that the saves' other paths run too.
$(BUILD)/test/ui-fallback/client.o: src/ui/client.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GIO_CFLAGS) -DTS_SAVE_FALLBACK=1 $(CPPFLAGS) $(TEST_CFLAGS) -c -o $@ $<

$(BUILD)/test/ui-rename/client.o: src/ui/client.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GIO_CFLAGS) -DTS_SAVE_FALLBACK=2 $(CPPFLAGS) $(TEST_CFLAGS) -c -o $@ $<

$(BUILD)/test/client-fallback: $(BUILD)/test/tests/client_test.o $(BUILD)/test/tests/fake.o \
		$(BUILD)/test/ui-fallback/client.o $(BUILD)/test/ui/bus.o $(BUILD)/test/ui/settings.o \
		$(BUILD)/test/ui/flatpak.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/client-rename: $(BUILD)/test/tests/client_test.o $(BUILD)/test/tests/fake.o \
		$(BUILD)/test/ui-rename/client.o $(BUILD)/test/ui/bus.o $(BUILD)/test/ui/settings.o \
		$(BUILD)/test/ui/flatpak.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/files: $(BUILD)/test/tests/files_test.o $(BUILD)/test/tests/fake.o \
		$(BUILD)/test/ui/files.o $(BUILD)/test/ui/client.o $(BUILD)/test/ui/settings.o \
		$(BUILD)/test/ui/policy-file.o $(BUILD)/test/ui/flatpak.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GTK_LIBS)

$(BUILD)/test/search: $(BUILD)/test/tests/search_test.o $(BUILD)/test/ui/search.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

# The desktop's search provider, on a bus of the test's own, where the test stands in for GNOME
# Shell, searching what it reads from the fake.
$(BUILD)/test/search-provider: $(BUILD)/test/tests/search_provider_test.o \
		$(BUILD)/test/tests/fake.o $(BUILD)/test/tests/bus.o $(BUILD)/test/ui/search-provider.o \
		$(BUILD)/test/ui/search.o $(BUILD)/test/ui/client.o $(BUILD)/test/ui/settings.o \
		$(BUILD)/test/ui/flatpak.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/accounts: $(BUILD)/test/tests/accounts_test.o $(BUILD)/test/ui/accounts.o
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/row-keys: $(BUILD)/test/tests/row_keys_test.o $(BUILD)/test/ui/row-keys.o
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/tray: $(BUILD)/test/tests/tray_test.o $(BUILD)/test/tests/bus.o \
		$(BUILD)/test/ui/dbusmenu.o $(BUILD)/test/ui/tray.o $(BUILD)/test/ui/tray-icon.o \
		$(BUILD)/test/ui/tray-status.o $(BUILD)/test/ui/accounts.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS) $(CAIRO_LIBS)

$(BUILD)/test/exit-node-menu: $(BUILD)/test/tests/exit_node_menu_test.o \
		$(BUILD)/test/ui/exit-node-menu.o $(BUILD)/test/ui/accounts.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/actions: $(BUILD)/test/tests/actions_test.o $(BUILD)/test/tests/fake.o \
		$(BUILD)/test/tests/bus.o $(BUILD)/test/tests/portal.o $(BUILD)/test/ui/actions.o \
		$(BUILD)/test/ui/command-line.o $(BUILD)/test/ui/client.o $(BUILD)/test/ui/accounts.o \
		$(BUILD)/test/ui/search.o $(BUILD)/test/ui/policy-file.o $(BUILD)/test/ui/notifier.o \
		$(BUILD)/test/ui/flatpak.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/notifier: $(BUILD)/test/tests/notifier_test.o $(BUILD)/test/tests/bus.o \
		$(BUILD)/test/tests/portal.o $(BUILD)/test/ui/notifier.o
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

# Tailspin in a Flatpak's sandbox, which the test stands in for as TAILSPIN_TEST_FLATPAK says.
$(BUILD)/test/flatpak: $(BUILD)/test/tests/flatpak_test.o $(BUILD)/test/ui/flatpak.o
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/watcher: $(BUILD)/test/tests/watcher_test.o $(BUILD)/test/ui/watcher.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

# Exit node by network, with a stand-in for NetworkManager on the test's own bus.
$(BUILD)/test/networks: $(BUILD)/test/tests/networks_test.o $(BUILD)/test/tests/networkmanager.o \
		$(BUILD)/test/tests/bus.o $(BUILD)/test/tests/fake.o $(BUILD)/test/ui/networks.o \
		$(BUILD)/test/ui/actions.o \
		$(BUILD)/test/ui/client.o $(BUILD)/test/ui/settings.o $(BUILD)/test/ui/accounts.o \
		$(BUILD)/test/ui/search.o $(BUILD)/test/ui/policy-file.o $(BUILD)/test/ui/flatpak.o \
		$(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/policy: $(BUILD)/test/tests/policy_test.o $(BUILD)/test/ui/policy-file.o \
		$(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

# The translations test's own, of a language that's none: what the fake locale reads.
$(TEST_LOCALEDIR)/xx/LC_MESSAGES/$(GETTEXT_PACKAGE).mo: tests/xx.po
	@mkdir -p $(@D)
	$(MSGFMT) --check --output-file=$@ $<

$(BUILD)/test/translations: $(BUILD)/test/tests/translations_test.o $(BUILD)/test/ui/translations.o
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/daemon: $(BUILD)/test/tests/daemon_test.o $(BUILD)/test/ui/client.o \
		$(BUILD)/test/ui/flatpak.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/ping: $(BUILD)/test/tests/ping_test.o $(BUILD)/test/tests/fake.o \
		$(BUILD)/test/ui/ping-run.o $(BUILD)/test/ui/connection-check.o $(BUILD)/test/ui/client.o \
		$(BUILD)/test/ui/flatpak.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

# The window's test stands in for the desktop's notification server with this.
$(BUILD)/test/notifications: tests/notifications.c
	@mkdir -p $(@D)
	$(CC) $(STD) $(WARNINGS) $(GIO_CFLAGS) $(CPPFLAGS) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $< \
		$(GIO_LIBS)

# And for NetworkManager with this.
$(BUILD)/test/networkmanager: tests/networkmanager_main.c tests/networkmanager.c tests/networkmanager.h \
		tests/bus.c tests/bus.h
	@mkdir -p $(@D)
	$(CC) $(STD) $(WARNINGS) $(GIO_CFLAGS) $(CPPFLAGS) $(TEST_CFLAGS) $(LDFLAGS) -o $@ \
		tests/networkmanager_main.c tests/networkmanager.c tests/bus.c $(GIO_LIBS)

# check builds the test against a real tailscaled too, and the window test's stand-ins for the
# desktop's notification server and NetworkManager, but only check-daemon and check-window use them.
# Every source, read without being built, and without _FORTIFY_SOURCE: an implicit declaration
# the app's optimized build would let through is refused, in CI's check too; main.c twice, as the
# tests' build has it too.
declarations:
	@for f in $(CORE_SRC) $(UI_SRC); do \
		$(CC) $(STD) $(WARNINGS) $(GTK_CFLAGS) -U_FORTIFY_SOURCE -fsyntax-only $$f || exit 1; \
	done
	@$(CC) $(STD) $(WARNINGS) $(GTK_CFLAGS) -DTS_TEST_SCREENSHOTS -U_FORTIFY_SOURCE -fsyntax-only \
		src/ui/main.c

check: declarations tailspin $(BUILD)/test/tailspin $(BUILD)/test/unit $(BUILD)/test/integration \
		$(BUILD)/test/client $(BUILD)/test/client-fallback $(BUILD)/test/client-rename \
		$(BUILD)/test/files $(BUILD)/test/search $(BUILD)/test/search-provider \
		$(BUILD)/test/accounts $(BUILD)/test/row-keys $(BUILD)/test/tray \
		$(BUILD)/test/actions $(BUILD)/test/policy $(BUILD)/test/exit-node-menu $(BUILD)/test/daemon \
		$(BUILD)/test/ping $(BUILD)/test/notifications $(BUILD)/test/notifier $(BUILD)/test/watcher \
		$(BUILD)/test/networks $(BUILD)/test/networkmanager $(BUILD)/test/translations \
		$(BUILD)/test/flatpak $(TEST_LOCALEDIR)/xx/LC_MESSAGES/$(GETTEXT_PACKAGE).mo
	$(BUILD)/test/unit tests/fixtures
	$(BUILD)/test/integration $(PYTHON) $(FAKE)
	$(BUILD)/test/client $(PYTHON) $(FAKE)
	$(BUILD)/test/client-fallback $(PYTHON) $(FAKE)
	$(BUILD)/test/client-rename $(PYTHON) $(FAKE)
	$(BUILD)/test/files $(PYTHON) $(FAKE)
	$(BUILD)/test/ping $(PYTHON) $(FAKE)
	$(BUILD)/test/search
	$(BUILD)/test/search-provider $(PYTHON) $(FAKE) tests/dbus.conf \
		data/$(APP_ID).search-provider.ini
	$(BUILD)/test/accounts
	$(BUILD)/test/row-keys
	$(BUILD)/test/tray tests/dbus.conf
	$(BUILD)/test/notifier tests/dbus.conf
	$(BUILD)/test/policy
	$(BUILD)/test/exit-node-menu tests/fixtures
	$(BUILD)/test/watcher tests/fixtures
	$(BUILD)/test/actions $(PYTHON) $(FAKE) tests/dbus.conf $(BUILD)/test/tailspin \
		data/io.github.horststaley.Tailspin.desktop
	$(BUILD)/test/networks $(PYTHON) $(FAKE) tests/dbus.conf
	$(BUILD)/test/translations $(BUILD)/test/tailspin
	$(BUILD)/test/flatpak
	$(PYTHON) tests/compare_screenshots_test.py

check-daemon: $(BUILD)/test/daemon
	$(BUILD)/test/daemon $(TAILSCALED)

screenshots: $(BUILD)/test/tailspin
	$(PYTHON) tests/screenshots.py $(BUILD)/test/tailspin "$(SCREENSHOTS)" "$(TEST_POLICY)"

readme-images: $(BUILD)/test/tailspin
	$(PYTHON) tests/readme_images.py $(BUILD)/test/tailspin docs/images "$(TEST_POLICY)"

metainfo-screenshots: $(BUILD)/test/tailspin
	$(PYTHON) tests/metainfo_screenshots.py $(BUILD)/test/tailspin docs/screenshots "$(TEST_POLICY)" \
		"$(ADWAITA_FONTS)"

check-window: $(BUILD)/test/tailspin $(BUILD)/test/notifications $(BUILD)/test/networkmanager
	$(PYTHON) tests/window_test.py $(BUILD)/test/tailspin tests/dbus.conf \
		$(BUILD)/test/notifications $(BUILD)/test/networkmanager "$(TEST_POLICY)"

check-menu: $(BUILD)/test/tailspin
	$(PYTHON) tests/menu_test.py $(BUILD)/test/tailspin tests/dbus.conf \
		"$(shell $(PKG_CONFIG) --modversion gtk4)"

clean:
	rm -rf $(BUILD) tailspin

-include $(APP_OBJ:.o=.d) $(TEST_CORE_OBJ:.o=.d) $(wildcard $(BUILD)/test/tests/*.d) \
	$(wildcard $(BUILD)/test/ui/*.d) $(wildcard $(BUILD)/test/ui-fallback/*.d) \
	$(wildcard $(BUILD)/test/ui-rename/*.d) $(wildcard $(BUILD)/test-app/ui/*.d)
