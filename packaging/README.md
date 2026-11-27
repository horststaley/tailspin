# Packaging Tailspin

The recipes for Tailspin's packages, which CI builds and tests. None is published yet: each can
be once the repository is public, as until then nothing outside it can download Tailspin's source.

## The AUR

[`aur/tailspin-gtk`](aur/tailspin-gtk) holds the PKGBUILD and `.SRCINFO` of the AUR's
`tailspin-gtk`, which builds a release from its tag's tarball, and
[`aur/tailspin-gtk-git`](aur/tailspin-gtk-git) those of `tailspin-gtk-git`, which builds `main` as
it is. Each folder holds what its package's AUR repository holds, but a license. The package is
named `tailspin-gtk`, as Arch's own `tailspin` is a log file highlighter, whose files, `tspin`'s,
are none of Tailspin's; the program is still `tailspin`.

Both run `make`, `make check` and `make install`, with `PREFIX=/usr` each time, as Tailspin is built
to read its translations from under it, and install `LICENSE`. They depend on the libraries Tailspin
links, on `hicolor-icon-theme`, whose folders its icons go in, and on `tailscale`, as Tailspin does
nothing without its `tailscaled`. They suggest what some parts of Tailspin need: `openssh`, to open
a terminal over Tailscale SSH, and `xdg-terminal-exec`, to open it in the terminal you prefer;
`gvfs-dnssd`, which has GVfs's WebDAV support, to open the folders other devices share through
Taildrive; `networkmanager`, to turn the exit node on or off by the network the computer joins; and
`gnome-shell-extension-appindicator`, for the tray icon on GNOME. `tailspin-gtk-git`'s version is
the Makefile's `VERSION`, then the count of `main`'s commits, which only grows, and the last one's
hash, as in `0.1.0.r53.g21b7e7b`.

CI's AUR packages job builds both in Arch Linux's container, with a clean chroot's packages alone,
`base-devel` and the packages' dependencies, and `iproute2`, whose `ip` brings loopback up, and no
network but loopback: `tailspin-gtk` from a tarball of the checkout, made as GitHub makes a tag's,
running its `check()`, and `tailspin-gtk-git` from a clone of the checkout. It checks that
`tailspin-gtk`'s `pkgver` is the Makefile's `VERSION`, that each `.SRCINFO` is what `makepkg
--printsrcinfo` makes of its PKGBUILD, and the PKGBUILDs and the packages with namcap, every error
and warning failing but one: that `tailscale` may not be needed, as namcap can't see Tailspin reach
`tailscaled` through its socket. Then it checks what `tailspin-gtk` holds, installs it beside Arch's
`tailspin`, with which it must share no file, then `tailspin-gtk-git` in its place.

### At each release

1. The release's pull request, which sets the Makefile's `VERSION`, sets `tailspin-gtk`'s `pkgver`
   to it too, and `pkgrel` to 1, and its `sha256sums` back to zeros, which the comment above them
   says aren't filled in yet; and it makes `.SRCINFO` again, beside the PKGBUILD, with
   `makepkg --printsrcinfo >.SRCINFO`, or, without Arch Linux, by changing its `pkgver`, `pkgrel`,
   `source` and `sha256sums` lines as the PKGBUILD's changed. CI fails while `pkgver` and `VERSION`
   differ, or `.SRCINFO` and the PKGBUILD.
2. Once the release's tag, `v` and the version, as in `v0.1.0`, is pushed, GitHub serves its
   tarball, the PKGBUILD's `source`. Download it beside the PKGBUILD, under the name `makepkg` gives
   it, so that `makepkg` takes it rather than download it again, and print its SHA-256, which the
   `&&` keeps from printing after a download that failed, with `v` set to the release's version:

   ```sh
   v=0.1.0
   curl -fsSLo "tailspin-gtk-$v.tar.gz" "https://github.com/horststaley/tailspin/archive/refs/tags/v$v.tar.gz" && sha256sum "tailspin-gtk-$v.tar.gz"
   ```

   While the repository is private, the tarball downloads only signed in to GitHub: download it
   from the tag's page, under Tags, and save it there under that name. On Arch Linux, `updpkgsums`,
   from `pacman-contrib`, downloads it and writes its SHA-256 in. The SHA-256 takes the zeros'
   place, in the PKGBUILD and in `.SRCINFO`; the comment above them stays, true at each release.
3. Beside the PKGBUILD, `makepkg --verifysource` checks the tarball's SHA-256, and
   `makepkg --syncdeps --install` builds the package and installs it; what they leave there, git
   ignores. Commit the PKGBUILD and the `.SRCINFO` in a pull request.

`tailspin-gtk-git` needs nothing at a release: `makepkg` works out its version as it builds, and the
AUR asks that a VCS package's PKGBUILD change only for more than that.

### Publishing

Publishing takes an account on https://aur.archlinux.org, with an SSH key's public half in its My
Account page, and its private half named for the AUR in `~/.ssh/config`:

```
Host aur.archlinux.org
  IdentityFile ~/.ssh/aur
  User aur
```

The AUR asks each package's repository for a license of its own files: they're the MIT License's,
as the rest of Tailspin is, so `LICENSE` goes in too, unless you'd rather give them another, such
as the 0BSD License, which the AUR encourages and Arch's own packages use.

Then, from the top of this repository, publish `tailspin-gtk`, and the same way `tailspin-gtk-git`:

```sh
git -c init.defaultBranch=master clone ssh://aur@aur.archlinux.org/tailspin-gtk.git ../tailspin-gtk
cp packaging/aur/tailspin-gtk/PKGBUILD packaging/aur/tailspin-gtk/.SRCINFO LICENSE ../tailspin-gtk/
cd ../tailspin-gtk
git add PKGBUILD .SRCINFO LICENSE
git commit -m 'tailspin-gtk 0.1.0'
git push
```

The first push makes the package. At each release, copy the PKGBUILD and the `.SRCINFO` into the
same clone again, then commit and push them; `tailspin-gtk-git` is pushed again only as its
PKGBUILD changes for more than its `pkgver`. Once `tailspin-gtk` is published, switch on the
README's From the AUR section: take away the note above it, and the comment's marks around it, and
the AUR from the packages it says are coming.
