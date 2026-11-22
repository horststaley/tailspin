# Tailspin

Tailspin is an unofficial graphical interface for the Tailscale daemon, `tailscaled`, on
Linux. It is written in C with GTK 4 and libadwaita, and talks to `tailscaled` through its
local API: the Unix socket the `tailscale` command uses.

Tailspin is not made by or affiliated with Tailscale.

## What it does

- Shows whether Tailscale is connected, and connects or disconnects it with a switch.
- Lists this device and the other devices of the tailnet, grouped into exit nodes, online
  devices and offline devices. A search finds devices by name, host name, DNS name or
  Tailscale address, and the Offline Devices section can be hidden.
- Shows each device's DNS name and Tailscale addresses, with buttons to copy them. For the
  other devices it also shows their operating system, owner, connection, traffic, when they
  were last seen, and the subnet routes they serve; for this device, the subnet routes it
  offers and whether they are approved, and it offers another or stops offering one.
- Chooses an exit node or stops using one, and offers this device as an exit node. Use Exit
  Node, in the main menu and the tray's, turns off the exit node in use, and turns on again the
  one `tailscaled` remembers, or else the one it recommends.
- Lists the exit node `tailscaled` recommends, as `tailscale exit-node suggest` gives it, above
  the other exit nodes, right under the Automatic choice, marked Recommended, with a Use button
  that uses it in one click.
- Offers an Automatic choice, at the top of the exit nodes, which has `tailscaled` choose the exit
  node itself: the one it recommends, which it changes as conditions change. That needs
  `tailscaled` 1.86 or newer; with an older one, its page says so where its switch would be.
- For a tailnet with Mullvad's add-on, lists Mullvad's exit nodes by country and city, on a page
  of their own; turning a city on uses one of its servers as the exit node.
- Lists the Tailscale Services this device can reach, between the exit nodes and the devices,
  with `tailscaled` 1.98 or newer. A service's page shows its DNS name and addresses, with
  buttons to copy them, the ports it takes, and the device that hosts it for this device. The
  search finds services by name, DNS name, address or port.
- Pins devices, exit nodes and services to the top of their sections of the list, in the order
  they were pinned, but for Automatic and the recommended exit node, which stay first among the
  exit nodes, with the pin button at the top of their pages. Each account keeps its own
  pins. A search still finds every device and service, and lists the pinned ones it finds first,
  as Pinned, above the sections.
- Turns local network access while using an exit node, subnet routes and the tailnet's DNS
  settings on or off for this device.
- Opens the login page in your browser when this device needs to log in, and logs this
  device out after asking. While it's logged out, changes the control server it logs in to, such
  as a Headscale server, or back to Tailscale's.
- Switches between the Tailscale accounts this device is logged in to, and says how to add
  one.
- Opens Tailscale's admin console in your browser, when the tailnet uses Tailscale's own
  control server.
- Shows the warnings `tailscaled` reports.
- Puts an icon in the desktop's tray, which shows whether Tailscale is connected, and through
  an exit node; its menu shows the window or the mini window, connects or disconnects, turns the
  exit node on or off, shows this device and copies its address, switches accounts and quits.
  While a tray shows the icon, closing the window leaves Tailspin running there.
- A mini window, a compact one in place of the full window, from the main menu, the tray's
  menu or `tailspin --mini-window`: the connection switch, this device's name and address, the
  exit node in use with a menu that picks another, the one Tailscale recommends and Mullvad's
  among them, and the account in use with a menu that switches to another. It opens the full
  window again, and Tailspin remembers which of the two was open last. All of it works from the
  keyboard and reads to screen readers.
- Sends files and folders with Taildrop: from a device's page, by dropping them on it, or by
  naming them on Tailspin's command line. Files sent to this device wait on its page to be
  saved or deleted, or are saved as they come into a folder you choose.
- A preferences window, in the main menu, sets whether the icon goes in the desktop's tray,
  how many seconds apart Tailspin reads `tailscaled`'s state, whether changes are told in
  notifications, and saving received files as they come. Tailspin remembers whether the Offline Devices section is
  hidden.
- Tells, in the desktop's notifications, while no Tailspin window is active: when another app, or
  `tailscaled` itself, connects or disconnects this device; when it needs to log in to its tailnet
  again, as when its key expires; and when files come for it with Taildrop, unless they're saved as
  they come, and these while the mini window is the active one too, as it doesn't show them.
  Clicking one shows the window, the full window at the files received for those, and for a login
  needed. Tailspin finds these as it reads `tailscaled`'s state, so one may come a few seconds
  late.
- Checks the network from this device's page, as `tailscale netcheck` does: whether UDP gets
  through, this device's public IPv4 and IPv6 addresses as the tailnet's DERP servers see it,
  whether that address varies with the server, which port mapping protocols the router offers
  (UPnP, NAT-PMP, PCP), a captive portal, and the latency to each DERP region, the nearest
  first.
- Pings another device from its page a few times, through the part of `tailscaled`'s local API
  that `tailscale ping` uses: how long each reply took, and which way it came, straight from the
  device, with the address it answered from, through a peer relay, or relayed by a DERP server,
  with the server's region. It says when the device is offline or doesn't answer, and when a
  ping gets no reply in time. Pinging can be stopped, and stops when you leave the page.
- Lets scripts and the desktop's launcher connect, disconnect, use an exit node or stop using
  one, and switch accounts: through D-Bus, its command line and its desktop file.
