# Tailspin: an unofficial graphical interface for the Tailscale daemon.
#
#   make              builds ./tailspin
#   make check        builds everything and runs the tests against a fake tailscaled
#   make check-daemon TAILSCALED=unix:PATH
#                     runs the tests against a real tailscaled that has never logged in:
#                     a throwaway one, as CI starts, never this machine's own
#   make screenshots  saves the window's pages as PNG files in build/screenshots, or in
#                     SCREENSHOTS=FOLDER, against the fake tailscaled; it needs an X display,
#                     such as Xvfb's. Like the actions' test, it runs build/test/tailspin, which
#                     reads the administrator's policy from build/test/policy.ini, not /etc
#   make readme-images
#                     saves the pictures README.md shows in docs/images, in the light style and
#                     the dark one, against the fake tailscaled, with build/test/tailspin too;
#                     it needs an X display, such as Xvfb's
#   make check-window closes the window while an action is under way, and checks the
#                     notification that says why one failed then, and those that tell of
#                     changes while no window is active, or files while the mini one is, and
#                     that the window, closed into the tray, shows again for This Device, which
#                     copies the address once it has the focus, and when an action from the
#                     tray's menu fails, against the fake tailscaled, with
#                     build/test/tailspin too; it needs an X display that no window manager
#                     runs on, such as Xvfb's, and dbus-daemon
#   make clean        removes what the build made

CC ?= cc
PKG_CONFIG ?= pkg-config
PYTHON ?= python3
CFLAGS ?= -O2 -g

BUILD := build
SCREENSHOTS ?= $(BUILD)/screenshots

# -Werror=implicit-function-declaration: a function a header leaves out under COMMON's feature
# macros is an error, as in GCC 14, not a pointer cut to an int.
WARNINGS := -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes \
	-Werror=implicit-function-declaration
CORE_WARNINGS := $(WARNINGS) -Wconversion -Wsign-conversion
# _FILE_OFFSET_BITS: files of 2 GiB and more, on 32-bit systems too.
STD := -std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64 -Isrc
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
APP_OBJ := $(CORE_SRC:src/%.c=$(BUILD)/app/%.o) $(UI_SRC:src/%.c=$(BUILD)/app/%.o)
TEST_CORE_OBJ := $(CORE_SRC:src/%.c=$(BUILD)/test/%.o)
FAKE := tests/fake_tailscaled.py
# The tests' Tailspin, and the tests, read the administrator's policy here, never under /etc.
TEST_POLICY := $(abspath $(BUILD))/test/policy.ini
TEST_POLICY_DEFINE := -DTS_POLICY_FILE='"$(TEST_POLICY)"'

.PHONY: all check declarations check-daemon screenshots readme-images check-window clean

all: tailspin

tailspin: $(APP_OBJ)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(GTK_LIBS) -lm

# Tailspin again, for the tests: it reads its policy from TEST_POLICY, and its window, while shown,
# takes itself for active or not as TAILSPIN_TEST_ACTIVE says, 1 or 0, as the window's test needs
# for notifications.
$(BUILD)/test-app/ui/policy-file.o: src/ui/policy-file.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GTK_CFLAGS) $(TEST_POLICY_DEFINE) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/test-app/ui/window.o: src/ui/window.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GTK_CFLAGS) -DTS_TEST_ACTIVE_ENV='"TAILSPIN_TEST_ACTIVE"' \
		$(CPPFLAGS) $(CFLAGS) -c -o $@ $<

TEST_APP_OBJ := $(BUILD)/test-app/ui/policy-file.o $(BUILD)/test-app/ui/window.o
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

# The client, the pings, the search, the accounts' labels and commands, the tray icon, the actions
# and the mini window's exit node picker are tested with GLib alone, and cairo for the icon.
$(BUILD)/test/ui/%.o: src/ui/%.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GIO_CFLAGS) $(TEST_DEFINES) $(CPPFLAGS) $(TEST_CFLAGS) -c -o $@ $<

GLIB_TEST_OBJ := $(BUILD)/test/tests/client_test.o $(BUILD)/test/tests/daemon_test.o \
	$(BUILD)/test/tests/search_test.o $(BUILD)/test/tests/accounts_test.o \
	$(BUILD)/test/tests/tray_test.o $(BUILD)/test/tests/ping_test.o \
	$(BUILD)/test/tests/actions_test.o $(BUILD)/test/tests/policy_test.o \
	$(BUILD)/test/tests/exit_node_menu_test.o $(BUILD)/test/tests/notifier_test.o
