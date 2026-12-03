<p align="center">
  <img src="data/icons/hicolor/scalable/apps/io.github.horststaley.Tailspin.svg" width="128" height="128" alt="">
</p>

<h1 align="center">Tailspin</h1>

<p align="center"><b>Tailscale on the Linux desktop: your devices, exit nodes and files, a click away.</b></p>

<p align="center">
  An unofficial app for the Tailscale daemon, written in C with GTK 4 and libadwaita.<br>
  Tailspin is not made by or affiliated with Tailscale.
</p>

<p align="center">
  Parts of Tailspin's C code are <a href="docs/verification.md">formally verified</a> by
  <a href="https://aristotle.harmonic.fun">Aristotle</a>,<br>
  <a href="https://harmonic.fun">Harmonic</a>'s formal verification agent,
  with machine-checked proofs.
</p>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/main-window-dark.png">
    <img src="docs/images/main-window-light.png" alt="Tailspin's window: this device's addresses and settings, beside the tailnet's exit nodes, services and devices">
  </picture>
</p>

## Features

<table>
  <tr>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/mini-window-dark.png">
        <img src="docs/images/mini-window-light.png" alt="The mini window">
      </picture>
      <p><b>Mini window.</b> The connection's switch, this device's address, the exit node and the account, in a window that fits a corner.</p>
    </td>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/exit-nodes-dark.png">
        <img src="docs/images/exit-nodes-light.png" width="380" alt="The exit nodes, with Automatic first and the recommended one under it">
      </picture>
      <p><b>Exit nodes.</b> Automatic has Tailscale choose the exit node itself; the one it recommends sits right under it, a click from use.</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/mullvad-dark.png">
        <img src="docs/images/mullvad-light.png" width="380" alt="Mullvad's exit nodes by country and city">
      </picture>
      <p><b>Mullvad.</b> Mullvad's exit nodes by country and city: turn a city on to use one of its servers.</p>
    </td>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/services-dark.png">
        <img src="docs/images/services-light.png" width="380" alt="A Tailscale Service's page">
      </picture>
      <p><b>Services.</b> The Tailscale Services this device can reach, with their addresses, their ports and the device that hosts them.</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/pins-dark.png">
        <img src="docs/images/pins-light.png" width="380" alt="A device and an exit node pinned to the top of their lists">
      </picture>
      <p><b>Pins.</b> Pin devices, exit nodes and services to the top of their lists, for each account.</p>
    </td>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/ping-dark.png">
        <img src="docs/images/ping-light.png" width="380" alt="A device's replies to a ping">
      </picture>
      <p><b>Ping and network check.</b> Ping a device to see how each reply came, directly or through a relay, and how fast; check this device's network as <code>tailscale netcheck</code> does.</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/send-files-dark.png">
        <img src="docs/images/send-files-light.png" width="380" alt="Choosing the device to send a file to">
      </picture>
      <p><b>Send Files.</b> Send files and folders with Taildrop, from a device's page, by dropping them on it, or from the command line.</p>
    </td>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/accounts-dark.png">
        <img src="docs/images/accounts-light.png" width="380" alt="The main menu, listing two accounts">
      </picture>
      <p><b>Accounts.</b> Switch between your Tailscale accounts from the main menu, the mini window or the tray.</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/tray-menu-dark.png">
        <img src="docs/images/tray-menu-light.png" width="380" alt="The tray icon's menu">
      </picture>
      <p><b>Tray menu.</b> An icon in the tray shows whether Tailscale is connected, and through an exit node; its menu connects, turns the exit node on or off, and copies this device's address.</p>
    </td>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/notifications-dark.png">
        <img src="docs/images/notifications-light.png" width="380" alt="Notifications of a login needed, of files received, and of a watched device coming online">
      </picture>
      <p><b>Notifications.</b> Hear when another app connects or disconnects this device, when it must log in again, when files come, and when a device you watch comes online, goes offline or is relayed.</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/admin-policy-dark.png">
        <img src="docs/images/admin-policy-light.png" width="380" alt="The main menu, its accounts, admin console and Log Out locked by the computer's administrator">
      </picture>
      <p><b>Admin policy.</b> A computer's administrator can lock or hide exit nodes, accounts, Taildrop and this device's settings for every user.</p>
    </td>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/traffic-dark.png">
        <img src="docs/images/traffic-light.png" width="380" alt="The traffic received from a device and sent to it over the last hour">
      </picture>
      <p><b>Traffic.</b> A device's page graphs the traffic received from it and sent to it over the last hour, and how fast each goes now.</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/relayed-dark.png">
        <img src="docs/images/relayed-light.png" width="380" alt="A device's connection, relayed through DERP, with the likely reason and what to try">
      </picture>
      <p><b>Why relayed.</b> Check whether a device is reached directly or through a relay, and which; when it's relayed, see the likely reason, such as UDP blocked or a hard NAT, and what to try.</p>
    </td>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/web-sharing-dark.png">
        <img src="docs/images/web-sharing-light.png" width="380" alt="The Web Sharing page, listing what this device shares with the tailnet and the internet">
      </picture>
      <p><b>Web Sharing.</b> Share a web server on this device with your tailnet, over HTTPS at its name, or with the internet through Funnel; copy each link, and stop sharing.</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/ssh-dark.png">
        <img src="docs/images/ssh-light.png" width="380" alt="A device's page, with the user to log in as through Tailscale SSH, and Open Terminal">
      </picture>
      <p><b>SSH.</b> Open a terminal on a device that runs Tailscale SSH, from its page, logged in as the user you choose for it.</p>
    </td>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/file-sharing-dark.png">
        <img src="docs/images/file-sharing-light.png" width="380" alt="The File Sharing page, listing the folders this device shares with the tailnet through Taildrive">
      </picture>
      <p><b>File Sharing.</b> Share folders on this device with your tailnet through Taildrive: add one, rename it, or stop sharing it; open the folders other devices share with this one in your file manager.</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/images/people-dark.png">
        <img src="docs/images/people-light.png" width="380" alt="The tailnet's devices by the person who owns each, two of the groups collapsed">
      </picture>
      <p><b>By person.</b> The tailnet's devices by the person who owns each, yours first, then the tagged devices; collapse a group to keep a long list short, and find a person's devices by their name.</p>
    </td>
    <td width="50%" valign="top">
    </td>
  </tr>
