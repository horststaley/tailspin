#!/usr/bin/env python3
"""Saves Tailspin's pages as PNG files, against the fake tailscaled.

Run as `screenshots.py TAILSPIN FOLDER POLICY` with an X display, as CI does
under Xvfb, TAILSPIN being the tests' build, which reads the administrator's
policy at POLICY. It puts tests/fake_tailscaled.py in each state in turn and
runs `TAILSPIN --screenshot FOLDER` against it, which shows the mini window
first, before it reads tailscaled's state, and saves the pages that state
shows: connected with tailscaled choosing the exit node itself, the page of the
Automatic choice and the mini window; with one of Mullvad's exit nodes in use, the page of Mullvad's
exit nodes and the mini window; with a tailscaled too old to recommend an exit
node or choose one itself, the page of the Automatic choice; the tray icon;
connected, a network check against the fake's DERP, router and HTTP servers,
exit nodes, with the one recommended under Automatic, a device's replies to a
ping, Mullvad's exit nodes, the Automatic choice, a service, a peer, a device
and an exit node pinned, a search that finds them, listed as Pinned, a search,
the main menu, the Add an Account dialog, the preferences window, the tray
icon's menu, and the mini window, with its exit node picker and its account
switcher open; connected again with --screenshot-switch, which also switches to
another account; disconnected, the mini window; logged out; needs login. Then,
with --screenshot-policy, the pages that show what the administrator's policy
locks, hides, or locks all of as it's malformed, and what tailscaled's own
policy sets, the mini window's too; Tailspin checks they show it, and tries
what's locked. It fails if
Tailspin fails, logs a GLib warning or critical, leaves out a page, or asks
tailscaled for anything but reads, the pings --screenshot-ping sends and the
switch --screenshot-switch makes.
"""

import hashlib
import http.client
import json
import os
import re
import signal
import subprocess
import sys

FAKE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fake_tailscaled.py")
# Stands for --screenshot-netcheck and the fake's ports, known once it runs.
NETCHECK = object()

# Logged out, as tailscaled leaves a device: not wanting to run.
LOGGED_OUT = [
    ("POST", "/fake/scenario", '{"state": "needs-login"}'),
    ("PATCH", "/localapi/v0/prefs", '{"WantRunning": false, "WantRunningSet": true}'),
]

# Connected, with a second account saved, whose settings don't name the client
# its operator, and two files received for this device; the laptop, the last
# device listed online, answers its first ping through Frankfurt's DERP server,
# its home region, the others straight from the endpoint its status gives.
CONNECTED = [
    (
        "POST",
        "/fake/scenario",
        '{"work_operator": false, "waiting": [{"name": "holiday photos.zip", "size": 2400000},'
        ' {"name": "notes.txt", "data": "Bring the charger."}],'
        ' "pings": {"100.100.2.2": [{"derp": 1, "latency": 0.0418},'
        ' {"endpoint": "198.51.100.7:41641", "latency": 0.0123},'
        ' {"endpoint": "198.51.100.7:41641", "latency": 0.0117},'
        ' {"endpoint": "198.51.100.7:41641", "latency": 0.0121}]}}',
    )
]
# Connected as above, with tailscaled's own system policy, which it enforces: it picks the exit
# node, keeps the device connected, uses the tailnet's DNS settings and doesn't offer it as an exit
# node.
DAEMON_POLICY = [
    (
        "POST",
        "/fake/scenario",
        '{"work_operator": false, "waiting": [{"name": "holiday photos.zip", "size": 2400000},'
        ' {"name": "notes.txt", "data": "Bring the charger."}],'
        ' "syspolicy": {"ExitNodeID": "nExit3CNTRL", "AlwaysOn.Enabled": true,'
        ' "UseTailscaleDNSSettings": "always", "AdvertiseExitNode": "never"}}',
    )
]

# The administrator's policies, by the keys Tailspin knows: one that locks what the screenshots
# show, but the exit node, which another locks; one that hides it all; and one with a typo, which
# locks it all, the exit node too.
POLICY_KEYS = ["ExitNodesPicker", "Accounts", "LogOut", "AdminConsole", "Taildrop", "RunExitNode",
               "LocalNetworkAccess", "SubnetRoutes", "TailscaleDNS"]
