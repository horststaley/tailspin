# Building and testing Tailspin

## Requirements

- A C compiler, `make`, `pkg-config`, gettext's tools, and AppStream's rules for reading the
  metainfo, with which `make` and `make pot` find its strings to translate; without them, gettext's
  own leave its release notes untranslated. On Debian and Ubuntu:
  `sudo apt install gettext appstream`.
- GTK 4.14 or newer and libadwaita 1.5 or newer, with their development files. On Debian
  and Ubuntu: `sudo apt install libgtk-4-dev libadwaita-1-dev`.
- Python 3, `dbus-daemon` and `tar`, for the tests only, and `desktop-file-validate`, if it's
  installed, to check the desktop file.
- `desktop-file-validate` and `appstreamcli`, for `make check-install`. On Debian and Ubuntu:
  `sudo apt install desktop-file-utils appstream`.

## Build

```sh
make
```

This builds `./tailspin`. Its version is the Makefile's `VERSION`, which `tailspin --version`
prints and the About window shows; given another, as in `make VERSION=0.1.0-dev`, `make` builds
Tailspin again with it. Give the same to `make install`, or it builds Tailspin again as the
Makefile's version before it installs it. It also builds the translations in `po/LINGUAS`, and the
desktop file and the metainfo with theirs, in `build`, with `msgfmt`. Tailspin reads its
translations from `PREFIX/share/locale`, where `make install` puts them: given another `PREFIX`,
`make` builds Tailspin again with it, so give `make install` the same.

```sh
make install
make uninstall
```

`make install` installs `tailspin` in `PREFIX/bin`, the translations in `PREFIX/share/locale`, the
desktop file in `PREFIX/share/applications`, the AppStream metainfo in `PREFIX/share/metainfo`, the
search provider's file, for GNOME's search, in `PREFIX/share/gnome-shell/search-providers`, the
D-Bus service file that starts Tailspin for that search in `PREFIX/share/dbus-1/services`, made from
`data/io.github.horststaley.Tailspin.service.in` with the installed `tailspin`'s path, and the icons
in `PREFIX/share/icons/hicolor`, all but the translations named by the app's ID,
`io.github.horststaley.Tailspin`, below `DESTDIR`, which a package's build sets to a folder of its
own. `PREFIX` is `/usr/local` unless set. `make uninstall` removes them, given the same `PREFIX`
and `DESTDIR`. Without `DESTDIR`, both update the icon theme's cache, where it has one, as GTK
reads the cache in place of its folders.

## Test

```sh
make check
```

