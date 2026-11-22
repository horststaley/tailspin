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
| `RunExitNode` | Run as Exit Node, on this device's page |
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
