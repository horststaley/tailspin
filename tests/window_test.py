#!/usr/bin/env python3
"""Tests that an action under way keeps Tailspin running, though its last window closes, and that
Tailspin then says why one failed in a desktop notification.

Run as `window_test.py TAILSPIN DBUS_CONFIG NOTIFICATIONS NETWORKMANAGER POLICY` with an X display
that no window manager runs on, such as CI's Xvfb, since the last runs act as one. It runs Tailspin
with its window against tests/fake_tailscaled.py, never a real tailscaled, on a D-Bus daemon of its
own started with DBUS_CONFIG, as the actions' test does, which Tailspin takes for the system bus
too, never reaching the real one's NetworkManager; there NOTIFICATIONS, built from
tests/notifications.c, stands in for the desktop's notification server and its file manager,
and, for the thirteenth run, NETWORKMANAGER, built from tests/networkmanager_main.c, for
NetworkManager. It gives Tailspin settings of its own, in a temporary folder, that turn the tray icon off, but for the sixth run and
the last four, so that closing the window ends Tailspin; and no administrator's policy
at POLICY, which TAILSPIN reads, as another test cut short may have left one there. Then it asks
Tailspin for actions over D-Bus, as `gapplication action` does:

- with the window open: once tailscaled has answered a connect, Tailspin and its window run on;
  an exit node no device goes by fails, which the window says itself;
- with each of the fake's reads slowed, closing the last window, as Quit does, while a connect
  still reads tailscaled's state: Tailspin must run on without a window till the fake has had the
  change, and only then exit;
- run again, the same with the fake refusing changes, after an exit node asked for on the command
  line, which Tailspin does first and the fake refuses too: Tailspin must say why the connect
  failed in a notification, and exit without opening a window for it; the command line says why
  its own failed itself.

- run a third time, refreshing every second, with TAILSPIN_TEST_ACTIVE=0, which the tests' build
  reads as its window not being active: its own disconnect is told in no notification;
  another app's connect, which the test makes, is told in one, and so is a file that comes; a
  second, while that notification shows, is told with the first; a third, the others deleted, is
  told alone; a fourth, that notification closed as the stand-in's dismissed one, is told alone
  though the third still waits; and so is the node's key expiring, which the fake stands in for;
- run a fourth time, the same, saving received files as they come: another app's disconnect is
  told, but not its own connect, nor a file that comes, once saved;
- run a fifth time, the same, with Show Notifications off, watching the laptop: its going offline,
  another app's disconnect and a file that comes are told in no notification;
- run a sixth time with the tray icon on, the stand-in standing in for a tray too, and --hidden,
  so that its window stays hidden in the tray, with TAILSPIN_TEST_ACTIVE=1, as GTK before 4.18
  keeps a window that hid with the focus active: another app's connect is told;
- run a seventh time with the mini window in use, the full one hidden, the mini one taken for
  active, watching the laptop: its going offline is told, as the mini window doesn't show it;
  another app's disconnect and the key expiring are told in no notification, as the mini window
  shows them, but a file that comes is, as it doesn't;
- run an eighth time, the same, the mini window not active: another app's disconnect is told;
- run a ninth time with the full window shown and taken for active: another app's connect, a
  file that comes, and the laptop, watched, going offline, are told in no notification, as the
  window shows them;
- run a tenth time with the tray icon on, and --hidden, till a tray surely has the icon, the test
  acting, through the X server, as a window manager that gives the focus and says which window
  has it, as Xvfb has none: the window, shown from the tray's menu, given the focus, then closed
  into the tray, as its close button closes it, which GTK before 4.18 keeps active, must show
  again for This Device, in the tray's menu, and copy the address once it has the focus, not
  before; closed again, a connect from the tray's menu that fails, as tailscaled's settings can't
  be read, must show the window again to say why, and send no notification;
- run an eleventh time, the same, the window manager not saying which window has the focus, as
  Openbox doesn't, where GDK takes every window for focused;
- run a twelfth time hidden in the tray, the window taken for active, as in the sixth run, watching
  the laptop, exit-amsterdam and the phone, which tests/fake_tailscaled.py changes, the tests'
  build telling a change once it has lasted 4 seconds, or 20 for a device coming online with no
  traffic to it: the laptop going offline is told; the phone coming online, idle, for longer than
  the 4 seconds but not the 20, then offline again, isn't; exit-amsterdam reached straight, no
  longer relayed by DERP, is told; and the laptop coming online again, through a peer relay, is
  told with that; then, while this device is out of touch with the control server, as without its
  own network, exit-amsterdam relayed by DERP again isn't, nor reached straight once it's back; and
  relayed by DERP once it's back, it is.
- run a thirteenth time hidden in the tray, as the sixth, with Home marked trusted and Cafe
  untrusted in its settings: as the stand-in for NetworkManager says the computer joins Home, the
  exit node in use goes off, and as it joins Cafe, Automatic goes on, each told in a notification.
- run a fourteenth time hidden in the tray, as the sixth, watching the laptop, exit-amsterdam and
  the phone, reading on its own only once a minute, against a tailscaled 1.104 with a file
  waiting, which each message of the stream says: it watches tailscaled's event stream, and reads
  within seconds as the stream says the laptop went offline; not as it says home-router went
  offline a moment later, as devices' changes are read no more often than Refresh Every says,
  though the file waits; but as the laptop's change has lasted 4 seconds, though no message says
  so, which tells of it; and as the stream says another app disconnected, which tells of that.
- run a fifteenth time hidden in the tray, reading every 10 seconds, watching the laptop,
  exit-amsterdam and the phone, against a tailscaled 1.32, which has no event stream: it asks for
  it, and reads everything all the same, as the ways traffic goes to the devices have lasted, which
  the watched devices' timer reads for, before the poll, and as the poll does, which tells of
  another app's disconnect.
- run a sixteenth time hidden in the tray, reading on its own only once a minute, against a
  tailscaled 1.104 that takes half a second over each read: as the stream says home-router went
  offline, it reads the status and the services; as it says the system policy changed during that
  read, it drops the read, and reads the status, the services and the policy then.
- run a seventeenth time hidden in the tray, reading every 5 seconds, against a tailscaled 1.104:
  as another app changes a setting a second after a read of the poll's, which the stream says, it
  reads everything; and its poll reads again 5 seconds after that read, not nearly 9.
- run an eighteenth time hidden in the tray, reading every 40 seconds, against a tailscaled 1.104,
  nothing changing: it reads everything with its poll's first read, 40 seconds on, as the minute
  would go by before the poll's next, 80 seconds on, and makes no other read before it.
- run a nineteenth time hidden in the tray, reading every 5 seconds, against a tailscaled 1.104
  that shares no folder, whose event stream says nothing of Taildrive's shares as the tailnet's
  policy takes the drive:share attribute from this device, or gives it back: it reads the shares
  within seconds each time, as the attribute in the status changes, without reading everything.
- run a twentieth time hidden in the tray, the devices offline hidden: the desktop's search, as
  GNOME Shell asks it, finds the laptop, then nothing as it goes offline, then the laptop again;
  choosing home-router in it shows the window, at home-router's page, which the window's pin
  button, pressed over D-Bus, then pins; and, the window closed into the tray again, the search's
  own icon for Tailspin shows it again.
- start it a twenty-first time by D-Bus, for the desktop's search, on a bus of its own whose service
  file starts it with --gapplication-service, as the installed one starts tailspin, and with
  --socket for the fake, under the ID it takes for that address: the search finds the laptop, with
  no window open, and Tailspin quits 10 seconds after the search's last call; started again,
  choosing home-router opens the window, at home-router's page once it has read tailscaled's
  state, which the pin button then pins; with the window open, Tailspin runs on past those 10
  seconds, and ends at once as it quits; started again, choosing the nas service opens the window
  at its page, which the pin button pins too; started again, the search's own icon for Tailspin
  shows the window; and started once more, a tailspin --hidden handed to it starts it hidden, its
  window made but not shown; and started once more by the application's open-notification action,
  as the desktop's portal activates it for a click on a notification, the window shows.
- run a twenty-second time hidden in the tray, as the sixth, as in a Flatpak, as
  TAILSPIN_TEST_FLATPAK=1 has the tests' build take itself: its tray icon registers by its
  connection's unique name, owning no name of its own, as a Flatpak's sandbox lets it own none, and
  the tray takes it; Open in Files has the stand-in, standing in for the file manager too, open
  Taildrive's address, as no portal opens a dav: address; and the application's open-notification
  action, which the desktop's portal activates for a click on a notification of files received,
  shows the window.

It fails if Tailspin exits with a status other than 0, logs a GLib warning or critical, or sends
any notification but those: the connect's failure, then the connect, the files and the login
needed, then the disconnect, then the connect, then the laptop offline and the file the mini
window doesn't show, then the disconnect beside the mini window, then the laptop offline,
exit-amsterdam reached straight, the laptop online again, and exit-amsterdam relayed,
then the exit node turned off and on as the networks change, then the laptop offline and the
disconnect the event stream told of, then the disconnect without it; or if, as in a Flatpak, Open
in Files doesn't have the file manager show Taildrive's address alone, with a startup ID.
"""

import codecs
import ctypes
import ctypes.util
import json
import os
import re
import shlex
import subprocess
import sys
import tempfile
import time

from screenshots import ENVIRONMENT, FAKE, GLIB_PROBLEM, request, requests_made

BASE_ID = "io.github.horststaley.Tailspin"
# Tray icon off; the window reads tailscaled's state on its own once a minute, so that each read
# the test sees after a change is one the change's answer made.
SETTINGS = "[General]\nTrayIcon=false\nRefreshSeconds=60\n"
# For the third run on: reading every second, so that another app's change shows soon.
SETTINGS_NOTIFY = "[General]\nTrayIcon=false\nRefreshSeconds=1\n"
# For the fourth, saving received files as they come into this folder, under the test's.
SETTINGS_SAVE = SETTINGS_NOTIFY + "[Taildrop]\nReceiveFolder=%s\n"
# For the fifth, with Show Notifications off.
SETTINGS_QUIET = SETTINGS_NOTIFY + "Notifications=false\n"
# For the sixth, with the tray icon on.
SETTINGS_TRAY = "[General]\nTrayIcon=true\nRefreshSeconds=1\n"
# For the seventh, with the mini window in use.
SETTINGS_MINI = SETTINGS_NOTIFY + "MiniWindow=true\n"
# For the thirteenth, with the tray icon on, Home marked trusted and Cafe untrusted.
SETTINGS_NETWORKS = ("[General]\nTrayIcon=true\nRefreshSeconds=1\n"
                     "[Networks]\nTrusted=wifi:Home;\nUntrusted=wifi:Cafe;\n")