- Follows a policy the computer's administrator sets, which locks or hides choosing exit nodes,
  switching accounts, logging out, the admin console, Taildrop and this device's settings, and
  shows what `tailscaled`'s own system policy sets of these.
- About Tailspin, in the main menu, says what Tailspin is, its license and where it's made, and
  offers troubleshooting text to copy into a bug report: the GTK, libadwaita and GLib versions
  it runs with, and `tailscaled`'s version and state.

## Requirements

- A C compiler, `make` and `pkg-config`.
- GTK 4.14 or newer and libadwaita 1.5 or newer, with their development files. On Debian
  and Ubuntu: `sudo apt install libgtk-4-dev libadwaita-1-dev`.
- Python 3, `dbus-daemon` and `tar`, for the tests only, and `desktop-file-validate`, if it's
  installed, to check the desktop file.

## Build

```sh
make
```

This builds `./tailspin`.

## Test

```sh
make check
```

This first reads every source without `_FORTIFY_SOURCE`, which an optimizing compiler may define,
refusing a function the C and POSIX levels Tailspin builds at don't declare; then it builds
everything, then runs unit tests of the core, of the search, of the accounts' menu labels and the
commands the dialogs give, and of the mini window's menu of exit nodes, and tests that drive the
core, its GLib client (built three times: the second time saving files as on a file system without
`O_TMPFILE` or hard links, the third as on one that can't refuse a rename's replacing a file
either), the window's Taildrop, with a stand-in for the window, and a device page's pings, as its
Ping and Stop buttons start and stop them, against `tests/fake_tailscaled.py`, a fake of
`tailscaled`'s local API. The network check's tests run against the fake's STUN servers, router and
HTTP server, on loopback (127.0.0.1, 127.0.0.2 and ::1), and look names up with a resolver of their
own: they never probe your network's router or Tailscale's servers, nor ask DNS. The tests never
talk to a real `tailscaled`. They are built with AddressSanitizer and UndefinedBehaviorSanitizer.
The tray icon's test starts a D-Bus daemon of its own with `tests/dbus.conf`, on 127.0.0.1, and
stands in for the desktop's tray there; it skips that part if `dbus-daemon` isn't installed. The
actions' test runs each action against the fake, failures too; then, on a bus of its own started
the same way, where it stands in for the Tailspin running, it runs them as `gapplication` and the
command line do, runs `build/test/tailspin` with each action, without a display, handed over or
done alone, hands `--mini-window` over too, and runs the desktop file's actions; with an
administrator's policy, it checks each action it locks or hides is refused, asking `tailscaled`
nothing, each way. On that bus, it also checks that an application runs on till the fake has
answered the actions it was asked for, though its last window closes meanwhile. It too skips the
bus without `dbus-daemon`. The notifier's test, on a bus of its own too, stands in for the
desktop's notification server: it checks what each notification is sent as, each of a kind in place
of the one before, its body as markup only for a server that reads it, and that a click on one
hands its kind back. `build/test/tailspin` is Tailspin built to read the administrator's policy
from `build/test/policy.ini`, not `/etc`, which the tests never touch; the policy's own test reads
missing, unreadable and malformed policies among valid ones in a folder of its own. The core's test
makes a folder's archive, as Taildrop sends one, and unpacks it with `tar`.

```sh
make check-daemon TAILSCALED=unix:PATH
```

This runs a few tests against a real `tailscaled` that listens on the socket `PATH` and has
never logged in, such as a throwaway one started as CI starts it:
`tailscaled --tun=userspace-networking --socket=PATH --statedir=FOLDER --port=0 --no-logs-no-support`.
They only read its state, but for a ping, which, never logged in, it has no device to send to.
Never point them at the `tailscaled` your computer uses.

```sh
make screenshots
```

