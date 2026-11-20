#!/usr/bin/env python3
"""Tests that an action under way keeps Tailspin running, though its last window closes, and that
Tailspin then says why one failed in a desktop notification.

Run as `window_test.py TAILSPIN DBUS_CONFIG NOTIFICATIONS POLICY` with an X display, as CI does
under Xvfb. It runs Tailspin with its window against tests/fake_tailscaled.py, never a real
tailscaled, on a D-Bus daemon of its own started with DBUS_CONFIG, as the actions' test does, where
NOTIFICATIONS, built from tests/notifications.c, stands in for the desktop's notification server;
with settings of its own, in a temporary folder, that turn the tray icon off, so that closing the
window ends Tailspin; and with no administrator's policy at POLICY, which TAILSPIN reads, as
another test cut short may have left one there. Then it asks Tailspin for actions over D-Bus, as
`gapplication action` does:

- with the window open: once tailscaled has answered a connect, Tailspin and its window run on;
  an exit node no device goes by fails, which the window says itself;
- with each of the fake's reads slowed, closing the last window, as Quit does, while a connect
  still reads tailscaled's state: Tailspin must run on without a window till the fake has had the
  change, and only then exit;
- run again, the same with the fake refusing changes, after an exit node asked for on the command
  line, which Tailspin does first and the fake refuses too: Tailspin must say why the connect
  failed in a notification, and exit without opening a window for it; the command line says why
  its own failed itself.

It fails if Tailspin exits with a status other than 0, logs a GLib warning or critical, or sends
any notification but the connect's.
"""

import codecs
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
# state in five reads or more before it sends its change, which leaves the test seconds to close
# the window.
READ_DELAY = 1
TIMEOUT_SECONDS = 60
# The change a connect sends, and an exit node too.
EDIT = ("PATCH", "/localapi/v0/prefs")
# A read of tailscaled's state, as the window and the actions make one, starts with the status
# and reads the services towards its end.
STATUS = ("GET", "/localapi/v0/status")
SERVICES = ("GET", "/localapi/v0/services")
# What the command line and the notification say when tailscaled refuses a change.
EXIT_NODE_REFUSED = ("tailspin: Couldn't change the exit node: only root and Tailscale's operator "
                     "can change its settings.\n")
REFUSED_BODY = ("Only root and Tailscale's operator can change its settings.\n"
                "To make your user the operator of the account in use, run: "
                "sudo tailscale set --operator=")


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
    body, desktop entry)."""
    notifications.stdin.close()
    try:
        notifications.wait(timeout=10)
    except subprocess.TimeoutExpired:
        notifications.kill()
        notifications.wait()
    out = notifications.stdout.read()
    return [tuple(codecs.escape_decode(field.encode("ascii"))[0].decode("utf-8")
                  for field in line.split("\t"))
            for line in out.splitlines()]


def main():
    if len(sys.argv) != 5:
        sys.exit("usage: window_test.py TAILSPIN DBUS_CONFIG NOTIFICATIONS POLICY")
    if not os.environ.get("DISPLAY"):
        sys.exit("window_test: needs an X display, such as Xvfb's")
    command, config, notifier, policy = sys.argv[1:]
    sys.stdout.reconfigure(line_buffering=True)  # keep stdout in step with stderr in logs
    if os.path.exists(policy):  # one that locks exit nodes would refuse the second run's
        os.remove(policy)

    problems = []
    shown = None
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
        notifications = None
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
            env.update(DBUS_SESSION_BUS_ADDRESS=bus, GIO_USE_VFS="local",
                       XDG_CONFIG_HOME=os.path.join(folder, "config"))
            for name in ("TAILSPIN_SOCKET", "WAYLAND_DISPLAY"):
                env.pop(name, None)

            def start():
                """Runs Tailspin with its window, its stderr kept for the end."""
                err_path = os.path.join(folder, "stderr-%d" % len(runs))
                with open(err_path, "w", encoding="utf-8") as err:
                    tailspin = subprocess.Popen([command, "--socket", address], env=env,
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
        except Failed as e:
            problems.append(str(e))
        finally:
            for process in [tailspin for tailspin, _ in runs] + commands:
                if process.poll() is None:
                    process.kill()
                    process.communicate()
            if notifications is not None:
                shown = stop_notifications(notifications)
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

    # One notification, the connect's, which failed once no window was left to say why.
    if not problems and (
        len(shown) != 1
        or shown[0][:2] != ("Tailspin", "Couldn't connect")
        or not shown[0][2].startswith(REFUSED_BODY)
        or shown[0][3] != BASE_ID
    ):
        problems.append("Tailspin sent %r, not one notification that the connect failed" % shown)
    for problem in problems:
        print("window_test: " + problem, file=sys.stderr)
    if problems:
        return 1
    print("window_test: Tailspin ran on, its last window closed, till the fake had the change, and "
          "said why an action failed then in a notification")
    return 0


if __name__ == "__main__":
    sys.exit(main())
