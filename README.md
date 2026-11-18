# Tailspin

Tailspin is an unofficial graphical interface for the Tailscale daemon, `tailscaled`, on
Linux. It is written in C with GTK 4 and libadwaita, and talks to `tailscaled` through its
local API: the Unix socket the `tailscale` command uses.

Tailspin is not made by or affiliated with Tailscale.

## What it does

- Shows whether Tailscale is connected, and connects or disconnects it with a switch.
- Lists this device and the other devices of the tailnet, grouped into exit nodes, online
  devices and offline devices. A search finds devices by name, host name, DNS name or
  Tailscale address, and the Offline Devices section can be hidden.
- Shows each device's DNS name and Tailscale addresses, with buttons to copy them. For the
  other devices it also shows their operating system, owner, connection, traffic, when they
  were last seen, and the subnet routes they serve; for this device, the subnet routes it
  offers and whether they are approved.
- Chooses an exit node or stops using one, and offers this device as an exit node.
- Turns local network access while using an exit node, subnet routes and the tailnet's DNS
  settings on or off for this device.
- Opens the login page in your browser when this device needs to log in, and logs this
  device out after asking.
- Switches between the Tailscale accounts this device is logged in to, and says how to add
  one.
- Opens Tailscale's admin console in your browser, when the tailnet uses Tailscale's own
  control server.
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

This builds everything, then runs unit tests of the core, of the device search, and of the
accounts' menu labels and the commands the dialogs give, and tests that drive the core and its GLib client against
`tests/fake_tailscaled.py`, a fake of `tailscaled`'s local API. The tests never talk to a real `tailscaled`. They are built with
AddressSanitizer and UndefinedBehaviorSanitizer.

```sh
make check-daemon TAILSCALED=unix:PATH
```

This runs a few tests against a real `tailscaled` that listens on the socket `PATH` and has
never logged in, such as a throwaway one started as CI starts it:
`tailscaled --tun=userspace-networking --socket=PATH --statedir=FOLDER --port=0 --no-logs-no-support`.
They only read its state. Never point them at the `tailscaled` your computer uses.

```sh
make screenshots
```

This saves the window's pages as PNG files in `build/screenshots`, against the fake
`tailscaled`: connected, exit nodes, a peer, a search, the main menu, the Add an Account
dialog, the switch to another account, logged out and needs login. It needs an X display. It
runs `./tailspin --socket ADDRESS --screenshot FOLDER`, which saves the pages the window can
show in `FOLDER`, then quits; it only reads `tailscaled`'s state. `--screenshot` needs
`--socket`, so that it never saves your own tailnet's pages by mistake. Connected, the tests
run it again with `--screenshot-switch`, which also switches `tailscaled` to another saved
account, as the main menu does, saves that page, and leaves `tailscaled` on that account:
don't use it on your own.

GitHub Actions runs all three on pull requests and pushes to `main`, with a throwaway
`tailscaled` and Xvfb, and keeps each run's pictures as its `screenshots` artifact.

`VERIFICATION.md` lists what Aristotle, a formal verification agent, is asked to prove about
the core, and what it proved.

## Run

```sh
./tailspin
```

Any user can see the status. Connecting, disconnecting, logging in and out, switching
accounts and changing settings need root or Tailscale's operator, and only they see the
accounts. To make your user the operator, run this once, and again after logging out, since
`tailscaled` then resets its settings, the operator among them:

```sh
sudo tailscale set --operator=$USER
```

Each account keeps its own settings, its operator too. To add an account and stay its
operator, log in to it with this command, which also switches to it; Tailspin's main menu then
lists your accounts and switches between them. For an account added otherwise, run the first
command while it's the current one.

```sh
sudo tailscale login --operator=$USER
```

That logs in to Tailscale's control server. For an account on another one, such as Headscale,
add `--login-server=URL`; the menu's Add an Account dialog does so when the account in use is
on one.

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