</table>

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
  [Verification](docs/verification.md) has the details.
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

<!-- From Flathub, below, waits to be switched on once Tailspin's listing there is live: take this
note away, and the comment's marks around the section, as packaging/README.md says. -->
<!--
### From Flathub

[Get Tailspin on Flathub](https://flathub.org/apps/io.github.horststaley.Tailspin), or:

```sh
flatpak install flathub io.github.horststaley.Tailspin
```

In a Flatpak, Tailspin runs in Flatpak's sandbox, whose permissions its user can change, as
`flatpak override` and Flatseal do, so [an administrator's policy](docs/admin-policy.md) is
enforced only where Tailspin is installed on the system, from source or a distribution's package,
not in the Flatpak. [Tailspin in a Flatpak](docs/flatpak.md) says what it can reach, and what
works differently there.
-->

<!-- From the AUR, below, waits to be switched on once tailspin-gtk is published there: take this
note away, and the comment's marks around the section, as packaging/README.md says. -->
<!--
### From the AUR

On Arch Linux, and the distributions built on it, install the `tailspin-gtk` package from the AUR,
with an AUR helper, as in `yay -S tailspin-gtk`, or with `makepkg`:

```sh
git clone https://aur.archlinux.org/tailspin-gtk.git
cd tailspin-gtk
makepkg --syncdeps --install
```

It installs Tailscale too. Start its daemon, and, to connect, disconnect and change settings
without root, make your user its operator:

```sh
sudo systemctl enable --now tailscaled
sudo tailscale set --operator=$USER
```

The package is named `tailspin-gtk`, as Arch's own `tailspin` is a log file highlighter, which it
doesn't conflict with; the command is still `tailspin`. `tailspin-gtk-git` builds `main` instead.
-->

<!-- From source's heading, below, is switched on with the first package's section above: take this
note away, and the comment's marks around the heading. -->
<!--
### From source
-->

Packages are coming: a Flatpak on Flathub, and a package in the AUR. Until then, build Tailspin
from source. It needs a C compiler, `make`, `pkg-config`, gettext and AppStream, whose rules
translate the metainfo, and GTK 4.14 or newer and libadwaita 1.5 or newer, with their development
files. On Debian and Ubuntu:

```sh
sudo apt install build-essential pkg-config gettext appstream libgtk-4-dev libadwaita-1-dev
make
sudo make install
```

`make` builds `./tailspin`, and `make check` runs the tests. `make install` installs the `tailspin`
command under `/usr/local`, with its translations, the desktop file that puts Tailspin among your
apps, its icons, its AppStream metainfo, for software centres, and the two files
[GNOME's search](#gnomes-search) needs; `sudo make uninstall` removes them. To install it for your
user alone, without `sudo`, give another `PREFIX`, whose `bin` folder is on your `PATH`, and the
same one to `make uninstall`:

```sh
make install PREFIX="$HOME/.local"
```

A package's build installs into a folder of its own with `DESTDIR`, as in
`make install PREFIX=/usr DESTDIR="$pkgdir"`.

To connect, disconnect and change settings without root, make your user Tailscale's operator:

```sh
sudo tailscale set --operator=$USER
```

## GNOME's search

GNOME's Activities search finds your tailnet's devices and services as Tailspin's own search does,
by name, host name, DNS name, address or owner's name, from the second character you type, and
lists each with
its addresses. Choosing one opens its page in Tailspin; the Copy Address under it copies its address,
the IPv4 one, without opening Tailspin. While Tailspin runs, the search finds what it shows, which
follows `tailscaled` as it changes; while it doesn't, the search starts it in the background, with
no window, and it quits 10 seconds after the search's last question, unless you open its window
from the search, choosing a device, a service or Tailspin's own icon beside them.

`make install` puts the two files it needs beside the desktop file, which is in
`PREFIX/share/applications`: the search provider's file, in
`PREFIX/share/gnome-shell/search-providers/io.github.horststaley.Tailspin.search-provider.ini`, which
tells GNOME Shell to ask Tailspin, and the D-Bus service file, in
`PREFIX/share/dbus-1/services/io.github.horststaley.Tailspin.service`, which starts Tailspin for it.
GNOME Shell reads search providers from the system's data folders alone, such as `/usr/local/share`
and `/usr/share`, not from `~/.local/share`, so the search doesn't find your devices with a `PREFIX`
under your home folder. If it doesn't right after an install, log out and in again. GNOME's Settings
turn it off, under Search.

## Documentation

- [Using Tailspin](docs/usage.md): all it does, and how.
- [Scripts and the desktop](docs/scripting.md): its actions, through D-Bus, the command line and
  the desktop file.
- [An administrator's policy](docs/admin-policy.md): what it locks or hides, and how.
- [Tailspin in a Flatpak](docs/flatpak.md): what it reaches there, what works differently, and
  what can't work.
- [Building and testing](docs/testing.md): the build, its install, the tests, the screenshots, the
  Flatpak, and CI.
- [Translating Tailspin](docs/TRANSLATING.md): its translations, and how to make one.
- [Packaging Tailspin](packaging/README.md): the recipes for its packages, the AUR's and the
  Flatpak's, and how to bring them up to date at a release and publish them.
- [Verification](docs/verification.md): what Aristotle, a formal verification agent, is asked to
  prove about Tailspin's code, and the results.
- [Security](SECURITY.md): how to report a vulnerability privately, and what's in scope.
- [Changelog](CHANGELOG.md): what each release brings, and its known limits.

Tailspin is released under the [MIT License](LICENSE).
