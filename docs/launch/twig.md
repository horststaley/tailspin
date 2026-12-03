# This Week in GNOME: notes for Tailspin's entry

For the owner. These are the facts and screenshots for a This Week in GNOME (TWIG) entry, not the
entry itself: TWIG asks that its messages not be written by an LLM, so the paragraph is yours to
write.

## What TWIG asks

From [TWIG's submission page](https://thisweek.gnome.org/about), as read on 2026-12-02:

- Join the `#thisweek:gnome.org` Matrix room, ping "TWIG-Bot" and write a short message on what
  you've been working on; the bot saves it. A new issue comes out each Friday with what was saved.
- Matrix is required: the bot takes images as Matrix images, attached to the message, and you can
  edit the message afterwards in your Matrix client.
- The entry carries your Matrix display name; `/myroomnick <Name>` in the room changes it for TWIG
  alone.
- The update must be relevant to GNOME or related projects.
- **The project must be published on an established platform, Flathub for an app.** So Tailspin's
  entry waits for its Flathub listing.
- **"Don't use an LLM to generate your message."** Short is fine: "less is often more".

An app's entry appears under Third Party Projects, as "`<your name>` announces", then your message,
then its images; recent ones are a few sentences, often with a version, what the app is, what's
new, and the Flathub link.

## Screenshots

Attach two or three, from `docs/images` at v0.3.0. TWIG's pages are light, so the light ones:

1. `docs/images/main-window-light.png`: the window, this device beside the tailnet's exit nodes,
   services and devices.
2. `docs/images/people-light.png`: the devices by the person who owns each, new in 0.3.0.
3. `docs/images/mini-window-light.png`: the mini window. Or `docs/images/exit-nodes-light.png`, the
   exit nodes with Automatic and the recommended one.

## Facts to draw on

All true at main as of d62aef8:

- Tailspin 0.3.0 is its first public release: a desktop app for Tailscale on Linux, written in C
  with GTK 4 and libadwaita, talking to `tailscaled` through its local API.
- What fits a GNOME audience: libadwaita throughout; GNOME's Activities search finds the tailnet's
  devices and services, and starts Tailspin in the background to answer, though in the Flatpak,
  as for every app, it's off until turned on in GNOME's Settings, under Search; a mini window; Taildrop,
  Serve and Funnel, Taildrive (opened in Files through GVfs) and Tailscale SSH; notifications
  through the desktop's portal in the Flatpak.
- New in 0.3.0: the devices grouped by the person who owns each, groups collapsible.
- The tray icon needs GNOME's AppIndicator extension, which Ubuntu turns on.
- Repo: https://github.com/horststaley/tailspin. Flathub: https://flathub.org/apps/io.github.horststaley.Tailspin,
  once listed.

## Lines the entry must carry

Say these in your own words, one sentence each:

- It's unofficial: not made by or affiliated with Tailscale. Tailscale is a registered trademark of
  Tailscale Inc.
- It was built with AI assistance, by Claude working through an agent loop, and its changes were
  reviewed by AI reviewers.

If you mention formal verification, say no more than the README does: parts of Tailspin's C code are
formally verified by Aristotle, Harmonic's formal verification agent, with machine-checked proofs.