This first reads every source without `_FORTIFY_SOURCE`, which an optimizing compiler may define,
refusing a function the C and POSIX levels Tailspin builds at don't declare; then it builds
everything, then runs unit tests of the core, `tailscaled`'s event stream among it, as its Go
server sends it, whole, a byte at a time and cut at every point, refused, malformed, cut short, and
with a message too long to keep, what isn't HTTP refused as soon as that shows, each first part of
an answer getting the result it gets fed whole, and a head of up to 64 KiB parsed at most three
times however it comes, and what each of its messages tells, of the search, of the
sidebar's devices grouped by the person who owns each, as the status names them, two
people going by one name, tagged devices and an owner it doesn't name among them, for a
tailnet of 40 people and 86 tagged devices too, of the accounts' menu labels and the
commands the dialogs give, of the mini window's menu of exit nodes, and of the devices
watched, followed from read to read, and what their notifications say, and when a change
awaited will have lasted, a sleeping laptop's brief wakes, with no traffic to it, told of none, and
of SSH: which devices run Tailscale SSH, as the status lists
their host keys, where `ssh` goes, the device's MagicDNS name or else its address, names and
addresses that could pass for one of `ssh`'s options or make a command passed over, the user names
`ssh` takes, and the command line each terminal is given, each argument its own, and refused where
an argument could pass for an option, and the command a Flatpak's Copy Command copies, each
argument quoted where a shell would read it otherwise, and nothing, not a command cut short, as
memory runs out; of the core's sizes, rates and times as each `snprintf` a format of them makes
fails in turn, as C lets it, which give "", and of a share's name with a number, which takes no
`snprintf`; and of a device's traffic sampled as memory runs out; and tests that drive the
core, its GLib client (built three times: the second time saving files as on a file system without
`O_TMPFILE` or hard links, the third as on one that can't refuse a rename's replacing a file
either), the window's Taildrop, with a stand-in for the window, and a device page's pings, as its
Ping and Stop buttons start and stop them, and its connection checks, as its Check and Stop do,
against `tests/fake_tailscaled.py`, a fake of `tailscaled`'s local API, which serves
several people's devices and tagged ones as a test asks, their owners in its status's
User map, lists the SSH host keys of the devices that run Tailscale SSH, as
`tailscaled`'s status does, and has a device start or stop running it as the tests
ask, and keeps what this device shares as `tailscaled` keeps its serve configuration,
for each account: it shows it with its ETag, and takes a change from root and the
operator alone, refusing one sent with an ETag no longer its own, as `tailscaled` 1.50 and newer do,
and one that serves a file or folder, or a Unix socket, unless the client is root. It keeps the
folders this device shares through Taildrive as `tailscaled` 1.64 and newer keep them, in each
account's prefs: it lists them to any user, shares a folder as the client's user, renames and stops
a share, and refuses what `tailscaled` refuses, a path that isn't a folder, a name it doesn't take,
and all of it while this device hasn't the `drive:share` attribute, or a network map, as one
disconnected may not; no test opens Taildrive's address, so nothing is mounted. The fake streams its
event bus to each watch as its state changes, as the
`tailscaled` of its version does: none before 1.34, which answers 404, nor to a client that isn't
root or the operator before 1.44, nor from 1.54 to 1.90 to one whose watch doesn't ask for no
private keys; whole network maps before 1.98; in 1.98, to a watch that asks for devices' changes,
each device's changes as its `PeerChanges`, and whole network maps for the rest; from 1.100 on, each
device that changed, as a patch where it fits, to a watch that asks for them; Taildrive's shares as
they change, from 1.64 on, and after each network map too, from 1.64 to 1.72; its policy, from 1.102
on; refusing the rate limit beside devices' changes from 1.102 on, and the bits 1.104 no longer
takes; and files that come, but not a file deleted, nor which way traffic goes, as `tailscaled`
doesn't say. The core's tests watch it as another app connects and disconnects, the stream quiet
meanwhile, as devices change, for each version, each in the shape that version sends, as a login is
needed, asked for and finished, as files come, as its policy changes, and with another watch's
engine updates; as the stream drops, ends, or is closed as fallen behind, and is watched again; as
it can't be watched, too old, refused, or malformed, or cancelled; and as a client that isn't root
or the operator watches it, for each version's rule. The client's tests watch it through the thread
that does so for the window: its coming up, each message, its going down and why, and its coming up
again a tenth of a second later, the tests' build waiting ten times less than a second, or at once
when asked; the rate limit it asks for, which 1.90 takes, and 1.102 and 1.104 refuse, which it then
watches without, saying nothing of that; a `tailscaled` too old for it, which isn't watched again
for a minute, a tenth of one there, unless asked; one that isn't there, tried again later each time;
and nothing told once freed. They also read some parts of `tailscaled`'s state alone, checking which
requests that makes, and lend the rest from the read before. The network check's tests run
against the fake's STUN servers, router and HTTP server, on loopback (127.0.0.1, 127.0.0.2 and ::1),
and look names up with a resolver of their own: they never probe your network's router or
Tailscale's servers, nor ask DNS. With them, each likely reason a connection is relayed, UDP
blocked, a hard NAT and no port mapping, is staged with those servers, and gives its explanation,
as does what can't tell one; a test's option has the check ask no router, as where none is found. The tests never
talk to a real `tailscaled`. They are built with AddressSanitizer and UndefinedBehaviorSanitizer.
The tray icon's test starts a D-Bus daemon of its own with `tests/dbus.conf`, on 127.0.0.1, and
stands in for the desktop's tray there, where an icon registers by a name it owns, and, as in a
Flatpak, whose sandbox lets it own none, by its connection's unique name; it skips that part if
`dbus-daemon` isn't installed. The
actions' test runs each action against the fake, failures too; then, on a bus of its own started
the same way, where it stands in for the Tailspin running, it runs them as `gapplication` and the
command line do, runs `build/test/tailspin` with each action, without a display, handed over or
done alone, hands `--mini-window` over too, and runs the desktop file's actions; with an
administrator's policy, it checks each action it locks or hides is refused, asking `tailscaled`
nothing, each way; and, as in a Flatpak, that `--notify` says why through a stand-in for the
desktop's notification portal, `tests/portal.c`, the body as text, or, without the portal, on
stderr alone, never through the notification server. It checks that the screenshot mode of
`build/test/tailspin` runs against the fake alone, which it knows by its answer at `/fake/marker`,
as no `tailscaled` answers: it must refuse a stand-in that answers there as `tailscaled` does, with
404, as it did before 1.34, with its own page, and with the marker but 404, and an address nothing
listens at, with `--screenshot` alone and with each option that changes `tailscaled`'s state or
tries changes the window must refuse, making no folder and asking for nothing but the marker; and
take the fake, and the same stand-in once it answers as the fake does, then fail only as its folder
can't be made. On that bus, it also checks that an application runs on till the fake has
answered the actions it was asked for, though its last window closes meanwhile; and that
`build/test/tailspin`, started as D-Bus starts it for the desktop's search, takes the default
socket's name, which D-Bus started it for, though `TAILSPIN_SOCKET` names the fake's, ending as it
starts GTK, which is given X11 alone and no X display, so that a Wayland desktop's isn't found
either, before it could read any `tailscaled`. It too skips the bus without `dbus-daemon`. The
notifier's test, on a bus of its own too, stands in for the desktop's notification server: it
checks what each notification is sent as, each of a kind in place
of the one before, its body as markup only for a server that reads it, and that a click on one
hands its kind back; and, as in a Flatpak, that each goes to a stand-in for the desktop's
notification portal instead, `tests/portal.c`, named by its kind, in place of the one before, its
body as text, its default action, for a click, the application's `open-notification` action with
its kind, counting as shown till it's clicked or the portal refuses it, and never to the server;
and that a click handed to it outside a Flatpak, as when a script asks for that action, leaves what
the server shows to the server. The networks' test, on a bus of its own too, stands in for NetworkManager
there, with `tests/networkmanager.c`: it checks the networks Preferences lists, from the stand-in's
connections as they're added, renamed and removed, and, against the fake, the exit node each
network's mark turns on or off as the computer joins it, and what each says: a network in neither
list, an exit node chosen by hand, which stands till the computer joins another network, marks made
on the network it's on, which act at once, and on the one it was on, off it or on another network a
moment, which act as it joins it again, networks joined and marks made while a rule runs, which wait
for it, the last network's rule going next, a rule whose network is marked anew before it acts,
which leaves the exit node be, a VPN over the network, a connection that comes up after the others,
with a primary connection or none, NetworkManager going and coming back, Tailspin started on a
network marked, and stopped, as the window stops it, the policies that keep the marks from acting,
and failures, a rule that failed as `tailscaled` wasn't ready tried again, a third of a second apart
rather than 10 seconds, after a moment off the network too, but not once the exit node is chosen
meanwhile. It skips without `dbus-daemon` too. The tests never talk to a real NetworkManager.
The search provider's test, on a bus of its own too, stands in for GNOME Shell's search there: it
calls the provider at the name and path its file gives, as the shell does as you type, searching
what it reads from the fake, and checks what each search finds, by name, host name, DNS name,
address and port, in the sidebar's order, the pinned first, devices offline only while the sidebar
lists them, the exit node recommended that the sidebar lists among them, and nothing for one
character; what each result shows, and the address its Copy Address copies; that a search that
narrows the last finds again in the state as it is, which a read that failed, or none, or one
without this device's details, finds nothing in; that without a window, as when the search started
Tailspin, the provider reads the fake itself for each new search, which those that narrow it search
too, and for one that narrows a search before it has read anything, as the first call to a Tailspin
started for it may, or after a read that failed or found tailscaled not connected, once for the
searches that come as it reads, narrowing or not, which wait for it, never asking which exit node it
recommends, which `tailscaled` logs each time it's asked, finding the devices pinned, and offline,
as Tailspin's settings say, and nothing in a read that failed or of a device that isn't connected;
that each call holds the application till it's answered, and that a provider freed while a search
waits answers it with an error; and that choosing a result shows its page, Copy Address none, and
the provider's own icon searches in Tailspin. It skips without `dbus-daemon` too.
`build/test/tailspin` is Tailspin built to read the administrator's policy
from `build/test/policy.ini`, not `/etc`, which the tests never touch, and with the screenshot
mode, `--screenshot` and its options, which `make screenshots`, `make readme-images` and
`make metainfo-screenshots` run, and which `make` builds `./tailspin` without; the policy's
own test reads
missing, unreadable and malformed policies among valid ones in a folder of its own. It reads its
translations from `build/test/locale`, not where `make install` puts them, and there the
translations' test puts its own, from `tests/xx.po`, of a language that's none: it checks that
Tailspin's text domain is set, then, in a fake locale, `xx_XX.UTF-8`, a link to glibc's C.UTF-8 in
a folder of its own for `LOCPATH`, that a string comes out translated, from gettext and from
`build/test/tailspin`, and in C that it doesn't. The core's test makes a folder's archive, as
Taildrop sends one, and unpacks it with `tar`. `build/test/tailspin`, and the tests built with
`src/ui/flatpak.c`, take themselves to run in a Flatpak's sandbox as `TAILSPIN_TEST_FLATPAK` says,
`1` or not, never as the machine runs them; the Flatpak's test checks that, and the path on the
host of a folder the desktop's document portal lends the sandbox, which Tailspin reads from the
portal's `user.document-portal.host-path` attribute, in a runtime folder of the test's own, as each
xdg-desktop-portal from 1.19 gives it, and none before, a value that's no path, and a folder no
longer there, and the name such a folder is shown by, in a Flatpak and outside one; it skips the
attribute on a file system that holds no user attributes. It also checks the hint the window adds
to Can't Reach Tailscale, in a Flatpak alone, once the sandbox finds no socket where
`tailscaled`'s was, as after it restarted; no test reads the window's page itself.

