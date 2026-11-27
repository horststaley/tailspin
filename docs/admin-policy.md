# An administrator's policy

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
| `TrustedNetworks` | Preferences' Networks page, which marks networks trusted or untrusted, and chooses the exit node for untrusted ones: locked, the marks still act as they are; hidden, none acts |
| `Serve` | Sharing a port, and stopping a share, on the Web Sharing page, which still lists what's shared while they're locked; hidden, the page goes from the list too |
| `Funnel` | Sharing with the internet, through Funnel: Share a Port…'s choice of the internet, and stopping a share the internet reaches |
| `SSH` | Open Terminal, and the user it logs in as, in the SSH group of a device's page, which opens a terminal with `ssh` to a device that runs Tailscale SSH; hidden, the group goes |
| `Taildrive` | Add Folder…, Rename and Stop Sharing, on the File Sharing page, which still lists the folders this device shares, and opens other devices', while they're locked; hidden, the page goes from the list too |

`ExitNodesPicker`, `AdminConsole` and `RunExitNode` are the names of Tailscale's own system policies
for the same parts of its apps, and `show` and `hide` mean what they mean there; `lock` is
Tailspin's. Tailscale has none for accounts, logging out, Taildrop, offering subnet routes, changing
the control server, marking networks, sharing, SSH or Taildrive: their keys, `OfferRoutes`,
`ControlServer`, `TrustedNetworks`, `Serve`, `Funnel`, `SSH` and `Taildrive` too, are Tailspin's
own. A network's mark changes the exit node only while `ExitNodesPicker` is shown, and while
`tailscaled`'s own policy doesn't set the exit node, as below, so locking or hiding it keeps the
marks from changing the exit node too. `SSH` keeps Tailspin alone from opening a terminal with
`ssh`: anyone can still run `ssh` in a terminal, and the tailnet's access controls decide whom
Tailscale SSH lets in. For local network access, subnet routes and DNS, its policies
(`ExitNodeAllowLANAccess`, `UseTailscaleSubnets` and
`UseTailscaleDNSSettings`) set the setting itself, which `tailscaled` enforces, as below, rather
than show or hide a switch; so the keys for those switches are Tailspin's. A locked switch shows its
setting as it is, and what's locked stays as it was: a locked exit node stays in use, or off.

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

## In a Flatpak

A Flatpak's user can change its sandbox's permissions, as `flatpak override` and Flatseal do, so a
policy can't hold there: Tailspin enforces it only where it's installed on the system, from source
with `make install` or from a distribution's package. In a Flatpak, it reads none, as Flatpak keeps
the computer's `/etc` from its sandbox, and nothing is locked or hidden by it.
`tailscaled`'s own system policy still holds there, as `tailscaled` enforces it, and Tailspin shows
what it sets, as above. [Tailspin in a Flatpak](flatpak.md) has the rest of what differs there.
