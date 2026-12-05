#!/usr/bin/env python3
"""Tests that a second click or tap on the window's menu button closes the main menu, as a click
elsewhere in the window, a click outside it and Escape do, and a click on its arrow doesn't, and
that no way of closing it leaves the pointer and the keyboard held, so that the screen takes input
again.

Run as `menu_test.py TAILSPIN DBUS_CONFIG GTK_VERSION` with an X display that no window manager
runs on, such as CI's Xvfb, with GLX. It runs Tailspin twice with its window against
tests/fake_tailscaled.py, never a real tailscaled, on a D-Bus daemon of its own started with
DBUS_CONFIG, and clicks and types through the X server's XTest extension, as a mouse, a touchpad's
tap and a keyboard would:

- once with GL failing part way, as Mesa's does with no driver to use: GTK before 4.16 then opens
  its X11 display twice over, and never takes a press for one outside a popover, which stayed open,
  holding the pointer and the keyboard, till Escape (GTK's issue 6840). Tailspin must say, with
  GTK_VERSION before 4.16, that it closes popovers itself;
- once with GL as it is, where GTK closes them, and Tailspin mustn't.

It fails if the menu doesn't open or close as it should, stays open or opens again a moment after
it closed, closes on a click on its arrow, leaves the pointer or the keyboard held, or Tailspin
exits, loses its window, or logs a GLib warning or critical.
"""

import ctypes
import os
import subprocess
import sys
import tempfile
import time

from screenshots import ENVIRONMENT, FAKE, GLIB_PROBLEM
from window_test import STATUS, X11, Failed, _WindowAttributes, requests_made, wait_until

# Tray icon off, so that closing the window ends Tailspin.
SETTINGS = "[General]\nTrayIcon=false\nRefreshSeconds=60\n"
# The window's size with no window manager, at the screen's top left corner; its sidebar's header
# bar's menu button, its last, 21 pixels in from the sidebar's 270-pixel width, 0.3 of the
# window's; a spot of the window away from it, the page's title; and one outside the window.
WINDOW_SIZE = (900, 640)
MENU_BUTTON = (249, 28)
IN_WINDOW = (600, 94)
OUTSIDE = (1000, 700)
# The menu's arrow, which points up at the button from the middle of the popover's top: this far
# down from the top of the popover's window, past the margin its shadow takes.
ARROW_DOWN = 28
# A menu's popover is a window of its own, bigger than this, which a tooltip isn't.
MENU_MIN_SIZE = 150
# How long a click holds the button down, and a touchpad's tap, which presses and lets go at once.
CLICK_SECONDS = 0.08
TAP_SECONDS = 0
# How long a closed menu must stay closed; and how long an opened one has to take its grabs.
CLOSED_SECONDS = 0.5
GRAB_SECONDS = 0.5
TIMEOUT_SECONDS = 20
# What Tailspin says, as a debug message, once it closes popovers itself.
FIXED = "made two seats on X11: Tailspin closes popovers on presses outside them"
# GL failing part way: Mesa's GLX finds no driver, once GTK has chosen a visual by it.
GL_FAILING = {"LIBGL_ALWAYS_SOFTWARE": "1", "GALLIUM_DRIVER": "none"}


