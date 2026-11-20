# Formal verification

Aristotle, Harmonic's formal verification agent, is asked to prove properties of parts of
Tailspin, in the C code as it is. It proves a property with a machine-checked proof, refutes it
with a concrete counterexample, or leaves it unresolved, which means no result, not a bug. A
proof holds for the code at the commit its run names, under the assumptions it states, and in
Aristotle's model of C on Linux/x86-64, and it doesn't show that the code terminates. Where the
code calls a library other than C's standard library, such as GLib, a run takes the library's
behaviour as an assumption, and the section says what it assumes. Aristotle doesn't return its
proofs of C code, so this note records what its reports say. A change to the code needs a new
run.

## HTTP responses

`ts_http_parse_head` and `ts_http_parse_response` in `src/core/http.c`, with the static helpers
they call, at 80a6a9c2 in [#7](https://github.com/horststaley/tailspin/pull/7), a run for CDT-40:
15 of 15 properties proved, none refuted or unresolved. There, `http.c`, `http.h`, `strbuf.c` and
`strbuf.h` are the same as on `main` since #7 merged as 95af029, which rewrote the parser, and so
are the Makefile's rules that build the core. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/7#issuecomment-7021075378)
says the code was built with the Makefile's `-D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64` on
x86-64 Linux, with signed `char` and 64-bit `size_t`. Its text stops partway through the first
property, on memory safety and what each call touches: for every `len`, including 0, and every
content of `buf[0, len)`, neither function has undefined behaviour or reads `buf` outside
`[0, len)`, and `ts_http_parse_head` never writes `buf`, writes only `*head`, and leaves `*head`
unchanged on an error. It doesn't say what the other properties are; it links to the run's project
on Aristotle's site, and lists the run's files as `http.c`, `http.h` and the Makefile, which #7
changed, with `strbuf.c` and `strbuf.h` as context.

The run before, on `ts_http_parse_response` and its seven helpers at 42b3f915a4, which
[#1](https://github.com/horststaley/tailspin/pull/1) merged as 35cea96, covers the parser as it
was before #7: 13 of 13 properties proved, which cover the five properties asked for and the edge
cases listed with them. The first of the five: for every `len`, including 0, and every content of
`buf[0, len)`, there's no undefined behaviour (no out-of-bounds access, signed overflow or invalid
pointer arithmetic), and the function reads and writes only `buf[0, len)` and `*resp`, plus its
own locals and the string literals in `http.c`. The
[comment that reports that run](https://github.com/horststaley/tailspin/pull/1#issuecomment-6927507605)
states that one in full but stops partway through the second of the five; it links to the run's
project on Aristotle's site. It lists the run's files as `http.c`, `http.h`, `strbuf.c`, `strbuf.h`
and the Makefile.

## JSON

`ts_json_tokenize` in `src/core/json.c` and the twelve static functions it calls, directly or
through each other, at 90e3c43 in [#6](https://github.com/horststaley/tailspin/pull/6), where
`json.c`, `json.h` and the Makefile are the same as on `main` at 9b3f31f: 15 of 15 properties
proved. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/6#issuecomment-6975811143)
says the three properties asked for, below, are proved for `json.c` exactly as it is at that
commit, built with `-std=c11 -D_POSIX_C_SOURCE=200809L` for Linux x86-64, and that each proof
covers calls that return: termination isn't claimed. Its text stops partway through the first of
the three and doesn't say what the 15 cover; it links to the run's project on Aristotle's site.
It lists the run's files as `json.c`, with `json.h` and the Makefile as context. `json.c` and
`json.h` haven't changed on `main` since 35cea96 added them. The Makefile's rules that build the
core hadn't either until [#7](https://github.com/horststaley/tailspin/pull/7) added
`-D_FILE_OFFSET_BITS=64` to the flags every compile rule uses, as 95af029; `json.c` uses nothing
that flag affects.

The three properties cover every input length, including 0, and every content of the input,
including NUL bytes and invalid UTF-8, when `src` points to `len` readable, initialised bytes,
`tokens` is `NULL` or points to `cap` writable tokens, `ntokens` points to a writable `size_t`,
and none of them overlap:

1. **No undefined behaviour.** No out-of-bounds access, signed overflow, invalid pointer
   arithmetic or read of an uninitialised value. It reads the input only within `src[0, len)`
   and never writes it, and writes only `tokens[0, cap)`, `*ntokens` and its own variables,
   among them its stack of 64 nesting levels.
2. **Every token lies within the input and the token array.** When it returns `TS_JSON_OK` with
   a token array, it sets `*ntokens` to the number of tokens it wrote, between 1 and `cap`, and
   each token `i` below `*ntokens` has `start <= end <= len` and `i < next <= *ntokens`.
3. **Counting and writing agree.** If a call without a token array returns `TS_JSON_OK` with
   `*ntokens` set to `n`, a call on the same input with a token array, if it returns, returns
   `TS_JSON_OK` with `n` tokens when `cap >= n`, and `TS_JSON_ERR_NOMEM` when `cap < n`. If the
   call without a token array fails, no call with one on the same input returns `TS_JSON_OK`.

`ts_json_parse` relies on property 3: it counts the tokens, allocates that many, and writes
them. It wasn't part of the run itself.

## The tray's menu

All of `src/ui/dbusmenu.c` at dba68a5 in [#10](https://github.com/horststaley/tailspin/pull/10),
where `dbusmenu.c`, `dbusmenu.h` and the Makefile are the same as on `main` at 005d523: 42 of 42
properties proved. That's the menu as CDT-40 fixed it on `main`:
[#7](https://github.com/horststaley/tailspin/pull/7), merged as 95af029, has new IDs start again
from 1 after 2^31 − 1, past those items still have, and has `ts_dbus_menu_free` stop following
everything before it lets go of anything; [#11](https://github.com/horststaley/tailspin/pull/11),
merged as 005d523, has a rebuild count the menu as current from before it reads it, follow each
model as it meets it, and let go of the old tree and of the models it no longer shows last, and
has the menu rebuild until it's current. `dbusmenu.c` and `dbusmenu.h` haven't changed on `main`
since, nor have the Makefile's rules that build `dbusmenu.c`. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/10#issuecomment-7039429276)
says the three properties asked for, below, are proved for the code as it is, under the
assumptions below as they're stated (the request numbered them 1 to 7; its sixth is the fourth and
fifth bullets here), for any sequence of events in a menu's life, and that they cover calls that
return: termination isn't claimed. It says the run took the app's build, where
`TS_DBUS_MENU_MAX_ID` is `G_MAXINT32`, with
`-std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64` on Linux x86-64 and GCC's
implementation-defined behaviour, and compiled the file against GLib 2.84.4's headers, taking
GLib's behaviour to be 2.80's. Its text stops partway through the first of the three: of the GLib
and GDBus argument requirements it lists as checked at each call, it gets only as far as every
string made into a GVariant string being valid UTF-8. It doesn't say what the 42 cover; it links
to the run's project on Aristotle's site, and lists the run's files as `dbusmenu.c`, with
`dbusmenu.h` and the Makefile as context.

The run before, at 54159b7 in [#8](https://github.com/horststaley/tailspin/pull/8), had
`dbusmenu.c` as it was before #7: 40 of 40 properties proved. It assumed two things this run
doesn't: that a menu gives out at most 2^31 − 1 new IDs, as one more would overflow the counter,
which only grew; and that the menu never holds the last reference to what it follows or to the
connection, so letting go of one runs no code, nor does anything change the menu model or the
actions, or call a function in `dbusmenu.h`, while a rebuild or `ts_dbus_menu_free` runs. This
run lets such code run, as the assumptions below say. Its property 2 spoke of a click after any
pending rebuild, as nothing could change the menu while it rebuilt, and its property 3 also said
that an ID whose key is gone from the menu is never given to an item again. The
[comment that reports that run](https://github.com/horststaley/tailspin/pull/8#issuecomment-7018233531)
says the three properties asked for are proved for the code as submitted, and that they cover
calls that return: termination isn't claimed. Its text stops partway through the first of the
three and doesn't say what the 40 cover; it links to the run's project on Aristotle's site, and
lists the run's files as `dbusmenu.c`, with `dbusmenu.h` and the Makefile as context. During that
run, in a question the comment doesn't record, Aristotle said it had only GLib 2.84.4's headers
and compiled the file against them.

`dbusmenu.c` shows the tray icon's menu to the desktop's tray over D-Bus, as
`com.canonical.dbusmenu`; [#5](https://github.com/horststaley/tailspin/pull/5) added it. It's one
of the ways other programs on the session bus reach Tailspin. Others weren't part of this run,
among them the tray icon itself, in `src/ui/tray.c`, and the interfaces GLib and GTK export for
the application and its window, through which other programs can also activate the application's
actions and the window's, the menu's among them; property 2 below is about the menu alone.

The menu is built on GLib and GDBus, which the repo doesn't hold, and is used by the rest of
Tailspin, which the run doesn't get, so the run assumes:

- GLib's and GDBus's functions behave as their documentation says, and allocating memory never
  fails: GLib ends the program instead. Where the menu relies on more than the documentation
  promises, the run assumes what GLib 2.80 and GTK 4.14 do, as on Ubuntu 24.04, which CI runs:
  GDBus answers calls still queued for an object it has unregistered with an error, instead of
  delivering them; a string borrowed through `g_variant_iter_next` from an item of a GVariant
  container stays valid while the container lives, and if the container isn't serialized yet, as
  a menu item's properties aren't as built and the events `EventGroup` gets aren't, only until
  it's serialized; `g_variant_lookup`, and `g_variant_get` when its format string borrows with
  `&`, serialize the value they're given before they borrow from it, as `has_toggle` does to an
  item's properties on every click, so a string they borrow stays valid while that value lives;
  `g_action_group_query_action` leaves its out-arguments alone for an action the group hasn't;
  and the application's action group and the window's, which is GTK's, run an action's handler
  at once.
- GDBus calls the menu's method handler only for the methods it declares, with arguments of their
  declared types, and its property handler only for the properties it declares; it answers any
  other call itself. The arguments' values are whatever a client sends: any IDs, depth, property
  and event names, event data and timestamps, and arrays of any length.
- Everything happens on one thread: D-Bus calls, the change signals of the menu and its actions,
  the idle rebuild, and Tailspin's own calls of the functions in `dbusmenu.h`.
- Tailspin calls the functions in `dbusmenu.h` as they expect: `ts_dbus_menu_new` with a menu
  model and, for the application's and the window's actions, an action group or `NULL`;
  `ts_dbus_menu_export` at most once, with a connection and an object path GDBus accepts, and an
  error that is `NULL` or points to `NULL`; `ts_dbus_menu_get_layout` with a revision that is
  `NULL` or writable; and `ts_dbus_menu_free` once, and none of them after it.
- The menu's whole life lies within the application's registration, as GLib 2.80 lets the
  application's actions be queried or activated only while it's registered: the window makes the
  tray icon, and with it the menu, once the application is registered, and frees them as it leaves
  the application, which GTK keeps running while it has a window; with `--screenshot`, which
  makes no tray icon, `src/ui/screenshot.c` instead makes a menu to check the tray menu's layout
  and frees it in the same call, while the window is in the application; and GLib 2.80
  unregisters the application only as `g_application_run` returns.
- A model may run code as the menu reads it, and letting go of the last reference to a model (the
  menu model, or a section or submenu that is or has been in it), an item's target, an action's
  state, an action group or the connection, in a rebuild or in `ts_dbus_menu_free`, may run code,
  such as a finalizer. That code may change the menu model and the actions, and, outside
  `ts_dbus_menu_new` and `ts_dbus_menu_free`, read the layout or click with
  `ts_dbus_menu_get_layout` and `ts_dbus_menu_click`, as Tailspin calls them, but it doesn't free
  the menu, call another function in `dbusmenu.h` or run the main loop. What runs as the menu
  counts a model's items, or reads an item's links and attributes, never takes items out of the
  model being counted or read.
- The menu model is a finite tree: no submenu or section contains itself.
- While a click runs, neither an action's handler nor the function set with
  `ts_dbus_menu_set_click_func` frees the menu, calls a function in `dbusmenu.h` or runs the main
  loop. Tailspin's click function only notes the time.

For any sequence of these events in a menu's life, from `ts_dbus_menu_new` to `ts_dbus_menu_free`,
and after it:

1. **No undefined behaviour.** No out-of-bounds access, use after free, double free, signed
   overflow, null dereference or read of an uninitialised value, and GLib's functions get only
   arguments their documentation allows, such as format strings that match the values. Once
   `ts_dbus_menu_free` has returned, no signal handler, idle callback or D-Bus call reaches the
   freed menu.
2. **Only an existing item's action runs.** The menu activates an action only for a click: an
   `Event` or `EventGroup` with the event `clicked`, or `ts_dbus_menu_click`. It's the action of
   the item that has the clicked ID in the menu as it is when the click is handled, once the menu
   has rebuilt until it's current, activated at most once per click, with the item's target, and
   only if its group still has it, enabled and taking that target. A click made while a rebuild
   reads the menu, a click on an ID no item has, on a separator, a submenu or the root, and any
   other event, activate nothing.
3. **Every item has its own ID, and keeps it.** In every layout the root's ID is 0 and every other
   item's is a distinct positive number. Across a rebuild an item keeps its ID if the layout
   before the rebuild had an item with its key, and otherwise gets an ID no item had in that
   layout. An item's key is the word `action`, its action attribute (such as `app.quit`) and its
   target as GLib prints it, joined by spaces, which for action names GLib accepts, as Tailspin's
   are, means the same action and the same printed target; a submenu's is the word `submenu` and
   its label; a separator's is the word `separator`. Keys of different kinds never match. Each key
   also counts the earlier items with the same key, in the order a rebuild gives out IDs: a
   submenu after its items, and a separator that opens a section after that section's items.
