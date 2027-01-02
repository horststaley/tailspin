# Changelog

## 0.3.3 - 2027-01-02

### Fixed

- **Preferences and the Automatic choice:** `tailscaled`'s text is shown as text. The preferences'
  Refresh Every, while `tailscaled`'s event stream is down, and the Automatic choice's page, for a
  `tailscaled` too old to choose the exit node itself, read `tailscaled`'s error and version as
  markup, so a `&` or `<` showed nothing and markup was drawn as such.
- **Pins:** two accounts no longer share their pins, watched devices, collapsed groups and SSH user
  names when one's tailnet or control server holds a space, as user 1001 on tailnet `a https://b`
  and user 1001 on tailnet `a` with the server `https://b` did, nor when one has no tailnet name and
  the other's tailnet is named like the first's server. This loses them once for some accounts: one
  whose tailnet name or server holds a space or `%`, and one that has no tailnet name and a control
  server other than Tailscale's whose URL isn't just `/`, start again with no pins, watched devices,
  collapsed groups or SSH user names, as what was saved for them before isn't read. What two
  accounts saved under the key they shared stays with the one whose key is unchanged, if either's
  is; if both keys change, both start again.
- **Sidebar:** a status that lists one device's stable ID twice gives it one row, the first
  device's, which the device's page, the exit node menu and the search act on, and no longer counts
  the second in a person's group, where a group could show with no device under it. The
  preferences' exit nodes, the devices to send files to, a service's hosts, the exit node named on
  the command line, the Mullvad page, the exit node menu's Mullvad cities and the tray's exit node
  take such an ID once too, as the first device, where the second's name could stand for the
  first, or two devices make one name ambiguous.
- **Pages:** the Web Sharing page, a device's addresses, routes and health messages, and the
  preferences' networks and exit nodes show new rows whenever what they list changes, where two
  lists whose names held spaces, line breaks or other separators could keep the old rows, with
  their Stop, Copy and choices.
- **Accounts:** a dialog opened before Tailspin had read which account Tailscale is on, such as
  a route, a port, a folder, a share's new name or a logout, acts only while `tailscaled` still
  shows no account, as when its accounts can't be read, where it acted on whichever account
  Tailscale was on by the time it was sent.
- **Mullvad:** when memory runs out while the Mullvad page lists its cities, every city's switch
  is off and can't be used, and no country says a city is in use, until the next update lists
  them, where a switch could use a node no longer listed or turn off the one in use.
- **Errors:** a message saying why Tailspin couldn't reach `tailscaled`, or why a file couldn't be
  read or written, shows a `?` for each byte of the socket's path, or of the system's text for the
  error, that doesn't begin a UTF-8 character, as with a path named in another charset or a locale
  whose charset isn't UTF-8, where it put such bytes in as they were. An answer from `tailscaled`
  whose ETag holds a NUL byte, which `tailscaled` doesn't send, is refused as not a valid HTTP
  response, where a change made after it could be refused, or sent with the ETag cut short.
- **Taildrop:** a folder sent holds only what's in it, even when another program swaps a folder in
  it for a symbolic link while it's being sent: the send fails, naming that folder, where it sent
  the files the link led to, outside the folder chosen, under the names it had listed. A symbolic
  link that was there from the start is still sent as a link. Choosing 4,294,967,295 files or more
  to send is refused, sending nothing, as a drop of them is, where it could crash Tailspin. When a
  file is saved but Tailscale keeps its copy, the toast and the file's row give the whole reason,
  where one naming a long folder was cut at 511 bytes, which could lose why, or cut a character in
  two.
- **Closing the window:** a window closed while a request to `tailscaled` is under way, as while a
  file is being sent, can no longer be freed on the request's own thread, which could crash
  Tailspin.

## 0.3.2 - 2026-12-23

### Fixed

- **Taildrop:** a file saved as it comes, into the folder chosen beforehand, that `tailscaled`
  refuses because only root and Tailscale's operator can receive files, no longer shows the
  operator's dialog, which brought up a window Tailspin had started hidden. It's told as the other
  failed saves are, in a toast, and the file's row says only root and Tailscale's operator can
  receive files. Saving it by hand still shows the operator's command. A drop of 4,294,967,295
  files or more on a device's page is refused, sending nothing, where it could crash Tailspin.
- **Network check:** the captive portal check no longer asks a DERP server that runs STUN alone,
  and no web server, for `/generate_204`, so such a server no longer makes the device page say a
  captive portal was found, or that none was, where it couldn't tell. A DERP region whose score
  in Tailscale's DERP map is too large for a number, as `1e999`, now counts as having no score, as
  one of 0 or below does, where a time of 0 to it could keep it the nearest region.
