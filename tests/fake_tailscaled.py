#!/usr/bin/env python3
"""A fake of tailscaled's LocalAPI for Tailspin's tests.

It never talks to a real tailscaled. It serves a made-up tailnet from
tests/fixtures on the address given with --listen, follows the edits it is
sent, answers pings for its peers, streams its event bus to each watch as its
state changes, as the tailscaled of its version does, and offers test-only
controls under /fake/, a marker among them, by which the tests' Tailspin knows
it from a real tailscaled before it saves its pages. It prints
"LISTENING <addr>" once it listens, or "UNAVAILABLE <reason>" if it can't, and
exits when its standard input closes.
"""

import argparse
import copy
import hashlib
import ipaddress
import json
import math
import os
import posixpath
import pwd
import re
import select
import socket
import socketserver
import sys
import threading
import time
import unicodedata
import zlib
from datetime import datetime, timedelta, timezone
from http.server import BaseHTTPRequestHandler
from urllib.parse import parse_qs, unquote, urlsplit

LOCALAPI_HOST = "local-tailscaled.sock"
AUTH_URL = "https://login.example.invalid/a/0123456789abcdef"

BACKEND_STATES = {
    "running": "Running",
    "stopped": "Stopped",
    "starting": "Starting",
    "needs-login": "NeedsLogin",
    "needs-machine-auth": "NeedsMachineAuth",
    "no-state": "NoState",
}


class Refused(Exception):
    """An edit tailscaled turns down."""


class ProfileNotFound(Exception):
    """A profile ID tailscaled doesn't know."""


class NoSuggestion(Exception):
    """Why tailscaled can't recommend an exit node yet."""


# The booleans Go's strconv.ParseBool reads.
GO_BOOLS = {s: True for s in ("1", "t", "T", "TRUE", "true", "True")}
GO_BOOLS.update({s: False for s in ("0", "f", "F", "FALSE", "false", "False")})


def version_tuple(version):
    """A tailscaled version's major and minor numbers, as tailscaled's status gives them, for
    comparing: (1, 86) for "1.86.2-t1a2b3c4d5-g6e7f8a9b0"."""
    match = re.match(r"(\d+)\.(\d+)", version)
    if match is None:
        raise ValueError("unknown version %r" % version)
    return int(match.group(1)), int(match.group(2))


def distance(a, b):
    """The distance between two places, (latitude, longitude), in meters, as tailscaled's
    longLatDistance reckons it."""
    lat1, lon1, lat2, lon2 = (math.radians(x) for x in (a[0], a[1], b[0], b[1]))
    h = math.sin((lat2 - lat1) / 2) ** 2 + math.cos(lat1) * math.cos(lat2) * math.sin((lon2 - lon1) / 2) ** 2
    return 2 * 6371000 * math.asin(math.sqrt(h))


def go_json(value):
    """value as tailscaled's Go encoder writes it: compact, with <, >, &, U+2028 and U+2029
    escaped, and a newline after it. Those characters appear only in strings, where the escapes
    stand for them."""
    text = json.dumps(value, ensure_ascii=False, separators=(",", ":"))
    for c, escaped in (("<", "\\u003c"), (">", "\\u003e"), ("&", "\\u0026"),
                       ("\u2028", "\\u2028"), ("\u2029", "\\u2029")):
        text = text.replace(c, escaped)
    return (text + "\n").encode("utf-8")


def serve_etag(serve):
    """The serve configuration as tailscaled's json.Marshal writes it, without the newline its
    encoder adds, and its ETag, the SHA-256 of that, as tailscaled from 1.50 on sends it."""
    data = go_json(serve)[:-1]
    return data, hashlib.sha256(data).hexdigest()


# The capability that lists the ports Funnel can take, before "?ports=".
FUNNEL_PORTS_CAP = "https://tailscale.com/cap/funnel-ports"

# The SSH host key a peer that starts running Tailscale SSH gives, as the status lists one.
SSH_HOST_KEY = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIGZha2UgaG9zdCBrZXkgb2YgYSBmYWtlIHRhaWxuZXQh"


class GoDecodeError(ValueError):
    """What Go's JSON decoder can't read into the type it's given."""


def go_uint16(key):
    """A map key as Go's decoder reads one into a uint16."""
    if not re.fullmatch(r"[0-9]+", key) or int(key) > 65535:
        raise GoDecodeError("json: cannot unmarshal number %s into Go value of type uint16" % key)
    return int(key)


def go_field(value, kind, name):
    """A field as Go reads it: its type's zero value for null, else it must be of its type."""
    if value is None:
        return kind()
    if type(value) is not kind or (kind is int and isinstance(value, bool)):
        raise GoDecodeError("json: cannot unmarshal into Go struct field %s" % name)
    return value


def go_object(value, name):
    """An object Go reads into a struct or a map, or None for null."""
    if value is not None and not isinstance(value, dict):
        raise GoDecodeError("json: cannot unmarshal into Go struct field %s" % name)
    return value


def go_tcp_handler(value):
    """An ipn.TCPPortHandler, as Go reads it and writes it again: its zero fields left out."""
    value = go_object(value, "TCPPortHandler")
    if value is None:
        return None
    out = {}
    for key, kind in (("HTTPS", bool), ("HTTP", bool), ("TCPForward", str), ("TerminateTLS", str),
                      ("ProxyProtocol", int)):
        field = go_field(value.get(key), kind, "TCPPortHandler." + key)
        if field:
            out[key] = field
    return out


def go_web_server(value):
    """An ipn.WebServerConfig: its handlers by path, null when it has none, as Go writes a nil map."""
    value = go_object(value, "WebServerConfig")
    if value is None:
        return None
    handlers = go_object(value.get("Handlers"), "WebServerConfig.Handlers")
    if handlers is None:
        return {"Handlers": None}
    out = {}
    for mount, handler in handlers.items():
        handler = go_object(handler, "HTTPHandler")
        if handler is None:
            out[mount] = None
            continue
        kept = {}
        for key in ("Path", "Proxy", "Text"):
            field = go_field(handler.get(key), str, "HTTPHandler." + key)
            if field:
                kept[key] = field
        caps = handler.get("AcceptAppCaps")
        if caps:
            kept["AcceptAppCaps"] = caps
        field = go_field(handler.get("Redirect"), str, "HTTPHandler.Redirect")
        if field:
            kept["Redirect"] = field
        out[mount] = kept
    return {"Handlers": dict(sorted(out.items()))}


def go_serve_config(value, nested=False):
    """value, decoded JSON, as tailscaled keeps it: decoded into an ipn.ServeConfig, which leaves out
    the fields it doesn't know, then written as Go writes it, its fields in their order, its maps'
    keys sorted, empty ones left out. A terminal's configuration, nested, has no terminals' of its
    own. Raises GoDecodeError for what Go couldn't decode."""
    value = go_object(value, "ServeConfig")
    if value is None:
        return {}
    out = {}
    tcp = go_object(value.get("TCP"), "ServeConfig.TCP")
    if tcp:
        # Go sorts a map's keys as it writes them, as strings: "10000" before "443".
        ports = {str(go_uint16(key)): go_tcp_handler(handler) for key, handler in tcp.items()}
        out["TCP"] = dict(sorted(ports.items()))
    web = go_object(value.get("Web"), "ServeConfig.Web")
    if web:
        out["Web"] = {hp: go_web_server(server) for hp, server in sorted(web.items())}
    services = go_object(value.get("Services"), "ServeConfig.Services")
    if services:
        out["Services"] = dict(sorted(services.items()))
    funnel = go_object(value.get("AllowFunnel"), "ServeConfig.AllowFunnel")
    if funnel:
        out["AllowFunnel"] = {hp: go_field(on, bool, "ServeConfig.AllowFunnel") for hp, on in sorted(funnel.items())}
    foreground = go_object(value.get("Foreground"), "ServeConfig.Foreground")
    if foreground and not nested:
        out["Foreground"] = {
            session: None if config is None else go_serve_config(config, nested=True)
            for session, config in sorted(foreground.items())
        }
    return out


def needs_local_admin(config):
    """Whether a serve configuration serves a file or folder, or forwards to a Unix socket, which
    tailscaled lets root alone set, as its HasPathHandler and IsServingUnixAny say: in its own web
    servers and handlers, a terminal's or a service's."""
    configs = [config] + [c for c in (config.get("Foreground") or {}).values() if isinstance(c, dict)]
    configs += [s for s in (config.get("Services") or {}).values() if isinstance(s, dict)]
    for c in configs:
        for handler in (c.get("TCP") or {}).values():
            if isinstance(handler, dict) and str(handler.get("TCPForward") or "").startswith("unix:"):
                return True
        for server in (c.get("Web") or {}).values():
            handlers = server.get("Handlers") if isinstance(server, dict) else None
            for handler in (handlers or {}).values():
                if isinstance(handler, dict) and (
                    handler.get("Path") or str(handler.get("Proxy") or "").startswith("unix:")
                ):
                    return True
    return False


def funnel_on(config):
    """Whether a serve configuration, or a terminal's in it, lets Funnel reach anything."""
    return any((config.get("AllowFunnel") or {}).values()) or any(
        funnel_on(c) for c in (config.get("Foreground") or {}).values() if c)


# The node attributes the tailnet's policy gives a device that may share folders through Taildrive,
# and one that may open other devices' shares.
DRIVE_SHARE_ATTR = "drive:share"
DRIVE_ACCESS_ATTR = "drive:access"
DRIVE_NOT_ENABLED = ('taildrive sharing not enabled, please add the attribute "drive:share" to this '
                     'node in your ACLs\' "nodeAttrs" section\n')
# drive.ErrInvalidShareName's text.
INVALID_SHARE_NAME = "Share names may only contain the letters a-z, underscore _, parentheses (), or spaces"


def client_user():
    """The client's user name, as tailscaled shares a folder as the user who asks: this process's
    user's, as the tests run as it; GLib's "somebody", which Tailspin then compares it with, for a
    user the system's database doesn't list, as in a container run as an arbitrary user."""
    try:
        return pwd.getpwuid(os.getuid()).pw_name
    except KeyError:
        return "somebody"


def drive_share_name(name):
    """A share's name as tailscaled's NormalizeShareName makes it: in lower case, without the spaces
    around it; None for one it refuses."""
    name = name.lower().strip()
    return name if re.fullmatch(r"[a-z0-9_() ]+", name) else None


def go_drive_share(value):
    """A drive.Share as Go's decoder reads one from a PUT's body: its name, path and user, by their
    JSON names, as strings."""
    obj = go_object(value, "drive.Share") or {}
    return {key: go_field(obj.get(key), str, "Share." + key) for key in ("name", "path", "who")}


def go_clean(path):
    """path as Go's path.Clean has it."""
    path = posixpath.normpath(path)
    return "/" + path.lstrip("/") if path.startswith("//") else path


def go_stat_error(path, e):
    """os.Stat's error, as Go writes it."""
    reason = e.strerror or "error"
    return "stat %s: %s" % (path, reason[:1].lower() + reason[1:])


def go_time(text):
    """The instant a Go JSON time stands for, as fromisoformat reads it before Python 3.11 too, which
    takes neither "Z" nor more than six digits of a second."""
    match = re.fullmatch(r"(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d)(?:\.(\d+))?(Z|[+-]\d\d:\d\d)", text)
    if match is None:
        raise ValueError("not a Go time: %r" % text)
    seconds, fraction, zone = match.groups()
    fraction = "." + fraction[:6].ljust(6, "0") if fraction else ""
    return datetime.fromisoformat(seconds + fraction + ("+00:00" if zone == "Z" else zone))