# For the fourteenth, with the tray icon on, reading on its own once a minute, so that each read
# the test sees after a change is one tailscaled's event stream called for.
SETTINGS_LIVE = "[General]\nTrayIcon=true\nRefreshSeconds=60\n"
# How soon a read comes after a message of the stream that calls for one, with room to spare.
LIVE_SECONDS = 3
# The tests' build's watch hold, which a watched device's change lasts before it's told. A device
# coming online with no traffic to it lasts 20 seconds before it's told, which no step here reaches.
WATCH_HOLD_SECONDS = 4
# For the fifteenth, with the tray icon on, reading every 10 seconds, longer than the hold, so that
# the watched devices' timer reads as a change has lasted, before the poll, whose first read comes 9
# seconds or more after the window's first.
SETTINGS_TOO_OLD = "[General]\nTrayIcon=true\nRefreshSeconds=10\n"
# For the seventeenth and the nineteenth, with the tray icon on, reading every 5 seconds what
# tailscaled's event stream doesn't carry.
POLL_SECONDS = 5
SETTINGS_POLL = "[General]\nTrayIcon=true\nRefreshSeconds=%d\n" % POLL_SECONDS
# For the eighteenth, with the tray icon on, reading every 40 seconds, over half a minute, so that
# the poll's second read after a read of everything comes 80 seconds after it; and how often the
# window reads everything while tailscaled's event stream is up (TS_IPNBUS_FULL_READ_US,
# core/ipnbus.h).
SETTINGS_FULL = "[General]\nTrayIcon=true\nRefreshSeconds=40\n"
FULL_READ_SECONDS = 60
# For the twentieth, with the tray icon on, the devices offline hidden; the desktop's search, as
# GNOME Shell asks it, and what it finds of the laptop, online, then offline.
SETTINGS_SEARCH = "[General]\nTrayIcon=true\nRefreshSeconds=1\nShowOfflineDevices=false\n"
SEARCH_PROVIDER = "org.gnome.Shell.SearchProvider2"
# How long Tailspin, started by D-Bus for the desktop's search, runs on after its last call
# (main.c's SEARCH_SERVICE_MS).
SEARCH_SERVICE_SECONDS = 10
LAPTOP_FOUND = "(['device:nLaptop2CNTRL', 'copy:device:nLaptop2CNTRL'],)\n"
NOTHING_FOUND = "(@as [],)\n"
# For the tenth and eleventh, with the tray icon on, reading once a minute, so that Connected, in
# the tray's menu, is still enabled once the test breaks the fake's settings, which a read that
# fails disables.
SETTINGS_TRAY_SLOW = "[General]\nTrayIcon=true\nRefreshSeconds=60\n"
# The devices watched on the fake's account, in the fifth, seventh, eighth, ninth and twelfth runs:
# the laptop, reached straight, exit-amsterdam, relayed by DERP, and the phone, offline.
WATCHED = "[Watch 1001 example-tailnet.ts.net]\nWatched=nLaptop2CNTRL;nExit3CNTRL;nPhone6CNTRL;\n"
# Reads a second apart past the 4 seconds the tests' build waits for a watched device's change to
# last, with room for the read that shows it first.
WATCH_HOLD_READS = 8
# Reads a second apart, past the 10 seconds a hidden start waits for a tray before showing the
# window (START_HIDDEN_WAIT_SECONDS); and those seconds, for the last runs, which read less often.
HIDDEN_WAIT_READS = 12
HIDDEN_WAIT_SECONDS = 12
# Taildrive's address, at the fixture's tailnet's folder, which Open in Files opens.
TAILDRIVE_URI = "dav://100.100.100.100:8080/example-tailnet.ts.net/"
# The last runs' This Device, which waits 3 seconds from the click for the focus (window.c's
# COPY_WAIT_SECONDS), though GLib may end that wait a quarter of a second early: how long the test
# waits before giving the window the focus; how soon after the click it must give it, a second
# before that wait ends, as the copy comes a moment after the focus; and how long it then waits for
# the copy.
THIS_DEVICE_WAIT_SECONDS = 3
COPY_GRACE_SECONDS = 0.5
COPY_FOCUS_BY_SECONDS = THIS_DEVICE_WAIT_SECONDS - 1
COPY_CHECK_SECONDS = 2
# What the third, fourth and sixth runs' notifications say.
CONNECTED = ("Tailscale Connected",
             "Another app, or tailscaled itself, connected this device to its tailnet.")
DISCONNECTED = ("Tailscale Disconnected",
                "Another app, or tailscaled itself, disconnected this device from its tailnet.")
RECEIVED = ("File Received", "\u201cnotes.txt\u201d (18 B) waits on this device's page.")
RECEIVED_MORE = ("2 Files Received", "\u201cnotes.txt\u201d and 1 more wait on this device's page.")
RECEIVED_AFTER = ("File Received", "\u201creport.pdf\u201d (9 B) waits on this device's page.")
RECEIVED_MINI = ("File Received", "\u201cmini.txt\u201d (6 B) waits on this device's page.")
RECEIVED_ALONE = ("File Received", "\u201clate.txt\u201d (7 B) waits on this device's page.")
LOGIN_NEEDED = ("Tailscale Needs a Login", "This device needs to log in to its tailnet again.")
# What the notifications of the devices watched say.
LAPTOP_OFFLINE = ("laptop Is Offline", "laptop, a device you watch, went offline.")
EXIT_DIRECT = ("Direct Connection to exit-amsterdam",
               "Traffic to exit-amsterdam, a device you watch, goes straight to it now.")
LAPTOP_ONLINE = ("laptop Is Online",
                 "laptop, a device you watch, came online. Traffic to it goes through a peer relay.")
EXIT_RELAYED = ("Relayed Connection to exit-amsterdam",
                "Traffic to exit-amsterdam, a device you watch, is relayed through DERP ams now.")
# What the thirteenth run's notifications say, as the computer joins Home, then Cafe.
TRUSTED_OFF = ("Exit Node Turned Off",
               "This computer joined \u201cHome\u201d, a network you trust, so Tailspin turned the "
               "exit node off.")
UNTRUSTED_ON = ("Exit Node Turned On",
                "This computer joined \u201cCafe\u201d, a network you don't trust, so Tailspin "
                "turned on the exit node: Automatic.")
# How long each of the fake's reads takes while the window closes: an action reads tailscaled's
# state in five reads or more before it sends its change, which leaves the test seconds to close
# the window.
READ_DELAY = 1
TIMEOUT_SECONDS = 60
# The change a connect sends, and an exit node too.
EDIT = ("PATCH", "/localapi/v0/prefs")
# A read of tailscaled's state, as the window and the actions make one, starts with the status,
# then the prefs, unless a read of some parts alone, and reads the services, then the system policy,
# towards its end.
STATUS = ("GET", "/localapi/v0/status")
PREFS = ("GET", "/localapi/v0/prefs")
SERVICES = ("GET", "/localapi/v0/services")
POLICY = ("GET", "/localapi/v0/policy/")
# How long each of the fake's reads takes in the sixteenth run, so that a message comes as the
# window reads.
SLOW_READ_SECONDS = 0.5
# What the command line and the notification say when tailscaled refuses a change.
EXIT_NODE_REFUSED = ("tailspin: Couldn't change the exit node: only root and Tailscale's operator "
                     "can change its settings.\n")
REFUSED_BODY = ("Only root and Tailscale's operator can change its settings.\n"
                "To make your user the operator of the account in use, run: "
                "sudo tailscale set --operator=")


class Failed(Exception):
    """A check that failed, which ends the test."""


class _WindowAttributes(ctypes.Structure):
    """Xlib's XWindowAttributes."""

    _fields_ = [
        ("x", ctypes.c_int), ("y", ctypes.c_int), ("width", ctypes.c_int), ("height", ctypes.c_int),
        ("border_width", ctypes.c_int), ("depth", ctypes.c_int), ("visual", ctypes.c_void_p),
        ("root", ctypes.c_ulong), ("class_", ctypes.c_int), ("bit_gravity", ctypes.c_int),
        ("win_gravity", ctypes.c_int), ("backing_store", ctypes.c_int),
        ("backing_planes", ctypes.c_ulong), ("backing_pixel", ctypes.c_ulong),
        ("save_under", ctypes.c_int), ("colormap", ctypes.c_ulong), ("map_installed", ctypes.c_int),
        ("map_state", ctypes.c_int), ("all_event_masks", ctypes.c_long),
        ("your_event_mask", ctypes.c_long), ("do_not_propagate_mask", ctypes.c_long),
        ("override_redirect", ctypes.c_int), ("screen", ctypes.c_void_p),
    ]


class _ClientMessage(ctypes.Structure):
    """Xlib's XClientMessageEvent, its data as longs."""

    _fields_ = [
        ("type", ctypes.c_int), ("serial", ctypes.c_ulong), ("send_event", ctypes.c_int),
        ("display", ctypes.c_void_p), ("window", ctypes.c_ulong), ("message_type", ctypes.c_ulong),
        ("format", ctypes.c_int), ("data", ctypes.c_long * 5),
    ]


class _Event(ctypes.Union):
    """Xlib's XEvent, 24 longs whatever its kind."""

    _fields_ = [("xclient", _ClientMessage), ("pad", ctypes.c_long * 24)]