$(GLIB_TEST_OBJ): $(BUILD)/test/tests/%.o: tests/%.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GIO_CFLAGS) $(TEST_DEFINES) $(CPPFLAGS) $(TEST_CFLAGS) -c -o $@ $<

# The window's Taildrop is tested with a stand-in for its window: it builds with GTK's headers
# and links GTK, but the test never starts GTK.
$(BUILD)/test/ui/files.o: src/ui/files.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GTK_CFLAGS) $(CPPFLAGS) $(TEST_CFLAGS) -c -o $@ $<

$(BUILD)/test/tests/files_test.o: tests/files_test.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(GTK_CFLAGS) $(CPPFLAGS) $(TEST_CFLAGS) -c -o $@ $<

# The tray test waits out an activation token's time: half a second there, not 5; and its
# menus' item IDs start again from 1 after 200, not after 2^31 - 1.
$(BUILD)/test/ui/tray.o: TEST_DEFINES := -DTS_TRAY_TOKEN_MS=500
$(BUILD)/test/ui/dbusmenu.o: TEST_DEFINES := -DTS_DBUS_MENU_MAX_ID=200
$(BUILD)/test/tests/tray_test.o: TEST_DEFINES := -DTS_TRAY_TOKEN_MS=500 -DTS_DBUS_MENU_MAX_ID=200
# The ping test's pings go a quarter of a second apart, not a second, and give up after a second,
# not 5.
PING_TEST_DEFINES := -DTS_PING_INTERVAL_MS=250 -DTS_PING_TIMEOUT_MS=1000
$(BUILD)/test/ui/ping-run.o: TEST_DEFINES := $(PING_TEST_DEFINES)
$(BUILD)/test/tests/ping_test.o: TEST_DEFINES := $(PING_TEST_DEFINES)
# The tests read the administrator's policy from TEST_POLICY.
$(BUILD)/test/ui/policy-file.o: TEST_DEFINES := $(TEST_POLICY_DEFINE)

$(BUILD)/test/tests/%.o: tests/%.c
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(WARNINGS) $(CPPFLAGS) $(TEST_CFLAGS) -c -o $@ $<

$(BUILD)/test/unit: $(BUILD)/test/tests/unit.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^

$(BUILD)/test/integration: $(BUILD)/test/tests/integration.o $(BUILD)/test/tests/fake.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^

$(BUILD)/test/client: $(BUILD)/test/tests/client_test.o $(BUILD)/test/tests/fake.o \
		$(BUILD)/test/ui/client.o $(BUILD)/test/ui/settings.o $(TEST_CORE_OBJ)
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
		$(BUILD)/test/ui-fallback/client.o $(BUILD)/test/ui/settings.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/client-rename: $(BUILD)/test/tests/client_test.o $(BUILD)/test/tests/fake.o \
		$(BUILD)/test/ui-rename/client.o $(BUILD)/test/ui/settings.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/files: $(BUILD)/test/tests/files_test.o $(BUILD)/test/tests/fake.o \
		$(BUILD)/test/ui/files.o $(BUILD)/test/ui/client.o $(BUILD)/test/ui/settings.o \
		$(BUILD)/test/ui/policy-file.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GTK_LIBS)

$(BUILD)/test/search: $(BUILD)/test/tests/search_test.o $(BUILD)/test/ui/search.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/accounts: $(BUILD)/test/tests/accounts_test.o $(BUILD)/test/ui/accounts.o
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/tray: $(BUILD)/test/tests/tray_test.o $(BUILD)/test/ui/dbusmenu.o \
		$(BUILD)/test/ui/tray.o $(BUILD)/test/ui/tray-icon.o $(BUILD)/test/ui/tray-status.o \
		$(BUILD)/test/ui/accounts.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS) $(CAIRO_LIBS)

