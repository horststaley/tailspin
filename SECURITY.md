# Security policy

## Reporting a vulnerability

Please report a vulnerability in Tailspin privately, through GitHub's private vulnerability
reporting: on this repository's **Security** tab, choose **Report a vulnerability**. Please don't
open a public issue, discussion or pull request about it.

A report helps most when it says:

- the version of Tailspin, or the commit, and how it was installed: from source, or which package;
- the versions of Tailscale and of the Linux distribution it ran on;
- what an attacker can do, and from where: another user on the computer, a device on the tailnet,
  the network, or a file or link someone opens;
- the steps to reproduce it, or a proof of concept.

Your report is acknowledged and looked into, and you're kept updated in its private advisory. Once a
fix is released in a new version, the advisory is published, crediting you unless you'd rather not
be. Tailspin is maintained in spare time, so this is best effort, with no set response times.

## Supported versions

Only the latest release is supported: a fix comes in a new release, and older releases don't get
one. Please check that a vulnerability is still there in the latest release, or on `main`, before
you report it.

## Scope

In scope: Tailspin's own code, and its packaging in this repository: the Makefile's install, the AUR
packages and the Flatpak manifest.

Out of scope: these projects' own code, which they take reports for themselves.

- Tailscale, `tailscaled` and the `tailscale` command:
  [Tailscale's security page](https://tailscale.com/security).
- GLib: [GLib's security policy](https://gitlab.gnome.org/GNOME/glib/-/blob/main/SECURITY.md).
- GTK and libadwaita: [GNOME's security page](https://security.gnome.org/).

If you aren't sure which project a vulnerability is in, report it here.

## Formal verification

Parts of Tailspin's C code are formally verified: [Verification](docs/verification.md) records, as
far as each run's report says, what it was asked to prove, of which code, what was proved, refuted
or left unresolved, and under which assumptions. A proof covers only what its run states, for the code at
its commit, so it doesn't rule out vulnerabilities, there or elsewhere in Tailspin: please report
what you find in the verified code too.
