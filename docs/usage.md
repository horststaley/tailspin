# Using Tailspin

Tailspin is an unofficial graphical interface for the Tailscale daemon, `tailscaled`, on
Linux. It is written in C with GTK 4 and libadwaita, and talks to `tailscaled` through its
local API: the Unix socket the `tailscale` command uses.

Tailspin is not made by or affiliated with Tailscale.

## What it does

- Shows whether Tailscale is connected, and connects or disconnects it with a switch.
- Shows a change as it happens, as `tailscaled` tells of it, from 1.34 on, or from 1.44 on for a
  user who isn't root or Tailscale's operator: in the window, the mini window, the tray and the
  notifications. It reads every few seconds what `tailscaled` doesn't tell of as it changes, such
  as each device's connection and traffic, and devices that change all the time no more often than
  that; with an older `tailscaled`, all of its state.
- Lists this device and the other devices of the tailnet: the exit nodes, then the others by the
  person who owns each, as `tailscaled`'s status names them, this device's owner first, then the
  other people by name, then the tagged devices. Each group lists its devices online first, then
  those offline, their names dimmed. A search finds devices by name, host name, DNS name,
  Tailscale address or their owner's name, and the devices offline can be hidden.
- Collapses a group with a click on its heading, or Enter or Space on it, and expands it again the
  same way; the heading says how many of its devices are online. Each account keeps its own
  groups collapsed. A search finds a collapsed group's devices all the same.
- Shows each device's DNS name and Tailscale addresses, with buttons to copy them. For the
  other devices it also shows their operating system, owner, connection, traffic, when they
  were last seen, and the subnet routes they serve; for this device, the subnet routes it
  offers and whether they are approved, and it offers another or stops offering one.
- Graphs the traffic received from each other device and sent to it over the last hour, from the
  counters `tailscaled` gives as Tailspin reads them, with how fast each goes now and a summary that
  screen readers read. Nothing of it is written to disk.
- Chooses an exit node or stops using one, and offers this device as an exit node. Use Exit
  Node, in the main menu and the tray's, turns off the exit node in use, and turns on again the
  one `tailscaled` remembers, or else the one it recommends.
- Lists the exit node `tailscaled` recommends, as `tailscale exit-node suggest` gives it, above
  the other exit nodes, right under the Automatic choice, marked Recommended, with a Use button
  that uses it in one click.
- Offers an Automatic choice, at the top of the exit nodes, which has `tailscaled` choose the exit
  node itself: the one it recommends, which it changes as conditions change. That needs
  `tailscaled` 1.86 or newer; with an older one, its page says so where its switch would be.
- Turns the exit node on as the computer joins a network you don't trust, and off as it joins
  one you trust, following NetworkManager while Tailspin runs, with only its icon in the tray too:
  Preferences marks the networks, Wi-Fi networks by name and wired ones by connection, and chooses
  the exit node untrusted ones turn on, Automatic unless you choose another. It says what it did in
  the window and in a notification.
- For a tailnet with Mullvad's add-on, lists Mullvad's exit nodes by country and city, on a page
  of their own; turning a city on uses one of its servers as the exit node.
- Lists the Tailscale Services this device can reach, between the exit nodes and the devices,
  with `tailscaled` 1.98 or newer. A service's page shows its DNS name and addresses, with
  buttons to copy them, the ports it takes, and the device that hosts it for this device. The
  search finds services by name, DNS name, address or port.
- Shares a web server that runs on this device, from the Web Sharing page, under this device in the
  list: with the tailnet, over HTTPS at this device's name, through Tailscale Serve, or with anyone
  on the internet, through Funnel. It lists what this device shares, what other apps, such as the
  `tailscale` command, shared too, each with its link and a button that copies it, and stops
  sharing each; and says why it can't share, when it can't.
- Shares folders on this device with the tailnet through Taildrive, from the File Sharing page,
  under Web Sharing in the list, with `tailscaled` 1.64 or newer: shares a folder, named after it,
  renames a share and stops one; and opens the folders other devices share with this one in the
  desktop's file manager, through GVfs. It says why it can't, when the tailnet's policy doesn't let
  this device share folders, or open other devices'.
- Pins devices, exit nodes and services to the top of their sections of the list, or of their
  group's devices online or offline, in the order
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
- Opens a terminal on another device that runs Tailscale SSH, from its page, logged in to it with
  `ssh` as the user you choose, which Tailspin keeps for each device: the terminal the desktop
  prefers, through `xdg-terminal-exec`, else the first of a few common ones it finds.