```sh
make check-daemon TAILSCALED=unix:PATH
```

This runs a few tests against a real `tailscaled` that listens on the socket `PATH` and has
never logged in, such as a throwaway one started as CI starts it:
`tailscaled --tun=userspace-networking --socket=PATH --statedir=FOLDER --port=0 --no-logs-no-support`.
They only read its state, but for a ping, which, never logged in, it has no device to send to.
Never point them at the `tailscaled` your computer uses. CI runs them against a pinned release, and
against the newest of each of Tailscale's tracks, as [below](#tailscales-releases) says.

```sh
make screenshots
```

This saves the window's pages as PNG files in `build/screenshots`, against the fake `tailscaled`:
the tray icon, connected, with two files received, a network check, exit nodes, the one recommended
under Automatic, a device's replies to a ping, the same device's traffic over the last hour,
Mullvad's exit nodes, with none in use and with one in use, the Automatic choice, off, on, and with
a `tailscaled` too old for it, a service, a peer, the same peer watched, the first device online
that runs Tailscale SSH, its user typed and Open Terminal pressed, an exit node and a device
pinned, a search that finds them, listing them as Pinned, a search, the main menu, the Add an
Account dialog, the preferences window, the About window, the dialog that offers a subnet route
from this device, the Web Sharing page, listing what this device shares, a share a `tailscale serve`
that runs in a terminal holds among it, and Share a Port's dialog, sharing port 3000 with the
tailnet, the File Sharing page, listing the folders this device shares through Taildrive, one shared
as root among them, and its first share's Rename dialog, which must refuse a name `tailscaled`
refuses, and another share's, typed in capitals, and take a new one, the question of which device to
send a file named on the command line to, the tray icon's menu as GTK draws it, the notifications
Tailspin sends as a login is needed, files come and the device watched comes online, as GTK draws
them too, the mini window, with its exit node menu and its
account menu open, with one of Mullvad's exit nodes in use, and with Tailscale choosing the
exit node itself, the switch to another account, a device's connection, checked with its page's
Check, relayed through DERP for each likely reason the fake's STUN servers and router stage, and for
none, and direct, as in a Flatpak, the first device online that runs Tailscale SSH, its user typed
and Copy Command pressed in Open Terminal's place, the mini window disconnected, logged out, the
dialog that changes the control server, holding a login whose key expired, the control server
changed, and put back as a login came meanwhile, and needs login; the Web Sharing page alone where
this device can't share, saying why: without HTTPS certificates for the tailnet, for a user who
isn't Tailscale's operator, with the command that makes them it, and from a `tailscaled` before
1.34; and where the tailnet's policy doesn't let it use Funnel, with Share a Port's dialog saying so
as the internet is chosen; the File Sharing page alone where the tailnet's policy lets this device
neither share folders nor open other devices', from a `tailscaled` before 1.64, and where the policy
lets it share but not open other devices' folders; a share's Rename dialog, then the File Sharing
page once the window renamed that share with it, shared a folder and stopped another share, which
the test checks are the changes it sent, and that the fake shows; with several people's devices
and more tagged ones, the devices by the person who owns each, the tagged devices' group and one
person's with the most devices collapsed through their headings, and a search for a person's name;
then, with an administrator's policy that locks what they show, but the exit node, one that hides
it all, one that's malformed, which locks it all, and with `tailscaled`'s own policy, the pages that
show what each locks or hides, the login page, the Web Sharing page and the File Sharing page among
them; and with one that locks Run as Exit Node alone, while this device
offers `0.0.0.0/1`, this device's page, and the dialog that offers a subnet route refusing
`128.0.0.0/1`, which would make it an exit node all the same. It shows the mini window first, before
`tailscaled`'s state is read, as Tailspin does when it was open last. Connected, it reads
`tailscaled`'s state 61 times before it shows a page, sampling each read's traffic as a minute
after the one before, while the fake makes up a minute of traffic between reads for each device
online with a connection, so that each device's page graphs an hour of it; it checks that the
graph gives screen readers its summary, and that a click on another device's notification, as a
watched device's gets, shows that device's page, the graph's row then telling screen readers that
device's summary though the keyboard's focus was on it. It also checks the tray's menu, as it goes
to the tray, in
each state, and the main menu and the pages against the policies,
this device's page with the subnet route it offers too, and tries, through the window, what
Tailspin's policy locks or hides, offering and stopping offering a route, opening a terminal with
`ssh` and keeping the user it logs in as, sharing a folder, and renaming and stopping a folder's
share among it, and a connect or disconnect as one of this device's settings, which only the actions
make, and, with Run as Exit Node locked alone, offering `128.0.0.0/1`, which mustn't ask
`tailscaled` anything;
and it checks that the mini window grows to fit its rows as they come, and shows what `tailscaled`
showed; that the keyboard reaches each of its controls; that they have names for screen readers, as
GTK's test accessibility backend keeps them; and that its menus' rows say they're disabled while
the switch to another account is under way. It needs an X display, where its window can take the
keyboard's focus, as under Xvfb, with no other window holding it, but no tray. It runs
`build/test/tailspin --socket ADDRESS --screenshot FOLDER`, which saves the pages the window can
show in `FOLDER`, then quits; it shows them in English, whatever the locale, as it finds and checks
them by their English text; it only reads `tailscaled`'s state, and keeps Tailspin's own settings
in memory, where it pins the exit node and the device online listed last, the devices online
taken by name, as before the list grouped them by person, with their pages' pin
buttons, and watches the device online listed first, with its page's Watch switch. It opens no
terminal: Open Terminal, which it presses on the page of the first device online that runs
Tailscale SSH, hands it the command line it would run, as if the first terminal Tailspin looks for
and `ssh` were in `/usr/bin`, and it checks that command line, and that the device keeps the user
typed; after its last picture, as the toast it shows would be in the next, it copies the command
that logs in to that device, as a Flatpak's Copy Command does in Open Terminal's place, for a user
with a space, and checks the clipboard holds it, the user quoted, but for a run that switched
accounts meanwhile. Run as in a Flatpak, as `TAILSPIN_TEST_FLATPAK=1` has the tests' build take
itself to be, it saves that device's page alone, its Copy Command pressed in Open Terminal's place,
and checks that it opens no terminal, that the clipboard holds `ssh -l USER -- HOST`, and that the
device keeps the user typed. It checks that each other device's page offers SSH just while
`tailscaled` lists the device's host keys. `--screenshot` needs `--socket`, and runs against the
fake alone, so that it never saves your own tailnet's pages, nor changes your `tailscaled`, as some
of its options do: it first asks `ADDRESS` for `/fake/marker`, where the fake answers as no
`tailscaled` does, and refuses any other answer, asking nothing more and saving nothing. With
`--screenshot-netcheck=PXP,UPNP,HTTP`, it also checks the network and saves that page, asking
127.0.0.1 on those ports, where the fake answers, in place of the router's NAT-PMP and
PCP, its UPnP and the DERP servers' plain HTTP. With `--screenshot-ping`, it also presses the Ping
button on the page of the last device listed online, and saves that page with the replies. With
`--screenshot-connection=NAME`, which needs `--screenshot-netcheck`, connected, it saves instead one
page, named `NAME`: the last device listed online's, once its Connection group's Check has checked
its connection, the network check's probes going where `--screenshot-netcheck`'s do.
Connected, the tests run it again with `--screenshot-switch`, which also switches `tailscaled` to
another saved account, as the main menu does, saves that page, and leaves `tailscaled` on that
account. With `--screenshot-control-server=NAME`, logged out, it saves
instead one page, named `NAME`, once it changed the control server to
`https://headscale.example.com` through Change…'s dialog, as you would, which leaves `tailscaled`
on that server unless a login came meanwhile. With
`--screenshot-sharing=NAME`, connected, it saves instead the Web Sharing page, named `NAME`, and,
while this device can share, Share a Port's dialog, named `NAME-share-port`, with port 3000 typed
and the internet chosen, checking the page shows what `tailscaled` shares, or why it can't share,
and that the dialog refuses what isn't a port, and enables Share as the tailnet lets this device
share with the internet. With `--screenshot-file-sharing=NAME`, connected, it saves instead the File
Sharing page, named `NAME`, checking it shows the folders `tailscaled` shares, or why it can't share
them, and why other devices' folders can't be opened, if they can't. With
`--screenshot-file-sharing-change` too, while this device can share folders and shares two, it saves
instead the first share's Rename dialog, named `NAME`, then renames that share with it to "old
backups", shares the root folder and stops the second share, through the window, and saves the page
once it shows them, named `NAME-changed`, which changes `tailscaled`'s shares. With
`--screenshot-groups=NAME`, connected, it saves instead the window with its devices by person, the
sidebar scrolled to the groups, showing the device at the top of the second group, with the tagged
devices' group and, of the people's groups after the second, the one with the most devices
collapsed through their headings, as a click does, named `NAME`, checking their devices' rows
hide, show again as they're expanded, and hide again, and the headings say so, to screen readers
too, which hear each heading's title as its name and its count as its description; then a search
for the collapsed person's name, named
`NAME-search`, checking it finds all that person's devices, and theirs alone, each under its
group's heading, that the headings take the keyboard's focus but can't be collapsed or expanded
while searching, nor say they are, and that Enter in the search entry shows the first device it
found. With
`--screenshot-policy=NAME`, it saves instead the pages that show what the policies
lock or hide, named `NAME` and `NAME-...`, checks them, and tries what Tailspin's policy locks or
hides, and a connect or disconnect as one of this device's settings. With
`--screenshot-height=PIXELS`, the window is that many pixels high, rather than 1100. It finds
Tailspin's icons in `data/icons`, as an installed Tailspin finds them, for the About window and the
notifications.

