# Tailspin's documentation

- [Using Tailspin](usage.md): all it does, and how.
- [Scripts and the desktop](scripting.md): its actions, through D-Bus, the command line and the
  desktop file.
- [An administrator's policy](admin-policy.md): what it locks or hides, and how.
- [Tailspin in a Flatpak](flatpak.md): what it reaches there, what works differently, and what
  can't work.
- [Building and testing](testing.md): the build, its install, the tests, the screenshots, the
  Flatpak, and CI.
- [Translating Tailspin](TRANSLATING.md): its translations, and how to make one.
- [Packaging Tailspin](../packaging/README.md): the recipes for its packages, the AUR's and the
  Flatpak's, and how to bring them up to date at a release and publish them.
- [Verification](verification.md): what Aristotle, a formal verification agent, is asked to prove
  about Tailspin's code, and the results.
- [Changelog](../CHANGELOG.md): what each release brings, and its known limits.

The pictures in [`images`](images) are the ones `README.md` shows, which `make readme-images` makes.
Those in [`screenshots`](screenshots) are the AppStream metainfo's, as GNOME shows the window, which
`make metainfo-screenshots` makes.
