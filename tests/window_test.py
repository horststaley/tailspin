#!/usr/bin/env python3
"""Tests that an action under way keeps Tailspin running, though its last window closes.

Run as `window_test.py TAILSPIN DBUS_CONFIG` with an X display, as CI does under Xvfb. It runs
Tailspin with its window against tests/fake_tailscaled.py, never a real tailscaled, on a D-Bus
daemon of its own started with DBUS_CONFIG, as the actions' test does, and with settings of its
own, in a temporary folder, that turn the tray icon off, so that closing the window ends
Tailspin. Then it asks Tailspin to connect over D-Bus, as `gapplication action` does:

- with the window open: once tailscaled has answered, Tailspin and its window run on;
- with each of the fake's reads slowed, closing the last window, as Quit does, while the action
  still reads tailscaled's state: Tailspin must run on without a window till the fake has had
  the change, and only then exit.

It fails if Tailspin exits with a status other than 0, or logs a GLib warning or critical.
"""

import json
import os
import re
import subprocess
import sys
import tempfile
import time

from screenshots import ENVIRONMENT, FAKE, GLIB_PROBLEM, request, requests_made

BASE_ID = "io.github.horststaley.Tailspin"
# Tray icon off; the window reads tailscaled's state on its own once a minute, so that each read
# the test sees after a change is one the change's answer made.
SETTINGS = "[General]\nTrayIcon=false\nRefreshSeconds=60\n"
# How long each of the fake's reads takes while the window closes: an action reads tailscaled's
# state in six before it sends its change, which leaves the test seconds to close the window.
READ_DELAY = 1
TIMEOUT_SECONDS = 60
CONNECT = ("PATCH", "/localapi/v0/prefs")


class Failed(Exception):
    """A check that failed, which ends the test."""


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


def tailspin_id(bus):
    """The ID Tailspin owns on the test's bus, one of its own for the fake's address; or None."""
    names = gdbus(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus.ListNames")
    for name in re.findall(r"'([^']*)'", names or ""):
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


def activate(bus, app_id, action):
    """Asks Tailspin for an action as `gapplication action` does: D-Bus answers once it starts."""
    result = subprocess.run(
        ["gapplication", "action", app_id, action],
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


def read_after_change(address):
    """Whether the fake had a read of the status after a change, as the window makes once the
    change's answer comes."""
    made = [(r["method"], r["path"]) for r in requests_made(address)]
    return CONNECT in made and ("GET", "/localapi/v0/status") in made[made.index(CONNECT) :]


def wants_running(address):
    status, body = request(address, "GET", "/localapi/v0/prefs")
    return status == 200 and json.loads(body)["WantRunning"]


def check(bus, address, tailspin):
    """The test, once Tailspin runs."""
    wait_until("Tailspin on the test's bus",
               lambda: tailspin.poll() is not None or tailspin_id(bus) is not None)
    app_id = tailspin_id(bus)
    wait_until("Tailspin's window", lambda: tailspin.poll() is not None or window_open(bus, app_id))
    if tailspin.poll() is not None:
        raise Failed("Tailspin exited with status %d as it started" % tailspin.returncode)

    # An action that ends with the window open leaves Tailspin and its window running.
    activate(bus, app_id, "connect")
    wait_until("the connect's change, and the window's read after its answer",
               lambda: read_after_change(address))
    if not wants_running(address):
        raise Failed("the connect didn't reach the fake")
    if not window_open(bus, app_id):
        raise Failed("Tailspin's window closed after the action")

    # Its last window closed while an action reads, Tailspin runs on till the fake has the change.
    set_state(address, {"state": "stopped", "read_delay": READ_DELAY})
    activate(bus, app_id, "connect")
    activate(bus, app_id, "quit")
    wait_until("the window to close", lambda: not window_open(bus, app_id), 10)
    if changes(address):
        raise Failed("the action had sent its change before the window closed: slow the reads more")
    if not running(bus, app_id):
        raise Failed("Tailspin quit as its last window closed, before the action had sent its change")
    try:
        status = tailspin.wait(timeout=TIMEOUT_SECONDS)
    except subprocess.TimeoutExpired:
        raise Failed("Tailspin didn't exit within %d seconds of its window closing" % TIMEOUT_SECONDS)
    if status != 0:
        raise Failed("Tailspin exited with status %d" % status)
    if changes(address) != [CONNECT] or not wants_running(address):
        raise Failed("Tailspin exited before the fake had the change, which it then never had")


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: window_test.py TAILSPIN DBUS_CONFIG")
    if not os.environ.get("DISPLAY"):
        sys.exit("window_test: needs an X display, such as Xvfb's")
    command, config = sys.argv[1], sys.argv[2]
    sys.stdout.reconfigure(line_buffering=True)  # keep stdout in step with stderr in logs

    problems = []
    with tempfile.TemporaryDirectory(prefix="tailspin-window-test-") as folder:
        os.makedirs(os.path.join(folder, "config", "tailspin"))
        with open(os.path.join(folder, "config", "tailspin", "settings.ini"), "w", encoding="utf-8") as f:
            f.write(SETTINGS)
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
        tailspin = None
        err_path = os.path.join(folder, "stderr")
        try:
            bus = bus_daemon.stdout.readline().strip()
            line = fake.stdout.readline().strip()
            if not bus or not line.startswith("LISTENING tcp:"):
                raise Failed("dbus-daemon or the fake tailscaled didn't start: %r, %r" % (bus, line))
            address = line[len("LISTENING ") :]
            set_state(address, {"state": "stopped"})
            env = dict(os.environ, **ENVIRONMENT)
            env.update(DBUS_SESSION_BUS_ADDRESS=bus, GIO_USE_VFS="local",
                       XDG_CONFIG_HOME=os.path.join(folder, "config"))
            for name in ("TAILSPIN_SOCKET", "WAYLAND_DISPLAY"):
                env.pop(name, None)
            with open(err_path, "w", encoding="utf-8") as err:
                tailspin = subprocess.Popen([command, "--socket", address], env=env,
                                            stdout=subprocess.DEVNULL, stderr=err)
            check(bus, address, tailspin)
        except Failed as e:
            problems.append(str(e))
        finally:
            if tailspin is not None and tailspin.poll() is None:
                tailspin.kill()
                tailspin.wait()
            fake.stdin.close()
            bus_daemon.terminate()
            for process in (fake, bus_daemon):
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
            if tailspin is not None:
                with open(err_path, encoding="utf-8", errors="replace") as f:
                    said = f.read()
                sys.stderr.write(said)
                problems += ["Tailspin logged: " + l for l in said.splitlines() if GLIB_PROBLEM.search(l)]

    for problem in problems:
        print("window_test: " + problem, file=sys.stderr)
    if problems:
        return 1
    print("window_test: Tailspin ran on, its last window closed, till the fake had the change")
    return 0


if __name__ == "__main__":
    sys.exit(main())