$(BUILD)/test/exit-node-menu: $(BUILD)/test/tests/exit_node_menu_test.o \
		$(BUILD)/test/ui/exit-node-menu.o $(BUILD)/test/ui/accounts.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/actions: $(BUILD)/test/tests/actions_test.o $(BUILD)/test/tests/fake.o \
		$(BUILD)/test/ui/actions.o $(BUILD)/test/ui/command-line.o $(BUILD)/test/ui/client.o \
		$(BUILD)/test/ui/accounts.o $(BUILD)/test/ui/search.o $(BUILD)/test/ui/policy-file.o \
		$(BUILD)/test/ui/notifier.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/notifier: $(BUILD)/test/tests/notifier_test.o $(BUILD)/test/ui/notifier.o
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/policy: $(BUILD)/test/tests/policy_test.o $(BUILD)/test/ui/policy-file.o \
		$(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/daemon: $(BUILD)/test/tests/daemon_test.o $(BUILD)/test/ui/client.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

$(BUILD)/test/ping: $(BUILD)/test/tests/ping_test.o $(BUILD)/test/tests/fake.o \
		$(BUILD)/test/ui/ping-run.o $(BUILD)/test/ui/client.o $(TEST_CORE_OBJ)
	$(CC) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $^ $(GIO_LIBS)

# The window's test stands in for the desktop's notification server with this.
$(BUILD)/test/notifications: tests/notifications.c
	@mkdir -p $(@D)
	$(CC) $(STD) $(WARNINGS) $(GIO_CFLAGS) $(CPPFLAGS) $(TEST_CFLAGS) $(LDFLAGS) -o $@ $< \
		$(GIO_LIBS)

# check builds the test against a real tailscaled too, and the window test's stand-in for the
# desktop's notification server, but only check-daemon and check-window use them.
# Every source, read without being built, and without _FORTIFY_SOURCE: an implicit declaration
# the app's optimized build would let through is refused, in CI's check too.
declarations:
	@for f in $(CORE_SRC) $(UI_SRC); do \
		$(CC) $(STD) $(WARNINGS) $(GTK_CFLAGS) -U_FORTIFY_SOURCE -fsyntax-only $$f || exit 1; \
	done

check: declarations tailspin $(BUILD)/test/tailspin $(BUILD)/test/unit $(BUILD)/test/integration \
		$(BUILD)/test/client $(BUILD)/test/client-fallback $(BUILD)/test/client-rename \
		$(BUILD)/test/files $(BUILD)/test/search $(BUILD)/test/accounts $(BUILD)/test/tray \
		$(BUILD)/test/actions $(BUILD)/test/policy $(BUILD)/test/exit-node-menu $(BUILD)/test/daemon \
		$(BUILD)/test/ping $(BUILD)/test/notifications $(BUILD)/test/notifier
	$(BUILD)/test/unit tests/fixtures
	$(BUILD)/test/integration $(PYTHON) $(FAKE)
	$(BUILD)/test/client $(PYTHON) $(FAKE)
	$(BUILD)/test/client-fallback $(PYTHON) $(FAKE)
	$(BUILD)/test/client-rename $(PYTHON) $(FAKE)
	$(BUILD)/test/files $(PYTHON) $(FAKE)
	$(BUILD)/test/ping $(PYTHON) $(FAKE)
	$(BUILD)/test/search
	$(BUILD)/test/accounts
	$(BUILD)/test/tray tests/dbus.conf
	$(BUILD)/test/notifier tests/dbus.conf
	$(BUILD)/test/policy
	$(BUILD)/test/exit-node-menu tests/fixtures
	$(BUILD)/test/actions $(PYTHON) $(FAKE) tests/dbus.conf $(BUILD)/test/tailspin \
		data/io.github.horststaley.Tailspin.desktop

check-daemon: $(BUILD)/test/daemon
	$(BUILD)/test/daemon $(TAILSCALED)

screenshots: $(BUILD)/test/tailspin
	$(PYTHON) tests/screenshots.py $(BUILD)/test/tailspin "$(SCREENSHOTS)" "$(TEST_POLICY)"

readme-images: $(BUILD)/test/tailspin
	$(PYTHON) tests/readme_images.py $(BUILD)/test/tailspin docs/images "$(TEST_POLICY)"

check-window: $(BUILD)/test/tailspin $(BUILD)/test/notifications
	$(PYTHON) tests/window_test.py $(BUILD)/test/tailspin tests/dbus.conf \
		$(BUILD)/test/notifications "$(TEST_POLICY)"

clean:
	rm -rf $(BUILD) tailspin

-include $(APP_OBJ:.o=.d) $(TEST_CORE_OBJ:.o=.d) $(wildcard $(BUILD)/test/tests/*.d) \
	$(wildcard $(BUILD)/test/ui/*.d) $(wildcard $(BUILD)/test/ui-fallback/*.d) \
	$(wildcard $(BUILD)/test/ui-rename/*.d) $(wildcard $(BUILD)/test-app/ui/*.d)