class X11:
    """Tailspin's windows as the X server has them, on a connection of the test's own, through
    libX11, which GTK loads too: whether one is shown, and who has the clipboard; and what a window
    manager would do, which the test does itself, as Xvfb has none: give a window the focus, and
    set its state, or close it as its close button does."""

    IS_VIEWABLE = 2  # XWindowAttributes' map_state for a window shown
    CLIENT_MESSAGE = 33
    REVERT_TO_PARENT = 2
    ANY_PROPERTY_TYPE = 0
    XA_ATOM = 4
    XA_WINDOW = 33
    PROP_MODE_REPLACE = 0
    SUBSTRUCTURE_REDIRECT_MASK = 1 << 20
    _ERROR_HANDLER = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)

    def __init__(self):
        lib = ctypes.CDLL(ctypes.util.find_library("X11") or "libX11.so.6")
        display, window, p = ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER
        lib.XOpenDisplay.restype = display
        lib.XOpenDisplay.argtypes = [ctypes.c_char_p]
        lib.XDefaultRootWindow.restype = window
        lib.XDefaultRootWindow.argtypes = [display]
        lib.XInternAtom.restype = ctypes.c_ulong
        lib.XInternAtom.argtypes = [display, ctypes.c_char_p, ctypes.c_int]
        lib.XQueryTree.argtypes = [display, window, p(window), p(window), p(p(window)),
                                   p(ctypes.c_uint)]
        lib.XGetWindowProperty.argtypes = [display, window, ctypes.c_ulong, ctypes.c_long,
                                           ctypes.c_long, ctypes.c_int, ctypes.c_ulong,
                                           p(ctypes.c_ulong), p(ctypes.c_int), p(ctypes.c_ulong),
                                           p(ctypes.c_ulong), p(p(ctypes.c_ubyte))]
        lib.XGetWindowAttributes.argtypes = [display, window, p(_WindowAttributes)]
        lib.XGetInputFocus.argtypes = [display, p(window), p(ctypes.c_int)]
        lib.XSetInputFocus.argtypes = [display, window, ctypes.c_int, ctypes.c_ulong]
        lib.XSendEvent.argtypes = [display, window, ctypes.c_int, ctypes.c_long, p(_Event)]
        lib.XChangeProperty.argtypes = [display, window, ctypes.c_ulong, ctypes.c_ulong,
                                        ctypes.c_int, ctypes.c_int, ctypes.c_void_p, ctypes.c_int]
        lib.XDeleteProperty.argtypes = [display, window, ctypes.c_ulong]
        lib.XCreateSimpleWindow.restype = window
        lib.XCreateSimpleWindow.argtypes = [display, window, ctypes.c_int, ctypes.c_int,
                                            ctypes.c_uint, ctypes.c_uint, ctypes.c_uint,
                                            ctypes.c_ulong, ctypes.c_ulong]
        lib.XDestroyWindow.argtypes = [display, window]
        lib.XGetSelectionOwner.restype = window
        lib.XGetSelectionOwner.argtypes = [display, ctypes.c_ulong]
        lib.XSync.argtypes = [display, ctypes.c_int]
        lib.XFree.argtypes = [ctypes.c_void_p]
        lib.XCloseDisplay.argtypes = [display]
        lib.XSetErrorHandler.restype = ctypes.c_void_p
        lib.XSetErrorHandler.argtypes = [self._ERROR_HANDLER]
        # A window gone as the test reads it is no reason to end the test, as Xlib's own handler
        # would.
        self._on_error = self._ERROR_HANDLER(lambda display, error: 0)
        lib.XSetErrorHandler(self._on_error)
        self._lib = lib
        self._display = lib.XOpenDisplay(None)
        if not self._display:
            raise Failed("the test couldn't open the X display")
        self._root = lib.XDefaultRootWindow(self._display)
        self._wm_check = None
        self._tells_focus = False

    def close_display(self):
        """Closes the test's connection, once it has taken back what act_as_window_manager said."""
        if self._wm_check is not None:
            for name in ("_NET_SUPPORTING_WM_CHECK", "_NET_SUPPORTED"):
                self._lib.XDeleteProperty(self._display, self._root, self._atom(name))
            self._lib.XDestroyWindow(self._display, self._wm_check)
        self._lib.XCloseDisplay(self._display)

    def window_manager_runs(self):
        """Whether a window manager runs: one takes the requests of the root window's children,
        which only one client can."""
        attributes = _WindowAttributes()
        self._lib.XGetWindowAttributes(self._display, self._root, ctypes.byref(attributes))
        return attributes.all_event_masks & self.SUBSTRUCTURE_REDIRECT_MASK != 0

    def act_as_window_manager(self, tells_focus):
        """Says on the root window, till close_display, that a window manager runs that gives the
        focus, as GTK asks it to with _NET_ACTIVE_WINDOW, so that GTK started after this waits for
        the test to give it (see focus); one that tells which window has it in its _NET_WM_STATE
        too, as most do, if tells_focus, else not, as Openbox doesn't, where GDK takes every window
        it maps for focused."""
        self._tells_focus = tells_focus
        self._wm_check = self._lib.XCreateSimpleWindow(self._display, self._root,
                                                       -1, -1, 1, 1, 0, 0, 0)
        for window in (self._wm_check, self._root):
            self._set(window, "_NET_SUPPORTING_WM_CHECK", self.XA_WINDOW, [self._wm_check])
        self._set(self._root, "_NET_SUPPORTED", self.XA_ATOM,
                  [self._atom(name) for name in ("_NET_ACTIVE_WINDOW", "_NET_WM_STATE")
                   + (("_NET_WM_STATE_FOCUSED",) if tells_focus else ())])

    def _set(self, window, name, kind, values):
        """Sets a window's 32-bit property to values."""
        data = (ctypes.c_long * max(len(values), 1))(*values)
        self._lib.XChangeProperty(self._display, window, self._atom(name), kind, 32,
                                  self.PROP_MODE_REPLACE, data, len(values))
        self._lib.XSync(self._display, False)

    def _atom(self, name):
        return self._lib.XInternAtom(self._display, name.encode("ascii"), False)

    def _property(self, window, name):
        """A window's property, up to 64 items, as its format and its bytes; (0, b"") if none."""
        kind, format_ = ctypes.c_ulong(), ctypes.c_int()
        items, after = ctypes.c_ulong(), ctypes.c_ulong()
        data = ctypes.POINTER(ctypes.c_ubyte)()
        if self._lib.XGetWindowProperty(self._display, window, self._atom(name), 0, 64, False,
                                        self.ANY_PROPERTY_TYPE, ctypes.byref(kind),
                                        ctypes.byref(format_), ctypes.byref(items),
                                        ctypes.byref(after), ctypes.byref(data)) != 0 or not data:
            return 0, b""
        # Xlib gives 32-bit items as longs.
        size = {8: 1, 16: ctypes.sizeof(ctypes.c_short), 32: ctypes.sizeof(ctypes.c_long)}
        try:
            return format_.value, ctypes.string_at(data, items.value * size.get(format_.value, 0))
        finally:
            self._lib.XFree(data)

    def windows(self, pid=None):
        """The windows the process pid has, or any process without one, titled Tailspin, as the
        window and the mini window are: the root window's children, with no window manager to put
        them in frames of its own."""
        root, parent = ctypes.c_ulong(), ctypes.c_ulong()
        children, n = ctypes.POINTER(ctypes.c_ulong)(), ctypes.c_uint()
        if not self._lib.XQueryTree(self._display, self._root, ctypes.byref(root),
                                    ctypes.byref(parent), ctypes.byref(children), ctypes.byref(n)):
            return []
        try:
            found = [children[i] for i in range(n.value)]
        finally:
            if children:
                self._lib.XFree(children)
        return [w for w in found
                if (pid is None or self._pid(w) == pid)
                and self._property(w, "_NET_WM_NAME") == (8, b"Tailspin")]

    def _pid(self, window):
        """The process ID GTK gives each window it makes, in _NET_WM_PID, or None."""
        format_, data = self._property(window, "_NET_WM_PID")
        if format_ != 32 or not data:
            return None
        return int.from_bytes(data[:ctypes.sizeof(ctypes.c_long)], sys.byteorder)

    def clipboard_pid(self):
        """The process ID of the window that has the clipboard, as GTK gives it, or None."""
        owner = self._lib.XGetSelectionOwner(self._display, self._atom("CLIPBOARD"))
        return self._pid(owner) if owner else None

    def shown(self, window):
        """Whether the window is shown, as one hidden in the tray isn't."""
        attributes = _WindowAttributes()
        return (self._lib.XGetWindowAttributes(self._display, window, ctypes.byref(attributes)) != 0
                and attributes.map_state == self.IS_VIEWABLE)

    def focus(self, window):
        """Gives the window the focus, as a window manager does to the window clicked, and sets its
        _NET_WM_STATE, which says so if the window manager the test acts as tells the focus."""
        self._lib.XSetInputFocus(self._display, window, self.REVERT_TO_PARENT, 0)  # 0: CurrentTime
        self._set(window, "_NET_WM_STATE", self.XA_ATOM,
                  [self._atom("_NET_WM_STATE_FOCUSED")] if self._tells_focus else [])

    def withdrawn(self, window):
        """Takes away a hidden window's _NET_WM_STATE, as a window manager does once it hides."""
        self._lib.XDeleteProperty(self._display, window, self._atom("_NET_WM_STATE"))
        self._lib.XSync(self._display, False)

    def focused(self):
        """The window that has the focus."""
        window, revert = ctypes.c_ulong(), ctypes.c_int()
        self._lib.XGetInputFocus(self._display, ctypes.byref(window), ctypes.byref(revert))
        return window.value

    def close(self, window):
        """Asks the window to close, as a window manager's close button does, with
        WM_DELETE_WINDOW."""
        event = _Event()
        event.xclient.type = self.CLIENT_MESSAGE
        event.xclient.window = window
        event.xclient.message_type = self._atom("WM_PROTOCOLS")
        event.xclient.format = 32
        event.xclient.data[0] = self._atom("WM_DELETE_WINDOW")
        event.xclient.data[1] = 0  # CurrentTime
        self._lib.XSendEvent(self._display, window, False, 0, ctypes.byref(event))
        self._lib.XSync(self._display, False)


def wait_until(what, condition, seconds=TIMEOUT_SECONDS):
    """Waits till condition() holds, or fails, saying what it waited for."""
    deadline = time.monotonic() + seconds
    while not condition():
        if time.monotonic() > deadline:
            raise Failed("timed out waiting for " + what)
        time.sleep(0.05)


def gdbus(bus, destination, path, method, *args):
    """Calls a method on the test's bus: what gdbus prints of the answer, or None for an error."""
    result = subprocess.run(
        ["gdbus", "call", "--address", bus, "--dest", destination, "--object-path", path,
         "--method", method, *args],
        capture_output=True,
        text=True,
        timeout=30,
    )
    return result.stdout if result.returncode == 0 else None