class Input(X11):
    """X11's connection, with the mouse and the keyboard of XTest, and the X server's grabs."""

    ALREADY_GRABBED = 1
    GRAB_MODE_ASYNC = 1

    def __init__(self):
        super().__init__()
        lib, display = self._lib, ctypes.c_void_p
        self._xtest = ctypes.CDLL("libXtst.so.6")
        self._xtest.XTestFakeMotionEvent.argtypes = [display, ctypes.c_int, ctypes.c_int,
                                                     ctypes.c_int, ctypes.c_ulong]
        self._xtest.XTestFakeButtonEvent.argtypes = [display, ctypes.c_uint, ctypes.c_int,
                                                     ctypes.c_ulong]
        self._xtest.XTestFakeKeyEvent.argtypes = [display, ctypes.c_uint, ctypes.c_int,
                                                  ctypes.c_ulong]
        lib.XStringToKeysym.restype = ctypes.c_ulong
        lib.XStringToKeysym.argtypes = [ctypes.c_char_p]
        lib.XKeysymToKeycode.restype = ctypes.c_ubyte
        lib.XKeysymToKeycode.argtypes = [display, ctypes.c_ulong]
        lib.XGrabPointer.argtypes = [display, ctypes.c_ulong, ctypes.c_int, ctypes.c_uint,
                                     ctypes.c_int, ctypes.c_int, ctypes.c_ulong, ctypes.c_ulong,
                                     ctypes.c_ulong]
        lib.XUngrabPointer.argtypes = [display, ctypes.c_ulong]
        lib.XGrabKeyboard.argtypes = [display, ctypes.c_ulong, ctypes.c_int, ctypes.c_int,
                                      ctypes.c_int, ctypes.c_ulong]
        lib.XUngrabKeyboard.argtypes = [display, ctypes.c_ulong]
        lib.XGetWindowAttributes.argtypes = [display, ctypes.c_ulong,
                                             ctypes.POINTER(_WindowAttributes)]

    def click(self, point, seconds=CLICK_SECONDS):
        """Moves the pointer to point and clicks there, holding the button down for seconds."""
        self._xtest.XTestFakeMotionEvent(self._display, -1, point[0], point[1], 0)
        self._lib.XSync(self._display, False)
        time.sleep(0.05)
        self._xtest.XTestFakeButtonEvent(self._display, 1, True, 0)
        self._lib.XSync(self._display, False)
        time.sleep(seconds)
        self._xtest.XTestFakeButtonEvent(self._display, 1, False, 0)
        self._lib.XSync(self._display, False)

    def key(self, name):
        """Presses the key named name, as X names its keysym, and lets it go."""
        code = self._lib.XKeysymToKeycode(self._display,
                                          self._lib.XStringToKeysym(name.encode("ascii")))
        for down in (True, False):
            self._xtest.XTestFakeKeyEvent(self._display, code, down, 0)
            self._lib.XSync(self._display, False)
            time.sleep(0.05)

    def held(self):
        """Whether another client holds the pointer or the keyboard: the test can't grab it."""
        pointer = self._lib.XGrabPointer(self._display, self._root, False, 0, self.GRAB_MODE_ASYNC,
                                         self.GRAB_MODE_ASYNC, 0, 0, 0)
        if pointer != self.ALREADY_GRABBED:
            self._lib.XUngrabPointer(self._display, 0)
        keyboard = self._lib.XGrabKeyboard(self._display, self._root, False, self.GRAB_MODE_ASYNC,
                                           self.GRAB_MODE_ASYNC, 0)
        if keyboard != self.ALREADY_GRABBED:
            self._lib.XUngrabKeyboard(self._display, 0)
        self._lib.XSync(self._display, False)
        return pointer == self.ALREADY_GRABBED or keyboard == self.ALREADY_GRABBED

    def geometry(self, window):
        """The window's place and size, as (x, y, width, height)."""
        attributes = _WindowAttributes()
        self._lib.XGetWindowAttributes(self._display, window, ctypes.byref(attributes))
        return attributes.x, attributes.y, attributes.width, attributes.height

    def menu(self):
        """The place and size of the menu's popover that shows, as (x, y, width, height), or None:
        a window the X server shows unmanaged, bigger than a tooltip."""
        root, parent = ctypes.c_ulong(), ctypes.c_ulong()
        children, n = ctypes.POINTER(ctypes.c_ulong)(), ctypes.c_uint()
        if not self._lib.XQueryTree(self._display, self._root, ctypes.byref(root),
                                    ctypes.byref(parent), ctypes.byref(children), ctypes.byref(n)):
            return None
        try:
            found = [children[i] for i in range(n.value)]
        finally:
            if children:
                self._lib.XFree(children)
        for window in found:
            attributes = _WindowAttributes()
            if (self._lib.XGetWindowAttributes(self._display, window, ctypes.byref(attributes))
                    and attributes.map_state == self.IS_VIEWABLE and attributes.override_redirect
                    and attributes.width > MENU_MIN_SIZE and attributes.height > MENU_MIN_SIZE):
                return attributes.x, attributes.y, attributes.width, attributes.height
        return None

    def menu_open(self):
        """Whether a menu's popover shows."""
        return self.menu() is not None