- **Settings:** in a settings file that sets a key twice, as a hand edit can leave it, a change
  leaves one line of the key, and taking the key out, as when the receive folder goes back to the
  default or the last pin goes, leaves none, where the earlier line stayed and the next read took
  it. A Pinned, Watched or Collapsed list that can't be read, as with a byte that isn't UTF-8, is
  left as it is: a pin, a watch or a collapse fails, saying so, where the next change wrote over
  the list and lost every item in it. A change to a settings file reached through a symbolic link
  that can't be read, as with an I/O error, writes nothing and fails, saying why,
  where it replaced the link with a file.

## 0.3.1 - 2026-12-07

### Fixed

- **Watched devices:** a device that comes online with no traffic to it from this device is told
  only once it has stayed online for 15 minutes, so a sleeping laptop, which wakes for a few minutes
  now and then and reconnects to its tailnet's control server, no longer tells it came online and
  went offline, again and again. A device reached from this device is still told a minute after it
  comes online, and one that goes offline a minute after, once its coming online was told.
- **Taildrop:** a file is sent, saved or deleted only while Tailscale is on the account it was
  sent on or came to, checked just before each request, and none goes while Tailspin couldn't read
  which account that was. A delete, as a save does, refuses a name `tailscaled` gives that isn't one
  file in its folder. A folder sent from the root of the file system goes as `_.tar`, its entries
  under `_/`, not `/`. A folder's archive no longer leaves out an entry when memory runs out while
  it's sent, and takes each name in a folder once, though the folder changes while it's read.
