# Formal verification

Aristotle, Harmonic's formal verification agent, is asked to prove properties of parts of
Tailspin, in the C code as it is. It proves a property with a machine-checked proof, refutes it
with a concrete counterexample, or leaves it unresolved, which means no result, not a bug. A
proof holds for the code at the commit its run names, under the assumptions it states, and in
Aristotle's model of C on Linux/x86-64, and it doesn't show that the code terminates. Where the
code calls a library other than C's standard library, such as GLib, a run takes the library's
behaviour as an assumption, and the section says what it assumes, or that the comment that reports
the run doesn't say. Aristotle doesn't return its proofs of C code, so this note records what its
reports say. A change to the code needs a new run.

## HTTP responses

`ts_http_parse_head` and `ts_http_parse_response` in `src/core/http.c`, with the static helpers they
call, at 80a6a9c2 in [#7](https://github.com/horststaley/tailspin/pull/7), a run for CDT-40: 15 of
15 properties proved, none refuted or unresolved. There, `http.c`, `http.h`, `strbuf.c` and
`strbuf.h` are the same as on `main` since #7 merged as 95af029, which rewrote the parser. So were
the Makefile's rules that build the core, until
[#13](https://github.com/horststaley/tailspin/pull/13), merged as 82a79c2, added
`-Werror=implicit-function-declaration` to the warnings every compile rule uses and
`-U_FORTIFY_SOURCE` to the flags the tests are built with, and moved `COMMON`'s
`-std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64 -Isrc`, unchanged, into a new variable,
`STD`, which `COMMON` now includes. Since then,
[#37](https://github.com/horststaley/tailspin/pull/37), merged as 407fae8, has added
`-DTS_VERSION='"$(VERSION)"'` to `STD`, and so to every compile rule, `VERSION` being the version
Tailspin shows, 0.1.0, and has the app's objects built again when it changes; it has also added
rules, with their variables and comments, that install Tailspin, remove it and check the install,
which compile nothing. No function a run verified reads `TS_VERSION`. The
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
says the three properties asked for, below, are proved for `json.c` exactly as it is at that commit,
built with `-std=c11 -D_POSIX_C_SOURCE=200809L` for Linux x86-64, and that each proof covers calls
that return: termination isn't claimed. Its text stops partway through the first of the three and
doesn't say what the 15 cover; it links to the run's project on Aristotle's site. It lists the run's
files as `json.c`, with `json.h` and the Makefile as context. `json.c` and `json.h` haven't changed
on `main` since 35cea96 added them. The Makefile's rules that build the core hadn't either until
[#7](https://github.com/horststaley/tailspin/pull/7) added `-D_FILE_OFFSET_BITS=64` to the flags
every compile rule uses, as 95af029; `json.c` uses nothing that flag affects. Since then, those
rules have changed only as #13 and [#37](https://github.com/horststaley/tailspin/pull/37) changed
them, which the HTTP section says.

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
them. It wasn't part of the run itself. The run on #23's code, in the section on the
administrator's policy, proved that `ts_json_parse` has no undefined behaviour, reads only
`src[0, len)` and never runs out of room in its second pass, under the caller obligations it
states, among them that `*doc` doesn't overlap the input.

## Ping latency

`ts_ping_parse_seconds` in `src/core/ping.c`, with its static helpers `is_digit` and `take_digit`,
at 34e349e in [#14](https://github.com/horststaley/tailspin/pull/14), a run for CDT-43: 6 of 6
properties proved, none refuted or unresolved. `ping.c` and `ping.h` are the same on `main` as there
since #14 merged as 1b1ae95, and so are `json.h` and `strbuf.h`, which the run had as context; the
Makefile's rules that build the core have changed since only as #13 and
[#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the HTTP section says.
`ts_ping_parse_seconds` reads a JSON number of seconds as whole microseconds, rounded half up
exactly, and `ts_ping_parse` reads with it the latency in tailscaled's answer to a ping. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/14#issuecomment-7041529060)
says the four properties asked for are proved of `ts_ping_parse_seconds`, with the behaviour of its
two helpers, against the code as written, built as C11 with `_POSIX_C_SOURCE=200809L` and
`_FILE_OFFSET_BITS=64` for Linux x86-64. It states the first two in full: for every `n`, including
0, every content of `s[0, n)`, NUL and non-ASCII bytes among them, and every `int64_t` `max_us`,
there's no out-of-bounds access, signed overflow, invalid conversion or read of an uninitialised
value, and the function reads only `s[0, n)` and writes only `*out_us` and its own locals; and it
returns only `false` or `true`, and when it returns `false`, `*out_us` holds exactly what it held
before. Its text stops partway through the third; it links to the run's project on Aristotle's site,
and lists the run's files as `ping.c`, `ping.h` and the Makefile, which #14 changed, with `json.h`
and `strbuf.h` as context.

## Tailscale Services

All seven functions in `src/core/services.c`, with their eight static helpers, at 4090883 in
[#15](https://github.com/horststaley/tailspin/pull/15), a run for CDT-46: 22 of 22 properties
proved, none refuted or unresolved. `services.c` reads tailscaled's list of the Tailscale Services
this device can reach, finds one by name, makes its MagicDNS name, and works out which devices host
it for this device. `services.c` and `services.h` are the same on `main` as there since #15 merged
as bae1bf8. Of the run's other files, [#19](https://github.com/horststaley/tailspin/pull/19), merged
as e31ae14, and [#21](https://github.com/horststaley/tailspin/pull/21), merged as 0344b53, have
since changed `sidebar.c` and `sidebar.h`, though not `ts_compare_ignoring_case`, the one function
of theirs `services.c` calls. #19 gave `status.h`'s `ts_peer`, which `services.c` reads, another
field, [#27](https://github.com/horststaley/tailspin/pull/27) added a function to `status.h`, and
[#28](https://github.com/horststaley/tailspin/pull/28) gave its `ts_status`, which `services.c`
reads too, another field and added a function; and #19, #21,
[#18](https://github.com/horststaley/tailspin/pull/18), #27 and
[#31](https://github.com/horststaley/tailspin/pull/31) have changed `prefs.h`. The run's other
sources and headers are as they were, and the Makefile's rules that build the core have changed only
as #13 and [#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the HTTP
section says. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/15#issuecomment-7045599392)
says the code wasn't changed, that it was built with
`-std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64` for Linux x86-64, and that the results
are about calls that return: termination isn't claimed. It says the 22 are a property of no
undefined behaviour for each of the fifteen functions, the properties 2 to 7 asked for, and one for
the ticket's selection rules and edge cases. Its text stops partway through the second property, of
`ts_services_parse`, which it says holds whether or not allocations fail: the function reads `json`
only within `[0, len)`, and on `false`, `*out` is zeroed. That's before the caller conditions it
says the first property holds under. It doesn't say what the run assumed of `inet_pton` and
`strdup`, which `services.c` calls and which POSIX, not C11's standard library, defines. It links to
the run's project on Aristotle's site, and lists the run's files as `services.c`, `services.h`,
`sidebar.h` and `sidebar.c`, which #15 changed, with `status.h`, `format.h`, `prefs.h`,
`taildrop.h`, `json.h`, `json.c`, `fields.h`, `fields.c`, `format.c`, `strbuf.h`, `strbuf.c` and the
Makefile as context.

## Pins and the sidebar

`ts_pins_rank` in `src/core/pins.c`, and `ts_sidebar_build` and `ts_sidebar_search_order` in
`src/core/sidebar.c`, at 6803696 in [#19](https://github.com/horststaley/tailspin/pull/19), a run
for CDT-45: 18 of 18 properties proved, none refuted or unresolved. `ts_pins_rank` gives the first
place a name has in a list of the pinned; `ts_sidebar_build` writes the sidebar's rows: this
device's, the peers' by section, the pinned first, Mullvad's when the status lists its exit nodes,
and the services'; and `ts_sidebar_search_order` gives the order a search lists those rows in, the
pinned first. #19 merged from that commit, as e31ae14. `pins.c` and `pins.h` are the same on `main`,
and so are `ts_sidebar_search_order` and the run's context. But
[#21](https://github.com/horststaley/tailspin/pull/21) has since changed `sidebar.c` and
`sidebar.h`: `ts_sidebar_build`, and `compare_rows` and `service_row`, which it calls, read
otherwise, and `ts_sidebar_entry`, whose rows `ts_sidebar_search_order` reads, has two more fields;
#21's own run, in the next section, verified `ts_sidebar_build` and those it calls as `main` has
them. #21, [#18](https://github.com/horststaley/tailspin/pull/18),
[#27](https://github.com/horststaley/tailspin/pull/27) and
[#31](https://github.com/horststaley/tailspin/pull/31) have also changed `prefs.h`, #27 added a
function to `status.h`, which the run had too, and
[#28](https://github.com/horststaley/tailspin/pull/28) a function, and a field to its `ts_status`,
which `ts_sidebar_build` reads, and the Makefile's rules that build the core have changed only as
[#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the HTTP section says.
The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/19#issuecomment-7050536535)
says the three functions are verified as submitted, with every property asked for in items 1 to 3
and every edge case listed proved, built with the Makefile's
`-D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64 -Isrc`, and that each result is about calls that
return. It states what's proved of `ts_pins_rank`: it returns the least `i < n` with `pinned[i]` not
`NULL` and equal to `name` by `strcmp`, else `TS_PINS_NONE`, which it also returns when `pinned` or
`name` is `NULL`, and it reads only `pinned[0..n-1]` and their strings. Its text stops partway
through what's proved of `ts_sidebar_build`'s writes and completeness; it links to the run's project
on Aristotle's site, and lists the run's files as `sidebar.c`, `sidebar.h`, `pins.c`, `pins.h`,
`status.h`, `prefs.h` and the Makefile, which #19 changed, with `services.h`, `services.c`,
`format.h`, `taildrop.h`, `strbuf.h`, `strbuf.c`, `json.h` and `fields.h` as context.

## The recommended exit node

`ts_sidebar_build`, `ts_version_at_least`, `ts_is_auto_exit_node` and `ts_use_exit_node_available`,
with the functions they call, at 66fdb25 in [#21](https://github.com/horststaley/tailspin/pull/21),
a run for CDT-44: 24 of 24 properties proved, none refuted or unresolved. tailscaled can recommend
an exit node: `ts_sidebar_build`, in `src/core/sidebar.c`, now lists it first among the exit nodes,
after the Automatic choice's row; and in `src/core/suggest.c`, `ts_use_exit_node_available` says
whether Use Exit Node has an exit node to turn off or on, `ts_version_at_least` whether tailscaled's
version is at least one given, and `ts_is_auto_exit_node` whether a target names the exit node
tailscaled chooses itself. 66fdb25 is a commit of #21's branch from before it was rewritten, and #21
merged as 0344b53. After the run, #21 changed `suggest.c` and `suggest.h`, adding
`ts_suggestion_due` among other functions, none of them part of the run, and a comment in `prefs.h`.
Of the functions the run verified, all but `ts_suggestion_find` read the same on `main`: #21 had it
count an offline recommendation as none, as the owner chose, so it returns a node only if that node
is online too, and `ts_use_exit_node_available`, which calls it, follows suit.
[#35](https://github.com/horststaley/tailspin/pull/35)'s run, in the next section, verified both as
`main` has them, with all of `suggest.c`'s other functions but `ts_suggestion_parse`. Since #21
merged, [#18](https://github.com/horststaley/tailspin/pull/18),
[#27](https://github.com/horststaley/tailspin/pull/27) and
[#31](https://github.com/horststaley/tailspin/pull/31) have changed other parts of `prefs.c` and
`prefs.h`, #27 added a function to `status.h`, and
[#28](https://github.com/horststaley/tailspin/pull/28) a function, and a field to its `ts_status`,
which these functions read; the run's other sources and headers are as they were at the run, and the
Makefile's rules that build the core have changed since only as
[#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the HTTP section says.
The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/21#issuecomment-7057473020)
says the four functions asked for are verified at that commit, as submitted, built with the
Makefile's configuration for the core, C11 with `-D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64`
on Linux x86-64, for calls that return. It says the run took `sidebar.c`, `pins.c` and `services.c`
as one program, so `ts_pins_rank` and `ts_services_find`, which `ts_sidebar_build` calls, are
verified from their own code, not assumed. It lists the 24 as Aristotle states them, all proved:

- `ts_sidebar_build`, under 1a's conditions, among them that `entries` doesn't overlap what it
  reads, has no undefined behaviour, writes only `entries[0, cap)`, leaves its inputs unchanged and
  returns at most `cap` rows, whose indexes are in bounds (1a); the rows' sections never go down
  (1b); with room for every row, nothing is cut: one row for this device when known, one for each
  peer and each service, and the Automatic, recommended Mullvad node and Mullvad rows exactly when
  they're due (1c); among the exit nodes, the Automatic row comes first, then the recommended, then
  the pinned by place, then the others by name ignoring ASCII case, stable ID and index, and
  Mullvad's row last (1d); only the row of the node recommended, offering to be an exit node, is
  marked recommended, and with room for every row, exactly one is when at most one peer has its ID
  and a node with it offers to be one (1e); and no peer has two rows, the Automatic and Mullvad rows
  have no place among the pinned and aren't marked recommended, nor is this device's (1f).
- `ts_version_at_least` has no undefined behaviour, reads nothing past the version's NUL and doesn't
  wrap around adding up its digits; it's true exactly when the version starts with two numbers of 1
  to 9 digits, a dot between them, that make at least `major.minor`, and false for `NULL` (2).
- `ts_is_auto_exit_node` has no undefined behaviour and reads nothing past the target's NUL; it's
  true exactly for `auto:any`, in any ASCII case (3).
- `ts_use_exit_node_available`, under the conditions it states, has no undefined behaviour and
  changes none of its inputs; it's true if an exit node is in use; else, if tailscaled remembers
  that it chose the exit node itself (`auto:` and more), whether the node recommended offers to be
  an exit node; else true if tailscaled remembers an exit node; else whether the node recommended
  offers to be one (4).
- Each of the fifteen functions they call, directly or through each other, has no undefined
  behaviour and gives the result the comment states, under the conditions it states: `read_number`,
  `find_in`, `ts_suggestion_find`, `ts_prefs_uses_exit_node`, `ts_prefs_can_toggle_exit_node`,
  `ts_prefs_remembers_auto_exit_node`, `ts_sidebar_section`, `ts_compare_ignoring_case`,
  `compare_rows`, `insert_row`, `service_row`, `is_recommended`, `recommended_mullvad_node`,
  `ts_pins_rank` and `ts_services_find`.

Its summary after the list stops partway; it links to the run's project on Aristotle's site, and
lists the run's files as `sidebar.c`, `sidebar.h`, `suggest.c`, `suggest.h`, `prefs.c` and
`prefs.h`, which #21 changed, with `pins.h`, `pins.c`, `services.h`, `services.c`, `status.h`,
`fields.h`, `json.h`, `format.h`, `taildrop.h`, `strbuf.h` and the Makefile as context.

## The recommended exit node on main

All of `src/core/suggest.c`'s functions but `ts_suggestion_parse`: `ts_suggestion_clear`,
`ts_suggestion_copy`, `ts_suggestion_find`, `ts_use_exit_node_available`, `ts_suggestion_asked_set`,
`ts_suggestion_asked_clear`, `ts_suggestion_due`, `ts_version_at_least`,
`ts_auto_exit_node_supported` and `ts_is_auto_exit_node`, with the static functions they call,
`find_in`, `online_exit_nodes`, `exit_node_in_use`, `self_id` and `read_number`, at e55426d in
[#35](https://github.com/horststaley/tailspin/pull/35), a run for CDT-41: 20 of 20 properties
proved, none refuted or unresolved. e55426d is on 293b36d, from which it changes only this note. The
run's sources and headers are as `main` has them, but for `format.h`, to which
[#42](https://github.com/horststaley/tailspin/pull/42), merged as 8d23958, has added a function
these functions don't call: since the run,
[#34](https://github.com/horststaley/tailspin/pull/34), merged as 6b9eb45, and #35, merged as
0d7940b, have changed only this note, and of the run's files,
[#37](https://github.com/horststaley/tailspin/pull/37) has changed only the Makefile, as the HTTP
section says; [#39](https://github.com/horststaley/tailspin/pull/39), merged as 25f92f8, has since
changed the Makefile's rules that build and link the three tests that start a D-Bus daemon of
their own, [#40](https://github.com/horststaley/tailspin/pull/40), merged as 2ca2e47, the rule
that builds the window of the tests' Tailspin and two comments, adding rules that build, link and
run the watcher's test, and [#41](https://github.com/horststaley/tailspin/pull/41) those that
build the ping test.

The run in the section before verified `ts_suggestion_find`, `ts_use_exit_node_available`,
`ts_version_at_least` and `ts_is_auto_exit_node`, with `find_in` and `read_number`, at a commit of
[#21](https://github.com/horststaley/tailspin/pull/21) from before #21 had `ts_suggestion_find`
count an offline recommendation as none, and added `ts_suggestion_due`, which tells the window when
to ask tailscaled again which exit node it recommends. This run brings that proof up to `main` and
covers `ts_suggestion_due`, with the functions it calls, and `ts_suggestion_asked_set` and
`ts_suggestion_asked_clear`, which keep what it reads; and `ts_suggestion_clear`,
`ts_suggestion_copy` and `ts_auto_exit_node_supported`. `ts_suggestion_parse`, which reads
tailscaled's answer through `json.c` and `fields.c`, is left for a later ticket, with `status.c`.

The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/35#issuecomment-7109747060)
counts 76 of 76 properties proved. The run continued the Aristotle project of
[#10](https://github.com/horststaley/tailspin/pull/10)'s run on the tray's menu and #34's on the
network check's parsers, and besides these functions' 20 the comment lists the 56 that #34's comment
does, 42 of `dbusmenu.c`'s and #34's 14, though this run's files include none of `dbusmenu.c`,
`stun.c` and `netcheck.c`, and what it shows of its summary speaks only of the fifteen functions
here. It says the five properties asked for are proved for them at that commit, as submitted, built
as the Makefile builds the core, with `-std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64`,
on Linux x86-64 with glibc's headers, for calls that return. Its text doesn't say what the run
assumed of `strdup`, which the request took as POSIX documents it, nor whether the run verified
`ts_prefs_uses_exit_node`, `ts_prefs_remembers_auto_exit_node` and `ts_prefs_can_toggle_exit_node`,
which `ts_use_exit_node_available` calls, from their code in `prefs.c`, or took them as the request
described that code; #21's run proved them, and they read the same on `main`. It lists the 20 as
Aristotle states them, all proved:

- No undefined behaviour in each of the fifteen functions, under the caller conditions it states,
  each reading and writing only what the request gave, besides `errno`. `ts_suggestion_clear` and
  `ts_suggestion_asked_clear` free both blocks and leave every byte of the struct 0, padding
  included, as `ts_suggestion_copy` leaves `*to` when it returns false; when it returns true,
  `to->id` and `to->name` are new blocks holding copies of `from`'s strings, a `NULL` one copied as
  `""`. `ts_suggestion_asked_set` frees both blocks and writes only `*asked`, leaving `self_id` and
  `exit_node` each a new block or `NULL`, and `asked` true exactly when both are blocks. In
  `ts_suggestion_due`, `now - asked->at` can't overflow, and `asked`'s other members are read only
  when `asked->asked` is true. Some of these rows also give results: `find_in`'s, the first of the
  nodes with the ID, or `NULL`; `read_number`'s, as the request gave it; `online_exit_nodes`', the
  number of entries of `peers` and of `mullvad` with `exit_node_option` and `online` both true;
  `exit_node_in_use`'s, the ID of the first of `peers`, then of `mullvad`, whose `exit_node` is
  true, else `""`; and `self_id`'s, `self.id` when `have_self` is true and it isn't `NULL`, else
  `""`.
- `ts_suggestion_find`'s result, as the request gave it: `NULL` when the suggestion's ID is `NULL`
  or `""`; otherwise the first peer with that ID, or, when no peer has it, the first of Mullvad's
  nodes with it, if there's one, it offers to be an exit node and it's online, and `NULL` otherwise.
- `ts_use_exit_node_available`'s, as the request gave it: true if `exit_node_id` is neither `NULL`
  nor `""`, an exit node in use; else, if `exit_node_prior` is `auto:` and at least one more byte,
  as when tailscaled chose the exit node itself, whether `ts_suggestion_find` finds a node; else
  true if `exit_node_prior` is neither `NULL` nor `""`; else whether `ts_suggestion_find` finds one.
- `ts_suggestion_due`'s, as the request gave it from its comment in `suggest.h`, with this device's
  ID and the exit node in use as `self_id` and `exit_node_in_use` give them: true if `asked->asked`
  is false, or tailscaled's state or this device's ID differs from what `asked` holds; else false if
  that state isn't `TS_BACKEND_RUNNING`; else true if `now` is `TS_SUGGEST_KEEP_US`, a minute, or
  more past `asked->at`, or before it; else true if the exit node in use differs from
  `asked->exit_node`; else, if `asked->recommended` is true, true exactly when `ts_suggestion_find`
  finds no node; else true exactly when `online_exit_nodes`' number is more than
  `asked->exit_nodes`, a node in both lists counting twice. And what `ts_suggestion_asked_set` keeps
  for it, as the request gave it: tailscaled's state, whether `ts_suggestion_find` finds a node,
  that number, `now`, and, in `self_id` and `exit_node` when they aren't `NULL`, copies of this
  device's ID and of the exit node in use, `asked` being true exactly when neither is `NULL`.
- `ts_version_at_least`'s, `ts_auto_exit_node_supported`'s and `ts_is_auto_exit_node`'s results, as
  the request gave them: `ts_version_at_least` is false for `NULL`, and otherwise true exactly when
  the version starts with two numbers of 1 to 9 digits, a dot between them, that make at least
  `major.minor`, a tenth digit making it false, and `read_number`'s sum never wraps around;
  `ts_auto_exit_node_supported(version)` is `ts_version_at_least(version, 1, 86)`; and
  `ts_is_auto_exit_node` is false for `NULL`, and otherwise true exactly for `auto:any`, in any
  ASCII case.

Its summary after the list stops partway through what it says of the first property; it links to the
run's project on Aristotle's site, and lists the run's files as `suggest.c`, which #35 doesn't
change, with `suggest.h`, `status.h`, `format.h`, `prefs.h`, `prefix.h`, `taildrop.h`, `fields.h`,
`json.h`, `strbuf.h`, `prefs.c` and the Makefile as context.

## The administrator's policy

All of `src/core/policy.c`, with the functions of `src/core/json.c` it reaches, at 78e7fce in
[#23](https://github.com/horststaley/tailspin/pull/23), a run for CDT-49: 39 of 42 properties
proved, one refuted and two unresolved, all three on whether a function's output may overlap its
input. `policy.c` says what an administrator's policy locks or hides in Tailspin, and what of the
same tailscaled's own system policy sets, which it reads from tailscaled's answer with `json.c`. #23
merged from that commit, as eb820b3. Since then,
[#18](https://github.com/horststaley/tailspin/pull/18) and
[#27](https://github.com/horststaley/tailspin/pull/27) have changed `policy.h` and `policy.c`, each
adding an item a policy can lock or hide, offering subnet routes and changing the control server Log
In uses, with its key, so there are eleven items and keys where the run had nine; #18's comes before
the run's last three, which it renumbers. #27 also has `ts_daemon_policy_parse` read tailscaled's
`LoginURL` setting into a new field of `ts_daemon_policy`, and `ts_daemon_policy_sets` give it for
the control server's item; for offering routes it gives nothing. `policy.c`'s other functions read
the same, `json.c` and `json.h` are as they were, #18,
[#21](https://github.com/horststaley/tailspin/pull/21), #27 and
[#31](https://github.com/horststaley/tailspin/pull/31) have changed `prefs.h`, which the run had as
context, #21 adding a field to `ts_prefs`, whose `want_running` `ts_daemon_policy_sets` reads, and
the Makefile's rules that build the core have changed only as
[#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the HTTP section says.
The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/23#issuecomment-7059751632)
labels it COMPLETE_WITH_ERRORS, "Review Suggested": Aristotle finished, but the results might not
match what was asked, though the results themselves are machine-checked, as any finished run's are.
It says everything concerns the code at that commit as submitted, built with
`-std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64` for x86-64 Linux, for calls that return,
and lists the 42 as Aristotle states them:

- Proved: the request's decisions 1 to 5: a missing policy changes nothing, every item showing, and
  an unreadable or malformed one locks every item (1, 2); `ts_policy_get` fails closed, locking an
  item out of range, any item of a policy in an unknown state, and an item with an unknown value in
  a policy it read (5); a locked item shows as locked unless the policy hides it, and never as shown
  when the policy refuses it (3); and what tailscaled enforces itself is shown, not duplicated (4).
  And the memory safety of 34 functions, all eleven of `policy.c`'s and 23 of `json.c`'s, among them
  `ts_json_parse`, `ts_json_tokenize` and the accessors `policy.c` calls, each under the caller
  obligations it states.
- Refuted: decision 8, what `ts_daemon_policy_parse` reads from tailscaled's answer. The comment's
  summary says it's proved whenever `*out` and `json[0, len)` don't share memory, and that a
  confirmed counterexample breaks it when they do.
- Unresolved: decisions 6 and 7: that `ts_policy_value_parse` reads exactly `show`, `lock` and
  `hide`, and that `ts_policy_key` and `ts_policy_item_from_key` take each item to its key and back.
  The summary says both are proved for calls where the input and the output don't overlap, and stay
  open until Aristotle is told whether overlapping calls are in scope.

In [a comment on #23](https://github.com/horststaley/tailspin/pull/23#issuecomment-7059774111),
CDT-49's thread says decision 8's wording was wrong, not the code: `ts_daemon_policy_parse` zeroes
`*out` before it reads `json`, and the decision left out that they don't overlap, which Aristotle
states as a caller obligation in its other properties. It says no caller overlaps them, nor the
input and the output of decisions 6 and 7: `client.c` passes `ts_daemon_policy_parse` a snapshot's
field with a response's body, a buffer of its own, and `policy-file.c` passes
`ts_policy_item_from_key` and `ts_policy_value_parse` its own variables with GLib's strings, as they
do on `main`. And it says another run, with the corrected wording, is for the owner to decide. The
comment that reports the run cuts its summary after the list partway through what it says of
decision 5, then repeats decision 8 as the list states it; it links to the run's project on
Aristotle's site, and lists the run's files as `policy.c`, `policy.h` and the Makefile, which #23
changed, with `json.c`, `json.h` and `prefs.h` as context.

## IP prefixes that cover others

`ts_prefix_contains` and `ts_prefixes_cover` in `src/core/prefix.c`, with the static `address_bits`,
which both call, at 2881dda in [#31](https://github.com/horststaley/tailspin/pull/31), a run for
CDT-63: 5 of 6 properties proved, one unresolved and none refuted. `ts_prefix_contains` says whether
an IP prefix holds every address another does, and `ts_prefixes_cover` whether a set of prefixes
holds every address of one between them. Since #31, while the administrator's policy locks Run as
Exit Node, `ts_prefs_check_route`, in `src/core/prefs.c`, reports a subnet route this device could
offer next that would have the routes it offers cover every address of the route's family, which
they don't yet, making it an exit node all the same; it asks `ts_prefixes_cover`, through the static
`completes_family`. Neither of those two was part of the run, nor were the other functions of
`prefix.c`, `ts_prefix_parse`, `ts_prefix_mask`, `ts_prefix_is_masked` and `ts_prefix_format`, with
its five static helpers, which [#18](https://github.com/horststaley/tailspin/pull/18) added. #31
merged from that commit, as b516366, and `prefix.c` and `prefix.h` are the same on `main`. The
Makefile's rules that build the core have changed only as
[#37](https://github.com/horststaley/tailspin/pull/37) changed them, and #37 has also added rules
that install Tailspin, both of which the HTTP section says;
[#32](https://github.com/horststaley/tailspin/pull/32), merged as e3e1e9f, has also added a rule,
with its comment, for the README's pictures, and
[#33](https://github.com/horststaley/tailspin/pull/33), merged as 293b36d, changed one of its
comments. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/31#issuecomment-7074579228)
labels it COMPLETE_WITH_ERRORS, "Review Suggested", as for #23's and #22's runs. It says properties
1 to 3 are proved for `ts_prefix_contains` and `ts_prefixes_cover`, for the code as submitted at
that commit, built with the Makefile's configuration,
`-std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64` on Linux x86-64, and that property 4,
the recursion bound, isn't verified, as the formal statements available to the run can't express it.
The text it shows doesn't say whether the results are only for calls that return. It lists the six
as Aristotle states them:

- Proved: no undefined behaviour in `ts_prefix_contains` for any two prefixes, whatever their fields
  hold, even the same one twice, reading only those two and never past the end of their addresses,
  writing only its locals and leaving both unchanged; nor in `ts_prefixes_cover` and all its
  recursive calls, for any prefix `p`, whatever its fields hold, and `set` pointing to any `n`
  prefixes, or anywhere, `NULL` included, when `n` is 0, reading only `p` and those, writing only
  their locals and leaving all unchanged; nor in `address_bits`, for a prefix whose `v6` is
  initialised, which reads only that, writes nothing, and gives 128 when it's true and 32 when it's
  false. For any two prefixes, `ts_prefix_contains(p, q)` is true exactly when they're of one
  family, `p` is no longer than `q`, nor than its family's 32 or 128 bits, and their addresses'
  first `p->bits` bits are the same; so, for well-formed ones, exactly when `p` holds every address
  `q` does. And for a well-formed `p` and any `set`, `ts_prefixes_cover(set, n, p)` is true exactly
  when every address of `p` is one some prefix of `set` holds, those of the other family and
  malformed ones holding none of `p`'s, and a prefix's address bits past its length ignored, so that
  it counts as its network; so it's false for an empty set, a single address is covered exactly when
  some prefix of `set` holds it, and duplicates, overlaps and order change nothing.
- Unresolved: the recursion bound, that each call of `ts_prefixes_cover` makes at most two recursive
  calls, each on a prefix of `p`'s family one bit longer than `p`, and none once `p` is as long as
  its family's addresses, nor for a malformed `p`, so that the recursion below a call on `p` goes at
  most as many calls deep as `p` is short of that length, at most 128 for a well-formed `p`.

Its summary after the list stops partway through what it says of `ts_prefix_contains`'s result; it
links to the run's project on Aristotle's site, and lists the run's files as `prefix.c` and
`prefix.h`, which #31 changed, with the Makefile as context.

## The network check's parsers

`ts_stun_parse_response`, `ts_stun_request` and `ts_stun_addr_format` in `src/core/stun.c`, with the
static functions they call, `get16`, `get32`, `put16`, `put32`, `crc32` and `read_address`, and
`reply_known`, `line_at` and `contains` in `src/core/netcheck.c`, at 0baeab4 in
[#34](https://github.com/horststaley/tailspin/pull/34), a run for CDT-41: 14 of 14 properties
proved, none refuted or unresolved. 0baeab4 is on e3e1e9f, from which it changes only this note.
Since then, [#41](https://github.com/horststaley/tailspin/pull/41) has changed two functions of
`netcheck.c` the run didn't verify: `send_probe` notes that a STUN request went out, in a new field
of the report that `netcheck.h` declares, `stun_sent`, and `port_map_start` leaves port mapping
unknown unless it asks a router, and asks none where a test's new option, `no_router`, says so; it
has also changed comments in `netcheck.h`. The functions the run verified read the same, and the
run's other sources and headers are as `main` has them. The Makefile's rules that build the core
have changed only as [#37](https://github.com/horststaley/tailspin/pull/37) changed them, and #37
has also added rules that install Tailspin, both of which the HTTP section says;
[#33](https://github.com/horststaley/tailspin/pull/33), merged as 293b36d, has also changed one of
the Makefile's comments, [#39](https://github.com/horststaley/tailspin/pull/39), merged as 25f92f8,
the rules that build and link the three tests that start a D-Bus daemon of their own,
[#40](https://github.com/horststaley/tailspin/pull/40), merged as 2ca2e47, the rule that builds
the window of the tests' Tailspin and two comments, adding rules that build, link and run the
watcher's test, and #41 those that build the ping test.

Since [#9](https://github.com/horststaley/tailspin/pull/9), Tailspin can check the network from this
device's page. It sends STUN Binding Requests, which `ts_stun_request` writes, over UDP to
Tailscale's DERP servers, and `ts_stun_parse_response` reads their answers, which give this device's
address and port as a server saw them; `ts_stun_addr_format` writes those as text. It asks the DERP
servers that answer plain HTTP for `/generate_204`, and `reply_known`, with `line_at`, reads their
answers, to tell a server from a captive portal, and, when no STUN answer comes from any region, to
time each region over TCP. And when it asks about port mapping, `contains` looks for UPnP's Internet
gateway device in the answers. Each of these answers is bytes from the network: a UDP answer may
come from any host that can reach the socket, and a plain-HTTP answer from anything on the way.

The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/34#issuecomment-7097467231)
counts 56 of 56 properties proved. The run continued the Aristotle project of #10's run on the
tray's menu, which proved 42 of 42 of `dbusmenu.c`, and besides these functions' 14 the comment
lists 42 of `dbusmenu.c`'s, though this run's files don't include `dbusmenu.c`, and what it shows of
its summary speaks only of the twelve functions here. It says the three properties asked for are
proved for them at that commit, as submitted, built as the Makefile builds the core, with
`-std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64`, on Linux x86-64 with glibc's headers,
for calls that return. It takes `strncasecmp` as in the POSIX locale, as the request did, though
Tailspin runs in the user's locale, for which POSIX leaves its result unspecified; its text doesn't
say what the run assumed of `inet_ntop`, which the request took as POSIX documents it. Two of the
caller conditions it states are ones Aristotle asked about during the run, and Tailspin's callers
meet: with `len` 0, `buf` still points to a live object of at least one byte, for `contains`,
`line_at` and `reply_known`; and `buf[0, size)` doesn't overlap `*addr`, for `ts_stun_addr_format`.
It lists the 14 as Aristotle states them, all proved:

- No undefined behaviour in each of the twelve functions, under the caller conditions it states,
  each reading and writing only what the request gave, besides `errno`: `ts_stun_parse_response`
  leaves `buf` unchanged, and writes `txid` and `*mapped` only when it returns `TS_STUN_OK`;
  `ts_stun_request` reads back only bytes of `out[0, 32)` it has written, and leaves all 40
  initialised; `ts_stun_addr_format` leaves `*addr` unchanged and, when `size` isn't 0, a
  NUL-terminated string in `buf`; and `read_address` writes `*out` only when it returns true, which
  it does exactly for a well-formed address. Some of these rows also give results: `line_at`'s, the
  line's length, or -1 without a line feed; `get16`'s and `get32`'s big-endian values; and the first
  36 of `ts_stun_request`'s bytes, the request's header with `txid`, its SOFTWARE attribute
  "tailnode", and its FINGERPRINT attribute's type and length.
- `ts_stun_parse_response`'s result, as the request gave it: `TS_STUN_NOT_STUN`,
  `TS_STUN_NOT_SUCCESS` or `TS_STUN_MALFORMED` in the cases it listed, and otherwise `TS_STUN_OK`,
  with the transaction ID, and the port and address of the last XOR-MAPPED-ADDRESS, XOR'ed back, or,
  with none, of the last MAPPED-ADDRESS, an IPv4-mapped IPv6 address given as IPv4; other attributes
  are skipped, and the bytes after the message's length don't change the result.
- `reply_known`'s result, as the request gave it: with no line feed, `ended`, with status 0 and no
  answer; for a first line that isn't an HTTP/1.x status line, true with status 0; for a status
  other than 204, true with that status; for 204 with the head's end in the buffer, true, answered
  exactly when the first X-Tailscale-Response header, in any ASCII case, holds `expect`; otherwise
  false, or, once ended, true with status 0. When it returns false, nothing is claimed of the status
  and the answer unless there was no line feed.

Its summary after the list stops partway through what it says of the second property; it links to
the run's project on Aristotle's site, and lists the run's files as `stun.c` and `netcheck.c`, which
#34 doesn't change, with `stun.h`, `netcheck.h`, `derpmap.h`, `strbuf.h` and the Makefile as
context.

## The tray's menu

All of `src/ui/dbusmenu.c` at dba68a5 in [#10](https://github.com/horststaley/tailspin/pull/10),
where `dbusmenu.c`, `dbusmenu.h` and the Makefile are the same as on `main` at 005d523: 42 of 42
properties proved. That's the menu as CDT-40 fixed it on `main`:
[#7](https://github.com/horststaley/tailspin/pull/7), merged as 95af029, has new IDs start again
from 1 after 2^31 − 1, past those items still have, and has `ts_dbus_menu_free` stop following
everything before it lets go of anything; [#11](https://github.com/horststaley/tailspin/pull/11),
merged as 005d523, has a rebuild count the menu as current from before it reads it, follow each
model as it meets it, and let go of the old tree and of the models it no longer shows last, and has
the menu rebuild until it's current. Since then,
[#17](https://github.com/horststaley/tailspin/pull/17), merged as b4723a4, has changed
`ts_dbus_menu_export` on `main`, and its comment in `dbusmenu.h`, so that a second export fails,
setting the error, before it allocates anything else; a first export does as it did, and the
assumptions below have Tailspin export a menu at most once. The rest of `dbusmenu.c` is as the run
had it, and the Makefile's rules that build it have changed only as #13 and
[#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the HTTP section says.
#13 also has the window free the tray icon, and with it the menu, and make them again, as the
preferences say, but only while the window is in the application, and gives the icon a bus
connection of its own, which `tray.c` closes after it frees the menu. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/10#issuecomment-7039429276)
says the three properties asked for, below, are proved for the code as it is, under the assumptions
below as they're stated (the request numbered them 1 to 7; its sixth is the fourth and fifth bullets
here), for any sequence of events in a menu's life, and that they cover calls that return:
termination isn't claimed. It says the run took the app's build, where `TS_DBUS_MENU_MAX_ID` is
`G_MAXINT32`, with `-std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64` on Linux x86-64 and
GCC's implementation-defined behaviour, and compiled the file against GLib 2.84.4's headers, taking
GLib's behaviour to be 2.80's. Its text stops partway through the first of the three: of the GLib
and GDBus argument requirements it lists as checked at each call, it gets only as far as every
string made into a GVariant string being valid UTF-8. It doesn't say what the 42 cover; it links to
the run's project on Aristotle's site, and lists the run's files as `dbusmenu.c`, with `dbusmenu.h`
and the Makefile as context.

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

## Exit nodes by name

`find_exit_node` in `src/ui/actions.c` and the seven helpers it calls, `target_init`,
`target_clear`, `folds_to`, `has_address`, `node_matches`, `offers_exit_node` and `no_exit_node`, at
98557da, a commit of [#16](https://github.com/horststaley/tailspin/pull/16)'s branch from before it
was rewritten, a run for CDT-48: 14 of 14 properties proved, none refuted or unresolved.
`find_exit_node` finds the exit node a target names, for Tailspin's action that uses one: a device's
name, MagicDNS name, host name, Tailscale address or stable ID. `actions.c` at 98557da is the one
#16 merged as a480eef. The eight functions read the same on `main`, and so does `ts_search_fold` in
`src/ui/search.c`, which they call. Since the run,
[#20](https://github.com/horststaley/tailspin/pull/20),
[#23](https://github.com/horststaley/tailspin/pull/23) and
[#21](https://github.com/horststaley/tailspin/pull/21) have changed other parts of `actions.c` and
`actions.h`, and [#18](https://github.com/horststaley/tailspin/pull/18) added a function to
`accounts.h`. Of the run's context, [#15](https://github.com/horststaley/tailspin/pull/15) and #19
have changed other parts of `search.c`, `search.h` and `client.h`, and #23, #21 and
[#28](https://github.com/horststaley/tailspin/pull/28) of `client.h` too; #19 gave `status.h`'s
`ts_peer`, which these functions read, another field,
[#27](https://github.com/horststaley/tailspin/pull/27) added a function to `status.h`, and #28 gave
its `ts_status`, which they read too, another field and added a function; #19, #21, #18, #27 and
[#31](https://github.com/horststaley/tailspin/pull/31) have changed `prefs.h`;
[#41](https://github.com/horststaley/tailspin/pull/41) has given `netcheck.h`'s report and options a
field each, which these functions don't read, and changed comments in it; and
[#42](https://github.com/horststaley/tailspin/pull/42), merged as 8d23958, has given `client.h` and
`format.h` a function each, and the snapshot, `TsSnapshot`, a field, which these functions don't
call or read. The run's other
headers are as they were, and the Makefile's rules that build `actions.c` have changed only as #13
and [#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the HTTP section
says. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/16#issuecomment-7048554690)
says each of the eight is proved from its own code: properties 1 to 7 for `find_exit_node`, and a
memory-safety and behaviour result for each helper, about calls that return; termination, its
property 8, isn't proved, and as agreed is only an observation. It states the first three in full:
the result is never `&status->self`; a result that isn't `NULL` has `exit_node_option` true; and the
first of `BY_ID`, `BY_ADDRESS`, `BY_DNS_NAME`, `BY_NAME` and `BY_HOST_NAME` under which any searched
device matches decides the result. Its text stops partway through the fourth, and doesn't say what
the run assumed of GLib, which these functions call, or of `ts_status_find_peer`, which
`find_exit_node` calls and whose `status.c` the run didn't have. It links to the run's project on
Aristotle's site, and lists the run's files as `actions.c`, `actions.h`, `accounts.h` and the
Makefile, which #16 changed, with `client.h`, `search.h` and `search.c`, and `status.h`, `format.h`,
`prefs.h`, `profiles.h`, `taildrop.h`, `localapi.h`, `derpmap.h`, `netcheck.h` and `ping.h` from
`src/core`, as context.

## Holding Tailspin while an action runs

`ts_actions_run`, `ts_actions_run_for`, `start_next`, `finish`, `fail`, `on_sent`, `on_fetched`,
`send_change`, `send_edit`, `mark_sent`, `use_exit_node`, `use_named_exit_node`, `switch_account`,
`in_tailnet`, `response_error`, `what`, `ts_actions_error_quark` and `run_free` in
`src/ui/actions.c`, eighteen of the functions that run Tailspin's actions, at 4634e81 in
[#20](https://github.com/horststaley/tailspin/pull/20), a run for CDT-50: 21 of 21 properties
proved, none refuted or unresolved. Since #20, an action holds the default `GApplication` from its
start to its end, so that Tailspin runs on till tailscaled has answered, though its last window
closes meanwhile. #20 merged from that commit, as b6e2dca. Since then,
[#23](https://github.com/horststaley/tailspin/pull/23) has had `start_next`, once it has taken the
hold and emitted "started", fail an action the administrator's policy doesn't allow, and
[#21](https://github.com/horststaley/tailspin/pull/21) changed `on_fetched`, `use_exit_node` and
`use_named_exit_node`, to use the exit node tailscaled recommends and to let it choose one itself.
#23 also gave `action_info`, the table of actions `what` reads, a column for the policy item, if
any, that covers each action, and added an entry to the table of D-Bus errors
`ts_actions_error_quark` registers, which the run's property counts as seven; it has eight. The
other fourteen functions read the same, and #21 and #23 also changed `actions.h`.
[#36](https://github.com/horststaley/tailspin/pull/36)'s run, in the next section, verified the four
that changed as `main` has them, and `allowed`, with eleven of the other fourteen, all but `what`,
`run_free` and `ts_actions_error_quark`. The run's context is from before
[#19](https://github.com/horststaley/tailspin/pull/19) merged; since then, #19, #23, #21 and
[#28](https://github.com/horststaley/tailspin/pull/28) have changed `client.h`, #19 `search.h`,
[#18](https://github.com/horststaley/tailspin/pull/18) `accounts.h`, #19, #21, #18,
[#27](https://github.com/horststaley/tailspin/pull/27) and
[#31](https://github.com/horststaley/tailspin/pull/31) `prefs.h`, #19, #27 and #28 `status.h`, and
[#41](https://github.com/horststaley/tailspin/pull/41) `netcheck.h`, giving its report and options a
field each, which these functions don't read, and changing comments in it, and
[#42](https://github.com/horststaley/tailspin/pull/42), merged as 8d23958, `client.h` and
`format.h`, adding a function to each, and to the snapshot, `TsSnapshot`, a field, which these
functions don't call or read. Among those changes are
fields that #19, #23 and #21 added to the snapshot, `TsSnapshot`, #21 to `ts_prefs`, #19 to
`ts_peer` and #28 to `ts_status`, four structures these functions read; the rest
is as it was, and the Makefile's rules that build `actions.c` have changed only as
[#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the HTTP section says.
The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/20#issuecomment-7055403980)
says the four properties asked for are proved of `actions.c` as it is at that commit, built as the
Makefile builds the app, with `-std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64` on Linux
x86-64, for calls that return, and lists the 21 as Aristotle states them, all proved:

1. **Balance.** For whatever the handlers of "started", "sent" and "done", and the callbacks given
   to `ts_actions_run_for`, do within the request's assumptions, which the comment refers to but
   doesn't give: as each action starts, it calls `g_application_get_default()` once and, when that
   gives an application, takes a reference to it and holds it, once each; it releases it and drops
   the reference, once each, after the action's "done" signal and after its task's result is
   returned. No application is released or unreferenced that wasn't held, nor one twice.
2. **Holding throughout.** Once an application is held, the holds fall to none only when no action
   is queued or runs, provided there was a default application at each start; when an action ends
   while another waits, the next one's hold is taken before the ended one's is released; and outside
   `start_next` and `finish`, an application is held, at most one, exactly while an action runs that
   found a default application as it started.
3. **Order.** The actions run in the order asked, one at a time, each starting only after every one
   asked before it has ended, with its own steps in order.
4. **No undefined behaviour** in each of the eighteen functions, which, but for `what`, which calls
   none, pass GLib only arguments its documentation allows, under the caller obligations each
   states: one property each.

The comment states no property of `find_account`, which `switch_account` calls, nor of
`account_matches` and `several_accounts`, which `find_account` calls, nor of `find_exit_node` and
its helpers, which `use_named_exit_node` calls and the run in Exit nodes by name verified. It
doesn't say what the run assumed of GLib, beyond what the properties say of its calls, nor of the
functions of Tailspin's other files these call, such as the client's and `prefs.c`'s, whose sources
the run didn't have; and its summary after the list stops partway. It links to the run's project on
Aristotle's site, and lists the run's files as `actions.c`, `actions.h` and the Makefile, which #20
changed, with `client.h`, `accounts.h` and `search.h`, and `localapi.h`, `prefs.h`, `profiles.h`,
`status.h`, `format.h`, `taildrop.h`, `derpmap.h`, `netcheck.h`, `ping.h` and `services.h` from
`src/core`, as context.

## Holding Tailspin while an action runs, on main

`start_next`, `allowed`, `finish`, `fail`, `ts_actions_run_for`, `ts_actions_run`, `on_sent`,
`on_fetched`, `send_change`, `send_edit`, `mark_sent`, `use_exit_node`, `use_named_exit_node`,
`switch_account`, `in_tailnet` and `response_error` in `src/ui/actions.c`, sixteen of the functions
that run Tailspin's actions, at 9a7e197 in [#36](https://github.com/horststaley/tailspin/pull/36), a
run for CDT-41: 21 of 21 properties proved, none refuted or unresolved. 9a7e197 is on 0d7940b, from
which it changes only this note. The run's sources and headers are as `main` has them, but for
`netcheck.h`, whose report and options [#41](https://github.com/horststaley/tailspin/pull/41) has
given a field each, which these functions don't read, and whose comments it has changed, and
`client.h` and `format.h`, to which [#42](https://github.com/horststaley/tailspin/pull/42), merged
as 8d23958, has added a function each, and to the snapshot, `TsSnapshot`, a field, which these
functions don't call or read; and the Makefile has changed only as
[#37](https://github.com/horststaley/tailspin/pull/37) changed it, which the HTTP section says, as
[#39](https://github.com/horststaley/tailspin/pull/39), merged as 25f92f8, changed the rules that
build and link the three tests that start a D-Bus daemon of their own, as
[#40](https://github.com/horststaley/tailspin/pull/40), merged as 2ca2e47, changed the rule that
builds the window of the tests' Tailspin and two comments, adding rules that build, link and run
the watcher's test, and as #41 changed those that build the ping test.

The run in the section before verified eighteen of `actions.c`'s functions at a commit of
[#20](https://github.com/horststaley/tailspin/pull/20), from before
[#23](https://github.com/horststaley/tailspin/pull/23) had `start_next`, once it has taken the hold
and emitted "started", fail an action the administrator's policy doesn't allow, through the new
`allowed`, and before [#21](https://github.com/horststaley/tailspin/pull/21) changed `on_fetched`,
`use_exit_node` and `use_named_exit_node`. This run brings that proof up to `main`, with the
policy's refusal. It covers `allowed` and fifteen of the eighteen, and leaves out `what` and
`ts_actions_error_quark`, which these call, and `run_free`, which `ts_actions_run_for` gives each
action's task to free its data, as a request names at most sixteen functions; the request took those
three as their code says. For the same limit it leaves out `find_exit_node` and `find_account`,
which `use_named_exit_node` and `switch_account` call, and the request took them as finding a node
or an account, or failing with an error: the run in Exit nodes by name verified `find_exit_node`,
whose code is the same on `main`, and no run has verified `find_account`. No property is about which
change an action sends tailscaled, nor which exit node or account it picks: the owner left what
Tailspin sends tailscaled for a later ticket.

The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/36#issuecomment-7118459043)
counts 97 of 97 properties proved. The run continued the Aristotle project of
[#10](https://github.com/horststaley/tailspin/pull/10)'s run on the tray's menu, #34's on the
network check's parsers and #35's on the recommended exit node, and besides these functions' 21 the
comment lists the 76 that #35's comment does, though this run's files include none of their code,
and what it shows of its summary speaks only of `actions.c`. It says the five properties asked for
are proved of `actions.c` at that commit, as submitted, with no undefined behaviour in each of the
sixteen functions, and that "the whole project builds with no unfinished proofs and no added
axioms". Its text doesn't give the build's flags, nor say whether the results are only for calls
that return, as the request took them to be, nor what the run assumed of GLib, of the functions of
Tailspin's other files these call, whose sources it didn't have, or of `find_exit_node` and
`find_account`, beyond what the rows' caller conditions say. During the run, Aristotle asked whether
it could take the properties as about the one `TsActions` a Tailspin process has, and the author
answered yes: the application makes one as it starts up, and a command line that runs an action
itself, finding no Tailspin running to hand it to, makes its own, and never starts up as the
application. The rows of `ts_actions_run_for` and `ts_actions_run` say, in their caller conditions,
that `self` is the process's `TsActions`. It lists the 21 as Aristotle states them, all proved:

- Balance, as the request gave it: as each action starts, `start_next` calls
  `g_application_get_default()` once and, exactly when it gives an application, references and holds
  it once each; `finish` releases it and then drops the reference, once each, after the action's
  "done" emission has returned and its task's result was returned; so an application's releases so
  far and its holds not yet released always add up to its holds so far, and there are never more
  unreferences than references. This holds too for an action the policy refuses. The summary adds
  that both come after "its task has been let go and the next action has started".
- Holding throughout, as the request gave it: (a) once the actions hold an application, their holds
  fall to none only when no action is queued or runs, provided `g_application_get_default()` gave
  one at each start; (b) whenever `finish` releases it, no action is between its start and the
  return of its "started" emission, nor emitting "sent", and either none waits, or another runs that
  has already taken its own hold, if it found an application as it started; and (c) outside
  `start_next` and `finish`, they hold at most one, exactly while an action runs that found one as
  it started, and `self->app` is that one, or `NULL`.
- Order, as the request gave it: the actions run one at a time, in the order asked, each starting
  after every one asked before it has ended, with its own steps in order: for an action a policy
  item covers, the policy read and asked after "started", then, unless the policy refused it, at
  most one fetch and one change, and at most one "sent", before the change's request. The row adds
  that each call the `g_return_if_fail` checks let through queues exactly one action, with the
  action, target and platform data it was given, and that a call they stop queues nothing and
  changes nothing. It makes no claim about the order of the tasks' callbacks, nor that one action's
  whole "done" emission comes before the next one's start: an action ends, as the request puts it,
  when `finish` pops it, just before its "done".
- The policy's refusal, as the request gave it: `allowed` reads no policy for connect and
  disconnect; for an action a policy item covers, `start_next` calls it once, after "started" and
  before any request to tailscaled, and it reads the policy once and asks it once of the action's
  item; when the policy allows the action, it goes on, and when not, it ends before `start_next`
  returns, with no request to tailscaled and no "sent", its "done" emitted with `sent` false and a
  `TS_ACTIONS_ERROR_LOCKED` error whose message is `what`'s text for the action, ": " and the
  policy's refusal, which is its task's result too; and `allowed` frees the policy and the refusal
  once each.
- The bookkeeping, as the request gave it: called from outside the actions, `ts_actions_run` and
  `ts_actions_run_for`, and `on_sent` and `on_fetched` as the main loop calls them, leave it
  consistent, with an action running with a request to tailscaled outstanding, or none queued.
- No undefined behaviour in each of the sixteen functions, one row each, each but `response_error`'s
  leaving the bookkeeping consistent again, under the caller conditions it states: among them, that
  `ts_actions_run_for` and `ts_actions_run` are called while no action runs, or the running one is
  inside its "started" or "sent" emission or waits for tailscaled's answer; that `finish` and `fail`
  get the running action's task with no request outstanding; and that the main loop calls `on_sent`
  and `on_fetched` for the running action's outstanding request. Two rows also give results:
  `in_tailnet` returns `TRUE` changing nothing, or `FALSE` having failed the action, and
  `response_error` returns a new error in `TS_ACTIONS_ERROR`, changing nothing else.

Its summary after the list stops partway through what it says of the second property; it links to
the run's project on Aristotle's site, and lists the run's files as `actions.c`, `actions.h`,
`accounts.h`, `client.h`, `policy-file.h` and `search.h`, which #36 doesn't change, with
`localapi.h`, `prefs.h`, `prefix.h`, `profiles.h`, `status.h`, `suggest.h`, `policy.h`, `format.h`,
`taildrop.h`, `derpmap.h`, `netcheck.h`, `ping.h` and `services.h` from `src/core`, and the
Makefile, as context.

## The mini window's exit node picker

Ten of the thirteen functions of `src/ui/exit-node-menu.c`, and that `ts_menu_shape` is injective,
at a02c2db in [#22](https://github.com/horststaley/tailspin/pull/22), a run for CDT-47: 12 of 13
properties proved, one unresolved and none refuted. `exit-node-menu.c` makes the mini window's exit
node picker, a menu, and says what the mini window shows of the exit node in use. a02c2db is a
commit of #22's branch, followed by four that changed neither `exit-node-menu.c` nor
`exit-node-menu.h`, and #22 merged as 5028cb2. Both files read the same on `main`. Of the run's
other files, [#28](https://github.com/horststaley/tailspin/pull/28) has since changed `client.h`,
[#18](https://github.com/horststaley/tailspin/pull/18) `accounts.h`,
[#27](https://github.com/horststaley/tailspin/pull/27) and #28 `status.h`, #18, #27 and
[#31](https://github.com/horststaley/tailspin/pull/31) `prefs.h`, and #18 and #27 `policy.h`, among
those changes fields that #28 added to `ts_status` and #27 to `ts_daemon_policy`, both held in the
snapshot these functions read; [#41](https://github.com/horststaley/tailspin/pull/41) has given
`netcheck.h`'s report and options a field each, which these functions don't read, and changed
comments in it; [#42](https://github.com/horststaley/tailspin/pull/42), merged as 8d23958, has
given `client.h` and `format.h` a function each, and the snapshot a field, which these functions
don't call or read; the rest are as they were, and the Makefile, which the run didn't
have, builds `exit-node-menu.c` as it did then, but for what
[#37](https://github.com/horststaley/tailspin/pull/37) has changed, which the HTTP section says. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/22#issuecomment-7062962021)
labels it COMPLETE_WITH_ERRORS, "Review Suggested", as for #23's run, and says properties 1 to 3 are
verified for `exit-node-menu.c` and `exit-node-menu.h` as submitted, with GLib 2.84's headers and no
extra build defines, for calls that return. It doesn't say what the run assumed of GLib's behaviour,
nor of the functions of Tailspin's other files these call, whose sources the run didn't have, among
them `ts_sidebar_build` and `ts_suggestion_find`, by whose results the menu's items are stated. It
lists the 13 as Aristotle states them:

- Proved: no undefined behaviour in `ts_exit_node_menu_new`, `exit_node_menus`, `row_node`,
  `mullvad_menu`, `append_choice`, `append_section`, `compare_texts` and `ts_exit_node_label`, those
  that allocate freeing what they allocate or handing it back, under the caller obligations it
  states; the items of the menu `ts_exit_node_menu_new` makes: "_Off" first, alone without a
  snapshot or with a failed one, and otherwise, for a status whose stable IDs are unique, the exit
  node recommended, the tailnet's other exit nodes in the sidebar's order, and Mullvad's countries
  and their cities, each section left out when it has no items; the label `ts_exit_node_label` gives
  the exit node in use; and, each without undefined behaviour too, the choice `ts_exit_node_choice`
  gives and when `ts_exit_node_can_pick` lets one pick.
- Unresolved: that `ts_menu_shape` is injective, so that two menus with the same shape have the same
  items, attributes and links. The comment says the reason is at the end of its summary, which it
  cuts, and it states no property of `ts_menu_shape`'s memory safety, nor of `append_shape` and
  `append_item_shape`, which it calls, directly or through each other; `compare_texts`, which
  `append_item_shape` sorts with, has one.

Tailspin uses `ts_menu_shape` to replace the picker's menu only when its shape changes, and, with
`--screenshot`, to compare the picker shown with the menu it should show. The comment links to the
run's project on Aristotle's site, and lists the run's files as `exit-node-menu.c` and
`exit-node-menu.h`, which #22 changed, and `client.h`, which it didn't, with `accounts.h`, and
`status.h`, `format.h`, `prefs.h`, `mullvad.h`, `sidebar.h`, `pins.h`, `services.h`, `profiles.h`,
`localapi.h`, `derpmap.h`, `netcheck.h`, `ping.h`, `taildrop.h`, `suggest.h` and `policy.h` from
`src/core`, as context.

## Notifying a failed action

`ts_command_line_notify_failure` in `src/ui/command-line.c`, with the five static functions it
calls, directly or through `notify_failure`: `failure_text`, `hint`, `shows_notifications`,
`body_markup` and `notify_failure` itself, at d8c3c8b in
[#25](https://github.com/horststaley/tailspin/pull/25), a run for CDT-52: 9 of 9 properties proved,
none refuted or unresolved. `ts_command_line_notify_failure` says why an action failed in a desktop
notification, as `--notify` does, through the desktop's notification server. #25 merged from that
commit, as 360d5c7. Since then, [#29](https://github.com/horststaley/tailspin/pull/29) has moved
`body_markup` to `src/ui/notifier.c` as `ts_notifier_body_markup`, with the same body, which
`notify_failure` now calls; [#39](https://github.com/horststaley/tailspin/pull/39) has had
`notify_failure` name the desktop file by `TS_APP_ID`, the same ID;
[#51](https://github.com/horststaley/tailspin/pull/51) has had `failure_text` and `hint` give their
text translated, and `notify_failure` take the reason from `ts_action_failure_reason` and give its
first letter a capital through a new `capitalize`, a letter past ASCII too; and
[#21](https://github.com/horststaley/tailspin/pull/21) has changed other parts of `command-line.c`.
[#53](https://github.com/horststaley/tailspin/pull/53) changes `shows_notifications` and
`notify_failure`: in a Flatpak, as `ts_flatpak_sandboxed` in `src/ui/flatpak.c` says, they ask the
desktop's notification portal instead of the server. The run's properties are of the six as the
run had them; no run has checked them as they are since.
Of the run's other files, #21, [#43](https://github.com/horststaley/tailspin/pull/43) and #51 have
changed `actions.h`, #51 to declare `ts_action_failure_reason`;
[#18](https://github.com/horststaley/tailspin/pull/18) and #51 `accounts.h`, #51 to translate its
labels; and [#44](https://github.com/horststaley/tailspin/pull/44) and
[#45](https://github.com/horststaley/tailspin/pull/45) `localapi.h`; #53 changes only
`command-line.h`'s comment on `ts_command_line_notify_failure`, which names the portal now; and the
Makefile's rules that build `command-line.c` have changed only as
[#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the HTTP section says.
The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/25#issuecomment-7061565518)
says the four properties asked for are proved of the six functions at that commit, as they are, for
calls that return. It says the file was checked with
`-D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64`, with `src/core/profiles.h` as the request pasted
it, and compiled against GLib 2.84.4's headers, the only ones it had, taking GLib's behaviour to be
2.80's, as asked; and that the five pieces of GLib's headers the six functions expand,
`g_string_free`, `g_string_append_c`, `g_string_append`, `g_str_has_prefix` and `g_strdup`, are
token for token as GLib 2.80.0 has them, which the request gave it. It doesn't say what the run
assumed of `ts_operator_command`, `ts_action_get_failure` and `ts_actions_error_quark`, from
`accounts.c` and `actions.c`, which `hint` and `notify_failure` call, the last through
`TS_ACTIONS_ERROR`, and whose sources the run didn't have; the properties state the notification's
text by what they give. It lists the nine as Aristotle states them, all proved: no undefined
behaviour in each of the six, under the caller conditions each states, among them, for
`notify_failure` and `ts_command_line_notify_failure`, an error whose message is valid UTF-8, each
freeing what it allocates or handing it back, with what `failure_text`, `hint` and
`shows_notifications` return; that `ts_command_line_notify_failure` asks the server's capabilities
once, and sends a notification at most once, only when the server answered, with markup exactly when
the server says it takes it; the notification's arguments, its body made from the error's text,
without the summary it repeats, with the hint, if any, and, with markup, `&`, `<` and `>` escaped;
and that `body_markup` escapes those three, and only those, so that its output turns back into its
input. Its summary after the list stops partway; it links to the run's project on Aristotle's site,
and lists the run's files as `command-line.c`, `command-line.h` and the Makefile, which #25 changed,
with `actions.h`, `accounts.h` and `localapi.h` as context.

## The tray's icon

All of `src/ui/tray-icon.c`, its five functions, at cc31e54 in
[#32](https://github.com/horststaley/tailspin/pull/32), a run for CDT-65: 11 of 11 properties
proved, none refuted or unresolved. `tray-icon.c` draws Tailspin's tray icon with cairo, which #32
made the app icon's swirl on a disc whose colour says whether Tailspin is connected, and whether
through an exit node, and `ts_tray_icon_pixmaps` gives it as a StatusNotifierItem's pixmaps, at each
size trays ask for, each pixel's alpha, red, green and blue in that order, not premultiplied;
`tray.c` calls it, and so, with `--screenshot`, does `screenshot.c`. cc31e54 is a commit of #32's
branch from before it was rewritten, and #32 merged as e3e1e9f; `tray-icon.c`, `tray-icon.h` and the
Makefile are the same there as at the run. On `main`, so are `tray-icon.c` and `tray-icon.h`, and
the Makefile but for one of its comments, which
[#33](https://github.com/horststaley/tailspin/pull/33), merged as 293b36d, has since changed, what
[#37](https://github.com/horststaley/tailspin/pull/37) has changed, which the HTTP section says,
the rules that build and link the three tests that start a D-Bus daemon of their own, the tray
icon's among them, which [#39](https://github.com/horststaley/tailspin/pull/39), merged as
25f92f8, has changed, the rule that builds the window of the tests' Tailspin and two comments,
which [#40](https://github.com/horststaley/tailspin/pull/40), merged as 2ca2e47, has changed,
adding rules that build, link and run the watcher's test, and those that build the ping test,
which [#41](https://github.com/horststaley/tailspin/pull/41) has changed. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/32#issuecomment-7093516737)
says the four properties asked for are verified for `tray-icon.c` at that commit, as submitted,
built as C11 with `_POSIX_C_SOURCE=200809L` and `_FILE_OFFSET_BITS=64` on x86-64 Linux, and that the
rounding in the second relies on one assumption beyond the request's list: that cairo's pixels are
premultiplied. It doesn't give that list, and the part of its summary on what was assumed, to which
it points, is past where its text stops, so it doesn't say what else the run assumed of cairo and
GLib. Two of its properties are stated for calls that return; its text doesn't say whether the
others are only for those. It lists the 11 as Aristotle states them, all proved:

- No undefined behaviour in `ts_tray_icon_pixmaps` for each of the three icons, nor in the calls it
  makes of `pixmap`, `draw_icon`, `swirl_edge` and `swirl_centre` at every size in `pixmap_sizes`;
  nor in each of those four under the conditions it states: `draw_icon` with a valid cairo context,
  and `swirl_edge` and `swirl_centre` for every finite `t` in [0, 1]. `pixmap` reads cairo's surface
  only within its `size` rows of `stride` bytes, the first `4 * size` of each, and writes every byte
  of its pixels before it hands them to `g_variant_new_from_data`.
- `pixmap` returns a `(iiay)` of `size`, `size` and `size * size * 4` bytes, each pixel's alpha,
  then its red, green and blue: with alpha 0, colour bytes 0, else each cairo's premultiplied value
  times 255 divided by alpha, rounded half up, and at most 255; and `ts_tray_icon_pixmaps` returns
  an `a(iiay)` of seven such pixmaps, at 16, 22, 24, 32, 44, 48 and 64 pixels, in that order.
- For every finite `t` in [0, 1], with `side` 1 or -1 for `swirl_edge`, `swirl_centre` calls `pow`
  only with positive bases, and it and `swirl_edge` divide only by positive numbers and store finite
  values, `swirl_edge` calling `swirl_centre` only within [0, 1]; and, for each of the three icons
  at each size in `pixmap_sizes`, every `double` `draw_icon` passes cairo is finite, and every point
  of the swirl's outline that `draw_icon` hands cairo lies within the disc it filled first.

Its summary after the list stops partway through what it says of the second property; it links to
the run's project on Aristotle's site, and lists the run's files as `tray-icon.c`, `tray-icon.h` and
the Makefile, which #32 changed, and no others.
