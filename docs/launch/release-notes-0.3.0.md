<!--
For the owner, not part of the release notes: the text below the line is for GitHub's release of
the tag v0.3.0, titled "Tailspin 0.3.0".

Before publishing:
- The From the AUR section assumes tailspin-gtk is published on the AUR. Until it is, leave that
  section out, or publish the package first, as packaging/README.md's Publishing says.
- The From Flathub line says Tailspin isn't listed there yet. Once it is, swap in the README's From
  Flathub section.
- Every claim here is true at main as of d62aef8. If the README's Why Tailspin list or its
  verification paragraph changes before you publish, as CDT-81 will change it, copy the new text in
  its place.
-->

---

Tailspin is a desktop app for Tailscale on Linux: your devices, exit nodes and files, a click away.
It talks to the Tailscale daemon, `tailscaled`, through its local API, the socket the `tailscale`
command uses, and is written in C with GTK 4 and libadwaita. This is its first public release.

Tailspin is unofficial: it is not made by or affiliated with Tailscale. Tailscale is a registered
trademark of Tailscale Inc.

Tailspin was built with AI assistance, by Claude working through an agent loop, and its changes
were reviewed by AI reviewers.

![Tailspin's window: this device's addresses and settings, beside the tailnet's exit nodes, services and devices](https://raw.githubusercontent.com/horststaley/tailspin/v0.3.0/docs/images/main-window-light.png)

## What it does

- **A window for your tailnet:** this device's addresses and settings, beside the tailnet's exit
  nodes, services and devices, with a search that finds devices, services and their ports.
- **Devices by person:** the tailnet's devices grouped by the person who owns each, yours first,
  then the tagged devices; collapse a group to keep a long list short. New in 0.3.0.
- **Exit nodes:** choose one, or have Tailscale choose it itself with Automatic; the one it
  recommends sits right under Automatic. Mullvad's exit nodes are listed by country and city.
- **Exit node by network:** the exit node turns on as the computer joins a Wi-Fi network or a wired
  connection you don't trust, and off as it joins one you trust.
- **A mini window** with the connection's switch, this device's address, the exit node and the
  account, and a **tray icon** whose menu connects, turns the exit node on or off, and copies this
  device's address.
- **Ping and why relayed:** each ping reply's time, and whether it came directly, through a peer
  relay or through a DERP server; when a connection is relayed, the likely reason and what to try.
- **Send Files** with Taildrop, **Web Sharing** through Serve and Funnel, **File Sharing** through
  Taildrive, and **SSH**, which opens a terminal on a device that runs Tailscale SSH.
- **Accounts:** switch between your Tailscale accounts; while logged out, change the control
  server, such as to a Headscale server.
- **Notifications** when this device must log in again, when files come, and when a device you
  watch comes online, goes offline or is relayed.
- **GNOME's search** finds your tailnet's devices and services, and **scripting** through D-Bus,
  the command line and the launcher's menu.
- **An administrator's policy** that locks or hides parts of Tailspin for every user.

[Using Tailspin](https://github.com/horststaley/tailspin/blob/v0.3.0/docs/usage.md) has all it
does, and how.

## Why Tailspin

Tailscale's own tools for Linux are its command line, its web interface and a tray menu, in beta.
[Trayscale](https://github.com/DeedleFake/trayscale), which inspired Tailspin, is a GTK app for it
too. Tailspin does these, which neither Trayscale 0.21.0 nor Tailscale 1.104.7's tray menu and web
interface do, as of November 2026:

- **Formal verification:** [Aristotle](https://aristotle.harmonic.fun)'s machine-checked proofs
  show, among other things, that Tailspin's HTTP and STUN parsers, and its JSON tokenizer, have no
  undefined behaviour, such as a read outside their input, whatever `tailscaled` or the network
  sends; that its tray menu has no undefined behaviour either, whatever it's sent over D-Bus, and
  that a click runs at most one action, the clicked item's; and that connecting, disconnecting,
  switching accounts and changing the exit node run one at a time, in the order asked. A proof
  holds on x86-64 Linux, under its run's assumptions, and doesn't show that the code terminates,
  nor cover GTK's, GLib's and other libraries' own code, nor code changed since the run:
  [Verification](https://github.com/horststaley/tailspin/blob/v0.3.0/docs/verification.md) has
  the details.
- **Ping with its path:** each reply's time, and whether it came directly, through a peer relay, or
  through a DERP server, and which.
- **Tailscale Services:** the services this device can reach, with their addresses, ports and the
  device that hosts them.
- **Pins:** devices, exit nodes and services pinned to the top of their lists, for each account.
- **A mini window,** in place of the full one.
- **Automatic exit node:** Tailscale chooses the exit node itself, and moves to another as
  conditions change.
- **Exit node by network:** the exit node turns on as the computer joins a Wi-Fi network or a
  wired connection you don't trust, and off as it joins one you trust.
- **An administrator's policy** that locks or hides parts of Tailspin for every user, and shows what
  `tailscaled`'s own system policy enforces.
- **Scripting:** connect, disconnect, choose an exit node or switch accounts through D-Bus; and
  connect, disconnect or turn the exit node back on from the launcher's menu, through the desktop
  file's actions.
- **A notification that says this device must log in again,** as when its key expires.
- **Search** for services and their ports, besides devices.

## Install

### From the AUR

On Arch Linux, and the distributions built on it, install `tailspin-gtk` from the AUR, with an AUR
helper, as in `yay -S tailspin-gtk`, or with `makepkg`:

```sh
git clone https://aur.archlinux.org/tailspin-gtk.git
cd tailspin-gtk
makepkg --syncdeps --install
```

It installs Tailscale too: start its daemon with `sudo systemctl enable --now tailscaled`. The
package is named `tailspin-gtk`, as Arch's own `tailspin` is a log file highlighter; the command is
still `tailspin`.

### From Flathub

Not listed yet: the README will say when it is.

### From source

It needs a C compiler, `make`, `pkg-config`, gettext and AppStream, and GTK 4.14 or newer and
libadwaita 1.5 or newer, with their development files. On Debian and Ubuntu:

```sh
sudo apt install git build-essential pkg-config gettext appstream libgtk-4-dev libadwaita-1-dev
git clone --branch v0.3.0 https://github.com/horststaley/tailspin.git
cd tailspin
make
sudo make install
```

`make check` runs the tests, and `sudo make uninstall` removes what `make install` installed.
[The README](https://github.com/horststaley/tailspin/blob/v0.3.0/README.md#install) has the rest,
such as installing for your user alone.

### Then

Tailspin needs Tailscale installed, as [Tailscale's own instructions](https://tailscale.com/download/linux)
say, and `tailscaled` running. To connect, disconnect and change settings without root, make your
user Tailscale's operator, and again after logging out, as `tailscaled` then resets its settings:

```sh
sudo tailscale set --operator=$USER
```

## What's new in 0.3.0

0.3.0 is the first release published: 0.2.0 was tagged but never published or packaged. It does
what 0.2.0 does, with these changes:

- **Devices by person:** the list groups the tailnet's devices by the person who owns each, in place
  of its Online Devices and Offline Devices: this device's owner first, then the other people by
  name, then the tagged devices. A click on a group's heading collapses it, and each account keeps
  its groups collapsed. The list's search, and GNOME's, find a person's devices by their name too.
- **Command line:** `tailspin` no longer has the `--screenshot` options, which were for Tailspin's
  own tests.

## Known limits

Among them, which [the changelog](https://github.com/horststaley/tailspin/blob/v0.3.0/CHANGELOG.md)
lists in full:

- Some parts need a newer `tailscaled`: File Sharing 1.64, the recommended exit node 1.66,
  Automatic 1.86, and Tailscale Services 1.98.
- The tray icon is a StatusNotifierItem, which KDE's tray shows, and GNOME's only with the
  AppIndicator extension, which Ubuntu turns on.
- An administrator's policy is enforced only where Tailspin is installed on the system, not in a
  Flatpak, whose sandbox its user controls; and a lock holds Tailspin alone, not the `tailscale`
  command.
- Tailspin is in English only.

Tailspin is released under the MIT License.