- A preferences window, in the main menu, sets whether the icon goes in the desktop's tray, how many
  seconds apart Tailspin reads what `tailscaled` doesn't tell of as it changes, and devices that
  change all the time, or all of its state while it can't tell, whether changes are told in
  notifications, and saving received files as they come; and, on its Networks page, which networks
  you trust, and the exit node for those you don't. Tailspin remembers whether the devices
  offline are hidden.
- Tells, in the desktop's notifications, while no Tailspin window is active: when another app, or
  `tailscaled` itself, connects or disconnects this device; when it needs to log in to its tailnet
  again, as when its key expires; when a network's mark turns the exit node on or off, or fails
  to; and when files come for it with Taildrop, unless they're saved as they come, and these while
  the mini window is the active one too, as it doesn't show them.
  Clicking one shows the window, the full window at the files received for those, and for a login
  needed; on GNOME, the click brings it forward only once Tailspin's desktop file is installed, as
  `make install` installs it, since GNOME hands a click's activation token only to an app whose
  desktop file it finds. Tailspin hears of these as `tailscaled` tells of them, at once; with a
  `tailscaled` older than 1.34, or while it can't hear of changes as they happen, as it reads
  `tailscaled`'s state, so one may come a few seconds late then.
- Watches the devices you choose, with the Watch switch on their pages, and tells, in the desktop's
  notifications, when one comes online, goes offline, or its connection changes between direct,
  through a peer relay, and relayed by a DERP server, once the change has lasted a minute: one
  undone sooner isn't told. A device that comes online with no traffic to it from this device is
  told once it has stayed online 15 minutes, so a sleeping laptop's brief wakes aren't. It does
  while only the tray icon shows Tailspin, and while the mini window is the active one, but not
  while the full window is. Each account keeps its own devices watched.
- Checks the network from this device's page, as `tailscale netcheck` does: whether UDP gets
  through, this device's public IPv4 and IPv6 addresses as the tailnet's DERP servers see it,
  whether that address, or its port, varies with the server, which port mapping protocols the
  router offers (UPnP, NAT-PMP, PCP), a captive portal, and the latency to each DERP region, the
  nearest first.
- Pings another device from its page a few times, through the part of `tailscaled`'s local API
  that `tailscale ping` uses: how long each reply took, and which way it came, straight from the
  device, with the address it answered from, through a peer relay, or relayed by a DERP server,
  with the server's region. It says when the device is offline or doesn't answer, and when a
  ping gets no reply in time. Pinging can be stopped, and stops when you leave the page.
- Checks the connection to another device from its page: whether it's direct or relayed, and
  through which DERP region or peer relay; and when it's relayed, the likely reason, from this
  device's network check: UDP blocked, an address or port that varies with the server (a hard
  NAT), or no port mapping on the router, with what to try, such as allowing outgoing UDP or
  turning on UPnP or NAT-PMP. When the check can't tell, it says so.
- Lets scripts and the desktop's launcher connect, disconnect, use an exit node or stop using
  one, and switch accounts: through D-Bus, its command line and its desktop file.
- Lets GNOME's Activities search find the tailnet's devices and services, with their addresses,
  open their pages and copy their addresses, starting Tailspin in the background while it isn't
  running.
- Follows a policy the computer's administrator sets, which locks or hides choosing exit nodes,
  switching accounts, logging out, the admin console, Taildrop and this device's settings, and
  shows what `tailscaled`'s own system policy sets of these.
- About Tailspin, in the main menu, says what Tailspin is, its version, its license and where it's
  made, and offers troubleshooting text to copy into a bug report: Tailspin's version, the GTK,
  libadwaita and GLib versions it runs with, and `tailscaled`'s version and state.
  `tailspin --version` prints its version too.

## Run

```sh
./tailspin
```

