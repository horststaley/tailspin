#!/usr/bin/env python3
"""Saves Tailspin's pages as PNG files, against the fake tailscaled.

Run as `screenshots.py TAILSPIN FOLDER POLICY` with an X display, as CI does
under Xvfb, TAILSPIN being the tests' build, which reads the administrator's
policy at POLICY. It puts tests/fake_tailscaled.py in each state in turn and
runs `TAILSPIN --screenshot FOLDER` against it, which shows the mini window
first, before it reads tailscaled's state, and saves the pages that state
shows: connected with tailscaled choosing the exit node itself, the page of
the Automatic choice and the mini window; with one of Mullvad's exit nodes in
use, the page of Mullvad's exit nodes and the mini window; with a tailscaled
too old to recommend an exit node or choose one itself, the page of the
Automatic choice; the tray icon; connected, a network check against the fake's
DERP, router and HTTP servers, exit nodes, with the one recommended under
Automatic, a device's replies to a ping, the same device's traffic over the
hour the first reads made up, Mullvad's exit nodes, the Automatic choice, a
service, the Web Sharing page, the File Sharing page, a peer, the same peer
watched, its Watch switch turned on, the first device online that runs
Tailscale SSH, its Open Terminal pressed, which opens no terminal, but gives
Tailspin the command line it would run, a device and an exit node pinned, a
search that finds them, listed as Pinned, a search, the main menu, the Add an
Account dialog, the preferences window, the About window, the dialog that
offers a subnet route, Share a Port's dialog, the first folder shared's Rename
dialog, the tray icon's menu, the notifications Tailspin sends as a login is
needed, files come and the device watched comes online, as GTK draws them, and
the mini window, with its exit node picker and its account switcher open;
connected again with --screenshot-switch, which also switches to another
account; a device's connection, checked with its page's Check, relayed for each
likely reason the fake's STUN servers and router stage, and for none, and
direct; as in a Flatpak, as TAILSPIN_TEST_FLATPAK has the tests' build take
itself to run in one, the first device online that runs Tailscale SSH, its
Copy Command pressed in Open Terminal's place, which copies ssh's command, read
back from the clipboard, and opens no terminal; disconnected, the mini window;
with --screenshot-sharing, the Web
Sharing page alone where this device can't share, saying why, and where the
tailnet doesn't let it use Funnel, with Share a Port's dialog saying so; with
--screenshot-file-sharing, the File Sharing page alone where the tailnet's
policy lets this device neither share folders nor open other devices', where
tailscaled is too old for Taildrive, and where the policy lets it share but not
open other devices' folders; with --screenshot-file-sharing-change too, a
share's Rename dialog, then the page once the window renamed that share with
it, shared the root folder and stopped another share, which it checks the fake
shows; with several people's devices and more tagged ones, and
--screenshot-groups, the devices by the person who owns each, two groups
collapsed through their headings, and a search for a person's name; logged
out, and the dialog that changes the control server; holding a
login whose key expired; needs login. Then, with --screenshot-policy, the pages
that show what the administrator's policy locks, hides, or locks all of as it's
malformed, and what tailscaled's own policy sets, the mini window's, the login
page's, the Web Sharing page and the File Sharing page among them; Tailspin
checks they show it, this device's page listing the subnet route it offers,
with the buttons that offer a route and stop offering it hidden or locked as
the policy has them, and tries what's locked, offering a route and stopping
offering one among it, sharing a port and stopping a share, opening a terminal
with ssh, sharing a folder, renaming and stopping a folder's share, and a
connect or disconnect as one of this device's settings, which only the actions
make. With Run as Exit Node locked alone, while this device offers 0.0.0.0/1,
the dialog that offers a route refuses 128.0.0.0/1, which would make it an exit
node all the same, saying why, as does the window.
It fails if Tailspin fails, logs a GLib warning or critical, leaves out a page,
or asks tailscaled for anything but reads, the pings --screenshot-ping and
--screenshot-connection send, the switch --screenshot-switch makes, the
changes --screenshot-control-server makes, which it checks are those Use This
Server makes, and those --screenshot-file-sharing-change makes, which it checks
are the rename, the share and the stop, and leave the shares so.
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
# Waiting for a login, holding the one whose node key expired, which keeps its control server.
KEY_EXPIRED = [("POST", "/fake/scenario", '{"state": "needs-login", "key_expired": true}')]
# Logged out, a login finishing as an edit sets the control server, as one another client began.
LOGGED_OUT_LOGIN_MEANWHILE = [
    ("POST", "/fake/scenario", '{"state": "needs-login", "login_on_server_change": true}'),
] + LOGGED_OUT[1:]
# Logged out, with tailscaled's own system policy naming the control server.
LOGGED_OUT_LOGIN_URL = [
    ("POST", "/fake/scenario", '{"state": "needs-login", "syspolicy": {"LoginURL": "https://headscale.example.com"}}'),
] + LOGGED_OUT[1:]

# What this device shares while connected, as tailscaled keeps it: a web server on port 3000, with
# the tailnet, and the files in /srv/docs, as the tailscale command shares a folder; one on port
# 8080, with the internet, through Funnel; and one on port 5173, which a `tailscale serve` that runs
# in a terminal shares till it ends. HTTPS port 10000 is left free for Share a Port's dialog.
SELF_DNS_NAME = "workstation.example-tailnet.ts.net"
SERVE = {
    "TCP": {"443": {"HTTPS": True}, "8443": {"HTTPS": True}},
    "Web": {
        SELF_DNS_NAME + ":443": {"Handlers": {"/": {"Proxy": "http://127.0.0.1:3000"},
                                              "/docs": {"Path": "/srv/docs"}}},
        SELF_DNS_NAME + ":8443": {"Handlers": {"/": {"Proxy": "http://127.0.0.1:8080"}}},
    },
    "AllowFunnel": {SELF_DNS_NAME + ":8443": True},
    "Foreground": {
        "8f2e61c0b9d4": {
            "TCP": {"5173": {"HTTPS": True}},
            "Web": {SELF_DNS_NAME + ":5173": {"Handlers": {"/": {"Proxy": "http://127.0.0.1:5173"}}}},
        },
    },
}

# The folders this device shares through Taildrive while connected: two of the user's, which
# tailscaled shares as the client's user, and one shared with `sudo tailscale drive share`, as root.
DRIVE = [
    {"name": "documents", "path": "/home/alex/Documents"},
    {"name": "photos", "path": "/home/alex/Pictures"},
    {"name": "backups", "path": "/srv/backups", "who": "root"},
]

# Connected, with a second account saved, whose settings don't name the client
# its operator, two files received for this device, SERVE shared and DRIVE; the
# laptop, the last device listed online, answers its first ping through
# Frankfurt's DERP server, its home region, the others straight from the
# endpoint its status gives. Each device online with a connection makes up a
# minute of traffic between each of the first 61 reads, which Tailspin's
# --screenshot makes before it shows a page, timing them a minute apart, so that
# each device's graph has an hour of it. A connected state needs that traffic:
# Tailspin checks the traffic page has it.
CONNECTED = [
    (
        "POST",
        "/fake/scenario",
        json.dumps({
            "traffic": 61,
            "work_operator": False,
            "waiting": [{"name": "holiday photos.zip", "size": 2400000},
                        {"name": "notes.txt", "data": "Bring the charger."}],
            "pings": {"100.100.2.2": [{"derp": 1, "latency": 0.0418},
                                      {"endpoint": "198.51.100.7:41641", "latency": 0.0123},
                                      {"endpoint": "198.51.100.7:41641", "latency": 0.0117},
                                      {"endpoint": "198.51.100.7:41641", "latency": 0.0121}]},
            "serve": SERVE,
            "drive": DRIVE,
        }),
    )
]
# Connected as above, with tailscaled's own system policy, which it enforces: it picks the exit
# node, keeps the device connected, uses the tailnet's DNS settings and doesn't offer it as an exit
# node.
DAEMON_POLICY = [
    (
        "POST",
        "/fake/scenario",
        '{"traffic": 61, "work_operator": false,'
        ' "waiting": [{"name": "holiday photos.zip", "size": 2400000},'
        ' {"name": "notes.txt", "data": "Bring the charger."}],'
        ' "syspolicy": {"ExitNodeID": "nExit3CNTRL", "AlwaysOn.Enabled": true,'
        ' "UseTailscaleDNSSettings": "always", "AdvertiseExitNode": "never"}}',
    )
]

# The administrator's policies, by the keys Tailspin knows: one that locks what the screenshots
# show, but the exit node, which another locks; one that hides it all; one with a typo, which
# locks it all, the exit node too; and one that locks Run as Exit Node alone.
POLICY_KEYS = ["ExitNodesPicker", "Accounts", "LogOut", "AdminConsole", "Taildrop", "RunExitNode",
               "OfferRoutes", "LocalNetworkAccess", "SubnetRoutes", "TailscaleDNS", "ControlServer",
               "Serve", "Funnel", "SSH", "Taildrive"]
POLICY_LOCKED = "[Policy]\nExitNodesPicker = show\n" + "".join("%s=lock\n" % k for k in POLICY_KEYS[1:])
POLICY_HIDDEN = "# Nothing to see.\n[Policy]\n" + "".join("%s=hide\n" % k for k in POLICY_KEYS)
POLICY_MALFORMED = "[Policy]\nExitNodesPicker=lock\nTaildrop=hidden\n"
POLICY_EXIT_LOCKED = "[Policy]\nRunExitNode=lock\n"


def policy_pages(name, exit_node_locked=True, preferences=True, tray_menu=True, sharing=True,
                 file_sharing=True):
    """The pages --screenshot-policy=NAME saves: Mullvad's and the Automatic choice's while the
    policies lock the exit node; the Web Sharing page while they lock sharing; the File Sharing page
    while they lock Taildrive; and the mini window's last, with its menus as they lock or hide them,
    as each of these policies does one or the other."""
    return [name, name + "-peer"] + ([name + "-mullvad", name + "-automatic"] if exit_node_locked else []) + \
        ([name + "-sharing"] if sharing else []) + ([name + "-file-sharing"] if file_sharing else []) + \
        [name + "-menu"] + \
        ([name + "-preferences"] if preferences else []) + \
        ([name + "-tray-menu"] if tray_menu else []) + [name + "-mini"]


# The laptop's ping, which --screenshot-ping sends with its page's button.
PING = ("POST", "/localapi/v0/ping?ip=100.100.2.2&size=0&type=disco")

# Connected, the laptop reached through Frankfurt's DERP server, its home region, as its status
# says, answering every ping that way, and this device's network, as the fake's STUN servers and
# router stage it, giving the likely reason; or the laptop reached directly, answering straight
# after its first ping. --screenshot-connection checks the laptop's connection with its page's
# Check, which pings it as PING does.
RELAYED_PINGS = '[{"derp": 1, "latency": 0.0418}]'
DIRECT_PINGS = '[{"derp": 1, "latency": 0.0418}, {"endpoint": "198.51.100.7:41641", "latency": 0.0123}]'
TWO_REGIONS = ('{"id": 1, "code": "fra", "name": "Frankfurt", "delay": 0.012%s},'
               ' {"id": 2, "code": "lhr", "name": "London", "delay": 0.021%s}')


def connection(netcheck, pings=RELAYED_PINGS):
    """The requests that put the fake in such a state: relayed, the laptop has no direct endpoint."""
    setup = [("POST", "/fake/scenario", '{"pings": {"100.100.2.2": %s}, "netcheck": %s}' % (pings, netcheck))]
    if pings == RELAYED_PINGS:
        setup.append(("POST", "/fake/peer", '{"id": "nLaptop2CNTRL", "cur_addr": ""}'))
    return setup


# London's server sees this device at another port, and the router maps no port: a hard NAT.
HARD_NAT = connection('{"pmp": false, "upnp": false, "regions": [%s]}' %
                      (TWO_REGIONS % ("", ', "mapped": "203.0.113.10:50000"')))
# No STUN server answers over UDP.
UDP_BLOCKED = connection('{"regions": [%s]}' %
                         (TWO_REGIONS % ((', "answer": "none", "answer6": "none"',) * 2)))
# Both see it at one address, but the router maps no port.
NO_PORT_MAPPING = connection('{"pmp": false, "upnp": false, "regions": [%s]}' % (TWO_REGIONS % ("", "")))
# Both see it at one address, and the router offers NAT-PMP and UPnP, as the fake's does: nothing
# here tells why.
REASON_UNKNOWN = connection('{"regions": [%s]}' % (TWO_REGIONS % ("", "")))
DIRECT = connection('{"regions": [%s]}' % (TWO_REGIONS % ("", "")), DIRECT_PINGS)

# Connected as above, offering half of every IPv4 address, 0.0.0.0/1, besides its own network,
# and first, as the pictures cut this device's page off after its first route. 128.0.0.0/1, the
# other half, would make this device an exit node all the same.
HALF_EXIT = CONNECTED + [
    ("PATCH", "/localapi/v0/prefs",
     '{"AdvertiseRoutes": ["0.0.0.0/1", "192.168.50.0/24"], "AdvertiseRoutesSet": true}'),
]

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
OLD_TAILSCALED = [("POST", "/fake/scenario", '{"traffic": 61, "version": "1.64.2-t1a2b3c4d5-g6e7f8a9b0"}')]
# The same, its version holding markup, and refusing its event stream with an error that holds
# markup, which the Automatic choice's page and the preferences' Refresh Every must show as text:
# Pango refuses the "&", a GLib warning that stops Tailspin, and would read the tags.
MARKUP_TEXT = [("POST", "/fake/scenario",
                '{"traffic": 61, "version": "1.64.2<b>&</b>-t1a2b3c4d5", "bus": "refuse-markup"}')]

# Disconnected, as after `tailscale down`: logged in, not wanting to run.
DISCONNECTED = [("POST", "/fake/scenario", '{"state": "stopped"}')]

# Where this device can't share: a tailnet without HTTPS certificates, where a share over plain
# HTTP, as `tailscale serve --bg --http=80 3000` makes, can still be stopped; a client that isn't
# root nor the operator, which still sees what's shared; a tailscaled before 1.34, without a serve
# configuration; and a tailnet whose policy doesn't give this device the funnel attribute.
HTTPS_OFF = [("POST", "/fake/scenario", json.dumps({
    "https": False,
    "serve": {"TCP": {"80": {"HTTP": True}},
              "Web": {SELF_DNS_NAME + ":80": {"Handlers": {"/": {"Proxy": "http://127.0.0.1:3000"}}}}},
}))]
NOT_OPERATOR = [("POST", "/fake/scenario", json.dumps({"deny_writes": True, "serve": SERVE}))]
PRE_SERVE = [("POST", "/fake/scenario", '{"version": "1.32.0"}')]
NO_FUNNEL = [("POST", "/fake/scenario", '{"funnel": false}')]
# Where this device can't share folders through Taildrive, saying why: a tailnet whose policy gives
# it neither drive:share nor drive:access; a tailscaled before 1.64, without Taildrive; and a
# tailnet whose policy lets it share, but not open other devices' folders.
DRIVE_NOT_ALLOWED = [("POST", "/fake/scenario", '{"drive_share": false, "drive_access": false}')]
PRE_DRIVE = [("POST", "/fake/scenario", '{"version": "1.62.1"}')]
NO_DRIVE_ACCESS = [("POST", "/fake/scenario", json.dumps({"drive_access": False, "drive": DRIVE}))]
# Connected, sharing DRIVE, which --screenshot-file-sharing-change changes through the window: the
# first share renamed "old backups", as "Old Backups" typed in its Rename dialog, the root folder
# shared, as "folder", and the second share stopped.
DRIVE_CHANGE = [("POST", "/fake/scenario", json.dumps({"drive": DRIVE}))]
# Connected, with several people's devices and more tagged ones, as the fake's PEOPLE has them: the
# tailnet by person, as --screenshot-groups shows it.
PEOPLE = [("POST", "/fake/scenario", json.dumps({"traffic": 61, "work_operator": False, "people": True}))]
DRIVE_PATH = "/localapi/v0/drive/shares"
RENAME_SHARE = ("POST", DRIVE_PATH, '["backups","old backups"]')
SHARE_ROOT = ("PUT", DRIVE_PATH, '{"name":"folder","path":"/"}')
STOP_SHARE = ("DELETE", DRIVE_PATH, "documents")

# What --screenshot-control-server asks tailscaled for, besides reads: the edit to its server, then
# the login started again, or, with a login come meanwhile, the server put back, Tailscale's, as the
# logged-out state's prefs name it.
CHANGE_SERVER = ("PATCH", "/localapi/v0/prefs", '{"ControlURL":"https://headscale.example.com","ControlURLSet":true}')
START_AGAIN = ("POST", "/localapi/v0/start", "{}")
PUT_BACK = ("PATCH", "/localapi/v0/prefs", '{"ControlURL":"https://controlplane.tailscale.com","ControlURLSet":true}')


def changes(made):
    """The requests made that aren't reads, as (method, path, body)."""
    return [(m["method"], m["path"], m["body"]) for m in made if m["method"] != "GET"]