This saves the window's pages as PNG files in `build/screenshots`, against the fake `tailscaled`:
the tray icon, connected, with two files received, a network check, exit nodes, the one recommended
under Automatic, a device's replies to a ping, Mullvad's exit nodes, with none in use and with one
in use, the Automatic choice, off, on, and with a `tailscaled` too old for it, a service, a peer,
an exit node and a device pinned, a search that finds them, listing them as Pinned, a search, the
main menu, the Add an Account dialog, the preferences window, the About window, the dialog that
offers a subnet route from this device, the question of which device to send a file named on the
command line to, the tray icon's menu as GTK draws it, the mini window, with its exit node menu and
its account menu open, with one of Mullvad's exit nodes in use, and with Tailscale choosing the
exit node itself, the switch to another account, the mini window disconnected, logged out, the
dialog that changes the control server, holding a login whose key expired, the control server
changed, and put back as a login came meanwhile, and needs login; then, with an administrator's
policy that locks what they show, but the exit node, one that hides it all, one that's malformed,
which locks it all, and with `tailscaled`'s own policy, the pages that show what each locks or
hides, the login page among them; and with one that locks Run as Exit Node alone, while this device
offers `0.0.0.0/1`, this device's page, and the dialog that offers a subnet route refusing
`128.0.0.0/1`, which would make it an exit node all the same. It shows the mini window first, before
`tailscaled`'s state is read, as Tailspin does when it was open last. It also checks the tray's
menu, as it goes to the tray, in each state, and the main menu and the pages against the policies,
this device's page with the subnet route it offers too, and tries, through the window, what
Tailspin's policy locks or hides, offering and stopping offering a route among it, and, with Run
as Exit Node locked alone, offering `128.0.0.0/1`, which mustn't ask `tailscaled` anything;
and it checks that the mini window grows to fit its rows as they come, and shows what `tailscaled`
showed; that the keyboard reaches each of its controls; that they have names for screen readers, as
GTK's test accessibility backend keeps them; and that its menus' rows say they're disabled while
the switch to another account is under way. It needs an X display, but no tray. It runs
`build/test/tailspin --socket ADDRESS --screenshot FOLDER`, which saves the pages the window can
show in `FOLDER`, then quits; it only reads `tailscaled`'s state, and keeps Tailspin's own settings
in memory, where it pins the exit node and the device online listed last, with their pages' pin
buttons. `--screenshot` needs `--socket`, so that it never saves your own tailnet's pages by
mistake. With `--screenshot-netcheck=PXP,UPNP,HTTP`, it also checks the network and saves that
page, asking 127.0.0.1 on those ports, where the fake answers, in place of the router's NAT-PMP and
PCP, its UPnP and the DERP servers' plain HTTP. With `--screenshot-ping`, it also presses the Ping
button on the page of the last device listed online, and saves that page with the replies.
Connected, the tests run it again with `--screenshot-switch`, which also switches `tailscaled` to
another saved account, as the main menu does, saves that page, and leaves `tailscaled` on that
account: don't use it on your own. With `--screenshot-control-server=NAME`, logged out, it saves
instead one page, named `NAME`, once it changed the control server to
`https://headscale.example.com` through Change…'s dialog, as you would, which leaves `tailscaled`
on that server unless a login came meanwhile: don't use it on your own either. With
`--screenshot-policy=NAME`, it saves instead the pages that show what the policies lock or hide,
named `NAME` and `NAME-...`, checks them, and tries what Tailspin's policy locks or hides.

```sh
make check-window
```

This runs `build/test/tailspin` with its window against the fake `tailscaled`, on a D-Bus daemon of
its own, where `tests/notifications.c` stands in for the desktop's notification server, with the
tray icon off, but for its sixth run, in settings of its own. It asks Tailspin to connect, as
`gapplication` does, and closes the last window, as Quit does, while the action still reads
`tailscaled`'s state, which the fake answers slowly: Tailspin must run on till the fake has had the
change, and then exit. Run again, with the fake refusing the change, Tailspin must say why in a
notification, then exit; it must send none for an action that succeeds, nor while its window is
open, nor for the command line's actions, which say why themselves. Run three times more, its
window taken for inactive and reading every second, Tailspin must tell of another app's connect and
disconnect, of the files that come, those still waiting with each while its notification shows, and
of the node's key expiring, but not of its own disconnect or connect, nor of a file saved as it
comes, nor of anything with Show Notifications off; and once more, hidden in a tray the stand-in
also stands in for, its window taken for active as GTK before 4.18 keeps one that hid with the
focus, it must tell of another app's connect; and once more, the mini window in use and taken for
active, it must tell of a file that comes, which the mini window doesn't show, but not of another
app's disconnect, nor of the key expiring; and once more, the mini window in use but not active, it
must tell of another app's disconnect; and once more, the full window shown and taken for active,
it must tell of nothing, another app's connect and a file that comes among it. It needs an X
display and `dbus-daemon`.

GitHub Actions runs all four on pull requests and pushes to `main`, with a throwaway
`tailscaled` and Xvfb, and keeps each run's pictures as its `screenshots` artifact.
Each job stops after 30 minutes, and its install of Ubuntu's packages after 20, as a slow
mirror has taken 13 minutes to send them. Each job caches the packages it downloads, so that a
later run downloads only those that Ubuntu has updated since; it gives up on restoring or saving
that cache after 5 minutes, and runs on without it.

`VERIFICATION.md` records what Aristotle, a formal verification agent, is asked to prove about
Tailspin's code, and the results.

## Run

```sh
./tailspin
```

Any user can see the status. Connecting, disconnecting, logging in and out, switching accounts,
changing settings, and sending and receiving files need root or Tailscale's operator, and only
they see the accounts and the files received. To make your user the operator, run this once,
and again after logging out, since `tailscaled` then resets its settings, the operator among
them:

```sh
sudo tailscale set --operator=$USER
```

Each account keeps its own settings, its operator too. To add an account and stay its
operator, log in to it with this command, which also switches to it; Tailspin's main menu then
lists your accounts and switches between them. For an account added otherwise, run the first
command while it's the current one.

```sh
sudo tailscale login --operator=$USER
```

That logs in to Tailscale's control server. For an account on another one, such as Headscale,
add `--login-server=URL`; the menu's Add an Account dialog does so when the account in use is
on one.

While this device is logged out, the login page names the control server Log In uses, and its
Change… takes another server's `https://` address, or Tailscale's again. Tailspin sets it, then
starts `tailscaled`'s login again, which until then still goes to the server it started with. It
needs no command, as long as you're root or the operator, as above, which after logging out takes
running that command once. A device that holds a login keeps its server, as `tailscale up` won't
change it without logging the device in again: one logged in, and one that waits for a login while
it still holds one, as when its key expired or a logout failed partway. Log it out first, or add
an account on the other server.

