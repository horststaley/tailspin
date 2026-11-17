#!/usr/bin/env python3
"""A fake of tailscaled's LocalAPI for Tailspin's tests.

It never talks to a real tailscaled. It serves a made-up tailnet from
tests/fixtures on the address given with --listen, follows the edits it is
sent, and offers test-only controls under /fake/. It prints "LISTENING <addr>"
once it listens, or "UNAVAILABLE <reason>" if it can't, and exits when its
standard input closes.
"""

import argparse
import copy
import json
import os
import socket
import socketserver
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler
from urllib.parse import parse_qs, urlsplit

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


class Daemon:
    """What the fake tailscaled knows; guarded by lock."""

    def __init__(self, fixtures):
        self.lock = threading.Lock()
        with open(os.path.join(fixtures, "status.json"), encoding="utf-8") as f:
            self.base_status = json.load(f)
        with open(os.path.join(fixtures, "prefs.json"), encoding="utf-8") as f:
            self.base_prefs = json.load(f)
        self.reset({})

    def reset(self, options):
        state = options.get("state", "running")
        if state not in BACKEND_STATES:
            raise ValueError("unknown state %r" % state)
        self.state = state
        self.deny_writes = bool(options.get("deny_writes", False))
        self.chunked = bool(options.get("chunked", False))
        self.broken_status = bool(options.get("broken_status", False))
        self.broken_prefs = bool(options.get("broken_prefs", False))
        # The next logout can't reach the control server.
        self.logout_fails = bool(options.get("logout_fails", False))
        # A failed logout left tailscaled's control client without the login.
        self.control_client_keyless = False
        self.requests = []
        self.status = copy.deepcopy(self.base_status)
        self.prefs = copy.deepcopy(self.base_prefs)
        peers = self.status["Peer"]
        for i in range(int(options.get("extra_peers", 0))):
            peers["nodekey:synthetic%d" % i] = synthetic_peer(i)
        if state == "stopped":
            self.prefs["WantRunning"] = False
        if state == "needs-login":  # never logged in: no login kept
            self.prefs["LoggedOut"] = True
            self.prefs["Config"] = None
            self.status["Self"]["TailscaleIPs"] = None
            self.status["Peer"] = None
            self.status["User"] = None
        self.status["BackendState"] = BACKEND_STATES[state]
        self.sync()

    def sync(self):
        """Makes the status follow the prefs, as tailscaled does."""
        if self.state in ("running", "stopped"):
            self.state = "running" if self.prefs["WantRunning"] else "stopped"
            self.status["BackendState"] = BACKEND_STATES[self.state]
        chosen = self.prefs.get("ExitNodeID", "")
        for peer in (self.status.get("Peer") or {}).values():
            peer["ExitNode"] = bool(chosen) and peer["ID"] == chosen

    def edit_prefs(self, masked):
        prefs = copy.deepcopy(self.prefs)
        for key, value in masked.items():
            if not key.endswith("Set"):
                if key + "Set" not in masked:
                    raise Refused("%s sent without %sSet" % (key, key))
                continue
            field = key[: -len("Set")]
            if field not in prefs:
                raise Refused("unknown field %s" % field)
            if value is True:
                prefs[field] = masked.get(field, zero_like(prefs[field]))
        routes = prefs.get("AdvertiseRoutes") or []
        if (prefs.get("ExitNodeID") or prefs.get("ExitNodeIP")) and "0.0.0.0/0" in routes and "::/0" in routes:
            raise Refused("Cannot advertise an exit node and use an exit node at the same time.")
        self.prefs = prefs
        self.sync()

    def complete_login(self):
        self.reset({"state": "running", "deny_writes": self.deny_writes, "chunked": self.chunked})

    def log_out(self):
        """Logs out as tailscaled does: it deletes the profile and switches to an
        empty one, so every pref, the operator too, goes back to its default.
        The client, as the operator, then may no longer write. The request log
        stays."""
        requests = self.requests
        self.reset({"state": "needs-login", "deny_writes": True, "chunked": self.chunked})
        self.requests = requests
        self.prefs = new_profile_prefs(self.base_prefs)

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
        self.sync()

    def restart(self):
        """Restarts as tailscaled does when it kept no network map on disk:
        without one until the control server sends one, so when its prefs say
        it logged out, it waits for a login instead, even if it still holds
        one. Its new control client has the login its prefs hold."""
        self.control_client_keyless = False
        if self.prefs.get("LoggedOut"):
            self.state = "needs-login"
            self.status["BackendState"] = BACKEND_STATES[self.state]
            self.status["Self"]["TailscaleIPs"] = None
            self.status["Peer"] = None


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "fake-tailscaled"
    daemon = None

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
        body = self.rfile.read(length) if length > 0 else b""
        url = urlsplit(self.path)
        if url.path.startswith("/fake/"):
            self.control(method, url, body)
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
                    "body": body.decode("utf-8", "replace"),
                }
            )
            # tailscaled refuses requests a web page could have made.
            if (
                self.headers.get("Host", "") not in ("", LOCALAPI_HOST)
                or self.headers.get("Origin")
                or self.headers.get("Referer")
            ):
                self.send_text(403, "invalid localapi request\n")
                return
            self.localapi(method, url.path, body)

    def localapi(self, method, path, body):
        d = self.daemon
        if method == "GET" and path == "/localapi/v0/status":
            if d.broken_status:
                self.send_bytes(200, "application/json", b'{"BackendState": "Runn')
                return
            self.send_json(200, d.status, chunked=d.chunked)
        elif method == "GET" and path == "/localapi/v0/prefs":
            if d.broken_prefs:
                self.send_json(500, {"error": "prefs unavailable"})
                return
            self.send_json(200, d.prefs)
        elif method == "PATCH" and path == "/localapi/v0/prefs":
            if d.deny_writes:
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
            except Refused as e:
                # tailscaled answers a refused edit with {"Error": ...}, a body it can't decode with text.
                self.send_json(400, {"Error": str(e)})
                return
            self.send_json(200, d.prefs)
        elif method == "POST" and path == "/localapi/v0/login-interactive":
            if d.deny_writes:
                self.send_text(403, "login access denied\n")
                return
            if d.state == "needs-login":
                d.status["AuthURL"] = AUTH_URL
            self.send_no_content()
        elif method == "POST" and path == "/localapi/v0/logout":
            if d.deny_writes:
                self.send_text(403, "logout access denied\n")
                return
            if not d.prefs.get("Config"):  # no login: nothing to do
                self.send_no_content()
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
        else:
            self.send_text(404, "not found\n")

    def control(self, method, url, body):
        d = self.daemon
        query = parse_qs(url.query)
        if method == "POST" and url.path == "/fake/scenario":
            with d.lock:
                try:
                    d.reset(json.loads(body or b"{}"))
                except (ValueError, TypeError) as e:
                    self.send_text(400, "%s\n" % e)
                    return
            self.send_json(200, {})
        elif method == "GET" and url.path == "/fake/requests":
            with d.lock:
                self.send_json(200, d.requests)
        elif method == "POST" and url.path == "/fake/complete-login":
            with d.lock:
                d.complete_login()
            self.send_json(200, {})
        elif method == "POST" and url.path == "/fake/restart":
            with d.lock:
                d.restart()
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
        elif url.path == "/fake/json-error":
            self.send_json(500, {"error": "something broke"})
        else:
            self.send_text(404, "no such control\n")

    def send_bytes(self, code, content_type, data, chunked=False):
        self.send_response(code)
        self.send_header("Content-Type", content_type)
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


class TCPServer(QuietDisconnects, socketserver.ThreadingMixIn, socketserver.TCPServer):
    daemon_threads = True
    allow_reuse_address = True


class TCP6Server(TCPServer):
    address_family = socket.AF_INET6


class UnixServer(QuietDisconnects, socketserver.ThreadingMixIn, socketserver.UnixStreamServer):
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
    server.shutdown()
    server.server_close()
    if where.startswith("unix:"):
        os.unlink(where[len("unix:") :])
    return 0


if __name__ == "__main__":
    sys.exit(main())