def bus_names(bus):
    """The names on the test's bus."""
    names = gdbus(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus.ListNames")
    return re.findall(r"'([^']*)'", names or "")


def tailspin_id(bus):
    """The ID Tailspin owns on the test's bus, one of its own for the fake's address; or None."""
    for name in bus_names(bus):
        if name.startswith(BASE_ID + "."):
            return name
    return None


def running(bus, app_id):
    """Whether Tailspin still owns its ID on the bus."""
    answer = gdbus(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                   "org.freedesktop.DBus.NameHasOwner", app_id)
    return answer is not None and "true" in answer


def window_open(bus, app_id):
    """Whether Tailspin has its window: GtkApplication offers each window's actions on D-Bus, at
    the application's path and window/1 for the first, till the window closes. Tailspin's main
    loop answers, so it runs."""
    path = "/" + app_id.replace(".", "/") + "/window/1"
    return gdbus(bus, app_id, path, "org.gtk.Actions.List") is not None


def activate(bus, app_id, action, parameter=None):
    """Asks Tailspin for an action as `gapplication action` does, with its parameter, a GVariant
    in text, if any: D-Bus answers once it starts."""
    result = subprocess.run(
        ["gapplication", "action", app_id, action] + ([parameter] if parameter is not None else []),
        env=dict(os.environ, DBUS_SESSION_BUS_ADDRESS=bus),
        capture_output=True,
        text=True,
        timeout=30,
    )
    if result.returncode != 0:
        raise Failed("gapplication action %s failed: %s" % (action, result.stderr.strip()))


def set_state(address, state):
    status, _ = request(address, "POST", "/fake/scenario", json.dumps(state))
    if status != 200:
        raise Failed("the fake tailscaled answered its scenario with status %d" % status)


def changes(address):
    """The changes the fake had since its state was last set, as (method, path)."""
    return [(r["method"], r["path"]) for r in requests_made(address) if r["method"] != "GET"]


def requested(address, made):
    """Whether the fake had this request, as (method, path), since its state was last set."""
    return made in [(r["method"], r["path"]) for r in requests_made(address)]


def read_after_change(address):
    """Whether the fake had a read of the status after a change, as the window makes once the
    change's answer comes."""
    made = [(r["method"], r["path"]) for r in requests_made(address)]
    return EDIT in made and ("GET", "/localapi/v0/status") in made[made.index(EDIT) :]


def wants_running(address):
    status, body = request(address, "GET", "/localapi/v0/prefs")
    return status == 200 and json.loads(body)["WantRunning"]


def wait_for_window(bus, tailspin):
    """Waits for Tailspin to start, and show its window: its ID on the bus."""
    wait_until("Tailspin on the test's bus",
               lambda: tailspin.poll() is not None or tailspin_id(bus) is not None)
    app_id = tailspin_id(bus)
    wait_until("Tailspin's window", lambda: tailspin.poll() is not None or window_open(bus, app_id))
    if tailspin.poll() is not None:
        raise Failed("Tailspin exited with status %d as it started" % tailspin.returncode)
    return app_id


def close_window(bus, app_id):
    """Closes the last window, as Quit does: Tailspin must run on while an action holds it."""
    activate(bus, app_id, "quit")
    wait_until("the window to close", lambda: not window_open(bus, app_id), 10)
    if not running(bus, app_id):
        raise Failed("Tailspin quit as its last window closed, before the action had ended")


def wait_for_exit(tailspin):
    """Waits for Tailspin to exit, with status 0, as it must once the actions have ended."""
    try:
        status = tailspin.wait(timeout=TIMEOUT_SECONDS)
    except subprocess.TimeoutExpired:
        raise Failed("Tailspin didn't exit within %d seconds of its window closing" % TIMEOUT_SECONDS)
    if status != 0:
        raise Failed("Tailspin exited with status %d" % status)


def check(bus, address, tailspin):
    """The test, once Tailspin runs: actions that succeed, and one that fails, window open."""
    app_id = wait_for_window(bus, tailspin)

    # An action that ends with the window open leaves Tailspin and its window running.
    activate(bus, app_id, "connect")
    wait_until("the connect's change, and the window's read after its answer",
               lambda: read_after_change(address))
    if not wants_running(address):
        raise Failed("the connect didn't reach the fake")
    if not window_open(bus, app_id):
        raise Failed("Tailspin's window closed after the action")

    # One that fails with the window open is the window's to say why, not a notification's; the
    # disconnect asked for after it ends after it.
    activate(bus, app_id, "exit-node", "'nosuch'")
    activate(bus, app_id, "disconnect")
    wait_until("the disconnect asked for after the exit node", lambda: not wants_running(address))
    if not window_open(bus, app_id):
        raise Failed("Tailspin's window closed after an action failed")

    # Its last window closed while an action reads, Tailspin runs on till the fake has the change.
    set_state(address, {"state": "stopped", "read_delay": READ_DELAY})
    activate(bus, app_id, "connect")
    close_window(bus, app_id)
    if changes(address):
        raise Failed("the action had sent its change before the window closed: slow the reads more")
    wait_for_exit(tailspin)
    if changes(address) != [EDIT] or not wants_running(address):
        raise Failed("Tailspin exited before the fake had the change, which it then never had")


def check_failures(bus, address, tailspin, command_line):
    """The test, Tailspin run again: actions that fail once its last window has closed."""
    app_id = wait_for_window(bus, tailspin)
    # The window reads tailscaled's state as it starts, before the fake slows, and then not again
    # till a change is answered: the first status read after is the exit node's.
    wait_until("the window's first reads", lambda: requested(address, SERVICES))
    set_state(address, {"state": "stopped", "read_delay": READ_DELAY, "deny_writes": True})
    # An exit node asked for on the command line, which hands it to Tailspin, and says why it
    # failed itself; then a connect, over D-Bus, which waits for it.
    exit_node = command_line("--exit-node=backup-exit")
    wait_until("the exit node's reads",
               lambda: exit_node.poll() is not None or requested(address, STATUS))
    if exit_node.poll() is not None:
        raise Failed("the command line ended before the exit node's reads: status %d, %r"
                     % (exit_node.returncode, exit_node.communicate()[1]))
    activate(bus, app_id, "connect")
    close_window(bus, app_id)
    if changes(address):
        raise Failed("the exit node sent its change before the window closed: slow the reads more")
    try:
        out, err = exit_node.communicate(timeout=TIMEOUT_SECONDS)
    except subprocess.TimeoutExpired:
        raise Failed("the command line didn't say how the exit node went")
    if exit_node.returncode != 1 or out or not err.startswith(EXIT_NODE_REFUSED):
        raise Failed("the command line didn't say why the exit node failed: status %d, %r"
                     % (exit_node.returncode, err))
    # The connect fails in turn, which a notification says, as no window is left to.
    wait_for_exit(tailspin)
    if changes(address) != [EDIT, EDIT] or wants_running(address):
        raise Failed("Tailspin exited before the fake had refused both changes")


def status_reads(address):
    """How many status reads the fake has had since its state was last set."""
    return [(r["method"], r["path"]) for r in requests_made(address)].count(STATUS)


def wait_for_reads(address, what, more=2):
    """Waits for the window to read tailscaled's state more times, as it does every second."""
    reads = status_reads(address)
    wait_until(what, lambda: status_reads(address) >= reads + more)


def another_app(address, want_running):
    """Connects or disconnects as another app does, and waits for the window to read it."""
    status, _ = request(address, *EDIT, json.dumps({"WantRunning": want_running,
                                                    "WantRunningSet": True}))
    if status != 200:
        raise Failed("the fake refused the test's change: status %d" % status)
    wait_for_reads(address, "the reads after another app's change")


def file_comes(address, name, size):
    """Has a file of size bytes come to this device, named name."""
    status, _ = request(address, "POST", "/fake/waiting", json.dumps({"name": name, "size": size}))
    if status != 200:
        raise Failed("the fake refused the file: status %d" % status)


def waiting(address):
    """The names of the files that wait on this device, as the fake keeps them."""
    status, body = request(address, "GET", "/fake/waiting")
    if status != 200:
        raise Failed("the fake didn't list the files: status %d" % status)
    return json.loads(body)


def change_peer(address, change):
    """Changes a peer in the fake, as {"id": STABLE_ID, ...} says (see its /fake/peer)."""
    status, _ = request(address, "POST", "/fake/peer", json.dumps(change))
    if status != 200:
        raise Failed("the fake didn't change the peer: status %d" % status)


def watched_change(address, change):
    """Changes a peer the window watches, and waits for the window's reads past the time a change
    must last to be told."""
    change_peer(address, change)
    wait_for_reads(address, "the reads after a watched device changed", WATCH_HOLD_READS)


def quit_tailspin(bus, app_id, tailspin):
    """Quits Tailspin, which no action holds, as Quit in its menu does."""
    activate(bus, app_id, "quit")
    wait_for_exit(tailspin)


def check_notifications(bus, address, tailspin, notifications):
    """The test, Tailspin run a third time, its window taken for inactive: its own disconnect is
    told of in no notification; another app's connect, the files that come, and the key expiring,
    are."""
    app_id = wait_for_window(bus, tailspin)
    wait_for_reads(address, "the window's first reads")
    activate(bus, app_id, "disconnect")
    wait_until("the disconnect", lambda: not wants_running(address))
    wait_for_reads(address, "the reads after the disconnect")
    another_app(address, True)
    file_comes(address, "notes.txt", 18)
    wait_for_reads(address, "the reads after the file came")
    # Another, while the notification of the first is still shown, as the stand-in closes none
    # till the test asks it to: it tells of both.
    file_comes(address, "photo.jpg", 4)
    wait_for_reads(address, "the reads after the second file came")
    # Both deleted, as another app may, then another: it tells of that one alone.
    for name in ("notes.txt", "photo.jpg"):
        status, _ = request(address, "DELETE", "/localapi/v0/files/" + name)
        if status not in (200, 204):
            raise Failed("the fake didn't delete %s: status %d" % (name, status))
    file_comes(address, "report.pdf", 9)
    wait_for_reads(address, "the reads after the third file came")
    # Its notification dismissed, then another: it tells of that one alone, though report.pdf waits.
    notifications.stdin.write("close\n")
    notifications.stdin.flush()
    wait_for_reads(address, "the reads after the notification closed")
    file_comes(address, "late.txt", 7)
    wait_for_reads(address, "the reads after the fourth file came")
    # The node's key expires.
    status, _ = request(address, "POST", "/fake/expire-key")
    if status != 200:
        raise Failed("the fake didn't expire the key: status %d" % status)
    wait_for_reads(address, "the reads after the key expired")
    quit_tailspin(bus, app_id, tailspin)


def check_saved(bus, address, tailspin, folder):
    """The test, Tailspin run a fourth time, saving files as they come into folder: another app's
    disconnect is told of; its own connect, and a file that comes, saved, aren't."""
    app_id = wait_for_window(bus, tailspin)
    wait_for_reads(address, "the window's first reads")
    another_app(address, False)
    activate(bus, app_id, "connect")
    wait_until("the connect", lambda: wants_running(address))
    wait_for_reads(address, "the reads after the connect")
    file_comes(address, "saved.txt", 5)
    wait_until("the file saved", lambda: not waiting(address)
               and os.path.exists(os.path.join(folder, "saved.txt")))
    wait_for_reads(address, "the reads after the file was saved")
    quit_tailspin(bus, app_id, tailspin)


def check_quiet(bus, address, tailspin):
    """The test, Tailspin run a fifth time, with Show Notifications off: the laptop, watched, going
    offline, another app's disconnect, and a file that comes, are told of in no notification."""
    app_id = wait_for_window(bus, tailspin)
    wait_for_reads(address, "the window's first reads")
    watched_change(address, {"id": "nLaptop2CNTRL", "online": False})
    change_peer(address, {"id": "nLaptop2CNTRL", "online": True})  # as the runs after have it
    another_app(address, False)
    file_comes(address, "quiet.txt", 7)
    wait_for_reads(address, "the reads after the file came")
    quit_tailspin(bus, app_id, tailspin)


def check_tray(bus, address, tailspin):
    """The test, Tailspin run a sixth time, hidden in the tray, its window taken for active as GTK
    before 4.18 has it: another app's connect is told of, as a hidden window isn't active. The
    connect comes once a hidden start would have shown the window, had the tray not taken its
    icon, so that the stand-in tray is tested too."""
    app_id = wait_for_window(bus, tailspin)
    wait_for_reads(address, "the reads past a hidden start's wait for a tray", HIDDEN_WAIT_READS)
    another_app(address, True)
    quit_tailspin(bus, app_id, tailspin)


def check_mini(bus, address, tailspin):
    """The test, Tailspin run a seventh time with the mini window in use, taken for active, the
    full window hidden: the laptop, watched, going offline is told of, as the mini window doesn't
    show it; another app's disconnect is told of in no notification, as the mini window shows it,
    nor the key expiring; a file that comes is, as it doesn't."""
    app_id = wait_for_window(bus, tailspin)
    wait_for_reads(address, "the window's first reads")
    watched_change(address, {"id": "nLaptop2CNTRL", "online": False})
    another_app(address, False)
    file_comes(address, "mini.txt", 6)
    wait_for_reads(address, "the reads after the file came")
    # The node's key expires: the mini window shows the login it needs.
    status, _ = request(address, "POST", "/fake/expire-key")
    if status != 200:
        raise Failed("the fake didn't expire the key: status %d" % status)
    wait_for_reads(address, "the reads after the key expired")
    quit_tailspin(bus, app_id, tailspin)


def check_mini_inactive(bus, address, tailspin):
    """The test, Tailspin run an eighth time with the mini window in use, shown but not active:
    another app's disconnect is told of."""
    app_id = wait_for_window(bus, tailspin)
    wait_for_reads(address, "the window's first reads")
    another_app(address, False)
    quit_tailspin(bus, app_id, tailspin)


def check_active(bus, address, tailspin):
    """The test, Tailspin run a ninth time, its full window shown and taken for active: another
    app's connect, a file that comes, and the laptop, watched, going offline, are told of in no
    notification."""
    app_id = wait_for_window(bus, tailspin)
    wait_for_reads(address, "the window's first reads")
    another_app(address, True)
    file_comes(address, "full.txt", 4)
    wait_for_reads(address, "the reads after the file came")
    watched_change(address, {"id": "nLaptop2CNTRL", "online": False})
    quit_tailspin(bus, app_id, tailspin)


def exit_node(address):
    """The exit node the fake's prefs choose, and how it chooses it itself: "any", or ""."""
    status, body = request(address, "GET", "/localapi/v0/prefs")
    if status != 200:
        raise Failed("the fake didn't give its prefs: status %d" % status)
    prefs = json.loads(body)
    return prefs.get("ExitNodeID", ""), prefs.get("AutoExitNode", "")


def join(networkmanager, name):
    """Has the stand-in for NetworkManager say the computer joined the network called name."""
    networkmanager.stdin.write(name + "\n")
    networkmanager.stdin.flush()
    if networkmanager.stdout.readline() != "joined\n":
        raise Failed("the stand-in for NetworkManager didn't join " + name)


def check_networks(bus, address, tailspin, networkmanager):
    """The test, Tailspin run a thirteenth time, hidden in the tray, with Home marked trusted and
    Cafe untrusted: as the computer joins Home, the exit node in use goes off, and as it joins Cafe,
    Automatic goes on, each told in a notification, as no window is active."""
    app_id = wait_for_window(bus, tailspin)
    wait_for_reads(address, "the window's first reads")
    if exit_node(address)[0] == "":
        raise Failed("the fake uses no exit node to turn off")
    join(networkmanager, "Home")
    wait_until("the exit node off", lambda: exit_node(address) == ("", ""))
    wait_for_reads(address, "the reads after the exit node went off")
    join(networkmanager, "Cafe")
    wait_until("Automatic on", lambda: exit_node(address)[1] == "any")
    wait_for_reads(address, "the reads after Automatic went on")
    quit_tailspin(bus, app_id, tailspin)


def tray_click(bus, pid, label):
    """Clicks the item of the tray icon's menu whose label starts with label, as a tray does: the
    icon goes by a name with Tailspin's process ID in it, on a connection of its own, and the
    item's ID is in its menu's layout. Returns time.monotonic() as the click went, before Tailspin
    had it."""
    icon = [n for n in bus_names(bus) if n.startswith("org.kde.StatusNotifierItem-%d-" % pid)]
    if len(icon) != 1:
        raise Failed("Tailspin's tray icon isn't alone on the bus: %r" % icon)
    # "--", so that gdbus takes -1, all of the menu's depth, for an argument, not an option.
    layout = gdbus(bus, icon[0], "/MenuBar", "com.canonical.dbusmenu.GetLayout", "--", "0", "-1",
                   "[]")
    item = re.search(r"\((\d+), \{[^{}]*'label': <'%s" % re.escape(label), layout or "")
    if item is None:
        raise Failed("the tray icon's menu has no %s: %r" % (label, layout))
    clicked = time.monotonic()
    if gdbus(bus, icon[0], "/MenuBar", "com.canonical.dbusmenu.Event", "--", item.group(1),
             "clicked", "<int32 0>", "0") is None:
        raise Failed("the tray icon's menu refused a click on %s" % label)
    return clicked


def close_to_tray(x, window, bus, app_id):
    """Gives the window the focus, as clicked, then closes it into the tray, as its close button
    does, the window manager taking its state away as it hides: GTK before 4.18 keeps it active."""
    x.focus(window)
    wait_until("the window to have the focus", lambda: x.focused() == window)
    x.close(window)
    wait_until("the window to hide in the tray", lambda: not x.shown(window), 10)
    x.withdrawn(window)
    if not window_open(bus, app_id):
        raise Failed("closing the window ended Tailspin, though a tray shows its icon")


def check_tray_closed(bus, address, start_tailspin, tells_focus):
    """The test, Tailspin run a tenth time, hidden in the tray, the test acting as a window manager
    that gives the focus and tells which window has it, or an eleventh time, as one that doesn't
    tell it, as Openbox doesn't: its window, shown from the tray's menu, given the focus and closed
    into the tray, which GTK before 4.18 has still active, shows again for This Device, which
    copies the address once the window has the focus, not before; closed again, it shows again to
    say why a connect from the tray's menu failed, and no notification says it."""
    x = X11()
    try:
        x.act_as_window_manager(tells_focus)  # before Tailspin starts, as GTK reads it then
        tailspin = start_tailspin()
        app_id = wait_for_window(bus, tailspin)
        wait_until("the window's first reads", lambda: requested(address, SERVICES))
        # Still hidden once a hidden start would have shown it, had no tray taken the icon: so a
        # tray has it, and closing the window hides it there, where before it would end Tailspin.
        time.sleep(HIDDEN_WAIT_SECONDS)
        if any(x.shown(w) for w in x.windows(tailspin.pid)):
            raise Failed("Tailspin showed its window, started hidden, as if no tray had its icon")
        tray_click(bus, tailspin.pid, "_Open Tailspin")
        wait_until("the window to show from the tray's menu",
                   lambda: any(x.shown(w) for w in x.windows(tailspin.pid)))
        window = [w for w in x.windows(tailspin.pid) if x.shown(w)][0]
        close_to_tray(x, window, bus, app_id)
        # This Device shows the window, which has the focus once the window manager gives it, as
        # the test does a moment later; the address is copied then, within the few seconds This
        # Device waits for it from the click.
        clicked = tray_click(bus, tailspin.pid, "This _Device: ")
        wait_until("the window to show for This Device", lambda: x.shown(window))
        time.sleep(COPY_GRACE_SECONDS)
        if x.clipboard_pid() == tailspin.pid:
            raise Failed("This Device copied the address before the window had the focus")
        late = time.monotonic() - clicked
        if late > COPY_FOCUS_BY_SECONDS:
            raise Failed("the test was %.1f s from This Device's click to giving the window the "
                         "focus, too late to check the copy, as This Device waits %d s for the "
                         "focus: the machine ran the test too slowly"
                         % (late, THIS_DEVICE_WAIT_SECONDS))
        x.focus(window)
        wait_until("This Device to copy the address once the window had the focus",
                   lambda: x.clipboard_pid() == tailspin.pid, COPY_CHECK_SECONDS)
        close_to_tray(x, window, bus, app_id)
        # The connect reads tailscaled's state first, which then fails.
        set_state(address, {"state": "stopped", "broken_prefs": True})
        tray_click(bus, tailspin.pid, "_Connected")
        wait_until("the window to show again, as the connect from the tray's menu failed",
                   lambda: x.shown(window))
    finally:
        x.close_display()
    if changes(address):
        raise Failed("the connect from the tray's menu sent a change, though it couldn't read "
                     "tailscaled's settings")
    quit_tailspin(bus, app_id, tailspin)


def check_watched(bus, address, tailspin):
    """The test, Tailspin run a twelfth time, hidden in the tray, its window taken for active as GTK
    before 4.18 has it, watching the laptop, exit-amsterdam and the phone: the laptop going offline
    is told of; the phone online past the hold, with no traffic to it, as a sleeping laptop wakes
    for a while, then offline again, isn't; exit-amsterdam reached
    straight is; and the laptop online again, through a peer relay, is, with the way; then
    exit-amsterdam relayed while this device is out of touch with the control server isn't, nor
    reached straight once it's back; and relayed once it's back, it is."""
    app_id = wait_for_window(bus, tailspin)
    # The way traffic goes to each device is taken as told once it has lasted, with nothing told.
    wait_for_reads(address, "the window's first reads, as the devices' ways last", WATCH_HOLD_READS)
    watched_change(address, {"id": "nLaptop2CNTRL", "online": False})
    # Online, idle, for longer than the hold, though not the idle one, and then offline again: as a
    # sleeping device wakes a while, neither is told.
    watched_change(address, {"id": "nPhone6CNTRL", "online": True})
    watched_change(address, {"id": "nPhone6CNTRL", "online": False})
    watched_change(address, {"id": "nExit3CNTRL", "cur_addr": "203.0.113.30:41641"})
    watched_change(address, {"id": "nLaptop2CNTRL", "online": True, "cur_addr": "",
                             "peer_relay": "203.0.113.9:7777:vni:3"})
    # Out of touch with the control server, as this device is without its own network, when
    # tailscaled falls back to DERP for traffic that went straight: no change of exit-amsterdam's.
    change_peer(address, {"id": "nSelf1CNTRL", "online": False})
    watched_change(address, {"id": "nExit3CNTRL", "cur_addr": ""})
    change_peer(address, {"id": "nExit3CNTRL", "cur_addr": "203.0.113.30:41641"})
    watched_change(address, {"id": "nSelf1CNTRL", "online": True})
    # Back in touch, relayed by DERP again: told.
    watched_change(address, {"id": "nExit3CNTRL", "cur_addr": ""})
    quit_tailspin(bus, app_id, tailspin)


def watching(address):
    """Whether Tailspin watches the fake's event stream."""
    status, body = request(address, "GET", "/fake/watchers")
    return status == 200 and len(json.loads(body)) == 1


def settled_reads(address, quiet=1.5):
    """Waits till the window has read nothing for quiet seconds; returns how many reads it made."""
    deadline = time.monotonic() + TIMEOUT_SECONDS
    reads, since = status_reads(address), time.monotonic()
    while time.monotonic() - since < quiet:
        if time.monotonic() > deadline:
            raise Failed("the window kept reading tailscaled's state")
        time.sleep(0.25)
        now = status_reads(address)
        if now != reads:
            reads, since = now, time.monotonic()
    return reads


def settled_requests(address, quiet):
    """Waits till the fake has had no request for quiet seconds, longer than any of a read's takes,
    so that no read is under way; returns how many requests it had."""
    deadline = time.monotonic() + TIMEOUT_SECONDS
    made, since = len(requests_made(address)), time.monotonic()
    while time.monotonic() - since < quiet:
        if time.monotonic() > deadline:
            raise Failed("the window kept making requests of tailscaled")
        time.sleep(0.25)
        now = len(requests_made(address))
        if now != made:
            made, since = now, time.monotonic()
    return made


def check_live(bus, address, tailspin):
    """The test, Tailspin run a fourteenth time, hidden in the tray, its window taken for active as
    in the sixth, watching the laptop, exit-amsterdam and the phone, and reading on its own only
    once a minute, against a tailscaled 1.104 with a file waiting, which each of its messages says:
    it watches the event stream, and reads within seconds as it says the laptop went offline; not
    as it says home-router went offline a moment later, but as the laptop's change has lasted,
    though no message says so, which tells of it; and as it says another app disconnected, which
    tells of that."""
    app_id = wait_for_window(bus, tailspin)
    wait_until("Tailspin watching tailscaled's event stream", lambda: watching(address))
    # Its first reads: as it starts, as the stream's first message says the state, and as the ways
    # traffic goes to the laptop and exit-amsterdam, first known, have lasted; then none.
    wait_until("the window's first reads", lambda: status_reads(address) >= 3,
               WATCH_HOLD_SECONDS + LIVE_SECONDS)
    reads = settled_reads(address)
    change_peer(address, {"id": "nLaptop2CNTRL", "online": False})
    wait_until("the read the laptop's going offline calls for",
               lambda: status_reads(address) > reads, LIVE_SECONDS)
    # Read with the next read, as the read the laptop's change called for began within Refresh
    # Every's seconds, though the message says a file waits.
    change_peer(address, {"id": "nRouter5CNTRL", "online": False})
    wait_until("the read as the laptop's going offline has lasted",
               lambda: status_reads(address) > reads + 1, WATCH_HOLD_SECONDS + LIVE_SECONDS)
    # Settled, so that the window has shown that read, and told of the laptop, before the next.
    settled = settled_reads(address)
    if settled != reads + 2:
        raise Failed("the window read tailscaled's state %d times as the laptop, then home-router, "
                     "went offline, not twice" % (settled - reads))
    status, _ = request(address, *EDIT, json.dumps({"WantRunning": False, "WantRunningSet": True}))
    if status != 200:
        raise Failed("the fake refused the test's change: status %d" % status)
    wait_until("the read another app's disconnect calls for",
               lambda: status_reads(address) > settled, LIVE_SECONDS)
    settled_reads(address)  # shown, and told of, before Tailspin quits
    quit_tailspin(bus, app_id, tailspin)


def reads_whole(address):
    """Whether each read of tailscaled's state the fake had, but one still under way, read the
    prefs too, not the status alone."""
    whole = True
    for made in [(r["method"], r["path"]) for r in requests_made(address)]:
        if made == STATUS:
            if not whole:
                return False
            whole = False
        elif made == PREFS:
            whole = True
    return True


def check_too_old(bus, address, tailspin):
    """The test, Tailspin run a fifteenth time, hidden in the tray, reading every 10 seconds,
    watching the laptop, exit-amsterdam and the phone, against a tailscaled 1.32, which has no event
    stream: it asks for it, and reads everything all the same, as the ways traffic goes to the
    devices, first known, have lasted, which the watched devices' timer reads for, and as the poll
    does, which tells of another app's disconnect."""
    app_id = wait_for_window(bus, tailspin)
    wait_until("the window's first read", lambda: status_reads(address) >= 1)
    wait_until("the read as the ways traffic goes to the devices watched have lasted",
               lambda: status_reads(address) >= 2, WATCH_HOLD_SECONDS + LIVE_SECONDS)
    if not any(r["path"].startswith("/localapi/v0/watch-ipn-bus") for r in requests_made(address)):
        raise Failed("Tailspin didn't ask for tailscaled's event stream")
    # Two more reads, the poll's, so that each read before, the timer's too, has a read after it.
    another_app(address, False)
    if not reads_whole(address):
        raise Failed("the window read tailscaled's status alone, though it has no event stream")
    quit_tailspin(bus, app_id, tailspin)


def check_dropped(bus, address, tailspin):
    """The test, Tailspin run a sixteenth time, hidden in the tray, reading on its own only once a
    minute, against a tailscaled 1.104 that takes a while over each read: as the event stream says
    home-router went offline, the window reads the status and the services; as it says, during that
    read, that the system policy changed, it drops the read, which would show the policy it had, and
    reads the status, the services and the policy then."""
    app_id = wait_for_window(bus, tailspin)
    wait_until("Tailspin watching tailscaled's event stream", lambda: watching(address))
    # Its first reads: as it starts, and as the stream's first message says the state; then none,
    # each request of the last done.
    wait_until("the window's first reads", lambda: status_reads(address) >= 2)
    mark = settled_requests(address, 4 * SLOW_READ_SECONDS)
    reads = status_reads(address)
    change_peer(address, {"id": "nRouter5CNTRL", "online": False})
    wait_until("the read home-router's going offline calls for",
               lambda: status_reads(address) > reads, LIVE_SECONDS)
    status, _ = request(address, "POST", "/fake/syspolicy", json.dumps({"UpdateMenu": "hide"}))
    if status != 200:
        raise Failed("the fake didn't change its policy: status %d" % status)
    settled_requests(address, 4 * SLOW_READ_SECONDS)
    read = [made for made in [(r["method"], r["path"]) for r in requests_made(address)[mark:]]
            if made in (STATUS, SERVICES, POLICY)]
    if read != [STATUS, SERVICES, STATUS, SERVICES, POLICY]:
        raise Failed("as home-router went offline, and the policy changed during the read that "
                     "called for, the window read %r, not the status and the services, then "
                     "those again with the policy" % read)
    quit_tailspin(bus, app_id, tailspin)


def check_poll(bus, address, tailspin):
    """The test, Tailspin run a seventeenth time, hidden in the tray, reading every 5 seconds,
    against a tailscaled 1.104, whose event stream it watches: as another app changes a setting a
    second after a read of the poll's, the stream says so, and the window reads everything; and the
    poll reads again within 7.5 seconds of that read, which read what the stream doesn't carry, as
    it counts from it, not nearly 9 seconds after, at the tick after next of a poll that kept its
    ticks."""
    app_id = wait_for_window(bus, tailspin)
    wait_until("Tailspin watching tailscaled's event stream", lambda: watching(address))
    # Its first reads: as it starts, and as the stream's first message says the state.
    wait_until("the window's first reads", lambda: status_reads(address) >= 2)
    reads = status_reads(address)
    wait_until("a read of the poll's", lambda: status_reads(address) > reads,
               POLL_SECONDS + LIVE_SECONDS)
    time.sleep(1)
    reads = status_reads(address)
    status, _ = request(address, *EDIT, json.dumps({"ExitNodeAllowLANAccess": True,
                                                    "ExitNodeAllowLANAccessSet": True}))
    if status != 200:
        raise Failed("the fake refused the test's change: status %d" % status)
    wait_until("the read another app's change calls for", lambda: status_reads(address) > reads,
               LIVE_SECONDS)
    # The poll's read comes 5 seconds after, give or take the second GLib's timer rounds to: a poll
    # that kept its ticks would wait till nearly 9.
    wait_until("the poll's read, 5 seconds after the read of everything",
               lambda: status_reads(address) > reads + 1, POLL_SECONDS + 2.5)
    quit_tailspin(bus, app_id, tailspin)


def prefs_reads(address):
    """How many prefs reads the fake has had since its state was last set: one in each of the
    window's reads of everything, as no other read of its reads the prefs."""
    return [(r["method"], r["path"]) for r in requests_made(address)].count(PREFS)


def check_full(bus, address, tailspin):
    """The test, Tailspin run an eighteenth time, hidden in the tray, reading every 40 seconds,
    against a tailscaled 1.104, whose event stream it watches, nothing changing: it reads everything
    within a minute of its last read of everything, with its poll's first read, 40 seconds on, as
    the minute would go by before the poll's next, 80 seconds on, and makes no other read before
    it."""
    app_id = wait_for_window(bus, tailspin)
    wait_until("Tailspin watching tailscaled's event stream", lambda: watching(address))
    # Its first reads of everything: as it starts, and as the stream's first message says the state.
    wait_until("the window's first reads", lambda: prefs_reads(address) >= 2)
    reads, everything = status_reads(address), prefs_reads(address)
    wait_until("the read of everything within a minute of the last",
               lambda: prefs_reads(address) > everything, FULL_READ_SECONDS + 5)
    if status_reads(address) != reads + 1:
        raise Failed("the window read tailscaled's state %d times till it read everything again, "
                     "not once" % (status_reads(address) - reads))
    quit_tailspin(bus, app_id, tailspin)


DRIVE_READ = ("GET", "/localapi/v0/drive/shares")


def drive_reads(address):
    """How many reads of Taildrive's shares the fake has had since its state was last set."""
    return [(r["method"], r["path"]) for r in requests_made(address)].count(DRIVE_READ)


def check_drive_attribute(bus, address, tailspin):
    """The test, Tailspin run a nineteenth time, hidden in the tray, reading every 5 seconds,
    against a tailscaled 1.104 that shares no folder: as the tailnet's policy takes the
    drive:share attribute from this device, and gives it back, tailscaled's event stream says
    nothing of Taildrive's shares, which are none either way, but the window reads them within
    seconds, as the attribute in the status changes, without reading everything."""
    app_id = wait_for_window(bus, tailspin)
    wait_until("Tailspin watching tailscaled's event stream", lambda: watching(address))
    # Its first reads of everything: as it starts, and as the stream's first message says the state.
    wait_until("the window's first reads", lambda: prefs_reads(address) >= 2)
    settled_requests(address, 1)
    everything = prefs_reads(address)
    for given in (False, True):
        reads = drive_reads(address)
        status, _ = request(address, "POST", "/fake/self-caps", json.dumps({"drive:share": given}))
        if status != 200:
            raise Failed("the fake didn't change this device's capabilities: status %d" % status)
        wait_until("the read of Taildrive's shares as the drive:share attribute %s" %
                   ("came back" if given else "went"),
                   lambda: drive_reads(address) > reads, POLL_SECONDS + LIVE_SECONDS)
    if prefs_reads(address) != everything:
        raise Failed("the window read everything as the drive:share attribute changed, not the "
                     "shares alone")
    quit_tailspin(bus, app_id, tailspin)


def check_flatpak(bus, address, tailspin):
    """The test, Tailspin run a twenty-second time, as in a Flatpak, as TAILSPIN_TEST_FLATPAK has the
    tests' build take itself, hidden in the tray: its icon, which a Flatpak's sandbox lets own no name of its own,
    registers by its connection's unique name, so that no org.kde.StatusNotifierItem name is
    Tailspin's, and the tray takes it, as the window stays hidden past a hidden start's wait; Open
    in Files asks the file manager to open Taildrive's address, as no portal opens a dav: address;
    and the click on a notification of files received, which the desktop's portal hands to the
    application's open-notification action, shows the window."""
    x = X11()
    try:
        app_id = wait_for_window(bus, tailspin)
        wait_for_reads(address, "the reads past a hidden start's wait for a tray", HIDDEN_WAIT_READS)
        if any(x.shown(w) for w in x.windows(tailspin.pid)):
            raise Failed("Tailspin, as in a Flatpak, showed its window, started hidden, as if no tray "
                         "had its icon")
        icons = [n for n in bus_names(bus) if n.startswith("org.kde.StatusNotifierItem-%d-" % tailspin.pid)]
        if icons:
            raise Failed("Tailspin, as in a Flatpak, owned a name for its tray icon: %r" % icons)
        if gdbus(bus, app_id, actions_path(app_id), "org.gtk.Actions.Activate", "open-shared-folders",
                 "[]", "{}") is None:
            raise Failed("the window refused Open in Files")
        activate(bus, app_id, "open-notification", "'files'")
        wait_until("the window to show for the notification's click",
                   lambda: any(x.shown(w) for w in x.windows(tailspin.pid)))
    finally:
        x.close_display()
    quit_tailspin(bus, app_id, tailspin)


def actions_path(app_id):
    """Where the window's actions are on D-Bus: at the application's path, and window/1 for the
    first window, as window_open has them."""
    return "/" + app_id.replace(".", "/") + "/window/1"


def search_provider(bus, app_id, method, *args):
    """Calls the desktop's search provider of the Tailspin running, as GNOME Shell does: what gdbus
    prints of the answer, or None for an error. Its .ini file names Tailspin's own ID's path, and
    this Tailspin, of the fake's address, has an ID of its own, which has it below its own path."""
    return gdbus(bus, app_id, "/" + app_id.replace(".", "/") + "/SearchProvider",
                 SEARCH_PROVIDER + "." + method, *args)


def searched(bus, app_id, words):
    """What the desktop's search finds for words, as GNOME Shell asks as they're typed."""
    return search_provider(bus, app_id, "GetInitialResultSet", repr(words.split()))


def check_search(bus, address, tailspin, settings):
    """The test, Tailspin run a twentieth time, hidden in the tray, the devices offline hidden, as
    settings, its settings file, says: the desktop's search finds what its window shows, as it
    changes; choosing a device in it shows the window, at the device's page, whose pin button then
    pins that device; and the search's own icon for Tailspin shows the window again, searching."""
    x = X11()
    try:
        app_id = wait_for_window(bus, tailspin)
        wait_until("the desktop's search to find the laptop",
                   lambda: searched(bus, app_id, "laptop") == LAPTOP_FOUND)
        change_peer(address, {"id": "nLaptop2CNTRL", "online": False})
        wait_until("the desktop's search to find no laptop, offline and hidden",
                   lambda: searched(bus, app_id, "laptop") == NOTHING_FOUND)
        change_peer(address, {"id": "nLaptop2CNTRL", "online": True})
        wait_until("the desktop's search to find the laptop again",
                   lambda: searched(bus, app_id, "laptop") == LAPTOP_FOUND)
        if any(x.shown(w) for w in x.windows(tailspin.pid)):
            raise Failed("Tailspin showed its window, started hidden, before a search's result was "
                         "chosen")
        if search_provider(bus, app_id, "ActivateResult", "'device:nRouter5CNTRL'", "['home']",
                           "0") is None:
            raise Failed("the desktop's search couldn't choose home-router")
        wait_until("the window to show for the device chosen in the desktop's search",
                   lambda: any(x.shown(w) for w in x.windows(tailspin.pid)))
        window = [w for w in x.windows(tailspin.pid) if x.shown(w)][0]
        # The page shown is the device's: its pin button, which the window offers on D-Bus with its
        # other actions, pins it.
        if gdbus(bus, app_id, actions_path(app_id), "org.gtk.Actions.SetState", "pin", "<true>",
                 "{}") is None:
            raise Failed("the window's pin button couldn't be pressed over D-Bus")

        def pinned():
            with open(settings, encoding="utf-8") as f:
                return "\nPinned=nRouter5CNTRL;\n" in f.read()

        wait_until("the page shown, home-router's, to pin home-router", pinned)
        x.close(window)
        wait_until("the window to hide in the tray", lambda: not x.shown(window), 10)
        if search_provider(bus, app_id, "LaunchSearch", "['home']", "0") is None:
            raise Failed("the desktop's search couldn't search in Tailspin")
        wait_until("the window to show for the desktop's search", lambda: x.shown(window))
    finally:
        x.close_display()
    quit_tailspin(bus, app_id, tailspin)
    return app_id


def quit_started(bus, app_id):
    """Quits a Tailspin D-Bus started, which has its window, as Quit in its menu does: it ends at
    once, as it's not D-Bus's to start again, nor its own process to wait for."""
    if gdbus(bus, app_id, "/" + app_id.replace(".", "/"), "org.gtk.Actions.Activate", "quit",
             "[]", "{}") is None:
        raise Failed("Tailspin, started by D-Bus, couldn't be asked to quit")
    wait_until("Tailspin, started by D-Bus, to end at once with its window",
               lambda: not running(bus, app_id), 5)


def check_started(command, config, env, address, app_id, folder, settings):
    """The test, Tailspin started a twenty-first time, by D-Bus, for the desktop's search: on a bus
    of its own, started with config and a folder of D-Bus service files in folder, whose service
    file for app_id, Tailspin's ID for the fake's address, starts COMMAND with
    --gapplication-service, as the installed one starts tailspin, and with --socket for the fake,
    with env, the search finds the laptop, with no window; Tailspin quits 10 seconds after the
    search's last call; started again, choosing home-router opens the window at its page, once it
    has read tailscaled's state, which its pin button then pins, settings says; and Tailspin runs
    on with the window, and ends at once as it quits; started again, choosing the nas service opens
    the window at its page, which the pin button pins too; started again, the search's own icon for
    Tailspin shows the window; and started once more, a tailspin --hidden handed to it starts it
    hidden, its window made but not shown; and started once more by the application's
    open-notification action, as the desktop's portal activates it for a click on a notification,
    the window shows."""
    services = os.path.join(folder, "services")
    os.makedirs(services)
    with open(os.path.join(services, app_id + ".service"), "w", encoding="utf-8") as f:
        f.write("[D-BUS Service]\nName=%s\nExec=%s --socket %s --gapplication-service\n"
                % (app_id, shlex.quote(os.path.abspath(command)), address))
    bus_config = os.path.join(folder, "bus.conf")
    with open(bus_config, "w", encoding="utf-8") as f:
        f.write('<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"\n'
                ' "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">\n'
                "<busconfig>\n  <include>%s</include>\n  <servicedir>%s</servicedir>\n"
                "</busconfig>\n" % (os.path.abspath(config), services))
    # What the bus starts gets its environment, and the bus's own address as the session bus's;
    # and its stderr, where dbus-daemon doesn't send it to the journal.
    err_path = os.path.join(folder, "stderr")
    with open(err_path, "w", encoding="utf-8") as err:
        daemon = subprocess.Popen(["dbus-daemon", "--config-file=" + bus_config, "--nofork",
                                   "--print-address=1"], stdout=subprocess.PIPE, stderr=err,
                                  text=True, env=env)
    try:
        bus = daemon.stdout.readline().strip()
        if not bus:
            raise Failed("the bus that starts Tailspin didn't start")
        if running(bus, app_id):
            raise Failed("Tailspin ran on the bus before a search started it")
        found = searched(bus, app_id, "laptop")
        last = time.monotonic()
        if found != LAPTOP_FOUND:
            raise Failed("the desktop's search, starting Tailspin, found %r, not the laptop" % found)
        if window_open(bus, app_id):
            raise Failed("Tailspin, started for the desktop's search, opened its window")
        time.sleep(SEARCH_SERVICE_SECONDS / 2)
        if not running(bus, app_id):
            raise Failed("Tailspin, started for the desktop's search, quit within %d seconds of the "
                         "search's last call" % (SEARCH_SERVICE_SECONDS / 2))
        wait_until("Tailspin, started for the desktop's search, to quit",
                   lambda: not running(bus, app_id), SEARCH_SERVICE_SECONDS + 10)
        if time.monotonic() - last < SEARCH_SERVICE_SECONDS - 1:
            raise Failed("Tailspin, started for the desktop's search, quit %.1f s after the "
                         "search's last call, not %d" % (time.monotonic() - last,
                                                          SEARCH_SERVICE_SECONDS))
        # Started again, by the search's first call; choosing a device opens the window, at its page
        # once the window has read tailscaled's state, as it hasn't as it opens.
        if searched(bus, app_id, "home router") is None:
            raise Failed("the desktop's search couldn't start Tailspin again")
        if search_provider(bus, app_id, "ActivateResult", "'device:nRouter5CNTRL'", "['home']",
                           "0") is None:
            raise Failed("the desktop's search couldn't choose home-router")
        wait_until("the window to open for the device chosen", lambda: window_open(bus, app_id))

        def pinnable():
            """Whether the pin button is enabled, as it is for another device's page."""
            described = gdbus(bus, app_id, actions_path(app_id), "org.gtk.Actions.Describe", "pin")
            return described is not None and described.startswith("((true,")

        wait_until("the window's first read to show a page its pin button pins", pinnable)
        if gdbus(bus, app_id, actions_path(app_id), "org.gtk.Actions.SetState", "pin", "<true>",
                 "{}") is None:
            raise Failed("the window's pin button couldn't be pressed over D-Bus")

        def pinned(line):
            with open(settings, encoding="utf-8") as f:
                return "\n" + line + "\n" in f.read()

        wait_until("the page the window opened at, home-router's, to pin home-router",
                   lambda: pinned("Pinned=nRouter5CNTRL;"))
        time.sleep(SEARCH_SERVICE_SECONDS + 2)
        if not window_open(bus, app_id):
            raise Failed("Tailspin, its window opened from the desktop's search, quit as if it had "
                         "none")
        # With its window, it's the user's Tailspin, which Quit ends at once, not 10 seconds on.
        quit_started(bus, app_id)
        # Started again, choosing a service opens the window at its page, once it has read
        # tailscaled's state, which the pin button then pins after home-router.
        if searched(bus, app_id, "nas") is None:
            raise Failed("the desktop's search couldn't start Tailspin to find a service")
        if search_provider(bus, app_id, "ActivateResult", "'service:svc:nas'", "['nas']",
                           "0") is None:
            raise Failed("the desktop's search couldn't choose the nas service")
        wait_until("the window to open for the service chosen", lambda: window_open(bus, app_id))
        wait_until("the window's first read to show the service's page, which its pin button pins",
                   pinnable)
        if gdbus(bus, app_id, actions_path(app_id), "org.gtk.Actions.SetState", "pin", "<true>",
                 "{}") is None:
            raise Failed("the window's pin button couldn't be pressed over D-Bus")
        wait_until("the page the window opened at, the nas service's, to pin it",
                   lambda: pinned("Pinned=nRouter5CNTRL;svc:nas;"))
        quit_started(bus, app_id)
        # Started again, the search's own icon for Tailspin shows its window, searching.
        if searched(bus, app_id, "home") is None:
            raise Failed("the desktop's search couldn't start Tailspin to search in it")
        if search_provider(bus, app_id, "LaunchSearch", "['home']", "0") is None:
            raise Failed("the desktop's search couldn't search in Tailspin")
        x = X11()
        try:
            wait_until("the window to show for the search in Tailspin",
                       lambda: any(x.shown(w) for w in x.windows()))
        finally:
            x.close_display()
        quit_started(bus, app_id)
        # Started again by a search, with no window, it starts hidden for a Tailspin started with
        # --hidden, which hands its start over, as that one would have started: the icon on, it
        # shows the window only once 10 seconds have gone by without a tray, which this bus hasn't.
        with open(settings, "w", encoding="utf-8") as f:
            f.write(SETTINGS_TRAY_SLOW)
        if searched(bus, app_id, "laptop") != LAPTOP_FOUND:
            raise Failed("the desktop's search couldn't start Tailspin a third time")
        hidden = subprocess.run([command, "--socket", address, "--hidden"],
                                env=dict(env, DBUS_SESSION_BUS_ADDRESS=bus), capture_output=True,
                                text=True, timeout=30)
        if hidden.returncode != 0:
            raise Failed("tailspin --hidden, handed to the Tailspin the search started, failed: "
                         "status %d, %r" % (hidden.returncode, hidden.stderr))
        wait_until("the window made for the hidden start", lambda: window_open(bus, app_id))
        time.sleep(2)
        x = X11()
        try:
            if any(x.shown(w) for w in x.windows()):
                raise Failed("Tailspin, started by the desktop's search, showed its window for a "
                             "start with --hidden")
        finally:
            x.close_display()
        quit_started(bus, app_id)
        # Started by D-Bus for a click on a notification, as the desktop's portal activates the
        # application's open-notification action while Tailspin doesn't run: it shows its window.
        activate(bus, app_id, "open-notification", "'files'")
        x = X11()
        try:
            wait_until("the window to show for the notification's click",
                       lambda: any(x.shown(w) for w in x.windows()))
        finally:
            x.close_display()
        quit_started(bus, app_id)
    finally:
        # Its connection to the bus closes with the bus, which ends a Tailspin still running.
        daemon.terminate()
        try:
            daemon.wait(timeout=10)
        except subprocess.TimeoutExpired:
            daemon.kill()
            daemon.wait()
        with open(err_path, encoding="utf-8", errors="replace") as f:
            said = f.read()
        sys.stderr.write(said)
    problems = [l for l in said.splitlines() if GLIB_PROBLEM.search(l)]
    if problems:
        raise Failed("Tailspin, started by D-Bus, logged: " + "; ".join(problems))


def start_notifications(program, bus):
    """Starts the stand-in for the desktop's notification server, once it owns its name."""
    notifications = subprocess.Popen([program, bus], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     text=True)
    if notifications.stdout.readline() != "ready\n":
        notifications.stdin.close()
        notifications.wait()
        raise Failed("the stand-in for the notification server didn't start")
    return notifications


def stop_notifications(notifications):
    """Stops the stand-in: the notifications it was asked to show, as (application, summary,
    body, desktop entry); and the folders the file manager was asked to show, as (URI..., startup
    ID)."""
    notifications.stdin.close()
    try:
        notifications.wait(timeout=10)
    except subprocess.TimeoutExpired:
        notifications.kill()
        notifications.wait()
    lines = [[codecs.escape_decode(field.encode("ascii"))[0].decode("utf-8")
              for field in line.split("\t")]
             for line in notifications.stdout.read().splitlines()]
    return ([tuple(fields) for fields in lines if fields[0] != "folders"],
            [tuple(fields[1:]) for fields in lines if fields[0] == "folders"])


def start_networkmanager(program, bus):
    """Starts the stand-in for NetworkManager, once it owns its name, the computer on no network."""
    networkmanager = subprocess.Popen([program, bus], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                      text=True)
    if networkmanager.stdout.readline() != "ready\n":
        networkmanager.stdin.close()
        networkmanager.wait()
        raise Failed("the stand-in for NetworkManager didn't start")
    return networkmanager


def main():
    if len(sys.argv) != 6:
        sys.exit("usage: window_test.py TAILSPIN DBUS_CONFIG NOTIFICATIONS NETWORKMANAGER POLICY")
    if not os.environ.get("DISPLAY"):
        sys.exit("window_test: needs an X display, such as Xvfb's")
    try:
        x = X11()
    except Failed as e:
        sys.exit("window_test: " + str(e))
    managed = x.window_manager_runs()
    x.close_display()
    if managed:  # whose root window's properties the last runs would take over
        sys.exit("window_test: needs an X display that no window manager runs on, such as Xvfb's")
    command, config, notifier, network_manager, policy = sys.argv[1:]
    sys.stdout.reconfigure(line_buffering=True)  # keep stdout in step with stderr in logs
    if os.path.exists(policy):  # one that locks exit nodes would refuse the second run's
        os.remove(policy)

    problems = []
    shown = folders = None
    with tempfile.TemporaryDirectory(prefix="tailspin-window-test-") as folder:
        os.makedirs(os.path.join(folder, "config", "tailspin"))

        def write_settings(text):
            """Gives the runs to come these settings."""
            with open(os.path.join(folder, "config", "tailspin", "settings.ini"), "w",
                      encoding="utf-8") as f:
                f.write(text)

        write_settings(SETTINGS)
        bus_daemon = subprocess.Popen(
            ["dbus-daemon", "--config-file=" + config, "--nofork", "--print-address=1"],
            stdout=subprocess.PIPE,
            text=True,
        )
        fake = subprocess.Popen(
            [sys.executable, FAKE, "--listen", "tcp:127.0.0.1:0"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            text=True,
        )
        notifications = None
        networkmanager = None
        runs = []  # each Tailspin run, and the file its stderr goes to
        commands = []  # each command line run
        try:
            bus = bus_daemon.stdout.readline().strip()
            line = fake.stdout.readline().strip()
            if not bus or not line.startswith("LISTENING tcp:"):
                raise Failed("dbus-daemon or the fake tailscaled didn't start: %r, %r" % (bus, line))
            address = line[len("LISTENING ") :]
            notifications = start_notifications(notifier, bus)
            set_state(address, {"state": "stopped"})
            env = dict(os.environ, **ENVIRONMENT)
            # The test's bus for the system's too, where no NetworkManager is but its stand-in.
            env.update(DBUS_SESSION_BUS_ADDRESS=bus, DBUS_SYSTEM_BUS_ADDRESS=bus,
                       GIO_USE_VFS="local", XDG_CONFIG_HOME=os.path.join(folder, "config"))
            for name in ("TAILSPIN_SOCKET", "WAYLAND_DISPLAY"):
                env.pop(name, None)

            def start(*arguments, **extra):
                """Runs Tailspin with its window, and these arguments, its stderr kept for the end."""
                err_path = os.path.join(folder, "stderr-%d" % len(runs))
                with open(err_path, "w", encoding="utf-8") as err:
                    tailspin = subprocess.Popen([command, "--socket", address, *arguments],
                                                env=dict(env, **extra),
                                                stdout=subprocess.DEVNULL, stderr=err)
                runs.append((tailspin, err_path))
                return tailspin

            def command_line(*args):
                """Runs Tailspin's command line with these arguments, its output piped."""
                commands.append(subprocess.Popen([command, "--socket", address, *args], env=env,
                                                 stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                                 text=True))
                return commands[-1]

            check(bus, address, start())
            set_state(address, {"state": "stopped"})  # the reads quick again, for the window's first
            check_failures(bus, address, start(), command_line)
            set_state(address, {"state": "running"})
            write_settings(SETTINGS_NOTIFY)
            check_notifications(bus, address, start(TAILSPIN_TEST_ACTIVE="0"), notifications)
            set_state(address, {"state": "running"})  # logged in again, no file waiting
            received = os.path.join(folder, "received")
            os.mkdir(received)
            write_settings(SETTINGS_SAVE % received)
            check_saved(bus, address, start(TAILSPIN_TEST_ACTIVE="0"), received)
            write_settings(SETTINGS_QUIET + WATCHED)
            check_quiet(bus, address, start(TAILSPIN_TEST_ACTIVE="0"))
            write_settings(SETTINGS_TRAY)
            check_tray(bus, address, start("--hidden", TAILSPIN_TEST_ACTIVE="1"))
            write_settings(SETTINGS_MINI + WATCHED)
            check_mini(bus, address, start(TAILSPIN_TEST_ACTIVE="1"))
            set_state(address, {"state": "running"})  # logged in again
            check_mini_inactive(bus, address, start(TAILSPIN_TEST_ACTIVE="0"))
            write_settings(SETTINGS_NOTIFY + WATCHED)
            check_active(bus, address, start(TAILSPIN_TEST_ACTIVE="1"))
            write_settings(SETTINGS_TRAY_SLOW)
            set_state(address, {"state": "stopped"})
            check_tray_closed(bus, address, lambda: start("--hidden"), True)
            set_state(address, {"state": "stopped"})
            check_tray_closed(bus, address, lambda: start("--hidden"), False)
            set_state(address, {"state": "running"})
            write_settings(SETTINGS_TRAY + WATCHED)
            check_watched(bus, address, start("--hidden", TAILSPIN_TEST_ACTIVE="1"))
            set_state(address, {"state": "running"})  # the exit node the fixture's prefs use
            write_settings(SETTINGS_NETWORKS)
            networkmanager = start_networkmanager(network_manager, bus)
            check_networks(bus, address, start("--hidden", TAILSPIN_TEST_ACTIVE="1"),
                           networkmanager)
            set_state(address, {"state": "running", "version": "1.104.7",
                                "waiting": [{"name": "waiting.txt", "size": 3}]})
            write_settings(SETTINGS_LIVE + WATCHED)
            check_live(bus, address, start("--hidden", TAILSPIN_TEST_ACTIVE="1"))
            set_state(address, {"state": "running", "version": "1.32.3"})
            write_settings(SETTINGS_TOO_OLD + WATCHED)
            check_too_old(bus, address, start("--hidden", TAILSPIN_TEST_ACTIVE="1"))
            set_state(address, {"state": "running", "version": "1.104.7",
                                "read_delay": SLOW_READ_SECONDS})
            write_settings(SETTINGS_LIVE)
            check_dropped(bus, address, start("--hidden", TAILSPIN_TEST_ACTIVE="1"))
            set_state(address, {"state": "running", "version": "1.104.7"})
            write_settings(SETTINGS_POLL)
            check_poll(bus, address, start("--hidden", TAILSPIN_TEST_ACTIVE="1"))
            set_state(address, {"state": "running", "version": "1.104.7"})
            write_settings(SETTINGS_FULL)
            check_full(bus, address, start("--hidden", TAILSPIN_TEST_ACTIVE="1"))
            set_state(address, {"state": "running", "version": "1.104.7"})
            write_settings(SETTINGS_POLL)
            check_drive_attribute(bus, address, start("--hidden", TAILSPIN_TEST_ACTIVE="1"))
            set_state(address, {"state": "running"})
            write_settings(SETTINGS_SEARCH)
            app_id = check_search(bus, address, start("--hidden", TAILSPIN_TEST_ACTIVE="1"),
                                  os.path.join(folder, "config", "tailspin", "settings.ini"))
            write_settings(SETTINGS)
            os.makedirs(os.path.join(folder, "started"))
            check_started(command, config, dict(env, TAILSPIN_TEST_ACTIVE="1"), address, app_id,
                          os.path.join(folder, "started"),
                          os.path.join(folder, "config", "tailspin", "settings.ini"))
            set_state(address, {"state": "running"})
            write_settings(SETTINGS_TRAY)
            check_flatpak(bus, address, start("--hidden", TAILSPIN_TEST_ACTIVE="1",
                                              TAILSPIN_TEST_FLATPAK="1"))
        except Failed as e:
            problems.append(str(e))
        finally:
            for process in [tailspin for tailspin, _ in runs] + commands:
                if process.poll() is None:
                    process.kill()
                    process.communicate()
            if networkmanager is not None and networkmanager.poll() is None:
                networkmanager.kill()
                networkmanager.wait()
            if notifications is not None:
                shown, folders = stop_notifications(notifications)
            fake.stdin.close()
            bus_daemon.terminate()
            for process in (fake, bus_daemon):
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
            for _, err_path in runs:
                with open(err_path, encoding="utf-8", errors="replace") as f:
                    said = f.read()
                sys.stderr.write(said)
                problems += ["Tailspin logged: " + l for l in said.splitlines() if GLIB_PROBLEM.search(l)]

    # The connect's failure, once no window was left to say why; then, the window taken for
    # inactive, another app's connect, the files and the login needed, but not Tailspin's own
    # disconnect; then another app's disconnect, but not its own connect nor the file saved; then
    # nothing, notifications off; then, hidden in the tray, another app's connect; then, the mini
    # window active, the laptop offline and the file, alone; then, the mini window inactive, the
    # disconnect; then nothing, the full window active, nor for the tray's connects that failed,
    # which the window says; then, hidden in the tray, the devices watched, but for the phone's
    # coming online idle, undone before the idle hold, and its going offline after, and
    # exit-amsterdam's while this device was out of touch; then,
    # hidden in the tray again, the exit node turned off and on as the computer joins networks; then
    # the laptop offline and another app's disconnect, which the event stream told of; then another
    # app's disconnect, which a tailscaled without the stream didn't; then nothing, as home-router
    # went offline and the policy changed, nor as another app changed a setting, nor as a minute
    # went by.
    if not problems and (
        len(shown) != 21
        or shown[0][:2] != ("Tailspin", "Couldn't connect")
        or not shown[0][2].startswith(REFUSED_BODY)
        or shown[0][3] != BASE_ID
        or shown[1:] != [("Tailspin",) + told + (BASE_ID,)
                         for told in (CONNECTED, RECEIVED, RECEIVED_MORE, RECEIVED_AFTER,
                                      RECEIVED_ALONE, LOGIN_NEEDED, DISCONNECTED, CONNECTED,
                                      LAPTOP_OFFLINE, RECEIVED_MINI, DISCONNECTED, LAPTOP_OFFLINE,
                                      EXIT_DIRECT, LAPTOP_ONLINE, EXIT_RELAYED, TRUSTED_OFF,
                                      UNTRUSTED_ON, LAPTOP_OFFLINE, DISCONNECTED, DISCONNECTED)]
    ):
        problems.append("Tailspin sent %r, not the connect's failure, then the connect, the files "
                        "and the login needed, then the disconnect, then the connect, then the "
                        "laptop offline and the file the mini window doesn't show, then the "
                        "disconnect beside it, then the laptop offline, exit-amsterdam reached "
                        "straight, the laptop online again and exit-amsterdam relayed, then the "
                        "exit node off and on as the networks changed, then the laptop offline "
                        "and the disconnect the event stream told of, then the disconnect "
                        "without it" % shown)
    # As in a Flatpak, Open in Files had the file manager open Taildrive's address, at the tailnet's
    # folder, raised with a startup notification's ID from the window's X display.
    if not problems and (len(folders) != 1 or folders[0][:-1] != (TAILDRIVE_URI,)
                         or not folders[0][-1]):
        problems.append("Tailspin, as in a Flatpak, asked the file manager to show %r, not %s with "
                        "a startup ID" % (folders, TAILDRIVE_URI))
    for problem in problems:
        print("window_test: " + problem, file=sys.stderr)
    if problems:
        return 1
    print("window_test: Tailspin ran on, its last window closed, till the fake had the change, and "
          "said why an action failed then in a notification; its window inactive, it told another "
          "app's connect, the files that came and the key expiring, not its own disconnect or "
          "connect; nor a file saved as it came, nor anything with notifications off; and, hidden "
          "in the tray, another app's connect; and, the mini window active, a file, but not a disconnect "
          "or a login needed; and, the mini window inactive, a disconnect; nor anything while the "
          "full window is active; and, as in a Flatpak, its tray icon went by its connection's "
          "unique name, Open in Files had the file manager open Taildrive's address, and a "
          "notification's click through the application's action showed its window; "
          "and, closed into the tray, it showed its window again for This "
          "Device, which copied the address once the window had the focus, and to say why a "
          "connect from the tray's menu failed, whether the window manager told the focus or not; "
          "and told the changes of the devices it watched that lasted, hidden in the tray, and "
          "beside the mini window, but not beside the full window; and, hidden in the tray "
          "again, it told of the exit node it turned off and on as the computer joined a "
          "trusted network and an untrusted one; and, reading on its own once a minute, it read "
          "as tailscaled's event stream told of a device and a disconnect, but not of another "
          "device so soon after, a file waiting, and as the device's change lasted, and told of "
          "them; and, without the stream, it read everything and told all the same; and, as the "
          "stream told of a change during a read that would hide it, it read again; and its poll "
          "counted from its last read of what the stream doesn't carry; and it read everything "
          "once a minute; and the desktop's search found what its window showed, as it changed, "
          "and showed the window, at the page of the device chosen, and to search; and, started "
          "by D-Bus for the search, it found the laptop with no window, quit 10 seconds after, "
          "and, started again, opened its window at the page of the device chosen, ending at once "
          "as it quit, and of the service chosen, and to search, and started hidden for a "
          "tailspin --hidden handed to it")
    return 0


if __name__ == "__main__":
    sys.exit(main())