def shares_changed(address, made):
    """The share renamed, the root shared and the other share stopped, each once, and the fake's
    shares left so."""
    problems = []
    if sorted(changes(made)) != sorted([RENAME_SHARE, SHARE_ROOT, STOP_SHARE]):
        problems.append("changing the shares asked %r, not the rename, the share and the stop" % changes(made))
    names = [share["name"] for share in fake_json(address, DRIVE_PATH) or []]
    if names != ["folder", "old backups", "photos"]:
        problems.append("the fake shares %r, not the shares as the window changed them" % names)
    return problems


def server_changed(address, made):
    """The server set, then the login started again, so that Log In's next link is on it."""
    problems = []
    if changes(made) != [CHANGE_SERVER, START_AGAIN]:
        problems.append("changing the control server asked %r, not its edit, then the start" % changes(made))
    if fake_json(address, "/localapi/v0/prefs")["ControlURL"] != "https://headscale.example.com":
        problems.append("the control server didn't change")
    status, _ = request(address, "POST", "/localapi/v0/login-interactive")
    link = fake_json(address, "/localapi/v0/status")["AuthURL"]
    if status != 204 or not link.startswith("https://headscale.example.com/"):
        problems.append("Log In's link isn't on the new control server: %r" % link)
    return problems


def server_kept(address, made):
    """A login came as the server was set: its account's server put back, and no login started."""
    problems = []
    if changes(made) != [CHANGE_SERVER, PUT_BACK]:
        problems.append("changing the control server as a login came asked %r, not its edit, then the "
                        "server put back" % changes(made))
    if fake_json(address, "/localapi/v0/prefs")["ControlURL"] != "https://controlplane.tailscale.com":
        problems.append("the control server wasn't put back for the login that came")
    return problems


