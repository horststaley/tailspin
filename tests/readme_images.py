#!/usr/bin/env python3
"""Saves the pictures README.md shows, against the fake tailscaled.

Run as `readme_images.py TAILSPIN FOLDER POLICY` with an X display, as `make
readme-images` does under Xvfb, TAILSPIN being the tests' build, which reads
the administrator's policy at POLICY. It runs the states of screenshots.py that
show the README's pages, with its checks, the window at the size it opens at,
900 by 640, and its fake tailnet as people's look: the device and the service
named to test escaping get plain names, in the same places in their lists, and
the devices' times are as of a fixed date, so that "6 days ago" would read the
same whenever the pictures are made, should one of them show it. It runs them
in libadwaita's light style, then in its dark one, and writes each page the
README shows as FOLDER/NAME-light.png and FOLDER/NAME-dark.png, compressed
again as tightly as zlib can, its pixels the same, and removes the folder's
other PNG files. It fails if Tailspin fails as screenshots.py has it, or if a
picture is over 150 KiB. CI checks that the pictures committed are the ones it
makes.
"""

import json
import os
import struct
import sys
import tempfile
import zlib

import screenshots

# The README's pictures, by name, and the pages they are, as Tailspin names them.
PICTURES = [
    ("main-window", "connected"),
    ("mini-window", "mini"),
    ("exit-nodes", "automatic"),
    ("mullvad", "mullvad-in-use"),
    ("services", "services"),
    ("pins", "pinned"),
    ("people", "groups"),
    ("ping", "ping"),
    ("traffic", "traffic"),
    ("send-files", "send-to"),
    ("accounts", "menu"),
    ("tray-menu", "tray-menu"),
    ("notifications", "notifications"),
    ("admin-policy", "policy-locked-menu"),
    ("relayed", "connection"),
    ("web-sharing", "sharing"),
    ("file-sharing", "file-sharing"),
    ("ssh", "ssh"),
]

FIXTURES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fixtures")
# The window at the size it opens at, as the window has it.
HEIGHT = "--screenshot-height=640"
# libadwaita's styles, as ADW_DEBUG_COLOR_SCHEME names them, whatever the desktop prefers.
STYLES = [("light", "prefer-light"), ("dark", "prefer-dark")]
LIMIT = 150 * 1024


def tidy():
    """What the README's scenarios add to the fake's: the plain names, and the times' date."""
    with open(os.path.join(FIXTURES, "services.json"), encoding="utf-8") as f:
        services = json.load(f)
    services["svc:wiki"]["DisplayName"] = "Wiki"
    return {"host_names": {"nCafe7CNTRL": "gaming-pc"}, "services": services, "as_of": "2026-11-21T12:00:00Z"}


def tidied(setup):
    """The requests that put the fake in a state, its scenario's with the README's tidier tailnet."""
    requests = []
    for method, path, body in setup:
        if path == "/fake/scenario":
            body = json.dumps(dict(json.loads(body), **tidy()))
        requests.append((method, path, body))
    return requests


# As screenshots.py's STATES: with one of Mullvad's exit nodes in use; connected, with a ping, after
# it, as each run saves all of its state's pages, and the README shows those with the tailnet's own
# exit node in use; with the administrator's policy that locks what the pages show, but the exit
# node; the devices of several people by person; and a device's connection, relayed, as this device
# is behind a hard NAT.
STATES = [
    (tidied(screenshots.MULLVAD_IN_USE), [HEIGHT], ["mullvad-in-use"], set()),
    (
        tidied(screenshots.CONNECTED),
        ["--screenshot-ping", HEIGHT],
        ["connected", "mini", "automatic", "services", "sharing", "file-sharing", "ssh", "pinned",
         "ping", "traffic", "send-to", "menu", "tray-menu", "notifications"],
        {screenshots.PING},
    ),
    (
        tidied(screenshots.CONNECTED),
        ["--screenshot-policy=policy-locked", HEIGHT],
        ["policy-locked-menu"],
        set(),
        screenshots.POLICY_LOCKED,
    ),
    (tidied(screenshots.PEOPLE), ["--screenshot-groups=groups", HEIGHT], ["groups"], set()),
    (
        tidied(screenshots.HARD_NAT),
        [screenshots.NETCHECK, "--screenshot-connection=connection", HEIGHT],
        ["connection"],
        {screenshots.PING},
    ),
]


def chunk(kind, body):
    """A PNG chunk."""
    return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))


def optimise(source, destination):
    """Writes the PNG file at source to destination with the same pixels, its image data compressed
    again as tightly as zlib can, without the chunks a picture can do without; returns its size."""
    with open(source, "rb") as f:
        data = f.read()
    if data[:8] != screenshots.PNG_SIGNATURE:
        raise ValueError("%s isn't a PNG file" % source)
    kept, image = [], []
    i = 8
    while i + 8 <= len(data):
        (length,) = struct.unpack(">I", data[i : i + 4])
        kind, body = data[i + 4 : i + 8], data[i + 8 : i + 8 + length]
        i += 12 + length
        if kind == b"IDAT":
            image.append(body)
        elif kind in (b"IHDR", b"PLTE", b"tRNS"):
            kept.append(chunk(kind, body))
        elif kind == b"IEND":
            break
    png = b"".join([screenshots.PNG_SIGNATURE] + kept +
                   [chunk(b"IDAT", zlib.compress(zlib.decompress(b"".join(image)), 9)), chunk(b"IEND", b"")])
    with open(destination, "wb") as f:
        f.write(png)
    return len(png)


def main():
    if len(sys.argv) != 4:
        sys.exit("usage: readme_images.py TAILSPIN FOLDER POLICY")
    tailspin, folder, policy = sys.argv[1], sys.argv[2], sys.argv[3]
    sys.stdout.reconfigure(line_buffering=True)  # keep stdout in step with stderr in logs
    os.makedirs(folder, exist_ok=True)

    problems = []
    with tempfile.TemporaryDirectory(prefix="tailspin-readme-") as pages:
        for style, scheme in STYLES:
            saved = os.path.join(pages, style)
            os.makedirs(saved)
            found = screenshots.run_states(tailspin, saved, policy, STATES, {"ADW_DEBUG_COLOR_SCHEME": scheme})
            problems += ["in the %s style, %s" % (style, problem) for problem in found]
            if found:
                continue
            for name, page in PICTURES:
                path = os.path.join(folder, "%s-%s.png" % (name, style))
                size = optimise(os.path.join(saved, page + ".png"), path)
                print(path)
                if size > LIMIT:
                    problems.append("%s is %d KiB, over %d KiB" % (path, (size + 1023) // 1024, LIMIT // 1024))

    if not problems:
        # Pictures the README no longer shows go, so that a folder that has them isn't up to date.
        made = {"%s-%s.png" % (name, style) for name, _ in PICTURES for style, _ in STYLES}
        for name in sorted(os.listdir(folder)):
            if name.endswith(".png") and name not in made:
                os.remove(os.path.join(folder, name))
                print("removed " + os.path.join(folder, name))

    for problem in problems:
        print("readme_images: " + problem, file=sys.stderr)
    if problems:
        return 1
    print("readme_images: saved %d pictures in %s" % (2 * len(PICTURES), folder))
    return 0


if __name__ == "__main__":
    sys.exit(main())