def shifted_time(text, seconds):
    """A Go JSON time, seconds later, in UTC; Go's zero time, which stands for never, as it is."""
    when = go_time(text)
    if when.year == 1:
        return text
    return (when + timedelta(seconds=seconds)).astimezone(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def zero_like(value):
    """The zero value Go would decode a missing MaskedPrefs field to."""
    if value is None:
        return None
    return type(value)()


def new_profile_prefs(prefs):
    """The prefs of the empty profile tailscaled switches to as it logs out:
    ipn.NewPrefs() for Linux, logged out and without a login ("Config"), with
    the fields it leaves unset zero."""
    fresh = {key: zero_like(value) for key, value in prefs.items()}
    fresh.update(
        {
            "CorpDNS": True,
            "NetfilterMode": 2,
            "NoStatefulFiltering": "true",
            "AutoUpdate": {"Check": True, "Apply": None},
            "LoggedOut": True,
            "Config": None,
        }
    )
    return fresh


def login_profile(pid, name, user_id, display_name, magic_dns, domain, tailnet, node_id, created):
    """A profile tailscaled saved, as it encodes an ipn.LoginProfile."""
    return {
        "ID": pid,
        "Name": name,
        "NetworkProfile": {"MagicDNSName": magic_dns, "DomainName": domain, "DisplayName": tailnet},
        "Key": "profile-" + pid,
        "UserProfile": {"ID": user_id, "LoginName": name, "DisplayName": display_name, "ProfilePicURL": ""},
        "NodeID": node_id,
        "LocalUserID": "",
        "ControlURL": "https://controlplane.tailscale.com",
        "Created": created,
    }


# This device's two accounts: the fixtures' and another, oldest first, as tailscaled lists them.
MAIN_PROFILE = login_profile(
    "a1b2", "alex@example.com", 1001, "Alex Example", "example-tailnet.ts.net",
    "example-tailnet.ts.net", "", "nSelf1CNTRL", "2025-01-01T00:00:00Z",
)
WORK_PROFILE = login_profile(
    "c3d4", "alex_w@work.example", 2001, "Alex Work", "work-tailnet.ts.net", "work.example",
    "Work", "nWork1CNTRL", "2025-06-01T00:00:00Z",
)

# The new profile tailscaled keeps, unsaved, until a login on it finishes.
NEW_PROFILE = {
    "ID": "",
    "Name": "",
    "NetworkProfile": {"MagicDNSName": "", "DomainName": "", "DisplayName": ""},
    "Key": "",
    "UserProfile": {"ID": 0, "LoginName": "", "DisplayName": "", "ProfilePicURL": ""},
    "NodeID": "",
    "LocalUserID": "",
    "ControlURL": "",
}


def synthetic_peer(i):
    return {
        "ID": "nSynth%dCNTRL" % i,
        "HostName": "host-%04d" % i,
        "DNSName": "host-%04d.example-tailnet.ts.net." % i,
        "OS": "linux",
        "UserID": 1001,
        "TailscaleIPs": ["100.101.%d.%d" % (i // 250, i % 250 + 1)],
        "RxBytes": i,
        "TxBytes": i * 2,
        "Created": "2025-01-01T00:00:00Z",
        "LastSeen": "0001-01-01T00:00:00Z",
        "LastHandshake": "0001-01-01T00:00:00Z",
        "Online": i % 3 != 0,
        "ExitNode": False,
        "ExitNodeOption": i % 10 == 0,
        "Active": False,
    }


# Several people's devices, and more tagged ones, which the "people" scenario adds to the fixture's
# tailnet, as a tailnet of a few people has them: the people, by user ID, as the status's User map
# lists them, two of them going by one display name, the Café's owner, whom the fixture's map
# leaves out, among them; then each device, by its stable ID, host name, operating system, owner's
# user ID, whether it's online, and its ACL tags, those of the fixture's tagged-devices user among
# them.
PEOPLE = {
    1003: ("robin@example.com", "Robin Park"),
    1006: ("sam@example.com", "Sam Rivera"),
    1007: ("jordan@example.com", "Jordan Lee"),
    1008: ("chris@example.com", "Chris Morgan"),
    1009: ("cmorgan@example.org", "Chris Morgan"),
}
PEOPLE_DEVICES = [
    ("nSamMac20CNTRL", "sams-macbook", "macOS", 1006, True, None),
    ("nSamPhone21CNTRL", "sams-iphone", "iOS", 1006, False, None),
    ("nJordanPC22CNTRL", "jordan-desktop", "windows", 1007, True, None),
    ("nJordanPhone23CNTRL", "jordan-pixel", "android", 1007, True, None),
    ("nJordanTab24CNTRL", "jordan-tablet", "android", 1007, False, None),
    ("nChris25CNTRL", "chris-laptop", "linux", 1008, True, None),
    ("nMorgan26CNTRL", "morgan-laptop", "macOS", 1009, False, None),
    ("nCI27CNTRL", "ci-runner", "linux", 1002, True, ["tag:ci"]),
    ("nPrinter28CNTRL", "office-printer", "linux", 1002, False, ["tag:printer"]),
    ("nStorage29CNTRL", "storage", "linux", 1002, True, ["tag:server", "tag:backup"]),
]


def person_peer(i, device):
    """One of PEOPLE_DEVICES as the status lists a peer, the i-th, with addresses of its own."""
    stable_id, host, os_name, user_id, online, tags = device
    ip = "100.100.30.%d" % (i + 1)
    peer = {
        "ID": stable_id,
        "PublicKey": "nodekey:" + hashlib.sha256(stable_id.encode("utf-8")).hexdigest(),
        "HostName": host,
        "DNSName": host + ".example-tailnet.ts.net.",
        "OS": os_name,
        "UserID": user_id,
        "TailscaleIPs": [ip, "fd7a:115c:a1e0::1e:%x" % (i + 1)],
        "AllowedIPs": [ip + "/32", "fd7a:115c:a1e0::1e:%x/128" % (i + 1)],
        "Addrs": None,
        "CurAddr": "",
        "Relay": "fra",
        "RxBytes": 0,
        "TxBytes": 0,
        "Created": "2025-02-01T00:00:00Z",
        "LastWrite": "0001-01-01T00:00:00Z",
        "LastSeen": "0001-01-01T00:00:00Z" if online else "2026-11-14T08:00:00Z",
        "LastHandshake": "0001-01-01T00:00:00Z",
        "Online": online,
        "ExitNode": False,
        "ExitNodeOption": False,
        "Active": False,
        "PeerAPIURL": ["http://%s:41112" % ip] if online else None,
        "TaildropTarget": 0,
        "NoFileSharingReason": "",
        "InNetworkMap": True,
        "InMagicSock": False,
        "InEngine": False,
    }
    if tags:
        peer["Tags"] = list(tags)
    return peer


def made_up_minute(minute):
    """A device's made-up traffic over a minute of an hour, 0 to 59, in bytes received from it and
    sent to it: a few kB a second the whole hour, a download from it, a video call, then files
    sent to it. Integers alone, so that the screenshots come out the same wherever they're made."""
    rx = 240000 + 37000 * (minute * 7 % 5)
    tx = 90000 + 11000 * (minute * 3 % 4)
    if 5 <= minute <= 12:
        rx += (18, 42, 57, 57, 54, 57, 44, 15)[minute - 5] * 1000000
        tx += 600000
    if 26 <= minute <= 43:
        rx += 17000000 + 1000000 * (minute % 3)
        tx += 14000000 + 1000000 * (minute % 2)
    if 49 <= minute <= 54:
        rx += 500000
        tx += (20, 52, 57, 57, 55, 24)[minute - 49] * 1000000
    return rx, tx


def valid_base_name(name):
    """Whether a peer takes a file's name, as tailscale's validateBaseName decides."""
    if not name or name.strip() != name or len(name.encode("utf-8")) > 255:
        return False
    if name in (".", "..") or name.endswith(".partial") or name.endswith(".deleted"):
        return False
    for c in name:
        # Go's unicode.IsGraphic: letters, marks, numbers, punctuation, symbols, spaces (Zs).
        category = unicodedata.category(c)
        if c in '/\\:*"<>|' or category[0] == "C" or category in ("Zl", "Zp"):
            return False
    return True


def partial_fits(name, sender_id):
    """Whether a peer can keep the file, unfinished, as NAME.SENDER_ID.partial,
    which tailscale's joinDir takes at 255 bytes at most."""
    suffix = ("." + sender_id if sender_id else "") + ".partial"
    return len((name + suffix).encode("utf-8")) <= 255


# ---- The network check's servers ----
#
# STUN servers for the DERP regions, a router answering NAT-PMP, PCP and UPnP's
# discovery, a plain HTTP server for the captive portal check, and a TCP
# listener in a DERP server's stead, all on loopback; GET /fake/netcheck says
# where. Each region's STUN server answers, after its delay, only requests as
# Tailscale's DERP servers take them: with SOFTWARE "tailnode" and a FINGERPRINT.

STUN_COOKIE = 0x2112A442
DEFAULT_MAPPED = "203.0.113.10:41641"
# Where each region is, too, from which tailscaled recommends the nearest of Mullvad's exit nodes.
DEFAULT_REGIONS = [
    {"id": 1, "code": "fra", "name": "Frankfurt", "delay": 0.012, "latitude": 50.1109, "longitude": 8.6821},
    {"id": 2, "code": "lhr", "name": "London", "delay": 0.021, "latitude": 51.5072, "longitude": -0.1276},
    {"id": 3, "code": "nyc", "name": "New York City", "delay": 0.083, "latitude": 40.7128, "longitude": -74.006},
    {"id": 4, "code": "sin", "name": "Singapore", "delay": 0.161, "latitude": 1.3521, "longitude": 103.8198},
]
MAX_REGIONS = 6


def stun_request_ok(data):
    """Whether data is a Binding Request as Tailscale's DERP servers take one."""
    if len(data) < 20 or data[0:2] != b"\x00\x01" or int.from_bytes(data[4:8], "big") != STUN_COOKIE:
        return False
    if 20 + int.from_bytes(data[2:4], "big") != len(data):
        return False
    pos, software, last = 20, False, None
    while pos < len(data):
        if len(data) - pos < 4:
            return False
        kind = int.from_bytes(data[pos : pos + 2], "big")
        n = int.from_bytes(data[pos + 2 : pos + 4], "big")
        value = data[pos + 4 : pos + 4 + n]
        if len(value) != n:
            return False
        if kind == 0x8022 and value == b"tailnode":
            software = True
        if kind == 0x8028:
            want = (zlib.crc32(data[:pos]) ^ 0x5354554E) & 0xFFFFFFFF
            if n != 4 or int.from_bytes(value, "big") != want:
                return False
        last = kind
        pos += 4 + ((n + 3) & ~3)
    return software and last == 0x8028


def stun_response(txid, mapped, kind):
    """A Binding Success Response saying mapped ("ip:port"), as XOR-MAPPED-ADDRESS or MAPPED-ADDRESS;
    or an error response, or garbage."""
    if kind == "error":
        return (0x0111).to_bytes(2, "big") + b"\x00\x00" + STUN_COOKIE.to_bytes(4, "big") + txid
    if kind == "garbage":
        return b"\x01\x01\x00\x08" + STUN_COOKIE.to_bytes(4, "big") + txid + b"\x00\x20"
    host, _, port = mapped.rpartition(":")
    host = host.strip("[]")
    family = socket.AF_INET6 if ":" in host else socket.AF_INET
    ip = socket.inet_pton(family, host)
    port = int(port)
    fam = b"\x02" if family == socket.AF_INET6 else b"\x01"
    if kind == "mapped":
        attr = 0x0001
        value = b"\x00" + fam + port.to_bytes(2, "big") + ip
    else:
        attr = 0x0020
        key = STUN_COOKIE.to_bytes(4, "big") + txid
        value = b"\x00" + fam + (port ^ 0x2112).to_bytes(2, "big") + bytes(a ^ key[i] for i, a in enumerate(ip))
    attrs = attr.to_bytes(2, "big") + len(value).to_bytes(2, "big") + value
    return (0x0101).to_bytes(2, "big") + len(attrs).to_bytes(2, "big") + STUN_COOKIE.to_bytes(4, "big") + txid + attrs


class Netcheck:
    """The network check's servers, and what a scenario makes of them."""

    def __init__(self):
        self.lock = threading.Lock()
        self.stun4 = []
        self.stun6 = []
        for _ in range(MAX_REGIONS):
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.bind(("127.0.0.1", 0))
            self.stun4.append(s)
        # Servers at 127.0.0.2, which tailscale doesn't take for tests' ("test_node": false).
        self.stun4b = []
        for s4 in self.stun4:
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.bind(("127.0.0.2", s4.getsockname()[1]))
            self.stun4b.append(s)
        self.ipv6 = True
        try:
            for s4 in self.stun4:
                s = socket.socket(socket.AF_INET6, socket.SOCK_DGRAM)
                s.bind(("::1", s4.getsockname()[1]))
                self.stun6.append(s)
        except OSError:
            self.ipv6 = False
            for s in self.stun6:
                s.close()
            self.stun6 = []
        self.pxp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.pxp.bind(("127.0.0.1", 0))
        self.upnp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.upnp.bind(("127.0.0.1", 0))
        # UPnP's multicast group, as a test names it: 127.0.0.2, on the same port.
        self.upnp_group = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.upnp_group.bind(("127.0.0.2", self.upnp.getsockname()[1]))
        self.http = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.http.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.http.bind(("127.0.0.1", 0))
        self.http.listen(16)
        self.derp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.derp.bind(("127.0.0.1", 0))
        self.derp.listen(64)
        # A DERP server reached over IPv6 alone, where loopback has it: its port is closed on 127.0.0.1.
        self.derp6 = None
        if self.ipv6:
            self.derp6 = socket.socket(socket.AF_INET6, socket.SOCK_STREAM)
            self.derp6.bind(("::1", 0))
            self.derp6.listen(64)
        closed = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        closed.bind(("127.0.0.1", 0))
        self.closed_port = closed.getsockname()[1]  # nothing listens there: refused
        closed.close()
        self.reset({})
        for slot, s in enumerate(self.stun4 + self.stun4b + self.stun6):
            threading.Thread(target=self.serve_stun, args=(s, slot % MAX_REGIONS), daemon=True).start()
        threading.Thread(target=self.serve_pxp, daemon=True).start()
        threading.Thread(target=self.serve_upnp, args=(self.upnp, False), daemon=True).start()
        threading.Thread(target=self.serve_upnp, args=(self.upnp_group, True), daemon=True).start()
        threading.Thread(target=self.serve_http, daemon=True).start()
        threading.Thread(target=self.serve_derp, args=(self.derp,), daemon=True).start()
        if self.derp6 is not None:
            threading.Thread(target=self.serve_derp, args=(self.derp6,), daemon=True).start()

    def reset(self, options):
        with self.lock:
            self.null_map = options.get("derp_map", True) is None
            # tailscaled failing the DERP map's request, with this status.
            self.derp_map_status = int(options.get("derp_map_status", 200))
            self.regions = [dict(r) for r in options.get("regions", DEFAULT_REGIONS)][:MAX_REGIONS]
            self.scores = {int(k): v for k, v in options.get("scores", {}).items()}
            # The router: which of NAT-PMP, PCP and UPnP it answers.
            self.pmp = bool(options.get("pmp", True))
            self.pcp = bool(options.get("pcp", False))
            self.upnp_on = bool(options.get("upnp", True))
            # Whether UPnP's discovery is answered only at its multicast group, as some routers do.
            self.upnp_group_only = bool(options.get("upnp_group_only", False))
            # The plain HTTP server's answers to /generate_204, the captive portal check's and the
            # latency's over TCP: "ok", "portal", "no_header", or "silent"; "lf", the right answer
            # with lines ended by line feeds alone and the header's name in lower case;
            # "lf_redirect", a portal's redirect so; "redirect_big", one whose head is 6 kB long; or
            # "two_headers", two responses, the first not the challenge's;
            # and how long it takes.
            self.captive = options.get("captive", "ok")
            self.http_delay = float(options.get("http_delay", 0))
            # Whether the DERP servers take TCP, as for latency when UDP is blocked.
            self.derp_tcp = bool(options.get("derp_tcp", True))
            self.stun_requests = 0
            self.bad_requests = 0
            self.http_requests = []
            self.pcp_client = ""
            # Each request the router has dealt with, in order, once read and, where it answers that
            # protocol, answered: "nat_pmp", "pcp", "upnp" or "upnp_group", UPnP's discovery at the
            # group, and the port it came from, as "nat_pmp 41234".
            self.router_handled = []

    def derp_map(self):
        with self.lock:
            if self.null_map:
                return None
            regions = {}
            for slot, r in enumerate(self.regions):
                # "addresses": false names a server without its addresses, to be looked up.
                addresses = r.get("addresses", True)
                node = {
                    "Name": "%da" % r["id"],
                    "RegionID": r["id"],
                    "HostName": r.get("hostname", "derp%d.fake.invalid" % r["id"]),
                    "IPv4": ("127.0.0.1" if r.get("test_node", True) else "127.0.0.2") if addresses else "",
                    "IPv6": ("::1" if self.ipv6 and r.get("ipv6", True) else "none") if addresses else "",
                    "STUNPort": self.stun4[slot].getsockname()[1],
                    # "derp_ipv6_only": its DERP server takes TCP over IPv6 alone, as on a network
                    # without IPv4.
                    "DERPPort": (
                        self.derp6.getsockname()[1]
                        if r.get("derp_ipv6_only") and self.derp6 is not None
                        else self.derp.getsockname()[1] if self.derp_tcp else self.closed_port
                    ),
                    "CanPort80": r.get("can_port80", True),
                    # "stun_only": a STUN server alone, which a check asks nothing over TCP
                    "STUNOnly": r.get("stun_only", False),
                }
                regions[str(r["id"])] = {
                    "RegionID": r["id"],
                    "RegionCode": r["code"],
                    "RegionName": r["name"],
                    "Avoid": r.get("avoid", False),
                    "NoMeasureNoHome": r.get("no_measure", False),
                    "Nodes": [node],
                }
            m = {"Regions": regions}
            if self.scores:
                m["HomeParams"] = {"RegionScore": {str(k): v for k, v in self.scores.items()}}
            return m

    def region_id(self, code):
        """The ID of the DERP map's region with this code, or None."""
        with self.lock:
            return next((r["id"] for r in self.regions if r["code"] == code), None)

    def region_code(self, region_id):
        """The code of the DERP map's region with this ID, or ""."""
        with self.lock:
            return next((r["code"] for r in self.regions if r["id"] == region_id), "")

    def latencies(self):
        """Each region's latency, by its code, as a network check measures it."""
        with self.lock:
            return {r["code"]: r["delay"] for r in self.regions if not r.get("no_measure")}

    def home(self):
        """Where this device's home region, the nearest, is: (latitude, longitude), or None."""
        with self.lock:
            regions = [r for r in self.regions if not r.get("no_measure")]
            if not regions:
                return None
            nearest = min(regions, key=lambda r: r["delay"])
            if "latitude" not in nearest:
                return None
            return nearest["latitude"], nearest["longitude"]

    def where(self):
        with self.lock:
            return {
                "pxp_port": self.pxp.getsockname()[1],
                "upnp_port": self.upnp.getsockname()[1],
                "http_port": self.http.getsockname()[1],
                "ipv6": self.ipv6,
                "stun_requests": self.stun_requests,
                "bad_requests": self.bad_requests,
                "http_requests": list(self.http_requests),
                "pcp_client": self.pcp_client,
                "router_handled": list(self.router_handled),
            }

    def serve_stun(self, s, slot):
        v6 = s.family == socket.AF_INET6
        while True:
            try:
                data, addr = s.recvfrom(2048)
            except OSError:
                return
            with self.lock:
                if not stun_request_ok(data):
                    self.bad_requests += 1
                    continue
                self.stun_requests += 1
                if slot >= len(self.regions):
                    continue
                r = self.regions[slot]
                # The first requests a region drops, over each IP version, as lost packets: "drop" for
                # both, or "drop4" and "drop6" for one.
                dropped = "dropped6" if v6 else "dropped4"
                if r.get(dropped, 0) < int(r.get("drop6" if v6 else "drop4", r.get("drop", 0))):
                    r[dropped] = r.get(dropped, 0) + 1
                    continue
                kind = r.get("answer6" if v6 else "answer", "xor")
                mapped = r.get("mapped6" if v6 else "mapped", "[2001:db8::10]:41641" if v6 else DEFAULT_MAPPED)
                delay = float(r.get("delay", 0))
                # The answers a region holds, over each IP version, till this many requests came from
                # one client, then sends together: "hold" for both, or "hold4" and "hold6" for one.
                # Counted for each client, so an earlier check's requests, read late, don't count.
                client = r.setdefault("clients", {}).setdefault(addr, {"came": 0, "held": []})
                client["came"] += 1
                client["held"].append((s, data[8:20]))
                if client["came"] < int(r.get("hold6" if v6 else "hold4", r.get("hold", 0))):
                    continue
                answers, client["held"] = client["held"], []
            if kind == "none":
                continue
            for at, txid in answers:
                reply = stun_response(txid, mapped, kind)
                threading.Timer(delay, at.sendto, args=(reply, addr)).start()

    def serve_pxp(self):
        while True:
            try:
                data, addr = self.pxp.recvfrom(2048)
            except OSError:
                return
            with self.lock:
                pmp, pcp = self.pmp, self.pcp
                if len(data) == 24 and data[0] == 2:
                    self.pcp_client = socket.inet_ntop(socket.AF_INET6, data[8:24])
            if data == b"\x00\x00":  # NAT-PMP: the external address
                if pmp:
                    self.pxp.sendto(b"\x00\x80\x00\x00" + (1234).to_bytes(4, "big") + bytes([203, 0, 113, 10]), addr)
                self.router_handled_one("nat_pmp", addr)
            elif len(data) == 24 and data[0] == 2 and data[1] == 0:  # PCP: ANNOUNCE
                if pcp:
                    self.pxp.sendto(b"\x02\x80\x00\x00" + bytes(4) + (1234).to_bytes(4, "big") + bytes(12), addr)
                self.router_handled_one("pcp", addr)

    def serve_upnp(self, sock, group):
        while True:
            try:
                data, addr = sock.recvfrom(2048)
            except OSError:
                return
            with self.lock:
                on = self.upnp_on and (group or not self.upnp_group_only)
            if data.startswith(b"M-SEARCH") and b":InternetGatewayDevice:" in data:
                if on:
                    sock.sendto(
                        b"HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=120\r\n"
                        b"ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n"
                        b"USN: uuid:fake-router::urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n"
                        b"LOCATION: http://127.0.0.1:1/rootDesc.xml\r\n\r\n",
                        addr,
                    )
                self.router_handled_one("upnp_group" if group else "upnp", addr)

    def router_handled_one(self, what, addr):
        with self.lock:
            self.router_handled.append("%s %d" % (what, addr[1]))

    def serve_http(self):
        while True:
            try:
                conn, _ = self.http.accept()
            except OSError:
                return
            threading.Thread(target=self.answer_http, args=(conn,), daemon=True).start()

    def answer_http(self, conn):
        with conn:
            conn.settimeout(5)
            head = b""
            try:
                while b"\r\n\r\n" not in head and len(head) < 8192:
                    piece = conn.recv(4096)
                    if not piece:
                        return
                    head += piece
            except OSError:
                return
            lines = head.split(b"\r\n")
            challenge = ""
            for line in lines[1:]:
                name, _, value = line.partition(b":")
                if name.strip().lower() == b"x-tailscale-challenge":
                    challenge = value.strip().decode("latin-1")
            with self.lock:
                mode = self.captive
                delay = self.http_delay
                self.http_requests.append({"challenge": challenge})
            time.sleep(delay)
            if mode == "silent":
                time.sleep(4)
                return
            if mode == "portal":
                page = b"<html><body>Log in to use this Wi-Fi.</body></html>"
                reply = b"HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: %d\r\n\r\n%s" % (len(page), page)
            elif mode == "no_header":
                reply = b"HTTP/1.1 204 No Content\r\n\r\n"
            elif mode == "two_headers":
                reply = (b"HTTP/1.1 204 No Content\r\nX-Tailscale-Response: response ts_elsewhere\r\n"
                         b"X-Tailscale-Response: response %s\r\n\r\n" % challenge.encode("latin-1"))
            elif mode == "lf":
                reply = b"HTTP/1.1 204 No Content\nx-tailscale-response: response %s\n\n" % challenge.encode("latin-1")
            elif mode == "lf_redirect":
                reply = b"HTTP/1.1 302 Found\nLocation: http://portal.fake.invalid/\n\n"
            elif mode == "redirect_big":
                reply = (b"HTTP/1.1 302 Found\r\nLocation: http://portal.fake.invalid/\r\n"
                         b"Set-Cookie: session=%s\r\nContent-Length: 0\r\n\r\n" % (b"x" * 6000))
            else:
                reply = b"HTTP/1.1 204 No Content\r\nX-Tailscale-Response: response %s\r\n\r\n" % challenge.encode("latin-1")
            try:
                conn.sendall(reply)
            except OSError:
                pass

    def serve_derp(self, listener):
        while True:
            try:
                conn, _ = listener.accept()
            except OSError:
                return
            conn.close()


# ---- Pings ----
#
# POST /localapi/v0/ping answers as tailscaled's servePing does: its checks of
# the query first, then the engine's ipnstate.PingResult. An address no peer
# has gets "no matching peer", as does any while tailscaled isn't running, and
# this device's own the local IP's error. An online peer answers a disco ping
# the way its status says it's reached: its CurAddr directly, else through its
# PeerRelay, else through its home DERP region, Relay, if the fake's DERP map
# has that region; other types of ping, such as TSMP, without saying which way.
# An offline peer, or one reached none of those ways, never answers, as
# tailscaled has nowhere to send a ping to one whose home region its map lacks:
# the request waits till the client hangs up, as tailscaled waits for the
# request's context to end.
#
# A scenario's "pings" script the answers for an address instead, used in turn,
# the last one kept for the pings after: {"endpoint": "IP:PORT"}, {"peer_relay":
# "IP:PORT:vni:N"} or {"derp": REGION_ID}, a reply with "latency" in seconds;
# {"err": TEXT}, tailscaled's reason there's none; {"silent": true}, no answer;
# {"status": CODE, "text": TEXT}, an HTTP error; {"raw": TEXT}, that body with
# status 200; each with "delay", the seconds the answer takes.

DEFAULT_LATENCY = {"direct": 0.0123, "peer_relay": 0.0251, "derp": 0.0412}
# How long a ping without an answer waits for its client to hang up, at most.
PING_HOLD_SECONDS = 60
# strconv.Atoi's integers.
GO_INT = re.compile(r"[+-]?[0-9]+\Z")


def same_ip(a, b):
    try:
        return ipaddress.ip_address(a) == ipaddress.ip_address(b)
    except ValueError:
        return False


def ping_result(ip, peer=None, err="", latency=0, endpoint="", peer_relay="", derp_id=0, derp_code="", local=False):
    """An ipnstate.PingResult as tailscaled encodes it: the peer's address and
    name once the engine found it, the local IP's flag only when set."""
    result = {
        "IP": ip,
        "NodeIP": "",
        "NodeName": "",
        "Err": err,
        "LatencySeconds": latency,
        "Endpoint": endpoint,
        "PeerRelay": peer_relay,
        "DERPRegionID": derp_id,
        "DERPRegionCode": derp_code,
    }
    if peer is not None:
        result["NodeIP"] = (peer.get("TailscaleIPs") or [""])[0]
        result["NodeName"] = (peer.get("DNSName") or "").split(".")[0] or peer.get("HostName", "")
    if local:
        result["IsLocalIP"] = True
    return result


# The IPN bus, tailscaled's event stream at /localapi/v0/watch-ipn-bus: ipn.State by name, and the
# ipn.NotifyWatchOpt bits the fake takes.
IPN_STATES = {"NoState": 0, "InUseOtherUser": 1, "NeedsLogin": 2, "NeedsMachineAuth": 3, "Stopped": 4,
              "Starting": 5, "Running": 6}
NOTIFY_INITIAL_STATE = 1 << 1
NOTIFY_INITIAL_PREFS = 1 << 2
NOTIFY_INITIAL_NETMAP = 1 << 3  # refused from 1.104
NOTIFY_NO_PRIVATE_KEYS = 1 << 4  # needed, from 1.54 to 1.90, by a user who isn't root or the operator
NOTIFY_RATE_LIMIT = 1 << 8  # refused beside devices' changes in 1.102, and from 1.104 at all
NOTIFY_PEER_CHANGES = 1 << 12  # from 1.98
NOTIFY_NO_NETMAP = 1 << 13  # from 1.100
NOTIFY_INITIAL_STATUS = 1 << 14  # from 1.100
NOTIFY_PEER_PATCHES = 1 << 15  # from 1.100
NOTIFY_IN_PROCESS = 1 << 16  # never over the LocalAPI, from 1.102
NOTIFY_POLICY = 1 << 17  # from 1.102
# What tailscaled says as it closes a watch that fell behind.
FELL_BEHIND = "IPN bus consumer fell behind; closing watch"
# The fields of a status entry that the bus never carries: how traffic to the device goes, and its
# counters, which tailscaled's engine has, not the control server; and those tailscaled works out
# from its prefs and state, which their own messages carry.
UNSTREAMED_FIELDS = ("RxBytes", "TxBytes", "LastHandshake", "LastWrite", "Active", "CurAddr",
                     "PeerRelay", "ExitNode", "TaildropTarget", "InEngine")
# Those it sends as patches, from 1.100, to a watch that asks for them; before, as a whole network
# map, as from 1.98 too, but for its home DERP region, which tailscaled before 1.100 didn't tell of.
PATCHED_FIELDS = ("Online", "LastSeen", "Relay")


class Watcher:
    """A watch of the IPN bus: what's to be sent to it, as tailscaled queues it, till it ends."""

    def __init__(self, mask, release):
        self.mask = mask
        self.release = release
        self.cond = threading.Condition()
        self.queue = []
        # How it ends: "close", as when tailscaled stops, the connection closed without the body's
        # last chunk; "end", as when tailscaled ends a watch, with it.
        self.ending = None

    def push(self, message):
        with self.cond:
            self.queue.append(message)
            self.cond.notify()

    def finish(self, how):
        with self.cond:
            if self.ending is None:
                self.ending = how
            self.cond.notify()

    def next(self, timeout):
        """The next message, else how it ends, else None after timeout seconds."""
        with self.cond:
            if not self.queue and self.ending is None:
                self.cond.wait(timeout)
            if self.queue:
                return self.queue.pop(0)
            return self.ending


def notify(version, **fields):
    """An ipn.Notify as tailscaled's encoder writes it: the pointer fields it never leaves out null
    unless set, the others left out unless set."""
    message = {"Version": version}
    for key in ("ErrMessage", "LoginFinished", "State", "Prefs"):
        message[key] = fields.pop(key, None)
    message.update(fields)
    for key in ("Engine", "BrowseToURL", "DriveShares"):
        message.setdefault(key, None)
    return go_json(message)


class Daemon:
    """What the fake tailscaled knows; guarded by lock."""

    def __init__(self, fixtures):
        self.lock = threading.Lock()
        with open(os.path.join(fixtures, "status.json"), encoding="utf-8") as f:
            self.base_status = json.load(f)
        with open(os.path.join(fixtures, "prefs.json"), encoding="utf-8") as f:
            self.base_prefs = json.load(f)
        # The services this device can reach, as /localapi/v0/services lists them; the status
        # routes some of their addresses to the device that hosts them.
        with open(os.path.join(fixtures, "services.json"), encoding="utf-8") as f:
            self.base_services = json.load(f)
        self.netcheck = Netcheck()
        self.held_pings = 0  # pings waiting for their clients to hang up
        # Set but while a test holds the reads, which wait for it: see /fake/hold-reads.
        self.reads_let_go = threading.Event()
        # The IPN bus's watches, the numeric node IDs it gives devices by their stable IDs, and what
        # it last told them of (see publish).
        self.watchers = []
        self.node_ids = {}
        self.observed = None
        self.reset({})

    def reset(self, options):
        self.reads_let_go.set()  # a scenario's reads aren't held
        state = options.get("state", "running")
        if state not in BACKEND_STATES:
            raise ValueError("unknown state %r" % state)
        self.state = state
        # The client isn't root, nor the operator the current profile's prefs name.
        self.deny_writes = bool(options.get("deny_writes", False))
        # The client is root, which may write whatever the prefs say.
        self.root = bool(options.get("root", False))
        # The second account's settings name the client its operator too.
        self.work_operator = bool(options.get("work_operator", True))
        self.chunked = bool(options.get("chunked", False))
        # The IPN bus: None as tailscaled has it, from 1.34 on; "refuse", answering 403, as
        # tailscaled does a client it won't let read; "refuse-markup", the same with an error that
        # holds markup, which Tailspin must show as text; "garbage", a stream that isn't chunked as
        # it says.
        self.bus = options.get("bus")
        # A login finished since the bus was last told, which it then tells of.
        self.login_finished = False
        # tailscaled's version, as the status gives it, says what it can do: before 1.64 ("old"),
        # it has no set-use-exit-node-enabled; before 1.66, it recommends no exit node; before
        # 1.70, its system policy's "auto:any" is an exit node ID like another; before 1.86, it
        # can't choose one itself, and may recommend one that's offline. The fixture's lists
        # services as if it were 1.98 or newer, unless a scenario says "pre_services" or gives
        # the version.
        self.old = bool(options.get("old", False))
        self.version = options.get("version") or ("1.62.1" if self.old else None)
        release = version_tuple(self.version or self.base_status["Version"])
        self.old = self.old or release < (1, 64)
        self.pre_suggest = release < (1, 66)
        self.pre_auto_policy = release < (1, 70)
        self.pre_auto = release < (1, 86)
        # tailscaled before 1.98, without /localapi/v0/services, as before 1.64.
        self.pre_services = (
            self.old or bool(options.get("pre_services", False)) or (self.version is not None and release < (1, 98))
        )
        # tailscaled's own system policy, as its policy file sets it: {KEY: VALUE}, or {KEY:
        # {"Error": TEXT}} for one it couldn't read. It enforces it as tailscaled does (see
        # enforce), and reports it at /localapi/v0/policy/, which one without that request,
        # as before 1.64, answers with 404.
        self.syspolicy = dict(options.get("syspolicy") or {})
        self.pre_policy = self.old or bool(options.get("pre_policy", False))
        # The exit nodes tailscaled may recommend, which the control server gives the
        # suggest-exit-node capability: the fixture's, unless a scenario lists their IDs.
        self.suggestable = options.get("suggestable")
        # tailscaled can't recommend one, saying this; or its answer is cut short.
        self.suggest_error = options.get("suggest_error", "")
        self.broken_suggest = bool(options.get("broken_suggest", False))
        # The exit node tailscaled recommended last, which it keeps to while it's as good.
        self.last_suggested = ""
        self.broken_services = bool(options.get("broken_services", False))
        self.broken_status = bool(options.get("broken_status", False))
        self.broken_prefs = bool(options.get("broken_prefs", False))
        # The next logout can't reach the control server.
        self.logout_fails = bool(options.get("logout_fails", False))
        # A failed logout left tailscaled's control client without the login.
        self.control_client_keyless = False
        # Taildrop: whether the tailnet lets this device share files; whether the status says
        # which peers can take files, as tailscaled before TaildropTarget didn't; the files
        # received and kept for this device; the files sent to peers; and how long to wait
        # after each 64 KiB of a file sent, to watch one go.
        self.taildrop = bool(options.get("taildrop", True))
        self.report_targets = bool(options.get("report_targets", True))
        self.waiting = {}
        for f in options.get("waiting", []):
            if "data" in f:
                self.waiting[f["name"]] = f["data"].encode("utf-8")
            else:
                self.waiting[f["name"]] = bytes(i % 251 for i in range(int(f["size"])))
        self.sent = []
        self.put_delay = float(options.get("put_delay", 0))
        # How long file-put waits before a refusal: long enough, over TCP, for a
        # body the sockets hold to be all sent first, as one is at once over
        # tailscaled's Unix socket.
        self.refuse_delay = float(options.get("refuse_delay", 0))
        # How long file-put waits to answer once it has the whole body, as a device
        # takes a while to compare a large file with one it has.
        self.answer_delay = float(options.get("answer_delay", 0))
        # A disk that fails tailscaled: fetching a waiting file, or deleting one.
        self.fail_gets = bool(options.get("fail_gets", False))
        self.fail_deletes = bool(options.get("fail_deletes", False))
        # The user's operator rights taken away after the files were listed:
        # fetching a waiting file is refused as tailscaled refuses a user it doesn't allow.
        self.deny_gets = bool(options.get("deny_gets", False))
        # How long deleting a waiting file takes, as on a slow disk.
        self.delete_delay = float(options.get("delete_delay", 0))
        # How long fetching each 64 KiB of a waiting file takes, as on a slow disk.
        self.get_delay = float(options.get("get_delay", 0))
        # How long each read waits for its answer, as a busy tailscaled's does.
        self.read_delay = float(options.get("read_delay", 0))
        # Made-up traffic, for this many reads of the status: see make_up_traffic.
        self.traffic_reads = int(options.get("traffic", 0))
        self.status_reads = 0
        # A login that finishes as an edit sets the control server: see log_in_meanwhile.
        self.login_on_server_change = bool(options.get("login_on_server_change", False))
        self.requests = []
        # An address's scripted answers to pings: see ping_answer.
        self.pings = {ip: [dict(a) for a in answers] for ip, answers in options.get("pings", {}).items()}
        self.netcheck.reset(options.get("netcheck", {}))
        self.status = copy.deepcopy(self.base_status)
        self.prefs = copy.deepcopy(self.base_prefs)
        # From the network map, which tailscaled has once it has logged in: None before, and in
        # NoState, which it leaves once the first one comes.
        self.services = copy.deepcopy(options.get("services", self.base_services))
        if state == "no-state":
            self.services = None
        # What this device shares, as tailscaled keeps its serve configuration for the current
        # profile: None till something sets it, which tailscaled answers as null; else as
        # go_serve_config has it.
        self.serve = None if options.get("serve") is None else go_serve_config(options["serve"])
        # Its answer is cut short, as one that can't be read.
        self.broken_serve = bool(options.get("broken_serve", False))
        # Once each GET's answer is sent, another client changes the configuration to the next of
        # these, as the tailscale command might, before the next request: see serve_config.
        self.serve_meanwhile = list(options.get("serve_meanwhile") or [])
        # Taildrive: the folders this device shares, which tailscaled keeps in the current
        # account's prefs, as DriveShares, sorted by name, each {"name", "path", "who"}, "who" the
        # user tailscaled shares it as, the client's unless a scenario's share names another; and
        # whether the tailnet's policy lets this device share folders, or open other devices'
        # shares, as the fixture's does unless a scenario says false. tailscaled before 1.64 has
        # no Taildrive.
        self.drive_user = options.get("drive_user") or client_user()
        drive = [{"name": share["name"], "path": share["path"], "who": share.get("who") or self.drive_user}
                 for share in options.get("drive") or []]
        self.prefs["DriveShares"] = sorted(drive, key=lambda share: share["name"]) or None
        self.pre_drive = release < (1, 64)
        # The list's answer is cut short, as one that can't be read.
        self.broken_drive = bool(options.get("broken_drive", False))
        # tailscaled holds no network map, as one disconnected may after a restart: it can't tell
        # whether the tailnet's policy lets this device share folders, and its status lists none of
        # this device's capabilities (see below).
        self.no_netmap = bool(options.get("no_netmap", False))
        # tailscaled before 1.34 has no serve configuration; before 1.36, it shows it to root and
        # its operator alone; before 1.50, it sends no ETag, and doesn't check If-Match.
        self.pre_serve = release < (1, 34)
        self.pre_serve_read = release < (1, 36)
        self.pre_etag = release < (1, 50)
        peers = self.status["Peer"]
        for i in range(int(options.get("extra_peers", 0))):
            peers["nodekey:synthetic%d" % i] = synthetic_peer(i)
        # Several people's devices and more tagged ones (see PEOPLE), with the people in the
        # status's User map.
        if options.get("people", False):
            for i, device in enumerate(PEOPLE_DEVICES):
                peer = person_peer(i, device)
                peers[peer["PublicKey"]] = peer
            for user_id, (login, name) in PEOPLE.items():
                self.status["User"][str(user_id)] = {
                    "ID": user_id, "LoginName": login, "DisplayName": name, "ProfilePicURL": "", "Roles": [],
                }
        if self.suggestable is not None:
            for peer in peers.values():
                if peer["ID"] in self.suggestable:
                    peer["CapMap"] = {"suggest-exit-node": None}
                else:
                    peer.pop("CapMap", None)
        # The capabilities the control server gives this device, which the fixture has as a
        # tailnet with HTTPS certificates and Funnel on: a scenario takes away "https" or "funnel",
        # with false, or gives the ports Funnel can take, "443" or the like, or none, with null.
        cap_map = self.status["Self"].setdefault("CapMap", {})
        for cap in ("https", "funnel"):
            if options.get(cap, True) is False:
                cap_map.pop(cap, None)
        for cap, option in ((DRIVE_SHARE_ATTR, "drive_share"), (DRIVE_ACCESS_ATTR, "drive_access")):
            if options.get(option, True) is not False:
                cap_map[cap] = None
        if self.no_netmap:
            del self.status["Self"]["CapMap"]
        if "funnel_ports" in options:
            for cap in [c for c in cap_map if c.startswith(FUNNEL_PORTS_CAP)]:
                del cap_map[cap]
            if options["funnel_ports"] is not None:
                cap_map[FUNNEL_PORTS_CAP + "?ports=" + options["funnel_ports"]] = None
        # The tailnet has MagicDNS on, as the fixture's does, unless a scenario turns it off, with
        # false: tailscaled then answers no device's MagicDNS name.
        if options.get("magic_dns", True) is False:
            self.status["CurrentTailnet"]["MagicDNSEnabled"] = False
        # Host names for peers, by stable ID: two devices may go by the same one.
        host_names = options.get("host_names", {})
        for peer in peers.values():
            peer["HostName"] = host_names.get(peer["ID"], peer["HostName"])
        # A second device listed with a peer's stable ID, by that ID, going by the name given, as a
        # control server may list one: Tailspin shows and acts on the first alone.
        for stable_id, name in options.get("twin_peers", {}).items():
            first = next(p for p in peers.values() if p["ID"] == stable_id)
            twin = copy.deepcopy(first)
            twin["PublicKey"] = "nodekey:twin-" + stable_id
            twin["HostName"] = name
            twin["DNSName"] = name + "." + first["DNSName"].split(".", 1)[1]
            peers[twin["PublicKey"]] = twin
        # The status's times as if it were now as_of, such as "2026-11-21T12:00:00Z": each
        # device's last handshake and last time seen come as long before now as before then, so
        # that "6 days ago" reads the same whenever it's read, should one of the README's
        # pictures show it, as none does yet.
        as_of = options.get("as_of")
        if as_of is not None:
            shift = time.time() - go_time(as_of).timestamp()
            for peer in peers.values():
                for key in ("LastSeen", "LastHandshake"):
                    if key in peer:
                        peer[key] = shifted_time(peer[key], shift)
        if state == "stopped":
            self.prefs["WantRunning"] = False
        # A node key that expired: tailscaled waits for a login, but keeps the one it had, its
        # account and prefs, which a login renews.
        key_expired = bool(options.get("key_expired", False))
        if state == "needs-login" and not key_expired:  # never logged in: no login kept
            self.prefs["LoggedOut"] = True
            self.prefs["Config"] = None
            self.status["Self"]["TailscaleIPs"] = None
            self.status["Peer"] = None
            self.status["User"] = None
            self.services = None
            self.profiles = []
            self.profile = copy.deepcopy(NEW_PROFILE)
        else:
            self.profiles = [copy.deepcopy(MAIN_PROFILE), copy.deepcopy(WORK_PROFILE)]
            self.profile = self.profiles[0]
        # What tailscaled keeps for each saved profile but the current one.
        self.saved = {WORK_PROFILE["ID"]: self.saved_work_profile()} if self.profiles else {}
        # More accounts saved, each {"id", "name", "tailnet"}: kept as the second one is.
        for i, extra in enumerate(options.get("extra_profiles", []) if self.profiles else []):
            profile = login_profile(
                extra["id"], extra["name"], 3001 + i, extra["name"], "", "", extra["tailnet"],
                "nExtra%dCNTRL" % i, "2025-09-01T00:00:00Z",
            )
            self.profiles.append(profile)
            self.saved[profile["ID"]] = self.saved_work_profile()
        self.status["BackendState"] = BACKEND_STATES[state]
        self.prefs = self.enforce(self.prefs)
        # The control server tailscaled's control client was started with, which a login goes
        # to: the one the prefs name then, "" for tailscaled's default (see start).
        self.login_server = self.prefs.get("ControlURL", "")
        self.sync()

    def drive_sharing(self):
        """Whether tailscaled lets this device share folders through Taildrive: while its network
        map gives it the drive:share attribute."""
        has_map = self.state in ("running", "stopped", "starting") and not self.no_netmap
        return has_map and DRIVE_SHARE_ATTR in ((self.status.get("Self") or {}).get("CapMap") or {})

    def drive_shares(self):
        """The folders this device shares through Taildrive, as tailscaled lists them."""
        return self.prefs.get("DriveShares") or []

    def policy(self, key):
        """A setting of tailscaled's policy that it could read, or None."""
        value = self.syspolicy.get(key)
        return None if isinstance(value, dict) else value

    def exit_node_managed(self):
        """Whether tailscaled's policy keeps the exit node from being changed, as it does while
        either of its settings is there, read or not, unless the user may override it."""
        return ("ExitNodeID" in self.syspolicy or "ExitNodeIP" in self.syspolicy) and (
            self.policy("ExitNode.AllowOverride") is not True
        )

    def enforce(self, prefs):
        """prefs as tailscaled's policy has them, as tailscaled applies it to every edit: what it
        sets "always" or "never", the exit node it picks, and running while it keeps the device
        connected."""
        for key, field in (
            ("ExitNodeAllowLANAccess", "ExitNodeAllowLANAccess"),
            ("UseTailscaleSubnets", "RouteAll"),
            ("UseTailscaleDNSSettings", "CorpDNS"),
        ):
            if self.policy(key) in ("always", "never"):
                prefs[field] = self.policy(key) == "always"
        if self.policy("AdvertiseExitNode") in ("always", "never"):
            routes = [r for r in prefs.get("AdvertiseRoutes") or [] if r not in ("0.0.0.0/0", "::/0")]
            if self.policy("AdvertiseExitNode") == "always":
                routes += ["0.0.0.0/0", "::/0"]
            prefs["AdvertiseRoutes"] = routes
        node = self.policy("ExitNodeID")
        if node and self.exit_node_managed():
            if isinstance(node, str) and node.startswith("auto:") and node != "auto:" and not self.pre_auto:
                # From 1.86, "auto:" and how has tailscaled choose the exit node itself, as
                # AutoExitNode does: it keeps the one it has, else blocks traffic with "auto:any"
                # till it chooses one (see resolve_auto_exit_node).
                prefs["AutoExitNode"] = node[len("auto:") :]
                prefs["ExitNodeID"] = prefs.get("ExitNodeID") or "auto:any"
            else:
                # Before then, the ID as written, which from 1.70, if it's "auto:any", stands for
                # the node tailscaled recommended last (see resolve_auto_exit_node).
                prefs.pop("AutoExitNode", None)
                prefs["ExitNodeID"] = node
        if self.policy("AlwaysOn.Enabled") is True and prefs.get("Config"):
            prefs["WantRunning"] = True
        if isinstance(self.policy("LoginURL"), str):
            prefs["ControlURL"] = self.policy("LoginURL")
        return prefs

    def start(self):
        """Starts tailscaled's login again, as its LocalAPI's start does with no options: a new
        control client, for the control server the prefs name, or its policy's in its place, and
        no login link from the one before."""
        self.prefs = self.enforce(self.prefs)
        self.login_server = self.prefs.get("ControlURL", "")
        if self.state == "needs-login":
            self.status["AuthURL"] = ""
        self.sync()

    def auth_url(self):
        """The login link the control server the login was started with sends: the fake's for
        Tailscale's, at either address it has had, or tailscaled's default; else one on that
        server."""
        server = self.login_server.rstrip("/")
        if server in ("", "https://controlplane.tailscale.com", "https://login.tailscale.com"):
            return AUTH_URL
        return server + "/a/0123456789abcdef"

    def refuse_disconnect(self):
        """Refuses to disconnect, or log out, while tailscaled's policy keeps this device
        connected, as tailscaled does."""
        if self.policy("AlwaysOn.Enabled") is True and self.prefs.get("WantRunning"):
            raise Refused("disconnect not allowed: always-on mode is enabled")

    def lasting(self, options):
        """options, and what a login or logout doesn't change, for a reset: whether the client is
        root, how answers are sent, and tailscaled's version. Failures a scenario sets up don't
        last."""
        return dict(options, root=self.root, chunked=self.chunked, old=self.old,
                    pre_services=self.pre_services, syspolicy=self.syspolicy,
                    pre_policy=self.pre_policy, version=self.version, bus=self.bus)

    def denied(self):
        """Whether tailscaled refuses the client a write."""
        return self.deny_writes and not self.root

    def saved_work_profile(self):
        """The second account as tailscaled saved it: logged in, not wanting to run."""
        status = copy.deepcopy(self.base_status)
        prefs = copy.deepcopy(self.base_prefs)
        prefs["WantRunning"] = False
        prefs["ExitNodeID"] = ""
        prefs["AdvertiseRoutes"] = []
        prefs["Config"]["NodeID"] = WORK_PROFILE["NodeID"]
        prefs["Config"]["UserProfile"] = dict(WORK_PROFILE["UserProfile"])
        status["BackendState"] = BACKEND_STATES["stopped"]
        status["CurrentTailnet"] = {"Name": "work.example", "MagicDNSSuffix": "work-tailnet.ts.net", "MagicDNSEnabled": True}
        status["MagicDNSSuffix"] = "work-tailnet.ts.net"
        status["Self"]["ID"] = WORK_PROFILE["NodeID"]
        status["Self"]["DNSName"] = "workstation.work-tailnet.ts.net."
        status["Self"]["UserID"] = WORK_PROFILE["UserProfile"]["ID"]
        status["Self"]["TailscaleIPs"] = ["100.70.1.2", "fd7a:115c:a1e0::7001:102"]
        status["Peer"] = {}
        status["User"] = {str(WORK_PROFILE["UserProfile"]["ID"]): dict(WORK_PROFILE["UserProfile"])}
        if not self.work_operator:  # as after a plain `sudo tailscale login`
            prefs["OperatorUser"] = ""
        # tailscaled drops the network map as it switches, then fetches this account's, though it
        # doesn't want to run, before it pauses, as the status shows: its tailnet has no services.
        return {
            "state": "stopped",
            "status": status,
            "prefs": prefs,
            "deny_writes": not self.work_operator,
            "services": {},
            "serve": None,
        }

    def capture(self):
        """The current profile's state, to save as tailscaled switches away from it."""
        return {
            "state": self.state,
            "status": self.status,
            "prefs": self.prefs,
            "deny_writes": self.deny_writes,
            "services": self.services,
            "serve": self.serve,
        }

    def switch_profile(self, pid):
        """Switches to a saved profile, as tailscaled does: with its own prefs, the
        operator among them, and a new control client, which holds its login."""
        if pid == self.profile["ID"]:
            return
        target = next((p for p in self.profiles if p["ID"] == pid), None)
        if target is None:
            raise ProfileNotFound(pid)
        if self.profile["ID"]:
            self.saved[self.profile["ID"]] = self.capture()
        loaded = self.saved.pop(pid)
        self.state = loaded["state"]
        self.status = loaded["status"]
        self.prefs = loaded["prefs"]
        self.login_server = self.prefs.get("ControlURL", "")
        self.deny_writes = loaded["deny_writes"]
        self.services = loaded["services"]
        self.serve = loaded["serve"]
        self.profile = target
        self.control_client_keyless = False
        self.sync()

    def new_profile(self):
        """Switches to a new profile, as tailscaled does for a login to another
        account: unsaved, with the default prefs, without an operator."""
        if self.profile["ID"]:
            self.saved[self.profile["ID"]] = self.capture()
        profiles, saved, requests = self.profiles, self.saved, self.requests
        self.reset(self.lasting({"state": "needs-login", "deny_writes": True}))
        self.prefs = new_profile_prefs(self.base_prefs)
        self.login_server = self.prefs["ControlURL"]
        self.profiles, self.saved, self.requests = profiles, saved, requests

    def sync(self):
        """Makes the status follow the prefs, as tailscaled does."""
        if self.state in ("running", "stopped"):
            self.state = "running" if self.prefs["WantRunning"] else "stopped"
            self.status["BackendState"] = BACKEND_STATES[self.state]
        if self.version is not None:
            self.status["Version"] = self.version
        self.resolve_auto_exit_node(self.prefs)
        chosen = self.prefs.get("ExitNodeID", "")
        for peer in (self.status.get("Peer") or {}).values():
            peer["ExitNode"] = bool(chosen) and peer["ID"] == chosen
            if self.report_targets:
                peer["TaildropTarget"] = self.taildrop_target(peer)
            else:
                peer.pop("TaildropTarget", None)

    def suggest(self):
        """The exit node tailscaled recommends, as its suggestExitNode picks one, which
        /localapi/v0/suggest-exit-node answers with; NoSuggestion while it can't, as without a
        network map. Disconnected, or connecting again, it still can, as tailscaled keeps its
        network map and its last netcheck then. Called with the lock held."""
        if self.suggest_error:
            raise NoSuggestion(self.suggest_error)
        peers = self.status.get("Peer")
        if self.state not in ("running", "stopped", "starting") or peers is None:
            raise NoSuggestion("no preferred DERP, try again later")
        candidates = sorted(
            (
                p
                for p in peers.values()
                # Online ones alone from 1.86 on; before, offline ones too.
                if (p.get("Online") or self.pre_auto)
                and p.get("ExitNodeOption")
                and "suggest-exit-node" in (p.get("CapMap") or {})
            ),
            key=lambda p: p["ID"],
        )
        latencies = self.netcheck.latencies()
        homed = [p for p in candidates if p.get("Relay")]
        if len(candidates) <= 1:
            pick = candidates
        elif homed:
            # Those whose home region is nearest by latency, before any without a home region, as
            # Mullvad's are.
            best = min(latencies.get(p["Relay"], math.inf) for p in homed)
            pick = [p for p in homed if latencies.get(p["Relay"], math.inf) == best]
        else:
            # Those that say where they are and are nearest this device's home region, give or
            # take 100 km, and of those, the ones with the highest priority; else any.
            home = self.netcheck.home()
            located = []
            if home is not None:
                located = [
                    (distance(home, (p["Location"].get("Latitude", 0), p["Location"].get("Longitude", 0))), p)
                    for p in candidates
                    if p.get("Location")
                ]
            near = [p for d, p in located if d <= min(d for d, _ in located) + 100000] if located else []
            top = max((p["Location"].get("Priority", 0) for p in near), default=0)
            pick = [p for p in near if p["Location"].get("Priority", 0) == top] or candidates
        chosen = next((p for p in pick if p["ID"] == self.last_suggested), pick[0] if pick else None)
        self.last_suggested = chosen["ID"] if chosen is not None else ""
        if chosen is None:
            return {"ID": "", "Name": ""}
        answer = {"ID": chosen["ID"], "Name": chosen.get("DNSName", "")}
        if chosen.get("Location"):
            answer["Location"] = chosen["Location"]
        return answer

    def resolve_auto_exit_node(self, prefs):
        """While tailscaled chooses the exit node itself, points it at the one it recommends, as
        its resolveAutoExitNodeLocked does as conditions change: else at the one it had, or at
        "auto:any" before it had one, which keeps traffic from leaving without an exit node.
        From 1.70 to 1.85, its system policy's "auto:any" has it choose much as AutoExitNode
        does, as shouldAutoExitNode says: the node it recommended last, else "auto:any"."""
        by_policy = (self.pre_auto and not self.pre_auto_policy and self.exit_node_managed() and
                     self.policy("ExitNodeID") == "auto:any")
        if not prefs.get("AutoExitNode") and not by_policy:
            return
        try:
            self.suggest()
        except NoSuggestion:
            pass
        if by_policy:
            prefs["ExitNodeID"] = self.last_suggested or "auto:any"
        else:
            prefs["ExitNodeID"] = self.last_suggested or prefs.get("ExitNodeID") or "auto:any"
        prefs["ExitNodeIP"] = ""

    def change_peer(self, stable_id, change):
        """A peer comes online or goes offline, as the control server tells tailscaled, or traffic to
        it goes another way, as tailscaled finds it: change sets its Online, Active, CurAddr and
        PeerRelay, from "online", "active", "cur_addr" and "peer_relay", each if given. This device's
        own Online says whether tailscaled is in touch with the control server. With "ssh", the peer
        starts running Tailscale SSH, or stops, as `tailscale set --ssh` there makes it: tailscaled
        then lists its SSH host keys, or none."""
        nodes = [self.status["Self"]] if self.status.get("Self") else []
        nodes += list((self.status.get("Peer") or {}).values())
        peer = next((p for p in nodes if p["ID"] == stable_id), None)
        if peer is None:
            raise KeyError("no peer %s" % stable_id)
        for key, field, kind in (("online", "Online", bool), ("active", "Active", bool),
                                 ("cur_addr", "CurAddr", str), ("peer_relay", "PeerRelay", str)):
            if key in change:
                peer[field] = kind(change[key])
        if change.get("ssh") is True:
            peer["sshHostKeys"] = peer.get("sshHostKeys") or [SSH_HOST_KEY]
        elif "ssh" in change:
            peer.pop("sshHostKeys", None)
        self.sync()

    def taildrop_target(self, peer):
        """Whether files can be sent to peer, as tailscaled's taildropTargetStatus says."""
        if self.state != "running":
            return 3  # IpnStateNotRunning
        if not self.taildrop:
            return 4  # MissingCap
        if not peer.get("Online"):
            return 5  # Offline
        if peer.get("UserID") != (self.status.get("Self") or {}).get("UserID"):
            return 9  # OwnedByOtherUser
        return 1  # Available

    def file_target(self, stable_id):
        """The peer files can be sent to, or None, as tailscaled's FileTargets has
        it once it's running with file sharing: this user's, online or not."""
        self_user = (self.status.get("Self") or {}).get("UserID")
        for peer in (self.status.get("Peer") or {}).values():
            if peer["ID"] == stable_id and peer.get("UserID") == self_user:
                return peer
        return None

    def peer_with_ip(self, ip):
        """The peer with this Tailscale address, or None."""
        for peer in (self.status.get("Peer") or {}).values():
            if any(same_ip(ip, a) for a in peer.get("TailscaleIPs") or []):
                return peer
        return None

    def ping_answer(self, ip, kind):
        """How tailscaled answers a ping of this type to ip: {"status", "body"},
        {"status", "text"}, {"raw"} or {"silent"}, with a "delay"; called with the
        lock held."""
        script = self.pings.get(ip)
        if script:
            return self.scripted_ping(ip, script.pop(0) if len(script) > 1 else script[0])
        if self.state != "running":
            return {"status": 200, "body": ping_result(ip, err="no matching peer")}
        if any(same_ip(ip, a) for a in (self.status.get("Self") or {}).get("TailscaleIPs") or []):
            return {"status": 200, "body": ping_result(ip, err="%s is local Tailscale IP" % ip, local=True)}
        peer = self.peer_with_ip(ip)
        if peer is None:
            return {"status": 200, "body": ping_result(ip, err="no matching peer")}
        if not peer.get("Online"):
            return {"silent": True}
        if kind != "disco":
            return {"status": 200, "body": ping_result(ip, peer, latency=DEFAULT_LATENCY["direct"])}
        if peer.get("CurAddr"):
            return self.scripted_ping(ip, {"endpoint": peer["CurAddr"]})
        if peer.get("PeerRelay"):
            return self.scripted_ping(ip, {"peer_relay": peer["PeerRelay"]})
        region = self.netcheck.region_id(peer.get("Relay"))
        if region is not None:
            return self.scripted_ping(ip, {"derp": region})
        return {"silent": True}

    def scripted_ping(self, ip, answer):
        """A scripted answer to a ping, as ping_answer gives one."""
        delay = float(answer.get("delay", 0))
        if answer.get("silent"):
            return {"silent": True}
        if "status" in answer:
            return {"status": int(answer["status"]), "text": answer.get("text", ""), "delay": delay}
        if "raw" in answer:
            return {"raw": answer["raw"], "delay": delay}
        if "err" in answer:
            return {"status": 200, "body": ping_result(ip, err=answer["err"]), "delay": delay}
        peer = self.peer_with_ip(ip)
        if "derp" in answer:
            region = int(answer["derp"])
            latency = answer.get("latency", DEFAULT_LATENCY["derp"])
            body = ping_result(ip, peer, latency=latency, derp_id=region, derp_code=self.netcheck.region_code(region))
        elif "peer_relay" in answer:
            latency = answer.get("latency", DEFAULT_LATENCY["peer_relay"])
            body = ping_result(ip, peer, latency=latency, peer_relay=answer["peer_relay"])
        else:
            latency = answer.get("latency", DEFAULT_LATENCY["direct"])
            body = ping_result(ip, peer, latency=latency, endpoint=answer.get("endpoint", ""))
        return {"status": 200, "body": body, "delay": delay}

    def edit_prefs(self, masked):
        # From 1.86, tailscaled refuses Automatic too, as it refuses choosing the exit node; before
        # then, it doesn't know the field, which its JSON decoder skips (see below).
        if (masked.get("ExitNodeIDSet") is True or masked.get("ExitNodeIPSet") is True or
                (masked.get("AutoExitNodeSet") is True and not self.pre_auto)) and \
                self.exit_node_managed():
            raise Refused("exit node cannot be changed: managed by policy")
        if masked.get("WantRunningSet") is True and not masked.get("WantRunning"):
            self.refuse_disconnect()
        prefs = copy.deepcopy(self.prefs)
        if self.pre_auto:  # a field it doesn't know, which tailscaled's JSON decoder skips
            masked = {k: v for k, v in masked.items() if k not in ("AutoExitNode", "AutoExitNodeSet")}
        # AutoExitNode, from 1.86 on, is left out of the prefs while it's empty.
        known = set(prefs) | (set() if self.pre_auto else {"AutoExitNode"})
        for key, value in masked.items():
            if not key.endswith("Set"):
                if key + "Set" not in masked:
                    raise Refused("%s sent without %sSet" % (key, key))
                continue
            field = key[: -len("Set")]
            if field not in known:
                raise Refused("unknown field %s" % field)
            if value is True and field.startswith("Internal"):
                raise Refused("can't set Internal fields")
            if value is True:
                prefs[field] = masked.get(field, zero_like(prefs.get(field, "")))
        # As tailscaled's adjustEditPrefsLocked: an edit that clears the exit node also forgets the
        # one remembered; one that stops choosing it automatically clears the "auto:any" it had
        # before it chose one; and one that chooses an exit node, or none, stops choosing it so.
        if masked.get("ExitNodeIDSet") is True and not masked.get("ExitNodeID"):
            prefs["InternalExitNodePrior"] = ""
        if (
            masked.get("AutoExitNodeSet") is True
            and not masked.get("AutoExitNode")
            and self.prefs.get("ExitNodeID") == "auto:any"
        ):
            prefs["ExitNodeID"] = ""
        if (masked.get("ExitNodeIDSet") is True or masked.get("ExitNodeIPSet") is True) and masked.get(
            "AutoExitNodeSet"
        ) is not True:
            prefs.pop("AutoExitNode", None)
        if not prefs.get("AutoExitNode"):
            prefs.pop("AutoExitNode", None)
        self.apply_prefs(self.enforce(prefs))

    def log_in_meanwhile(self):
        """A login finishing as the prefs are edited, as one begun before, by another client,
        may: the profile holds it ("Config"), tailscaled still waiting for the control server's
        network map."""
        self.prefs["Config"] = copy.deepcopy(self.base_prefs["Config"])
        self.prefs["LoggedOut"] = False
        self.sync()

    def apply_prefs(self, prefs):
        """Takes edited prefs, as tailscaled does once it allows the edit. Like tailscaled, it
        checks the exit node the prefs name before choosing one for AutoExitNode."""
        routes = prefs.get("AdvertiseRoutes") or []
        if (prefs.get("ExitNodeID") or prefs.get("ExitNodeIP")) and "0.0.0.0/0" in routes and "::/0" in routes:
            raise Refused("Cannot advertise an exit node and use an exit node at the same time.")
        self.prefs = prefs
        self.sync()

    def use_exit_node(self, enabled):
        """Turns using an exit node on or off, as tailscaled's set-use-exit-node-enabled
        does: off, it remembers the exit node, or "auto:any" while it chose it itself, which
        on then uses again."""
        chosen = self.prefs.get("ExitNodeID", "")
        if enabled == bool(chosen):
            return
        if self.exit_node_managed():
            raise Refused("exit node cannot be changed: managed by policy")
        prefs = copy.deepcopy(self.prefs)
        if enabled:
            prior = prefs.get("InternalExitNodePrior", "")
            if not prior:
                if not prefs.get("ExitNodeIP"):
                    raise Refused("no exit node IP to enable & prior exit node IP was never resolved an a node")
                raise Refused("no prior exit node to enable")
            if prior.startswith("auto:") and len(prior) > len("auto:") and not self.pre_auto:
                prefs["AutoExitNode"] = prior[len("auto:") :]
                prefs["ExitNodeID"] = "auto:any"
            else:
                prefs["ExitNodeID"] = prior
        else:
            auto = prefs.pop("AutoExitNode", "")
            prefs["ExitNodeID"] = ""
            prefs["InternalExitNodePrior"] = "auto:" + auto if auto else chosen
        self.apply_prefs(prefs)

    def complete_login(self):
        self.reset(self.lasting({"state": "running", "deny_writes": self.deny_writes}))
        self.login_finished = True

    def expire_key(self):
        """What tailscaled shows when the node's key expires: waiting for a login again, the
        account, its profile and its login ("Config") kept."""
        self.state = "needs-login"
        self.status["BackendState"] = BACKEND_STATES[self.state]

    def log_out(self):
        """Logs out as tailscaled does: it deletes the profile and switches to a
        new one, not to another account, so every pref, the operator too, goes
        back to its default. The client, as the operator, then may no longer
        write. The other profiles and the request log stay."""
        gone = self.profile["ID"]
        profiles = [p for p in self.profiles if p["ID"] != gone]
        saved, requests = self.saved, self.requests
        self.reset(self.lasting({"state": "needs-login", "deny_writes": True}))
        self.prefs = new_profile_prefs(self.base_prefs)
        self.login_server = self.prefs["ControlURL"]
        self.profiles, self.saved, self.requests = profiles, saved, requests

    def log_out_halfway(self):
        """What tailscaled is left with when a logout fails after it began:
        logged out in its prefs, so stopped, or waiting for a login without a
        network map; its prefs still holding the login ("Config"), but its
        control client without it, so that logging out again fails until
        tailscaled restarts."""
        self.prefs["LoggedOut"] = True
        self.prefs["WantRunning"] = False
        self.control_client_keyless = True
        # With LoggedOut set, tailscaled shows NeedsLogin without a network map,
        # as before it first reaches the control server or after a restart, and
        # Stopped with one, which the fake's other states stand for.
        self.state = "needs-login" if self.state in ("no-state", "needs-login") else "stopped"
        self.status["BackendState"] = BACKEND_STATES[self.state]
        if self.state == "needs-login":
            self.services = None
        self.sync()

    def make_up_traffic(self):
        """Grows the counters of each device online with a connection by a minute of made-up
        traffic, at each of the first reads of the status the scenario's "traffic" says, as the
        screenshots read it a minute apart: the first device's from the hour's start on, the
        next's from 17 minutes on, at half as much, and so on; later reads find the counters as
        the last left them."""
        if self.status_reads >= self.traffic_reads or not self.status.get("Peer"):
            return
        self.status_reads += 1
        active = [p for p in self.status["Peer"].values() if p.get("Online") and p.get("Active")]
        for i, peer in enumerate(active):
            rx, tx = made_up_minute((self.status_reads - 2 + 17 * i) % 60)
            peer["RxBytes"] = peer.get("RxBytes", 0) + (rx >> i)
            peer["TxBytes"] = peer.get("TxBytes", 0) + (tx >> i)

    def restart(self):
        """Restarts as tailscaled does when it kept no network map on disk:
        without one until the control server sends one, so when its prefs say
        it logged out, it waits for a login instead, even if it still holds
        one. Its new control client has the login its prefs hold, and their control server."""
        self.control_client_keyless = False
        self.login_server = self.prefs.get("ControlURL", "")
        if self.prefs.get("LoggedOut"):
            self.state = "needs-login"
            self.status["BackendState"] = BACKEND_STATES[self.state]
            self.status["Self"]["TailscaleIPs"] = None
            self.status["Peer"] = None
            self.services = None


    def release(self):
        """tailscaled's version, as (major, minor)."""
        return version_tuple(self.status.get("Version") or self.base_status["Version"])

    def node_id(self, stable_id):
        """A device's numeric node ID, as tailscaled's bus names devices removed."""
        return self.node_ids.setdefault(stable_id, len(self.node_ids) + 1)

    def node(self, entry):
        """A device's tailcfg.Node, as the bus carries one: what the control server says of it."""
        return {"ID": self.node_id(entry.get("ID", "")), "StableID": entry.get("ID", ""),
                "Name": entry.get("DNSName", ""), "Online": entry.get("Online", False),
                "LastSeen": entry.get("LastSeen"), "HomeDERP": entry.get("Relay", "")}

    def observe(self):
        """What the bus tells of: tailscaled's state, its prefs, Taildrive's shares, a login link,
        this device and the others as the control server says them, the files received, and its
        system policy."""
        def told(entry):
            return {k: v for k, v in (entry or {}).items() if k not in UNSTREAMED_FIELDS}

        prefs = {k: v for k, v in self.prefs.items() if k != "DriveShares"}
        return {
            "state": self.status["BackendState"],
            # Taildrive's shares change apart from the prefs, as tailscaled tells of them apart.
            "prefs": json.dumps(prefs, sort_keys=True),
            # The shares, as tailscaled tells of them: none while it doesn't let this device share.
            "drive": json.dumps(self.drive_shares() if self.drive_sharing() else []),
            "auth_url": self.status.get("AuthURL", ""),
            "self": told(self.status.get("Self")),
            "peers": {p["ID"]: told(p) for p in (self.status.get("Peer") or {}).values()},
            "files": sorted(self.waiting),
            "policy": json.dumps(self.syspolicy, sort_keys=True),
        }

    def policy_snapshot(self):
        """tailscaled's system policy, as /localapi/v0/policy/ gives it (see localapi)."""
        origin = {"Name": "JSONFile", "Scope": "Device"}
        settings = {
            key: dict(value, Origin=origin) if isinstance(value, dict) else {"Value": value, "Origin": origin}
            for key, value in sorted(self.syspolicy.items())
        }
        snapshot = {"Summary": {"Scope": "Device"}}
        if settings:
            snapshot["Settings"] = settings
        return snapshot

    def network_map(self):
        """The network map tailscaled before 1.100 sends on the bus: this device and the others."""
        peers = [self.node(p) for p in (self.status.get("Peer") or {}).values()]
        return {"SelfNode": self.node(self.status.get("Self")), "Peers": peers,
                "Domain": (self.status.get("CurrentTailnet") or {}).get("Name", "")}

    def publish(self):
        """Tells each watch what changed since the last call, as tailscaled's bus does, for its
        version and what the watch asked for; called with the lock held after each request. It
        tells of a file that comes, but not of one deleted, as tailscaled doesn't. Without a watch,
        it keeps nothing: the next watch starts from the state as it is then."""
        finished, self.login_finished = self.login_finished, False
        if not self.watchers:
            self.observed = None
            return
        seen = self.observe()
        before, self.observed = self.observed, seen
        if before is None:
            return
        release = self.release()
        version = self.status.get("Version", "")
        fields = {}
        if seen["state"] != before["state"]:
            fields["State"] = IPN_STATES.get(seen["state"], 0)
        if seen["prefs"] != before["prefs"]:
            fields["Prefs"] = self.prefs
        if finished:
            fields["LoginFinished"] = {}
        if seen["auth_url"] and seen["auth_url"] != before["auth_url"]:
            fields["BrowseToURL"] = seen["auth_url"]
        if [f for f in seen["files"] if f not in before["files"]]:
            fields["IncomingFiles"] = []
        # From 1.64, the shares whenever they change, [] for none, as tailscaled's
        # driveNotifyShares sends them to every watch.
        if seen["drive"] != before["drive"] and release >= (1, 64):
            fields["DriveShares"] = json.loads(seen["drive"])
        self_changed = seen["self"] != before["self"]
        changed_ids = [i for i in seen["peers"] if seen["peers"][i] != before["peers"].get(i)]
        removed = [i for i in before["peers"] if i not in seen["peers"]]
        peers = {p["ID"]: p for p in (self.status.get("Peer") or {}).values()}
        policy_changed = seen["policy"] != before["policy"]
        def patch_of(i):
            """A device's change as a patch, as tailscaled's deltas carry one, or None for one that
            isn't: a device that's new, or a change of another field."""
            old, new = before["peers"].get(i), seen["peers"][i]
            if old is None or any(old.get(k) != new.get(k) for k in set(old) | set(new)
                                  if k not in PATCHED_FIELDS):
                return None
            patch = {"NodeID": self.node_id(i)}
            for key, field in (("Online", "Online"), ("LastSeen", "LastSeen"), ("Relay", "DERPRegion")):
                if old.get(key) != new.get(key):
                    patch[field] = new.get(key)
            return patch

        patches = {i: patch_of(i) for i in changed_ids}
        # What isn't a delta comes as a whole network map: this device's change, a device removed,
        # or one that's new or whose other fields changed.
        whole = self_changed or bool(removed) or None in patches.values()
        for w in list(self.watchers):
            mine = dict(fields)
            wants_peers = w.mask & (NOTIFY_PEER_CHANGES | NOTIFY_PEER_PATCHES)
            if release < (1, 98) or (release < (1, 100) and not wants_peers):
                # Before 1.98, and for a 1.98 watch that didn't ask for devices' changes, every
                # change as a whole network map, as 1.98's own with this device's node.
                if self_changed or changed_ids or removed:
                    mine["NetMap"] = self.network_map()
                if release >= (1, 98) and whole:
                    mine["SelfChange"] = self.node(self.status.get("Self"))
            elif release < (1, 100):
                # 1.98, to a watch that asked for them: deltas as PeerChanges, the rest whole.
                if whole:
                    mine["NetMap"] = self.network_map()
                    mine["SelfChange"] = self.node(self.status.get("Self"))
                elif changed_ids:
                    mine["PeerChanges"] = list(patches.values())
            else:
                if self_changed:
                    mine["SelfChange"] = self.node(self.status.get("Self"))
                if wants_peers:
                    narrow = [p for p in patches.values() if p is not None] if w.mask & NOTIFY_PEER_PATCHES else []
                    full = [self.node(peers[i]) for i in changed_ids
                            if patches[i] is None or not w.mask & NOTIFY_PEER_PATCHES]
                    if narrow:
                        mine["PeerChangedPatch"] = narrow
                    if full:
                        mine["PeersChanged"] = full
                    if removed:
                        mine["PeersRemoved"] = [self.node_id(i) for i in removed]
            if policy_changed and release >= (1, 102) and w.mask & NOTIFY_POLICY:
                mine["Policy"] = self.policy_snapshot()
            # While files wait, every message says so, as tailscaled's Taildrop adds it to each.
            if mine and seen["files"]:
                mine["FilesWaiting"] = {}
            if mine:
                w.push(notify(version, **mine))
            # 1.64 to 1.72 send the shares after each network map, changed or not, as they never
            # keep which they sent last.
            if "NetMap" in mine and "DriveShares" not in mine and (1, 64) <= release < (1, 74):
                extra = {"DriveShares": json.loads(seen["drive"])}
                if seen["files"]:
                    extra["FilesWaiting"] = {}
                w.push(notify(version, **extra))

    def watch(self, query):
        """Answers a watch of the IPN bus as tailscaled's serveWatchIPNBus does: (status, text) for
        a refusal, else the new watch and its first message, or None for none; called with the lock
        held."""
        release = self.release()
        if release < (1, 34):
            return (404, "404 page not found\n"), None
        # Before 1.44, a user who isn't root or the operator can't watch at all.
        if self.denied() and release < (1, 44):
            return (403, "denied\n"), None
        if self.bus == "refuse":
            return (403, "watch ipn bus access denied\n"), None
        if self.bus == "refuse-markup":
            return (403, "watch <b>ipn bus</b> & access denied\n"), None
        text = parse_qs(query).get("mask", [""])[0]
        if text and not re.fullmatch(r"[0-9]+", text) or text and int(text) >= 1 << 64:
            return (400, "bad mask\n"), None
        mask = int(text or "0")
        if self.denied() and (1, 54) <= release < (1, 92) and not mask & NOTIFY_NO_PRIVATE_KEYS:
            return (403, "watch IPN bus access denied, must set ipn.NotifyNoPrivateKeys when not running as "
                         "admin/root or operator\n"), None
        if release >= (1, 102) and mask & NOTIFY_IN_PROCESS:
            return (400, "NotifyInProcessNoDisconnect is only valid for in-process IPN bus subscribers\n"), None
        # 1.102 takes the rate limit only without the bits of its delta streams.
        incompatible = mask & (NOTIFY_PEER_CHANGES | NOTIFY_NO_NETMAP | NOTIFY_INITIAL_STATUS | NOTIFY_PEER_PATCHES)
        if release == (1, 102) and mask & NOTIFY_RATE_LIMIT and incompatible:
            return (400, "NotifyRateLimit is incompatible with new-style IPN bus subscription bits "
                         "ipn.NotifyWatchOpt(%#x)\n" % incompatible), None
        if release >= (1, 104) and mask & NOTIFY_RATE_LIMIT:
            return (400, "the NotifyRateLimit IPN bus subscription bit is no longer supported\n"), None
        if release >= (1, 104) and mask & NOTIFY_INITIAL_NETMAP:
            return (400, "the NotifyInitialNetMap IPN bus subscription bit is no longer supported; "
                         "seed from NotifyInitialStatus instead\n"), None
        if self.observed is None:
            self.observed = self.observe()
        watcher = Watcher(mask, release)
        self.watchers.append(watcher)
        fields = {}
        if mask & NOTIFY_INITIAL_STATE:
            fields["SessionID"] = "%016x" % (id(watcher) & 0xFFFFFFFFFFFFFFFF)
            fields["State"] = IPN_STATES.get(self.status["BackendState"], 0)
            if self.status["BackendState"] == "NeedsLogin" and self.status.get("AuthURL"):
                fields["BrowseToURL"] = self.status["AuthURL"]
        if mask & NOTIFY_INITIAL_PREFS:
            fields["Prefs"] = self.prefs
        if mask & NOTIFY_POLICY and release >= (1, 102):
            fields["Policy"] = self.policy_snapshot()
        if fields and self.waiting:
            fields["FilesWaiting"] = {}
        first = notify(self.status.get("Version", ""), **fields) if fields else None
        return watcher, first

    def drop_watchers(self, how, message=None):
        """Ends every watch: "close", as tailscaled stopping; "end", as tailscaled ending it,
        after a message, if any, such as FELL_BEHIND's."""
        for w in self.watchers:
            if message is not None:
                w.push(notify(self.status.get("Version", ""), ErrMessage=message))
            w.finish(how)
        self.watchers = []


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "fake-tailscaled"
    daemon = None

    def setup(self):
        super().setup()
        # As Go sets on every TCP connection: an answer's head and body don't wait on an ACK.
        if self.request.family in (socket.AF_INET, socket.AF_INET6):
            self.request.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def log_message(self, format, *args):
        pass

    def address_string(self):
        return "client"

    def do_GET(self):
        self.dispatch("GET")

    def do_POST(self):
        self.dispatch("POST")

    def do_PATCH(self):
        self.dispatch("PATCH")

    def do_PUT(self):
        self.dispatch("PUT")

    def do_DELETE(self):
        self.dispatch("DELETE")

    def dispatch(self, method):
        self.close_connection = True
        length = int(self.headers.get("Content-Length") or 0)
        url = urlsplit(self.path)
        if url.path.startswith("/localapi/v0/file-put/"):
            # A file's body is read as tailscaled reads it: after the checks, a piece at a time.
            self.file_put(method, url.path, length)
            return
        body = self.rfile.read(length) if length > 0 else b""
        if url.path.startswith("/fake/"):
            self.control(method, url, body)
            with self.daemon.lock:
                self.daemon.publish()
            return
        d = self.daemon
        with d.lock:
            d.requests.append(
                {
                    "method": method,
                    "path": self.path,
                    "host": self.headers.get("Host"),
                    "origin": self.headers.get("Origin"),
                    "referer": self.headers.get("Referer"),
                    "connection": self.headers.get("Connection"),
                    "content_type": self.headers.get("Content-Type"),
                    "if_match": self.headers.get("If-Match"),
                    "body": body.decode("utf-8", "replace"),
                }
            )
            deleting = method == "DELETE" and url.path.startswith("/localapi/v0/files/")
            delay = d.delete_delay if deleting else d.read_delay if method == "GET" else 0
        # Deleting a waiting file, or a read, takes this long; the request is
        # listed first, so that a test sees it begin.
        time.sleep(delay)
        if method == "GET":
            d.reads_let_go.wait()
        self.paced = None
        self.ping_plan = None
        self.watching = None
        with d.lock:
            # tailscaled refuses requests a web page could have made.
            if (
                self.headers.get("Host", "") not in ("", LOCALAPI_HOST)
                or self.headers.get("Origin")
                or self.headers.get("Referer")
            ):
                self.send_text(403, "invalid localapi request\n")
                return
            self.localapi(method, url.path, url.query, body)
            d.publish()
        if self.paced is not None:
            self.send_paced(*self.paced)
        if self.ping_plan is not None:
            self.answer_ping(self.ping_plan)
        if self.watching is not None:
            self.stream(*self.watching)

    def send_paced(self, data, delay):
        """Sends data 64 KiB at a time, delay seconds apart, till the client goes."""
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Connection", "close")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        try:
            for i in range(0, len(data), 65536):
                self.wfile.write(data[i : i + 65536])
                self.wfile.flush()
                time.sleep(delay)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def send_chunks(self, data):
        """Sends a message as tailscaled's Go server does once its encoder flushes: in chunks of
        at most 2 KiB."""
        for i in range(0, len(data), 2048):
            piece = data[i : i + 2048]
            self.wfile.write(b"%x\r\n%s\r\n" % (len(piece), piece))
        self.wfile.flush()

    def hung_up(self):
        """Whether the client hung up, as it does once it stops watching."""
        readable, _, _ = select.select([self.connection], [], [], 0)
        if not readable:
            return False
        try:
            return not self.connection.recv(1, socket.MSG_PEEK)
        except OSError:
            return True

    def stream(self, watcher, first):
        """Streams the IPN bus to a watch, as tailscaled does: chunked, each message as it comes,
        till the watch ends or the client hangs up."""
        d = self.daemon
        try:
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            if d.bus == "garbage":
                self.wfile.write(b"zz\r\nnot a chunk\r\n")
                self.wfile.flush()
                return
            if first is not None:
                self.send_chunks(first)
            while True:
                message = watcher.next(0.05)
                if message == "close":
                    return
                if message == "end":
                    self.wfile.write(b"0\r\n\r\n")
                    self.wfile.flush()
                    return
                if message is not None:
                    self.send_chunks(message)
                elif self.hung_up():
                    return
        except (BrokenPipeError, ConnectionResetError):
            pass
        finally:
            with d.lock:
                if watcher in d.watchers:
                    d.watchers.remove(watcher)

    def wait_for_hangup(self, limit):
        """Waits till the client hangs up, as tailscaled waits for a request's
        context to end, or limit seconds."""
        deadline = time.monotonic() + limit
        while time.monotonic() < deadline:
            readable, _, _ = select.select([self.connection], [], [], 0.05)
            if readable:
                try:
                    if not self.connection.recv(1, socket.MSG_PEEK):
                        return
                except OSError:
                    return

    def answer_ping(self, plan):
        """Answers a ping as ping_answer planned, once the lock is let go: after
        its delay, or, for no answer, once the client hangs up."""
        if plan.get("silent"):
            with self.daemon.lock:
                self.daemon.held_pings += 1
            self.wait_for_hangup(PING_HOLD_SECONDS)
            with self.daemon.lock:
                self.daemon.held_pings -= 1
            return
        time.sleep(plan.get("delay", 0))
        if "raw" in plan:
            self.send_bytes(200, "application/json", plan["raw"].encode("utf-8"))
        elif "text" in plan:
            self.send_text(plan["status"], plan["text"])
        else:
            self.send_json(plan["status"], plan["body"])

    def ping(self, method, query):
        """A ping, as tailscaled's servePing checks it; called with the lock held."""
        if method != "POST":
            self.send_text(400, "want POST\n")
            return
        q = parse_qs(query)
        ip = q.get("ip", [""])[0]
        if ip == "":
            self.send_text(400, "missing 'ip' parameter\n")
            return
        try:
            ip = str(ipaddress.ip_address(ip))
        except ValueError:
            self.send_text(400, "invalid IP\n")
            return
        kind = q.get("type", [""])[0]
        if kind == "":
            self.send_text(400, "missing 'type' parameter\n")
            return
        size = q.get("size", [""])[0]
        if size != "":
            if not GO_INT.match(size):
                self.send_text(400, "invalid 'size' parameter\n")
                return
            if int(size) != 0 and kind != "disco":
                self.send_text(400, "'size' parameter is only supported with disco pings\n")
                return
        self.ping_plan = self.daemon.ping_answer(ip, kind)

    def localapi(self, method, path, query, body):
        d = self.daemon
        if method == "GET" and path == "/localapi/v0/status":
            if d.broken_status:
                self.send_bytes(200, "application/json", b'{"BackendState": "Runn')
                return
            d.make_up_traffic()
            self.send_json(200, d.status, chunked=d.chunked)
        elif method == "GET" and path == "/localapi/v0/derpmap":
            if d.netcheck.derp_map_status != 200:
                self.send_json(d.netcheck.derp_map_status, {"error": "no DERP map here"})
                return
            self.send_json(200, d.netcheck.derp_map())
        elif method == "GET" and path == "/localapi/v0/prefs":
            if d.broken_prefs:
                self.send_json(500, {"error": "prefs unavailable"})
                return
            self.send_json(200, d.prefs)
        elif method == "PATCH" and path == "/localapi/v0/prefs":
            if d.denied():
                self.send_text(403, "prefs write access denied\n")
                return
            try:
                masked = json.loads(body)
            except ValueError as e:
                self.send_text(400, "%s\n" % e)
                return
            try:
                if not isinstance(masked, dict):
                    raise Refused("not an object")
                d.edit_prefs(masked)
                if d.login_on_server_change and masked.get("ControlURLSet") is True:
                    d.log_in_meanwhile()
            except Refused as e:
                # tailscaled answers a refused edit with {"Error": ...}, a body it can't decode with text.
                self.send_json(400, {"Error": str(e)})
                return
            self.send_json(200, d.prefs)
        elif method == "POST" and path == "/localapi/v0/login-interactive":
            if d.denied():
                self.send_text(403, "login access denied\n")
                return
            if d.state == "needs-login":
                d.status["AuthURL"] = d.auth_url()
            self.send_no_content()
        elif method == "POST" and path == "/localapi/v0/start":
            if d.denied():
                self.send_text(403, "access denied\n")
                return
            try:
                options = json.loads(body)
            except ValueError as e:
                self.send_text(400, "%s\n" % e)
                return
            # ipn.Options: the fake starts with the prefs it has, as tailscaled does without
            # UpdatePrefs, which Tailspin never sends.
            if not isinstance(options, dict) or options.get("UpdatePrefs") is not None:
                self.send_text(400, "the fake starts with no options but its prefs\n")
                return
            d.start()
            self.send_no_content()
        elif method == "POST" and path == "/localapi/v0/logout":
            if d.denied():
                self.send_text(403, "logout access denied\n")
                return
            if not d.prefs.get("Config"):  # no login: nothing to do
                self.send_no_content()
                return
            try:
                d.refuse_disconnect()
            except Refused as e:
                self.send_text(500, "%s\n" % e)
                return
            if d.control_client_keyless:
                d.log_out_halfway()
                self.send_text(500, "no nodekey to log out\n")
                return
            if d.logout_fails:
                d.logout_fails = False
                d.log_out_halfway()
                self.send_text(500, "the control server didn't answer\n")
                return
            d.log_out()
            self.send_no_content()
        elif path == "/localapi/v0/set-use-exit-node-enabled" and d.old:
            self.send_text(404, "404 page not found\n")
        elif path == "/localapi/v0/set-use-exit-node-enabled":
            if method != "POST":
                self.send_text(405, "use POST\n")
                return
            if d.denied():
                self.send_text(403, "access denied\n")
                return
            enabled = GO_BOOLS.get(parse_qs(query).get("enabled", [""])[0])
            if enabled is None:
                self.send_text(400, "invalid 'enabled' parameter\n")
                return
            try:
                d.use_exit_node(enabled)
            except Refused as e:
                self.send_text(500, "%s\n" % e)
                return
            self.send_json(200, d.prefs)
        elif path == "/localapi/v0/suggest-exit-node" and d.pre_suggest:
            self.send_text(404, "404 page not found\n")
        elif path == "/localapi/v0/suggest-exit-node":
            # As tailscaled's serveSuggestExitNode answers: GET, as `tailscale exit-node suggest`
            # asks, or POST, which newer ones take too.
            if method not in ("GET", "POST"):
                self.send_text(405, "want POST\n")
                return
            if d.broken_suggest:
                self.send_bytes(200, "application/json", b'{"ID":"nMullvad13CNTRL","Na')
                return
            try:
                answer = d.suggest()
            except NoSuggestion as e:
                self.send_bytes(500, "application/json", go_json({"error": str(e)}))
                return
            self.send_bytes(200, "application/json", go_json(answer))
        elif path == "/localapi/v0/ping":
            self.ping(method, query)
        elif path == "/localapi/v0/policy/" and d.pre_policy:
            self.send_text(404, "404 page not found\n")
        elif path == "/localapi/v0/policy/":
            # As tailscaled's servePolicy answers: the effective policy, each setting with where
            # it came from, or with why it couldn't be read.
            if method != "GET":
                self.send_text(405, "unsupported method\n")
                return
            origin = {"Name": "JSONFile", "Scope": "Device"}
            settings = {
                key: dict(value, Origin=origin) if isinstance(value, dict) else {"Value": value, "Origin": origin}
                for key, value in sorted(d.syspolicy.items())
            }
            snapshot = {"Summary": {"Scope": "Device"}}
            if settings:
                snapshot["Settings"] = settings
            self.send_json(200, snapshot)
        elif path == "/localapi/v0/watch-ipn-bus":
            watcher, first = d.watch(query)
            if isinstance(watcher, tuple):
                self.send_text(*watcher)
                return
            self.watching = (watcher, first)  # streamed once the lock is let go
        elif path == "/localapi/v0/services" and d.pre_services:
            self.send_text(404, "404 page not found\n")
        elif path == "/localapi/v0/services":
            # As tailscaled's serveServices answers: the services of its network map, by name.
            if method != "GET":
                self.send_text(405, "only GET allowed\n")
            elif d.services is None:
                self.send_text(503, "no netmap\n")
            elif d.broken_services:
                self.send_bytes(200, "application/json", b'{"svc:web":{"Name":"svc:w')
            else:
                services = go_json(dict(sorted(d.services.items())))
                self.send_bytes(200, "application/json", services, chunked=d.chunked)
        elif path == "/localapi/v0/drive/shares" and d.pre_drive:
            self.send_text(404, "404 page not found\n")
        elif path == "/localapi/v0/drive/shares":
            self.drive_api(method, body)
        elif path == "/localapi/v0/serve-config" and d.pre_serve:
            self.send_text(404, "404 page not found\n")
        elif path == "/localapi/v0/serve-config":
            self.serve_config(method, body)
        elif path.startswith("/localapi/v0/profiles/"):
            self.profiles_api(method, path[len("/localapi/v0/profiles/") :])
        elif path.startswith("/localapi/v0/files/"):
            self.files_api(method, path[len("/localapi/v0/files/") :], query)
        else:
            self.send_text(404, "not found\n")

    def files_api(self, method, suffix, query):
        """The files tailscaled received for this device, as its serveFiles answers."""
        d = self.daemon
        if d.denied():
            self.send_text(403, "file access denied\n")
            return
        if suffix == "":
            if method != "GET":
                self.send_text(400, "want GET to list files\n")
                return
            wait = parse_qs(query).get("waitsec", [""])[0]
            if wait not in ("", "0"):
                try:
                    int(wait)
                except ValueError:
                    self.send_text(400, "invalid waitsec\n")
                    return
            files = [{"Name": name, "Size": len(data)} for name, data in sorted(d.waiting.items())]
            # Go encodes the nil slice of none as null.
            self.send_json(200, files or None)
            return
        name = unquote(suffix)
        if method == "DELETE":
            if d.fail_deletes:
                self.send_text(500, "remove redacted: permission denied\n")
                return
            # tailscaled's DeleteFile takes a file that's gone as deleted.
            d.waiting.pop(name, None)
            self.send_no_content()
            return
        if d.fail_gets:
            self.send_text(500, "open redacted: input/output error\n")
            return
        if d.deny_gets:
            self.send_text(403, "file access denied\n")
            return
        if name not in d.waiting:
            self.send_text(500, "open %s: no such file or directory\n" % name)
            return
        if d.get_delay > 0:
            self.paced = (d.waiting[name], d.get_delay)  # sent once the lock is let go
            return
        self.send_bytes(200, "application/octet-stream", d.waiting[name])

    def file_put_refusal(self, method, path):
        """What tailscaled answers file-put with before the peer gets it, or None;
        called with the lock held."""
        d = self.daemon
        if self.headers.get("Host", "") not in ("", LOCALAPI_HOST):
            return 403, "invalid localapi request\n"
        if d.denied():
            return 403, "file access denied\n"
        if method not in ("PUT", "POST"):
            return 400, "want PUT to put file\n"
        if d.state != "running":
            return 500, "not connected to the tailnet\n"
        if not d.taildrop:
            return 500, "file sharing not enabled by Tailscale admin\n"
        rest = path[len("/localapi/v0/file-put/") :]
        if method == "POST" or "/" not in rest:
            return 400, "bogus URL\n"
        peer = d.file_target(rest.split("/", 1)[0])
        if peer is None:
            return 404, "node not found\n"
        if not peer.get("Online"):
            # tailscaled tries it anyway; its proxy answers 502, without a body.
            return 502, ""
        return None

    def file_put(self, method, path, length):
        """Sends a file to a peer, as tailscaled's serveFilePut does: its checks answer
        before the body is read; the peer takes the name tailscale's validateBaseName does,
        and one it can keep, unfinished, as NAME.SENDER_ID.partial."""
        d = self.daemon
        with d.lock:
            d.requests.append(
                {
                    "method": method,
                    "path": self.path,
                    "host": self.headers.get("Host"),
                    "origin": self.headers.get("Origin"),
                    "referer": self.headers.get("Referer"),
                    "connection": self.headers.get("Connection"),
                    "content_type": self.headers.get("Content-Type"),
                    "body": "",
                    "length": length,
                }
            )
            refusal = self.file_put_refusal(method, path)
            sender_id = (d.status.get("Self") or {}).get("ID", "")
            delay, refuse_delay, chunked = d.put_delay, d.refuse_delay, d.chunked
            answer_delay = d.answer_delay
        if refusal is None:
            peer_id, escaped = path[len("/localapi/v0/file-put/") :].split("/", 1)
            name = unquote(escaped)
            if not valid_base_name(name) or not partial_fits(name, sender_id):
                refusal = 400, "invalid filename\n"
        if refusal is not None:
            time.sleep(refuse_delay)
            # "chunked" sends it as Go sends a longer answer, without a length.
            code, text = refusal
            self.send_bytes(code, "text/plain; charset=utf-8", text.encode("utf-8"), chunked)
            return
        data = bytearray()
        while len(data) < length:
            piece = self.rfile.read(min(65536, length - len(data)))
            if not piece:
                return  # the client went away
            data += piece
            if delay > 0:
                time.sleep(delay)
        time.sleep(answer_delay)
        with d.lock:
            d.sent.append({"peer": peer_id, "name": name, "data": bytes(data)})
        self.send_json(200, {})

    def serve_config(self, method, body):
        """What this device shares, as tailscaled's serveServeConfig answers: GET shows it to any
        user from 1.36 on, with its ETag from 1.50 on; POST sets it for root and the operator
        alone, as does GET before 1.36, refusing one that serves a file or folder, or a Unix
        socket, unless the client is root, and, from 1.50 on, one sent If-Match an ETag that's no
        longer the configuration's. Called with the lock held."""
        d = self.daemon
        if method == "GET":
            if d.pre_serve_read and d.denied():
                self.send_text(403, "serve config denied\n")
                return
            if d.broken_serve:
                self.send_bytes(200, "application/json", b'{"TCP":{"443":{"HTTPS":tr')
                return
            if d.pre_etag:
                self.send_bytes(200, "application/json", go_json(d.serve))
            else:
                data, tag = serve_etag(d.serve)
                self.send_bytes(200, "application/json", data, etag=tag)
            if d.serve_meanwhile:
                d.serve = go_serve_config(d.serve_meanwhile.pop(0))
            return
        if method != "POST":
            self.send_text(405, "method not allowed\n")
            return
        if d.denied():
            self.send_text(403, "serve config denied\n")
            return
        try:
            config = go_serve_config(json.loads(body))
        except (ValueError, TypeError) as e:
            self.send_bytes(500, "application/json", go_json({"error": "decoding config: %s" % e}))
            return
        if needs_local_admin(config) and not d.root:
            self.send_text(401, "must be root, or be an operator and able to run 'sudo tailscale' to "
                                "serve a path or Unix socket\n")
            return
        if funnel_on(config) and d.prefs.get("ShieldsUp"):
            error = "Unable to turn on Funnel while shields-up is enabled"
        elif d.state in ("needs-login", "no-state"):
            error = "netMap is nil"
        else:
            error = None
        if error is not None:
            self.send_bytes(500, "application/json", go_json({"error": "updating config: " + error}))
            return
        tag = self.headers.get("If-Match") or ""
        if tag and not d.pre_etag and tag != serve_etag(d.serve)[1]:
            self.send_text(412, "etag mismatch\n")
            return
        d.serve = config
        self.send_empty(200)

    def drive_api(self, method, body):
        """The folders this device shares through Taildrive, as tailscaled's serveShares answers,
        to any user: refused with 403 while the tailnet's policy doesn't let this device share;
        GET lists them; PUT shares the folder its body names, as the client's user, replacing the
        share of its name; DELETE removes the share its body names; POST renames the share the
        first of its body's two names names to the second. Called with the lock held."""
        d = self.daemon
        if not d.drive_sharing():
            self.send_text(403, DRIVE_NOT_ENABLED)
            return
        shares = d.drive_shares()
        if method == "GET":
            if d.broken_drive:
                self.send_bytes(200, "text/plain; charset=utf-8", b'[{"name":"do')
                return
            # Go encodes the nil slice of none as null, and sniffs the answer's type.
            self.send_bytes(200, "text/plain; charset=utf-8", go_json(shares or None))
        elif method == "PUT":
            try:
                share = go_drive_share(json.loads(body))
            except (ValueError, TypeError) as e:
                self.send_text(400, "%s\n" % e)
                return
            share["path"] = go_clean(share["path"])
            try:
                os.stat(share["path"])
            except OSError as e:
                self.send_text(400, "%s\n" % go_stat_error(share["path"], e))
                return
            if not os.path.isdir(share["path"]):
                self.send_text(400, "not a directory\n")
                return
            share["who"] = d.drive_user
            share["name"] = drive_share_name(share["name"])
            if share["name"] is None:
                self.send_text(400, "invalid share name\n")
                return
            kept = [s for s in shares if s["name"] != share["name"]]
            d.prefs["DriveShares"] = sorted(kept + [share], key=lambda s: s["name"])
            self.send_empty(201)
        elif method == "DELETE":
            name = drive_share_name(body.decode("utf-8", "replace"))
            if name is None:
                self.send_text(500, INVALID_SHARE_NAME + "\n")
            elif name not in [s["name"] for s in shares]:
                self.send_text(404, "share not found\n")
            else:
                d.prefs["DriveShares"] = [s for s in shares if s["name"] != name] or None
                self.send_no_content()
        elif method == "POST":
            try:
                names = json.loads(body)
                if not isinstance(names, list):
                    raise GoDecodeError("json: cannot unmarshal into Go value of type [2]string")
                # Go reads two strings, null as "", passing over more.
                old, new = (go_field(n, str, "[2]string") for n in (names + [None, None])[:2])
            except (ValueError, TypeError) as e:
                self.send_text(400, "%s\n" % e)
                return
            new = drive_share_name(new)
            if new is None:
                self.send_text(400, "invalid share name\n")
            elif new in [s["name"] for s in shares]:
                self.send_text(400, "share name already used\n")
            elif old not in [s["name"] for s in shares]:
                self.send_text(404, "share not found\n")
            else:
                renamed = [dict(s, name=new) if s["name"] == old else s for s in shares]
                d.prefs["DriveShares"] = sorted(renamed, key=lambda s: s["name"])
                self.send_no_content()
        else:
            self.send_text(405, "unsupported method\n")

    def profiles_api(self, method, suffix):
        """The accounts, as tailscaled serves them: only to root and its operator."""
        d = self.daemon
        if d.denied():
            self.send_text(403, "profiles access denied\n")
        elif suffix == "":
            if method == "GET":
                self.send_json(200, d.profiles)
            elif method == "PUT":
                d.new_profile()
                self.send_empty(201)
            else:
                self.send_text(405, "use GET or PUT\n")
        elif unquote(suffix) == "current":
            if method == "GET":
                self.send_json(200, d.profile)
            else:
                self.send_text(405, "use GET\n")
        elif method == "POST":
            try:
                d.switch_profile(unquote(suffix))
            except ProfileNotFound:
                self.send_text(500, "profile not found\n")
                return
            self.send_no_content()
        else:
            self.send_text(404, "not found\n")

    def control(self, method, url, body):
        d = self.daemon
        query = parse_qs(url.query)
        if method == "POST" and url.path == "/fake/scenario":
            with d.lock:
                was = (d.release(), d.bus)
                try:
                    d.reset(json.loads(body or b"{}"))
                except (ValueError, TypeError) as e:
                    self.send_text(400, "%s\n" % e)
                    return
                # Another tailscaled, or another bus, starts with no watches; the same one tells
                # its watches what changed (see publish).
                if (d.release(), d.bus) != was:
                    d.drop_watchers("close")
                    d.observed = None
            self.send_json(200, {})
        elif method == "GET" and url.path == "/fake/watchers":
            # The watches of the IPN bus: [{"mask": MASK}, ...].
            with d.lock:
                self.send_json(200, [{"mask": w.mask} for w in d.watchers])
        elif method == "POST" and url.path == "/fake/drop-watchers":
            # Ends the IPN bus's watches: {"how": "close"}, as tailscaled stopping, the
            # default; "end", as tailscaled ending them; "fell-behind", as tailscaled closing a
            # watch that fell behind, which it says first.
            how = json.loads(body or b"{}").get("how", "close")
            with d.lock:
                if how == "fell-behind":
                    d.drop_watchers("end", FELL_BEHIND)
                else:
                    d.drop_watchers(how)
            self.send_json(200, {})
        elif method == "POST" and url.path == "/fake/engine":
            # Engine updates, as tailscaled sends every watch once another asks for them.
            with d.lock:
                for w in d.watchers:
                    w.push(notify(d.status.get("Version", ""),
                                  Engine={"RBytes": 0, "WBytes": 0, "NumLive": 0, "LiveDERPs": 1,
                                          "LivePeers": {}}))
            self.send_json(200, {})
        elif method == "GET" and url.path == "/fake/requests":
            with d.lock:
                self.send_json(200, d.requests)
        elif method == "GET" and url.path == "/fake/marker":
            # The tests' Tailspin runs its screenshot mode against the fake alone, which it knows
            # by this answer, as no tailscaled gives it.
            self.send_text(200, "Tailspin's fake tailscaled\n")
        elif method == "GET" and url.path == "/fake/sent":
            with d.lock:
                sent = [
                    {
                        "peer": f["peer"],
                        "name": f["name"],
                        "size": len(f["data"]),
                        "adler32": zlib.adler32(f["data"]),
                        "text": f["data"].decode("utf-8", "replace") if len(f["data"]) <= 4096 else "",
                    }
                    for f in d.sent
                ]
            self.send_json(200, sent)
        elif method == "GET" and url.path == "/fake/netcheck":
            self.send_json(200, d.netcheck.where())
        elif method == "POST" and url.path == "/fake/hold-reads":
            # {"held": true} has the LocalAPI's reads wait, as a stalled tailscaled's would, till
            # {"held": false} lets them go: a test acts while a read is under way, however long
            # that takes.
            if json.loads(body or b"{}").get("held", False):
                d.reads_let_go.clear()
            else:
                d.reads_let_go.set()
            self.send_json(200, {})
        elif method == "GET" and url.path == "/fake/held-pings":
            with d.lock:
                self.send_json(200, {"held": d.held_pings})
        elif method == "GET" and url.path == "/fake/waiting":
            with d.lock:
                self.send_json(200, sorted(d.waiting))
        elif method == "POST" and url.path == "/fake/waiting":
            # A file comes for this device's user: {"name": NAME, "size": BYTES}.
            try:
                file = json.loads(body or b"{}")
                name, size = file["name"], int(file["size"])
            except (ValueError, TypeError, KeyError) as e:
                self.send_text(400, "%s\n" % e)
                return
            with d.lock:
                d.waiting[name] = bytes(i % 251 for i in range(size))
            self.send_json(200, {})
        elif method == "POST" and url.path == "/fake/expire-key":
            with d.lock:
                d.expire_key()
            self.send_json(200, {})
        elif method == "POST" and url.path == "/fake/complete-login":
            with d.lock:
                d.complete_login()
            self.send_json(200, {})
        elif method == "POST" and url.path == "/fake/restart":
            with d.lock:
                d.restart()
                d.drop_watchers("close")  # its connections end with it
            self.send_json(200, {})
        elif method == "POST" and url.path == "/fake/peer":
            # A peer comes online or goes offline, or traffic to it goes another way, or this device
            # loses touch with the control server, or the peer starts or stops running Tailscale
            # SSH: {"id": STABLE_ID, "online": BOOL, "active": BOOL, "cur_addr": ADDRESS,
            # "peer_relay": ADDRESS, "ssh": BOOL}, each but the ID optional, an address "" for none.
            try:
                change = json.loads(body or b"{}")
                with d.lock:
                    d.change_peer(change["id"], change)
            except (ValueError, TypeError, KeyError) as e:
                self.send_text(400, "%s\n" % e)
                return
            self.send_json(200, {})
        elif method == "POST" and url.path == "/fake/self-caps":
            # The control server gives this device a capability, or takes it away, as the
            # tailnet's policy changes: {CAP: BOOL, ...}.
            try:
                change = json.loads(body or b"{}")
                if not isinstance(change, dict) or not all(isinstance(v, bool) for v in change.values()):
                    raise TypeError("not an object of booleans")
            except (ValueError, TypeError) as e:
                self.send_text(400, "%s\n" % e)
                return
            with d.lock:
                cap_map = d.status["Self"].setdefault("CapMap", {})
                for cap, given in change.items():
                    if given:
                        cap_map[cap] = None
                    else:
                        cap_map.pop(cap, None)
            self.send_json(200, {})
        elif method == "POST" and url.path == "/fake/syspolicy":
            # tailscaled's system policy changes, as its administrator's file does: {KEY: VALUE,
            # ...}, each key set to its value, or removed for null.
            try:
                change = json.loads(body or b"{}")
                if not isinstance(change, dict):
                    raise TypeError("not an object")
            except (ValueError, TypeError) as e:
                self.send_text(400, "%s\n" % e)
                return
            with d.lock:
                for key, value in change.items():
                    if value is None:
                        d.syspolicy.pop(key, None)
                    else:
                        d.syspolicy[key] = value
            self.send_json(200, {})
        elif url.path == "/fake/slow":
            time.sleep(int(query.get("ms", ["1000"])[0]) / 1000)
            self.send_text(200, "finally\n")
        elif url.path == "/fake/garbage":
            self.wfile.write(b"this is not HTTP\r\n\r\n")
        elif url.path == "/fake/truncated":
            self.wfile.write(
                b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n"
                b"10\r\nonly part of a ch"
            )
        elif url.path == "/fake/nul-etag":  # an ETag no If-Match header could send back whole
            self.wfile.write(
                b'HTTP/1.1 200 OK\r\nEtag: "a\0b"\r\nContent-Length: 2\r\n'
                b"Connection: close\r\n\r\n{}"
            )
        elif url.path == "/fake/json-error":
            self.send_json(500, {"error": "something broke"})
        else:
            self.send_text(404, "no such control\n")

    def send_bytes(self, code, content_type, data, chunked=False, etag=None):
        self.send_response(code)
        self.send_header("Content-Type", content_type)
        if etag is not None:  # as tailscaled sends its serve configuration
            self.send_header("Etag", etag)
        self.send_header("Connection", "close")
        if chunked:
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            for i in range(0, len(data), 700):
                piece = data[i : i + 700]
                self.wfile.write(b"%x;piece=%d\r\n%s\r\n" % (len(piece), i, piece))
            self.wfile.write(b"0\r\nX-Trailer: done\r\n\r\n")
        else:
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    def send_no_content(self):
        self.send_response(204)
        self.send_header("Connection", "close")
        self.end_headers()

    def send_empty(self, code):
        self.send_response(code)
        self.send_header("Content-Length", "0")
        self.send_header("Connection", "close")
        self.end_headers()

    def send_json(self, code, value, chunked=False):
        # Raw UTF-8, as tailscaled's Go encoder writes it, not \u escapes.
        data = json.dumps(value, indent=1, ensure_ascii=False).encode("utf-8")
        self.send_bytes(code, "application/json", data, chunked)

    def send_text(self, code, text):
        self.send_bytes(code, "text/plain; charset=utf-8", text.encode("utf-8"))


class QuietDisconnects:
    """Doesn't report clients that hung up early, as the timeout tests do."""

    def handle_error(self, request, client_address):
        if isinstance(sys.exc_info()[1], (BrokenPipeError, ConnectionResetError)):
            return
        super().handle_error(request, client_address)


class ClosesLikeGo:
    """Closes each connection at once, as tailscaled's Go server does after a
    request that asked it to: without shutting down writing first, so a body
    left unread resets the connection after the answer, as it does tailscaled's."""

    def shutdown_request(self, request):
        self.close_request(request)


class TCPServer(QuietDisconnects, ClosesLikeGo, socketserver.ThreadingMixIn, socketserver.TCPServer):
    daemon_threads = True
    allow_reuse_address = True


class TCP6Server(TCPServer):
    address_family = socket.AF_INET6


class UnixServer(
    QuietDisconnects, ClosesLikeGo, socketserver.ThreadingMixIn, socketserver.UnixStreamServer
):
    daemon_threads = True


def listen(spec):
    """Returns (server, the address it listens on)."""
    if spec.startswith("unix:"):
        path = spec[len("unix:") :]
        return UnixServer(path, Handler), "unix:" + path
    if spec.startswith("tcp:"):
        host, _, port = spec[len("tcp:") :].rpartition(":")
        if host.startswith("["):
            server = TCP6Server((host[1:-1], int(port)), Handler)
        else:
            server = TCPServer((host, int(port)), Handler)
        return server, "tcp:%s:%d" % (host, server.server_address[1])
    raise SystemExit("--listen takes tcp:HOST:PORT or unix:PATH")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--listen", required=True, help="tcp:HOST:PORT (port 0 picks one) or unix:PATH")
    parser.add_argument(
        "--fixtures",
        default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "fixtures"),
        help="folder with status.json and prefs.json",
    )
    args = parser.parse_args()

    Handler.daemon = Daemon(args.fixtures)
    try:
        server, where = listen(args.listen)
    except OSError as e:
        print("UNAVAILABLE %s" % e, flush=True)
        return 0
    print("LISTENING %s" % where, flush=True)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    sys.stdin.read()  # until the test closes our standard input
    with Handler.daemon.lock:
        Handler.daemon.drop_watchers("close")
    server.shutdown()
    server.server_close()
    if where.startswith("unix:"):
        os.unlink(where[len("unix:") :])
    return 0


if __name__ == "__main__":
    sys.exit(main())