def opened(x, what):
    """Waits for the menu to open, after what; then checks it holds the pointer and the keyboard,
    as it does. Not while it opens: GDK maps the popover, then grabs the pointer, then the
    keyboard, and a grab of the test's own between the two would have GDK give up the pointer and
    hide the popover."""
    wait_until("the main menu to open, after " + what, x.menu_open, TIMEOUT_SECONDS)
    time.sleep(GRAB_SECONDS)
    if not x.menu_open() or not x.held():
        raise Failed("the main menu didn't stay open holding the pointer and the keyboard, after "
                     + what)


def closed(x, what):
    """Waits for the menu to close, after what; then checks, a moment on, that it stayed closed,
    as a second click must not open it again, and let the pointer and the keyboard go. Only then:
    the test's own grabs, which tell whether they're held, made GTK miss the next tap when they
    came as the menu closed."""
    wait_until("the main menu to close, after " + what, lambda: not x.menu_open(),
               TIMEOUT_SECONDS)
    time.sleep(CLOSED_SECONDS)
    if x.menu_open() or x.held():
        raise Failed("the main menu opened again, or held the pointer or the keyboard, a moment "
                     "after " + what + " closed it")


def status_reads(address):
    """How many status reads the fake has had."""
    return [(r["method"], r["path"]) for r in requests_made(address)].count(STATUS)


