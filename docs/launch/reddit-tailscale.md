<!--
For the owner, not part of the post: a text post for r/Tailscale, its title first, then its body,
below the line. Copy the body in Markdown mode.

Before posting:
- Read r/Tailscale's rules in its sidebar: Reddit refuses automated reads, so they weren't checked.
- The AUR steps assume tailspin-gtk is published on the AUR. Until it is, leave them out, or
  publish the package first, as packaging/README.md's Publishing says.
- Once Tailspin is on Flathub, add its line under Install: `flatpak install flathub
  io.github.horststaley.Tailspin`.
- Every claim here is true at main as of d62aef8. If the README's verification paragraph changes
  before you post, as CDT-81 will change it, copy the new text in its place.
-->

**Title:** Tailspin: an unofficial GTK app for Tailscale on the Linux desktop

---

I've released Tailspin 0.3.0, an open-source desktop app for Tailscale on Linux, written in C with
GTK 4 and libadwaita. It talks to `tailscaled` through its local API, the same socket the
`tailscale` command uses, so it works with the Tailscale you already have.

It's unofficial: not made by or affiliated with Tailscale. Tailscale is a registered trademark of
Tailscale Inc.

Tailspin was built with AI assistance, by Claude working through an agent loop, and its changes
were reviewed by AI reviewers. Parts of Tailspin's C code are formally verified by Aristotle,
Harmonic's formal verification agent, with machine-checked proofs. The repo's Verification page
says which parts, and what the proofs do and don't show.

What it does, of what comes up here most:

- **Exit nodes:** pick one, or choose Automatic and let `tailscaled` pick and switch as conditions
  change (1.86+). The recommended one sits right under Automatic. Mullvad's exit nodes are listed by
  country and city.
- **Exit node by network:** mark Wi-Fi networks and wired connections as trusted or not, and the
  exit node turns on as you join an untrusted one and off as you join a trusted one (needs
  NetworkManager).
- **Tray icon** with connect, exit node on/off and copy address. It's a StatusNotifierItem, so on
  GNOME it needs the AppIndicator extension, which Ubuntu turns on.
- **Taildrop:** send files and folders from a device's page, by dropping them on it, or from the
  command line; save incoming files by hand or as they come.
- **Direct or relayed:** ping a device and see whether each reply came directly, through a peer
  relay or through DERP, and which. When a connection is relayed, it shows the likely reason (UDP
  blocked, a hard NAT, no port mapping) and what to try.
- **Multiple accounts:** switch between them from the main menu, the mini window or the tray; while
  logged out, change the control server, such as to a Headscale server.
- **Serve and Funnel, Taildrive and Tailscale SSH:** share a local web server with the tailnet or
  the internet, share folders with the tailnet, and open a terminal on a device that runs Tailscale
  SSH.
- **Tailscale Services** (1.98+), with their addresses, ports and hosting device.
- **Notifications** when this device must log in again, as when its key expires, when files come,
  and when a device you watch comes online, goes offline or gets relayed.
- **Devices grouped by owner**, a mini window, pins, GNOME search integration, D-Bus scripting, and
  an admin policy that can lock parts of it on shared machines.

How it compares with Trayscale and Tailscale's own tray menu is in the README, as of the versions it
names.

**Install**

On Arch, from the AUR: `yay -S tailspin-gtk` (the package is `tailspin-gtk`, as Arch's own
`tailspin` is a log highlighter; the command is still `tailspin`). It pulls in `tailscale` too, so
start its daemon if it isn't running: `sudo systemctl enable --now tailscaled`.

Elsewhere, from source. On Debian and Ubuntu:

    sudo apt install build-essential pkg-config gettext appstream libgtk-4-dev libadwaita-1-dev
    git clone --branch v0.3.0 https://github.com/horststaley/tailspin.git
    cd tailspin
    make
    sudo make install

It needs GTK 4.14 and libadwaita 1.5 or newer. A Flatpak for Flathub is on its way.

To connect, disconnect and change settings without `sudo`, make your user Tailscale's operator:

    sudo tailscale set --operator=$USER

Repo, with screenshots and docs: https://github.com/horststaley/tailspin

Bug reports and feature requests are welcome as GitHub issues.