# The requests that put the fake in a state, Tailspin's arguments besides
# --socket and --screenshot, the pages it then saves, the changes it may ask
# tailscaled for meanwhile, then, if any, the administrator's policy, what
# checks the fake and the requests made once Tailspin is done, and Tailspin's
# environment besides ENVIRONMENT.
STATES = [
    # With tailscaled choosing the exit node itself, the Automatic choice's
    # switch is on, and the mini window names the exit node after Automatic.
    # This run, and the three after it, save the other pages too, which the
    # fifth saves again, with the tailnet's own exit node in use.
    (AUTOMATIC, [], ["automatic-in-use", "mini-automatic"], set()),
    # With one of Mullvad's exit nodes in use, its city's switch is on, and the
    # mini window names its server.
    (MULLVAD_IN_USE, [], ["mullvad-in-use", "mini-mullvad"], set()),
    # With a tailscaled before 1.66, nothing is recommended, and the
    # Automatic choice's page says why it has no switch, quoting its version
    # as text, though it holds markup, as the preferences quote tailscaled's
    # error; that run's pages are saved over by the next, which saves the
    # ordinary ones.
    (MARKUP_TEXT, [], [], set()),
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
            "traffic",
            "mullvad",
            "automatic",
            "services",
            "sharing",
            "file-sharing",
            "peer",
            "watched",
            "ssh",
            "pinned",
            "pinned-search",
            "search",
            "menu",
            "add-account",
            "preferences",
            "share-port",
            "rename-share",
            "offer-route",
            "about",
            "send-to",
            "tray-menu",
            "notifications",
            "mini",
            "mini-exit-node",
            "mini-account",
        ],
        {PING},
    ),
    # It saves those pages again, the network check's too, then switches to the
    # other account, whose picture shows the window saying the client isn't its
    # operator; Tailspin fails if the window still has the network check of the
    # account it left, or the traffic of its devices.
    (
        CONNECTED,
        [NETCHECK, "--screenshot-switch"],
        ["switched"],
        {("POST", "/localapi/v0/profiles/c3d4")},
    ),
    # A device's connection, checked with its page's Check: relayed, for each likely reason, and
    # direct.
    (HARD_NAT, [NETCHECK, "--screenshot-connection=connection"], ["connection"], {PING}),
    (UDP_BLOCKED, [NETCHECK, "--screenshot-connection=connection-udp-blocked"],
     ["connection-udp-blocked"], {PING}),
    (NO_PORT_MAPPING, [NETCHECK, "--screenshot-connection=connection-no-port-mapping"],
     ["connection-no-port-mapping"], {PING}),
    (REASON_UNKNOWN, [NETCHECK, "--screenshot-connection=connection-unknown"], ["connection-unknown"],
     {PING}),
    (DIRECT, [NETCHECK, "--screenshot-connection=connection-direct"], ["connection-direct"], {PING}),
    # As in a Flatpak, whose sandbox can't start the computer's terminal: the first device online
    # that runs Tailscale SSH, with Copy Command pressed in Open Terminal's place.
    (CONNECTED, [], ["ssh-copy"], set(), None, None, {"TAILSPIN_TEST_FLATPAK": "1"}),
    (DISCONNECTED, [], ["mini-disconnected"], set()),
    # The Web Sharing page alone, where this device can't share, saying why: then Share a Port…
    # can't be pressed, but where the tailnet doesn't let it use Funnel, whose dialog says so as the
    # internet is chosen.
    (HTTPS_OFF, ["--screenshot-sharing=sharing-https-off"], ["sharing-https-off"], set()),
    (NOT_OPERATOR, ["--screenshot-sharing=sharing-not-operator"], ["sharing-not-operator"], set()),
    (PRE_SERVE, ["--screenshot-sharing=sharing-unsupported"], ["sharing-unsupported"], set()),
    (NO_FUNNEL, ["--screenshot-sharing=sharing-no-funnel"],
     ["sharing-no-funnel", "sharing-no-funnel-share-port"], set()),
    # The File Sharing page alone, where this device can't share folders, or open other devices',
    # saying why: then Add Folder…, or Open in Files, can't be pressed.
    (DRIVE_NOT_ALLOWED, ["--screenshot-file-sharing=file-sharing-not-allowed"],
     ["file-sharing-not-allowed"], set()),
    (PRE_DRIVE, ["--screenshot-file-sharing=file-sharing-unsupported"], ["file-sharing-unsupported"],
     set()),
    (NO_DRIVE_ACCESS, ["--screenshot-file-sharing=file-sharing-no-access"],
     ["file-sharing-no-access"], set()),
    # Through the window, a share renamed with its Rename dialog, a folder shared and another share
    # stopped.
    (DRIVE_CHANGE, ["--screenshot-file-sharing=file-sharing-change", "--screenshot-file-sharing-change"],
     ["file-sharing-change", "file-sharing-change-changed"],
     {RENAME_SHARE[:2], SHARE_ROOT[:2], STOP_SHARE[:2]}, None, shares_changed),
    # The devices by person, two groups collapsed through their headings, and a search for a
    # person's name.
    (PEOPLE, ["--screenshot-groups=groups"], ["groups", "groups-search"], set()),
    (LOGGED_OUT, [], ["logged-out", "control-server"], set()),
    (KEY_EXPIRED, [], ["login-expired"], set()),
    # Changing the control server through Change…'s dialog, typing the address and pressing Use
    # This Server, and with a login coming as the edit lands, which keeps its account's server.
    (LOGGED_OUT, ["--screenshot-control-server=control-server-changed"], ["control-server-changed"],
     {CHANGE_SERVER[:2], START_AGAIN[:2]}, None, server_changed),
    (LOGGED_OUT_LOGIN_MEANWHILE, ["--screenshot-control-server=control-server-kept"],
     ["control-server-kept"], {CHANGE_SERVER[:2]}, None, server_kept),
    # Then logging in, as Tailspin's Log In button asks.
    (LOGGED_OUT + [("POST", "/localapi/v0/login-interactive", None)], [], ["needs-login"], set()),
    # The administrator's policy, and tailscaled's: what they lock or hide asks tailscaled nothing.
    (CONNECTED, ["--screenshot-policy=policy-locked"],
     policy_pages("policy-locked", exit_node_locked=False, tray_menu=False), set(), POLICY_LOCKED),
    (CONNECTED, ["--screenshot-policy=policy-hidden"],
     policy_pages("policy-hidden", exit_node_locked=False, sharing=False, file_sharing=False), set(),
     POLICY_HIDDEN),
    (CONNECTED, ["--screenshot-policy=policy-malformed"], policy_pages("policy-malformed"), set(),
     POLICY_MALFORMED),
    (DAEMON_POLICY, ["--screenshot-policy=policy-tailscaled"],
     policy_pages("policy-tailscaled", preferences=False, tray_menu=False, sharing=False,
                  file_sharing=False), set(),
     None),
    # Run as Exit Node locked alone, while this device offers half of every IPv4 address: Offer…'s
    # dialog refuses the other half, which would make it an exit node all the same, and so does
    # the window, asking tailscaled nothing. Nothing else is locked, so no other page shows more.
    (HALF_EXIT, ["--screenshot-policy=policy-exit-locked"],
     ["policy-exit-locked", "policy-exit-locked-offer-route"], set(), POLICY_EXIT_LOCKED),
    # The login page: the administrator's policy locks Change…, hides it, or, malformed, locks it,
    # and tailscaled's names the server.
    (LOGGED_OUT, ["--screenshot-policy=policy-locked-login"], ["policy-locked-login"], set(),
     POLICY_LOCKED),
    (LOGGED_OUT, ["--screenshot-policy=policy-hidden-login"], ["policy-hidden-login"], set(),
     POLICY_HIDDEN),
    (LOGGED_OUT, ["--screenshot-policy=policy-malformed-login"], ["policy-malformed-login"], set(),
     POLICY_MALFORMED),
    (LOGGED_OUT_LOGIN_URL, ["--screenshot-policy=policy-tailscaled-login"], ["policy-tailscaled-login"],
     set(), None),
]