```sh
python3 tests/compare_screenshots.py BEFORE AFTER --output changes.png
```

This compares two folders of those pictures, such as the `screenshots` artifacts of two CI runs,
each unpacked in a folder of its own. It lists the pages missing from `AFTER`, the extra ones, those
whose size changed, and, for each other page that changed, how many pixels did and the area they're
in. With `--output`, it also saves one picture of those areas, `BEFORE`'s on the left and `AFTER`'s
on the right, one page below the other. Clock times, "N days ago" and measured latencies differ
between any two runs, so it reports what differs and doesn't fail on it: it fails only if it can't
read a folder or a picture. It needs nothing but Python; `make check` runs its test,
`tests/compare_screenshots_test.py`, on pictures the test makes.

```sh
make readme-images
```

This saves the pictures `README.md` shows in `docs/images`, as `NAME-light.png` and `NAME-dark.png`,
in libadwaita's light style and in its dark one, between which `README.md` picks as the reader's
browser prefers, through `prefers-color-scheme`. It runs `tests/readme_images.py`, which runs the
states of `make screenshots` that show them, with the same checks, the window at the size it opens
at, 900 by 640, and the fake tailnet as people's look: the device and the service named to test
escaping get plain names, and the devices' times are as of a fixed date, so that "6 days ago" would
read the same whenever it runs, should a picture show it. It compresses each picture again as
tightly as zlib can, its pixels the same, removes the folder's other PNG files, and fails if a
picture is over 150 KiB. It needs an X display. CI makes them again, and fails if they aren't the
ones committed: as fonts and libraries change how they look, commit the ones in its `readme-images`
artifact rather than your own.

