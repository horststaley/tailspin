# Show HN: notes for Tailspin's post

> **Held:** don't post this until CDT-81's verification claim is in the README. Until then the
> README claims that parts of Tailspin's C code are formally verified, not every security-critical
> part, and the post must claim no more: Facts to draw on, below, says how far it can go.

For the owner. These are the facts and an outline for a Show HN post, not the post itself: Hacker
News asks that posts not be generated text, so its words are yours to write.

## What Hacker News asks

From the [Show HN guidelines](https://news.ycombinator.com/showhn.html) and the
[site's guidelines](https://news.ycombinator.com/newsguidelines.html), as read on 2026-12-02:

- The title begins "Show HN:". No uppercase or exclamation marks to make it stand out.
- It must be something you made, that people can try, that you've worked on personally and are
  around to discuss. Make it easy to try, without sign-ups.
- "Don't post quickly-generated one-offs": share something personal and interesting to you, and
  explain how and why.
- "Please don't put generated text in HN posts. Write your text yourself", and don't automate
  posting. For comments, the first one of your own among them: "Don't post generated text or
  AI-edited text", so not an LLM's polish either.
- Don't ask anyone to upvote or comment.

## The submission

- URL: https://github.com/horststaley/tailspin
- Title, one of:
  - Show HN: Tailspin – an unofficial Tailscale desktop app for Linux
  - Show HN: Tailspin, a GTK 4 app for Tailscale on Linux, in C
- A first comment of your own, to start the thread, in your own words. An outline:
  1. What it is, and why you made it: Tailscale's own Linux tools are its command line, its web
     interface and a tray menu, in beta; Trayscale inspired it.
  2. What it does that they don't, from the README's Why Tailspin list, with its "as of"
     versions: Trayscale 0.21.0 and Tailscale 1.104.7's tray menu and web interface, as of
     November 2026.
  3. How it was built: the AI assistance, the AI reviewers, and the formal verification, as below.
  4. How to try it: from source, or from the AUR's `tailspin-gtk` and Flathub once each is
     published: neither is yet, as of d62aef8.
  5. Known limits, from the changelog: the tray icon on GNOME needs the AppIndicator extension; an
     administrator's policy isn't enforced in the Flatpak; English only.

## Facts to draw on

All true at main as of d62aef8:

- Written in C with GTK 4 and libadwaita; it talks to `tailscaled` through its local API, the socket
  the `tailscale` command uses. MIT License. 0.3.0 is its first public release.
- What it does: exit nodes, with Automatic, the recommended one and Mullvad's by city; the exit node
  turned on and off by the network the computer joins; ping with each reply's path, direct, through
  a peer relay or through DERP, and why a connection is relayed; Taildrop, Serve and Funnel,
  Taildrive, Tailscale SSH and Tailscale Services; several accounts and a custom control server;
  GNOME's search; D-Bus scripting; an administrator's policy.
- Formal verification, until CDT-81's claim is in: say no more than the README's verification
  paragraph, its Why Tailspin bullet, which names what the proofs show, among other things, and
  what they don't cover, and links [Verification](https://github.com/horststaley/tailspin/blob/main/docs/verification.md).
  Parts are verified, not every security-critical part.

## Lines the post must carry

Say these in your own words, one sentence each:

- It's unofficial: not made by or affiliated with Tailscale. Tailscale is a registered trademark of
  Tailscale Inc.
- It was built with AI assistance, by Claude working through an agent loop, and its changes were
  reviewed by AI reviewers.

Expect the AI assistance to draw questions, given HN's line on quickly-generated one-offs: the agent
loop, the reviews and the verification are what you'd point to.
