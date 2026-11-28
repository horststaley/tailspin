# Tailspin in a Flatpak

Tailspin's Flatpak, `io.github.horststaley.Tailspin`, runs it in Flatpak's sandbox, on GNOME's
runtime. It isn't on Flathub yet; [the packaging notes](../packaging/README.md) say how to build
it, and each CI run keeps one as its `flatpak` artifact. It needs Tailscale installed and running
on the computer, outside the sandbox, as Tailspin always does.

## What it reaches

- `tailscaled`'s socket, in `/run/tailscale`, read-only, which is all Tailspin needs to read and
  change Tailscale's state, its own folder being read-only.
- The network, for the network check alone, on this device's page and in why a device is relayed,
  which asks the tailnet's DERP servers and the router itself.
- The desktop's tray, through its StatusNotifierWatcher on D-Bus; NetworkManager, on the system
  bus, for exit node by network; and the file manager, through `org.freedesktop.FileManager1`, for
  Taildrive's Open in Files.
- The window's display, Wayland's or X11's, and the GPU, to draw it.

All else goes through the desktop's portals: notifications, the files and folders chosen to send,
save or share, files dropped on a device's page, and the login page and the admin console, which
open in your browser. [The packaging notes](../packaging/README.md#its-permissions) say why each
permission is there.

In a Flatpak, its user can change these permissions, as `flatpak override` and Flatseal do, so an
[administrator's policy](admin-policy.md) can't hold there: Tailspin enforces it only where it's
installed on the system, from source with `make install` or from a distribution's package. A
Flatpak doesn't read it.

## What works differently

- **Settings:** Tailspin keeps them in its own folder,
  `~/.var/app/io.github.horststaley.Tailspin/config/tailspin/settings.ini`, not in
  `~/.config/tailspin/settings.ini`. To keep a system install's pins, devices watched and the rest,
  copy that file there while Tailspin isn't running; then choose the folder received files are
  saved into again, in Preferences, as the sandbox reaches only a folder chosen through the
  desktop's file chooser, and the file names the system install's own.
- **The command line:** `flatpak run io.github.horststaley.Tailspin` runs Tailspin, and takes its
  options, as `flatpak run io.github.horststaley.Tailspin --connect`. Files to send go through
  Flatpak's file forwarding, which lends them to the sandbox:
  `flatpak run --file-forwarding io.github.horststaley.Tailspin @@ FILE... @@`; a folder needs
  Flatpak 1.17.0 or newer, which forwards folders as well as files. The desktop file's actions,
  Connect, Disconnect and Use Exit Node, and `gapplication`'s, work as in a system install, as
  [Scripts and the desktop](scripting.md) has them.
- **GNOME's search:** Flatpak installs the search provider turned off, as it does every app's: turn
  Tailspin on in GNOME's Settings, under Search. It then finds devices and services, and starts
  Tailspin in the background, as in a system install.
- **Notifications** go through the desktop's notification portal, which shows them as Tailspin's.
  A click shows what it told of, as in a system install, starting Tailspin first if it isn't
  running; its text shows as it is, without markup.
- **Sharing folders through Taildrive:** Add Folder… shares the folder chosen through the desktop's
  file chooser, which lends it to the sandbox at a path of its own; Tailspin gives `tailscaled` the
  folder's own path, which xdg-desktop-portal 1.19 or newer, on the computer, tells it. With an
  older one, it says it can't, and `tailscale drive share NAME PATH`, in a terminal, shares one.
  Open in Files has the file manager open other devices' folders itself, through GVfs: GNOME Files
  and the other file managers that take `dav:` addresses through GVfs do.
- **Received files** saved as they come go into the folder chosen through the file chooser, which
  the desktop's document portal goes on lending Tailspin, at the same path, after it restarts. The
  portal's file system can't hold a file without a name, so a save cut short as Tailspin is killed
  can leave a hidden `.tailspin-` file in the folder, which a system install's wouldn't on ext4,
  XFS, Btrfs or tmpfs; a save cancelled, or one that fails, takes its file away.
- **SSH:** a device's SSH group has Copy Command in Open Terminal's place, as the sandbox can't
  start the computer's terminal. It copies the command Open Terminal would run in it,
  `ssh -l USER -- HOST`, quoted as a shell reads it where the user name needs it, and says to paste
  it in a terminal; it keeps the user name for the device, as Open Terminal does.
- **Another `tailscaled`:** the sandbox reaches the default socket alone. A `tcp:` address, as
  `--socket` and `TAILSPIN_SOCKET` take it, works, but a socket elsewhere needs its folder given
  to the Flatpak, as `flatpak override --user --filesystem=/path/to/folder:ro
  io.github.horststaley.Tailspin` does. A click on a notification of a Tailspin for another
  address goes to the Tailspin of the default socket, starting one if none runs, as the desktop's
  portal hands it to the Flatpak's own ID.
- **`tailscaled` restarting:** the sandbox keeps the folder of `tailscaled`'s socket as it was when
  Tailspin started, and systemd makes that folder anew each time `tailscaled` starts, as an
  upgrade restarts it. So a Tailspin started before `tailscaled` last started can't reach it: its
  window says so, and to quit Tailspin and start it again.

## What can't work in a Flatpak

- **An administrator's policy,** as above. `tailscaled`'s own system policy still holds, as
  `tailscaled` enforces it, and Tailspin shows it.
- **Opening a terminal,** for SSH: the sandbox has no terminal to open, and can't start the
  computer's without a permission that would let Tailspin run anything outside it. Copy Command
  copies the command in its place, as above.
- **Taildrive's Add Folder with an xdg-desktop-portal older than 1.19**, as above.
- **Following `tailscaled` as it restarts,** without starting Tailspin again, as above.