POLICY_LOCKED = "[Policy]\nExitNodesPicker = show\n" + "".join("%s=lock\n" % k for k in POLICY_KEYS[1:])
POLICY_HIDDEN = "# Nothing to see.\n[Policy]\n" + "".join("%s=hide\n" % k for k in POLICY_KEYS)
POLICY_MALFORMED = "[Policy]\nExitNodesPicker=lock\nTaildrop=hidden\n"


def policy_pages(name, exit_node_locked=True, preferences=True, tray_menu=True, mini=False,
                 mini_exit_node=False, mini_account=False):
    """The pages --screenshot-policy=NAME saves: Mullvad's and the Automatic choice's while the
    policies lock the exit node; the mini window's last, while the policies hide its menus, and
    with each menu they lock open."""
    return [name, name + "-peer"] + ([name + "-mullvad", name + "-automatic"] if exit_node_locked else []) + \
        [name + "-menu"] + ([name + "-preferences"] if preferences else []) + \
        ([name + "-tray-menu"] if tray_menu else []) + ([name + "-mini"] if mini else []) + \
        ([name + "-mini-exit-node"] if mini_exit_node else []) + \
        ([name + "-mini-account"] if mini_account else [])


# The laptop's ping, which --screenshot-ping sends with its page's button.
PING = ("POST", "/localapi/v0/ping?ip=100.100.2.2&size=0&type=disco")

# Connected as above, with one of Mullvad's exit nodes in use: Frankfurt's.
MULLVAD_IN_USE = CONNECTED + [
    ("PATCH", "/localapi/v0/prefs", '{"ExitNodeID": "nMullvad13CNTRL", "ExitNodeIDSet": true}'),
]

# Connected as above, with tailscaled choosing the exit node itself: the one it recommends,
# Frankfurt's.
AUTOMATIC = CONNECTED + [
    ("PATCH", "/localapi/v0/prefs", '{"AutoExitNode": "any", "AutoExitNodeSet": true}'),
]

# Connected to a tailscaled that recommends no exit node, nor chooses one itself.
OLD_TAILSCALED = [("POST", "/fake/scenario", '{"version": "1.64.2-t1a2b3c4d5-g6e7f8a9b0"}')]

# Disconnected, as after `tailscale down`: logged in, not wanting to run.
DISCONNECTED = [("POST", "/fake/scenario", '{"state": "stopped"}')]

