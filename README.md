# Tailspin

Tailspin is an unofficial graphical interface for the Tailscale daemon, `tailscaled`, on
Linux. It is written in C with GTK 4 and libadwaita, and talks to `tailscaled` through its
local API: the Unix socket the `tailscale` command uses.

Tailspin is not made by or affiliated with Tailscale.

## What it does

- Shows whether Tailscale is connected, and connects or disconnects it with a switch.
- Lists this device and the other devices of the tailnet, grouped into exit nodes, online
  devices and offline devices.
- Shows each device's Tailscale addresses, with buttons to copy them. For the other devices
  it also shows their operating system, owner, connection, traffic, when they were last seen,
  and the subnet routes they serve; for this device, the subnet routes it offers and whether
  they are approved.
- Chooses an exit node or stops using one, and offers this device as an exit node.
- Turns local network access while using an exit node, subnet routes and the tailnet's DNS
  settings on or off for this device.
- Opens the login page in your browser when this device needs to log in.
- Shows the warnings `tailscaled` reports.

## Requirements

- A C compiler, `make` and `pkg-config`.
- GTK 4.14 or newer and libadwaita 1.5 or newer, with their development files. On Debian
  and Ubuntu: `sudo apt install libgtk-4-dev libadwaita-1-dev`.
- Python 3, for the tests only.

## Build

```sh
make
```

This builds `./tailspin`.

## Test

```sh
make check
```

This builds everything, then runs unit tests of the core and tests that drive the core and
its GLib client against `tests/fake_tailscaled.py`, a fake of `tailscaled`'s local API. The
tests never talk to a real `tailscaled`. They are built with AddressSanitizer and
UndefinedBehaviorSanitizer.

## Run

```sh
./tailspin
```

Any user can see the status. Connecting, disconnecting and changing settings need root or
Tailscale's operator. To make your user the operator, run this once:

```sh
sudo tailscale set --operator=$USER
```

Tailspin talks to `/var/run/tailscale/tailscaled.sock` unless you pass `--socket` or set
`TAILSPIN_SOCKET` to another address: an absolute socket path, `unix:PATH`, or `tcp:IP:PORT`
with a numeric IP (`[::1]` for IPv6). A `tcp:` address reaches a local API over TCP; the tests
use that to reach the fake. Given an address
either way, Tailspin runs as a separate instance, so it never hands over to a Tailspin that
is already running and may be talking to another daemon.

## Layout

- `src/core/`: the local API client, JSON and HTTP parsing, and the models, in plain C
  without GTK.
- `src/ui/`: the GTK 4 and libadwaita interface.
- `tests/`: the unit and integration tests, and the fake `tailscaled` they use.