With a tray, closing the window leaves Tailspin running, with its icon in the tray; activating
the icon, with a click in KDE's tray or a double click in GNOME's, shows the window again, the
mini window if it was the one open last; Open Tailspin, in its menu, shows the full window, and
Mini Window the mini one. Quit, in the main menu or the icon's menu, ends Tailspin.
`./tailspin --hidden` starts it with the window hidden; if no tray shows the icon within 10
seconds, the window shows. Show the Icon in the Tray, in Preferences, takes the icon out of the
tray, or puts it back: without it, closing the window ends Tailspin, and `--hidden` shows the
window at once. A tray that goes away, as GNOME's does while the screen is locked,
leaves a hidden window hidden: starting Tailspin again shows it. The icon is a
StatusNotifierItem, which KDE's tray shows, and GNOME's with the AppIndicator extension, which
Ubuntu turns on. Picked in the icon's menu, This Device shows the window, on this device's page
while connected, or the mini window while it's the one in use, and copies this device's address
once the window has the focus, as a Wayland desktop lets only the window with the focus set the
clipboard; if it doesn't get the focus within a few seconds, the copy buttons are there instead.

Mini Window, in the main menu and the tray icon's menu, shows the mini window in place of the full
one: the connection's state, with its switch, this device's name and address, with a button that
copies it, the exit node in use, and the account in use, while the main menu lists the accounts.
Its menus pick another exit node, or none: the one Tailscale recommends, under Off, while it's
online, then the tailnet's others, in the list's order, the pinned first, and Mullvad's, by
country and city as the Mullvad page lists them; and they switch accounts, as the main menu does:
the same actions the full window, the tray's menu and the command line run. While Tailscale
chooses the exit node itself, the mini window names it after Automatic, as this device's page
does, and its menu checks that node; picking another, or Off, ends Automatic, and turning
Automatic on is the full window's. The button at its top opens the full window again. Tailspin
keeps which of the two was open last, and shows that one as it starts, when it's started again and
when the icon is activated. Closing the mini window does what closing the full window does.
Searching and Preferences, from their shortcuts, and Taildrop's questions, such as which device to
send files named on the command line to, show the full window in the mini window's place; it alone
logs in and out. `./tailspin --mini-window` shows the mini window, in the Tailspin running for the
same `tailscaled` if there's one, through the application's `mini-window` action, which
`gapplication action io.github.horststaley.Tailspin mini-window` runs too. From the keyboard, Tab
goes through the rows, the switch, the copy button and the full window's button, the arrow keys go
from row to row, and Enter opens a row's menu, whose arrow keys pick; screen readers read each row
by its name and what it shows, the switch by the connection's state, and a menu's row as disabled
while an account switch or a logout is under way, when its menu can't open. An
[administrator's policy](#an-administrators-policy) locks or hides its menus as it does the full
window's controls: locked, a menu doesn't open, its button greyed, and its row says why, in a
tooltip and to screen readers; hidden, the exit node's row only names the exit node in use, and
the account's goes.

Taildrop sends files to your own devices, and to others' when your tailnet's access controls
let you; a device's page says when it can't take files, and why. Each device gets one file at a
time, and Tailspin waits for its answer as long as it takes, as it may take minutes to compare
a large file with one it has; a send's cancel button stops it, or, once all of it has gone,
stops the wait, though the device may still keep the file. A file goes under a name the device
takes: characters Taildrop refuses, such as `:` and `*`, become `_`, a long name is cut short,
and for a Windows device, `?` becomes `_` too, and a name Windows keeps for its devices, such
as `con` or `aux.c`, gets a `_`. Tailspin doesn't carry Unicode's tables, so a name with a
character Unicode hasn't assigned is still refused. Only files and folders go, not named pipes,
sockets or devices. A folder goes as one archive, `FOLDER.tar`, of its files, folders and
links, with their permissions, but not their owners, nor setuid, setgid or sticky bits; one
holding something Tailspin can't read isn't sent, and the message names it.
`./tailspin FILE...` asks which device to send the files to, waiting while Tailscale starts up
and connects, and so does a Tailspin started again with files. Files sent to this device wait
on its page till you save or delete them; saving never replaces a file, as one with the same
name gets a number, nor saves one twice, as one the same to the byte is taken for it, and
`tailscaled` deletes its copy once the file is on the disk. `tailscaled` keeps each account's
files apart, under the same names, so a file is saved, and deleted, only while Tailscale is on
the account it came to: if Tailscale switches meanwhile, a save keeps `tailscaled`'s copy, and
a delete isn't made. A save cut short leaves nothing in the folder where its file system can
hold a file without a name till it's whole, as ext4, XFS, Btrfs and tmpfs can. Save Them as
They Come saves them into a folder you choose as they arrive, but for those whose names start
with a dot, hidden as a home folder's settings files are, which Save… saves; Tailspin keeps
that folder in `~/.config/tailspin/settings.ini`, as a `file:` URI if its name isn't UTF-8, and
leaves a file there it can't read as it is. A file it couldn't save that way isn't saved that
way again while it waits on the page, which says why, till you choose the folder again; nor is
one whose save you cancelled, which Tailspin forgets when it starts again or switches accounts,
nor one it saved but whose copy `tailscaled` kept; turning it off drops the saves that haven't
started. Preferences has the same switch, Save Received Files as They Come.

Tailspin keeps its settings in `~/.config/tailspin/settings.ini`, a key file it writes as they
change: in its `General` group, `TrayIcon`, `ShowOfflineDevices` and `Notifications`, true unless
set to false, `MiniWindow`, false unless set to true, and `RefreshSeconds`, from 1 to 60, 5 unless
set; in its `Taildrop` group, `ReceiveFolder`; and in a `Pins ACCOUNT` group for each account,
`Pinned`, a list of the pinned devices' stable IDs and services' names, in the order pinned.
`ACCOUNT` is the account's user ID and its tailnet's name, as `tailscaled`'s status gives them,
then, for a control server other than Tailscale's, the server's URL without a slash at its end,
each after a space, with `[`, `]`, `%`, control characters and characters past ASCII written as
`%XX`. It reads the file as it starts, and a value it can't read is as if unset. Each change reads
the file again and writes that setting alone, a pin its account's list with that one change, so two
Tailspins, or your own edits to the file, don't undo each other's; a file that's a symbolic link,
as dotfiles kept elsewhere are, stays one, and its target is written, keeping its mode. A change
that can't be written, as to a file Tailspin can't read, which it leaves as it is, doesn't happen,
and a message says why; Show Offline Devices still shows or hides them, and Mini Window still shows
the mini window, till Tailspin ends.

The pin button, at the top of another device's page or a service's, pins it to the top of its
section of the list, Exit Nodes, Services, Online Devices or Offline Devices, with a pin beside its
name: the pinned ones come first, in the order they were pinned, then the others as before; among
the exit nodes, Automatic and the one `tailscaled` recommends stay above them, a pinned one that's
recommended among them.
Pressed again, it unpins it. A device keeps its pin by its stable ID, so renaming it keeps it, and
a service by its name, such as `svc:web`. Each account keeps its own pins, so a device pinned in
one tailnet isn't pinned in another, and they stay when this device joins the account again, as
after `tailscaled`'s state is lost. A pinned device that leaves the tailnet, or a service
`tailscaled` no longer lists, is unpinned without a word, in the file too where it can be
written; one of Mullvad's exit nodes, which the list shows only while it's in use or recommended,
keeps its pin while the tailnet has it. While a search has a word in it, the pinned devices and
services it finds come first, under Pinned, above the sections, in the order they were pinned,
and the others it finds follow in their sections.

Check, in the Network group of this device's page, checks the network, as `tailscale netcheck`
does, in at most about five seconds, after up to two seconds looking up, all at once, the DERP
servers the tailnet's map names without an address: Tailspin sends STUN requests to the DERP
servers of the tailnet's map, up to three to each region over IPv4 and IPv6, a tenth of a second
apart, and waits up to three seconds for every region to answer; meanwhile it asks your router,
the default route's gateway if it and this device's address are private, whether it offers
NAT-PMP, PCP or UPnP, which UPnP's discovery also asks of the local network's multicast group.
Unless three regions, or all of them, have answered after a fifth of a second, it also asks up
to five DERP servers that answer plain HTTP for a page: an answer other than theirs means a
captive portal, as on a hotel's Wi-Fi, intercepts the traffic; if none of the map's servers
answers plain HTTP, the page says nothing of captive portals. If no region answers over UDP,
each region's latency is the round trip of such a request to one of its servers, counted only if
the server's own answer comes back, where `tailscale netcheck` times an HTTPS request; else the
time a TCP connection to its DERP server takes, over IPv4 or IPv6, which a box on the way may
answer instead, so the page says it's the time to connect, and names no nearest region by it.
All of it goes out by the default route's interface, IPv4's, else IPv6's, as
`tailscale netcheck` does, so that with an exit node in use it measures this device's network,
not the exit node's; that needs Linux 5.7 or newer, and a default route in the main routing
table, and otherwise the probes go where the routes take them. Tailspin checks only when you
ask, and drops the result when you switch to another account, whose tailnet may have other DERP
servers.

Ping, on another device's page, pings it four times through `tailscaled`, with the request
`tailscale ping` sends, at the device's first Tailscale address: each a second after the reply
to the one before, or at once after one that got no reply within five seconds. Each reply shows
how long it took and which way it came: straight from the device, with the address and port it
answered from; through a peer relay, another device that relays traffic for the tailnet; or
relayed by one of the tailnet's DERP servers, with its region, as `tailscaled`'s DERP map names
it. Stop stops pinging, as does leaving the page: showing another one, hiding or closing the
window, or, in a narrow window, going back to the list of devices. Mullvad's exit nodes don't
answer Tailscale's pings, so their pages offer none.

Mullvad's exit nodes, which `tailscaled` lists by the hundred for a tailnet with Mullvad's
add-on, stay out of the sidebar's devices, as `tailscale status` leaves them out, but for the one
in use and the one `tailscaled` recommends. Mullvad, among the exit nodes, leads to their page,
which lists them by country and city, as `tailscale exit-node list` groups them. Turning a city
on uses its online server with the highest priority the control server gives it, else its server
with the highest priority; each city shows which server that is, or the one in use. Turning it
off stops using an exit node.

`tailscaled` 1.98 and newer list the Tailscale Services the tailnet's access controls let this
device reach; with an older one, Tailspin lists none. `tailscaled` doesn't say which devices host
a service, but the control server routes a service's addresses to a device that hosts it, and a
service's page names the devices whose routes hold them. Where several devices host a service,
the control server routes each device to one of them, so the page names that one alone; while it
routes this device to none, the page says so. A host's own page leaves a service's addresses
out of its subnet routes, where the control server can list them. Creating and changing services
is the admin console's.

Use Exit Node turns the exit node in use off, and back on: `tailscaled` remembers the one
Tailspin turned off, but forgets it when something else clears the exit node, such as
`tailscale set --exit-node=`. That needs `tailscaled` 1.64 or newer; with an older one, Tailspin
still stops using an exit node, but `tailscaled` forgets it. When it remembers none, Use Exit
Node turns on the one it recommends instead, and with neither, it's greyed out. Turned off while
`tailscaled` chose the exit node itself, it has `tailscaled` choose again, but only while it
recommends one: else it's greyed out too, as `tailscaled` would block internet traffic till it
could choose one.

`tailscaled` 1.66 and newer recommend an exit node, as `tailscale exit-node suggest` does: of the
exit nodes the control server marks for it, online ones from 1.86 on, one whose home DERP region is
the nearest, or else, as Mullvad's have none, one of the nearest, with the highest priority; an
older `tailscaled` may recommend one that's offline, which Tailspin counts as none: it marks no
exit node, and Use Exit Node passes it by. Each action asks for it as it reads `tailscaled`'s
state. For its window and menus, Tailspin asks as `tailscaled`'s state changes; while connected, as
the exit node in use changes, as when Automatic moves to another, as the node it recommended goes
offline, or, with none recommended, as another exit node comes online, and else once a minute; and
when you refresh, as each answer can cost a line in `tailscaled`'s log. It asks in every state but
those that need a login or an admin's approval, as `tailscaled` keeps its network map while
disconnected and while connecting again. It lists the node above the other exit nodes, right under
Automatic, marked Recommended, with a Use button that turns it on, hidden while it's in use. With
an older `tailscaled`, or one that has none to recommend, as before it has a network map, no exit
node is marked. Automatic, at the top of the exit nodes, has `tailscaled` 1.86 or newer choose the
exit node itself, as `tailscale set --exit-node=auto:any` does: it uses the one it recommends, and
moves to another as that changes, such as when it goes offline. Until it has one to recommend,
`tailscaled` keeps the exit node in use, or, without one, blocks internet traffic, so Tailspin
turns Automatic on, from its switch, the command line or D-Bus, only while `tailscaled` recommends
an exit node, and the switch says so while it waits for one. Nor does it while this device offers
to be an exit node: `tailscaled` would take it, then refuse every change till this device stops one
or the other. Choosing an exit node, or turning Automatic off, which stops using an exit node, ends
it. With an older `tailscaled`, Automatic's page says so where its switch would be. An
administrator's policy that locks choosing exit nodes locks Automatic's switch and the Use button
too, saying why; one that hides it hides them, and Automatic's row with them, but keeps the exit
nodes listed, the one recommended still marked.

This device's page offers one subnet route at a time, and keeps the routes it offers and the
default routes of Run as Exit Node, where `tailscale set --advertise-routes` puts the routes it's
given in place of the other subnet routes; each route it offers has a button that stops offering
it. Tailspin takes the network as `tailscale set` does: an address and a prefix length, with none
of the address's bits set past it, and, in the 4via6 range `fd7a:115c:a1e0:b1a::/64`, at least a
/96 with a site ID of `0xffff` or less. It refuses a default route, which Run as Exit Node offers
with the other, and one this device offers already, and, while an [administrator's
policy](#an-administrators-policy) locks Run as Exit Node, one that would make this device an exit
node all the same. A route offered waits for the control server to approve it. These buttons, and
Run as Exit Node, edit the list of routes as the window shows it, so until the window shows the last
change made, they don't, and say so.

Tailspin talks to `/var/run/tailscale/tailscaled.sock` unless you pass `--socket` or set
`TAILSPIN_SOCKET` to another address: an absolute socket path, `unix:PATH`, or `tcp:IP:PORT`
with a numeric IP (`[::1]` for IPv6). A `tcp:` address reaches a local API over TCP; the tests
use that to reach the fake. Tailspin runs once for each address: started
again with the same address, it shows the window of the Tailspin already running, hidden in
the tray or not, and with another address, it runs on its own, so it never hands over to a
Tailspin that talks to another daemon. With `--screenshot`, it always runs on its own.

## Scripts and the desktop

Tailspin's window, menus and tray icon connect, disconnect, use exit nodes and switch accounts
through one set of actions, which scripts can run too, through D-Bus or the command line, and so
can the desktop's launcher, through Tailspin's desktop file:

| Action | On D-Bus | On the command line |
| --- | --- | --- |
| Connect to the tailnet | `connect` | `--connect` |
| Disconnect from it | `disconnect` | `--disconnect` |
| Turn the exit node back on, or else the one `tailscaled` recommends, as Use Exit Node does | `use-exit-node` | `--use-exit-node` |
| Use a device as exit node: its name, MagicDNS name, host name or Tailscale address; or `auto:any`, to have `tailscaled` choose it, as Automatic does | `exit-node`, with the device as a string | `--exit-node=DEVICE` |
| Stop using the exit node | `stop-using-exit-node` | `--stop-using-exit-node` |
| Switch to an account: its name, its name and tailnet as the menu lists them, or its ID | `switch-account`, with the account as a string | `--switch-account=ACCOUNT` |

Whoever asks for an action, Tailspin runs on till `tailscaled` has answered it, though its last
window closes meanwhile. If the action fails then, with no window left to say why in, a desktop
notification says it in the window's stead, as `--notify` does, and no window opens for it. That's
for the failures the window would have shown: those of D-Bus, the window's switches and menus, and
the tray's menu. The command line says why for its own actions itself, window or not: a plain
`tailspin --connect` on stderr alone, and one with `--notify`, as the desktop file's actions run
it, in a notification of its own too, so a launcher action that fails gets one notification, not
two.

On the command line, the action goes to the Tailspin running for the same `tailscaled`, which
does it, or, if none is running, the command does it itself, without a window. It prints nothing
once the action is done. When the action can't be done, it says why and exits with status 1:

- `tailscaled` can't be reached, or refuses it;
- you're neither root nor Tailscale's operator: it gives the command that makes you the operator;
- this device isn't logged in, or waits for an admin of its tailnet to approve it, which
  connecting and the exit node need;
- no device goes by that name or address, the one that does offers no exit node, or more than one
  exit node goes by that name: give its MagicDNS name or address;
- for `auto:any`, `tailscaled` is older than 1.86 or recommends no exit node now, or this device
  offers to be an exit node; for `--use-exit-node`, `tailscaled` recommends no exit node that's
  online, and remembers none, or remembers it chose the exit node itself;
- no account goes by that name, or more than one does: add the tailnet, or, for accounts alike in
  that too, give the ID it lists;
- the computer's administrator doesn't allow it: see [An administrator's
  policy](#an-administrators-policy).

Case doesn't count in names, and a MagicDNS name may end with its dot. `--use-exit-node` turns
back on the exit node turned off last, which `tailscaled` remembers; if it remembers none, it
turns on the one `tailscaled` recommends. An action goes alone, without files to send. With
`--notify`, as the desktop file's actions give it, the command also says why an action failed in
a desktop notification; on a desktop that shows none, the Tailspin running says it in its window
instead.

```sh
tailspin --connect
tailspin --exit-node=exit-amsterdam
tailspin --exit-node=100.100.3.3
tailspin --exit-node=auto:any
tailspin --stop-using-exit-node
tailspin --switch-account='alex@example.com (Work)'
tailspin --connect --notify
```

```console
$ tailspin --exit-node=laptop
tailspin: Couldn't change the exit node: "laptop" doesn't offer an exit node.
```

On D-Bus, the Tailspin running offers them as its application's actions, which `gapplication`
runs; scripts can activate them with any D-Bus library. A device or an account goes as a GVariant
string, in single quotes:

```sh
gapplication action io.github.horststaley.Tailspin connect
gapplication action io.github.horststaley.Tailspin exit-node "'exit-amsterdam'"
gapplication action io.github.horststaley.Tailspin switch-account "'alex@example.com'"
```

When an action asked for over D-Bus can't be done, the Tailspin running says why in its window,
and asks the desktop to bring the window forward, as for its own menus; with no window open, it
says why in a desktop notification. It leaves the command line's to the command line, unless that
was asked to notify and the desktop shows no notifications. D-Bus gets no answer once the action
is done, so a script that needs the error, or an exit status, uses the command line.
`io.github.horststaley.Tailspin` is the ID of the Tailspin that talks to the default socket; one
started with another address has an ID of its own, ending in `.Socket_` and a checksum, which
`busctl --user list | grep Tailspin` shows. The command line, given the same `--socket`, finds
it.

`data/io.github.horststaley.Tailspin.desktop` puts Connect, Disconnect and Use Exit Node in the
menu the desktop's launcher shows for Tailspin, as GNOME's dash and KDE's application launcher
do. Each runs the command line with `--notify`, so it goes to the Tailspin running, if one is,
and a failure shows in a notification, or, on a desktop that shows none, in that Tailspin's
window. Until Tailspin comes packaged, put `tailspin` in a folder on your `PATH`, such as
`~/.local/bin`, and copy the desktop file into `~/.local/share/applications`.

## An administrator's policy

The administrator of a computer can lock or hide parts of Tailspin for all its users, in
`/etc/tailspin/policy.ini`, a file root owns, which every user can read but not change. Like
`~/.config/tailspin/settings.ini`, it's a key file; it has one group, `Policy`, whose keys name
what Tailspin can lock or hide, each set to `show`, as without a policy, `lock`, which leaves it
in sight but locked, saying why, or `hide`, which takes it out of sight. A locked switch says
why in its place, and a locked menu item in a line under it. Tailspin refuses what's locked or
hidden in its window, its menus and the tray's, and over D-Bus and the command line, which says
why and exits with status 1. To keep its users on the exit node and the account the
administrator chose, out of the admin console, and from sending or saving files:

```ini
# /etc/tailspin/policy.ini
[Policy]
ExitNodesPicker=lock
Accounts=lock
LogOut=lock
AdminConsole=hide
Taildrop=hide
```

Put it there readable by all, as `sudo install -D -m 644 policy.ini /etc/tailspin/policy.ini`
does: a policy only root can read locks all it could for everyone else, as it can't be read.

| Key | What it locks or hides |
| --- | --- |
| `ExitNodesPicker` | Choosing an exit node, or none: Use This Exit Node on a device's page, Mullvad's exit nodes, Automatic, the recommended exit node's Use button, Use Exit Node in the menus, the mini window's exit node menu, and `exit-node`, `auto:any` too, `use-exit-node` and `stop-using-exit-node` |
| `Accounts` | Switching accounts, and the Add an Account dialog: the accounts in the menus, the mini window's too, and `switch-account` |
| `LogOut` | Log Out, in the main menu |
| `AdminConsole` | Open the Admin Console, in the main menu |
| `Taildrop` | Sending files, from a device's page, by dropping them on it, or by naming them on the command line, and saving or deleting the files received, by hand or as they come |
| `RunExitNode` | Run as Exit Node, on this device's page, and, in Offer…'s dialog, a subnet route that would make this device an exit node all the same, as below |
| `OfferRoutes` | Offer… and Stop Offering for subnet routes, on this device's page, which still lists the routes it offers |
| `LocalNetworkAccess` | Allow Local Network Access, on this device's page |
| `SubnetRoutes` | Use Subnet Routes, on this device's page |
| `TailscaleDNS` | Use Tailscale DNS, on this device's page |
| `ControlServer` | Change…, on the login page, which changes the control server Log In uses |

`ExitNodesPicker`, `AdminConsole` and `RunExitNode` are the names of Tailscale's own system
policies for the same parts of its apps, and `show` and `hide` mean what they mean there; `lock`
is Tailspin's. Tailscale has none for accounts, logging out, Taildrop, offering subnet routes or
changing the control server: their keys, `OfferRoutes` and `ControlServer` too, are Tailspin's
own. For local network
access, subnet routes and DNS, its policies (`ExitNodeAllowLANAccess`, `UseTailscaleSubnets` and
`UseTailscaleDNSSettings`) set the setting itself, which `tailscaled` enforces, as below, rather
than show or hide a switch; so the keys for those switches are Tailspin's. A locked switch shows
its setting as it is, and what's locked stays as it was: a locked exit node stays in use, or off.

Run as Exit Node offers both default routes, `0.0.0.0/0` and `::/0`, but subnet routes that cover
every IPv4 address between them, or every IPv6 one, as `0.0.0.0/1` and `128.0.0.0/1` do, make this
device an exit node all the same, once the tailnet approves them, for the devices that use its
subnet routes. So while `RunExitNode` is locked or hidden, Offer…'s dialog refuses a default route,
and a route that would have the routes this device offers cover every address of its family, which
they don't yet, saying why, and so does the window as it offers one. It counts every address,
however the routes overlap and however small they are, so that many small routes count as one large
one. Routes that leave out even one address aren't refused, though they can carry all the internet
traffic an exit node would: `2000::/3` holds every public IPv6 address, and `0.0.0.0/1`,
`128.0.0.0/2` and `192.0.0.0/3` every IPv4 address but multicast and reserved ones. So locking
`RunExitNode` alone doesn't keep this device from carrying that traffic: to keep it from offering
any route, lock `OfferRoutes` too. The lock leaves the routes offered as they are, as it leaves Run
as Exit Node's switch: if they covered every address of a family before it came, another route of
that family isn't refused, and Stop Offering still stops each. It holds Tailspin alone, as every
lock does: the `tailscale` command isn't Tailspin's to lock, and `tailscale set --advertise-routes`
or `--advertise-exit-node` still offers such routes, as root or Tailscale's operator.

Tailspin reads the policy each time it reads `tailscaled`'s state, as each action starts, and as
you use, in its window, anything it could lock. Without it, nothing changes. One that's there, a
link to it too, but can't be read, or isn't a valid policy, locks all it could lock, and a banner
over the window's pages says which file, and what's wrong with it, so that a mistake never
quietly lifts a lock: a typo in a key, a group or a value, a key Tailspin doesn't know, one set
twice, one in another language, as `LogOut[de]`, or no `Policy` group at all, as in a file left
empty. So does something in its way: a link to a
file that isn't there, a file where its folder should be, or a link to a folder that isn't there,
as before a disk is mounted. Keys and values are written as above, case and all, though a value
may have spaces around it.

A lock holds Tailspin alone: the `tailscale` command, and other clients of `tailscaled`, can still
change what it locks, as root or Tailscale's operator. `tailscaled` itself enforces the settings
of a system policy of its own, which a `tailscaled` new enough to have the `--syspolicy-file`
option reads from `/etc/tailscale/syspolicy.json`, unless the option names another file. Of
those, Tailspin shows what sets what its own policy could lock, rather than locking it again, as
locked, saying which setting does, and leaves refusing changes to `tailscaled`: the exit node,
`ExitNodeID`, a device's or `auto:any` for `tailscaled` to choose it, or `ExitNodeIP`, unless
`ExitNode.AllowOverride` lets users choose another; `AlwaysOn.Enabled`, which keeps the device
connected, so that it can't log out; `AdvertiseExitNode`, `ExitNodeAllowLANAccess`,
`UseTailscaleSubnets` and `UseTailscaleDNSSettings`, set to `always` or `never`; and `LoginURL`,
which names the control server, in place of the one the user sets. It reads them
through the local API (`/localapi/v0/policy/`). `tailscaled` doesn't enforce its settings for
Tailscale's apps, such as `ExitNodesPicker` or `AdminConsole`, so Tailspin doesn't read those
there: set them in its own file.

## Layout

- `src/core/`: the local API client, JSON and HTTP parsing, and the models, in plain C
  without GTK.
- `src/ui/`: the GTK 4 and libadwaita interface.
- `tests/`: the unit and integration tests, the fake `tailscaled` they use, the D-Bus daemon's
  config for the tray icon's, the actions' and the window's tests, and the window test's stand-in
  for the desktop's notification server.
- `data/`: the desktop file.