That runs it from the checkout; once [installed](../README.md#install), it's `tailspin`, and among
your apps. In a Flatpak, `flatpak run io.github.horststaley.Tailspin` runs it, and [Tailspin in a
Flatpak](flatpak.md) says what works differently there, and what can't work.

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

Tailspin follows `tailscaled`'s event stream, as `tailscale status --watch` does, from `tailscaled`
1.34 on, or from 1.44 on for a user who isn't root or Tailscale's operator, so the window, the mini
window, the tray and the notifications show a change as it happens: `tailscaled`'s state and
settings, a login needed or finished, the devices that join or leave the tailnet, or come online or
go offline, the files that come, the problems it reports, the exit node it recommends, and, from
1.102 on, its system policy. Refresh Every, in Preferences, also sets how often Tailspin reads
devices that change all the time, as on a large tailnet: the first change after a quiet spell shows
at once, and the changes that come within Refresh Every's seconds of it come together, every 5
seconds unless set otherwise. `tailscaled`'s state and settings, logins, files, problems and its
policy are always read at once. What the stream doesn't carry, Tailspin reads that often too, or as
it reads what the stream says changed meanwhile: which way traffic to each device goes, whether any
goes, and the bytes counted for it, which the traffic graph samples; what this device shares; the
files waiting, as another app may save or delete one unsaid; and, before 1.102, `tailscaled`'s
system policy. It reads all of `tailscaled`'s state once a minute too, for what the stream never
tells, such as an account another app removed, or a message `tailscaled` dropped. With an older
`tailscaled`, or while the stream is down, as while `tailscaled` restarts, Tailspin reads all of its
state that often instead, as Refresh Every's subtitle says, with why, and tries the stream again a
second later, then twice as long each time, up to a minute, or at once as `tailscaled` answers
again.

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
[administrator's policy](admin-policy.md) locks or hides its menus as it does the full
window's controls: locked, a menu doesn't open, its button greyed, and its row says why, in a
tooltip and to screen readers; hidden, the exit node's row only names the exit node in use, and
the account's goes.

Taildrop sends files to your own devices, and to others' when your tailnet's access controls let
you; a device's page says when it can't take files, and why. Each device gets one file at a time,
and Tailspin waits for its answer as long as it takes, as it may take minutes to compare a large
file with one it has; a send's cancel button stops it, or, once all of it has gone, stops the wait,
though the device may still keep the file. A file goes under a name the device takes: characters
Taildrop refuses, such as `:` and `*`, become `_`, a long name is cut short, and for a Windows
device, `?` becomes `_` too, and a name Windows keeps for its devices, such as `con` or `aux.c`,
gets a `_`. Tailspin doesn't carry Unicode's tables, so a name with a character Unicode hasn't
assigned is still refused. Only files and folders go, not named pipes, sockets or devices. A folder
goes as one archive, `FOLDER.tar`, or `_.tar` for the root folder, of its files, folders and links,
each under the folder's name, with their permissions, but not their owners, nor setuid, setgid or
sticky bits; one holding something Tailspin can't read isn't sent, and the message names it.
`./tailspin FILE...` asks which device to send the files to, waiting while Tailscale starts up and
connects, and so does a Tailspin started again with files. Files sent to this device wait on its
page till you save or delete them; saving never replaces a file, as one with the same name gets a
number, but on a file system with neither hard links nor a rename that refuses to replace one, where
a file made under that name in the moment between Tailspin's check and its rename is replaced. Nor
does it save a file twice, as one the same to the byte is taken for it, and `tailscaled` deletes its
copy once the file is on the disk. `tailscaled` keeps each account's files apart, under the same
names, so a file is saved, and deleted, only while Tailscale is on the account it came to, and files
go only while it's on the account they were sent on: if Tailscale switches meanwhile, a save keeps
`tailscaled`'s copy, and a delete or a send isn't made, nor is any while Tailspin couldn't read
which account Tailscale was on. Tailscale's requests for files name no account, though, so a switch
in the moment between Tailspin's check and its request goes unseen; and they name a file by its name
alone, so a file another program deleted, and a new one of the same name that came meanwhile, is
saved or deleted in its place. A save cut short leaves nothing in the folder where its file system
can hold a file without a name till it's whole, as ext4, XFS, Btrfs and tmpfs can. Save Them as They
Come saves them into a folder you choose as they arrive, but for those whose names start with a dot,
hidden as a home folder's settings files are, which Save… saves; Tailspin keeps that folder in
`~/.config/tailspin/settings.ini`, as a `file:` URI if its name isn't UTF-8, and leaves a file there
it can't read as it is. A file it couldn't save that way isn't saved that way again while it waits
on the page, which says why, till you choose the folder again, but for one it couldn't save as it
couldn't read Tailscale's account, which it saves again once it can; nor is one whose save you
cancelled, which Tailspin forgets when it starts again or switches accounts, nor one it saved but
whose copy `tailscaled` kept; turning it off drops the saves that haven't started. Preferences has
the same switch, Save Received Files as They Come.

Tailspin keeps its settings in `~/.config/tailspin/settings.ini`, or in a Flatpak in
`~/.var/app/io.github.horststaley.Tailspin/config/tailspin/settings.ini`, a key file it writes as
they change: in its `General` group, `TrayIcon`, `ShowOfflineDevices` and `Notifications`, true unless
set to false, `MiniWindow`, false unless set to true, and `RefreshSeconds`, from 1 to 60, 5 unless
set; in its `Taildrop` group, `ReceiveFolder`; in its `Networks` group, `Trusted` and `Untrusted`,
lists of the networks marked, each `wifi:` and a Wi-Fi network's name, or `wired:` and a wired
connection's UUID, as NetworkManager has them, with `%` and the bytes outside printable ASCII
written as `%XX`, one in both lists untrusted, and `UntrustedExitNode`, the stable ID of the exit
node untrusted networks turn on, or `auto:any`, for Automatic, as unless set; in a `Pins ACCOUNT`
group for each account, `Pinned`, a list of the pinned devices' stable IDs and services' names, in
the order pinned; in a `Watch ACCOUNT` group for each account, `Watched`, a list of the stable IDs
of the devices watched, in the order watched; in a `Groups ACCOUNT` group for each account,
`Collapsed`, a list of the sidebar's groups collapsed, each a person's user ID, `tagged` or
`unknown`, in the order collapsed; and in an `SSH ACCOUNT` group for each account, a
key for each device given a user name, its stable ID, with `[`, `]`, `=`, `#`, `%`, spaces, control
characters and characters past ASCII written as `%XX`, set to the user `ssh` logs in to it as, which
goes, without a word, as the device leaves the tailnet.
`ACCOUNT` is the account's user ID and its tailnet's name, as `tailscaled`'s status gives them,
then, for a control server other than Tailscale's, the server's URL without a slash at its end,
each after a space, with `[`, `]`, `%`, control characters and characters past ASCII written as
`%XX`. It reads the file as it starts, and a value it can't read, as a user name `ssh` wouldn't
take, is as if unset. Each change reads the file again and writes that setting alone, a pin or a
device watched or a group collapsed, its account's list, a device's SSH user, its key, or a
network's mark, the
networks' lists, with that one change, so two Tailspins, or your own edits to the file, don't undo
each other's; a file that's a symbolic link, as dotfiles kept elsewhere are, stays one, and its
target is written, keeping its mode. A change that can't be written, as to a file Tailspin can't
read, which it leaves as it is, doesn't happen, and a message says why; Show Offline Devices still
shows or hides them, and Mini Window still shows the mini window, till Tailspin ends.

The pin button, at the top of another device's page or a service's, pins it to the top of its
section of the list, Exit Nodes or Services, or of its group's devices online or offline, with a pin
beside its name: the pinned ones come first, in the order they were pinned, then the others as
before; among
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
and the others it finds follow in their sections and groups.

A group's heading is the person's name, as `tailscaled`'s status gives it, with their login name under
it when another person goes by the same name; Tagged Devices for the devices with ACL tags,
whoever's user owns them; or Unknown Owner for devices whose owner the status doesn't name, which
come last. A group collapses, or expands again, with a click on its heading, or Enter or Space on
it, but while a search has a word in it, which shows each group's devices it finds; the heading
says how many of the group's devices are online, collapsed or not. Each account keeps the groups
collapsed, by the person's user ID, or `tagged` or `unknown`, and a group stays collapsed while its
person has no device in the tailnet, should one come back.

GNOME's Activities search finds the devices and services the list shows as the list's search finds
them, by name, host name, DNS name, Tailscale address or owner's name, and a service by its port
too, each word
anywhere, case aside and however its characters are composed, an é as one character or as an e and
its accent, from the second character typed, as one would find nearly every device, their addresses
starting alike, with `fd7a:115c:a1e0` and `100`. Without its accent, a letter matches only as the
last one of a word typed: `cafe` finds Café, but `resume` doesn't find Résumé. It lists the pinned
first, then the others in the list's order, by person too, the devices offline only while the
list shows them, and nothing while the list doesn't show the devices, as while disconnected; nor
Automatic, Mullvad's page, Web Sharing or File Sharing, which lead to no device or service. Each
comes with its Tailscale addresses, and a Copy Address under it, which copies its first IPv4
address, or else its first: GNOME Shell copies it itself, without opening Tailspin. Choosing a
device or a service opens the full window at its page, and Tailspin's icon beside them opens it
searching for the same words. GNOME Shell shows five of an app's results at most, two or three
devices with their Copy Address: type more to narrow them. While Tailspin runs, its window hidden in
the tray or not, the search finds what the window shows, which follows `tailscaled` as it changes,
asking `tailscaled` nothing more; while Tailspin doesn't run, the search starts it, through D-Bus,
in the background, with no window, reading `tailscaled`'s state for each new search, and it quits 10
seconds after the search's last question, unless the search opened its window. Started so, it
doesn't ask which exit node `tailscaled` recommends, which `tailscaled` logs a line for each time
it's asked, so the search doesn't list that one first among the exit nodes then, nor one of
Mullvad's that the list shows only while it's recommended. The search asks the Tailspin of the
default socket, `io.github.horststaley.Tailspin`, not one started with another `--socket` or
`TAILSPIN_SOCKET`, and the one it starts talks to the default socket too, whatever `TAILSPIN_SOCKET`
says. [The README](../README.md#gnomes-search) says where `make install` puts the files it needs.

Watch This Device, on another device's page, watches it, but for Mullvad's exit nodes, which the
list shows only while one is in use or recommended: a notification tells when it comes online or
goes offline, as the tailnet's control server sees it, and when its connection changes between the
three ways traffic to it can go: straight to it, through a peer relay, or relayed by one of the
tailnet's DERP servers, as the page's Details group says. `tailscaled` says which way traffic goes
only while some goes, so the way told last stands while the device is idle or offline. A device
that comes online again reached another way is told of with both, in one notification, and so is a
way still awaited as its coming online was told, whose notification then takes that one's place. A
change is told once it has lasted a minute, in every read of `tailscaled`'s state, so a device that
goes offline and back within a minute isn't told at all. Coming online, a device is told after that
minute only if a read meanwhile found traffic going to it, straight, through a peer relay or through
DERP; otherwise once it has stayed online 15 minutes, as a sleeping laptop wakes now and then for a
few minutes and reconnects to the control server with no traffic from here, which isn't told, nor
its going offline again after. Another way must show in every read for that minute, so an idle read
between starts the count again; and the first way known after Tailspin starts watching a device is
taken without a word once it has lasted too, so that a moment relayed as traffic starts, before it
goes straight, isn't taken for its way. Each notification comes a minute after its change, or, for a
device online with no traffic to it, 15 minutes after, or at the first read after the minute that
finds traffic going to it: Tailspin sees a device come online or go offline as `tailscaled` tells
it, and the way traffic to it goes as it reads each device's connection, every 5 seconds unless set
otherwise, which `tailscaled` doesn't tell as it changes; and it reads `tailscaled`'s state again
once that minute, or those 15, have gone by since the read that showed a change first, which tells
it, if it lasted.
Tailspin follows the devices watched while this device is
connected, and in touch with its tailnet's control server, as `tailscaled` says it is, with its
window open or only its icon in the tray: without its own network, `tailscaled` sends what went
straight to a device through DERP, though nothing of the device's changed. A change awaited as this
device disconnects, or loses touch, or as Tailspin can't read `tailscaled`'s state, is counted
again from the first read that shows it once connected again, and isn't told if undone by then;
after a switch to another account, the devices are taken as they are, with nothing told of what
changed meanwhile. Notifications tell of the devices watched while Show Notifications, in
Preferences, is on, and the full window isn't the active one, as it shows them itself; the mini
window doesn't, so they're told while it's active too. Clicking one shows the device's page, in the
full window. A device keeps its watch by its stable ID, and each account its own devices watched,
as for pins; one that leaves the tailnet is no longer watched, without a word.

Check, in the Network group of this device's page, checks the network, as `tailscale netcheck`
does, in at most about five seconds, after up to two seconds looking up, all at once, the DERP
servers the tailnet's map names without an address: Tailspin sends STUN requests to the DERP
servers of the tailnet's map, up to three to each region over IPv4 and IPv6, a tenth of a second
apart, and waits up to three seconds for every region to answer; meanwhile it asks your router,
the default route's gateway if it and this device's address are private, whether it offers
NAT-PMP, PCP or UPnP, which UPnP's discovery also asks of the local network's multicast group;
without such a router, port mapping shows as unknown.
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
servers. Address Varies by Destination says yes when two answers over IPv4 gave this device
different addresses or ports, and no only when servers of two regions or more answered over IPv4,
all with the same; with one region's answers alone, all alike, it says unknown, as they may all be
one server's.

Ping, on another device's page, pings it four times through `tailscaled`, with the request
`tailscale ping` sends, at the device's first Tailscale address: each a second after the reply
to the one before, or at once after one that got no reply within five seconds. Each reply shows
how long it took and which way it came: straight from the device, with the address and port it
answered from; through a peer relay, another device that relays traffic for the tailnet; or
relayed by one of the tailnet's DERP servers, with its region, as `tailscaled`'s DERP map names
it. Stop stops pinging, as does leaving the page: showing another one, hiding or closing the
window, or, in a narrow window, going back to the list of devices. Mullvad's exit nodes don't
answer Tailscale's pings, so their pages offer none.

Traffic, on another device's page, graphs how fast traffic came from it and went to it over the
last hour, in bytes a second, from the counters of the bytes `tailscaled` gives for each device:
Tailspin samples them each time it reads `tailscaled`'s state, every 5 seconds unless set
otherwise, while it runs, its window closed into the tray too. The graph ends at the last read,
averages each half minute, and says above it how fast its top is; under it, Receiving and Sending
say how fast each went over the last 5 seconds, or, with reads further apart, since the read
before, or since the run of samples below began, if that's sooner. Screen readers read the graph as
a summary of it: how much went each way, at most how fast, and how fast now. A counter that drops,
as when `tailscaled` restarted or the device reconnected, starts a new run of samples, as does a
read more than 5 minutes after the one before, as when the computer slept: the time between the
runs counts no traffic, rather than traffic that went backwards or was spread over the sleep.
Tailspin keeps the samples in memory alone, never on disk: a device that leaves the tailnet loses
its graph, as do an account's devices when you switch to another that's logged in, and every
device's starts again with Tailspin, as it has only what it has read since it started. `tailscaled`
counts no traffic for this device itself, only for the others, Mullvad's exit nodes among them, so
this device's page has no graph.

Check, in the Connection group of another device's page, checks whether Tailscale reaches the
device directly or through a relay. It pings the device as Ping does, until a reply comes straight
from it, ten times at most, as `tailscale ping` does, and shows which way the reply came: directly,
with the address it answered from; through a peer relay; or relayed by a DERP server, with its
region. When none came directly, but one came through a relay, it then checks this device's
network, as Check on this device's page does, and gives the likely reason, with what to try:

- UDP is blocked, as no DERP server answered the STUN requests it sent over UDP: allow outgoing
  UDP on this device's firewall and its network's.
- This device is behind a hard NAT: the DERP servers saw it at different addresses or ports, so
  other devices can't tell where to reach it, and its router, asked, offers no port mapping, UPnP,
  NAT-PMP or PCP, that `tailscaled` could map a port through: turn on UPnP or NAT-PMP on the
  router, which won't help if the NAT is a provider's, past the router, as a carrier-grade NAT
  is. Where no router was asked, as when this device's gateway isn't a private address,
  `tailscaled` maps no port either, as it maps one only through a router at a private address: it
  says so, and that from another network, or with IPv6 on both devices, the connection may be
  direct.
- No port mapping on the router: this device's address and port don't vary, but its router,
  asked, maps no port, through which a device behind a hard NAT could still reach it: turn on UPnP
  or NAT-PMP on the router, and check the network on the other device too.

Otherwise it says it can't tell from this device: as when its router maps ports, which gets past a
hard NAT; when no DERP server answered over IPv4, as on a network without IPv4; when servers of
fewer than two regions answered over IPv4, too few to show that its address and port don't vary;
when no router was asked and they don't vary; and, though no STUN answer came, when a reply came
through a peer relay, which it reaches over UDP, or when no STUN request went out, as when none of
the DERP servers had an address. The cause may then be on the other device's network, which only a
check there shows. Stop stops the check, as does leaving the page, as for Ping. Mullvad's exit
nodes, which don't answer pings, and devices without a Tailscale address have no Connection group.

SSH, on the page of another device that runs Tailscale SSH, opens a terminal logged in to it with
`ssh`. `tailscaled` lists a device's SSH host keys, which the device gives only while it runs
Tailscale SSH, as `tailscale set --ssh` there has it, and Tailspin offers SSH on those devices'
pages alone, an offline one's too, which says it may not answer. `ssh` goes to the device's
MagicDNS name while this device can look it up, as it can while it uses Tailscale DNS and the
tailnet has MagicDNS on, else to its first Tailscale IPv4 address, or else its IPv6 one, as
`tailscale ssh` does; the group says where. User Name is the user `ssh` logs in as, which Tailspin
gives it with `-l`, over a `User` your `~/.ssh/config` names for the device: this computer's user
name, unless you give another, which Tailspin keeps for the device as you apply it or the terminal
opens, and forgets as the device leaves the tailnet; emptied, it's this computer's again.
Tailspin refuses, saying why, a user name the newest `ssh`, OpenSSH 10.6, wouldn't take from its
command line, so that every `ssh` takes what it lets through: one that starts with a hyphen, or
holds a control character, a hyphen after a space, or any of ``' " ` $ \ ; & | < > ( ) { }``, as
a winbind user such as `CORP\alex` does, which 10.1 to 10.5 would take. Open Terminal runs
`xdg-terminal-exec`, which opens the terminal the desktop prefers, where it's installed, and else
the first it finds of GNOME Console, Ptyxis, GNOME Terminal, MATE Terminal, Xfce Terminal, Konsole
and xterm, with `ssh -l USER -- HOST` as the command it runs, each argument passed as it is, never
through a shell, so that neither the user nor the device's name can be taken for an option; it says
so when it finds no terminal, or no `ssh`. It runs nothing else, the `tailscale` command neither.
The tailnet's access controls decide whom Tailscale SSH lets in, and as whom, and may have you log
in in your browser first, as the terminal then says; `ssh` asks you to trust the device's host key
the first time, as for any host. Most terminals close as `ssh` ends, so one whose `ssh` couldn't
connect may close at once. An [administrator's policy](admin-policy.md) can lock or hide it. In a
Flatpak, whose sandbox can't start the computer's terminal, Copy Command takes Open Terminal's
place: it copies the same command, `ssh -l USER -- HOST`, quoted as a shell reads it, for you to
paste in a terminal, as [Tailspin in a Flatpak](flatpak.md) says.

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
offline, or, with none recommended, as another exit node comes online, and else once a minute; as
`tailscaled` says the one it recommends changed; and when you refresh, as each answer can cost a
line in `tailscaled`'s log. It asks in every state but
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

Preferences' Networks page lists the Wi-Fi networks NetworkManager has connections for, by name, but
for hotspots this computer makes, and its wired connections, by their names, each with a menu that
marks it Trusted, Untrusted or No Rule; a network marked stays listed, though NetworkManager no
longer has a connection for it. As the computer joins a network marked untrusted, Tailspin turns on
the exit node chosen above them, in Exit Node on Untrusted Networks: Automatic, unless you choose
one of the tailnet's exit nodes, or one of Mullvad's; as it joins one marked trusted, it turns the
exit node off, which `tailscaled` then remembers for Use Exit Node. A network marked neither way
changes nothing. The network the computer is on is NetworkManager's primary connection, else the
first active one that's up, if it's a Wi-Fi network or a wired connection: behind a VPN, the network
under it. Tailspin acts only as the computer joins another network, so an exit node you turn on or
off meanwhile stays till then; leaving the network a moment and joining it again, as when the Wi-Fi
drops or NetworkManager restarts, isn't joining another. It acts too as it starts on a network
marked, as it can't tell whether the computer changed networks while it wasn't running, as you mark
the network the computer is on, and as you choose another exit node while it's on an untrusted one;
a mark, or that exit node, changed while the computer is off a network a moment, or on another, acts
as it joins that network again. A rule that hasn't acted yet as you change its network's mark, or
that exit node, leaves the exit node be, as the new mark acts in its place. While the exit node is
as the mark wants already, it changes nothing and says nothing; else it says what it did, or why it
couldn't, in a toast in the window in use, while that shows, and in a notification while no Tailspin
window is active: one that tells of a change only while Show Notifications is on, and one that tells
of a failure always, standing in for the window, which would have said why. A mark that couldn't act
as `tailscaled` wasn't ready, as when it couldn't be reached, recommended no exit node yet, or
didn't list the one chosen yet, is tried again every 10 seconds while the computer stays on the
network, six times at most, saying nothing more till it works: but an exit node chosen meanwhile, by
hand or by another app, stands, though `tailscaled` moving Automatic to another node itself doesn't
count; one being chosen through Tailspin as a try reads `tailscaled`'s state makes the try wait, and
go on only if that choice fails; and a try that comes while the computer is off the network a moment
waits till it's back on it. It follows NetworkManager over D-Bus, on the system bus, while Tailspin
runs, with only its icon in the tray too; without NetworkManager, the page says so, and no mark
acts. An [administrator's policy](admin-policy.md) that locks or hides choosing exit nodes, or
`tailscaled`'s own that sets the exit node, keeps every mark from changing it, as the page says; one
that locks `TrustedNetworks` leaves the marks acting as they are, and one that hides it takes the
page away, and no mark acts.

This device's page offers one subnet route at a time, and keeps the routes it offers and the
default routes of Run as Exit Node, where `tailscale set --advertise-routes` puts the routes it's
given in place of the other subnet routes; each route it offers has a button that stops offering
it. Tailspin takes the network as `tailscale set` does: an address and a prefix length, with none
of the address's bits set past it, and, in the 4via6 range `fd7a:115c:a1e0:b1a::/64`, at least a
/96 with a site ID of `0xffff` or less. It refuses a default route, which Run as Exit Node offers
with the other, and one this device offers already, and, while an [administrator's
policy](admin-policy.md) locks Run as Exit Node, one that would make this device an exit
node all the same. A route offered waits for the control server to approve it. These buttons, and
Run as Exit Node, edit the list of routes as the window shows it, so until the window shows the last
change made, they don't, and say so.

Web Sharing, under this device in the list, shows what this device shares through Tailscale Serve,
which `tailscaled` has from 1.34 on: each share's link, with a button that copies it, whom it's
shared with, the tailnet or the internet too, and what it serves: a local address, or, for a share
another app made, the files in a folder, text, a redirect or a TCP port. Share a Port… shares a web
server that runs on this device, at a port of its own, as `tailscale serve --bg` and `tailscale
funnel --bg` share one: devices on the tailnet reach it over HTTPS at this device's name, at port
443, 8443 or 10000, the three Funnel can take, the first nothing takes offered first, and, shared
with the internet, anyone does, through Funnel; `tailscaled` passes each request on to
`http://127.0.0.1` at the port given. Each share's button stops it, but for one a `tailscale serve`
or `tailscale funnel` that runs in a terminal holds, which lasts as long as that command, or one
another app changed since the page showed it, which Tailspin leaves as it is, saying so. Tailspin
changes `tailscaled`'s serve configuration as it reads it, and sends it back with that read's ETag,
so that `tailscaled`, from 1.50 on, refuses it if another app changed it meanwhile; Tailspin then
reads it again and makes its change on that, so that what other apps share stays as they shared it,
Tailscale Services this device hosts among it. Web Sharing needs HTTPS certificates turned on for
the tailnet, and this device's MagicDNS name; sharing with the internet needs the `funnel`
attribute, which the tailnet's policy gives a device, and one of the ports it lets Funnel take.
Before 1.48, `tailscaled` had no name for the tailnet's HTTPS certificates, so Tailspin takes them
for on, and Funnel for turned on, unless the tailnet warns they aren't, as the `tailscale` command
of those versions does. The page and the dialog say which is missing, as both are the admin
console's to change. Any user sees what's shared, from `tailscaled` 1.36 on, but only root and
Tailscale's operator can share; and while a share serves a file or folder, or a Unix socket,
`tailscaled` takes a change from root, or an operator who can run `sudo tailscale`, alone, and
refuses Tailspin's otherwise, saying so. Serving files and folders over HTTPS is `tailscale
serve`'s; File Sharing, below, shares folders through Taildrive. An [administrator's
policy](admin-policy.md) can lock or hide sharing, or sharing with the internet alone.

File Sharing, under Web Sharing in the list, shows the folders this device shares with the tailnet
through Taildrive, which `tailscaled` has from 1.64 on: each share's name, which other devices see,
and its folder, and, for one shared as another user, as `sudo tailscale drive share` shares as
root, that user, whose rights `tailscaled` reads and writes the folder with. Add Folder… shares a
folder you choose, named after it as `tailscaled` takes a name, in lower case, with the letters a
to z, digits, spaces, underscores and parentheses: each run of other characters becomes an
underscore, a name with neither a letter nor a digit becomes "folder", and one another share has
gets " (2)", or the first number after that no share has, as `tailscaled` would replace that share.
Tailspin reads the shares `tailscaled` has as it shares the folder, so as to pass by those another
app shared since the page showed them. Each share's buttons rename it, and stop sharing it. The
`tailscale drive` command's shares are listed too, as `tailscaled` lets any user of this device
share folders, as themself, and rename or stop any share. Other devices reach a share at
Taildrive's address, `100.100.100.100:8080`, as `/TAILNET/DEVICE/NAME`, while the tailnet's policy
gives this device the `drive:share` attribute and grants them `tailscale.com/cap/drive`, which can
name the shares and say whether they may write to them; the page says what's missing, as the
tailnet's policy is the admin console's to change. Open in Files mounts Taildrive's address through
GVfs, at the tailnet's folder, and opens it in the file manager, which shows a folder for each
device that shares with this one; that needs the `drive:access` attribute, GVfs's WebDAV backend,
and Tailscale connected. An [administrator's policy](admin-policy.md) can lock or hide it.

Tailspin talks to `/var/run/tailscale/tailscaled.sock` unless you pass `--socket` or set
`TAILSPIN_SOCKET` to another address: an absolute socket path, `unix:PATH`, or `tcp:IP:PORT`
with a numeric IP (`[::1]` for IPv6). A `tcp:` address reaches a local API over TCP; the tests
use that to reach the fake. Tailspin runs once for each address: started
again with the same address, it shows the window of the Tailspin already running, hidden in
the tray or not, and with another address, it runs on its own, so it never hands over to a
Tailspin that talks to another daemon. A Tailspin the desktop's search started, which has no
window yet, makes it, hidden as `--hidden` would have it, and is then as if started so, ending
with its last window.