```sh
make metainfo-screenshots ADWAITA_FONTS=FOLDER
```

This saves six of those pictures in `docs/screenshots`, as GNOME shows the window, for the AppStream
metainfo, as Flathub's quality guidelines ask: with its title bar's close button alone, Adwaita Sans
at 11 points, its rounded corners and its shadow, in libadwaita's light style. It runs
`tests/metainfo_screenshots.py`, which runs the state of `make readme-images` that shows them, with
its checks and its fake tailnet, with GTK's settings for GNOME's defaults, and Adwaita Sans from
`FOLDER`, the `sans` folder of GNOME's `adwaita-fonts` release, or from the fonts installed if
`ADWAITA_FONTS` isn't set. GTK draws a window's shadow and rounded corners only where a compositing
manager runs, as GNOME Shell's does, so the script stands in for one: it takes the X screen's
compositing manager selection, through Xlib, and says the screen supports `_GTK_FRAME_EXTENTS`,
which it takes back as it ends. It needs an X display that no window manager or compositing manager
runs on, and fails if one does. It compresses the pictures as `make readme-images` does, removes the
folder's other PNG files, and fails if fontconfig gives another font for Adwaita Sans, or gives it
from elsewhere than `FOLDER`, if a picture is as wide or as high as the screen, whose corner the
pointer is moved to, or if a picture is over 150 KiB. CI makes them again, with the `adwaita-fonts`
release that `ci.yml` names, and fails if they aren't the ones committed: commit the ones in its
`metainfo-screenshots` artifact. The metainfo names them at a commit of `main` rather than a branch,
as Flathub asks: a release whose pictures changed names a later commit that has them.