# Tailspin's icons, in data/icons, found as an installed Tailspin's are, for the
# About window and the notifications.
DATA = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "data")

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
    "XDG_DATA_DIRS": DATA + os.pathsep + (os.environ.get("XDG_DATA_DIRS") or "/usr/local/share:/usr/share"),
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


def screenshot(tailspin, address, folder, arguments, pages, environment=None):
    """Runs Tailspin once, with environment besides ENVIRONMENT; returns the problems found."""
    for page in pages:
        path = os.path.join(folder, page + ".png")
        if os.path.exists(path):
            os.remove(path)
    command = [tailspin, "--socket", address, "--screenshot", folder] + arguments
    try:
        result = subprocess.run(
            command,
            env={**os.environ, **ENVIRONMENT, **(environment or {})},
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


def pictures(folder, states):
    """The pages of states saved in folder, by their pictures' SHA-256 digests, the first of each
    picture; and the problems of pages that came out the same picture as one before them, which
    would mean one was saved before the window showed it."""
    seen, problems = {}, []
    for _, _, pages, *_ in states:
        for page in pages:
            path = os.path.join(folder, page + ".png")
            if not os.path.exists(path):
                continue
            with open(path, "rb") as f:
                digest = hashlib.sha256(f.read()).hexdigest()
            if digest in seen:
                problems.append("%s.png is the same picture as %s.png" % (page, seen[digest]))
            seen.setdefault(digest, page)
    return seen, problems


def run_states(tailspin, folder, policy, states, environment=None):
    """Puts the fake tailscaled in each of states in turn, as STATES has them, and runs Tailspin
    against it, saving its pages in folder, with environment besides ENVIRONMENT, and the
    administrator's policy at policy; returns the problems found, pages that came out the same
    picture among them."""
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
        for setup, arguments, pages, allowed, *rest in states:
            policy_text, after, own = (rest + [None, None, None])[:3]
            set_policy(policy, policy_text)
            arguments = [netcheck if a is NETCHECK else a for a in arguments]
            for method, path, body in setup:
                status, _ = request(address, method, path, body)
                if status not in (200, 204):
                    sys.exit("the fake tailscaled answered %s %s with status %d" % (method, path, status))
            setup_requests = len(requests_made(address))
            problems += screenshot(tailspin, address, folder, arguments, pages,
                                   {**(environment or {}), **(own or {})})
            made = requests_made(address)[setup_requests:]
            for method, path, _ in changes(made):
                if (method, path) not in allowed:
                    problems.append("Tailspin sent tailscaled %s %s" % (method, path))
            if after is not None:
                problems += after(address, made)
    finally:
        set_policy(policy, None)
        fake.stdin.close()
        try:
            fake.wait(timeout=10)
        except subprocess.TimeoutExpired:
            fake.kill()
    return problems + pictures(folder, states)[1]


def main():
    if len(sys.argv) != 4:
        sys.exit("usage: screenshots.py TAILSPIN FOLDER POLICY")
    tailspin, folder, policy = sys.argv[1], sys.argv[2], sys.argv[3]
    sys.stdout.reconfigure(line_buffering=True)  # keep stdout in step with stderr in logs
    os.makedirs(folder, exist_ok=True)

    problems = run_states(tailspin, folder, policy, STATES)
    for problem in problems:
        print("screenshots: " + problem, file=sys.stderr)
    if problems:
        return 1
    print("screenshots: saved %d pages in %s" % (len(pictures(folder, STATES)[0]), folder))
    return 0


if __name__ == "__main__":
    sys.exit(main())
