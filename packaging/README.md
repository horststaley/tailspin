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
2. Once the release's tag, `v` and the version, as in `v0.3.1`, is pushed, GitHub serves its
   tarball, the PKGBUILD's `source`. Download it beside the PKGBUILD, under the name `makepkg` gives
   it, so that `makepkg` takes it rather than download it again, and print its SHA-256, which the
   `&&` keeps from printing after a download that failed, with `v` set to the release's version:

   ```sh
   v=0.3.1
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
git commit -m 'tailspin-gtk 0.3.1'
git push
```

The first push makes the package. At each release, copy the PKGBUILD and the `.SRCINFO` into the
same clone again, then commit and push them; `tailspin-gtk-git` is pushed again only as its
PKGBUILD changes for more than its `pkgver`. Once `tailspin-gtk` is published, switch on the
README's From the AUR section: take away the note above it, and the comment's marks around it, and
the AUR from the packages it says are coming, or, if it was the last coming, that sentence and the
"Until then," after it, so that the paragraph starts "Build Tailspin from source". While From
source's heading, after it, is still hidden, switch it on too: take away its note, and the comment's
marks around it. Then say, in these notes' first paragraph, that the AUR's packages are published.

## The Flatpak, for Flathub

- [`flatpak/io.github.horststaley.Tailspin.yml`](flatpak/io.github.horststaley.Tailspin.yml):
  the manifest for Flathub. It builds a release's tarball, the one GitHub makes for its tag, with
  `make install` on GNOME's runtime, 51, and pins the tarball by its sha256, which waits for the
  tag: see [At tagging time](#at-tagging-time).
- [`flatpak/local/io.github.horststaley.Tailspin.yml`](flatpak/local/io.github.horststaley.Tailspin.yml):
  the same manifest, but for its source, the checkout it's in, which CI builds. `make check-flatpak`
  checks that the two are the same up to their sources, and that the release's builds the
  Makefile's `VERSION`.
- [`flatpak/lint-exceptions.json`](flatpak/lint-exceptions.json): the errors of Flathub's linter,
  `flatpak-builder-lint`, that CI lets through, each with why: those that a private repository,
  and a build that doesn't mirror the screenshots as Flathub's does, can't avoid.

[Tailspin in a Flatpak](../docs/flatpak.md) says what the Flatpak can reach, what works
differently there, and what can't work.

### Its permissions

Each of the manifest's `finish-args`, which a comment there justifies too:

| Permission | Why |
| --- | --- |
| `--socket=wayland`, `--socket=fallback-x11`, `--share=ipc` | The window, on Wayland, else on X11, whose shared memory needs IPC. |
| `--device=dri` | GTK draws the window with the GPU; without it, it draws every frame on the CPU. |
| `--filesystem=/run/tailscale:ro` | `tailscaled`'s local API, the socket Tailspin talks to, in `/run/tailscale`, where `/var/run/tailscale` leads. Read-only, as connecting to a socket writes nothing to its folder. Flatpak lets no app ask for `/var/run` itself, which leads to `/run`. |
| `--share=network` | The network check, on this device's page, and in why a device is relayed: STUN requests and plain HTTP to the tailnet's DERP servers, and NAT-PMP, PCP and UPnP to the router. What else Tailspin does with the tailnet goes through `tailscaled`'s socket. |
| `--talk-name=org.kde.StatusNotifierWatcher` | The tray icon, a StatusNotifierItem, which Tailspin registers with the desktop's tray by its D-Bus connection's own name, as the sandbox lets it own no other. |
| `--system-talk-name=org.freedesktop.NetworkManager` | Exit node by network: the Wi-Fi networks and wired connections NetworkManager knows, and the one the computer is on, which Tailspin reads and never changes. |
| `--talk-name=org.freedesktop.FileManager1` | Taildrive's Open in Files: the file manager opens Taildrive's address, `dav://100.100.100.100:8080/TAILNET`, mounting it through GVfs. No portal opens a `dav:` address, as no app claims them, and mounting it from the sandbox would take GVfs's D-Bus names and its folders in the runtime folder, which reach every mount. |

What goes through the desktop's portals, without a permission: notifications, through the
notification portal; the file choosers of Send Files, Save Them as They Come and Add Folder…,
through the file chooser portal, which lends the sandbox the files and folders chosen; files
dropped on a device's page, through the file transfer portal; and the login page and the admin
console, opened in the browser through the OpenURI portal. Tailspin owns no D-Bus name but its
application ID's, and its ID's for another socket, which the sandbox lets it own: GNOME's search,
D-Bus's activation of it for that search, and scripts' actions reach it there.

The manifest asks for no `org.freedesktop.Flatpak`, which `flatpak-spawn --host` needs to start
the computer's terminal for SSH's Open Terminal, and which would let Tailspin run anything outside
the sandbox: in a Flatpak, the SSH group's button is Copy Command, which copies the command for the
user to paste in a terminal.

The manifest asks for no `/etc/tailspin` for the administrator's policy, which can't be had:
Flatpak reserves `/etc`, and only `--filesystem=host-etc` would reach it, exposing the whole of
`/etc`. A Flatpak's user can change its permissions all the same, so a policy can't hold there:
Tailspin enforces it only where it's installed on the system, as [the policy's
page](../docs/admin-policy.md#in-a-flatpak) says.

### Building it

With `flatpak`, `flatpak-builder` and Flathub as a remote, from the checkout:

```sh
flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak-builder --user --install --install-deps-from=flathub --force-clean \
    --state-dir=build/flatpak-builder build/flatpak packaging/flatpak/local/io.github.horststaley.Tailspin.yml
flatpak run io.github.horststaley.Tailspin
```

The checkout's manifest leaves out `build`, `tailspin`, `.git` and `.flatpak-builder`, so that
what a build of the checkout left there isn't built into the Flatpak. Each CI run also keeps the
Flatpak it built as its `flatpak` artifact, a bundle that
`flatpak install --user tailspin.flatpak` installs.

To lint it as CI does, with Flathub's `org.flatpak.Builder`, whose `flatpak-builder-lint` is
Flathub's linter:

```sh
lint() {
    flatpak run --command=flatpak-builder-lint org.flatpak.Builder \
        --exceptions --user-exceptions packaging/flatpak/lint-exceptions.json "$@"
}
lint manifest packaging/flatpak/io.github.horststaley.Tailspin.yml
lint manifest packaging/flatpak/local/io.github.horststaley.Tailspin.yml
lint builddir build/flatpak
```

CI's Flatpak job does that, and more, in Flathub's image for GNOME 51's apps, which
[Building and testing](../docs/testing.md#the-flatpak) describes.

### At tagging time

The release's manifest builds `v$(VERSION)`'s tarball, now v0.3.1's, at
`https://github.com/horststaley/tailspin/archive/refs/tags/v0.3.1.tar.gz`. Until that tag is made,
its `sha256` is the placeholder `NOT-YET-FILLED`, which no download matches. Once the tag is made,
steps 1 and 2 fill it in, the tarball downloading only signed in to GitHub while the repository is
private, as [the AUR's steps](#at-each-release) say; steps 3 and 4 wait for the repository to be
public too, which Flathub's build needs:

1. Download the tarball from that URL, as Flathub's build will, and take its SHA-256:

   ```sh
   curl --fail --location --output tailspin-0.3.1.tar.gz \
       https://github.com/horststaley/tailspin/archive/refs/tags/v0.3.1.tar.gz
   sha256sum tailspin-0.3.1.tar.gz
   ```

2. Put it in the manifest in the placeholder's place, and take out the comment above the source
   that says it isn't filled.
3. Build the release's manifest as Flathub's build does, which mirrors the metainfo's screenshots
   into its repository, in a folder of its own, as it leaves `builddir` and `repo` where it runs,
   and run it:

   ```sh
   flatpak run --command=flathub-build org.flatpak.Builder --install \
       /path/to/tailspin/packaging/flatpak/io.github.horststaley.Tailspin.yml
   flatpak run io.github.horststaley.Tailspin
   ```

4. Lint the manifest and that build with nothing excepted, now that the repository's URLs and
   screenshots can be reached, and check the metainfo's URLs online:

   ```sh
   lint() { flatpak run --command=flatpak-builder-lint org.flatpak.Builder "$@"; }
   lint manifest /path/to/tailspin/packaging/flatpak/io.github.horststaley.Tailspin.yml
   lint repo repo
   lint appstream builddir/files/share/metainfo/io.github.horststaley.Tailspin.metainfo.xml
   ```

   Then take `appid-url-not-reachable` and `appstream-missing-screenshots` out of
   `flatpak/lint-exceptions.json`, which a public repository no longer meets; CI's build, which
   mirrors no screenshots, still needs the other two.

A new version changes the Makefile's `VERSION`, the metainfo's newest `<release>`, and this
manifest's URL, with its `sha256` the placeholder again till the tag, and a comment above the source
that says it isn't filled; `make check-flatpak`, and so CI, fails while the URL names another
version than the Makefile's.

### Submitting it to Flathub

Submitting Tailspin to Flathub, and keeping its listing, are the owner's, and aren't this
repository's. Flathub takes the manifest in a repository of its own, named after the app ID, at
its top level. Its [requirements](https://docs.flathub.org/docs/for-app-authors/requirements)
include a generative AI policy:

- a Flathub manifest must not contain AI-generated or AI-assisted content, which disclosure
  doesn't exempt;
- a submission must disclose the AI-generated code, documentation, packaging and other material
  in the app or its Flathub packaging, naming the parts and about how much of each;
- AI tools or agents must not open or automate the submission's pull request, nor write its
  commit messages, its description, its review comments or its replies, and the submitter must
  not ask for an AI agent's review;
- the reviewers may reject a submission for how much generated material it has, or the part it
  plays;
- material undisclosed or misrepresented, or a submission or review an AI took part in as above,
  may be rejected, and repeated violations may bring a permanent ban from submitting.

Tailspin's code, its documentation, its metainfo and the manifests here were written with AI help,
for this repository and its CI. So the manifest submitted must be written by hand, the submission
must disclose the rest, and a person, not an agent, opens it, answers its review, and asks no
agent to review it.

Once Tailspin's listing on Flathub is live, switch on the README's From Flathub section: take away
the note above it, and the comment's marks around it, and the Flatpak from the packages it says are
coming, or, if it was the last coming, that sentence and the "Until then," after it, so that the
paragraph starts "Build Tailspin from source". While From source's heading, after the AUR's section,
is still hidden, switch it on too: take away its note, and the comment's marks around it. Then,
where the first paragraph of [Tailspin in a Flatpak](../docs/flatpak.md) says it isn't on Flathub
yet, say it is, and link its listing; and say, in these notes' first paragraph, that the Flatpak is
published.
