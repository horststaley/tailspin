# Scripts and the desktop

Tailspin's window, menus and tray icon connect, disconnect, use exit nodes and switch accounts
through one set of actions, which scripts can run too, through D-Bus or the command line, and so
can the desktop's launcher, through Tailspin's desktop file:

| Action | On D-Bus | On the command line |
| --- | --- | --- |
| Connect to the tailnet | `connect` | `--connect` |
| Disconnect from it | `disconnect` | `--disconnect` |
| Turn the exit node back on, or else the one `tailscaled` recommends, as Use Exit Node does | `use-exit-node` | `--use-exit-node` |
| Use a device as exit node: its name, MagicDNS name, host name or Tailscale address; or `auto:any`, to have `tailscaled` choose it, as Automatic does | `exit-node`, with the device as a string | `--exit-node=DEVICE` |
| Stop using the exit node | `stop-using-exit-node` | `--stop-using-exit-node` |
| Switch to an account: its name, its name and tailnet as the menu lists them, or its ID | `switch-account`, with the account as a string | `--switch-account=ACCOUNT` |

Whoever asks for an action, Tailspin runs on till `tailscaled` has answered it, though its last
window closes meanwhile. If the action fails then, with no window left to say why in, a desktop
notification says it in the window's stead, as `--notify` does, and no window opens for it. That's
for the failures the window would have shown: those of D-Bus, the window's switches and menus, and
the tray's menu. The command line says why for its own actions itself, window or not: a plain
`tailspin --connect` on stderr alone, and one with `--notify`, as the desktop file's actions run
it, in a notification of its own too, so a launcher action that fails gets one notification, not
two.

On the command line, the action goes to the Tailspin running for the same `tailscaled`, which
does it, or, if none is running, the command does it itself, without a window. It prints nothing
once the action is done. When the action can't be done, it says why and exits with status 1:

- `tailscaled` can't be reached, or refuses it;
- you're neither root nor Tailscale's operator: it gives the command that makes you the operator;
- this device isn't logged in, or waits for an admin of its tailnet to approve it, which
  connecting and the exit node need;
- no device goes by that name or address, the one that does offers no exit node, or more than one
  exit node goes by that name: give its MagicDNS name or address;
- for `auto:any`, `tailscaled` is older than 1.86 or recommends no exit node now, or this device
  offers to be an exit node; for `--use-exit-node`, `tailscaled` recommends no exit node that's
  online, and remembers none, or remembers it chose the exit node itself;
- no account goes by that name, or more than one does: add the tailnet, or, for accounts alike in
  that too, give the ID it lists;
- the computer's administrator doesn't allow it: see [An administrator's
  policy](admin-policy.md).

Case doesn't count in names, and a MagicDNS name may end with its dot. `--use-exit-node` turns
back on the exit node turned off last, which `tailscaled` remembers; if it remembers none, it
turns on the one `tailscaled` recommends. An action goes alone, without files to send. With
`--notify`, as the desktop file's actions give it, the command also says why an action failed in
a desktop notification; on a desktop that shows none, the Tailspin running says it in its window
instead.

```sh
tailspin --connect
tailspin --exit-node=exit-amsterdam
tailspin --exit-node=100.100.3.3
tailspin --exit-node=auto:any
tailspin --stop-using-exit-node
tailspin --switch-account='alex@example.com (Work)'
tailspin --connect --notify
```

```console
$ tailspin --exit-node=laptop
tailspin: Couldn't change the exit node: "laptop" doesn't offer an exit node.
```

In a Flatpak, the command is `flatpak run io.github.horststaley.Tailspin`, as in
`flatpak run io.github.horststaley.Tailspin --connect`; its notifications go through the desktop's
notification portal.

On D-Bus, the Tailspin running offers them as its application's actions, which `gapplication`
runs; scripts can activate them with any D-Bus library. While none runs, D-Bus starts one for an
action, as for [GNOME's search](#gnomes-search), once `make install` has installed the D-Bus service
file: it runs in the background, with no window, does the action, and quits 10 seconds after it. A
device or an account goes as a GVariant string, in single quotes:

```sh
gapplication action io.github.horststaley.Tailspin connect
gapplication action io.github.horststaley.Tailspin exit-node "'exit-amsterdam'"
gapplication action io.github.horststaley.Tailspin switch-account "'alex@example.com'"
```

When an action asked for over D-Bus can't be done, the Tailspin running says why in its window,
and asks the desktop to bring the window forward, as for its own menus; with no window open, as in
one D-Bus started, it says why in a desktop notification. It leaves the command line's to the
command line, unless that was asked to notify and the desktop shows no notifications. D-Bus gets no
answer once the action is done, so a script that needs the error, or an exit status, uses the
command line.
`io.github.horststaley.Tailspin` is the ID of the Tailspin that talks to the default socket; one
started with another address has an ID of its own, ending in `.Socket_` and a checksum, which
`busctl --user list | grep Tailspin` shows. The command line, given the same `--socket`, finds
it.

`data/io.github.horststaley.Tailspin.desktop` puts Connect, Disconnect and Use Exit Node in the
menu the desktop's launcher shows for Tailspin, as GNOME's dash and KDE's application launcher
do. Each runs the command line with `--notify`, so it goes to the Tailspin running, if one is,
and a failure shows in a notification, or, on a desktop that shows none, in that Tailspin's
window. `make install` installs the desktop file where the desktop finds it, and `tailspin` in a
folder on your `PATH`, where its actions find it, as [the README's Install](../README.md#install)
says.

## GNOME's search

GNOME Shell asks Tailspin for the results of its Activities search, described in [Using
Tailspin](usage.md), through `org.gnome.Shell.SearchProvider2`, under the name
`io.github.horststaley.Tailspin` at `/io/github/horststaley/Tailspin/SearchProvider`, as the search
provider's file `make install` installs says; while no Tailspin owns the name, D-Bus starts one with
`tailspin --gapplication-service`, as the D-Bus service file says, which talks to the default
socket, whose Tailspin that name is, whatever `TAILSPIN_SOCKET` says. A result's ID is `device:`
and a device's stable ID, `device:` alone for this device, or `service:` and a service's name, as
`svc:web`; `copy:` before one of those is its Copy Address, which GNOME Shell copies itself.