# The requests that put the fake in a state, Tailspin's arguments besides
# --socket and --screenshot, the pages it then saves, and the changes it may ask
# tailscaled for meanwhile.
STATES = [
    # With tailscaled choosing the exit node itself, the Automatic choice's
    # switch is on, and the mini window names the exit node after Automatic.
    # This run, and the two after it, save the other pages too, which the
    # fourth saves again, with the tailnet's own exit node in use.
    (AUTOMATIC, [], ["automatic-in-use", "mini-automatic"], set()),
    # With one of Mullvad's exit nodes in use, its city's switch is on, and the
    # mini window names its server.
    (MULLVAD_IN_USE, [], ["mullvad-in-use", "mini-mullvad"], set()),
    # With a tailscaled before 1.66, nothing is recommended, and the
    # Automatic choice's page says why it has no switch.
    (OLD_TAILSCALED, [], ["automatic-unsupported"], set()),
    # --screenshot alone changes nothing, though another account is saved; the
    # network check only reads the DERP map, and the ping asks tailscaled to
    # ping the laptop.
    (
        CONNECTED,
        [NETCHECK, "--screenshot-ping"],
        [
            "tray-icons",
            "connected",
            "network",
            "exit-nodes",
            "ping",
            "mullvad",
            "automatic",
            "services",
            "peer",
            "pinned",
            "pinned-search",
            "search",
            "menu",
            "add-account",
            "preferences",
            "send-to",
            "tray-menu",
            "mini",
            "mini-exit-node",
            "mini-account",
        ],
        {PING},
    ),
    # It saves those pages again, the network check's too, then switches to the
    # other account, whose picture shows the window saying the client isn't its
    # operator; Tailspin fails if the window still has the network check of the
    # account it left.
    (
        CONNECTED,
        [NETCHECK, "--screenshot-switch"],
        ["switched"],
        {("POST", "/localapi/v0/profiles/c3d4")},
    ),
    (DISCONNECTED, [], ["mini-disconnected"], set()),
    (LOGGED_OUT, [], ["logged-out"], set()),
    # Then logging in, as Tailspin's Log In button asks.
    (LOGGED_OUT + [("POST", "/localapi/v0/login-interactive", None)], [], ["needs-login"], set()),
    # The administrator's policy, and tailscaled's: what they lock or hide asks tailscaled nothing.
    (CONNECTED, ["--screenshot-policy=policy-locked"],
     policy_pages("policy-locked", exit_node_locked=False, tray_menu=False, mini_account=True), set(),
     POLICY_LOCKED),
    (CONNECTED, ["--screenshot-policy=policy-hidden"],
     policy_pages("policy-hidden", exit_node_locked=False, mini=True), set(), POLICY_HIDDEN),
    (CONNECTED, ["--screenshot-policy=policy-malformed"],
     policy_pages("policy-malformed", mini_exit_node=True, mini_account=True), set(),
     POLICY_MALFORMED),
    (DAEMON_POLICY, ["--screenshot-policy=policy-tailscaled"],
     policy_pages("policy-tailscaled", preferences=False, tray_menu=False, mini_exit_node=True),
     set(), None),
]

# The same pictures wherever it runs, drawn without OpenGL; a GLib warning or
# critical stops Tailspin. The accessibility backend keeps what screen readers
# would read, for the mini window's checks, and talks to no bus.
ENVIRONMENT = {
    "GDK_BACKEND": "x11",
    "GDK_DEBUG": "gl-disable",
    "GSK_RENDERER": "cairo",
    "GTK_A11Y": "test",
    "GSETTINGS_BACKEND": "memory",
    "G_DEBUG": "fatal-warnings",
    "LC_ALL": "C.UTF-8",
    "TZ": "UTC",
}

TIMEOUT_SECONDS = 60
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
# GLib's warnings and criticals, with a log domain ("Gtk-WARNING **") or without ("WARNING **").
GLIB_PROBLEM = re.compile(r"\b(WARNING|CRITICAL) \*\*")


def request(address, method, path, body=None):
    """Sends a request to the fake; returns the HTTP status and body."""
    host, _, port = address[len("tcp:") :].rpartition(":")
    conn = http.client.HTTPConnection(host, int(port), timeout=10)
    try:
        # The fake, like tailscaled, refuses LocalAPI requests without this Host.
        conn.request(method, path, body=body, headers={"Host": "local-tailscaled.sock"})
        response = conn.getresponse()
        return response.status, response.read()
    finally:
        conn.close()


def fake_json(address, path):
    """What one of the fake's controls answers, read as JSON."""
    status, body = request(address, "GET", path)
    if status != 200:
        sys.exit("the fake tailscaled answered GET %s with status %d" % (path, status))
    return json.loads(body)


def requests_made(address):
    """The LocalAPI requests the fake has had since its state was last set."""
    return fake_json(address, "/fake/requests")


def png_size(path):
    """The PNG file's width and height, or None if there's no such PNG file."""
    try:
        with open(path, "rb") as f:
            head = f.read(24)
    except OSError:
        return None
    if len(head) < 24 or head[:8] != PNG_SIGNATURE or head[12:16] != b"IHDR":
        return None
    return int.from_bytes(head[16:20], "big"), int.from_bytes(head[20:24], "big")