def check(x, pid, address, reads):
    """Opens the main menu and closes it in each way, as the test's docstring says, once the window
    shows the devices, after a status read past the reads before it started."""
    wait_until("Tailspin's window", lambda: any(x.shown(w) for w in x.windows(pid)),
               TIMEOUT_SECONDS)
    wait_until("Tailspin to read tailscaled's state", lambda: status_reads(address) > reads,
               TIMEOUT_SECONDS)
    time.sleep(1)  # for the window to show what it read
    window = next(w for w in x.windows(pid) if x.shown(w))
    if x.geometry(window) != (0, 0) + WINDOW_SIZE:
        raise Failed("the window is at %r, not at the screen's corner with size %r: is a window "
                     "manager running?" % (x.geometry(window), WINDOW_SIZE))
    x.click(MENU_BUTTON)
    opened(x, "a click on the menu button")
    x.click(MENU_BUTTON)
    closed(x, "a second click on the menu button")
    x.click(MENU_BUTTON, TAP_SECONDS)
    opened(x, "a tap on the menu button")
    x.click(MENU_BUTTON, TAP_SECONDS)
    closed(x, "a second tap on the menu button")
    x.click(MENU_BUTTON)
    opened(x, "a click on the menu button")
    x.click(IN_WINDOW)
    closed(x, "a click elsewhere in the window")
    x.click(MENU_BUTTON)
    opened(x, "a click on the menu button")
    menu_x, menu_y, menu_width, _ = x.menu()
    x.click((menu_x + menu_width // 2, menu_y + ARROW_DOWN))
    time.sleep(CLOSED_SECONDS)
    if not x.menu_open() or not x.held():
        raise Failed("a click on the main menu's arrow closed it")
    x.key("Escape")
    closed(x, "Escape")
    x.click(MENU_BUTTON)
    opened(x, "a click on the menu button")
    x.click(OUTSIDE)
    closed(x, "a click outside the window")


def run(x, command, address, env, folder, name, extra):
    """Runs Tailspin with extra in its environment, and checks it; returns its output, where GLib
    writes debug messages, and its stderr."""
    output_path = os.path.join(folder, "output-" + name)
    reads = status_reads(address)
    with open(output_path, "w", encoding="utf-8") as output:
        tailspin = subprocess.Popen([command, "--socket", address], env=dict(env, **extra),
                                    stdout=output, stderr=subprocess.STDOUT)
    try:
        check(x, tailspin.pid, address, reads)
        # A crash closes the menu and lets the pointer go too: Tailspin must still run, its window
        # shown.
        if tailspin.poll() is not None:
            raise Failed("Tailspin exited during the checks, with status %d" % tailspin.returncode)
        if not any(x.shown(w) for w in x.windows(tailspin.pid)):
            raise Failed("Tailspin's window was gone after the checks")
    except Failed as e:
        # Why, if Tailspin had exited or GLib warned: G_DEBUG=fatal-warnings ends it on a warning.
        exited = tailspin.poll()
        with open(output_path, encoding="utf-8") as f:
            warned = [line for line in f.read().splitlines() if GLIB_PROBLEM.search(line)]
        raise Failed("%s: %s%s%s" % (name, e,
                                     "; Tailspin had exited, with status %d" % exited
                                     if exited is not None else "",
                                     "".join("; " + line for line in warned))) from None
    finally:
        tailspin.terminate()
        try:
            tailspin.wait(timeout=10)
        except subprocess.TimeoutExpired:
            tailspin.kill()
            tailspin.wait()
    with open(output_path, encoding="utf-8") as f:
        return f.read()


def before_4_16(version):
    """Whether the GTK version, as pkg-config gives it, is before 4.16."""
    major, minor = (int(part) for part in version.split(".")[:2])
    return (major, minor) < (4, 16)


def main():
    if len(sys.argv) != 4:
        sys.exit("usage: menu_test.py TAILSPIN DBUS_CONFIG GTK_VERSION")
    command, config, gtk_version = sys.argv[1:]
    sys.stdout.reconfigure(line_buffering=True)  # keep stdout in step with stderr in logs
    try:
        x = Input()
    except Failed as e:
        sys.exit("menu_test: " + str(e))
    if x.window_manager_runs():
        sys.exit("menu_test: needs an X display that no window manager runs on, such as Xvfb's")

    with tempfile.TemporaryDirectory(prefix="tailspin-menu-test-") as folder:
        os.makedirs(os.path.join(folder, "config", "tailspin"))
        with open(os.path.join(folder, "config", "tailspin", "settings.ini"), "w",
                  encoding="utf-8") as f:
            f.write(SETTINGS)
        bus_daemon = subprocess.Popen(
            ["dbus-daemon", "--config-file=" + config, "--nofork", "--print-address=1"],
            stdout=subprocess.PIPE, text=True)
        fake = subprocess.Popen([sys.executable, FAKE, "--listen", "tcp:127.0.0.1:0"],
                                stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        problems = []
        try:
            bus = bus_daemon.stdout.readline().strip()
            listening = fake.stdout.readline().strip()
            if not bus or not listening.startswith("LISTENING tcp:"):
                raise Failed("dbus-daemon or the fake tailscaled didn't start: %r, %r"
                             % (bus, listening))
            address = listening[len("LISTENING ") :]
            env = dict(os.environ, **ENVIRONMENT)
            # GL as GTK finds it, not turned off as the pictures have it; Tailspin's debug
            # messages, which say whether it closes popovers itself.
            for name in ("GDK_DEBUG", "GSK_RENDERER", "TAILSPIN_SOCKET", "WAYLAND_DISPLAY"):
                env.pop(name, None)
            env.update(DBUS_SESSION_BUS_ADDRESS=bus, DBUS_SYSTEM_BUS_ADDRESS=bus,
                       GIO_USE_VFS="local", XDG_CONFIG_HOME=os.path.join(folder, "config"),
                       G_MESSAGES_DEBUG="all")
            for name, extra, fixed in (("GL failing", GL_FAILING, before_4_16(gtk_version)),
                                       ("GL as it is", {}, False)):
                output = run(x, command, address, env, folder, name, extra)
                if fixed and FIXED not in output:
                    problems.append("%s: Tailspin didn't say it closes popovers itself, as GTK %s "
                                    "needs where its GL fails: does the X server have GLX?"
                                    % (name, gtk_version))
                if not fixed and FIXED in output:
                    problems.append("%s: Tailspin closes popovers itself, where GTK does" % name)
                problems += ["%s: %s" % (name, line) for line in output.splitlines()
                             if GLIB_PROBLEM.search(line)]
        except Failed as e:
            problems.append(str(e))
        finally:
            x.close_display()
            fake.stdin.close()
            bus_daemon.terminate()
            for process in (fake, bus_daemon):
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
    if problems:
        print("menu_test: FAIL", file=sys.stderr)
        for problem in problems:
            print("  " + problem, file=sys.stderr)
        return 1
    print("menu_test: OK: a second click or tap on the menu button closed the main menu, as a "
          "click elsewhere in the window, Escape and a click outside it did, but not one on its "
          "arrow, and none left the "
          "pointer or the keyboard held, with GTK's GL failing part way and as it is")
    return 0


if __name__ == "__main__":
    sys.exit(main())