```sh
make check-window
```

This runs `build/test/tailspin` with its window against the fake `tailscaled`, on a D-Bus daemon of
its own, which Tailspin takes for the system bus too, where `tests/notifications.c` stands in for
the desktop's notification server, with the tray icon off, but for five runs, in settings of its
own. It asks Tailspin to connect, as
`gapplication` does, and closes the last window, as Quit does, while the action still reads
`tailscaled`'s state, which the fake answers slowly: Tailspin must run on till the fake has had the
change, and then exit. Run again, with the fake refusing the change, Tailspin must say why in a
notification, then exit; it must send none for an action that succeeds, nor while its window is
open, nor for the command line's actions, which say why themselves. Run three times more, its
window taken for inactive and reading every second, Tailspin must tell of another app's connect and
disconnect, of the files that come, those still waiting with each while its notification shows, and
of the node's key expiring, but not of its own disconnect or connect, nor of a file saved as it
comes, nor of anything with Show Notifications off, a device it watches going offline among it; and
once more, hidden in a tray the stand-in
also stands in for, its window taken for active as GTK before 4.18 keeps one that hid with the
focus, it must tell of another app's connect; and once more, the mini window in use and taken for
active, it must tell of a file that comes, and of a device it watches going offline, which the mini
window doesn't show, but not of another app's disconnect, nor of the key expiring; and once more,
the mini window in use but not active, it must tell of another app's disconnect; and once more, the
full window shown and taken for active, it must tell of nothing, another app's connect, a file that
comes and a device watched going offline among it. Then, started
hidden in the tray, the test acting as a window manager through the X server, its window shown from
the tray's menu, given the focus and closed into the tray again, which GTK before 4.18 keeps
active: This Device, in the tray's menu, must show the window and copy the address once the window
has the focus, not before; and, closed again, a connect from the tray's menu that fails must show
the window again to say why; and once more, the window manager not saying which window has the
focus, as Openbox doesn't. Then, hidden in the tray again, its window taken for active, watching
three devices the fake changes, `build/test/tailspin` telling a change once it has lasted 4 seconds,
not a minute, or a device's coming online with no traffic to it once it has lasted 20 seconds, not
15 minutes, it must tell of a device going offline, of another reached straight, no longer relayed
by DERP, and of the first coming online again, through a peer relay, but not of one online, idle,
past the 4 seconds but not the 20, then offline again, nor of one relayed while this device is out
of touch with the control server, as without its own network, but of it relayed once it's back.
Then, hidden in the tray, a network called Home marked trusted and one called Cafe untrusted in its
settings, as
`tests/networkmanager_main.c` stands in for NetworkManager on the bus: as the computer joins Home,
Tailspin must turn the exit node in use off, and as it joins Cafe, turn Automatic on, telling of
each in a notification. Then, hidden in the tray, watching the same devices, reading on its own only
once a minute, against a `tailscaled` 1.104 with a file waiting, which each of its messages says,
Tailspin must watch its event stream, and read within seconds as the stream says the laptop went
offline, but not as it says home-router went offline a moment later, again as the laptop's change
has lasted 4 seconds, though no message says so, and as it says another app disconnected, telling
of both; and, against a `tailscaled` 1.32, which has no event stream, reading every 10 seconds, it
must ask for the stream, and read everything all the same, never the status alone, as the ways
traffic goes to the devices watched have lasted, which the watched devices' timer reads for before
the poll does, and as the poll reads, and tell of another app's disconnect;
and, against a `tailscaled` 1.104 that takes half a second over each read, as the stream says the
system policy changed while Tailspin reads what a device's change called for, it must drop that
read, which would show the policy it had, and read the services again with the policy; against a
`tailscaled` 1.104, reading every 5 seconds, as another app changes a setting a second after a
poll's read, Tailspin must read everything, and poll again 5 seconds after that read, not nearly 9,
as the poll counts from the last read of what the stream doesn't carry; against a `tailscaled`
1.104, reading every 40 seconds, nothing changing, it must read everything with its poll's first
read, 40 seconds on, as the minute would go by before the poll's next, 80 seconds on, and make no
other read before it; against a `tailscaled` 1.104 that shares no folder, reading every 5 seconds,
as the tailnet's policy takes the `drive:share` attribute from this device, and gives it back, which
the stream says nothing of, it must read Taildrive's shares within seconds each time, without
reading everything; and last, hidden in the tray, the devices offline hidden, the desktop's
search, as GNOME Shell asks it on the bus, must find the laptop, then nothing as it goes offline,
then the laptop again; choosing home-router in it must show the window, at home-router's page,
which the window's pin button, pressed over D-Bus, then pins; and, the window closed into the tray
again, the search's own icon for Tailspin must show it again; and then, on a bus of its own, whose
D-Bus service file starts `build/test/tailspin` with `--gapplication-service`, as the installed one
starts `tailspin`, and with `--socket` for the fake, under the ID Tailspin takes for its address,
the search must start Tailspin and find the laptop, with no window open, and Tailspin must quit 10
seconds after the search's last call; started again, choosing home-router must open the window at
home-router's page once it has read `tailscaled`'s state, which the pin button then pins, and
Tailspin must run on past those 10 seconds with its window open, and end at once as it quits;
started again, choosing the nas service must open the window at its page, which the pin button pins
too; started again, the search's own icon for Tailspin must show the window; and, started once
more, a `tailspin --hidden` handed to it must start it hidden, its window made but not shown;
and, started once more by the application's `open-notification` action, as the desktop's portal
activates it for a click on a notification while Tailspin doesn't run, its window must show.
Last, run as in a Flatpak, as `TAILSPIN_TEST_FLATPAK` has `build/test/tailspin` take itself, hidden
in the tray: its tray icon must register by its connection's unique name, owning no name of its
own, and the tray take it, the window staying hidden; Open in Files must have the file manager,
which `tests/notifications.c` stands in for too, open Taildrive's address, with a startup
notification's ID; and the application's `open-notification` action, which the desktop's portal
activates for a click on a notification, must show the window. It needs an X display that no
window manager runs on, such as Xvfb's, as some of its runs act as one, and `dbus-daemon`.