def screenshot(tailspin, address, folder, arguments, pages):
    """Runs Tailspin once; returns the problems found."""
    for page in pages:
        path = os.path.join(folder, page + ".png")
        if os.path.exists(path):
            os.remove(path)
    command = [tailspin, "--socket", address, "--screenshot", folder] + arguments
    try:
        result = subprocess.run(
            command,
            env=dict(os.environ, **ENVIRONMENT),
            capture_output=True,
            text=True,
            timeout=TIMEOUT_SECONDS,
        )
    except subprocess.TimeoutExpired as e:
        for output, stream in ((e.stdout, sys.stdout), (e.stderr, sys.stderr)):
            if output:
                stream.write(output if isinstance(output, str) else output.decode("utf-8", "replace"))
        return ["Tailspin didn't finish within %d seconds" % TIMEOUT_SECONDS]
    sys.stdout.write(result.stdout)
    sys.stderr.write(result.stderr)

    problems = []
    if result.returncode < 0:
        problems.append("Tailspin was killed by %s" % signal.Signals(-result.returncode).name)
    elif result.returncode != 0:
        problems.append("Tailspin exited with status %d" % result.returncode)
    for line in result.stderr.splitlines():
        if GLIB_PROBLEM.search(line):
            problems.append("Tailspin logged: " + line)
    for page in pages:
        size = png_size(os.path.join(folder, page + ".png"))
        if size is None or size[0] == 0 or size[1] == 0:
            problems.append("Tailspin didn't save %s.png" % page)
    return problems


def set_policy(path, text):
    """Writes the administrator's policy the tests' Tailspin reads, or takes it away."""
    if text is None:
        if os.path.exists(path):
            os.remove(path)
        return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def main():
    if len(sys.argv) != 4:
        sys.exit("usage: screenshots.py TAILSPIN FOLDER POLICY")
    tailspin, folder, policy = sys.argv[1], sys.argv[2], sys.argv[3]
    sys.stdout.reconfigure(line_buffering=True)  # keep stdout in step with stderr in logs
    os.makedirs(folder, exist_ok=True)

    problems = []
    fake = subprocess.Popen(
        [sys.executable, FAKE, "--listen", "tcp:127.0.0.1:0"],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        text=True,
    )
    try:
        line = fake.stdout.readline().strip()
        if not line.startswith("LISTENING tcp:"):
            sys.exit("the fake tailscaled didn't start: %r" % line)
        address = line[len("LISTENING ") :]
        ports = fake_json(address, "/fake/netcheck")
        netcheck = "--screenshot-netcheck=%d,%d,%d" % (ports["pxp_port"], ports["upnp_port"], ports["http_port"])
        for setup, arguments, pages, allowed, *policy_text in STATES:
            set_policy(policy, policy_text[0] if policy_text else None)
            arguments = [netcheck if a is NETCHECK else a for a in arguments]
            for method, path, body in setup:
                status, _ = request(address, method, path, body)
                if status not in (200, 204):
                    sys.exit("the fake tailscaled answered %s %s with status %d" % (method, path, status))
            setup_requests = len(requests_made(address))
            problems += screenshot(tailspin, address, folder, arguments, pages)
            for made in requests_made(address)[setup_requests:]:
                if made["method"] != "GET" and (made["method"], made["path"]) not in allowed:
                    problems.append("Tailspin sent tailscaled %s %s" % (made["method"], made["path"]))
    finally:
        set_policy(policy, None)
        fake.stdin.close()
        try:
            fake.wait(timeout=10)
        except subprocess.TimeoutExpired:
            fake.kill()

    # Pages that came out the same would mean one was saved before the window showed it.
    seen = {}
    for _, _, pages, *_ in STATES:
        for page in pages:
            path = os.path.join(folder, page + ".png")
            if not os.path.exists(path):
                continue
            with open(path, "rb") as f:
                digest = hashlib.sha256(f.read()).hexdigest()
            if digest in seen:
                problems.append("%s.png is the same picture as %s.png" % (page, seen[digest]))
            seen.setdefault(digest, page)

    for problem in problems:
        print("screenshots: " + problem, file=sys.stderr)
    if problems:
        return 1
    print("screenshots: saved %d pages in %s" % (len(seen), folder))
    return 0


if __name__ == "__main__":
    sys.exit(main())