- **Menus:** a second click or tap on the window's menu button closes the main menu again, and no
  menu holds the pointer and the keyboard once it's closed, on X11 with GTK before 4.16 where its
  OpenGL fails to start: there GTK never took a click outside a menu for one, so the menu stayed
  open, and the whole screen took no input till Escape
  ([GTK's issue 6840](https://gitlab.gnome.org/GNOME/gtk/-/issues/6840)). Tailspin closes its
  menus itself there.
- **Notifications:** an answer from a notification server that has since gone, or been replaced,
  as when the desktop's shell restarts, no longer counts for the server after it, where a click on
  another app's notification could run Tailspin's action, and Tailspin's next notification could
  replace another app's. A notification server, or the notification portal, that answers with an
  error GDBus reads as cancelled no longer holds back every later notification, or counts one as
  shown.
- **Actions:** a long queue of Tailspin's actions, to connect, disconnect, change the exit node or
  switch accounts, which any program on the session bus can ask for, no longer crashes Tailspin when
  they fail as they start, as those the policy locks do: each now starts from the main loop once the
  one before has ended, not from inside its end, so the queue can't run out of stack.

## 0.3.0 - 2026-12-02

The first public release of Tailspin, an unofficial app for the Tailscale daemon on the Linux
desktop, written in C with GTK 4 and libadwaita. Tailspin is not made by or affiliated with
Tailscale. It does what 0.2.0, below, does, with the same known limits, and these changes.

### Changed

- **Devices by person:** the list groups the tailnet's devices by the person who owns each, as
  `tailscaled`'s status names them, in place of its Online Devices and Offline Devices: this
  device's owner first, then the other people by name, with their login names where two go by
  the same one, then the tagged devices, each group its devices online first, then those offline.
  A click on a group's heading collapses it, and each account keeps its groups collapsed in
  `~/.config/tailspin/settings.ini`. The list's search, and GNOME's, find a person's devices by
  the person's name too.

### Removed

- **Command line:** `tailspin` no longer has the `--screenshot` options, which `--help` listed though they were for Tailspin's own tests: only the tests' build has them, and runs them against the tests' fake `tailscaled` alone.

## 0.2.0 - 2026-11-30 (tagged, never published)

Tagged as `v0.2.0`, but never published or packaged: its `tailspin` still had the `--screenshot`
options of Tailspin's own tests, which 0.3.0 took out. Version 0.1.0 was prepared but never
released.

### What it does

- **A window for your tailnet:** this device's addresses and settings, beside the tailnet's exit
  nodes, services and devices, with a search that finds devices, services and their ports.
- **Mini window:** the connection's switch, this device's address, the exit node and the account,
  in a window that fits a corner.
- **Exit nodes:** choose one, or have Tailscale choose it itself with Automatic; the one it
  recommends sits right under Automatic, a click from use.
- **Mullvad:** Mullvad's exit nodes by country and city: turn a city on to use one of its servers.
- **Exit node by network:** Preferences' Networks page marks the Wi-Fi networks and wired connections NetworkManager has as trusted or untrusted, and chooses the exit node for untrusted ones, Automatic unless you choose another. As the computer joins an untrusted network, Tailspin turns that exit node on, and as it joins a trusted one, turns the exit node off, while it runs, with only its icon in the tray too; an exit node you choose meanwhile stays till the network changes. It says what it did in the window and in a notification. An administrator's policy can lock or hide the marks with `TrustedNetworks`, and its locks on exit nodes hold.
- **Services:** the Tailscale Services this device can reach, with their addresses, their ports and
  the device that hosts them.
- **Pins:** pin devices, exit nodes and services to the top of their lists, for each account.
- **Ping and network check:** ping a device to see how each reply came, directly or through a
  relay, and how fast; check this device's network as `tailscale netcheck` does.
- **Why relayed:** check the connection to another device from its page: whether it's direct or relayed, and through which DERP region or peer relay; and when it's relayed, the likely reason, from this device's network check, UDP blocked, a hard NAT or no port mapping on the router, with what to try, such as allowing outgoing UDP or turning on UPnP or NAT-PMP, or that it can't tell.
- **Traffic:** another device's page graphs the traffic received from it and sent to it over the last hour, sampled as Tailspin reads `tailscaled`'s state, with how fast each goes now and a summary that screen readers read. A counter that drops, as when `tailscaled` restarted or the device reconnected, and a read long after the last, as after the computer slept, start a new run of samples rather than going backwards or spreading over the sleep, and nothing of it is written to disk.
- **SSH:** the page of another device that runs Tailscale SSH opens a terminal logged in to it with `ssh`, at its MagicDNS name, or its address where this device can't look the name up, as the user you choose, kept for each device in `~/.config/tailspin/settings.ini`; in the terminal `xdg-terminal-exec` opens, else the first of a few common ones Tailspin finds, saying so when it finds none. An administrator's policy can lock or hide it with `SSH`.
- **Send Files:** send files and folders with Taildrop, from a device's page, by dropping them on
  it, or from the command line; save the files that come by hand, or as they come.
- **Web Sharing:** the Web Sharing page, under this device in the list, shares a web server that runs on this device with the tailnet, over HTTPS at its name, through Tailscale Serve, or with the internet, through Funnel; it lists what this device shares, what the `tailscale` command shared too, each with its link to copy, and stops sharing each. It says why it can't share: HTTPS certificates off for the tailnet, Funnel not allowed by its policy, or a user who isn't Tailscale's operator. An administrator's policy can lock or hide it with `Serve`, and sharing with the internet with `Funnel`.
- **File Sharing:** the File Sharing page, under Web Sharing in the list, shares folders on this device with the tailnet through Taildrive, with `tailscaled` 1.64 or newer: Add Folder… shares one, named after it, and each share can be renamed or stopped; Open in Files opens the folders other devices share with this one in the file manager, through GVfs and Taildrive's address. It says why it can't, when the tailnet's policy doesn't give this device the `drive:share` or `drive:access` attribute, which Taildrive needs besides the grants that let other devices in. An administrator's policy can lock or hide it with `Taildrive`.
- **Accounts:** switch between your Tailscale accounts from the main menu, the mini window or the
  tray; while logged out, change the control server, such as to a Headscale server.
- **This device's settings:** run as an exit node, offer subnet routes, and turn local network
  access, subnet routes and Tailscale DNS on or off.
- **Tray menu:** an icon in the tray shows whether Tailscale is connected, and through an exit
  node; its menu connects, turns the exit node on or off, and copies this device's address.
- **Notifications:** hear when another app connects or disconnects this device, when it must log
  in again, and when files come.
- **Watched devices:** Watch This Device, on another device's page, has the desktop's
  notifications tell when it comes online or goes offline, and when its connection changes between
  direct, a peer relay and DERP, once the change has lasted a minute, so that one undone sooner
  isn't told; with only the tray icon shown too. Each account keeps its own devices watched, in
  `~/.config/tailspin/settings.ini`.
- **Live updates:** with `tailscaled` 1.34 or newer, or 1.44 or newer for a user who isn't root or its operator, the window, the mini window, the tray and the notifications follow its event stream, and show a change as it happens; Refresh Every, in Preferences, sets how often Tailspin reads what the stream doesn't carry, each device's connection and traffic and what this device shares, and how often it reads devices that change all the time, their first change after a quiet spell shown at once; it sets how often Tailspin reads everything only while the stream is down or `tailscaled` is older, as its subtitle says, with why.
- **GNOME's search:** the Activities search finds the tailnet's devices and services as Tailspin's own search does, by name, host name, DNS name or address, from the second character typed, each with its addresses; choosing one opens its page in Tailspin, and Copy Address, under it, copies its IPv4 address. While Tailspin isn't running, the search starts it in the background, with no window, and it quits 10 seconds after the search's last question, unless its window is opened from the search, by choosing a device, a service or Tailspin's own icon. `make install` installs its search provider and the D-Bus service file that starts it, which GNOME Shell finds under the system's data folders, not `~/.local/share`.
- **Admin policy:** a computer's administrator can lock or hide exit nodes, accounts, Taildrop and
  this device's settings for every user; Tailspin shows what `tailscaled`'s own system policy sets.
- **Scripting:** connect, disconnect, choose an exit node or switch accounts through D-Bus and the
  command line, and connect, disconnect or turn the exit node back on from the launcher's menu.
- **About:** Tailspin's version, which `tailspin --version` prints too, and troubleshooting text to
  copy into a bug report.
- **Translations:** the window, the mini window, the tray menu, the notifications, the command line, GNOME's search results, the desktop file and the metainfo can be translated with gettext, from the files in `po`, which `make install` installs as the system's locale reads them; [Translating Tailspin](docs/TRANSLATING.md) says how. No translation comes with it yet.
- **Install:** `make install` installs Tailspin, its desktop file, its icons and its AppStream
  metainfo under `PREFIX`, `/usr/local` unless set, and below `DESTDIR`, for packages;
  `make uninstall` removes them.
- **Flatpak:** `packaging/flatpak` has a manifest for Flathub, which builds a release on GNOME's runtime, and one for the checkout, which CI builds, lints as Flathub does, and runs in the sandbox against the fake `tailscaled`. In a Flatpak, notifications go through the desktop's portal, the tray icon registers by its connection's own name, Taildrive shares the folder chosen by its own path and opens other devices' through the file manager, SSH's Open Terminal is Copy Command, which copies `ssh`'s command to paste in a terminal, and an administrator's policy isn't enforced, its user able to change the sandbox's permissions; [Tailspin in a Flatpak](docs/flatpak.md) says what else differs there, and what can't work.
- **AUR package:** `packaging/aur` holds the recipes for the AUR's `tailspin-gtk`, which builds a release from its tarball, and `tailspin-gtk-git`, which builds `main`, each installing what `make install` does, under `/usr`; they're named `tailspin-gtk`, as Arch's own `tailspin` is a log file highlighter, none of whose files they share. CI builds and tests both in Arch Linux's container. Neither is published yet.

### Known limits

- Locking Run as Exit Node alone, `RunExitNode` in an administrator's policy, doesn't keep this
  device from offering routes that cover nearly every address, such as `2000::/3`, every public
  IPv6 address, which can carry all the internet traffic an exit node would. To keep it from
  offering any route, lock `OfferRoutes` too.
- An administrator's policy is enforced only where Tailspin is installed on the system, as
  `make install` and distributions' packages install it, not in a Flatpak, whose sandbox its user
  controls.
- A lock holds Tailspin alone: the `tailscale` command, and other clients of `tailscaled`, can still
  change what it locks, as root or Tailscale's operator.
- Connecting, disconnecting, changing settings, switching accounts, and sending and receiving files
  need root or Tailscale's operator: `sudo tailscale set --operator=$USER` makes your user the
  operator, and needs running again after logging out, as `tailscaled` then resets its settings.
- Some parts need a newer `tailscaled`: Use Exit Node, to turn back on the exit node it turned off,
  1.64; File Sharing, 1.64 too; the recommended exit node, 1.66; Automatic, 1.86; and Tailscale
  Services, 1.98.
- Web Sharing needs `tailscaled` 1.34 or newer. Before 1.50, `tailscaled` can't tell Tailspin that another app changed what's shared since Tailspin read it, so a share made at the same moment as Tailspin's change may be lost.
- The tray icon is a StatusNotifierItem, which KDE's tray shows, and GNOME's only with the
  AppIndicator extension, which Ubuntu turns on.
- On GNOME, clicking a notification brings Tailspin's window forward only once its desktop file is
  installed, as `make install` installs it.
- With a `tailscaled` older than 1.34, or 1.44 for a user who isn't root or its operator, or while
  its event stream is down, notifications come as Tailspin reads `tailscaled`'s state, every 5
  seconds unless set otherwise, so one may come a few seconds late.
- Tailspin is in English only.