```sh
make check-menu
```

This runs `build/test/tailspin` with its window against the fake `tailscaled` twice, on a D-Bus
daemon of its own, and clicks, taps and types through the X server's XTest extension, as a mouse, a
touchpad's tap and a keyboard would. A second click or tap on the window's menu button must close
the main menu, as a click elsewhere in the window, Escape and a click outside the window must; a
click on the menu's arrow must leave it open; and the menu, once closed, must stay closed and leave
the pointer and the keyboard free, Tailspin running on with its window. The first run makes GTK's GL
fail part way, as Mesa's does with no driver to use (`LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=none`):
GTK before 4.16 then opens its X11 display twice over and never takes a press outside a popover for
one ([GTK's issue 6840](https://gitlab.gnome.org/GNOME/gtk/-/issues/6840)), so Tailspin closes its
popovers itself, which, with the GTK that `pkg-config` names older than 4.16, it must say in a debug
message. The second run leaves GL as it is, and Tailspin mustn't. It needs an X display with GLX
that no window manager runs on, such as Xvfb's, as its clicks go to the window at the screen's
corner, and `dbus-daemon`; on an X server without GLX, GL fails too early for GTK's fault, and the
first run fails, saying so.

```sh
make check-install
```

This installs Tailspin into `build/install-test`, as a package's build does, with `DESTDIR`, and
lists what it installed; it validates the desktop file with `desktop-file-validate`, which must say
nothing, and the metainfo with `appstreamcli validate --no-net --strict`; it checks that the
desktop file runs `tailspin` and names Tailspin's icon, as installed, that the search provider's
file names the desktop file, that the D-Bus service file names Tailspin's ID and runs `tailspin` as
installed, that the metainfo's newest release is `VERSION`, and that the installed
`tailspin --version` prints it, that its `--help` and `--help-all` list no `--screenshot` option,
and that it refuses `--screenshot` as an option it doesn't know, as it's built without the
screenshot mode; then it runs `make uninstall`, which must remove all of it.

```sh
make pot
make check-po
```

`make pot` makes `po/tailspin.pot`, the translations' template, again from the files
`po/POTFILES` lists, with `xgettext`, and replaces it only if more than its creation date changed.
`make check-po` checks that it's up to date, that `po/POTFILES` lists each source that marks a
string for translation, and no other, that `po/LINGUAS` names each `po/LANGUAGE.po`, and that each
compiles with `msgfmt --check`. [Translating Tailspin](TRANSLATING.md) has the rest.

GitHub Actions runs all of these but `make pot` on pull requests and pushes to `main`, with a
throwaway `tailscaled` and Xvfb, and keeps each run's pictures as its `screenshots`,
`readme-images` and `metainfo-screenshots` artifacts; it builds and tests the AUR's packages in Arch Linux's container, as
[`packaging/README.md`](../packaging/README.md) says; and it builds the Flatpak, as below.
Each job stops after 30 minutes, and its install of Ubuntu's packages after 20, as a slow
mirror has taken 13 minutes to send them, or each of Arch Linux's after 15. Each job on Ubuntu
caches the packages it downloads, so that a later run downloads only those that Ubuntu has updated
since; it gives up on restoring or saving that cache after 5 minutes, and runs on without it.

[`verification.md`](verification.md) records what Aristotle, a formal verification agent, is asked
to prove about Tailspin's code, and the results.

### Tailscale's releases

Tailscale doesn't promise to keep `tailscaled`'s local API and event stream as they are, and the
tests above run against the fake, and a release of `tailscaled` pinned by its checksum. So a second
workflow, `Tailscale releases`, runs `make check-daemon` against the newest `tailscaled` of
Tailscale's stable track, and of its unstable track, which shows a change before it ships: on pull
requests and pushes to `main`, as the others, and every Monday, so that a new release shows within a
week, or when started by hand. Each leg downloads the newest `tailscale` package of its track from
Tailscale's own package repository, `pkgs.tailscale.com`, checking that its keyring holds the key
Tailscale signs its packages with alone; unpacks it without installing it, as its install would
start a `tailscaled` as root; and starts its `tailscaled` as the runner's user, in userspace
networking, with its state and socket in the runner's temporary folder, never logged in, uploading
no logs. It needs no account, no auth key and no secret. The job's summary names the release each
leg tested, and whether the test passed. The unstable leg reports, but its failure doesn't fail the
run. Each leg caches the packages it downloads, Tailscale's newest alone among them.

Logged out, `tailscaled` shows its status, prefs and accounts, its event stream's first message,
Tailscale Services, what it shares and its Taildrive shares, its DERP map, and a ping's and an
unknown request's errors, which the test reads as Tailspin does. It can't show what needs a login,
which the job says in its summary too: the devices, the people who own them and the exit nodes,
Mullvad's among them, as it has no network map; the event stream past its first message; a ping's
reply, a connection's check and the network check's probes; nor any change, as Tailspin connects,
chooses an exit node, logs in or out, switches accounts, or shares through Serve, Taildrive or
Taildrop. The fake's tests cover those.

GitHub turns a public repository's scheduled workflows off after 60 days without activity in it;
the repository's Actions page turns them on again.

## The Flatpak

```sh
make check-flatpak
```

This checks that `packaging/flatpak/local/io.github.horststaley.Tailspin.yml`, the Flatpak's
manifest that builds the checkout, which CI builds, is the same as the release's,
`packaging/flatpak/io.github.horststaley.Tailspin.yml`, up to their last module's sources, and
that the release's builds the tarball of `VERSION`'s tag. [The packaging
notes](../packaging/README.md) say how to build the Flatpak yourself, and fill in the release's
tarball at tagging time.

CI's Flatpak job runs in Flathub's image for building GNOME 51's apps,
`ghcr.io/flathub-infra/flatpak-github-actions:gnome-51`, pinned by its digest, which has
`flatpak-builder`, Flathub's linter, `flatpak-builder-lint`, and GNOME's runtime and SDK. It runs
`make check-flatpak`; lints both manifests; builds the checkout's, with `make install` in GNOME's
SDK; lints the build and the repository it exports, and the metainfo, its URLs online too, letting
through only what a private repository, and a build that doesn't mirror the screenshots as
Flathub's does, can't pass, which `packaging/flatpak/lint-exceptions.json` lists, and the URLs that
can't be reached; then installs the Flatpak, and, with the fake `tailscaled` listening at
`tailscaled`'s own socket, `/run/tailscale/tailscaled.sock`, runs `--version`, `--disconnect`,
`--connect`, `--exit-node` and `--stop-using-exit-node` in its sandbox, which reaches the socket
through its permission alone, as `/var/run/tailscale`, where Tailspin looks; checks the desktop
file, its actions, GNOME's search provider and the D-Bus service file as Flatpak exports them,
each running Tailspin in its sandbox; and keeps the Flatpak as its `flatpak` artifact, a bundle
that `flatpak install --user tailspin.flatpak` installs. It stops after 30 minutes.

## Layout

- `src/core/`: the local API client, JSON and HTTP parsing, and the models, in plain C
  without GTK.
- `src/ui/`: the GTK 4 and libadwaita interface.
- `tests/`: the unit and integration tests, the fake `tailscaled` they use, the D-Bus daemon's
  config for the tray icon's, the notifier's, the actions', the networks', the search provider's
  and the window's tests, the helpers the first five start it and connect to it with, the window
  test's stand-in for the desktop's notification server, the stand-in for its notification portal
  that the notifier's and the actions' tests use, and the stand-in for NetworkManager that the
  networks' and the window's tests use.
- `data/`: the desktop file, the search provider's file for GNOME's search, the D-Bus service
  file's template, the AppStream metainfo, and Tailspin's icon and its symbolic icon, by the app's
  ID.
- `packaging/`: the recipes for Tailspin's packages, the AUR's, and the Flatpak's manifests, for
  Flathub and for the checkout, with the linter's exceptions CI lets through, which
  [`packaging/README.md`](../packaging/README.md) describes.
