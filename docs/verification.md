# Formal verification

Aristotle, Harmonic's formal verification agent, is asked to prove properties of parts of Tailspin,
in the C code as it is. It proves a property with a machine-checked proof, refutes it with a
concrete counterexample, or leaves it unresolved, which means no result, not a bug. A proof holds
for the code at the commit its run names, under the assumptions it states, and in Aristotle's model
of C on Linux/x86-64, and it doesn't show that the code terminates. Where the code calls a library
other than C's standard library, such as GLib, a run takes the library's behaviour as an assumption,
and the section says what it assumes, or that the comment that reports the run doesn't say.
Aristotle doesn't return its proofs of C code, so this note records what its reports say. A change
to the code needs a new run. Each section says how its run's files have changed since; it doesn't
list the headers that later PRs have had those files include and that the run didn't have, such as
the `i18n.h` that #51's translations brought in.

A proved row is one of two kinds, and they aren't equally strong:
- **Proved with a published Lean statement.** Aristotle gives the property Lean code, the formal
  statement it proved, in the run's Lean files. What was proved can be read, and checked against
  the English.
- **Proved against a prose statement only.** The property has no public Lean statement; it's
  stated in English, as Harmonic's documentation says such a property is. The proof is Aristotle's,
  but how it turned the English into what it proved can't be inspected.

A row's kind goes by whether its property has Lean code, not by its name. The sections mark each
proved row's kind from CDT-81's group 4 on; earlier sections' rows are marked as those sections
are next changed, and until then don't say which kind they are.

## Security-critical code

This section lists every place Tailspin's own C code takes input it doesn't control, and where a bug
could leak data, corrupt memory or run the wrong action, with the functions that handle it, as
`main` had them at d8ee2ea, Tailspin 0.3.0, with the runs made since, each entry checked again
against `main`'s 0721c9b, which the section's last part counts; what an entry says holds at `main`'s
7837911 holds at 0721c9b too, as that part explains. For each it says whether a run's proof covers
those functions as `main` has them, naming the section that records it; or whether a run proved them
on code that has changed since, which needs a run again; or that no run has. Each entry without a
proof at `main`'s code gives a property to prove. The properties are proposals: each run's spec
states them as Aristotle will check them, and the owner OKs it first.

The input comes from five places: `tailscaled`'s answers over the LocalAPI socket, which carry what
other devices and their users chose, such as their names and the files they send; D-Bus calls and
signals from other programs on the session bus, and NetworkManager's answers and signals on the
system bus; the network, which the network check reads; files Tailspin reads; and the names and
paths it builds for Taildrop and Taildrive from such input. Once a parser has read `tailscaled`'s
answer, the structures it gives hold well-formed strings and counts, but what they say is still the
other devices' to choose, so the core code that indexes, sorts, counts or writes text with it is
listed too, under what Tailspin does with what it read.

Left out: the GTK screens' layout code, which takes no outside input but what it shows through GTK,
the functions that only fill a page's, a row's or a menu's widgets with what the functions listed
here give, or keep which of them shows, and the mini window's exit node picker in
`src/ui/exit-node-menu.c`, among it, though a run has proved ten of its functions, in its section,
but for `ts_exit_node_can_pick` and `ts_exit_node_choice`, which decide the exit node's action,
under D-Bus calls below, and `ts_menu_shape`, with `append_shape` and `append_item_shape`, which
decide when the picker's menu is replaced, under the pages' controls below; the screenshot mode,
`src/ui/screenshot.c`, which since [#61](https://github.com/horststaley/tailspin/pull/61) only the
tests' build has; the tests and the fake `tailscaled`; and GLib, GTK, cairo, the C library and
`tailscaled` themselves, which the proofs take as their assumptions say.

The owner chose this scope for CDT-81, what an action sends `tailscaled` and the routing tables of
`/proc` among it, and to verify its gaps in six groups, in this order, a PR and a run for each:
Taildrop's names and paths; the D-Bus calls; the LocalAPI's transport and the parsers no run has
covered; the network's replies; the files Tailspin reads, the routing tables last; and what Tailspin
does with what it read.

### Replies from `tailscaled` over the LocalAPI socket

- `ts_localapi_request`, `ts_localapi_request_if_match`, `ts_localapi_request_stream` and
  `ts_localapi_watch` in `src/core/localapi.c`, with the static `open_socket`, `fail_socket`,
  `send_all`, `send_body`, `recv_some`, `wait_io`, `now_ms`, `wait_deadline`, `wait_failed`,
  `is_cancelled`, `grow_buffer`, `receive_all`, `keep_response`, `stream_receive`,
  `receive_body_to_fd`, `write_all` and `watch_ended`, and `ts_localapi_read_fd`,
  `ts_localapi_response_free`, `ts_localapi_succeeded`, and `error_detail` and
  `ts_localapi_describe_failure`, which put an error answer's text in a message, with the static
  `format_addr`, `make_utf8` and `utf8_sequence_length`: no run before run 179, which proved what
  follows at #91's 6e7a8f5, under the conditions group 3's part A, below, records. To prove:
  for any bytes the socket gives, in reads of any size, ending or reset anywhere, no undefined
  behaviour and no leak; for `ts_localapi_request`, `ts_localapi_request_if_match` and
  `ts_localapi_request_stream`, the buffer never holds more than `max_response` and a byte more,
  besides its NUL; with `response_fd` set, a 2xx answer's body goes to it alone, never past its
  length, once `ts_http_parse_head` takes the head, `body` then an empty string, but a chunked one,
  which ends with the error set; any other answer, of any status, is kept only when
  `ts_http_parse_response` takes it, its body NUL-terminated and `body_len` long, and `etag` a copy
  of the ETag value the parser found, NULL for none or an empty one; any other end leaves `body`
  NULL and the error set; for `ts_localapi_watch`, the messages go to the callback as the reader of
  `src/core/ipnbus.c` gives them, an answer but a 200 is kept as the reader's refusal,
  NUL-terminated and at most `TS_IPNBUS_MAX_REFUSAL` bytes, with its status and no error, the
  stream's end or its stop by the callback leaves `body` NULL with no error, and any other end sets
  the error; and `error_detail` writes a NUL-terminated string of printable ASCII within `size`
  bytes, and `ts_localapi_describe_failure` a NUL-terminated, valid UTF-8 one. The code as it is
  doesn't meet that last clause where `snprintf` fails, as C lets it for a text longer than
  `INT_MAX` bytes, a translation's among them: `ts_localapi_describe_failure` calls `ts_format_trim`
  on what it left without checking, as `format.c`'s `finish` does; nor where the socket's path,
  which the command line or the environment names and which may hold any bytes, isn't valid UTF-8,
  which it copies as it is; nor where `strerror` gives text in a locale's charset other than UTF-8,
  which it copies as it is too, as `ts_translations_init` takes the environment's locale and makes
  only the translations UTF-8. Nor does it meet the clause on `etag` for an ETag value holding a NUL
  byte, which `ts_http_parse_head` takes: `keep_response` copies it with `strndup`, which stops at
  the NUL, so that a later edit's If-Match sends the value cut short, or, where what's before the
  NUL is empty or holds anything but visible ASCII, the edit isn't sent, as
  `ts_http_build_conditional_request` refuses such a tag. Group 3's first PR,
  [#90](https://github.com/horststaley/tailspin/pull/90), in `main` as 122a230, checks `snprintf`,
  giving "" where one fails, makes the path's and `strerror`'s text valid UTF-8, each byte that
  begins no UTF-8 character a `?`, and refuses such an ETag value as `TS_LOCALAPI_ERR_PROTOCOL`,
  each with a test that fails without it. Run 179 proved the clauses at #91's 6e7a8f5, as group
  3's part A, below, records.
- `ts_http_parse_head` and `ts_http_parse_response` in `src/core/http.c`, with their static helpers:
  proved at #7's 80a6a9c2, in the section on HTTP responses, on code that has changed since:
  [#44](https://github.com/horststaley/tailspin/pull/44) has had both keep where the last ETag's
  value is. To prove: #7's properties again, and that `etag_off` and `etag_len` give the last ETag
  header's value within the head; run 179 proved them at #91's 6e7a8f5, below.
  `ts_http_build_request`, `ts_http_build_conditional_request` and `ts_http_build_upload_head`, with
  `append_head`, `valid_method`, `valid_path`, `valid_tag`, `visible_ascii` and `is_tchar`: no run
  before run 179, which proved at #91's 6e7a8f5, below, for a body that's NULL or points to a live
  object, what was asked: no undefined behaviour; NULL for a method or a path the request line's
  grammar refuses, or an If-Match tag that's empty or holds anything but visible ASCII, as `http.h`
  says, so that no CR, LF or other control byte gets into the request line or the headers, and
  otherwise NULL only when memory runs out, `strbuf.c` assumed never to fail there; else exactly the
  request line, the headers and the body, which goes as the caller gave it.
- `src/core/ipnbus.c`, the event stream: the reader, `ts_notify_parse`, `ts_notify_clear`,
  `ts_ipnbus_unstreamed_reads`, `ts_ipnbus_read_all` and `ts_ipnbus_backoff_ms` proved at `main`'s
  code, in the section on the event stream; `ts_notify_reads` and `ts_notify_spaced` proved at #47's
  b22ce9a, on code that has changed since: [#50](https://github.com/horststaley/tailspin/pull/50)
  added Taildrive's shares to both. Run 196 proved the two again at #97's 20aa14c, whose `ipnbus.c`
  reads as `main`'s, as rows 646 and 647, under the conditions group 3's part D, below, records.
  `src/ui/bus.c`, which watches the stream on a thread of its own and hands what it tells to the
  main loop: `watch_thread`, `on_message`, `post`, `deliver`, `event_free`, `describe_down`,
  `wait_to_retry`, `drain`, `shared_ref`, `shared_unref`, `stopping`, `open_pipe`, `poke`,
  `ts_bus_new`, `ts_bus_retry` and `ts_bus_free`: run 208, at #100's 7970bb6, whose `bus.c` is
  `main`'s, proved, in group 3's part E, below, each function's behaviour and memory safety, some as
  restated; and, of a model of one bus whose steps are those functions' contracts, that each message
  reaches the main loop at most once, in order, and, once its source is dispatched, is freed exactly
  once, that no callback starts from the moment `ts_bus_free` sets `freed`, and that the thread
  holds the shared state till it ends. Open:
  that a run of the two threads is a run of that model, argued in words, and with it that the last
  holder of the shared state, and it alone, frees it.
- `ts_json_tokenize`, `ts_json_parse`, its accessors and `ts_json_free` in `src/core/json.c`, and
  `src/core/fields.c`: proved at `main`'s code, in the section on devices by person, and before it
  in those on JSON and on fields when memory runs out, the latter's run proving that `ts_json_parse`
  leaks nothing, whether or not memory runs out.
- `ts_status_parse` in `src/core/status.c`, with its static helpers: #60's run, in the section on
  devices by person, claims no freedom from leaks for `ts_status_parse`, nor for `user_entry`,
  `parse_peer`, `parse_peers` and `parse_caps`, and no run proved it before run 188; and it left
  unresolved, as row 4, that nothing else `ts_status_parse` gives changes, compared with its code at
  0948c3f. The owner chose to set row 4 aside, not proved: it compares the code with a version no
  longer in the tree, which a run would need besides `main`'s files, and the parse hasn't changed
  since #60. Until group 3's part B, no row stated the rest of what `ts_status_parse` gives, which
  row 4 pinned only against that version: its top-level fields, when it returns true, and
  `have_self`. In row 4's place, that part's spec run, in #92, stated row 541, whose words fall
  short of the whole result, though its Lean gives it whole; run 188 proved row 541 at #92's
  9f77e6e, and that `ts_status_parse` leaks nothing, for any bytes, whether or not memory runs out,
  which row 540 claims; row 540 stays unresolved as worded, for two of its contracts on static
  functions, which rows 557 and 558 state again and prove, as the part's record, below, says.
- `ts_status_parse` and `ts_status_clear` in `src/core/status.c`, with the static `user_entry`,
  `parse_peer`, `parse_peers`, `add_cap`, `parse_caps`, `peer_clear` and `ends_with`, and
  `ts_peer_is_mullvad` and `ts_backend_state_from_string`: proved at `main`'s code, in the section
  on devices by person, but for the leaks and the property above. `status.c`'s others, which read
  what it gives: `ts_status_find_peer`, `ts_peer_route_approved` with `contains`,
  `ts_peer_describe_connection`, `ts_status_self_has_cap`, `ts_status_debug_line`, `ts_logged_out`
  and `ts_can_log_out`: proved by run 118, at #87's fa267d7, as rows 244 to 259, below, with
  `ts_logged_in`'s memory safety as row 260: no undefined behaviour for a status `ts_status_parse`
  gave; `ts_peer_describe_connection` writes nothing for a `size` of 0, else a NUL-terminated, valid
  UTF-8 string within `buf[0, size)`, `""` where `snprintf` failed, as #87's 3baa1ca has it check;
  and `ts_status_find_peer` gives the first peer with the ID, or NULL. Run 163's move of the Lean
  project left these rows, and those above, out of its build, as the section on what Tailspin does
  with what it read records; run 188 proved them again at #92's 9f77e6e, as rows 509 to 539, below,
  with rows 550 to 556 for the clauses of rows 245 to 254 that the new rows leave out. `debug_info`
  and `ts_about_dialog_new` in `src/ui/about.c`, which put `ts_status_debug_line`'s line after the
  versions of Tailspin and its libraries in the text the About window offers to copy or save: no
  run. To prove: `debug_info`'s text is the versions and that line, as its comment says, whatever
  the status holds.
- `ts_prefs_parse` and `ts_prefs_clear` in `src/core/prefs.c`: no run before run 188, which proved
  what follows at #92's 9f77e6e, as rows 502 and 503, below. To prove: for any bytes, whether or not
  memory runs out, no undefined behaviour and no leak; true exactly for a JSON object, nested at
  most `TS_JSON_MAX_DEPTH` deep, as `ts_json_parse` takes it, memory allowing, with each string and
  list as `ts_field_string` and `ts_field_strings` read them and each flag as `ts_field_bool` does;
  on false, `*out` zeroed.
- `ts_profile_parse`, `ts_profiles_parse`, `ts_profile_clear` and `ts_profiles_free` in
  `src/core/profiles.c`, with the static `profile_from`: no run before run 188, which proved what
  follows at #92's 9f77e6e, as rows 504 to 508 and 549, below. To prove: for any bytes, whether or
  not memory runs out, no undefined behaviour and no leak; `ts_profile_parse` reads `null` as the
  new profile and otherwise takes an object, and `ts_profiles_parse` reads `null` as none and
  otherwise takes an array, skipping elements that aren't objects or have no ID, as `profiles.h`
  says, `*n` the number it gives; each string as `ts_field_string` reads it; and on false, `*out`
  empty.
- `ts_taildrop_parse_waiting`, `ts_waiting_files_free` and `ts_taildrop_access_denied` in
  `src/core/taildrop.c`: no run before run 191, which proved what follows at #95's 24fa096, as rows
  580 and 582, "memory allowing" by a result it didn't publish, and `ts_taildrop_access_denied` as
  row 628, for a body that's NULL or points to a live object, as every caller's does, in the section
  on names and paths for Taildrop and Taildrive. To prove: for any bytes, no undefined behaviour and
  no leak; true exactly for `null` or an array of objects, nested at most `TS_JSON_MAX_DEPTH` deep,
  as `ts_json_parse` takes it, each with a `Name` that `ts_field_string` reads as non-empty, as it
  doesn't one holding U+0000, memory allowing, giving one file for each, in order, its name a copy
  of `Name` and its size `Size` as `ts_field_int64` reads it; on false, `*out` NULL and `*n` 0.
- `ts_suggestion_parse` in `src/core/suggest.c`: no run before run 188, which proved what follows at
  #92's 9f77e6e, as row 542, below; `suggest.c`'s other functions are proved at `main`'s code, in
  the section on the recommended exit node on main. To prove: for any bytes, no undefined behaviour
  and no leak; the ID and name as `ts_field_string` reads them, or none, and on false the suggestion
  cleared.
- `ts_ping_parse` and `ts_ping_result_clear` in `src/core/ping.c`, with the static `get_string`,
  `get_bool`, `get_region` and `get_latency`: no run before run 188, which proved what follows at
  #92's 9f77e6e, as rows 543 to 548, 560 and 561, below; `ts_ping_parse_seconds`, with `is_digit`
  and `take_digit`, is proved at `main`'s code, in the section on ping latency. To prove: for any
  bytes, no undefined behaviour and no leak; true exactly as `ping.h` says, but that a text nested
  deeper than `TS_JSON_MAX_DEPTH` is refused, as `ts_json_parse` refuses it, a reply's latency taken
  when it's at most an hour once rounded to the microsecond, and refused where
  `ts_ping_parse_seconds` refuses its number, as one longer than 256 characters, and the region's ID
  where `ts_json_get_int64` does, as one with a fraction or an exponent or past 64 bits, and on
  false `*out` empty; `local_ip` as `IsLocalIP` says; for a reply, the latency as
  `ts_ping_parse_seconds` reads it, and the way it came a peer relay when `PeerRelay` names one,
  with it as the endpoint, else DERP when the region's ID is more than 0, with that ID and
  `DERPRegionCode`, else direct when `Endpoint` names one, with it, else unknown; and each string a
  copy, "" for none.
- `ts_services_parse` and `src/core/services.c`, `ts_shares_parse` and `src/core/serve.c`,
  `ts_drive_shares_parse` and `src/core/drive.c`, and `ts_derp_map_parse` in `src/core/derpmap.c`,
  with the static functions it calls: proved at `main`'s code, in the sections on Tailscale
  Services, sharing a port, Taildrive's shares and fields when memory runs out, `ts_derp_map_find`
  and `ts_derp_map_clear` among them, but for `parse_scores`, which
  [#85](https://github.com/horststaley/tailspin/pull/85) changes, as the network's replies below
  say. Run 86 proved, at #85's d93f3b8, in the section on the network check, with a published Lean
  statement, that the map's regions have IDs above 0, each once and in ascending order, and each
  score is 0 or finite and above 0. The earlier runs' other rows on `parse_scores` and
  `ts_derp_map_parse`, of the code before the change, haven't been run again. Run 196 proved every
  function of `derpmap.c`, `parse_scores` and `ts_derp_map_parse` among them, at #97's 20aa14c,
  whose `derpmap.c` reads as `main`'s, as rows 634 to 645, under the conditions group 3's part D,
  below, records. `ts_service_hosts` in `services.c`, which #87 changed to list only the first
  device with each stable ID, was proved again by run 163, at #87's 7edf478, whose `services.c` is
  `main`'s, in group 6's section below.
- `ts_daemon_policy_parse` in `src/core/policy.c`, which reads `tailscaled`'s own system policy:
  proved at #23's 78e7fce, in the section on the administrator's policy, but for decision 8, which
  the run refuted where `*out` overlaps the input, on code that has changed since:
  [#27](https://github.com/horststaley/tailspin/pull/27) has had it read `LoginURL` too. To prove,
  with the file's other functions, under the files Tailspin reads below. Run 107, at #86's c972f2a,
  whose `policy.c` is `main`'s, proved the file's functions and its decisions 1 to 8, decision 8 as
  row 229, as the section on the route tables and `policy.c`'s decisions records.
- `src/ui/client.c`, which reads `tailscaled`'s state on a thread and hands each answer to its
  parser: `get`, `fetch_base`, `fetch_profiles`, `fetch_files`, `fetch_services`, `fetch_shares`,
  `fetch_drive`, `fetch_daemon_policy`, `fetch_suggestion`, `fetch_thread`, `request_new`,
  `ts_client_fetch_async`, `ts_client_fetch_some_async`, `ts_client_fetch_finish`, `region_name`,
  `ts_snapshot_free`, `ts_snapshot_keep_unread`, `suggests_in`, which says from `tailscaled`'s state
  whether to ask for the exit node it recommends, and `ts_client_share_copy`, which keeps the share
  a later Stop removes: no run. To prove: each parser gets only a 2xx answer's body and its length;
  a part whose read or parse fails is left out of the snapshot, its flag false, never half read; and
  `ts_snapshot_free` frees what the snapshot holds, once. And the threads that send a change and
  read its answer: `send_thread`, `run_send`, `ts_client_send_async`, `ts_client_send_finish`,
  `ts_client_stop_exit_node_async`, `drive_share_thread`, `ts_client_drive_share_async`,
  `ts_client_drive_share_finish`, `share_thread`, `run_share`, `ts_client_share_port_async`,
  `ts_client_stop_share_async`, `ts_client_share_finish`, `netcheck_thread`,
  `ts_client_netcheck_async`, `ts_client_netcheck_finish`, `ping_thread`, `ts_client_ping_async` and
  `ts_client_ping_finish`, with their free functions, `request_cancellable`, which sends the ping's
  and the DERP map's requests, `ts_client_app_id`, which makes the application's D-Bus name from the
  socket's address, and `start_job`, `job_free`, `return_transfer`, `on_progress`,
  `report_progress`, `progress_clear`, `progress_release`, `progress_whole` and `progress_finish`,
  which run a file's transfer and tell its progress, and `new_task` and `on_reply`, which make each
  request's GTask and hand its answer on: no run. Since
  [#103](https://github.com/horststaley/tailspin/pull/103) the GTask has no source object:
  `new_task` holds the source, a window among them, and `on_reply` lets it go on the main thread
  once the callback has returned; before, the GTask held it, so a worker that dropped the GTask's
  last reference after the callback disposed of the window there. To prove: each sends only the
  request its caller asked for, a port share's edit made from the serve configuration it just read
  and sent with that configuration's ETag, or with no condition when the read gave no ETag or an
  empty one, read again and edited anew only when `tailscaled` refuses the ETag, a bounded number of
  times; a Taildrive share's name chosen against the shares it just read, and its share sent with no
  condition, as `drive_share_thread` does, so that a share another program adds under that name in
  between is replaced; each answer, and each transfer's progress, is handed back once, its owner
  freeing it once, and no progress after the transfer's answer; `ts_client_app_id` gives what
  `client.h` states, a valid D-Bus name for any address; and each request's source is let go of on
  the main thread, never on its worker. At `main`'s 7837911, run 91, at #85's 01a8406, whose
  `client.c` is `main`'s, has proved `get`'s row 533 and `netcheck_thread`'s body as the caller of
  the DERP servers' lookups, row 532, in the section on those lookups; the rest has no proof. Since
  then the spec run at `main`'s 2efcd97 has stated, as rows 923 to 947 of `src/ui`'s spec, what
  `new_task`, `on_reply`, `request_cancellable`, `on_account`, `start_job`, `job_free`,
  `ts_transfer_free`, `transfer_free`, `return_transfer` and the six functions of a transfer's
  progress do, and as rows 976 to 978 that a transfer's answer and progress are handed back as asked
  here. The proof run at #110's 0d14684 proved those of `request_cancellable`, `on_account`,
  `ts_transfer_free` and `transfer_free`, rows 939 to 944, and, of a written model of a transfer
  only, rows 976 and 978; the others are unresolved as worded, as the section on the window client's
  file transfers, below, says.
- The window's and its pages' handlers of those answers: `report_failure`, `tell_failure`,
  `ts_window_report_failure`, `ts_window_report_files_refused`, `show_permission_dialog`,
  `show_operator_dialog` and `show_logout_failure`, which tell what failed and, for a 403, give the
  command that makes the user running Tailspin Tailscale's operator, `on_fetched`, `on_change_sent`,
  `on_logout_sent`, `on_bus_notified` and `on_bus_changed`, the window's side of the event stream,
  `on_control_server_read`, which reads the prefs and sends the control server's change,
  `on_login_clicked` and `on_login_sent`, `on_network_checked`, which keeps a network check's report
  only when the check began on the account current, and `ts_window_has_network_check`,
  `apply_snapshot`, which takes each snapshot fetched, `notify_changes`, `watch_devices`,
  `on_network_ruled`, `ts_window_files_notice` and `ts_window_connection_notice`, which make
  notifications with devices', networks' and files' names, `ts_window_tells_of_files`, with
  `ts_files_get_auto_save` and `ts_files_get_receive_folder` in `src/ui/files.c`, which says whether
  received files are told of, not while they're saved without asking or while the policy hides
  Taildrop, `window_active`, `surface_focused`, `on_surface_state` and `on_realize`, which say
  whether a window of Tailspin's has the desktop's focus, which decides whether a notification goes
  out, and `make_notifier`, which sends them through the desktop's portal in a Flatpak, else to the
  notification server, `update_pins`, with `pin_listed` and `watch_listed`, which drop from the
  settings file the pins, watched devices and SSH users of devices and services no longer listed,
  and `update_policy` and `ts_window_read_policy`, which read the administrator's policy file again,
  in `src/ui/window.c`; `send_ping`, `on_next`, `on_pinged`, `start`, `drop_pending`,
  `ts_ping_run_stop` and `ts_ping_run_free` in `src/ui/ping-run.c`; `on_network_checked`,
  `on_pinged`, `drop_pending`, `ts_connection_check_stop`, `ts_connection_check_free`,
  `replied_over_udp`, `ts_connection_check_running`, `ts_connection_check_get_reply`,
  `ts_connection_check_relayed`, `ts_connection_check_get_cause`, `ts_connection_check_pings_ended`,
  `ts_connection_check_get_network`, `ts_connection_check_get_error`,
  `ts_connection_check_get_state`, `ts_connection_check_get_ip` and `ts_connection_check_get_pinged`
  in `src/ui/connection-check.c`, with `ts_ping_run_get_state`, `ts_ping_run_get_pings`,
  `ts_ping_run_get_error` and `ts_ping_run_get_ip` in `ping-run.c`, which it decides by; and
  `ts_watcher_read`, `ts_watcher_notice`, `came_online`, `goes_now`, `unwatched`, `ts_watcher_due`
  and `ts_watcher_free` in `src/ui/watcher.c`: no run. To prove: no undefined behaviour; a 403 that
  `report_failure`, the logout's answer or a port share's edit gets shows the dialog with
  `ts_operator_command`'s command for the user running Tailspin, as does a 403 to a file's transfer
  only when `ts_taildrop_access_denied` says `tailscaled` refused it itself, and a 403 to the
  waiting files' read, which `ask_where` in `files.c` tells, and the accounts `tailscaled` hides
  after a switch to one whose operator isn't the user, which `apply_snapshot` tells; a 403 to a
  Taildrive change is told as `ts_file_sharing_refusal` picks it, the tailnet's policy's refusal
  while Tailscale is connected, else that it isn't, as `ts_file_sharing_problem_text` writes it; an
  action's failure shows the dialog when `tailscaled` wants the operator, else its message, but
  nothing for a caller that reports failures itself or for a network's rule; a share's change that
  another app's kept changing, or changed meanwhile, is told so, and one whose share is gone, or a
  stopped Taildrive share already gone, not at all, as `report_share_change` and
  `report_drive_change` have it; and any other failure is told as `ts_localapi_describe_failure`
  writes it; a snapshot fetched before a change, or one that would mix reads from before and after a
  message of the event stream, is never shown, though its traffic counters are sampled and a read
  again may follow; an answer for a run or a check stopped or freed changes nothing; the window
  keeps a network check's report only when the check began on the account current, freeing the
  other, and keeps one at a time; a connection's check's reply is the first ping that came directly,
  else the last that came, as `connection-check.h` says, the connection relayed exactly when that
  reply came through DERP or a peer relay, and a network check started only then; its cause unknown
  without a network check or with its error, else `ts_relay_cause_of`'s for its report and whether
  any reply came over UDP; stopping cancels only a check still running; nothing reaches a run, a
  check or a watcher once it's freed; the watcher's notices are those `watch.c` reads, with the
  device's name as `tailscaled` gives it; no notification the window sends goes out while the
  Notifications setting is off, but a network rule's that failed, nor while the full window is
  active, nor a network rule's while either window is, and while the mini window is active only
  files' and watched devices'; an entry dropped from the settings file only for the account
  `ts_pins_account` gives and only when `ts_pins_listed` or `ts_watch_listed` says its device or
  service isn't listed, with the services only when `tailscaled` listed them; and the policy's items
  locked or enforced as `ts_policy_item_state` says for the file read then. And `pinged_free`,
  `ts_ping_run_start` and `ts_ping_run_start_until_direct` in `ping-run.c`,
  `ts_connection_check_start` in `connection-check.c`, and `ts_watcher_new` and `notice_free` in
  `watcher.c`, which start and free what those handle: no run, under the same properties. And the
  window's reads, on which the properties of dropped snapshots and routes edits rest: `read_parts`,
  the window's one caller of `ts_client_fetch_some_async`, `ts_window_refresh`, `read_soon`,
  `on_read_soon`, `on_poll`, `schedule_poll`, `refresh_due`, `schedule_watch_due`, `on_watch_due`,
  `ts_window_changed` and `ts_window_shows_last_change`; `reading_of` and `sample_traffic`, which
  read what a snapshot says for the watcher and the traffic, and `ts_watcher_pause` in
  `src/ui/watcher.c`; and `get_mini`, which may start a read, `drop_ping` and `on_split_changed`,
  which stop a ping and a connection's check as their page goes, and `on_window_removed`,
  `ts_window_dispose`, `ts_window_finalize` and `stop_work`, which end the window's work: no run. To
  prove: one fetch at a time, the parts asked for meanwhile read after it; each fetch tagged with
  the count of changes sent as it began, the reads it makes no longer stale;
  `ts_window_shows_last_change` true exactly when no edit waits for its answer and the snapshot
  shown was fetched after the last change sent or counted; and nothing reaches a window once it's
  disposed. Of these, `apply_snapshot`, `on_fetched`, `on_change_sent`, `on_logout_sent`,
  `on_control_server_read` and `ts_window_changed`: proved free of undefined behaviour and leaks at
  #81's code, in the section on the window's reads and its counts of changes, with
  `apply_snapshot`'s contract, that it clears the logout's and switch's flags and leaves the counts
  of changes, and that `on_fetched` shows a read only while no change waits, when none was sent or
  answered since it began, and when it isn't stale, under assumptions on the rest of `window.c` that
  stay open until `window.c` is split (CDT-89), as the section on what holds across the window's
  code states. That split has since put the logout's and switch's waits and the counts of
  changes in `window-changes.c`, which alone names them, and changed `apply_snapshot`, `on_fetched`
  and `ts_window_changed`, so that #81's results on those three no longer cover `main`'s code. At
  `main`'s 7837911, group 6's runs 157 and 158, at #87's fe83759 and 07a4cd6, and 168, at 7edf478,
  each with `main`'s code for these files, have proved free of undefined behaviour and leaks
  `show_operator_dialog`, `show_logout_failure`, `on_fetched`, `apply_snapshot`, `on_bus_changed`,
  `notify_changes`, `watch_devices`, `on_network_ruled`, `ts_window_tells_of_files`,
  `update_policy`, `ts_window_read_policy`, `read_parts`, `ts_window_changed`,
  `ts_window_shows_last_change`, `stop_work` and `ts_window_finalize`, and `make_notifier`,
  `reading_of` and the two notices, now in `window-notify.c`, `make_notifier` as
  `ts_window_notify_make`; and row 867, that `apply_snapshot` leaves the two waits alone,
  `on_fetched` clearing them as it shows a read. #81's results on `on_change_sent`,
  `on_logout_sent`, `on_control_server_read`, `window_active` and `surface_focused`, and its rows
  496 to 498 and 501, that `show_permission_dialog`, `tell_failure`, `report_failure` and
  `schedule_watch_due` are free of undefined behaviour and leaks, stand, their code unchanged. Still
  open: the rest of what this entry asks, the memory safety of the other functions, `ping-run.c`'s,
  `connection-check.c`'s and `watcher.c`'s among them, and what's left of the waits' frame now that
  only `window-changes.c` names them: row 778, that its fields are its own, and rows 796, 799 and
  803, which rest on it, unresolved, with no run planned, as group 6's part D2 records.
- What the window sends `tailscaled` for a change the user makes, in `src/ui/window.c`:
  `send_change`, `send_edit_to`, `send_edit`, `change_sent`, `change_answered`, `allowed`,
  `flag_item`, `ts_window_set_flag`, `ts_window_set_auto_exit_node`, `send_routes_edit`,
  `ts_window_advertise_exit_node`, `ts_window_offer_route`, `ts_window_stop_offering_route`,
  `ts_window_change_control_server`, and `on_control_url_set`, which reads the prefs `tailscaled`
  answers with and logs in or puts the previous server back; `ts_window_share_port`,
  `ts_window_stop_share`, `on_share_changed` and `report_share_change`; `ts_window_share_folder`,
  `on_folder_chosen`, `on_folder_shared`, `ts_window_ask_rename_share`, `ts_window_rename_share`,
  `on_share_renamed`, `ts_window_stop_sharing_folder`, `on_folder_unshared`, `drive_change_sent` and
  `report_drive_change`; and the window's side of an action, `on_action_started`, `on_action_sent`
  and `on_action_done`: no run but the ones the end of this entry names. To prove: no undefined
  behaviour for any answer; each sends only the change the user asked for, as the core's edit makes
  it from the prefs or the configuration the window read last, and only when the administrator's
  policy, read again then, allows it; one a dialog asked for, a route's, a port's, a folder's, a
  share's new name or a logout, only for the account the dialog opened for, and none of those while
  a logout or a switch waits; the control server's change, which the dialog keeps no account for,
  only while the account current, as the window read it last, is logged out and idle; a routes edit
  only when the window shows the last change it sent; and each answer read once, changing only what
  its request was for. The code as it is meets the clause on a dialog's account only as far as the
  window's last snapshot says it: `ts_account_is_current` in `src/ui/accounts.c` takes a dialog
  opened before a snapshot had the accounts as opened for any, and a switch another program makes
  after the window's last read goes unseen, as no request names an account, so that a dialog's
  change, the logout `on_logout_response` sends once its dialog is confirmed, which `tailscaled`
  takes for whichever account is current, or a change a page's control sends with no such check,
  through `ts_window_set_flag`, `ts_window_advertise_exit_node`, `ts_window_stop_offering_route`,
  `ts_window_stop_share` or `ts_window_stop_sharing_folder`, can reach the account switched to; the
  actions a page's control starts, through `ts_window_use_exit_node`, `ts_window_set_auto_exit_node`
  and `set_connected`, act on the account current when they send, not the one the page showed:
  disconnecting and stopping the exit node send with no read, and the others read the state first, a
  switch between that read and the send unseen; and a Taildrive share's rename or stop names only
  the share, so that it acts on a share of that name another program has made since. Likewise,
  `on_login_clicked` sends its login, and the actions the command line, D-Bus and a network's rule
  start send theirs, to whichever account is current then; and a routes edit carries the whole list
  of routes the window read last, as `send_routes_edit` sends it, so that a route another program
  added or removed since is undone. Group 6's PR's db35192 refuses a dialog's change without its
  account: a dialog opened while `tailscaled` showed no account, which `ts_account_is_current` took
  as opened for any, now acts only while `tailscaled` still shows none, as `accounts.h` already
  said, with a test that fails without it. What's left is the rest of this entry: a switch another
  program makes after the window's last read; the logout, which `tailscaled` takes for whichever
  account is current; a page's controls and the actions, which name no account; a share's rename or
  stop, which names only the share; the login and the actions started from outside the window; a
  routes edit's whole list; and, while `tailscaled` shows no account both as a dialog opens and as
  its change is sent, whichever account is current then. Showing none includes any read of the
  accounts that failed or was refused, not only a `tailscaled` too old to list them, so that such a
  dialog can act on an account Tailspin couldn't see. The owner chose on card 1139 to keep the
  refusal so narrow, and that last case a limit, rather than refuse every dialog's change without
  an account, which would leave a `tailscaled` that lists no accounts with no routes, ports,
  folders, renames or logout from a dialog. Its run is to prove the clause with these left out.
  Of these, `send_change`, `change_sent`, `change_answered`, `on_control_url_set`,
  `ts_window_share_port`, `ts_window_stop_share`,
  `on_share_changed`, `ts_window_share_folder`, `on_folder_shared` and `drive_change_sent`: proved
  free of undefined behaviour and leaks at #81's code, in the section on the window's reads and its
  counts of changes, with each answer counted once, for one change counted before it. And
  `on_action_started`, `on_action_sent` and `on_action_done`: proved free of undefined behaviour and
  leaks at #81's code, calling no `ts_actions_` function but `ts_actions_error_quark` and finalizing
  nothing, in the section on the window's actions that change `tailscaled`. The split, CDT-89, has
  since changed `ts_window_offer_route`, `ts_window_share_port`, `ts_window_stop_share`,
  `ts_window_share_folder`, `ts_window_rename_share` and `ts_window_stop_sharing_folder`, each now
  asking `window-changes.c` whether a logout or a switch waits; `change_sent`, `change_answered` and
  the window's side of an action, which now count through it; and `allowed`, which reads the policy
  through `window-policy.c`; and it moved `on_logout_response` into `window-dialogs.c`, its send now
  `ts_window_logout_confirmed`'s. At `main`'s 7837911, runs
  157, 158 and 168, at `main`'s code for these files, have proved those functions free of undefined
  behaviour and leaks, and run 157 that each answer pairs with its send within `window-changes.c`,
  row 785; #81's results on `send_change`, `on_control_url_set`, `on_share_changed`,
  `on_folder_shared` and `drive_change_sent`, and its rows 499 and 500, that `report_share_change`
  and `report_drive_change` are free of undefined behaviour and leaks, stand, their code unchanged.
  Still open: what this entry asks to prove, the clause on a dialog's account among it; that the
  window's side of an action calls no `ts_actions_` function but `ts_actions_error_quark`, row 798,
  unresolved; and the other functions' memory safety.
- The dialogs that check what the user types against what `tailscaled` said last before the window
  sends it, with the constructors that keep the account, the share's name and the text the dialog
  opens with, and their state's free functions: `ts_control_server_dialog_new`, `control_server_of`,
  `problem_with`, `update`, `on_update` and `on_response` in `src/ui/control-server.c`;
  `ts_offer_route_dialog_new`, `offer_route_of`, `offer_route_free`, `problem_with`, `update`,
  `on_changed`, `on_updated` and `on_offer` in `src/ui/offer-route.c`; `ts_share_port_dialog_new`,
  `share_port_of`, `share_port_free`, `problem_with`, `funnel_problem`, `funnel_chosen`, `update`,
  `on_changed`, `on_selected`, `on_updated` and `on_share` in `src/ui/share-port.c`;
  `ts_rename_share_dialog_new`, `rename_share_of`, `rename_share_free`, `problem_with`, `update`,
  `on_changed`, `on_updated` and `on_rename` in `src/ui/rename-share.c`; `ts_drive_access_problem`,
  `ts_file_sharing_refusal`, `ts_file_sharing_problem_text`, `on_rename_clicked` and
  `on_stop_clicked` in `src/ui/file-sharing-page.c`; and `ts_account_is_current` and
  `ts_accounts_offer_add` in `src/ui/accounts.c`: no run. To prove: a dialog's button sends only
  text its check takes, as the core's check of it, `ts_prefs_check_control_url`,
  `ts_prefs_check_route` or `drive.c`'s, takes it, with the account it opened for; and
  `ts_account_is_current` is true exactly as `accounts.h` states. At `main`'s 7837911, run 152, at
  #87's ee3458b, whose `accounts.c` is `main`'s, has proved `ts_account_is_current` and
  `ts_accounts_offer_add`, as rows 636, 653 and 654, in group 6's section below; the dialogs' own
  functions have no run.
- The pages' controls that ask the window for a change, a write of the settings file, a check or a
  launch, for the device, the service, the city or the network the page shows: `on_flag_toggled`,
  `on_advertise_toggled`, `on_use_exit_toggled`, `on_watch_toggled`, `keep_ssh_user`,
  `on_ssh_user_applied`, `on_open_terminal_clicked`, `on_send_activated`, `on_cancel_clicked`,
  `on_save_clicked`, `on_delete_clicked`, `on_cancel_save_clicked`, `on_save_all_clicked`,
  `on_auto_save_toggled`, `on_drop_accept`, `on_check_network_clicked`, `on_ping_clicked`,
  `on_check_connection_clicked` and `on_stop_offering_clicked` in `src/ui/peer-page.c`;
  `on_use_toggled` in `src/ui/automatic-page.c`; `on_city_toggled` in `src/ui/mullvad-page.c`;
  `on_tray_icon_toggled`, `on_notifications_toggled`, `on_refresh_changed`, `on_auto_save_toggled`,
  `on_trust_changed` and `on_exit_node_changed` in `src/ui/preferences.c`, with
  `ts_preferences_update` and `update_networks`, which set its rows from the settings and the
  snapshot, the latter with `updating` set, which keeps the two handlers from writing while the
  rows' items are replaced; the functions that give each control the item it acts on:
  `ts_peer_page_update`, which keeps the device's ID and the address its ping and connection check
  go to, `ts_peer_page_update_files`, which says whether files may be sent to it, and
  `ts_peer_page_update_ping` and `ts_peer_page_update_connection`, which say whether a ping or a
  connection's check is running, so whether its button starts or stops one, `flag_row`,
  `update_routes`, `file_row`, `update_sends` and `address_row` in `peer-page.c`, with
  `update_received`, `update_addresses` and `row_list_needs_rebuild`, which give the rows their
  items and decide when they're made again, `ts_mullvad_page_update` in `mullvad-page.c`, which
  gives each city's row its first node's ID, with `list_shape` and `make_rows`, which make the rows
  again only when the countries or cities differ, `address_row` and `update_addresses` in
  `service-page.c`, with `row_list_reset` and `strings_key`, which decide when its rows are made
  again, `share_row`, `rows_key` and `rebuild` in `sharing-page.c`, and `share_row`, `share_button`,
  `rows_key` and `rebuild` in `src/ui/file-sharing-page.c`, the keys saying when the rows are made
  again, with `network_row` and `update_network_rows`, which give each network's row its key, and
  `update_exit_node`, `add_choice` and `compare_choices`, which make the exit nodes' choices from
  the snapshot's peers and Mullvad's nodes, Automatic and one chosen before; `update_exit_nodes`,
  `on_exit_nodes_idle` and `on_exit_nodes_active` in `src/ui/mini-window.c`, which replace the mini
  window's exit node picker's menu, whose items name the exit nodes' IDs, only when `ts_menu_shape`
  in `exit-node-menu.c`, with `append_shape` and `append_item_shape`, gives another shape, and not
  while it's open, that `ts_menu_shape` is injective being unresolved, in its section;
  `on_stop_clicked` in `src/ui/sharing-page.c`; and, in `src/ui/window.c`, `update_sidebar`,
  `sidebar_row_new` and `sidebar_row_data`, which keep each device's row under its stable ID, the
  recommended exit node's Use button sending its row's, `on_switch_toggled`, `on_use_clicked`,
  `read_account`, `ts_window_set_watched`, `ts_window_set_ssh_user`, `ts_window_set_notifications`,
  `ts_window_set_refresh_seconds`, `ts_window_set_tray_icon`, `ts_window_set_netcheck_options`,
  `ts_window_set_terminal_launch`, `ts_window_ping`, `ts_window_stop_ping`,
  `ts_window_check_connection`, `ts_window_stop_connection_check` and `ts_window_check_network`,
  which they call; `ping_address` in `peer-page.c`, which picks the address a ping goes to, the
  device's first if `ts_ping_path` takes it, and `read_ssh_user`, which reads the SSH user typed and
  checks it before a terminal opens or the setting is written; `https_port` in
  `src/ui/share-port.c`, which makes the port sent from the choice made; `on_row_activated`,
  `collapse_group` and `collapse_key` in `window.c`, which keep a group collapsed in the settings
  file under the account, by its owner's user ID; and what copies to the clipboard names, addresses,
  links or commands `tailscaled` gave: `copy_address`, `on_window_event`, `follow_events` and
  `on_copy_timeout` in `window.c`, `copy_text`, `on_copy_clicked`, `on_copy_dns_name_clicked` and
  `on_copy_operator_clicked` in `peer-page.c`, `copy_text`, `on_copy_clicked` and
  `on_copy_name_clicked` in `src/ui/service-page.c`, and `copy_text`, `on_copy_clicked` and
  `on_copy_operator_clicked` in `src/ui/sharing-page.c`: no run. To prove: no undefined behaviour;
  each asks only for what its control does, for the device, the service, the city or the network the
  page shows as it's used, through the window's functions listed here, under the policy's locks as
  the window reads them; each setting kept for an account, as pins, watched devices, SSH users and
  collapsed groups are, written for the account current, and each other in its group: the tray's
  icon, the notifications, the refresh interval, showing offline devices and the mini window in
  `[General]`, the networks' trust and the exit node for untrusted networks in `[Networks]`, and the
  receive folder in `[Taildrop]`, with a value its control offers; what's copied is exactly the text
  its control names; no handler in `preferences.c` writes the settings file while the dialog sets
  its rows, but the value the setting already holds; each control's item is the one its row shows,
  from the snapshot the page was last updated with, a city's its first node as `ts_mullvad_build`
  gives it; `ts_menu_shape`, `append_shape` and `append_item_shape` without undefined behaviour, and
  `ts_menu_shape` injective, so that the picker, once closed, holds the items
  `ts_exit_node_menu_new` gave at its last update, for the snapshot and the pins the window held
  then; `list_shape` in `mullvad-page.c` injective, so that the Mullvad page's rows are made again
  whenever the countries or cities differ, and each index `ts_mullvad_page_update` reads is in
  bounds; and a Stop button only for a route this device offers and a share that isn't a foreground
  one. The code as it is doesn't meet the clause on a row's item for `sharing-page.c`, `peer-page.c`
  or `preferences.c`: `rows_key` in `sharing-page.c` joins each share's host, mount and target with
  spaces and no lengths; `row_list_needs_rebuild` in `peer-page.c` joins the addresses, and the
  routes with whether each is approved, with line breaks and no lengths; and `update_network_rows`
  and `update_exit_node` in `preferences.c` join the networks' names, and the exit nodes' IDs and
  labels, with `\x1f` and `\x1e` and no lengths, though a network's name, a peer's or the chosen ID
  from the settings file can hold them; unlike the keys of `file-sharing-page.c` and
  `service-page.c`, which give lengths, so that two lists can give the same key and the old rows are
  kept. A share's Stop button then stops the old share: after reading the serve configuration again,
  `ts_serve_stop_share` refuses it, with nothing sent to `tailscaled`, unless it's still there
  unchanged. A route's stops offering the old route, an address's Copy button copies the old
  address, a network's row writes a rule for a network no longer listed, and, as `update_exit_node`
  makes the choices' IDs anew but keeps the old labels, a choice can save another exit node than the
  one its label names. Nor does the code meet it where a status lists one stable ID twice, as
  `sidebar.c` allows: `update_sidebar` keeps one row for both, showing the later device, while
  `ts_status_find_peer` and `find_node` in `window.c` give the first, so that a row's page and its
  controls can act on another device than the row shows; group 6's PR is to refuse or merge such
  IDs; the owner chose on card 1137 to keep the first, everywhere. Nor does `ts_mullvad_page_update`
  when `ts_mullvad_build` fails, as it does only when memory
  runs out: it returns before the rows, which keep the node IDs, the switches' states and their
  sensitivity of the last update it succeeded for, so that a city's switch can send
  `ts_window_use_exit_node` a node no longer listed, or, shown on though another is now in use, turn
  that other off; the owner chose on card 1137 that every city's switch then shows off and can't be
  turned on until the next update that succeeds. Group 6's PR makes the keys unambiguous in
  5870e4b: each string goes after its length, in `src/ui/row-keys.c`, which a test with GLib alone
  checks, failing without the lengths, and a network's key holds whether it's Wi-Fi or wired too.
  The preferences' two keys, of its exit nodes and its networks, which `preferences.c` builds with
  the same `ts_row_key_add`, have no test of their own, as the dialog needs GTK.
  Its 1d80fa9 has `ts_sidebar_build` give a stable ID listed twice one row, the first peer's, so
  that the sidebar, the exit node menu and the search agree with `ts_status_find_peer` and
  `find_node`, with tests that fail without it; and its 67cb1aa, after spec run 114 found that
  `ts_sidebar_groups` still counted the later peer, so that a later peer of another person listed a
  group with no row under it, has the groups count each stable ID's first peer alone too, with a
  test that fails without it. Spec run 114, on `main` at 020bf93, stated rows 285 to 316 of
  `src/core`'s spec for `sidebar.c` and `relay.c` with these changes, none with a result yet. As
  `main`'s proved rows on `ts_sidebar_build` give every peer a row, which the owner's choice on
  card 1137 changes where a stable ID is listed twice, the run restated them as rows 285 to 290,
  with such a peer skipped; they say less than `main`'s rows only there. It restated row 81, on
  `ts_sidebar_group_rows` with no rows, saying more: any pointer it can't write through, and no read
  of the other arguments. Its rows on `ts_relay_address_varies` assume, as the thread answered,
  that a report's `mapping_varies_by_dest_ip` is one of `ts_found`'s three values, as every report
  `netcheck.c` writes is. Its 4560d37 has `ts_mullvad_page_update`, when
  `ts_mullvad_build` fails, show each city's switch off, insensitive and without a node, and
  `on_city_toggled` use none for a switch turned on without a node. No test covers that last fix:
  the page needs GTK, and `ts_mullvad_build` fails only when an allocation does. The window checks
  that need a display, `make screenshots`, `make check-window` and `make check-menu`, couldn't run
  in the thread's sandbox; CI runs them on each of #87's heads, and they passed at 7ebc4d3, on
  every fix before review round 1. Proof run 152, in group 6's section, proved the rows on
  `accounts.c`, `row-keys.c`, the pages' keys and the Mullvad page at #87's ee3458b, under its
  assumptions. Of these,
  `on_window_event` and `on_copy_timeout` in `window.c`: free of undefined behaviour and leaks,
  proved at #81's code, in the section on the window's actions without a target. At `main`'s
  7837911: run 118, at #87's fa267d7, has proved rows 285 to 316, its `relay.c` reading as `main`'s
  and its `sidebar.c` but for a comment; `sharing-page.c`'s `rows_key` is gone, its key now
  `ts_share_rows_key` in `row-keys.c`, row 643; of run 152's rows, those on `update_exit_node` and
  the Mullvad page's update, which #87's review changed after ee3458b, 644, 645, 646, 668 and 671,
  were proved again by run 165, at 7edf478, `main`'s code, and the others stand, their code
  unchanged; and `update_sidebar` and `ts_window_set_tray_icon`, which the split changed, are proved
  free of undefined behaviour and leaks, rows 856 and 820, by runs 158 and 168, in group 6's
  section. `list_shape`'s injectivity and the page's indexes in bounds are row 671's, so proved, for
  statuses as `ts_status_parse` gives them. Still open: the rest of what this entry asks,
  `ts_menu_shape` injective among it, and the memory safety of the functions no row names.
  Drafting this entry's spec at 2efcd97 found two labels that read text from `tailscaled` as
  Pango markup, where every other label keeps such text plain or escapes it. The preferences'
  Refresh Every, an `AdwSpinRow`, kept `use-markup` at its default, `TRUE`, so its subtitle,
  which while the event stream is down quotes why, `tailscaled`'s own error from the stream or
  `ts_localapi_describe_failure`'s text, was markup; and `unsupported` in `automatic-page.c` put
  `tailscaled`'s version, up to its first `-`, in the page's description, always markup,
  unescaped. A text with `&` or `<` made GTK warn and show nothing; valid markup was drawn, a
  link among it. The row's `use-markup` is now `FALSE`, and the version is escaped; the
  screenshots check both labels as they show them against a fake `tailscaled` whose version and
  stream error hold markup, checks that fail without the fix. No proved row reads the lines
  changed: rows 668 and 669 are `update_exit_node`'s and `update_network_rows`', no proved row
  names `ts_preferences_new`, `update_refresh` or `automatic-page.c`'s functions: rows 732 and
  832, which name `ts_preferences_new`, are stated but not proved, and `preferences.h`, which
  describes it, is unchanged.
- The requests Tailspin builds from what `tailscaled`, another program or the user gave:
  `ts_ping_path` in `src/core/ping.c`, which `ping_thread` in `src/ui/client.c` sends with a
  device's address; `delete_thread` in `client.c`, which deletes a waiting file by the name
  `tailscaled` listed; and `ts_prefs_check_control_url`, with `is_host`, `is_host_char`, `is_port`,
  `is_path`, `is_path_char`, `is_hex` and `is_blank`, `ts_prefs_edit_control_url`,
  `ts_prefs_edit_flag`, `ts_prefs_edit_exit_node`, `ts_prefs_edit_auto_exit_node`,
  `ts_prefs_use_exit_node_path`, `ts_prefs_admin_console_url`, `ts_prefs_tailscale_control` and
  `is_tailscale_control` in `src/core/prefs.c`, and `ts_profile_switch_path` in
  `src/core/profiles.c`: no run at `main`'s d8ee2ea; `ts_strbuf_append_json_string`, which escapes
  their JSON strings, is proved at `main`'s code, in the section on Taildrive's shares. To prove:
  `ts_ping_path` gives NULL unless `inet_pton` takes the address and memory allows, else the path
  with each `:` as `%3A`; the file's path as `ts_taildrop_file_path` gives it, below;
  `ts_prefs_check_control_url` takes exactly the URLs its header states; each edit, memory allowing,
  is a JSON object of exactly its fields, its strings escaped; and `ts_profile_switch_path` gives,
  memory allowing, `/localapi/v0/profiles/` and the ID, letters and digits as they are and every
  other byte as `%XX`, so that no ID makes a `.` or `..` segment. Run 125, at #87's 75db70a, whose
  `prefs.c` is `main`'s, has proved `ts_prefs_check_control_url`, with its seven helpers, and
  `ts_prefs_tailscale_control`, with `is_tailscale_control`, as rows 339, 350 to 367 and 369, in
  group 6's section below, row 369, that the check takes exactly the URLs `prefs.h` states, in
  prose, on the `strncasecmp` reading. The others have no run at `main`'s 7837911. Spec run 222, at
  `main`'s 007cb6f, has stated rows 705 to 722 of `src/core`'s spec for `ts_ping_path`,
  `ts_profile_switch_path`, the four edits, `ts_prefs_use_exit_node_path` and
  `ts_prefs_admin_console_url`, under Request 222 there, all unresolved till a proof run; that those
  that allocate give NULL only when memory runs out, and `ts_ping_path` also whenever `inet_pton`
  refuses the address, a proof run can argue but not prove. Run 224, at #104's 08b0daf, whose
  `src/core` is `main`'s, proved all 18 as worded, those two clauses argued, not proved, and row
  431, `ts_strbuf_append_json_string`'s contract, against `strbuf.c`, as group 3's part G, below,
  records. `delete_thread` has been stated since, at `main`'s 2efcd97, as rows 970, 971 and 991 of
  `src/ui`'s spec: the run at #110's 0d14684 proved its memory safety, row 971, and its contract,
  row 991, of a written model only, as the section on the window client's file transfers, below,
  says. Open: that the model matches it, and those two clauses.

Group 3's part A, in [#91](https://github.com/horststaley/tailspin/pull/91): spec run 175, at
`main`'s 85e1021, stated rows 433 to 490 of `src/core`'s spec for this section's first two
entries, above, and `localapi.c`'s address functions, which the section on D-Bus calls lists. Of
them, 44 are new rows on `localapi.c` and `http.c`, 14 for the ten properties asked for, three of
which cover several functions, and 30 for their helpers, all unresolved till the PR's proof run;
the other 14 restate rows on `mullvad.c`, `pins.c`, `services.c` and `status.c` that #87's runs
proved, as the module's project now holds them. The run proved none and refuted none. Its rows on
`open_socket` state the PR's 75d65df, not
`main`'s code, which writes the `sockaddr_storage` through casts to `sockaddr_un`, `sockaddr_in`
and `sockaddr_in6`, as C's aliasing rules don't allow: the commit builds each address as its own
type, zero-initialised, and copies its bytes into the zeroed storage, reading back only
`ss_family`, as `netcheck.c` does since group 4, with tests of an IPv6 address, a host that's no
number and a path at `sun_path`'s limit. During the run the thread answered that the rows assume:
- every translation `gettext` gives is valid UTF-8 and keeps its message's conversions exactly, in
  order and unnumbered, and no thread changes the locale during a call, as for group 6; nothing is
  assumed of `strerror`'s text or the socket's path;
- `clock_gettime(CLOCK_MONOTONIC)` succeeds, with 0 <= `tv_sec` < 2^62 / 10^6, and never goes
  back, as for group 4, so that no deadline overflows, `INT64_MAX` among them;
- a stream's `read` writes at most `n` bytes, only into `buf`, and returns how many, 0 or -1 with
  `errno` set; `fn` reads only the `len` bytes it's given, as `ipnbus.h` says, keeping none; and no
  callback touches the call's response, stream, reader, buffers or descriptors, and each returns;
- `ipnbus.c`'s reader, `ts_format_trim`, `json.c`'s functions and `strbuf.c`'s behave as their
  headers say, premises the runs in their sections have proved, `ts_strbuf_free` by run 118;
- a system call reads or writes only the object it's given, for the length given, and `inet_pton`
  only the address it's given, as for group 4;
- `cancel_fd` is -1 or stays open for the call and is made readable to stop it, as Tailspin's
  callers do: `bus.c` writes a byte to its pipe and `client.c` passes `g_cancellable_get_fd`'s
  descriptor, released after the call. One that only hangs up or fails stops nothing, and the
  call's waits then return at once; `localapi.h` now says so;
- `snprintf` fails only as C lets it, so that `append_head`'s `%llu` never does.

It restated row 4 at the thread's answer, saying less, the code unchanged: in
`ts_localapi_request_stream`, an answer it refuses after a reset once its head has come, or before
the upload's body was all sent, gives `TS_LOCALAPI_ERR_IO` with `ECONNRESET` or `EPIPE`, not
`keep_response`'s error; `body` and `etag` stay NULL, and no such call succeeds. Row 9 states the
parsers from `http.h`, with models of their exact results, keeping #7's first property word for
word, and covers a NULL `buf` of length 0, which `ipnbus.c`'s reader starts with. No row states on
its own five of #7's other properties, from the run's own property list: that `ts_http_parse_head`'s
`TS_HTTP_OK` or `TS_HTTP_ERR_MALFORMED` stays as bytes are added, which `stream_receive` and
`ipnbus.c`'s reader rely on as they parse the head again, the ETag's place now among what stays;
that `ts_http_parse_response` agrees with `ts_http_parse_head`; that an answer of a length parses
the same whatever follows it; that a chunked answer cut short is never `TS_HTTP_ERR_MALFORMED`; and
`ts_http_parse_head`'s result in words, the head ending at the first CR LF CR LF, header names
tokens, and Content-Length values equal and never wrapping. The PR's proof request asks for them, at
today's code. The rows state the code's differences from the headers and RFC 9112 as it has them,
none calling for a change, among them: `ts_localapi_addr_format` writes `[HOST]:PORT` for an IPv6
host, which `localapi.h` now says; the parsers take any byte in a reason phrase or a header's value,
an ETag's NUL among them, which `keep_response` refuses, and a status line without a reason; only
the last Transfer-Encoding header's last element counts, an empty one too, so that `chunked,` frames
by the connection's end; a 1xx answer is kept as if it were the last; and chunk extensions, trailers
and bytes after the body go unchecked. With `response_fd` set, a reset during a body that the
connection's end frames gives `TS_LOCALAPI_ERR_IO`, and a closed pipe there would raise `SIGPIPE`;
Tailspin gives it a temporary file.

Run 179, at #91's 6e7a8f5, took rows 433 to 490 for `localapi.c` and `http.c`, and #7's five
properties, A to E, which it added as rows 497 to 501, as the PR's spec file now records under
"Proof run 179": of the 55 properties in its scope, 49 proved, 1 refuted and 5 unresolved. loopd's
count, 63 of 113 proved with 49 unresolved, also takes in the spec run's 44 first entries, which
keep their mark though each has a newer one, and the 14 rows of other files, proved before and left
as they were. Proved are each of `http.c`'s helpers, `append_head`, `ts_http_parse_head` and
`ts_http_parse_response` with their memory-safety-only and NULL-with-length-0 contracts,
`ts_http_build_upload_head`, A to E, both as contracts on the C functions and on the published model
of the parsers, and `localapi.c`'s address and text functions and its transport: rows 1 to 5 (479,
482, 447, 490 and 481) with their helpers, `open_socket` among them, on the PR's code. Row 494, 436
restated, and rows 450, 465 and 480 are proved against prose alone, with no published contract; the
others, or their Lean parts, against published Lean statements.

The one refuted property is row 460's first wording, for `copy_bounded`: with a length of 0 it
allowed a source pointer to no object, and `memcpy` on such a pointer is undefined, even for no
bytes. The wording was wrong, not the code: both callers, in `ts_localapi_addr_parse`, pass a
pointer into the address's own string. Row 491 states it again so, the source valid even for a
length of 0, and is proved; row 483 rests on it. Under the same rule, the thread's answer that a
non-NULL pointer passed with a length of 0 still points into, or one past the end of, a live
object, as every caller's does, rows 442, 449, 436, 464 and 474 are restated as rows 492 to 496,
each proved; their first wordings stay unresolved for that one case only. Row 494, for
`ts_localapi_describe_failure`, asks it of the body only when the error is `TS_LOCALAPI_OK`, the
one case that reads it.

The results rest on these, besides the assumptions the spec run's thread gave, above: the C library
as C11 and POSIX document it, allocations allowed to fail, and `strndup` reading at most its `n`
bytes, as `keep_response` copies an ETag that needn't end in a NUL; the system calls each touching
only the object they're given and failing with any `errno`; and, as premises, `strbuf.c`, `json.c`,
`ts_format_trim` and `ipnbus.c`'s reader, which the runs in their own sections proved, the reader's
`status` as `ipnbus.h` states it among them; but who owns the reader's refusal, a block of
`TS_IPNBUS_MAX_REFUSAL` + 1 bytes the reader frees unless its caller takes it, as `watch_ended`
does, is the thread's answer during the run, which no run has stated and `ipnbus.h` doesn't say.
`http.c`'s part of rows 1 to 5 is no premise: the run proved those contracts itself. The clause
"NULL only when memory runs out" of rows 435, 495 and 496 holds only if `strbuf.c` never fails to
allocate, which the run assumes for that clause alone. No proved row needed the condition on
`cancel_fd`, which `localapi.h` still states. Row 465's clause on `ENAMETOOLONG` holds as no parsed
path is longer than 107 bytes. The run doesn't cover `SIGPIPE`, which a `write` to a closed pipe at
`response_fd` raises unless the app ignores it; no pipe reaches it, as `response_fd` is -1 but in
`client.c`'s save of a received file, where it's the file `open_temp` makes, with `O_TMPFILE` or
`g_mkstemp_full`. No row says a call returns: `ts_localapi_read_fd` would loop for ever if every
read were interrupted. The results are for x86-64 Linux with strict aliasing, C11,
`_POSIX_C_SOURCE=200809L` and `_FILE_OFFSET_BITS=64`, and rest on Aristotle's model of C and its
library.

Group 3's part B, in [#92](https://github.com/horststaley/tailspin/pull/92): spec run 185, at
`main`'s d7b3a53, stated rows 502 to 548 of `src/core`'s spec for this section's entries on
`status.c`, `prefs.c`, `profiles.c`, `ts_suggestion_parse` and `ping.c`, above, none with a result
before run 188, below: 41 as Lean and 6 mixed, none as prose alone. 31 of them, rows 509 to 539,
restate on this code `status.c`'s rows that run 163's move of the Lean project left out of its
build: rows 2, 3, 5, 6, 54 to 62, 244 to 260 and 102. Row 540 states that `ts_status_parse` leaks
nothing, which no row had claimed, resting for `ts_status_clear` on rows 511 and 513, which free
every block, and row 541 states what `ts_status_parse` gives, in the place of row 4, which the owner
set aside, as the entry on `ts_status_parse`, above, says. Row 541's words are short of the whole
result the request asked for: it names `backend_state` among the strings read from the top level,
where `ts_field_string` reads `BackendState` into `backend_state_text` and `backend_state` is
`ts_backend_state_from_string` of that, and it leaves `backend_state_text` out; and it gives
`tailnet` and `magic_dns` as `CurrentTailnet`'s `Name` and `MagicDNSEnabled` without saying that
they are read as `ts_field_string` and `ts_field_bool` read them, a `MagicDNSEnabled` of 1 reading
as false. The rest are the other parsers' rows: 502 to 508 for `prefs.c` and `profiles.c`, 542 for
`ts_suggestion_parse` and 543 to 548 for `ping.c`. Each restated row says it keeps the old claim
word for word. Rows 509 to 521 and 539 do, but rows 511 and 520 each add a sentence in brackets:
that every block the status owned is freed, and that a `parse_caps` that finds members but keeps
none leaves an allocated array with a count of 0. Rows 522 to 538 put the claims of rows 244 to 260
in the terms of the run's model, and say less in words than the old rows in places: rows 523, 525,
527, 529, 535, 537 and 538, on memory safety, say each call gives everything back, where the old
ones said what it reads and that it writes and allocates nothing; row 531 says the call writes only
into `buf[0, size)`, but not that it reads only the peer; row 530 doesn't say that for a `size` of 0
`buf` may be any pointer; rows 532 and 533 don't say that the call changes neither argument; and row
532 names the row's debug line for the text row 254 spelled out, without saying that it reads no
`error` when it has a status.

The rows rest on the thread's answers during the run. A non-NULL pointer passed with a length of 0
still points into, or one past the end of, a live object, as every caller's does: each passes a body
`ts_localapi_request` kept, never NULL, or, in the tests, a string literal, a static array or a
fixture file read into memory. The rows on what the parsers give when they return true or false take
`len` to be at most (`SIZE_MAX` - 1) / 3, over which `ts_json_get_string` refuses a string without
an allocation failing, as `json.c`'s and `fields.c`'s rows state too; no body comes near it. The
rows on leaks take as premises the contracts of `ts_json_parse`, `ts_json_free`,
`ts_json_get_string`, `copy_string`, `ts_field_string`, `ts_field_strings`, `ts_field_time` and
`ts_strings_free` that #48's run proved, in the section on fields when memory runs out: nothing
stays allocated when they fail, and nothing but what they give when they don't. `json.c` and
`fields.c` are unchanged since, and run 163's move left those rows out of its build too; #48's row
on `ts_json_parse` takes `ts_json_tokenize`'s contract, which #60's run proved, as a premise. For an
answer to a ping whose `Err` is a string other than `""`, `ts_ping_parse` reads only `Err` and
`IsLocalIP`, so that no field of a reply's can refuse it; 3e90e3e, a comment only, has `ping.h` say
so. Row 543 says more than `ping.h`: for such an answer, a latency of 0, no way it came, and
`endpoint` and `derp_code` `""`; and a region of 0 and `derp_code` `""` whenever the way isn't DERP.
The run's informal tests of `main` found no input that breaks any row; they linked `json.c`,
`fields.c`, `strbuf.c`, `format.c`, `taildrop.c` and `prefix.c` as earlier runs had uploaded them.
Of the functions the parsers call in those files, none has changed since 28 November: `taildrop.c`
changed since only in #70 and #84, outside `ts_taildrop_target_from_int`, the one function of it
`status.c` calls.

Readings of the code, which no row breaks: `ts_peer_is_mullvad` takes any MagicDNS name ending in
`mullvad.ts.net`, a bare suffix, as `tailscale status` does, which tests
`HasSuffix(DNSName, "mullvad.ts.net.")` with `ExitNodeOption`; "in mullvad.ts.net", in `status.h`,
says no more. A node without a `UserID` reads as user 0, whose `User` entry, if the status has one,
gives its owner. `peers` and `mullvad`, allocated for every member of `Peer`, stay allocated with a
count of 0 when every member is left out, as `self_caps` does in `parse_caps`' case, above;
`ts_status_clear` frees them all the same. `ts_json_object_get` gives a key's first member where an
object repeats it, and `ts_json_get_string` reads an escaped surrogate without its other half as
U+FFFD.

Run 188, at #92's 9f77e6e, took rows 502 to 548, as the PR's spec file records under "Proof run
188": of the 60 properties in its scope, those 47 and 13 rows it added, 549 to 561, 59 proved and 1
unresolved, none refuted. loopd's count, 122 of 220 proved, 1 refuted and 97 unresolved, takes in
the module's older entries, the refuted one row 460's first wording, from run 179. The run numbered
its entries for rows 506 to 521 otherwise; the spec file matches them on the spec-run entry each
names. Every row but 540 is proved, row 541 among them, whose Lean gives `ts_status_parse`'s whole
result as `status.c` computes it, `backend_state_text` and `ts_field_bool`'s `magic_dns` included:
the shortfall was in its words alone. Rows 522 to 538 imply rows 244 to 260 as worded, the run says,
some clauses through the rows it added alone: what rows 245, 247, 249 and 251 say each call reads,
in rows 550 to 553; row 252's exact text and its cut, in row 554; that row 254's call reads no
`error` when it has a status, in row 555, and returns NULL only when memory runs out, in row 556.
Row 530's condition that `buf` not overlap the peer is needed only for the string `snprintf`'s `%s`
reads, where overlap is undefined; elsewhere in the peer it isn't, but writing there would change
the peer, which "reads only the peer" rules out.

Row 540 stays unresolved as worded, for a gap in its premises, not in the code. It's proved that
`ts_status_parse` leaks nothing, for any bytes, whatever allocation fails, as are the row's
contracts on `user_entry`, `add_cap` and `parse_caps`; but those on `parse_peer` and `parse_peers`
take any token index, where the leak-free contracts of `ts_field_string` and `ts_field_strings` they
rest on claim nothing but for `TS_JSON_NONE` or a token that begins a value. Rows 557 and 558 state
the two again for such indices, and are proved; and every call passes one. `ts_status_parse` calls
`parse_peer` with `Self`'s value only when it's an object, and `parse_peers` with token 0, which it
has checked is an object, and `*out`'s `peers` and `mullvad` still NULL with counts of 0, as it
zeroed them; `parse_peers` calls `parse_peer` only with a value of `Peer`'s that's an object; and
for both, `users` is the value of token 0's `User` member, as `ts_json_object_get` gives it, or
`TS_JSON_NONE`.

Rows 549, 554, 556, 559, 560 and 561 are checked theorems with no published contract, and all but
row 554 take an added premise, which each names: row 549 that `ts_profiles_parse`'s own `calloc`
succeeds; row 556 that `strbuf.c`'s appends fail only when memory runs out, and the line is shorter
than `SIZE_MAX`; row 559 that `ts_field_time` is false only when memory runs out, and `calloc`,
`strdup` and `strndup` give NULL only when an allocation fails; rows 560 and 561 that `strdup`
succeeds. Row 554 takes `ts_format_trim` as `format.h` states it, and each translation as keeping
its message's arguments. `json.c`'s and `fields.c`'s contracts are premises, as #48's run proved
them; `ts_prefs_hold_login`, `ts_format_trim`, `ts_time_parse_rfc3339`,
`ts_taildrop_target_from_int`, `strbuf.c` and gettext are taken as their headers and documents say;
every function the rows call in their own files is proved from its code, `ts_ping_parse_seconds`,
`profile_from` and `ts_suggestion_clear` among them. No row says a call returns. The results are for
x86-64 Linux with strict aliasing, C11 and a signed `char`, and rest on Aristotle's model of C and
its library.

Group 3's part D, in [#97](https://github.com/horststaley/tailspin/pull/97): spec run 194, at
`main`'s 7865505, stated rows 634 to 647 of `src/core`'s spec for every function of `derpmap.c`,
each its own row, and for `ts_notify_reads` and `ts_notify_spaced` in `ipnbus.c`, none with a result
before the PR's proof run: 8 as Lean and 6 mixed, none as prose alone. #97, at d018a55, changes only
comments, so the rows hold for its code as for `main`'s. Rows 634 to 636 are `node_clear`,
`region_clear` and `ts_derp_map_clear`, each stated for the partial states a parse that failed
leaves too; rows 637 to 644 are `region_id`, `number_value`, `parse_node`, `parse_region`,
`compare_regions`, `parse_scores`, `ts_derp_map_parse` and `ts_derp_map_find`; and row 645 is the
parser's edge cases. Rows 646 and 647 are `ipnbus.c`'s two, for any `unsigned` the stream tells of.
They state for the code as #85 and #50 left it what the earlier runs' rows, in the survey's entries
above, stated of the code before.

The mixed rows give in words what their Lean doesn't state. In rows 640 and 643, it's that a false
with no failure in `json.c` or `fields.c`, in row 643 for a text `ts_json_parse` takes whose value
is null or an object, means a `calloc` in `derpmap.c` returned NULL, `parse_region`'s, or in row 643
`ts_derp_map_parse`'s own or one of `parse_region`'s: the Lean says false only when memory ran out
there or, for `parse_region`, `Nodes` is a non-empty array, and for `ts_derp_map_parse`, `Regions`
is an object with a member, the only cases in which each reaches `calloc`. In row 641, it's that
`compare_regions`' result is a consistent total order for `qsort`, which follows from the result the
Lean states; that `qsort`'s calls through the pointer behave as a direct call does is left to row
643. In row 644, it's that for a map `ts_derp_map_parse` built, the region found is the only one
with that ID, which follows from row 643's strictly ascending IDs; in row 645, whose Lean states its
cases as facts about the published description of the map the parser builds, that the call is false,
with nothing left allocated, when each allocation in turn fails, by row 643; and in row 646, that
`ts_notify_reads` calls no allocation function.

Three rows say more than the request asked, and the code bears them out. Row 638 takes
`number_value` for any token of a document, requiring the token to lie within the text only when
it's a number, and spells out its reading: whole-part digits taken while the value is below 1e17,
later ones raising the exponent; fraction digits taken while it's below 1e17, later ones dropped;
exponent digits while the exponent read so far is below 10000, so that it can't overflow; `-` giving
-0.0 for zero; and 0 on underflow. Row 639 says that when `parse_node` fails, the strings before the
one whose copy failed are copied, that one and those after it NULL, the ports 0 and the flags false.
Row 642 takes `parse_scores` for any map whose `regions` point to `n_regions` regions of their
types, not only the one the parser built from the same document, a later score for a region
overriding an earlier one. Rows 643 and 645 say of the keys what the request asked: row 643 that of
the members of `Regions` whose keys read as one ID, the first whose value is an object is kept, so
that in `{"1":5,"1":{...}}` the second is; and row 645 that `007` reads as 7, and that 2^53 - 1 is
kept and 2^53 left out.

The rows rest on the request's rules. A non-NULL pointer passed with a length of 0 still points
into, or one past the end of, a live object, as both of `ts_derp_map_parse`'s callers' do:
`netcheck_thread` and `region_name`, in `src/ui/client.c`, pass the body of an answer they asked for
with a limit of `TS_LOCALAPI_MAX_RESPONSE` bytes, 64 MiB, NULL or a block `malloc` gave. Rows 638 to
640, 642 and 643 take the text to be shorter than 2^62 bytes, as these answers are; below that, the
(`SIZE_MAX` - 1) / 3 bytes over which `ts_json_get_string` refuses a string without an allocation
failing are out of reach. `json.c`'s and `fields.c`'s contracts, rows 36 to 53, in the leak-free
form #48's run proved, are premises, not proved again: nothing stays allocated when they fail, and
nothing but what they give when they don't. The C library is as C11 has it: `free(NULL)` does
nothing, `calloc` may fail and its bytes read as NULL, 0, false and +0.0, `memset` and `isfinite` do
as specified, and `qsort` sorts with the comparison it's given, an explicit premise of row 643's
statement. Doubles are IEEE 754, each operation rounded to nearest, ties to even, with no multiply
and add contracted, as the Makefile's `-std=c11` has GCC do. No object is larger than `PTRDIFF_MAX`
bytes. No row says a call returns. The rows are for x86-64 Linux with strict aliasing, C11 and a
32-bit `unsigned`, and rest on Aristotle's model of C and its library. The run asked no questions.

d018a55, comments only, has `derpmap.h` say which regions the parser keeps, as above, and `ipnbus.h`
say that `ts_notify_reads` calls for reading the exit node recommended when a message tells of one,
as it does, and that `ts_ipnbus_reader_free` frees a refusal's body unless the caller takes it, as
`watch_ended`, in `localapi.c`, does.

Run 196, at #97's 20aa14c, took rows 634 to 647, as the PR's spec file records under "Proof run
196": all 14 proved, none refuted, unresolved, restated or added. loopd's count, 194 of 375 proved,
1 refuted and 180 unresolved, takes in the module's older entries, the refuted one row 460's first
wording, from run 179; the 180 include these rows' spec-run entries, which stay as they were.
`derpmap.c` and `ipnbus.c` are as they were at `main`'s 7865505. Each row is proved against its
published contract, 13 as Lean and row 645 mixed. Of the clauses the spec run left in words, all but
one are machine-checked by results the run didn't publish, which each row names: in rows 640 and
643, that with no failure in `json.c` or `fields.c` a false comes only from a `calloc` in
`derpmap.c`, at line 139, `parse_region`'s, or, in row 643, for a text `ts_json_parse` takes whose
value is null or an object, at line 210 or 139; in row 641, that `compare_regions` is a total order,
and in rows 641 and 643, that `qsort`'s calls through the pointer give a direct call's result, so
that the regions come out sorted; in row 644, that a parsed map's IDs are distinct, so that
`ts_derp_map_find` finds the one region; and in row 646, that `ts_notify_reads` calls no function at
all. Row 645's facts are proved of the published description of the parser's map, and hold of the C
function through row 643; its case of every allocation failing in turn is argued in words from row
643's contract. The run's entries word the claims of rows 634, 637, 639, 641 and 643 otherwise than
the spec file, which keeps its own; no change of meaning was found.

The proofs rest on the premises above: `json.c`'s and `fields.c`'s contracts in #48's leak-free
form; `qsort` sorting with its comparison, as the premise `qsort_sorts` that row 171 published,
`qsort` itself not verified; that `calloc` may fail and its bytes read as NULL, 0, false and +0.0;
`free(NULL)` and `memset` as C11 has them; a text shorter than 2^62 bytes; and rule 1. One more is
implied, though neither row 643's text nor the run's report says so: the published contract takes
`json`'s `len` bytes and `*out` as separate objects, as it must, since `ts_derp_map_parse` zeroes
`*out` before it reads `json`, so that with the two overlapping it could give false for an object it
takes. Both callers meet it, passing a map of their own, apart from the body, and through
`ts_derp_map_parse` the other rows' outputs, `*id`, `*out`, `*n`, `*r` and the map, are its locals,
blocks it allocated or its `*out`, so that it covers them too; `derpmap.h` now says so for callers.
In the same way the published contracts take what the rows call owned or writable as separate
objects, which the rows' words don't spell out: in rows 634 to 636, no two of a node's, region's or
map's pointers name one block, else a block would be freed twice; in row 642, `regions` points to
`n_regions` regions it may read and write. Every state the parser builds meets both. `isfinite` is
no premise: the run proved its body. Each function the run's report names as called in `derpmap.c`
is used through its own proof, not assumed; the report's list leaves out `ts_derp_map_find`, which
`ts_derp_map_parse` calls to keep an ID's first region, and two calls of the clearing functions,
`region_clear`'s of `node_clear` and `ts_derp_map_clear`'s of `region_clear`, these three functions
proved in this run as rows 644, 634 and 635. The run found no published contract lacking a fact the
code relies on. No row says a call returns. The results are for x86-64 Linux with strict aliasing,
C11 and IEEE 754 doubles rounded to nearest, ties to even, without contraction, and rest on
Aristotle's model of C and its library.

Group 3's part E, in [#100](https://github.com/horststaley/tailspin/pull/100): spec run 202, at
`main`'s 9d694e1, stated rows 868 to 898 of `src/ui`'s spec for `src/ui/bus.c`, the event stream's
thread, none with a result before the PR's proof run. #100 adds two comments to `bus.h`, which the
rows take as stated: `ts_bus_free` runs on the thread of the main context `ts_bus_new` took, and a
callback may call it; and a `ts_bus_retry` made while a watch runs is kept. Rows 868 to 877 are the
functions' behaviour, rows 883 to 898 each function's memory safety, and rows 878 to 882 the
survey's properties: each event delivered at most once and, once its source is dispatched, freed
exactly once; delivers starting in the order the events were posted; no callback starting from the
moment `ts_bus_free` sets `freed`; the shared state held by the thread and by every event not yet
freed; and UP and DOWN in blocks, a lone DOWN for a watch that never came up, or UP, one or more
NOTIFYs, then DOWN, so that at least one DOWN lies between two UPs.

Rows 878 to 882 are stated of a published model of one bus, each of whose steps is one function's
contract from rows 868 to 877, with 873, 876 and 877 in their restated forms after run 208, not of
the two threads' C code run together: that a run of the two threads is a run of the model rests on
words, on `g_atomic_int_*` being sequentially consistent and on the attached sources and the pipes
being all the threads share. Their premises on GLib's behaviour, beyond its documentation, are
named: sources of equal priority dispatched in the order attached, and a source's destroy notify
called before its dispatch ends. Row 882 rests too on a premise no proved row states, that
`ts_localapi_watch` hands `on_message` lines only for an answer with status 200, which `ipnbus.c`'s
reader bears out: it hands out messages only in its stream phase, which it enters only for status
200.

Three answers in the spec run changed rows from their first wording, as the spec file records: row
882's first wording, exactly one DOWN between two UPs, was wrong, as `main`'s code posts UP, NOTIFY,
DOWN, DOWN, UP when a watch ends and the next can't connect; rows 879 to 881 keep statements
stronger than their first wording, each implying it; and rows 870 and 886 assume that the stopped
text stays under `INT_MAX` bytes, and the spec file's note on row 870 corrects one point of the
reason given, and says why the stream's error is shorter than its message, and so than 16 MiB.

Run 208, at #100's 7970bb6, took rows 868 to 898, as the PR's spec file records under "Proof run
208": of the 31 as first worded, 25 proved, 4 refuted and 2 unresolved, with 24 restated statements
beside them, rows 899 to 922, 20 of them proved and 4 unresolved. loopd's count, 317 of 552 proved,
4 refuted and 231 unresolved, takes in the module's older entries, which stay as they were. `bus.c`
is as it was at `main`'s 9d694e1, and `bus.h` differs only in #100's two comments. Proved as worded:
rows 868, 874, 875, 883, 884, 889, 891, 892, 894 and 896 to 898; rows 869 to 872 and 885 to 888
under a named assumption, that each string or body the rows' structures own, `describe_down`'s text
among them, is a block of exactly its length and 1 bytes; and rows 878 to 882, of the model. The run
found no bug in `bus.c`.

Rows 873 and 890, `on_message`, and 876 and 893, `watch_thread`, are refuted as first worded, on one
case. Rows 873 and 890 promise the count of references to the shared state back as its start plus 1
for each event posted, and rows 876 and 893 as its start plus the events posted, less 1, after the
thread's final release, for any start; and from `INT_MAX` - 1 `g_atomic_int_inc` wraps it to
`INT_MIN`, as two programs the run built on unchanged `bus.c` show. The count is 1 for the thread, 1
more until `ts_bus_free` returns and 1 for each event not yet freed, each its own Event and GSource
on the heap, so that it gets there only with about 2^31 such events at once, which no real run
reaches. The named assumption the rows were asked for excludes it: fewer than `INT_MAX` - 2 events
not yet freed at any moment, those a call has just posted included. The restated rows state it at
each call as a bound on the count. The fault is the statements', not the code's. Restated with that
bound, and with `watch_thread`'s count shared with `ts_bus_free` and `event_free` on the main loop,
as rows 899 to 902, all four are proved.

Rows 877 and 895, `ts_bus_new`, are unresolved as worded, the code not shown wrong, and the other
five parts of row 877 proved. `ts_bus_new` starts the thread, so its claims cover the thread's whole
run, and the rows lack the premises of the functions the thread calls; and `g_new0`'s premise
doesn't say that its block is aligned for a `Shared`, without which converting the pointer to
`Shared *` is undefined. Restated with the thread's premises, as rows 903 and 904, they stay
unresolved, for want of the alignment; with that added as a named assumption, true of GLib 2.80,
whose `g_malloc0` calls `calloc` or `malloc`, they are proved, as rows 919 to 922.

The run asked whether to restate the rows that own strings for blocks of any size: a DOWN for an
answer other than 200 read whole, such as a 403, a 404 or a 500, carries the refusal's body, which
`ipnbus.c` keeps in a block of 4097 bytes whatever its length, and `json.c` gives its strings blocks
of `raw * 3 + 1` bytes. The thread's answer was yes; the run's texts call it the user's decision,
which the spec file corrects in recording. Restated with each owned string or body a block of at
least its length and 1 bytes, its NUL at that index, freed whole by its owner's free, rows 869 to
873, 876, 885 to 888, 890 and 893 are proved, as rows 905 to 916, and rows 877 and 895 with the
alignment too, as rows 921 and 922. These forms carry the rows' results, as the first wordings leave
such DOWNs out.

The results rest on earlier runs' results, not proved again: run 179's `ts_localapi_watch`,
`ts_localapi_response_free` and `ts_localapi_describe_failure`, #56's `ts_notify_parse` and
`ts_notify_clear`, and #47's `ts_ipnbus_backoff_ms`. The published premise for `ts_notify_parse` had
its success case the wrong way round, asking the caller for the filled-in `*out`; the restated rows
state it as its words say. Where a row asks more of one of these than its statement gives, the run
names the rest as an added assumption, and the code meets those it can be checked against:
`ts_localapi_describe_failure` taken for any address, where the bus's is the one
`ts_localapi_addr_parse` filled in `main.c`, passed on through `ts_window_new`; `ts_localapi_watch`
taken for any `cancel_fd`, where the thread's reference keeps both ends of the stop pipe open while
a watch may poll it; its ETag left NULL, as it zeroes the response it fills and sets none;
`on_message` called only for status 200, as above; and `ts_notify_clear` and
`ts_localapi_response_free` leaving `errno` as it was, as glibc's `free` has since 2.33, and `bus.c`
reads `errno` only straight after `poll`. The others say what those functions touch and leave, and
one, `ts_ipnbus_backoff_ms(0)`, is for a case `bus.c` never gives. Named besides: the bound on the
events not yet freed; the stopped text under `INT_MAX` bytes, for rows 870, 871, 886 and 887; the
translation of "tailscaled stopped sending changes: %s" keeping its one `%s`;
`g_get_monotonic_time()` in [0, 2^62); a new thread starting with its own `errno` and an empty call
record; `g_unix_set_fd_nonblocking` not failing on a fresh pipe end; the two GLib behaviours above;
and #100's two comments in `bus.h`.

The limits are these. The restated `watch_thread` rows let `ts_bus_free` and `event_free` change the
count only while the thread is inside `ts_localapi_watch`, and they can lower it at any other time
too, as during `wait_to_retry` or between two posts, where the C proofs take the count as the
thread's own; so that the last holder of the shared state, and it alone, frees it rests on model row
881 and the count's changes being atomic, joined to the C code in words, not on rows 876 and 893
alone. Rows 878 to 882 are proved of the model, not of the two threads' C code together. That the
watch thread's premises can all hold together was checked by reading only. The results are for the
production build, with `TS_BUS_RETRY_SCALE` 1; the test build's 10 isn't covered. No row says a call
returns: that `drain` returns and that `watch_thread` runs until it is stopped are argued in words,
as is the threads' noticing `ts_bus_free`. The results are for x86-64 Linux with strict aliasing,
C11, a signed `char` and GLib 2.80, and rest on Aristotle's model of C, its library and GLib.

Group 3's part G, in [#104](https://github.com/horststaley/tailspin/pull/104): spec run 222, at
`main`'s 007cb6f, stated rows 705 to 722 of `src/core`'s spec for the requests Tailspin builds from
what it was given: `ts_ping_path` (705 to 707), `ts_profile_switch_path` (708 to 710),
`ts_prefs_edit_flag` (711, 712), `ts_prefs_edit_exit_node` (713 to 715), `ts_prefs_edit_control_url`
(716 to 718), `ts_prefs_edit_auto_exit_node` (719, 720), `ts_prefs_use_exit_node_path` (721) and
`ts_prefs_admin_console_url` (722), none with a result before the PR's proof run. #104 changes no
code.

Run 224, at #104's 08b0daf, took rows 705 to 722, as the PR's spec file records under "Proof run
224": all 18 proved as worded, none refuted or unresolved, and row 431,
`ts_strbuf_append_json_string`'s contract, proved against `strbuf.c`, so that rows 713, 715, 716 and
718 rest on a proved row, not an open premise. loopd's count, 249 of 508 proved, 2 refuted and 257
unresolved, takes in the module's older entries, the refuted ones the first wordings of rows 460 and
678, from runs 179 and 213. `ping.c`, `profiles.c`, `prefs.c` and `strbuf.c` are as they were at
`main`'s 007cb6f, and still are at its 920e1f2. Rows 705, 708, 711, 713, 716 and 719 are mixed:
their Lean parts are proved, and their prose parts argued, not proved: that `ts_ping_path` gives
NULL whenever `inet_pton` doesn't return 1, and that each gives NULL only when memory runs out. Row
431 and the other 12 rows, two of them pure facts of the JSON text with no premise, are Lean. Row
722's premise, run 125's contract of `ts_prefs_tailscale_control`, is proved again here, in a proof
the run didn't publish.

The limits are these. The link from `prefs.c` and `ping.c` to `strbuf.c` is a named premise,
`strbuf.c`'s contracts, with no single theorem over the linked program. The rows' one library
hypothesis covers the whole C library, more than the request's premises on `inet_pton`, `strchr`,
`strdup`, `strlen` and the allocator, so a statement doesn't show which facts its proof used. The
run lists them, and three go past those premises: `strncmp`, in proving row 722's premise; `memcpy`
and `realloc` keeping a block's bytes, in row 431; and `inet_pton`, whose hypothesis describes
exactly the strings glibc's takes, though the proofs use only which characters it takes. The run
couldn't tell whether row 431's wording is the one #55's run proved for Taildrive's shares, not
having that statement. Set beside it as the comment that reports #55's run gives it, neither says
all the other does: row 431 names the bytes escaped and says that a buffer fails only when memory
runs out, and #55's says in words that each of the five `strbuf.c` functions `drive.c` calls is
memory safe and leaks nothing. No row says a call returns. The results are for x86-64 Linux, C11
with the Makefile's flags, signed `char` and a 64-bit `size_t`, and rest on Aristotle's model of C
and its library.

### D-Bus calls

Any program on the session bus can call Tailspin's objects, and send the signals it listens to.

- The tray's menu, all of `src/ui/dbusmenu.c`: proved at `main`'s code, in the section on the tray's
  menu and icon and GNOME's search, on `main`, #10's three properties again and that a second export
  fails, setting the error, before it allocates anything but that error, under conditions on its
  callers that pass B of this group is to check, as that section says. Pass B has checked them in
  part: `main.c`'s, as row 276, at #78's 66b0b65, whose `main.c` is `main`'s; and of `window.c`'s,
  that only `stop_work` and `ts_window_set_tray_icon` free the tray, by run 79, at #81's code, and,
  since the split, that only three functions of `window-menus.c` do, as run 157's row 761. Open:
  that no handler a click or the tray's callbacks reach can reach those functions while the tray is
  in use, row 797, which rests on rows 760 and 774, all three unresolved.
- The tray's icon, `src/ui/tray.c`, as a StatusNotifierItem: `on_method_call`, `on_get_property`,
  `ts_tray_take_token`, `on_menu_click`, `emit`, `update_state`, `read_host`, `on_host_read`,
  `on_host_signal`, `try_register`, `on_registered`, `on_name_acquired`, `on_name_lost`,
  `on_watcher_appeared`, `on_watcher_vanished`, `forget_watcher`, `pixmaps`, which gives the icon
  `ts_tray_icon_pixmaps` draws, `no_pixmaps`, `ts_tray_set_status`, which `update_tray` in
  `src/ui/window.c` calls with the tooltip's text and the This Device item's label,
  `ts_tray_get_state`, `ts_tray_new`, `ts_tray_new_for_address` and `ts_tray_free`: proved at
  `main`'s code, in the section on the tray's menu and icon and GNOME's search, on `main`, under
  conditions on its callers that pass B of this group is to check, with one gap left open there: a
  reply to the icon's registration that comes after it lost its bus name still counts it as
  registered, which, as the code reads, can't happen at `main`'s code. And `on_tray_activate` in
  `src/ui/window.c`, which presents the window with that token: no run; to prove, it presents the
  window, with the token if any, and does nothing else. Pass B's checks of the tray's callers'
  conditions, and what's left of them, are as for the tray's menu, above; at `main`'s 7837911
  `on_tray_activate` still has no run.
- The tray icon's pixmaps, all of `src/ui/tray-icon.c`, `ts_tray_icon_pixmaps`, `pixmap`,
  `draw_icon`, `swirl_centre` and `swirl_edge`: proved at `main`'s code, in the section on the
  tray's icon.
- GNOME's search, all of `src/ui/search-provider.c`: proved at `main`'s code, in the section on the
  tray's menu and icon and GNOME's search, on `main`, #57's properties again, with the results in
  the order of the groups since [#62](https://github.com/horststaley/tailspin/pull/62), under
  conditions on its callers that pass B of this group is to check. All of `src/ui/search.c`, which
  folds the terms a search sends and the devices' names to match them, and makes the groups' titles
  from their owners' names: `ts_search_fold`, `ts_search_has_words`, `ts_search_matches`,
  `ts_search_text`, `ts_search_service_text`, `ts_search_device_icon`, `ts_search_row_device`,
  `group_person`, `ts_search_group_name`, `ts_search_group_login` and `ts_search_group_title`:
  proved at `main`'s code, in the same section. `search-provider.c`'s rows 43 to 45, 47, 48, 51, 74
  to 78 and 82, whose proofs took `pins.c` and `sidebar.c` as #87 has since changed them, were
  proved again by run 165, at #87's 7edf478, `main`'s code, in group 6's section below. Its callers'
  conditions: `main.c`'s callbacks and its one free, proved by pass B1, as rows 276 and 277, at
  `main`'s code; that `window.c` gives `ts_search_row_device` only devices' rows is read, not
  proved.
- What GNOME's search and the application's own D-Bus calls reach in `src/ui/main.c`:
  `search_state`, `search_hold`, `search_release`, `search_show_device`, `search_show_service`,
  `search_in_window`, `ts_application_dbus_register` and `ts_application_dbus_unregister`; and the
  platform data any caller sends, which `ts_application_before_emit` reads for `tailspin-hidden`,
  the key a start with `--hidden` sends through `ts_application_add_platform_data`, with
  `on_activate`, which shows the window or keeps it hidden, `find_window` and `main.c`'s own
  `present`, and `on_action_done` for `reports-failures`: proved at `main`'s code, in the section on
  the actions and the application's start: for any ID, name, terms or platform data, no undefined
  behaviour and no leak; `search_state` gives the snapshot the window shows, the pins of the account
  it shows, and whether it shows offline devices, or nothing without a window; the three that show a
  device, a service or the terms pass them, unchanged, only to the full window; `tailspin-hidden`
  only keeps hidden the window that activation makes, one there already being presented, as a second
  start presents it; and a failed action is told in a notification only when no window is open,
  which tells it itself, and its caller doesn't say it reports failures itself. What they reach in
  `src/ui/window.c`: `ts_window_get_snapshot`, `ts_window_get_pins` and `ts_window_shows_offline`,
  which `search_state` reads, `ts_window_show_peer`, `ts_window_show_service` and
  `ts_window_search`, which take the ID, the name or the terms a search gave, and
  `ts_window_start_hidden`, `on_start_timeout` and `on_tray_state_changed`, which keep the window
  hidden till no tray shows the icon within 10 seconds: no run but the ones the end of this entry
  names. To prove: for any ID, name or terms, no undefined behaviour and no leak; and a device's or
  a service's page shown only for one the snapshot lists, or, before a snapshot, once one lists it.
  Of these, `ts_window_show_peer` and `ts_window_show_service`, showing only a device or service the
  snapshot lists and remembering one asked for before a snapshot, `ts_window_search`, searching for
  the terms given, and `ts_window_start_hidden` and `on_start_timeout`, each call with the ten
  seconds' wait and each way it ends: proved free of undefined behaviour and leaks at #81's code, in
  the section on what shows the window. Open: that a window started hidden isn't otherwise presented
  unless asked, which the section on what holds across the window's code argues from the call graph,
  and `on_tray_state_changed`, `ts_window_get_snapshot`, `ts_window_get_pins` and
  `ts_window_shows_offline`. At `main`'s 7837911: `ts_window_start_hidden` and
  `on_tray_state_changed`, which the split changed, are proved free of undefined behaviour and leaks
  by run 158, rows 845 and 816, the first only with no wait under way, as `window.h` now says it's
  called; `ts_window_get_snapshot`, `ts_window_get_pins` and `ts_window_shows_offline` have no run;
  and that a window started hidden isn't otherwise presented is row 793, unresolved, the sequence
  over GLib's timer open.
- The application's actions, which GLib and GTK export over D-Bus, so that any program can activate
  them, a target with them if they take one, and all of `src/ui/actions.c`, which runs them:
  `ts_actions_add_to`, `on_action_activated`, `ts_action_from_name`, `ts_action_takes_target`,
  `ts_action_get_name`, `ts_action_get_failure`, `ts_action_failure_reason`,
  `ts_actions_run_finish`, `what`, `what_and_why`, `run_free`, `ts_actions_error_quark`,
  `find_account`, `account_matches`, `several_accounts`, `ts_actions_new`, `ts_actions_init`,
  `ts_actions_class_init` and `ts_actions_finalize`, the sixteen of its functions #36 proved, in the
  section on holding Tailspin while an action runs on main, `find_exit_node` with the seven helpers
  #16 proved, in the section on exit nodes by name, and `start_waiting`, which #78 adds: proved at
  #78's 66b0b65, in the section on the actions and the application's start, once #78 made each
  action that waits start from the main loop, not nested in the call that ended the one before it,
  under conditions on their callers that pass B of this group is to check: no undefined behaviour
  and no leak; #36's and #16's properties again; that an action name Tailspin doesn't have, or a
  target of the wrong type, runs nothing; that `find_account` gives the one account the target
  names, or an error; and what each action sends `tailscaled`, which no run had covered before, as
  the owner left it, at CDT-41, for a later ticket, this one: each edit goes by PATCH to
  `/localapi/v0/prefs`; connect, using the exit node and changing it fail while this device isn't
  logged in or waits for approval; connect and disconnect send `ts_prefs_edit_flag` of
  `TS_PREF_WANT_RUNNING`, on and off; using the exit node sends nothing when one is in use, fails
  when Automatic was in use and none is recommended, else POSTs `ts_prefs_use_exit_node_path(true)`
  when `tailscaled` remembers a node, else sends `ts_prefs_edit_exit_node` of the node
  `ts_suggestion_find` recommends, else fails; stopping it POSTs
  `ts_prefs_use_exit_node_path(false)` and, on a 404, sends `ts_prefs_edit_exit_node(NULL)` instead;
  the exit node's change by name sends `ts_prefs_edit_exit_node` of the node `find_exit_node` found,
  or, for the Automatic choice, `ts_prefs_edit_auto_exit_node`, nothing when Automatic is in use
  already, and fails before `tailscaled` 1.86, while this device offers to be an exit node, or when
  none is recommended; and the account's switch POSTs to `ts_profile_switch_path` of the account
  `find_account` found, nothing when it's the account current, and fails when the accounts are
  refused or couldn't be read. The proofs assume that allocation never fails, so they don't cover
  what an action sends when memory runs out. `find_exit_node`, which #87 changed to match only the
  first device with each stable ID, and the 13 rows that reach it were proved again by run 165, at
  #87's 7edf478, `main`'s code, in group 6's section below; the other functions read as at 66b0b65.
  Of their callers' conditions, pass B1 checked `main.c`'s and `command-line.c`'s; `window.c`'s,
  which run 75 checked at #81's code, are row 798's for `main`'s, whose sentences on the callers of
  `ts_actions_run` run 158 proved, the row unresolved as it rests on row 774; and no run has checked
  `networks.c`'s call against them.
- The actions' export: `ts_application_class_init` in `src/ui/main.c`, which installs the
  application's registration, unregistration and platform data callbacks, `on_startup`, which adds
  the application's actions, connects `on_action_done` and starts the command line's D-Bus service,
  and `on_shutdown`, which frees it: proved at `main`'s code, in the section on the actions and the
  application's start: each action `main.c` and `actions.c` export as the application's reaches only
  its own handler, with the target type declared, and any other name or type none. `ts_window_init`
  in `src/ui/window.c`, whose table names the window's actions, their handlers, their targets' types
  and their first states, with `on_close_request` and `on_hidden`, which it connects: proved at
  [#81](https://github.com/horststaley/tailspin/pull/81)'s code, in the section on the window's
  actions that change `tailscaled`: each of the window's exported names reaches only its handler,
  with the target type and first state the table declares, and the action that says why an item is
  locked is never enabled. `update_accounts` in `src/ui/window.c`, which sets the account action's
  state and makes each account's target from its profile's ID: proved there for each call, free of
  undefined behaviour and leaks, with each account's target its profile's ID as `tailscaled` gave
  it. To prove, once `window.c` is split (CDT-89): that the window's other functions leave the
  accounts' menus alone between its calls, but through the functions that section names; the section
  on what holds across the window's code has the facts a run checked of the code's text and the
  argument from them. That split has changed `ts_window_init` and moved `update_accounts`'
  work into `window-menus.c`, whose menus and accounts' fields only it and `ts_window_policy_read`
  change. At `main`'s 7837911, runs 157 and 158 have proved `ts_window_init`, `update_accounts` and
  `ts_window_menus_update_accounts` free of undefined behaviour and leaks, rows 848, 823 and 751,
  `ts_window_init` before `ts_window_new` completes it; item 366 for `main`'s code, row 788, is
  unresolved, with how GApplication exports and dispatches the actions and show-offline's first
  state open; each account's target its profile's ID isn't stated again for `main`'s code; and
  what's left of the accounts' menus is row 789, with row 760, that `window-menus.c`'s fields are
  its own, both unresolved, and that no caller casts a menu the getters give back to a `GMenu` to
  change it, which row 789 takes as an assumption and no run proves. `ts_exit_node_can_pick`, which
  enables the exit node's action, and `ts_exit_node_choice`, against which `on_exit_node_changed`
  checks a caller's target, in
  `src/ui/exit-node-menu.c`: proved at `main`'s code, in the section on the mini window's exit node
  picker, as `exit-node-menu.c` has changed since #22's a02c2db only in an include and other
  functions' texts.
- The window's actions that take what a caller gives, in `src/ui/window.c`: `on_exit_node_changed`,
  `on_connected_changed`, with `set_connected`, which runs the connect or disconnect action, and
  `on_use_exit_node_changed`, with `ts_window_use_exit_node`: proved at
  [#81](https://github.com/horststaley/tailspin/pull/81)'s code, in the section on the window's
  actions that change `tailscaled`: for any target, no undefined behaviour and no leak, and the exit
  node changes, and the device connects or disconnects, only while the action is enabled, and only
  through one action each. `on_account_changed`: proved there for each call, for any target, free of
  undefined behaviour and leaks, switching only to an account the snapshot lists, other than the
  current one, and not while the flags say a logout or a switch waits. To prove, once `window.c` is
  split (CDT-89), as the section on what holds across the window's code states: that the window's
  other functions leave the flags and the counts of changes alone, but as that section states, so
  that they say when a logout or a switch waits. `on_pin_changed`: proved at #81's code, in the
  section on what enables the window's actions: for any value, no undefined behaviour and no leak,
  and the pin action pins or unpins only the device or service the window shows, only while the
  action is enabled, sending `tailscaled` nothing. `ts_window_open_notification` and
  `on_notification_clicked`, which show the page a notification's kind names, and
  `ts_window_send_opened`, which hands the files opened to `files.c`: proved at #81's code, in the
  section on what shows the window: for any kind, no undefined behaviour and no leak; a
  notification's kind Tailspin doesn't send only presents the window, and a watched device's kind
  shows only a device's page the window lists, or, before a snapshot, once one lists it; files named
  with `Open` go to `files.c` only while the window is in the application. `ts_notifier_clicked` in
  `src/ui/notifier.c`: no run. `ts_files_send_opened` and `ask_where` in `src/ui/files.c`, whose
  `on_chooser_activated`, `on_chooser_response` and `on_chooser_closed` take the device the user
  picks, with `ask_new`, `ask_free` and `ask_closure_free`, which keep the files, the device and the
  account across those choices: proved at `main`'s code, in the section on the window's Taildrop,
  under assumptions on `window.c`, of which pass B2's runs proved item 381's first sentence and
  `ts_window_present_dialog`'s contract, in the section on what shows the window. `on_drop_accept`
  in `src/ui/peer-page.c`, which accepts a drag only while the page's device can take files: proved
  there too. `on_drop`, which sends a device files another program drops on its page: refuted at
  `main`'s code, in that section, for a drop of 2^32 - 1 files or more, and fixed in
  [#81](https://github.com/horststaley/tailspin/pull/81), with `ts_files_list_array` in `files.c`,
  which refuses a drop of `G_MAXUINT` files or more: proved at #81's code, in that section, with
  `ts_files_list_array`. `on_open_notification` in `src/ui/main.c`, which passes a notification's
  kind only to `ts_window_open_notification`, unchanged, and `on_open`, which hands the files opened
  only to `ts_window_send_opened`, unchanged and in order: proved at `main`'s code, in the section
  on the actions and the application's start. The actions without a target, which a caller can
  activate too: `on_refresh_action`, `on_preferences_action`, `on_control_server_action`,
  `on_about_action`, `on_search_action`, `on_show_offline_changed`, `on_admin_console_action`,
  `on_logout_action`, with `on_logout_response`, which sends the logout once the user confirms it,
  `on_add_account_action`, `on_offer_route_action`, `on_share_port_action`,
  `on_share_folder_action`, `on_open_shared_folders_action`, `on_present_action`,
  `on_show_this_device_action`, `on_mini_window_action` and `on_copy_address_action` in
  `src/ui/window.c`, with `logout_body` and `has_other_accounts`, which put in the logout's dialog
  the command that makes the user Tailscale's operator again, from the operator `tailscaled` names,
  and the control server's URL, and `ts_window_quit`, `close_hidden`, `on_mini_close_request` and
  `tray_shown`, which quitting runs: no run, but for `ts_window_quit` and the actions, below. To
  prove: each does only what its menu item does, under the policy's locks as when the user clicks
  it, a logout only after the user confirms it, and none sends `tailscaled` anything else; and
  quitting closes the windows, a window waiting for a logout's answer only hidden till it comes, but
  for a dialog open in the window in use, which alone closes, proved in the section on what shows
  the window, call by call, with `ts_window_quit`'s row. Of these, `logout_body` and
  `has_other_accounts`: proved at [#81](https://github.com/horststaley/tailspin/pull/81)'s code, in
  the section on the window's actions that change `tailscaled`: free of undefined behaviour and
  leaks, the logout's dialog showing `ts_operator_command`'s command only when the operator
  `tailscaled` names is the user running Tailspin, and the server's URL as text. `on_logout_action`
  and `on_logout_response`: proved there for each call, free of undefined behaviour and leaks, the
  logout sent only after the user confirms it, at most once a confirmation, and only while it's
  still allowed, as the flags say; what is left to prove is the flags' frame, as for
  `on_account_changed`. The other sixteen actions, with `on_shared_folders_mounted`,
  `command_label`, `window_active`, `surface_focused`, `on_window_event` and `on_copy_timeout`:
  proved at #81's code, in the section on the window's actions without a target, free of undefined
  behaviour and leaks, each action doing what its item does, call by call, and none sending
  `tailscaled` a request, eight of the actions outright and eight given a fact on the dialogs'
  handlers that stays open until `window.c` is split (CDT-89), as the section on what holds across
  the window's code states. `on_quit`, `quit_windows` and `on_mini_window` in `src/ui/main.c`:
  proved at `main`'s code, in the section on the actions and the application's start: no undefined
  behaviour and no leak; quitting closes the windows only from an idle, over a copy of their list,
  through `ts_window_quit` for Tailspin's and `gtk_window_close` for any other but the mini windows;
  and, as pass A1's proofs require, none of the three frees the tray, its menu or the search
  provider, or runs a nested main loop on the default main context. What `on_mini_window` does,
  showing the mini window through `show_window` and nothing else, nothing sent `tailscaled`: no run.
  And what decides which of the window's actions are enabled, which GLib checks before it activates
  one, and the pages read the locks through: `update_actions`, `set_action_enabled`,
  `can_change_control_server`, `logged_out_idle`, `set_switches`, `update_pin`, `shown_pin`,
  `show_message`, `show_peers`, `ts_window_get_item_state`, `ts_window_get_item_reason`,
  `holds_login` and `ts_window_get_policy`, with `update_policy` and `ts_window_read_policy`, which
  read the policy again, proved free of undefined behaviour and leaks at #81's code, in the section
  on what enables the window's actions, where `ts_window_get_item_state`,
  `ts_window_get_item_reason` and `ts_window_get_policy` are proved to give exactly the window's
  item states, reasons and policy, `has_account`, which an account's change asks of the snapshot,
  proved free of undefined behaviour and leaks at #81's code, in the section on the window's actions
  that change `tailscaled`, `show_control_server`, which enables the control server's action too,
  `ts_window_is_updating`, which keeps the window's own setting of a control from sending a change,
  `ts_window_get_snapshot`, `ts_window_get_files` and `ts_window_get_ssh_user`, which give the
  dialogs, the files and the pages what the window read last, in `src/ui/window.c`, and
  `ts_sharing_unavailable` in `src/ui/sharing-page.c` and `ts_file_sharing_unavailable` in
  `src/ui/file-sharing-page.c`, the latter two proved free of undefined behaviour and leaks at
  `main`'s code, in the section on the window's Taildrop; `switch_window` in `window.c`, which keeps
  the mini window's choice in the settings file, and `present` and `present_from_tray`, which
  present the window with a notification's token or the tray's: proved free of undefined behaviour
  and leaks at #81's code, in the section on what shows the window, where showing the mini or the
  full window is proved only to switch between them. To prove: each action is enabled exactly when
  its menu item would be, but `add-account`, enabled whenever the policy shows the accounts, though
  its item shows only once a snapshot has the accounts and `ts_accounts_offer_add` offers it, under
  the policy as the window read it last, none the policy locks or hides; a logout, an account's
  change, using or changing the exit node, offering a route and sharing a port or a folder disabled
  while a logout or a switch waits. Proved in the section on what enables the window's actions, for
  each call of those functions: that each keeps the actions enabled as their items would be, and
  that `update_actions` enables no action the policy locks or hides; left until `window.c` is split
  (CDT-89), as the owner chose on card 896, that the rest of `window.c` keeps them so. That split
  has made the flags' and counts' frame one of scoping, as only `window-changes.c` names
  them; left only `window-dialogs.c` and `files.c` connecting a handler to a dialog's `closed` or
  `response`; and has the item states change only in `ts_window_policy_read`. At `main`'s 7837911:
  `ts_notifier_clicked` is proved, at #76's b8f330b, `main`'s code, as row 175, in the section on
  the command line's service, the desktop's notifications and NetworkManager's networks;
  `on_pin_changed`'s rows and `show_peers`', 373, 396 and 435, whose proofs took `pins.h` as #87 has
  since changed it, and the rows of `ask_where`, which #87 changed, were proved again by runs 168
  and 165, at 7edf478; of the
  functions the split changed or moved, `on_account_changed`, `ts_window_open_notification`,
  `on_notification_clicked`, `on_logout_action`, `on_logout_response`, `tray_shown`, six of the
  sixteen actions, `update_actions`, `can_change_control_server`, `logged_out_idle`, the getters of
  the items and the policy, `update_policy`, `ts_window_read_policy`, `present_from_tray` and
  `show_control_server`, with `logout_body`, `has_other_accounts`, `has_account` and
  `command_label`, now in `window-accounts.c` and `window-dialogs.c`, are proved free of undefined
  behaviour and leaks by runs 157 and 158, at `main`'s code. Still open: the frame, rows 778, 796
  and 799; what a notification's kind shows, row 790; that no other code sets the logout dialog's
  text, row 791, read, not proved; quitting, row 792, with `close_hidden` and
  `on_mini_close_request`, which have no run; the fact on the dialogs' handlers, proved for
  `window-dialogs.c`'s connections as row 737, with rows 738, 739, 741 and 800 unresolved and
  `files.c`'s part with no run, which `on_present_action`, `on_mini_window_action` and
  `on_search_action` still rest on; `main.c`'s part of what `on_mini_window` does, which row 795,
  unresolved too, leaves out; each action enabled as its item would be, rows 801 to 803, with row
  718; and `ts_window_is_updating`, `ts_window_get_snapshot`, `ts_window_get_files` and
  `ts_window_get_ssh_user`, with no run.
- The command line: `main`, which hands GLib the arguments and adds the options and actions,
  `on_handle_local_options`, `run_action`, `show_mini_window` and `open_files` in `src/ui/main.c`,
  which read the options, the socket and the files named, and `show_window`, which makes the window
  for the socket read, follows NetworkManager and adds the tray on the session bus: proved at
  `main`'s code, in the section on the actions and the application's start: no undefined behaviour
  and no leak for any arguments, options, `$TAILSPIN_SOCKET` and files named; the version, the
  socket, the action and the files read as item 284 of `src/ui`'s spec states, an address that
  doesn't parse ending the process with no action run and no window, an action run once, through
  `ts_command_line_run`, with the application ID for that socket, and every window made talking to
  that socket. `ts_window_new` in `src/ui/window.c`, which keeps the socket's address and starts the
  first read and the event stream, and `make_tray` and `ts_window_add_tray`, which make the tray's
  icon at the bus's address under the application's ID: what they keep and where they make the icon
  proved at #81's code, in the section on what shows the window, and `make_tray`'s and
  `ts_window_add_tray`'s rows, for a window given its tray once, as `main.c` gives it. To prove: no
  undefined behaviour in `ts_window_new` for any arguments. At `main`'s 7837911 that is row 388,
  with no run, and item 376 for `main`'s code is row 794, unresolved; `make_tray` and
  `ts_window_add_tray`, which the split changed, are proved free of undefined behaviour and leaks by
  run 168, at #87's 7edf478, rows 818 and 819. `ts_command_line_add_options`,
  `ts_command_line_get_action`, `ts_command_line_run`, `hand_over`, `run_here`, `on_ran_here`,
  `object_path`, `platform_data`, `nobody_answers` and `report` in `src/ui/command-line.c`, and its
  D-Bus service, through which a Tailspin started with an action hands it to the one running:
  `on_method_call`, `on_request_done`, `ts_command_line_service_new` and
  `ts_command_line_service_free`: proved at `main`'s code, in the section on the command line's
  service, the desktop's notifications and NetworkManager's networks: `Run` answered once for each
  call, with an error, running nothing, for an action Tailspin doesn't have or arguments it doesn't
  take, else after the action, run once with the target it was given, Tailspin held till then; no
  undefined behaviour and no leak; and nothing reaching a freed service; under conditions on its
  callers that pass B of this group is to check; and proved again at #78's 66b0b65, in the section
  on the actions and the application's start, where the earlier run had taken the actions' names and
  failures as handed to the caller, not borrowed, as they are. Its notification of a failed action
  is proved at `main`'s code, in the section on notifying a failed action. And
  `ts_localapi_addr_parse` and `ts_localapi_addr_format` in `src/core/localapi.c`, with the static
  `copy_bounded`, `parse_port` and `format_addr`, which read `--socket` and `$TAILSPIN_SOCKET`: no
  run before run 179, which proved it at #91's 6e7a8f5, `copy_bounded` and `format_addr` as
  restated, in the section on replies over the LocalAPI socket. Run 179's row 483 is that
  `ts_localapi_addr_parse` takes exactly the forms `localapi.h` lists, writing only within the
  address's fields, each NUL-terminated.
- The desktop's notification server's answers and signals, in `src/ui/notifier.c`:
  `on_action_invoked`, `on_activation_token`, `on_closed`, `on_notified`, `on_capabilities`,
  `on_portal_added`, `on_server_vanished` and `forget_server`, and the notifications Tailspin sends,
  with devices' names and files' in them, through `ts_notifier_show`, `notify` and `notify_portal`,
  with `ts_notifier_new`, `ts_notifier_is_shown`, `waiting_free` and `ts_notifier_free`, which
  unsubscribes, stops watching the server and cancels what waits, with `ts_notifier_body_markup`:
  proved at #76's b8f330b, in the section on the command line's service, the desktop's notifications
  and NetworkManager's networks, once #76 fixed a late answer from a server since gone counting for
  the server after it, under a condition on its callers that pass B of this group is to check, and
  with a limit stated there: a notification sent after another server took the name, but before
  Tailspin's watch of the name reports it, goes out with the old server's markup and actions. Pass
  B's run 79 checked that condition in part, at #81's code, proving that only `stop_work` frees the
  notifier and that its handlers return with the window in its application; and run 157 that only
  two functions free the notifier, row 773; that nothing a click reaches frees it during the call is
  row 798, which rests
  on row 774, both unresolved.
- NetworkManager, on the system bus, which says which network the computer is on, a Wi-Fi network's
  name being whatever its access point sends, all of `src/ui/networks.c`: `id_name`,
  `on_manager_read`, `read_current`, `read_candidate`, `on_active_read`, `on_wifi_settings`,
  `set_current`, `reading_on`, `reading_free`, `read_list`, `on_connections_listed`,
  `add_connection`, `on_connection_settings`, `listing_done`, `update_list`, `property_changed`,
  `on_manager_changed`, `on_active_state_changed`, `on_connections_changed`, `on_manager_appeared`
  and `on_manager_vanished`; and what it does on a network marked trusted or untrusted: `join`,
  `start_rule`, `run_pending`, `policy_allows_rules`, `on_rule_fetched`, `marked_anew`,
  `find_exit_node`, `run_action`, `by_hand`, `on_action_started`, `on_action_done`, `on_rule_done`,
  `rule_done`, `tell`, `drop_retry`, `on_retry`, `marked_while_off`, `rule_free`, `network_new`,
  `network_free`, `listed` and `compare_networks`, and the functions of `networks.h`,
  `ts_networks_get_current`, `ts_networks_has_manager`, `ts_networks_is_ruling`,
  `ts_networks_set_exit_node` and `ts_networks_set_trust` among them, with `ts_networks_init`,
  `ts_networks_class_init`, `ts_networks_dispose` and `ts_networks_finalize`: proved at `main`'s
  code, in the section on the command line's service, the desktop's notifications and
  NetworkManager's networks, under conditions on its callers that pass B of this group is to check:
  for any answers and signals, no undefined behaviour and no leak; the current network's key only
  from an activated wired connection's UUID, or an activated Wi-Fi connection's SSID whose mode
  isn't `ap`, as `ts_network_key` writes it; rules one at a time, each for a network the computer
  joined, as `ts_netrule_decide` says and the policy allows, and the rule of the network joined last
  running after any begun before it, so that its choice stands, though one begun for a network may
  still act once the computer has left it, as `on_rule_fetched` doesn't check that its network is
  still current, a limit the run states too; and once a `TsNetworks` is disposed, no answer or
  signal of NetworkManager's reaching it and no rule starting. `src/core/netrules.c`, which makes a
  network's key and decides, is proved at `main`'s code, in the section on exit node by network. And
  the window's side, `ts_window_follow_networks`, `on_system_bus`, `on_networks_changed`,
  `on_network_ruled`, `ts_window_set_network_trust` and `ts_window_set_untrusted_exit_node` in
  `src/ui/window.c`: no run. To prove: no undefined behaviour; nothing reaches a window once it's
  gone; and a rule's notification holds the network's name as text. At `main`'s 7837911:
  `on_networks_changed` and `on_network_ruled`, which the split changed, are proved free of
  undefined behaviour and leaks by run 158, rows 838 and 842; `ts_window_follow_networks`,
  `on_system_bus` and `ts_window_set_untrusted_exit_node` have no run, and
  `ts_window_set_network_trust` only run 79's check, below; and nothing reaching a window once it's
  gone is row 798, unresolved. Of `networks.c`'s callers'
  conditions, pass B's run 79 checked at #81's code that only `stop_work` disposes of the networks
  and that `ts_window_set_network_trust` passes its key on unchanged; that the handlers don't is row
  798; and that `ts_client_fetch_finish` gives NULL after a cancel is `client.c`'s, with no run.

### Network replies

- STUN, `src/core/stun.c`, and `reply_known`, `line_at` and `contains` in `src/core/netcheck.c`:
  proved at `main`'s code, in the section on the network check's parsers.
- The rest of the network check, in `src/core/netcheck.c`: `random_bytes`, `interface_state`,
  `os_has_ipv6`, `udp_socket`, `would_help`, `send_due`, `default_route`, `is_loopback`,
  `bind_device`, `own_address`, `send_to`, `compare_latencies`, `cancelled`, `now_us`,
  `since_start`, `parse_ip`, `set_port`, `node_address`, `test_node`, `stun_address` and
  `planned_address`, which turn the DERP map's addresses and ports into where its probes go,
  `receive_stun`, `record_answer`, `same_address`, `min_latency`, `receive_port_map`, `reply_read`,
  `conn_step`, `answered`, `conn_open`, `conn_close`, `generate_204`, `captive_start`, `tcp_start`,
  `send_probe`, `port_map_start`, `finish`, `plan`, `abandon`, `check_free`, `ts_netcheck_run` and
  `ts_netcheck_report_clear`, with `ts_netcheck_address_version`, which reads the interfaces' names,
  flags and addresses the kernel gives, and `ts_netcheck_private_ipv4`, which decides whether the
  gateway may be probed: no run at `main`'s d8ee2ea. To prove: for any datagrams and bytes, from any
  host, in any order and cut anyhow, no undefined behaviour and no leak; a STUN answer counts only
  for a request still
  waiting with its transaction ID, once; a connection's answer is read only into its buffer; STUN
  probes go only to the addresses and ports the DERP map gives its nodes, or the test's, and the
  port mapping's only to the default route's gateway when it's a private address, and UPnP's search
  to that and to its group, 239.255.255.250, or to the router, group and ports the test's options
  name; a reply counts for NAT-PMP or PCP only from the gateway's port, though UPnP's counts from
  any sender, as the code has it; and the report's latencies, addresses and findings are what those
  answers give. Spec run 84, at 182bf3e, a run for CDT-81, group 4, stated these as rows 156 to 172
  of the spec run that `src/core/aristotle-spec.md` names, which #85 brings in, with the plan's
  arrays, each connection's buffers and the DERP map's shape. It refuted one on `main`, row 162: the
  captive portal check asked every server the map says answers plain HTTP for `/generate_204`, even
  one marked STUN-only, which runs no HTTP, though `tcp_start` skips those. #85 skips them in
  `captive_start` too, and the integration test checks that such a server gets no request. Two of
  the run's questions led to two more changes in #85. `parse_scores` in `src/core/derpmap.c` kept a
  score too large for a double, such as `1e999`, as infinity, which made the check's scaled latency
  of 0 NaN; a score that isn't finite now gives none, as one of 0 or below does, and the unit test
  checks it. And `generate_204` took `snprintf`'s result as the request's length unchecked. The
  longest request is 227 bytes of its 256, and `snprintf` doesn't fail for its formats, but the
  owner chose to harden it (card 997): a request `snprintf` fails on or cuts is now never sent, its
  connection closed and its slot given back, as one that can't open takes none. No test reaches
  that, as no map makes the request too long. Run 86, at #85's d93f3b8, proved four of the 17 rows,
  with a published Lean statement, and run 87, at #85's 99d3df1, once #85 had removed the socket
  address casts that stopped the rest, twelve more, against a prose statement only. Run 87 refuted
  row 172 on one case, a cancel that `tcp_start` sees, which #85 has since fixed. Run 90, at #85's
  88452fa, proved that case at the fixed code, and the 16 other rows again; row 172 stays
  unresolved only for three cases the proof can't state. The section on the network check records
  them. #85 merged 88452fa's code, and `main`'s reads the same in each of these functions.
- The DERP servers' addresses, which `look_up_servers`, `on_looked_up`, `cancel_lookups` and
  `on_lookups_late` in `src/ui/client.c` ask the system's resolver for, through GLib: no run at
  `main`'s d8ee2ea. To prove: each address found goes to the node it was asked for, and nothing
  reaches a check once it's
  freed. Spec run 85, on `main` at 0b4bb05, a run for CDT-81, group 4, stated these as rows 526
  to 532 of the spec run that `src/ui/aristotle-spec.md` names, which #85 brings in, and refuted
  none. Run 91, at #85's 01a8406, whose `client.c` is `main`'s, proved all seven: six with a
  published Lean statement, though one of those, row 528, has a part proved against a prose
  statement only, and row 532 against a prose statement only. The section on the DERP servers'
  lookups records them.
- The DERP map comes from `tailscaled`, under its replies above.

### Files Tailspin reads

- The administrator's policy file, `src/ui/policy-file.c`, at the path `ts_policy_file_path` gives,
  the build's `TS_POLICY_FILE`: `ts_policy_file_path`, `ts_policy_read`, `read_contents`,
  `nothing_there`, `take_values`, `quoted`, `parse_error`, `fail`, `ts_policy_free`,
  `ts_policy_refusal`, `ts_policy_lock_reason`, `ts_policy_enforced_reason` and `ts_policy_banner`:
  no run at `main`'s d8ee2ea. All of `src/core/policy.c`: proved at #23's 78e7fce, in the section on
  the administrator's policy, but for decisions 6 to 8, on code that has changed since, as that
  section says. To prove:
  for any file or anything else at the path, no undefined behaviour and no leak; it reads at most 64
  KiB and a byte; nothing on the path, up to a folder that's there, is no policy; anything else that
  isn't exactly a `[Policy]` group of known keys, each once, set to `show`, `lock` or `hide`, locks
  every item; and #23's decisions again, with the sixteen items and the keys, for buffers that don't
  overlap. Spec run 92, on `main` at c685831, a run for CDT-81, group 5, stated `policy-file.c`'s
  properties as rows 534 to 538 and 540 of its spec, numbered 534 to 538 and 542 to 553 in the spec
  file now, which #86 brings in, and refuted none. The run asked whether a file with its `[Policy]`
  group's header twice is one group, as GLib loads it, or isn't a policy; the owner chose one group
  (card 1066), as
  the code reads it: every key still applies, and a key set under both headers still fails as set
  twice. Row 537 states it so. Run 94, at #86's 11d076f, proved all six rows on `main`'s code, as
  the section on the policy file and the Flatpak functions records. Spec run 93, on `main` at c685831,
  stated `policy.c`'s decisions 1 to 8 as rows 225 to 229 of the spec run that
  `src/core/aristotle-spec.md` names, which #86 brings in, and refuted none. Run 107, at #86's
  c972f2a, proved them, as the section on the route tables and `policy.c`'s decisions records.
  `main` has the code both runs proved.
- Tailspin's settings file, `src/ui/settings.c`, at the path `ts_settings_default_path` makes from
  the user's configuration folder, which `get_settings` in `src/ui/main.c` opens:
  `ts_settings_default_path`, `ts_settings_new`, `read_general`, `read_boolean`, `clamp_refresh`,
  `read_all_pins`, `read_pins`, `has_pin`, `list_group`, `read_ssh_users`, `ssh_key`, `ssh_entry`,
  `ssh_key_id`, `read_both_networks`, `read_networks`, `network_key`, `read_untrusted_exit_node`,
  `ts_settings_free` and the getters that give what they read; and `write_target`, `save`,
  `write_edit`, `edit_key`, `write_key`, `set_or_remove`, `key_lines`, `reread`, `remove_lines`,
  `one_line`, `group_pins`, `account_list`,
  `change_pins`, `edit_pins`, `change_account_pins`, `drop_gone`, `edit_remove_keys`,
  `edit_network_list`, `list_readable` and `edit_trust`, with the setters and droppers of
  `settings.h` that call them, which read the file again before each change and write it back, with
  IDs `tailscaled` gave and keys `ts_pins_account` made: no run at `main`'s d8ee2ea;
  `ts_network_key` and `ts_network_key_parse`, which they call, are proved at `main`'s code, in the
  section on exit node
  by network. To prove: for any contents, no undefined behaviour and no leak; the refresh interval
  within its bounds; an SSH user kept only when `ts_ssh_user_problem` takes it; a network kept only
  as `ts_network_key` writes its key; and a change written over the file as it is then, changing
  only its own keys, through a link to where the link leads, never over a file it can't read. Spec
  run 106, on `main` at c685831, a run for CDT-81, group 5, stated these, with the account lists,
  the drop functions, the receive folder and the exit node, as rows 554 to 561 of the spec run that
  `src/ui/aristotle-spec.md` names, which #86 brings in. Running the code, it found two ways a change
  could undo or replace what it shouldn't, which #86's c972f2a fixes, with tests that fail without
  it. A file may set a key twice, and GLib reads the last line but writes every one back, and took
  out only the last: so taking out a key the file set twice, as when the last pin goes, left the
  earlier line, which the next read took. A change now leaves one line of its key, and taking a key
  out leaves none. And when reading a link on the way to the file failed for any reason but "not a
  link" or "nothing there", as with `EIO`, the link itself was replaced by a file; the change now
  writes nothing and fails, saying why. Rows 558 and 559 state the fixed code. Run 108, at #86's
  1fa5b53, proved six of the eight rows and refuted two, as the section on the settings file
  records; #86's 24cd4f6 fixes what it found, and 80bdff4 leaves a list it can't read as it is, as
  the owner chose on card 1130. Run 109, at #86's 58f2a42, proved all eight rows at the fixed code,
  which `main` has.
- The routing tables, which `ts_netcheck_default_route_files`, `ts_netcheck_default_route`,
  `ts_netcheck_default_route6`, `read_text`, `next_line` and `tunnel_interface` in
  `src/core/netcheck.c` read from `/proc`: no run at `main`'s d8ee2ea. To prove: for any contents,
  no undefined behaviour and no leak, and a default route found only from a line of the table's
  form. Proof run 87, at #85's 99d3df1, proved a row of memory safety for each of the 49 functions
  `ts_netcheck_run` reaches, which its report says are every static helper, with
  `ts_netcheck_default_route`, `ts_netcheck_default_route6` and `ts_netcheck_default_route_files`;
  each against a prose statement only, under the assumptions the section on the network check
  records. Run 90, at #85's 88452fa, proved them again. #85 merged as c685831 and changed none of
  these six. That a default route is found only from a line of the table's form has no run yet.
  Spec run 93, on `main` at c685831, a run for CDT-81, group 5, stated it as rows 222 to 224 of the
  spec run that `src/core/aristotle-spec.md` names, which #86 brings in, with group 5's edge cases in
  row 230, and refuted none. It noted that run 87's rows of memory safety for
  `ts_netcheck_default_route` and `ts_netcheck_default_route6` relied on glibc's result for a
  `sscanf` number too large for its variable, which ISO C leaves undefined: glibc cut it short, so a
  line with a refcount of 99999999999 read as a route. #86's a420c68 fixes it: both functions cut each
  line into its whitespace-separated fields and read each number with `strtoul`, after checking that
  it is digits alone, a minus sign allowed only on IPv4's refcount and metric, read as before: the
  kernel writes the refcount with `%d`, and wrote the metric so before it moved to `%u`. A line with a number above its variable's range, a plus sign,
  a `0x` or numbers run together is no route; the kernel's own text reads as it did. Ten of the unit
  tests' 19 new cases fail without the fix; the rest check what it keeps, such as the kernel's own
  lines and a negative metric. Rows 220 to 223 and 230 state the lines as `sscanf` reads them, so
  the proof run restates them for the fixed code; rows 215 to 219 and 224 are on code it doesn't
  change. Run 107, at #86's c972f2a, proved them at the fixed code, as the section on the route
  tables and `policy.c`'s decisions records, with rows 231 and 232 for the new `route_fields` and
  `route_number`. `main` has that code.
- The paths a Flatpak's portal lends: `ts_flatpak_host_path` in `src/ui/flatpak.c`, with `lent`,
  proved at `main`'s code, in the section on a Flatpak's lent paths. `ts_flatpak_display_name`; and
  `ts_flatpak_sandboxed`, which reads whether `/.flatpak-info` is there, and
  `ts_flatpak_unreachable_hint`, which looks for the socket at the path given: no run at `main`'s
  d8ee2ea. To prove: no undefined behaviour and no leak; the host's path, else the path, as text;
  and the hint only for a
  Unix socket's path, in a Flatpak, with nothing there, as `flatpak.h` states. Spec run 92, on
  `main` at c685831, a run for CDT-81, group 5, stated these as rows 539, 541 and 542 of its spec,
  539 to 541 in the spec file now, which #86 brings in, and refuted none. Run 94, at #86's 11d076f,
  proved all three on `main`'s code, as the section on the policy file and the
  Flatpak functions records.

### Names and paths for Taildrop and Taildrive

- A file received, which its sender names: `ts_client_save_file_async`,
  `ts_client_delete_file_async`, `ts_client_transfer_finish`, `save_thread`, `delete_thread`,
  `place`, `open_temp`, `link_temp`, `rename_new`, `same_contents`, `sync_folder` and `on_account`
  (`account_error` at d8ee2ea) in `src/ui/client.c`, and `ts_taildrop_name_ok` and
  `ts_taildrop_file_path` in `src/core/taildrop.c`, with `append_escaped` until #84:
  `ts_taildrop_name_ok` proved at #71's code, in the section on Taildrop's names, the tar archive
  and the received files' notices, and unchanged since; `ts_taildrop_file_path` unresolved there,
  and changed since by #84, in the section on the window's code split, which replaced
  `append_escaped` with `put_escaped`, so that group 3's part C states its row again, which run 191
  proved at #95's 24fa096, below, as rows 562, 572 and 617, with the helpers #84 added for it as
  rows 584 to 586, 589 and 590, its clause that it gives NULL only when `malloc` does argued in
  words; the rest no run. To prove: a name that's empty, holds a `/`, or is `.` or `..` is refused;
  otherwise the file is written only in the folder chosen, as the name, or as `STEM (N).EXT` for an
  N from 2 to 999, never over another file nor through a link at that name, but where the file
  system can make neither a hard link nor a rename that refuses to replace one, where a file made
  between `rename_new`'s check and its `rename` may be replaced, and a file there already counts as
  this one only when it holds just what this one does; and the request's path is
  `TS_TAILDROP_FILES_PATH` and the name, each byte but RFC 3986's unreserved ones as `%XX`, never a
  `.` or `..` segment. The code as it is doesn't meet that last clause: `append_escaped` keeps `.`,
  and `delete_thread` refuses none of the names `save_thread` refuses, though
  `ts_taildrop_parse_waiting` lists no empty name and `append_escaped` writes a `/` as `%2F`, nor
  does `ts_taildrop_put_path` refuse a stable ID of `.` or `..`; the group's PR is to make it, and
  its run to prove it. It does: `ts_taildrop_name_ok` takes a name that's one path segment, not
  empty, `.` or `..` and holding no `/`; `ts_taildrop_file_path` and `ts_taildrop_put_path` give no
  path for a name, or a stable ID, that isn't one; and `delete_thread` refuses such a name, as
  `save_thread` does, before any request. At `main`'s 7837911 `client.c`'s functions here still have
  no run. The spec run at `main`'s 2efcd97 has since stated them, as rows 941, 942, 954 to 975, 990
  and 991 of `src/ui`'s spec, and what holds across them as rows 976 to 988 and 992, among them that
  a name that isn't one path segment makes no request and that a save writes only in the folder
  chosen. The run at #110's 0d14684 proved rows 941, 942, 954, 955 and 971, and, of a written model
  only, 974 to 976, 978 to 981, 983, 985, 986, 988, 991 and 992; it refuted 990 as worded, where
  the code is right; and the others it was asked for are unresolved as worded, as the section on the
  window client's file transfers, below, says.
- Which received files are saved without the user asking, and where: `ts_files_update`,
  `save_waiting`, `save_into`, `drop_automatic`, `start`, `start_next`, `add`, `on_saved`,
  `ts_files_save`, `ts_files_save_into`, `ts_files_delete`, `keep_receive_folder`,
  `ts_files_set_receive_folder`, `ts_files_set_auto_save`, `on_chosen_receive_folder`,
  `on_chosen_to_save`, `on_deleted`, `drop_waiting`, `current_profile`, `snapshot_account`,
  `ts_files_find_save`, `ts_files_new`, `ts_files_free`, `ts_files_cancel`, `transfer_free`,
  `on_delete_response`, which sends the delete the user confirms, `allowed`, Taildrop's policy check
  for each save, send and delete, and `hold`, `held_free` and `lists`, which keep the files not to
  save again, in `src/ui/files.c`, with the sends' `ts_files_send`, `ts_files_choose`,
  `on_chosen_to_send`, `ts_files_model_array`, `sending_to`, `on_sent` and `on_progress`: no run. To
  prove: a file is saved without asking only while saving files automatically is on, turning it off
  or freeing the files' state stopping any save not yet begun, only one `tailscaled` lists for the
  account current, into the receive folder set, once; a file is deleted only as the user asks or
  once it's saved; each transfer's answer and progress reach the transfer they're for, once, a
  transfer begun freed by its answer alone and one not begun when it's dropped, cancelled or the
  files' state is freed, and nothing reaches the files' state once `ts_files_free` has returned, a
  cancelled transfer's progress changing only its own counts; and files are sent only to the device
  the user picked them for. The code as it is meets the clause on the account current only as far as
  `account_error` in `client.c` reads it, just before `save_thread`'s and `delete_thread`'s
  requests: a switch made between that read and the request, by Tailspin or another program, goes
  unseen, so that a file of the same name waiting for the account switched to can be saved or
  deleted; and when the snapshot has no accounts, its read of them having failed, `current_profile`,
  `save_waiting` and `ts_files_update` in `files.c` give no account, `account_error` checks none,
  and a switch at any time after the files were listed goes unseen. A send keeps no account at all:
  `send_file_thread` in `client.c` sends to the device picked on whichever account is current when
  it goes. And a save or a delete names the file by its name alone, so that where another program
  removed it and a new file of that name came meanwhile, the new one is saved or deleted in its
  place. Group 1's PR is to close that window and refuse a save or a delete without an account, or,
  as a file's request names no account, to state what's left, and its run to prove it. It refuses a
  save, a delete and a send without an account, and checks the account, with `on_account`, in place
  of `account_error`, just before each request, a send on the account it was queued on, which
  `files.c`'s `add` keeps; without an account it reads none, and when `tailscaled` refuses to say
  which account it's on, it says that only root and Tailscale's operator can send and receive files,
  with `tailscaled`'s answer. What's left, as `docs/usage.md` says too: a switch between that check
  and the request goes unseen, and a file is named by its name alone. Of the functions above,
  `on_saved`, `count_done` and `transfer_free` of a finished transfer: free of undefined behaviour
  and leaks, proved at #81's code, under the conditions on their callers and the assumptions that
  section states, in the section on what holds across the window's code, with `on_saved` telling a
  failed automatic save without bringing the window up. `on_chosen_to_send` counted the files chosen
  in a `guint`, so that a choice of `G_MAXUINT` files wrapped its `n + 1` to 0 and it wrote through
  the NULL that `g_new0` returned, as `on_drop`'s count did before #81. As the owner decided for
  drops on card 800, [#102](https://github.com/horststaley/tailspin/pull/102) has it take the array
  from `ts_files_model_array`, which refuses a choice of `G_MAXUINT` files or more before allocating
  anything, its limit stated in `files.h`: nothing is sent and nothing shown, as for such a drop.
  The files test checks it with the limit set to 4 in the tests' build; no run has checked it yet.
- Which received files a notification tells of, `src/core/notices.c`: `ts_notices_told`,
  `ts_notices_find`, `ts_notices_account`, `index_of`, `listed`, `chosen` and `connectable`: proved
  at `main`'s code, in the section on Taildrop's names, the tar archive and the received files'
  notices, whose run proves: no undefined behaviour; `ts_notices_told` writes into `out` at most
  `after->n_files` indexes, each below it and each once; and the notices are those `notices.h`
  states.
- A file sent: `ts_taildrop_send_name`, with the static `decode_utf8`, `refused_char`, `is_space`,
  `ends_with`, `utf8_cut`, `trim_end`, `cut`, `equal_fold` and `windows_device`, and
  `ts_taildrop_put_path`, `ts_taildrop_can_send`, `ts_taildrop_target_from_int` and
  `ts_taildrop_target_reason` in `src/core/taildrop.c`; and `ts_client_send_file_async`,
  `send_file_thread` and `read_stream` in `src/ui/client.c`: `ts_taildrop_send_name`'s result,
  `ts_taildrop_can_send`, `ts_taildrop_target_from_int` and `ts_taildrop_target_reason` proved at
  #71's code, in the section on Taildrop's names, the tar archive and the received files' notices;
  `ts_taildrop_send_name`'s freedom from undefined behaviour and leaks, and `ts_taildrop_put_path`,
  unresolved there; `client.c`'s no run, but stated since, at `main`'s 2efcd97, as rows 948 to 953
  and 989 of `src/ui`'s spec, with rows 976 to 988, 992 and 993 on what holds across a transfer. Of
  them, the run at #110's 0d14684 proved `read_stream`'s, rows 948 and 949, and most of those across
  a transfer, of a written model only; `send_file_thread`'s and `ts_client_send_file_async`'s are
  unresolved as worded, as the section on the window client's file transfers, below, says. Since
  then #84 has changed `ts_taildrop_send_name` and `ts_taildrop_put_path`, so that group 3's part C
  states their rows again, which run 191 proved at #95's 24fa096, below, as rows 563 to 565, 572 and
  618, with the helpers #84 added for them as rows 584 to 588, 591 and 592, its clauses on when they
  give NULL argued in words; the static helpers and the other three are unchanged, and their results
  stand. To prove, what's left of: for any local name, no undefined behaviour and no leak; the name
  sent is valid UTF-8, holds no character `tailscaled` refuses but one Unicode hasn't assigned,
  which `taildrop.h` says stays, as Tailspin has no Unicode tables, and the receiver refuses, nor
  `?` for a Windows device, is at most the bytes that leave room for `.SENDER_ID.partial` within
  255, or 16 when the sender's ID leaves less, isn't empty, `.` or `..`, doesn't end in `.partial`
  or `.deleted`, and isn't a Windows device's for a Windows device; and the path escapes the stable
  ID and the name, with no `.` or `..` segment, as above.
- A folder sent, as a tar archive: all of `src/core/tar.c`, `ts_tar_open`, `ts_tar_size`,
  `ts_tar_read`, `ts_tar_failed` and `ts_tar_free` with their static helpers: `ts_tar_open`'s
  refusal of a folder name that isn't one segment proved at #71's code, in the section on Taildrop's
  names, the tar archive and the received files' notices, the rest unresolved there. Since then #84
  has moved the deciding out of the I/O and changed `ts_tar_open`, `ts_tar_read`, `walk`,
  `list_names`, `join`, `entry_head`, `put_name` and `decimal_digits`, so that group 3's part C
  states #71's rows on them again. Run 191, below, proved at #95's 24fa096 rows 566, 573, 576, 577,
  579, 593 to 605, 607, 608 and 612 to 616 on them and the helpers #84 added; and, as rows 619 to
  627 and 629 to 633, rows 567 to 571, 574, 575, 578, 583, 606 and 609 to 611, unresolved as worded,
  with the rules their contracts left out. The helpers #84 left as they were keep their results. To
  prove, what's left of: for any folder, no undefined behaviour and no leak; every header's fields
  within their bytes and its checksum right, a name too long for one given in a PAX record; every
  entry's name relative, with no leading `/`, under the folder's own, with no `..` segment; and
  `ts_tar_read` gives exactly `ts_tar_size` bytes, or says which file failed. The code as it is
  doesn't meet the clause on relative names for the root folder: `send_file_thread` in
  `src/ui/client.c` gives `ts_tar_open` the folder's basename, which GLib gives as `/` for `/`, so
  that the entries are `//`, `//etc` and the like; group 1's PR is to make every name relative, and
  its run to prove it. It does: `ts_tar_open` refuses a name that's empty, `.` or `..`, or holds a
  `/`, with `EINVAL`, and `send_file_thread` names the root folder `_`, as `ts_taildrop_send_name`
  makes a `/`. Spec run 46 found two more gaps in `main`'s code, which its counterexamples refute: a
  name `readdir` gives twice, while the folder changes, could make a link entry with entries under
  it, and a read that ran out of memory skipped an entry. The PR fixes both: `list_names` keeps each
  name once, and a read that runs out of memory, or can't open, `fstat` or read a file, fails, and
  so does every read of 1 byte or more after it. Closed since, for CDT-95, in group 1's area: a
  folder under the one chosen that a program swapped for a symbolic link while Tailspin listed or
  read it could bring in files from outside. `walk` checked each name with `lstat`, then listed a
  folder with `opendir`, which follows a link put in its place meanwhile; and `walk` and
  `ts_tar_read` opened each file by its whole path, `O_NOFOLLOW` guarding only the last part. Now
  `ts_tar_open` opens the folder chosen once, which may itself be a link, and keeps it open; every
  folder under it is opened from there one segment at a time with `openat`, `O_NOFOLLOW` and
  `O_DIRECTORY`, a folder on the way with Linux's `O_PATH`, which needs only search permission, as
  a path's lookup did, so that `tar.c` now defines `_GNU_SOURCE`; listed with `fdopendir`; and its
  entries checked with `fstatat`, `readlinkat` and `openat`, in the listing and in each file's
  reading alike. A folder found swapped for a link fails the send, `ELOOP`, as a file swapped for
  one does, and is named; any other error names what it did before; an entry's path here of
  `PATH_MAX` bytes or more still fails it, `ENAMETOOLONG`, as `lstat` did; and at most 3 descriptors
  are open at once, however deep the folder. So rows 566 to 571, 574, 575, 578, 583, 619 to 627 and
  629 of `src/core`'s spec, on `ts_tar_open`, `ts_tar_read`, `ts_tar_free`, `walk` and `list_names`,
  and their results above, are of the code before CDT-95; the rows on the plain helpers and on
  `entry_head`, `put_name`, `decimal_digits` and `join`, which it left as they were, still are of
  the code. Run 213, at #101's ce5fcfa, whose `tar.c` is `main`'s, in group 3's part F, below,
  proved those rows again for that code, restated, with the functions #98 added and the rows on the
  struct's new layout but rows 660 and 661, which rows 667 and 668 replace. It also proved, in row
  703's Lean part, that every entry's name, link target and bytes come from folders reached from the
  folder chosen, each opened without following a link. Open: the system-call premises those results
  rest on, published in words only; and, argued in words, that the record of calls agrees with the
  real file system and that a folder still a link when next opened makes `walk`, or a read, fail
  with `ELOOP`.
- Taildrive's names and requests, all of `src/core/drive.c`: proved at `main`'s code, in the section
  on Taildrive's shares, with `ts_strbuf_append_json_string`, which escapes the JSON strings of
  every request Tailspin builds. `on_open_shared_folders_action`, `on_shared_folders_mounted` and
  `on_shared_folders_launched` in `src/ui/window.c`, which mount and open the address
  `ts_drive_folder_uri` gives, and `show_shared_folders` and `on_shared_folders_shown`, which ask
  the file manager to show it: no run, under what Tailspin launches, below, but for the first two's
  freedom from undefined behaviour and leaks, and what they do with the access and the mount's
  result, proved at #81's code, in the section on the window's actions without a target. Run 152, at
  #87's ee3458b, whose code for these five is `main`'s, has proved them with what Tailspin launches,
  below, as rows 414, 514, 680, 686 and 689 to 691, in group 6's section below.

Group 3's part C, in [#95](https://github.com/horststaley/tailspin/pull/95): spec run 190, at
`main`'s bb7528f, stated rows 562 to 616 of `src/core`'s spec for `tar.c` and `taildrop.c` as #84
split them, in the section on the window's code split, and for `ts_taildrop_parse_waiting`,
`ts_waiting_files_free` and `ts_taildrop_access_denied`, in the section on replies from
`tailscaled`. All are unresolved till the PR's proof run: 39 as Lean, 14 mixed and 2 as prose. Rows
562 to 579 and 583 state again #71's rows on the functions #84 changed: 84 to 87, 91 to 96, 101, in
two parts, 104, 105, 108, 126, 127, 130 and 133. Rows 584 to 616 are the 33 static functions #84
added, each its own row, and rows 580 to 582 the parser's, with its edge cases. #71's rows on the
functions #84 left as they were, 83, 88 to 90, 113 to 125, 129, 131, 132 and 134 to 138, are
premises, not stated again; rows 106 and 128, whose functions #84 removed, are dropped. The mixed
rows give in words what the run's formal statements can't express: values of `errno`, what `lstat`
and `readdir` reported, open descriptors, and that a call gives NULL only when `malloc` does. These
are the clauses #71's runs left unresolved.

The spec file records the run's rows with three corrections, each noted under its row. Rows 562 to
564, 568 to 572 and 583 gave their old rows' results as proved by #71's runs, and rows 569 and 570
named cced063 as where the spec run refuted the old rows; as the section on Taildrop's names, the
tar archive and the received files' notices records, each old row was unresolved, proved but for the
clauses above, and the refutations were at 6728ff7. loopd's copy of the run's text masked the paths
in rows 562, 563 and 587 to 590, which are `/localapi/v0/files/` and `/localapi/v0/file-put/`, as
the code has them. And row 574 says less than row 105, which it calls as worded but for the length:
that `*where` may be set to a copy of a path, where row 105 says a copy of the path that couldn't be
read. The proof run is asked for row 105's words.

The rows rest on the request's rules. A non-NULL pointer passed with a length of 0 still points
into, or one past the end of, a live object. "Memory allowing" means that where a row's condition
holds, a call may still give false, but only when an allocation during it returned NULL; and "only
when memory runs out" that every path to such a result has one, besides the length checks some rows
name. `json.c`'s and `fields.c`'s contracts, as #48's run proved them, and #71's rows on unchanged
functions are premises. The C library's calls may fail, setting `errno`; `readdir`'s names are
non-empty, hold no `/` and are at most 255 bytes, and it may give a name twice; `stat` and `lstat`
succeed only for paths shorter than 4096 bytes; and the model keeps the set of open descriptors. An
entry's path in the archive and its link's target together are shorter than 8 GiB less 64 bytes, and
no object is larger than `PTRDIFF_MAX` bytes. No row says a call returns. The run asked no questions
and read no defect at bb7528f.

Run 191, at #95's 24fa096, took rows 562 to 616, as the PR's spec file records under "Proof run
191": of the 72 properties in its scope, those 55 and 17 rows it added, 617 to 633, 58 proved and 14
unresolved, none refuted. loopd's count, 180 of 347 proved, 1 refuted and 166 unresolved, takes in
the module's older entries, the refuted one row 460's first wording, from run 179. `tar.c` and
`taildrop.c` are as they were at `main`'s bb7528f, and the run found no defect in either. Of rows
562 to 616, 41 are proved: 33 with every clause machine-checked against a published contract, and
rows 562 to 564, 572, 573, 579, 580 and 616 mixed. Rows 562 to 564, 572, 573, 579 and 580 have
clauses argued in words from the code. Those are, in rows 562 to 564, 573 and 579, that the call
gives NULL only when `malloc` does or, but in row 573, a length doesn't fit, the length half
machine-checked for rows 562 and 563, as rows 617 and 618, and in row 564 that it allocates nothing
when the name's length is above `SIZE_MAX` - 3; in row 572, the step from its cases to the C calls,
through rows 562 to 565, and the reading of "names of 255 bytes and more" as its length cases; and
in row 580, that the parser is false for a text it takes only when an allocation failed. Rows 579,
580 and 616 each have a clause checked by a result the run didn't publish; row 616 has no clause
argued in words. For row 579, under an added assumption that no `malloc` fails, it's that `join`
gives NULL exactly when the joined length doesn't fit a `size_t`. For row 580, under an added
assumption that the parser's own `calloc` gives NULL only when memory ran out, as C11 allows, it's
that `ts_taildrop_parse_waiting` is false for a text it takes only when an allocation failed. And
for row 616, it's that `failed_read` sets `errno` to the archive's error, `errno` being the calling
thread's, as glibc has it; the run's summary counts that row as machine-checked throughout, its
entry as mixed. Row 582 is proved of the published models of rows 580 and 581. On the C calls it
follows through row 580, and through row 628, below, which covers each of its cases on
`ts_taildrop_access_denied`.

The other 14 stay unresolved as worded, each for a gap in its published contract, not in the code:
each leaves out rules of the request's that the code relies on. The run restated each with only
those added, and proved it. Rows 567 to 571, the archive's, and 583, whose cases rest on them, leave
out rule 5's facts on the C library. A failing `stat`, `lstat`, `fstat`, `read` or `readlink` sets
`errno` to a positive value; `stat` and `lstat` succeed only for paths shorter than 4096 bytes;
`readlink` returns -1 or a count no larger than its buffer and writes no NUL; `read` leaves the rest
of its buffer as it was; `qsort` sorts; and `readdir`'s names are in `d_name`, a `char[256]`, not
empty, with no `/` and at most 255 bytes. These rows also take rule 6 in two places their contract
doesn't, for `ts_tar_open`'s size and for `ts_tar_read`: beyond it, `head_len`'s sums could wrap,
with about 2^64 bytes of names. Rows 619 to 623 and 629 restate them. Row 574, `walk`'s, leaves out
five of those facts, and row 575, the long names', those of row 567 but rule 6; rows 625 and 626
restate them, and row 624 gives row 105's words for what `walk` sets `*where` to, as the request
asked. Row 578, `list_names`', leaves out that `readdir`'s name is in `d_name`, and row 627 restates
it. Rows 581, 606, 609, 610 and 611 leave out rule 1, that a non-NULL pointer given with a length of
0 points into, or one past the end of, a live object. `ts_taildrop_access_denied` compares `body`
with NULL for a 403 with a `len` of 0; `put_joined`, `copy_head` and `put_zeros` give their pointers
to `memcpy` or `memset` with a count that may be 0; and `next_step` compares `head` with NULL when
`head_len` may be 0. Rows 628 and 630 to 633 restate them, row 633 with one premise the request
didn't name: when `*left` is 0, `buf`'s bytes hold `char` values or are indeterminate, as every
`char` object's do.

The rows the run added keep apart, row by row, what's machine-checked and what's argued in words.
Argued in words: for rows 619 to 623 and 629, which descriptors are open and when, `errno`'s values,
that an entry's `struct stat` is `lstat`'s, or `stat`'s for the chosen folder, that a name's
segments are names `readdir` gave, and which causes end the archive early or give -1; for row 629,
besides, that an empty folder lists nothing else, that `walk` never follows a link and that `_` is
the caller's name for the root folder; for row 624, that the call that failed on an entry's path was
its `lstat`, `open` or `readlink`; and for row 626, that `tar.c` has no `snprintf` call, copying
names with `memcpy`, `strdup` and `strndup`. Row 627 rests on a theorem the run didn't publish, and
rows 621 and 626 have their name clauses without rule 6 from another the run didn't publish, on
`ts_tar_open`. Row 620 takes the run's words for row 568, which leave out that the `path` record
obeys row 94's name rules. Every call in Tailspin meets rule 1 where rows 628 and 630 to 633 need
it. `ts_window_report_failure` in `src/ui/window.c` and `on_saved` in `src/ui/files.c` pass a
response's body before the transfer that holds it is freed, NULL or a block `malloc` gave, with at
least a NUL. `join`, `put_joined`'s only caller, passes strings and a block `malloc` gave.
`ts_tar_read` keeps `head` NULL or a block `entry_head` gave, of `head_len` bytes, at least 512; it
calls `copy_head` only while `head_off` is below `head_len`, and `put_zeros` only with `*left` above
0, and gives both `buf + done` and `n - done`, with `done` below `n`, in the buffer `send_body` in
`src/core/localapi.c` allocated. `taildrop.h` said a character Unicode hasn't assigned stays in a
sent name, but `refused_char` takes U+2065, which it hasn't, with the format characters U+2060 to
U+206F around it, so that it becomes `_`; row 565 allows either, and ff5d6d8, a comment only, has
`taildrop.h` say so. No row says a call returns. The results are for x86-64 Linux with strict
aliasing, C11, `_POSIX_C_SOURCE=200809L` and `_FILE_OFFSET_BITS=64`, and rest on Aristotle's model
of C and its library.

Group 3's part F, in [#101](https://github.com/horststaley/tailspin/pull/101): spec run 209, at
`main`'s 9d694e1, stated rows 648 to 686 of `src/core`'s spec for `tar.c` and `tar.h` as #98 changed
them for CDT-95, none with a result before the PR's proof run. Rows 648 to 658 and 669 state again,
for that code, rows 566 to 571, 574, 575, 578, 583, 619 to 627 and 629, on `ts_tar_open`,
`ts_tar_read`, `ts_tar_free`, `walk` and `list_names`, with `fstatat`, `openat` and `readlinkat` for
`lstat`, `open` and `readlink`, and the folder chosen's descriptor, `root_fd`, held for the
archive's life; rows 659 to 668 state rows 134, 609, 610, 612 to 616, 631 and 632 again for
`struct ts_tar`'s new layout; rows 670 to 682 are the 13 functions #98 added; and rows 683 to 686
are CDT-95's property and its limits: that every entry's name, link target and bytes are taken from
folders reached from the folder chosen, each opened from the one before it without following a link
(683); why no segment of a name leads out (684); what that doesn't claim, that a folder swapped for
a link is found, or is still in the folder chosen when it's listed or read, or that the archive is
one moment's state of the folder, or that the first entry's header, from `stat` of the path, is of
`root_fd`'s folder (685); and the premises on Linux's system calls it rests on (686). #101 changes
no code.

Run 213, at #101's ce5fcfa, took rows 648 to 686, as the PR's spec file records under "Proof run
213": of the 39 as first worded, 18 proved, 1 refuted and 20 unresolved, as the run's entries give
them, its summary saying 19 proved and 19 unresolved; and the 18 statements it restated beside them,
rows 687 to 704, all proved. loopd's count, 230 of 471 proved, 2 refuted and 239 unresolved, takes
in the module's older entries, the other refuted one row 460's first wording, from run 179. `tar.c`
and `tar.h` are as they were at `main`'s 9d694e1. Proved as worded: rows 659 and 662 to 668, at the
new layout, so that rows 134, 612 to 616, 631 and 632 are no longer premises; rows 670 to 676, 680
and 682, of #98's functions; and row 684, of paths, linked to the code through rows 671 to 673 and
the restated rows. Row 666's clause that `failed_read` sets `errno` to the archive's error is in
words; the run says it also checked that clause, but only privately. Row 648's part (i), the
refusal, and row 657's part on flags and paths are proved as worded too, the rows as a whole not.
Rows 660 and 661, which rows 667 and 668 replace, weren't attempted, as asked; row 685 is prose, and
no result claims what it leaves out; and row 686 holds the premises. Every proved result, the run
says, was rebuilt in one full build of all its proofs, with no step left unproved and no assumption
but those it lists. The run found no bug in `tar.c`.

Row 678, `open_folder`, is refuted as first worded, on an input no caller gives: with a NUL byte
inside the `len` bytes it is given, it opens the name up to the NUL, as a program the run built on
unchanged `tar.c` shows. Restated with the condition that those bytes hold no NUL, as row 700, at
the thread's answer to the run's question, which the run's text calls the user's, it is proved; and
the restated `open_listed` and `open_file`, rows 701 and 702, show that the condition holds at their
calls without asking it of their callers: one passes `strlen` bytes of a string and the other a
prefix of them. The rows built on rows 701 and 702 rest on row 700.

Rows 648 to 656, 658, 669, 679, 681 and 683, unresolved as worded, need what the system calls
return, which their published statements leave out but for the calls' structural premise, and rows
654, 658 and 683 need the bound of 255 bytes on a name too. Each is restated with the call premises
as a named hypothesis and names of one segment, and proved. Row 657, the edge cases, is restated and
proved in Lean but for its cases 2 and 5, that a folder still a link when next opened makes `walk`,
or a read, fail with `ELOOP`, which rest on what `openat` does on a link and stay in words. Row 677,
`folder_entry`, is restated to have its source point at a readable byte even for a length of 0, as
`memcmp` needs, which both callers meet, passing the start of an entry's source; and row 135,
`failed_at`, with the copy its words give and its Lean left out, as row 704. The public functions'
bundle, rows 687 to 692 and 698, assumes no function of `tar.c`'s: every one they call is proved, at
the new layout or restated. Its Lean is the first wording's but for the call premises,
`list_names`'s error stated as positive, as in row 695, and names of one segment, so what row 649
kept in words stays in words: at most 3 descriptors open at once, the archive holding none but
`root_fd` and its current file's between calls, and `errno`'s value after a failed call.

Row 703, CDT-95's property restated, is proved in its Lean part: the bundle, every archive state it
hands back meeting the property for names of one segment, and the property's last sentence over a
changing file system, each step derived in Lean from the contract it names, rows 700 to 702, 693 and
695 and the bundle's. Argued in words, and not checked: that the record of the calls agrees with the
real file system, as Linux's manual pages have the calls behave; which folder the path named when
`ts_tar_open` opened it, the folder chosen being `root_fd`'s; and that `errno` holds the failing
call's own error.

The limit that matters most is this. In the published Lean the system-call premises are a parameter
whose content isn't published: what it says is in words only, in row 686's list and each row's text,
so which premises a proof used, the no-link result's among them, can't be checked from the published
statements. That the premises can all hold together was checked with one model of a changing folder
tree and of the calls that meets them all at once; it holds no memory but `errno`, reads no strings,
simplifies some records, never calls `qsort`'s comparison and isn't checked against the real kernel
or C library. Part A's premises, the rows on the functions #98 left as they were, aren't proved
again. The run notes two slips in published docstrings that change no statement: that `poll` only
reads its `pollfd`, whose `revents` it writes too; and that case 1 of the edge cases says "every
entry" for every entry but the first, the folder itself, as row 657's words do, which row 657's note
corrects. No row says a call returns. The results are for x86-64 Linux with strict aliasing, C11
with the Makefile's flags and `_GNU_SOURCE`, and rest on Aristotle's model of C, its library and the
system calls.

### What Tailspin does with what it read

- What Tailspin launches from what it read, in `src/ui/window.c`: the login page, whose URL comes
  from the control server through `tailscaled`, through `check_login`, `open_login_page` and
  `open_web_page`, with `on_uri_launched`, which tells if it failed; the admin console, through
  `on_admin_console_action`; Taildrive's shares, through `on_open_shared_folders_action`,
  `on_shared_folders_mounted`, `show_shared_folders` and `on_shared_folders_shown`, the last two
  over D-Bus to the file manager's `ShowFolders`; and a terminal over SSH to a device, through
  `ssh_host_for`, `ts_window_open_ssh`, `find_program`, `start_terminal` and
  `ts_window_copy_ssh_command`, whose host, user and command line `src/core/ssh.c` gives, proved at
  `main`'s code: no run at `main`'s d8ee2ea. To prove: only an `http://` or `https://` URL reaches
  `gtk_uri_launcher_new`; only the address `ts_drive_folder_uri` gives is opened or shown; and the
  command started is exactly `ts_ssh_command`'s, its first word an absolute path, with no shell and
  no search of `PATH`, and the command copied exactly `ts_ssh_command_text`'s. Spec run 126 stated
  these as rows 678 to 696 of `src/ui`'s spec, with the five rows it restated for `main`'s code,
  408, 414, 508, 510 and 514, and run 152, at #87's ee3458b, whose code for these fourteen functions
  and `on_shared_folders_launched` is `main`'s, proved them, as group 6's part C2 records, with its
  limits: `check_login`'s row that it opens the page once doesn't cover writes through a cast or an
  offset, and its condition that `apply_snapshot` gives it a snapshot isn't proved there.
- Proved at `main`'s code: the sidebar's rows and groups, `src/core/sidebar.c` but for
  `ts_section_title`, which takes no outside input, and the one case of `ts_sidebar_group_rows`
  below, and `ts_pins_rank` in `src/core/pins.c`, in the sections on devices by person and on pins
  and the sidebar; `src/core/suggest.c` but for `ts_suggestion_parse`; each device's traffic, as
  `src/core/traffic.c` samples it; `ts_peer_path`, with `lasted`, in `src/core/watch.c`;
  `ts_relay_cause_of`, with `regions_v4`, in `src/core/relay.c`; `src/core/netrules.c`;
  `ts_prefix_contains` and `ts_prefixes_cover` in `src/core/prefix.c`; the sizes, rates and times
  of `src/core/format.c`; and the host, user and
  command lines of `src/core/ssh.c`, with `ts_ssh_command_free`, in the section on opening a
  terminal over SSH, and `ts_terminal_find`, which picks the terminal Tailspin starts, and
  `ts_terminals_missing`, which says what to install, in the narrower forms CDT-75 asked for, in the
  same section; and `ts_time_parse_rfc3339`, with its helpers, which reads `tailscaled`'s times, in
  the section on fields when memory runs out; and `ts_strbuf_init`, `ts_strbuf_append`,
  `ts_strbuf_append_str`, `ts_strbuf_append_json_string` and `ts_strbuf_finish`, with `reserve`, in
  `src/core/strbuf.c`, which build the text of the requests and the messages, their contracts proved
  as those of functions `drive.c` calls, in the section on Taildrive's shares, `strbuf.c` reading
  the same since Tailspin's first commit. #87 has since changed `ts_sidebar_build`,
  `ts_sidebar_groups` and `name_shared` and added `first_with_id`: run 118, at #87's fa267d7, whose
  `sidebar.c` is `main`'s but for a comment, proved them as rows 285 to 317 of `src/core`'s spec,
  which replace `main`'s nine rows on them, as group 6's section below records. #87 also changed the
  traffic's texts, which an entry below names.
- `ts_sidebar_group_rows` in `src/core/sidebar.c` with no rows: proved by run 118, at #87's
  fa267d7, as row 81, below, as spec run 114 restated it, saying more: for a `row_groups` that
  points to no `size_t` it can write, such as one past an array's end, no undefined behaviour,
  nothing written and none of `status`, `groups` and `rows` read. #60's run had left that case
  unresolved, in the section on devices by person. Run 163's move of the Lean project left the row
  out of its build; it stands on run 118's result, as the owner chose for such rows.
- `ts_strbuf_free` in `src/core/strbuf.c`: proved by run 118, at #87's fa267d7, as rows 276 and
  277, below: it frees what the buffer holds, once, and leaves it as `ts_strbuf_init` does.
- `ts_relay_describe` in `src/core/relay.c`, which gives each reason a connection is relayed its
  texts: proved at #41's 7652e90, in the section on why a connection is relayed, on code that has
  changed since: [#51](https://github.com/horststaley/tailspin/pull/51) has marked its texts for
  translation and [#56](https://github.com/horststaley/tailspin/pull/56) has reworded three of its
  explanations. To prove: #41's rows on it again, at `main`'s code, the five explanations differing
  from each other. Run 118, at #87's fa267d7, whose `relay.c` is `main`'s, proved them as rows 295
  to 297 of `src/core`'s spec, the texts and their five explanations differing in prose, as they
  rest on how the program's start fills a static table, in group 6's section below.
- `ts_pins_account` and `ts_pins_listed` in `src/core/pins.c`, which make the settings file's key
  for an account from `tailscaled`'s user ID, tailnet and control server, and say which pins are
  still listed, so that the others are dropped from the file: no run at `main`'s d8ee2ea. To prove:
  no undefined behaviour and no leak; two accounts get the same key exactly when their user IDs and
  tailnets are
  the same and their control servers are too, as `pins.h` takes them, Tailscale's own servers, or
  none, counting as one and a slash at a URL's end ignored; and a pin counts as listed exactly when
  the status lists its ID, as this device's, a peer's or one of Mullvad's nodes', or the services
  list it, or, with no services list, when it's a service's name, as `pins.h` says. The code as it
  is doesn't meet the clause on keys for accounts that differ: `ts_pins_account` joins the three
  with spaces, so user ID 1 on tailnet `a https://b` with Tailscale's server gets the key of user ID
  1 on tailnet `a` with the server `https://b`. Group 6's PR's 9914b30 makes the key unambiguous as
  the owner chose on card 1137: each space in the tailnet's name and the URL is written `%20`, and
  each `%` is written `%25`. A key whose parts hold neither, as every Tailscale tailnet's and an
  ordinary URL's do, stays as it was, so no pins move; an account whose tailnet or URL holds one
  gets a new key, and its pins under the old one are left unread. A test fails without it. Spec run
  120 found that this still gave user 1001 on tailnet `https://b` with Tailscale's server the key of
  user 1001 with no tailnet's name and the server `https://b`. The owner chose on card 1186 to leave
  the tailnet's part empty, with its space, when it has no name and the server isn't Tailscale's:
  `1001  https://b`, in c016b33, with a test that fails without it. Accounts with no tailnet's name
  on a server other than Tailscale's, whose URL isn't empty once one `/` is dropped from its end,
  get a new key, and lose the pins saved under the old one. The key drops exactly one `/` from a
  URL's end, as `is_tailscale_control` does in deciding which server is Tailscale's own, so that
  `https://login.tailscale.com//` isn't Tailscale's own and `https://h/` and `https://h//` are two
  servers with two keys; the owner chose on card 1188 to keep this, a limit. Review round 1 of group
  6's PR found that a new key could still be the old key of another account: user 1001 on tailnet
  `a b` with the server `https://h` got `1001 a%20b https://h`, the key user 1001 on tailnet `a%20b`
  had before, and so would read that account's pins. Each new key, one with a space or `%` in its
  tailnet's name or URL, or with the tailnet's part left empty, now starts with `%`, as no key
  written before does, since those start with the user ID's digits; every other key stays as it was,
  byte for byte, with tests that fail without it. So what two accounts saved under the key they
  shared stays with the one whose key is unchanged, as user 1001 on tailnet `a` with the server
  `https://b` keeps what was pinned under `1001 a https://b` by either, and the other starts again;
  the key is shared no longer. When both keys change, as for a tailnet `a https://h/%20` on
  Tailscale's server and a tailnet `a` on the server `https://h/%20`, both start again. Its run is
  to prove the key unambiguous. Run 125, at #87's 75db70a, proved rows 329 to 338 and 432 of
  `src/core`'s spec; once review round 1 had changed the key, run 163, at 7edf478, whose `pins.c` is
  `main`'s, proved rows 329 to 331, 338 and 432 again, 330 that the key is unambiguous, and rows 332
  to 337 stand, their functions unchanged, in group 6's section below.
- Mullvad's countries and cities, `ts_mullvad_build` and `ts_mullvad_clear` in `src/core/mullvad.c`,
  with `first_set`, `compare_names`, `compare_preference`, `same_country`, `same_city`,
  `compare_entries` and `node_in_use`: no run at `main`'s d8ee2ea. To prove: `compare_entries`
  orders the entries consistently, as `qsort` needs; there are at most as many countries and cities
  as Mullvad's nodes,
  each one's first city or node and count within them; the node in use marked in its city and
  country; and nothing left allocated when it fails. Run 125, at #87's 75db70a, proved them as rows
  371 to 389 of `src/core`'s spec; once review round 4 had `ts_mullvad_build` list only the first
  node with each stable ID, run 163, at 7edf478, whose `mullvad.c` is `main`'s, proved rows 372, 373
  and 389 again, 372 and 389 in prose, on the assumption that `qsort` leaves the array sorted by the
  comparison's order, and the others stand, their functions unchanged, 374 and 375 resting on 373
  alone, in group 6's section below.
- The text of a device's traffic, `ts_traffic_describe`, `ts_traffic_format_scale`,
  `ts_traffic_scale` and `ts_traffic_free` in `src/core/traffic.c`, with `whole_bytes` and
  `span_text`: no run at `main`'s d8ee2ea. To prove: no undefined behaviour for any counters, and a
  NUL-terminated, valid UTF-8 string within each buffer, as the rows on sizes, rates and times put
  it. The code as
  it is doesn't meet that where `snprintf` fails, for a text longer than `INT_MAX` bytes:
  `ts_traffic_format_scale`, `span_text` and `ts_traffic_describe` call `ts_format_trim` on what it
  left, and `ts_traffic_describe` formats `span` into its text, without checking, as `format.c`'s
  `finish` does; and nor does `ts_peer_describe_connection` in `src/core/status.c`, above. Group 6's
  PR's 3baa1ca checks it in each, writing `""` where `snprintf` failed, with a test that fails
  without it; its run is to prove it. Spec run 112 found that `ts_traffic_scale` stops at 1e18,
  1 EB/s, the largest unit its labels have, so that a peak over it, infinity too, gets 1e18, and one
  that isn't a number gets 1000, though `traffic.h` said the scale was at or over the peak. The owner
  chose on card 1140 to state the code and correct the comment, which group 6's PR does: a
  correction that says less, for peaks over 1e18 and those that aren't numbers. The rows assume, as
  the owner's choice has it, that every translation `gettext` and `ngettext` give is valid UTF-8,
  as `translations.c` binds the text domain's codeset to UTF-8, and that a message used as a
  format with no conversions has none in its translation, and, as the thread answered spec run
  112's follow-up, that no translation puts a precision on a `%s`, which `msgfmt` doesn't check
  and which could cut a character in two; and `span_text`'s rows ask its caller for
  a start before the end, as `ts_traffic_describe` alone calls it, only then. Run 118, at #87's
  fa267d7, whose `traffic.c` and `status.c`'s `ts_peer_describe_connection` are `main`'s, proved
  them as rows 261 to 275 of `src/core`'s spec, with rows 252 and 253 on
  `ts_peer_describe_connection`, in group 6's section below. Of their rows, the results of
  `ts_peer_describe_connection`, `span_text` and `ts_traffic_describe`, and both of
  `ts_traffic_free`'s, are mixed, and both of `ts_traffic_format_scale`'s are prose.
- `ts_watch_start`, `ts_watch_pause`, `ts_watch_read` and `ts_watch_due` in `src/core/watch.c`,
  with `lasts_at`: proved at #73's cbfda2a, in the section on devices watched.
- `ts_watch_shows`, `ts_watch_find` and `ts_watch_listed` in `src/core/watch.c`, and
  `ts_relay_address_varies` in `src/core/relay.c`: no run at `main`'s d8ee2ea. To prove: no
  undefined behaviour, and the results their headers state. Run 118, at #87's fa267d7, whose
  `watch.c` and `relay.c` are `main`'s, proved them as rows 278 to 283, 298 and 299 of `src/core`'s
  spec, in group 6's section below.
- The commands and labels made from names `tailscaled` gives: `ts_shell_word`,
  `ts_operator_command`, `ts_add_account_command`, `ts_menu_escape`, `ts_account_title` and
  `ts_account_label` in `src/ui/accounts.c`: no run at `main`'s d8ee2ea. To prove: a POSIX shell
  reads `ts_shell_word`'s text back as exactly the word it was given; the commands are those words;
  and `ts_menu_escape`'s
  text shows as the text it was given, with no mnemonic. And the tray's tooltip and menu, from the
  tailnet's, the exit node's and this device's names and addresses `tailscaled` gives: `running`,
  `exit_node_name`, `connected_text`, `ts_tray_status_icon`, `ts_tray_status_text`,
  `ts_tray_state_text`, `ts_tray_device_address` and `ts_tray_device_label` in
  `src/ui/tray-status.c`: no run at `main`'s d8ee2ea. To prove: no undefined behaviour for any
  snapshot, NULL among them; the texts and the address `tray-status.h` states; and the label's name
  and address, put
  through `ts_menu_escape`, shown as they are, with no mnemonic but its own. Run 152, at #87's
  ee3458b, proved both files' functions as rows 630 to 635, 637 to 640, 647 to 652, 655 to 662 and
  674 of `src/ui`'s spec, each against a published Lean statement; once review round 4 had
  `exit_node_name` name the device `ts_status_find_peer` gives, run 165, at 7edf478, proved rows
  639, 656, 657 and 659 again; `main` has both runs' code for these functions, as group 6's section
  below records.
- `tailscaled`'s prefs as Tailspin reads them: `ts_prefs_uses_exit_node`,
  `ts_prefs_uses_auto_exit_node`, `ts_prefs_can_toggle_exit_node`, `ts_prefs_advertises_exit_node`,
  `ts_prefs_remembers_auto_exit_node`, `ts_prefs_hold_login`, `ts_prefs_uses_control_url`,
  `ts_route_is_exit`, `has_route` and `is_bad_via` in `src/core/prefs.c`: `ts_prefs_uses_exit_node`,
  `ts_prefs_can_toggle_exit_node` and `ts_prefs_remembers_auto_exit_node` proved at `main`'s code,
  in the section on the recommended exit node; the others no run at `main`'s d8ee2ea, though the
  proof of `ts_netrule_decide`, in the section on exit node by network, states its result through
  `ts_prefs_uses_auto_exit_node`. To prove: no undefined behaviour for any prefs `ts_prefs_parse`
  gives, and the results `prefs.h` states. Run 125, at #87's 75db70a, whose `prefs.c` is `main`'s,
  proved them as rows 340 to 349, 368, 370, 417 and 418 of `src/core`'s spec, row 370,
  `ts_prefs_uses_control_url`'s result, in prose, in group 6's section below.
- The routes the prefs list, which `ts_prefs_check_route` reads with `ts_prefix_parse`, trimming the
  text with `is_space` in `src/core/prefs.c`, and `ts_prefix_format`, `ts_prefix_mask` and
  `ts_prefix_is_masked` in `src/core/prefix.c`, with their static helpers; and `edit_routes`,
  `ts_prefs_edit_add_route`, `ts_prefs_edit_remove_route`, `ts_prefs_edit_advertise_exit_node` and
  `completes_family` in `src/core/prefs.c`: no run at `main`'s d8ee2ea. To prove: `ts_prefix_parse`
  takes exactly an IPv4 or IPv6 prefix in CIDR form, writing only its result; `ts_prefix_format`
  writes within the
  buffer `prefix.h` names; `ts_prefs_check_route` gives the route, masked, or the problem `prefs.h`
  names for it; and each edit lists exactly the routes it keeps and adds, each a JSON string. Run
  125, at #87's 75db70a, whose `prefs.c` and `prefix.c` are `main`'s, proved them as rows 390 to 430
  of `src/core`'s spec, in group 6's section below.

#87 was rebased onto `main`'s da5aea7, Tailspin 0.3.2, which changed no C file, then onto 122a230,
which added [#90](https://github.com/horststaley/tailspin/pull/90)'s fixes to `src/core/localapi.c`,
a file #87 doesn't change. The fixes are named here by their commits since: 3baa1ca, 9914b30,
db35192, 5870e4b, 1d80fa9, 4560d37, 67cb1aa, c016b33 and 2a61e64. On da5aea7 they were cd756a5,
b7959b1, 02e45e5, d4e3c20, 4c94440, 626a2f5, 0ac0c91, dd780c6 and fe72d90; before it, the first
eight were 90e3f1a, 2f17e8c, 8c756c9, e9a6112, 755ff19, 90b7c27, 9e14242 and b07408c, as the spec
files name 8c756c9 still. Each run is named by the head it ran at, before the rebases.

Group 6's part A, in [#87](https://github.com/horststaley/tailspin/pull/87): spec run 112 stated
rows 244 to 284 of `src/core`'s spec, for `status.c`, `traffic.c`, `strbuf.c` and `watch.c`, and
spec run 114 rows 285 to 316, for `sidebar.c` and `relay.c`, restating row 81, as the entries
above say. One proof run covered both, as the dispatcher chose. Run 118, at #87's fa267d7, proved
every one of these rows and refuted none: rows 244 to 316 and row 81, with no change to the code.
Against `src/core`'s whole spec it counts 304 held, none failed and 12 unresolved; in its project,
316 of 328 properties proved.
The proofs say what holds when a call returns, not that it returns. Each row's kind:
- proved against a published Lean statement alone: every row not named below;
- mixed, a Lean statement with a prose part, also machine-checked, for what the contract language
  can't say: `ts_peer_describe_connection`, `span_text` and `ts_traffic_describe`, for the exact
  text written or `""` when `snprintf` fails; `ts_traffic_describe` and `ts_status_debug_line`, for
  NULL only when memory runs out; `ts_traffic_free` and its safety row, for the shape of a history
  it frees; row 81, `regions_v4` and `ts_relay_address_varies`'s safety row, for any pointer with a
  count of 0; and both edge-case rows;
- prose only: `ts_traffic_format_scale` and its safety row, as the call reads the locale's decimal
  point and the static `units` table, which the contracts can't lend it; and `relay.c`'s texts, with
  the row on its five explanations differing, as they rest on how the program's start fills a static
  table.

The run added rows, each against a published Lean statement: the PR's new static `first_with_id`,
its result and memory safety; and the memory safety of `ts_traffic_new`, `ts_traffic_sample`,
`ts_traffic_keep`, `ts_traffic_read_status` and their static helpers, which `ts_traffic_free`'s
rows need. It corrected these statements, none changing what the code does:
- the assumption on translations says less, a translation now having to use its message's
  conversions exactly, in order and unnumbered, as the thread answered, so that every row on a text
  `gettext` or `ngettext` gives assumes more;
- `name_shared`'s safety row says less: it also assumes `ts_status_find_peer`'s contract and a
  status whose integers are in range;
- `ts_relay_describe`'s row says less: the call is lent the static `texts` table;
- `ts_traffic_format_scale`'s rows say less, now prose, assuming that the locale doesn't change
  during the call, that `units` holds its first pointers, and that `%.0f` prints ASCII with no NUL;
- and two names of its model changed, with nothing else.

Its other assumptions: the C library behaves as the C standard says, allocations and `snprintf`
may fail; the contracts proved before for `format.h`, `pins.c`, `services.c` and `strbuf.c`; for
NULL only when memory runs out, strings shorter than `SIZE_MAX` bytes; and the spec runs' settled
conditions. Its one limit: the proof fixes which `double` `%.0f` prints, but its model of the C
library doesn't say which digits glibc prints for it. During the run the thread answered that the
text rows rest on these assumptions of the proof, besides those of the spec runs:
- a translation of a format uses exactly its message's conversions, in their order, unnumbered,
  with the same flags, widths and precisions; this says less than the spec runs' "any translation
  `msgfmt --check-format` accepts", which takes numbered conversions too, and Tailspin ships no
  translations yet;
- `%.0f`, with no `#` flag, prints only ASCII: an optional `-` and digits, or an infinity or NaN;
- no thread changes the locale during these calls, as Tailspin sets it only as it starts, on its
  main thread.

The run's other 12 unresolved rows of `src/core`'s spec are earlier tickets' rows, on code this run
didn't take up, such as `tar.c` and `taildrop.c`, whose rows group 3 runs again; their sections
record them.

Group 6's part B, in #87: spec run 120, on `main` at 020bf93, stated rows 329 to 432 of
`src/core`'s spec, for `pins.c` with c016b33's key, `mullvad.c`, `prefs.c` and `prefix.c`, none
with a result yet, and found no bug in the four files. It also wrote rows 267, 268 and 309 as run
118 had corrected them, and rows 317 to 328, which run 118 added and proved: `first_with_id` and
`traffic.c`'s functions and helpers. Its row 432 says which
keys stay as `main` wrote them: every key whose parts hold no space and no `%`, unless it has a
server's URL but no tailnet's name, the owner's choice on card 1186. Its questions settled, besides
cards 1186 and 1188 above, these assumptions on the C library, of the kind card 1140 settled:
`inet_pton` reads addresses as glibc's does, an IPv4 part refused with a leading zero and an IPv6
group taken with one; and `strncasecmp(s, "https://", 8)` is 0 exactly when `s` begins with
`https://` up to ASCII case, as in every locale glibc ships, the locale changing only as Tailspin
starts. And the functions the listed ones call, as `ts_prefs_check_control_url`'s helpers,
`is_tailscale_control`, `ts_prefix_contains`, `ts_prefixes_cover` and `address_bits`, have rows
of their own.

Proof run 122, on #87 at 42ab446, for those rows, stopped unfinished when billing ran out of
credit: it proved none of them and refuted none. Its 316 held rows are the ones run 118 proved, and
its 116 unresolved rows are part B's 104, rows 329 to 432, and the 12 earlier rows run 118 left
unresolved (4, 82, 84 to 86, 92 to 96, 101 and 172), so group 6's part B has no result yet and
needs a run of its own. Before it stopped, two corrections were agreed for that run, each
stating less, neither a promise to the user and the code unchanged:
- rows 365 and 366, `is_host`, and 390 and 391, `ts_prefix_parse`: the caller lends them the
  thread's `errno`, which `inet_pton` may change, as the rows for `ts_prefs_check_control_url`,
  `ts_prefs_check_route` and `completes_family` already say; nothing in Tailspin reads `errno`
  after them;
- rows 334 and 335, `ts_pins_rank`: a non-NULL `pinned` points to a live array of at least
  max(n, 1) readable entries, each NULL or a string, as an empty list's `{NULL}` with n 0 does.

Proof run 125, on #87 at 75db70a, with the same code in these files as at 42ab446, proved every one
of part B's rows, 329 to 432, and refuted none, with no change to the code. In its project, 420 of
432 properties proved; against `src/core`'s whole spec, 420 held, none failed and 12 unresolved,
the 12 earlier rows run 118 left. It left rows 267, 268 and 309 as run 118 had them, their
functions being outside its files. The proofs say what holds when a call returns, not that it
returns. Each row's kind:
- proved against a published Lean statement alone: every row from 329 to 432 not named below, 92
  rows, the edge cases of rows 338 and 414 among them, now stated as contracts on the functions;
- mixed, the Lean statement giving the result and allowing a failure, with the clause that it fails
  only when memory runs out proved in prose: rows 329, `ts_pins_account`, 332, `append_escaped`,
  419, `completes_family`, 421, `ts_prefs_check_route`, 423, `edit_routes`, 425, 427 and 429,
  `ts_prefs_edit_add_route`, `ts_prefs_edit_remove_route` and
  `ts_prefs_edit_advertise_exit_node`; for 419 and 421 the clause covers the size limit too;
- prose only, each resting on what the contract language can't state of the C library, the
  `strncasecmp` reading or `qsort` sorting by its comparison: rows 369,
  `ts_prefs_check_control_url`, 370, `ts_prefs_uses_control_url`, 372, `ts_mullvad_build`, and
  389, its edge cases; their memory-safety rows, 367, 368 and 373, are against Lean statements.

It corrected these statements, each saying less, none changing what the code does:
- rows 365 and 366, `is_host`, and 390 and 391, `ts_prefix_parse`, on `errno`, and rows 334 and
  335, `ts_pins_rank`, on its list, as agreed for run 122 above;
- row 421, `ts_prefs_check_route`: it also gives `TS_ROUTE_EXIT_LOCKED` for a route
  `completes_family` refuses at its size limit, prefs offering `SIZE_MAX / sizeof (ts_prefix)`
  routes or more, which no process can hold, as row 419 says and as the thread answered;
- row 414: its example, `"  10.0.0.0/8 \n"`, gives `TS_ROUTE_OK` only for prefs that offer no
  routes and don't lock the exit node; for any prefs, the padded text gives what `"10.0.0.0/8"`
  gives.

Its clauses that a call fails only when memory runs out are proved as: with `malloc`, `realloc`
and `strdup` never failing, and the size bounds in each row's comments, the result is exactly the
one stated. Its other assumptions: the C library behaves as C11 says, allocations failing or not;
`inet_pton` and `strncasecmp` as spec run 120's questions settled; and the contracts of the
functions outside these files the rows rely on, the services helpers, the status readers and the
sidebar's helpers, each proved from its own code. The owner's choices on cards 1137, 1186 and 1188
are in the rows as stated.

Group 6's part C1, in #87: spec run 124, on `main` at 020bf93, stated rows 630 to 677 of `src/ui`'s
spec, for `accounts.c`, `tray-status.c`, the new `row-keys.c`, the pages' keys in `sharing-page.c`,
`peer-page.c` and `preferences.c`, and `mullvad-page.c`, with a memory-safety row for each
function. Proof run 152, below, proved them on #87's code. It refuted one on `main`'s code, row 636,
`ts_account_is_current` as db35192 makes it, which `main`'s gives true for a NULL account and any
profile; the earlier rows on `window.c` already assumed the narrow reading, and stay as they were.
It also read, without a run, that `main`'s Mullvad page meets neither of rows 645 and 646, its rows
keeping their nodes after a failed list and a row turned on with no node stopping the exit node,
which 4560d37 changes. It found nothing else. `accounts.c`'s and `tray-status.c`'s rows are
against published Lean statements; the rest are prose, since `main` has no `row-keys.c` and GTK's
state across calls is beyond a single call's contract. Rows 562 to 629, on `settings.c`, and rows
554 to 561, now proved, come from earlier runs on code `main` has, not from this part. Its
questions settled:
- the Mullvad page's rows assume that `ts_mullvad_page_update` runs only while the window is
  updating, as its one call does, and that GTK lets no one toggle a row that can't be used, with no
  change to the code, as the owner's card 1137 has a failed list's rows;
- two keys are the same as the code has it, a NULL string reading as `""` as on `main`, with
  `ts_share_rows_key`'s `have` 0 or 1 and `ts_row_list_key`'s entries each NULL or a string;
- `tray-status.c` is stated as `main` has it, as #87 had it until review round 4 changed
  `exit_node_name` (below);
- the thread's assumptions: a shell reads a byte of 0x80 or above inside single quotes as itself,
  and a translation of "This _Device: %s" has one mnemonic and one of "%s (%s)" none.
Its rows also assume GLib 2.80, GTK 4.14 and libadwaita 1.5 as documented, with allocations that
abort rather than fail. The run needed declarations the stand-ins in `docs/verification/standin`
lacked, for `mullvad-page.c` and `preferences.c`; #87 adds them.

Group 6's part C2: spec run 126, on `main` at 020bf93, stated rows 678 to 696 of `src/ui`'s spec,
for what `window.c` launches from what it read, as `main` has it, since #87 changes none of that
code (its one change to `window.c`, 00b0d3a's, is in `ts_window_present_dialog`): only an `http://`
or `https://` URL reaching `gtk_uri_launcher_new`; `check_login` opening the login page at most once
a login; only Taildrive's address for the tailnet mounted, opened or shown; the SSH command started
exactly as `ts_ssh_command` gives it, with no shell and no search of `PATH`, and the one copied
exactly `ts_ssh_command_text`'s; `*why` set exactly when the SSH functions fail, except where the
policy's refusal already showed a toast; each asynchronous start's reference dropped exactly once;
and a memory-safety row for each of the fourteen functions and `on_shared_folders_launched`. It
restated the memory-safety rows 408, 414, 508, 510 and 514, of `on_admin_console_action`,
`on_open_shared_folders_action`, `open_login_page`, `check_login` and `on_shared_folders_mounted`,
for `main`'s code: #81's runs proved three of them before `main` moved parts of `window.c` into the
`window-*.c` files, so they're open again. The run ended COMPLETE_WITH_ERRORS: `window.c` includes
six headers its upload lacked, `window-accounts.h`, `window-changes.h`, `window-dialogs.h`,
`window-menus.h`, `window-notify.h` and `window-policy.h`, so every row was in prose; proof run 152,
below, had them. It read the code and found no counterexample. Its question came while the thread
couldn't answer, so the rows use its own proposals, which the thread has since read and keeps:
- `ts_prefs_admin_console_url` gives NULL or an address beginning `https://`, as its one constant
  does;
- in screenshot mode, `find_program` is given a plain command's name, as Tailspin's terminals and
  `ssh` are, and the hook doesn't keep `argv`, as neither of `screenshot.c`'s does;
- `check_login` is called with a snapshot, as `apply_snapshot` calls it;
- `ts_ssh_command_free(NULL)` does nothing, as `ssh.c` has it; `ts_drive_access_problem` gives NULL
  or a string and reads only the snapshot; `ts_terminal_find`'s path is the one `find_program`
  gave; and translations of `"%s: %s"` and `"Couldn't open %s: %s"` keep their two `%s`;
- with no tailnet's name, the address is Taildrive's root, `dav://100.100.100.100:8080/`, as
  `drive.h` says of `ts_drive_folder_uri`; it is opened only while `tailscaled` runs and the policy
  lets this device open others' folders, and the page shows that address before it's opened.

Proof run 127, on #87 at 3e4c727, for parts C1 and C2 together, rows 630 to 696 and the five
restated rows, has no result: it proved none of its 72 rows and refuted none. Aristotle's
environment had lost GLib's headers, which earlier runs had, and every file it was to check
includes them, so none could be translated. It read the code instead and found no input that
breaks a row under its assumptions, but for two wordings it corrected; that reading is no proof.
Offered GLib 2.80.0's headers back in the environment or a GLib stand-in in
`docs/verification/standin`, which would have had to match 2.80.0 exactly on its macros and inline
functions, such as `g_strdup`, `g_new`, the type casts and autoptr, and on the layouts of
`GString`, `GPtrArray`, `GArray`, `GError`, `GValue` and the type structs, the owner chose on card
1223 to have the real headers back, which run 152 had. Of its rows, 16 are against
published Lean statements, `accounts.c`'s and `tray-status.c`'s eight each, and 56 are prose. The
thread's answers to its questions, which the next run keeps, each saying less unless it says
otherwise:
- "Allocation aborts" is GLib's allocators alone: the C library's `malloc` and `strdup` may fail,
  so `find_program` gives NULL then too, which its callers take as nothing found; it is given a
  command's name, never empty;
- `g_shell_quote` quotes as GLib 2.80.0's code does, in single quotes, `'` written `'\''`;
- the assumption on translations, a format's conversions kept exactly and in order, covers every
  format these files translate, and the five problem texts of the sharing page translate to
  different, non-empty strings, as its rows depend on the problem, not only on its text;
- the Mullvad page rests on `ts_mullvad_build`'s rows in `src/core`, which run 125 proved, and on
  its layout of cities, named as an assumption where those rows don't state it;
- the status's strings are never NULL, as `ts_status_parse` gives them; GIO keeps a call's source
  object alive during its callback; the window's display isn't NULL; and a `GdkAppLaunchContext`
  serves as a `GAppLaunchContext`;
- each text formatted with `g_strdup_printf` or `g_string_append_printf` is under `INT_MAX` bytes,
  so that none gives NULL, as every reply from `tailscaled` is at most 64 MiB;
- row 646 is a claim on what can be reached: a row with no node, which a failed list leaves off
  and unusable, can't be toggled but by an update, whose toggles do nothing;
- the tray's address: a snapshot whose addresses hold no `.` gives the first of them, an
  IPv4-mapped IPv6 address counting as IPv4, which `tailscaled` never gives this device;
- the launches' references leave out `allowed()`'s idle reference; `ssh_host_for` gives the host
  for the peer `ts_status_find_peer` gives, the same in effect;
- `ts_window_open_ssh` frees the command and the two paths, and `ts_window_copy_ssh_command` the
  text, neither the host, which the snapshot owns: less on freeing, more on not freeing;
- `check_login`, saying more: it opens the login page only while `tailscaled` needs a login, at
  most once a click, and gives up only when there's still no link after 30 seconds.
The tray's icon, which shows Tailscale on while the backend runs before this device has its node,
as its text says "Connecting", is stated as the code has it, which the owner chose on card 1224 to
keep. The run also noted that its Lean statements for `accounts.c` and `tray-status.c` take
`g_strdup_printf` to give a string always, which holds only under the size above, for when they're
next checked; and it moved its Lean project to Lean v4.37.0-rc2, which stays in Aristotle's
project: loopd's spec file brings no Lean files into the repo.

Proof run 152, on #87 at ee3458b, for parts C1 and C2 again with header set gtk4, the machine's own
GLib 2.80.0, GTK 4.14.5 and libadwaita 1.5.0 headers, ended COMPLETE: 72 of 72 rows proved, none
refuted or unresolved. Its results are partial correctness, against a formal model of the code and
of the library functions it calls: each holds whenever the call returns. By file: `accounts.c` 15,
`row-keys.c` 6, `tray-status.c` 13, `mullvad-page.c` 9, `sharing-page.c` 1, `peer-page.c` 1,
`preferences.c` 2, the keep-rows row across the pages 1, and `window.c` 24, the five restated rows
among them. loopd matched none of the 72 to the spec file's rows by name, reporting 0 held, 0 failed
and 696 unresolved, each "not among this run's", as the run named them anew; so no spec row is
marked held by it. The run gives no map by name. As the thread reads it, the 72 are rows 630 to 696
and the five restated rows, 67 and 5, as the counts by file agree with. Kinds: `accounts.c`'s and
`tray-status.c`'s rows are against published Lean statements; most of run 126's rows, on `window.c`,
are now formal contracts and the rest prose; the run's report says which of each file's rows are
which, and this record doesn't list them: the run is mixed. The build took `TS_VERSION` as "0.3.1",
`main` being 0.3.2; no file the run checked reads it, only `main.c`, `about.c` and `screenshot.c`
do, so no row depends on it.

It corrected these statements:
- `on_shared_folders_mounted`'s memory-safety row: the callback borrows the `GFile`, which GIO keeps
  alive for the call, and never releases it; it frees the launch context, the URI, the toast's text
  and the error, also after a cancel, and drops the window's reference it was given exactly once,
  the launch taking one of its own. Less on freeing, and exact on references;
- `ts_operator_command`'s two rows carry the size condition below, as `ts_add_account_command`'s do:
  less;
- `ts_account_title`'s and `ts_account_label`'s rows lose the assumption on translating `"%s (%s)"`,
  which `accounts.c` doesn't translate: more;
- the tray's address, and row 646, as run 127's answers had them: less;
- a translation of "This _Device: %s" has exactly one `_`, followed by a character of the format's
  own text, and exactly one `%s`, so that the label's one mnemonic is the format's: more, of
  translators. `"%s (%s)"`, which `tray-status.c` does translate, gives no mnemonic, as
  `ts_menu_escape` doubles each `_` it gives.

Its assumptions, each saying less, and each written into the rows it affects, besides run 127's
answers above:
- each text a row's call formats with `g_strdup_printf` or `g_string_append_printf`, in its own
  file, `row-keys.c` or `accounts.c`, is under `INT_MAX` bytes; the texts are translations, what
  `tailscaled` gave, which Tailspin reads only up to 64 MiB, a network's name, the user's name, or
  the policy file's, which is read only up to 64 KiB;
- GObject instances GLib and GTK give are aligned for their types and can be used as their parents
  and the interfaces they implement, and GLib's own structures are aligned too; `g_steal_pointer`
  works as documented, though it reaches the variable through a `void *`; a `GError` from GLib is on
  the heap; and GCC converts `(int)n->kind` modulo 2^32;
- the functions the rows call in files the run doesn't check behave as their headers say, with no
  other effect: in `window.c` for the Mullvad page, and the window's parts, the mini window, the
  tray, the settings, the networks, the client and `src/core`; turning the exit node on or off from
  a city's row doesn't reach the page again before it returns, as `ts_actions_run`'s handlers only
  start a read; and the peers' and cities' names are valid UTF-8, as `src/core`'s JSON parser gives
  them;
- the window's callers: its fields are live from the end of `ts_window_init` until
  `ts_window_dispose` begins, the mini window's NULL or live; `login_url` is a string while
  `login_pending`; the times it keeps are 0 or earlier readings of `g_get_monotonic_time`, which
  never goes back; and its "tailspin-focus-told" data is absent or TRUE, as `window.c` alone sets
  it.

The wordings these replace broke for inputs out of reach: a city's name of 2^31 bytes, for which the
Mullvad page's update reads past its list of cities, as the run reproduced with stand-ins for some
library functions; a subtitle, a toast's text or a reason of `INT_MAX` bytes, which comes back NULL;
and an operator command of nearly 2 GiB. Every name comes from `tailscaled`'s replies, which
`client.c` reads only up to `TS_LOCALAPI_MAX_RESPONSE`, 64 MiB, so no code changes for them; this
isn't an owner's choice. Its limits: `check_login`'s row that it opens the page once doesn't cover
writes through a cast or an offset, and its condition that `apply_snapshot` gives it a snapshot
isn't proved here; and the checks of earlier runs for 16 other `src/ui` files no longer build in
Aristotle's project, so they stand as their runs reported them, and no row here depends on them.

Group 6's part D1: spec run 155, on `main` at da5aea7, stated 91 rows of `src/ui`'s spec for the six
files the window's split made, `window-accounts.c`, `window-changes.c`, `window-dialogs.c`,
`window-menus.c`, `window-notify.c` and `window-policy.c`, with their headers and `window.h`, as the
section on the split below asks. It stated them on `main`'s code, which #87 left as it was until
2a61e64 changed `window-dialogs.c` and `window-menus.c`; of its rows, those of
`ts_window_dialogs_show_operator`, `on_permission_dialog_closed`, `ts_window_dialogs_free`, `keep`,
`forget` and `ts_window_menus_add_tray`, rows 725, 724, 722, 731, 721 and 754, and rows 738,
`on_permission_dialog_closed.not_after_free`, and 755, `ts_window_menus_add_tray.no_leak`, describe
what 2a61e64 changed, and part D1's proof run is to restate them for #87's code. None has a
result, as a spec run proves nothing. They are rows 697 to 787 of `src/ui/aristotle-spec.md`.
Aristotle's project now lists only its recent rows, so the file loopd wrote for the run held 163:
these 91 and run 152's 72, rows 630 to 696 and the five restated ones under new names. Copied over
the repo's file, it would have dropped rows 1 to 629; so the repo's file keeps its 696 rows and
their numbers, with the run's 91 added word for word from 697, as the file's note says. The rows:
- a memory-safety row for each function, static ones too, 73 in all: 5 in accounts, 15 in changes,
  17 in dialogs, 16 in menus, 10 in notify and 10 in policy, each with its exact effect and no leak,
  and the results of three of the accounts' functions, rows 700, 702 and 704;
- two rows on the counts of changes, 778 and 785: no function outside `window-changes.c` names its
  six fields, and each answer pairs with a send, within cards 841's and 851's limits. They name
  `main`'s fields, `waiting` and `count` for what the section below calls by `window.c`'s old names,
  `edits_pending` and `edit_changes`, with `shown`, `logout_pending`, `switch_pending` and
  `action_running`; and row 760, that `window-menus.c`'s fields are its own too;
- the item states changing only in `ts_window_policy_read`, and `ts_window_policy_enabled`'s
  result, rows 709, 717 and 718;
- run 81's fact on the dialogs' handlers, restated, row 737: these files connect three, two of them
  now with the dialogs' struct as data, with rows 738 to 740 on those handlers never running on
  freed data, and row 741 on the weak pointers being cleared;
- items 378 and 379, these files' part, rows 761, 773 and 774: the tray is freed only by
  `ts_window_menus_free`, `ts_window_menus_drop_tray` and `ts_window_menus_stop_tray`, and the
  notifier only by `ts_window_notify_free` and `ts_window_notify_stop`, each made only while none
  is, and no handler here calls those five; where `window.c` calls them is part D2's. The thread's
  request had said these files free neither, which was wrong.

Four rows say they're stated in prose: 738, 760, 774 and 778. The other 87 say only that they're
stated and not yet proved, naming no published Lean statement; the proof run is to give each row's
kind. Its assumptions: GLib 2.80, GTK 4.14, libadwaita 1.5 and gettext as
documented, allocations that abort, `TS_VERSION` 0.3.2, which none of these files reads, the size
condition of run 152, and the functions of files not sent as their headers say. The project's copies
of `pins.h`, `traffic.h` and `accounts.h` are #87's, which differ from `main`'s only in comments,
`accounts.h`'s describing #87's narrower `ts_account_is_current`; part D1's proof runs at #87's
head, where code and comments agree. It found by reading, with no run to confirm either:
- that `ts_window_dialogs_free` left `on_permission_dialog_closed` connected, with the freed struct
  as its data, so that a permission dialog closing after the window's finalize would write freed
  memory. libadwaita 1.5.0's `adw_dialog_host_dispose` drops a window's dialogs without emitting
  "closed", and Tailspin's two windows are resizable, so their dialogs are in the window and go with
  it, in its dispose, before `ts_window_finalize` frees the struct; nothing else keeps a permission
  dialog. By reading, then, the handler can't run on freed memory in today's code, nor in 0.3.0's,
  which had the window as its data. The thread couldn't show a window in its sandbox, which allows
  no socket for a display, so it didn't reproduce it. The dispatcher, outside that sandbox, ran a
  separate program, not Tailspin, under Xvfb with AddressSanitizer and UBSan, against GTK 4.14.5 and
  libadwaita 1.5.0: with an alert dialog open in an `AdwApplicationWindow`, and in an `AdwWindow`,
  destroying the window emitted no "closed" and finalized the dialog before the window went;
  destroying it while the dialog was closing emitted "closed" once, as the close began, the window
  still alive; and the sanitizers reported nothing. That checks libadwaita's part alone, not
  Tailspin. That drop did leave the struct's pointer at a dialog gone, which nothing read before the
  struct went. 2a61e64 keeps the pointer as the other dialogs' are, with a weak pointer that the
  dialog's going clears, and the struct's free disconnects the handler and the weak pointer. No test
  covers it: no path in the app reaches it, and no test of the window's dialogs runs without a
  display;
- that `ts_window_menus_add_tray` replaced `tray_id` without freeing it, after
  `ts_window_menus_stop_tray` or a call without a bus: 2a61e64 frees it. `main.c` calls it once for
  each window it makes, so it wasn't reached either.

The thread's answers to its open questions, for the proof run: `ts_window_menus_add_tray`'s ID is
never NULL, as its one caller, `main.c` through `ts_window_add_tray`, gives `TS_APP_ID` with a bus
it checked; the profiles' IDs and names and the waiting files' names come from `tailscaled` through
`src/core`'s JSON parser, which gives valid UTF-8, and the policy's reasons are translations, or
formats of them with a setting's fixed key; a policy reason lives until the next
`ts_window_policy_read` or the policy's free, in the window's finalize; and the tray copies its
callbacks, `tray.c`'s `ts_tray_new`, whose data is the window, which frees the tray before it goes.

Group 6's part D2: spec run 156, on `main` at 122a230, stated 80 rows of `src/ui`'s spec for
`window.c`, rows 788 to 867 of `src/ui/aristotle-spec.md`, as the section on the split below asks.
None has a result. The file loopd wrote for it held 243 rows, request 155's 91 again, run 152's 72
and these 80; the repo's file keeps its 787 and adds the 80 word for word from 788, as its note
says. loopd's file cuts 50 of the 80 at about 2,000 bytes, mid-sentence; the note under the run's
heading there says, in our words, what their cut parts state of the corrections and findings. The
rows:
- 63 memory-safety rows, 804 to 866, one for each of the 62 functions the split changed and for
  `ts_window_logout_confirmed`: if the call returns, it had no undefined behaviour, everything lent
  comes back changed only as stated, and nothing leaks but what it hands on;
- 16 items restated in prose, rows 788 to 803: 366, 367, 368, 370, 371, 372, 375, 376, 378, 379,
  380, 382, 383, 384, 385 and 386. Where code moved to a `window-*.c` file, the row cites part D1's
  contract for it and states `window.c`'s calls;
- row 867: `apply_snapshot` leaves the waits of a logout and a switch alone, and
  `ts_window_changes_read_shown` clears them in `on_fetched` just before it, with nothing between.

Its corrections, none a defect: items 368, 370, 382 and 383 send `tailscaled` no request that
changes it, the only traffic being a read of its state, which says less than "nothing", as the
thread's answers asked; `on_account_changed` and the notifications' click callback are lent the
whole window, live, which says more, and part D1's proof run is to state its callback frame so;
`on_bus_changed` has a new caller condition, that what the preferences dialog's update reads is lent
out of the window it holds, as the earlier wording couldn't be met, which says less; a device's
MagicDNS name may be NULL; the handlers of the actions' "started", "sent" and "done" signals are
connected in `ts_window_new`, not `ts_window_init`; and each read assumes the tray's status text and
the operator command are under `INT_MAX` bytes and the first received file's name valid UTF-8. Item
366's `on_hidden` now lists all `drop_ping` does, item 368's click follows `ts_window_show_peer`'s
rule, and item 384 lists the five places that set the window's updating flag and the one case, after
`on_login_sent`'s failure, where the control-server action stays off till the next read shows. Each
says more or less as the spec's note says; none changes a promise.

It found by reading, with no run:
- a suspected use after free in `ts_window_present_dialog`: with the mini window in use but not
  made, and the window out of the application, `switch_window` would force-close the full window's
  dialogs, the one given among them, before `adw_dialog_present`. Rows 829 to 832 rule it out by a
  caller condition, and row 833 notes the About window's case: closed, then shown again, no longer
  named by the dialogs' struct. Rows 512 and 513, which an earlier run proved at 020bf93, say the
  given dialog is never one closed; how their model reaches a window out of the application isn't
  checked here. No path to it was found: once the window has left the application, GTK exports its
  actions no more, as row 788 assumes, and `stop_work` has ended its requests, its icon, its
  notifier and Taildrop's files, whose three dialogs are the others it presents. 00b0d3a has such a
  window present nothing, freeing a new, floating dialog, whose going clears a kept dialog's weak
  pointer, and leaving one already held as it is, which settles row 833's case too. No test covers
  it: no test of the window runs without a display;
- that `ts_window_start_hidden` would replace a wait still running, and that `ping_peer` might leak.
  Neither is reached: `main.c` calls the first once, on the window it has just made, as `window.h`
  now says; and `ping_peer` is set only with a ping or a connection check, whose starts never fail,
  so `drop_ping`, which `stop_work` calls, frees it;
- that a failed logout's answer, while Tailspin quits with the mini window in use, saves the full
  window as the user's choice. That's the design, and the code stays;
- gaps in the headers, which the rows took as assumptions: `ts_services_find` with a NULL name, a
  snapshot's error when it isn't ok, `ts_client_share_port_async` with a NULL host, and
  `ts_files_update` keeping what `ts_files_get_auto_save` reads. The code does what the rows assume,
  and 00b0d3a has the headers say so.

It took part D1's permission-dialog finding as still open. That's `main`'s code, which 2a61e64
changes, as above.

Part D1's proof: run 157, at #87's fe83759, for spec run 155's 91 rows, with the machine's GLib
2.80.0, GTK 4.14.5 and libadwaita 1.5.0 headers, none missing. **84 of the 91 rows proved, none
refuted, and 7 unresolved**, with no change to the code. The run states the 91 again for #87's code
under new names, `pr87.` before each row's name. loopd's comment on the PR counts against the
module's spec by the older names, so it lists rows 697 to 787 as unresolved and none of the `pr87.`
names; its 156 proved are these 84 and run 152's 72, and its 178 unresolved are these 7, the 91
older statements and part D2's 80 rows. Each proof checks the six files' C against Aristotle's model
of C and of the library functions they call, built for x86-64 Linux with the Makefile's flags and
strict aliasing; library functions and other files' functions are taken to behave as their
documentation, headers or published contracts say, each such assumption stated in the row. The
results are partial correctness: each holds whenever the call returns, and none says that it
returns. By file:
- `window-accounts.c`: 8 of 8;
- `window-changes.c`: 16 of 17; `window-changes.fields_private`, row 778, is unresolved;
- `window-dialogs.c`: 19 of 22; `on_permission_dialog_closed.not_after_free`,
  `on_about_closed.not_after_free` and `window-dialogs.weak_pointers_cleared`, rows 738, 739 and
  741, are unresolved;
- `window-menus.c`: 18 of 19; `window-menus.fields_private`, row 760, is unresolved;
- `window-notify.c`: 11 of 12; `window-split.handlers_never_free_tray_or_notifier`, row 774, is
  unresolved;
- `window-policy.c`: 12 of 13; `window-policy.item_states_changed_only_by_read`, row 718, is
  unresolved.

The 84 are all 73 rows of memory safety; the results, text, effect and all-fields rows, 700, 702,
704, 709 and 717; `answer_paired_with_send`, 785; `dialog_handlers_classified` and
`on_logout_response.not_after_window_finalized`, 737 and 740, which need no change for 00b0d3a;
`ts_window_menus_add_tray.no_leak`, 755, which 2a61e64 made true; `tray_freed_only_by_three`, 761;
and `notifier_freed_only_by_two`, 773. The run restated, as the thread asked, the rows of
`ts_window_dialogs_show_operator`, `on_permission_dialog_closed` and `ts_window_dialogs_free` for
2a61e64's weak pointer and disconnect; row 727, `ts_window_dialogs_ask_logout`, for a window out of
its application, where 00b0d3a frees the new logout dialog unpresented; and the notifications' click
callback, which now lends the whole window, live. The 84 are these rows with the corrections below,
each stated formally in the run's published Lean files; of the 7, three are prose and four mixed.
The repo's spec file keeps spec run 155's text.

Why the 7 stay unresolved, though the run found each to hold:
- rows 760, 774 and 778 are prose, with no formal statement, and the run checked them by reading the
  sources;
- rows 738, 739 and 741 are mixed: every call of `window-dialogs.c` is proved, and each claim across
  calls is proved over a model of every sequence of the file's calls and GLib's and GTK's events,
  but that each of the model's steps matches the call's proved contract was checked by reading;
- row 718 is mixed: `window-policy.c`'s part is proved, and that no other file names the field was
  checked by reading.
- The dispatcher read them against fe83759 too: the five structs are defined only in their own `.c`
  files, no other file names `window-changes.c`'s or `window-policy.c`'s private fields, and the
  five freeing functions are called only from `window.c`. That's reading, not proof.

Row 738 rests on two named assumptions the thread accepted during the run, besides 2a61e64's
disconnect and weak pointer, and not on the order in which a window's dialogs go. A1, libadwaita 1.5
as documented: a dialog emits "closed" once for each close of a presentation that succeeds, and a
dialog not presented again emits no more. A2, the code at fe83759: a permission dialog is made and
presented only in `ts_window_dialogs_show_operator`, once, and nothing else in `src/ui` presents it.
Without them the claim fails, as `on_permission_dialog_closed` doesn't disconnect itself, so a
dialog closed once is no longer named for `ts_window_dialogs_free` to disconnect. Making it
disconnect itself, as `on_about_closed` does, would drop A1 and A2, but nothing is wrong today, so
the code stays, unless another change to `window-dialogs.c` comes. Row 739 needs neither.

Twelve statement corrections came up, as the run counts them, none for a fault in the code, each met
by the real callers. The thread confirmed nine of them during the run; the other three, marked
below, the thread and the dispatcher checked after it, at fe83759, and the run didn't ask about
them:
- promising less, with a new condition for the caller: a read share of `status.backend_state` and
  `prefs.want_running` for `reading_of` and `ts_window_notify_changes`, and of `prefs.want_running`,
  `daemon_policy.exit_node_id` and `suggestion.id` for `ts_window_policy_read`,
  `ts_window_logged_out_idle`, `ts_window_policy_can_change_control_server` and
  `ts_window_policy_enabled`, as they take those members' addresses; `keep_about`'s About window
  aligned as a dialog, with its "tailspin-abouts" array live; `on_about_closed`'s `about` the
  closing dialog, NULL or one at another address; `build_menu`'s and `build_tray_menu`'s struct not
  wholly uninitialised, as `g_new0` gives it; and a notifier present only as a non-NULL pointer
  `ts_notifier_new` made;
- the same promise on a fuller assumption: `begun` below 2^64, as a `gsize`; the `int` results of
  `g_strcmp0` and `ts_account_is_current`, and, checked after the run, of `ts_accounts_offer_add`
  and `ts_notifier_is_shown`, which `accounts.h` and `notifier.h` declare `gboolean`; and, checked
  after the run, `files_told`'s data pointer aligned, a `GPtrArray` from
  `g_ptr_array_new_with_free_func`.

Spec run 155's own forms of `reading_of` and `ts_window_notify_changes` can't be proved as written,
for want of the first correction's read shares. Part D2's proof request carries what the run says D2
now needs: `ts_window_finalize`'s dialogs, with free's disconnect; both branches of `window.h`'s
comment on `ts_window_present_dialog`; the read shares and the data pointer for
`ts_window_notify_changes`; the bound on `begun` and the `int` results; a present notifier non-NULL;
and no more of the old `ts_window_menus_add_tray` leak.

Part D2's proof: run 158, at #87's 07a4cd6, which adds only docs to fe83759, for spec run 156's 80
rows of `window.c` and rows 512 and 513 again, with the machine's GLib, GTK and libadwaita headers,
none missing. **66 of the 82 rows proved, none refuted, and 16 unresolved**, with no change to the
code; no proof found a bug in `window.c`. As in run 157, the run names its rows `pr87.` and the
repo's name, as the plain names were taken, and row 513 is now
`pr87.ts_window_present_dialog.contract`; loopd's comment counts by the older names, so it lists
rows 788 to 867 as unresolved and none of the `pr87.` rows. Its 222 proved are the 156 of before and
these 66; its 194 unresolved are the 178 of before and these 16. Calls into the six `window-*.c`
files rest on part D1's contracts as run 157 proved them, as premises, not proved again here (the
thread's answer to the run's one question, on part C's bundles: the rows are stated over the whole
window, which lends the menus', dialogs', changes' and policy's structs, so callers lend more and
the promise of memory safety is the same). The headers' notes of 00b0d3a, in `services.h`,
`client.h`, `files.h` and `window.h`, replace the assumptions run 156 made. Each result holds
whenever the call returns, and none says that it returns.

The 66 proved are rows 804 to 867, the 63 rows of memory safety and row 867 on the waits a read
shown clears, with 512 and 513:
- 48 in their published form: 804 to 823, 825, 834 to 840, 843 to 854, 856 to 862 and 866;
- 18 with one premise stated more exactly than the published contract, so described in prose: 824,
  826 to 833, 841, 842, 855, 863, 864, 865, 867, 512 and 513. The premise is that
  `g_object_get_data(window, "tailspin-focus-told")` gives NULL or `GINT_TO_POINTER(TRUE)`, that is,
  that no other code stores another value under that key on Tailspin's windows. The dispatcher read
  that `window.c`'s line 3126 is the only store under that key in `src`, and stores that value.

Rows 829 to 833 no longer ask anything of a window out of the application, which presents nothing;
in the application they keep "a kept dialog is open on no window but the full window", as
`switch_window` force-closes the mini window's dialogs. Row 512 now also covers freeing a floating
dialog out of the application, asking nothing more there. Row 513 promises that the dialog is
presented on the full window only in the application, adds that out of it nothing is presented or
closed, and asks less of its caller. Row 800 keeps its promise.

Caveats on the proved rows:
- `g_steal_pointer(&snapshot->error)`, `window.c` 3296, reads and clears a `char *` through a `void
  *` lvalue, which ISO C's aliasing rules don't define; rows 864, 865 and 867 assume GLib's
  documented behaviour under GCC and Clang;
- every row whose function reaches `get_mini` or `drop_mini`, the present chain, the toast and
  `stop_work` among them, assumes GLib clears the weak pointer at `self->mini` (4149, 4165) when the
  mini window is finalized, as documented;
- rows 845 to 848 cover less than the whole call: `ts_window_start_hidden` only with no wait under
  way, as `window.h` now says it's called; `stop_work` keeps its caller condition on `ping_peer`,
  checked by reading; `ts_window_finalize` up to the return of the parent class's `finalize`; and
  `ts_window_init` the instance before `ts_window_new` completes it;
- row 865 takes a premise its result doesn't need, that a translation of "%s: %s" keeps both `%s`;
- rows 864 and 867 hold whenever the main loop meets `on_fetched`'s caller condition, and that it
  always does isn't among the results;
- row 836 took as a header fact that `ts_client_share_port_async` with a NULL or empty host gives
  `TS_SERVE_INVALID` and sends nothing back. That holds once tailscaled's serve configuration is
  read; a read that fails leaves `TS_SERVE_EDITED` with its response, as for any host, and sends
  nothing back either. `client.h` says so since round 1 of this PR's review, with no code changed,
  so 836 was out of the proved count until run B proved it again, on `client.h` as it now reads
  (below).

The 16 unresolved are rows 788 to 803, all the prose rows, each with sentences proved and sentences
checked only by reading. What's open in most is outside these results: GLib's dispatch and the order
of events, GTK's and libadwaita's behaviour, `main.c`, `mini-window.c`, which wasn't sent, and the
body of `ts_window_new`. Row by row:
- 788, item 366: the 23 actions, why-locked and the two handlers are proved; how GApplication
  exports and dispatches the actions, and show-offline's first state from the settings, are open;
- 789, item 367: the call is proved; its sentence that no other code changes the main menu or the
  tray's is false as worded, as `update_policy` (3023) and `update_tray` (2980) change other
  sections of them; what holds is that no other code changes the accounts section, which sections
  the menus hold, or the account action's state;
- 790, item 368: the switch condition and each kind's calls are proved; the row's wording leaves out
  `mini_in_use` from `switch_window`'s condition; what `ts_window_show_peer` shows, the full window
  shown after the switch and the branch out of the application rest on calls not yet composed and on
  `mini-window.c`;
- 791, item 371: the dialog's body is proved; that no other code sets it is read;
- 792, item 372: the closing paths are proved; open are GTK's visibility and `main.c`'s part, and
  one state: with the full window and the mini window in use both visible, a second quit would hide
  the mini window. The thread read that this state can't arise: `present` shows only the window in
  use, `switch_window` shows the new one and hides the old in one call, a failed logout's answer
  switches to the full window, and while Tailspin quits `adw_dialog_present` adds a dialog to the
  hidden full window's dialog host without showing it, as libadwaita's source reads, in a copy whose
  version the thread didn't confirm. The dispatcher read the same in `window.c`. That's reading, not
  proof;
- 793, item 375: each callback is proved; the sequence over GLib's timer, shown after 10 seconds
  unless a tray shows the icon, isn't;
- 794, item 376: open are the sentences on `ts_window_new`'s body, which isn't proved yet;
- 795, item 383: open are the composition through `switch_window(self, TRUE)`, the branch out of the
  application, and `ts_mini_window_new` filling the mini window;
- 796, item 370: `ts_window_logout_confirmed` is proved; part rests on D1's row 778;
- 797, item 378: where the tray is freed is proved; it rests on D1's rows 760 and 774, and its
  wording for #87 should add `ts_tray_device_address` and say that `ts_tray_set_status` isn't
  reached at once from the tray's handlers;
- 798, item 379: the callers of `ts_actions_run` are proved; it rests on D1's row 774, and its
  wording for #87 should except `ts_actions_error_quark`, say that `ts_window_new` connects the
  handlers, and allow `g_object_unref` from the networks' handlers;
- 799, item 380: `on_account_changed` is proved; it rests on D1's row 778;
- 800, item 382: its dialog bullets rest on D1's rows 738, 739 and 741, and its wording for #87
  should name the six functions that emit the window's own signals, none reachable from these
  handlers;
- 801, item 384: `update_actions`' table and its callers are proved; "whenever the window returns to
  the main loop" is read;
- 802, item 385: the locks are proved; that only `ts_window_policy_read` changes the item states
  rests on D1's row 718, and "at every return" is read;
- 803, item 386: the table and the logout's path are proved; it rests on D1's row 778, and that
  `on_action_sent` runs `update_actions` after `ts_window_changes_switch_sent` on the same path is
  read, as the dispatcher read it too.

So seven of the 16 rest on part D1's unresolved rows: 796, 799 and 803 on 778; 797 on 760 and 774;
798 on 774; 800 on 738, 739 and 741; and 802 on 718. No proved row rests on any of them, and rows
788 to 795 and 801 rest on none. The wording findings on 789, 790, 797, 798 and 800 are of the rows,
not of the code.

The run's report lists its statement corrections in groups A to K, none for a fault in the code. Its
report says each was put to the thread and approved; only A was, as the answer to the run's one
question. The thread checked the others after the run, against 07a4cd6, with the owner's leave to
read the report: whether every real caller meets each added condition, and whether any narrows what
a row promises the user. None narrows a promise to the user, and every real caller meets each
condition, by reading:
- A, the whole-window restatement, approved: less for callers, same promise; the window owns the
  structs it lends from the end of `ts_window_init` until dispose begins, and the policy's texts
  meet part D1's size conditions;
- B, the policy rows: `update_policy` states more; 808 and 809 take read shares of the snapshot
  members they read, less for callers. Checked by the thread after the run;
- C, the tray rows: 817 and the token's contract state more; 819 drops the leak and its first-call
  condition, as 2a61e64 frees the old ID. Checked by the thread after the run;
- D, accounts and logout: 823 names the share it reads, the same promise; 825, 826 and 827 assume or
  ask more (the window's members of their C types, a new alert dialog aligned as a dialog, GTK's
  state lent) or state more; 824 rests on the published contracts of `window.c`'s handlers, which
  states more. Checked by the thread after the run;
- E, the dialog actions: the condition applies only in the application, less asked;
  `g_object_ref_sink` and `g_object_unref` added; the window and the mini window distinct objects;
  `ts_about_dialog_new` giving a window open on no window. The thread traced every presenter of the
  kept dialogs: preferences, offer_route, share_port, control_server and the About window are
  presented only through `ts_window_present_dialog`, on the full window (696, 826, 4693, 4703,
  4714), and `switch_window` closes the full window's dialogs before the mini window shows, so none
  is ever open on the mini window and 829 to 833's condition holds. Checked by the thread after the
  run;
- F, files, networks, bus and notifications: a non-NULL `files` or page member lent live (837, 839,
  841, 843, 844), more asked. `files` is set once in `ts_window_new` and cleared to NULL in
  `stop_work` with `g_clear_pointer`, the page set in `ts_window_init` and cleared to NULL in
  dispose the same way, so either is NULL or live at every call, teardown included. The click
  callback lent the whole window replaces part D1's narrower frame. Checked by the thread after the
  run;
- G, the sidebar, sharing and device watch: 851 to 854's translations keep their conversions; 855's
  corrections, as its row lists them (`ts_watcher_due`'s range, `g_strconcat`'s call form, GLib's
  `GPtrArray` layout, typed GTK queries, the notifier clause stating slightly less, the snapshot's
  share, the focus literal lent), assume more or state more or slightly less of memory safety; 856's
  25 are in its docstring, of which its row names GTK's and GLib's premises in more detail and
  caller conditions on the sidebar's rows, devices `ts_peer`s and services `ts_service`s, and counts
  that fit a `size_t`; the rest aren't listed in the report. Checked by the thread after the run as
  far as the rows list them;
- H, start, stop, finalize and init: less for callers (alignment for GTK's casts, live members, the
  parent class's `finalize`); 845 takes `window.h`'s condition, which `main.c` meets, calling
  `ts_window_start_hidden` once, on the window it has just made (440). Checked by the thread after
  the run;
- I, `ts_window_present_dialog`, 512 and 513: the window and mini window apart, a dialog aligned as
  D1's constructors and libadwaita's return it, the share of a dialog already presented coming back,
  which states more. Checked by the thread after the run;
- J, reads, changes and action handlers: 862's `prefs.want_running` holds 0 or 1, as it's a C `bool`
  (`prefs.h` 12); 863's platform data, when non-NULL, is live: `actions.c` holds it with
  `g_variant_ref_sink` in the run (721) and emits "done" (172) before the task and its data go; the
  ping, connection check and page are live when set, as `g_clear_pointer` clears each. Checked by
  the thread after the run;
- K, `apply_snapshot` and `ts_window_logout_confirmed` (865 to 867): missing premises now stated,
  all assuming more, among them device names readable and devices `ts_peer`s, service labels
  readable and Mullvad's elements `ts_peer`s, which `status.h` and `services.h` say (strings never
  NULL, arrays of their counts), and typed results of eleven functions; its `ApplyBack` widened to
  allow the window presented, which says less of the memory-safety result; the rest are in
  `apply_snapshot`'s docstring, not listed in the report. Checked by the thread after the run as far
  as the row lists them.

No further run is planned for the 16: what's open in most is GLib's and GTK's behaviour or files
outside the run's upload.

Review round 1, at #87's 7ebc4d3, found three faults in code the PR changes, each now fixed, and
the rows proved on that code no longer cover this PR's head. They're no longer counted as proved
until a run proves them again; every other row keeps its result:
- `ts_pins_account` in `src/core/pins.c`: a key written anew could be another account's old one
  (the pins entry above). Each new key starts with `%`. Rows 329, 330, 331, 338 and 432 of
  `src/core`'s spec, proved by run 125, no longer cover it; 329's form of the key and 432's
  exception for a missing tailnet's name now say more. Row 332, `append_escaped`, is unchanged.
- `update_exit_node` in `src/ui/preferences.c`: a status listing one stable ID twice gave the
  preferences two exit nodes with it, so that the name chosen needn't be the device used. It offers
  the first alone, as the sidebar does, through the new `ts_status_lists_first` in
  `src/core/status.c`, which has a test; the call in the dialog has none, as it needs GTK. Rows
  644 and 668, proved by run 152, no longer cover it.
- `ts_mullvad_page_update` in `src/ui/mullvad-page.c`: when the list couldn't be built, a country
  kept its `In use` subtitle with every city off. It now clears the countries' subtitles there,
  which the next update that builds the list sets again, as it sets every country's. Rows 645 and
  671, proved by run 152, no longer cover it. No test: the page needs GTK.

The owner's rule that a status listing one stable ID twice keeps the first everywhere then reached
three more lists, which took every device, so that a second device with an ID showed its own name
but stood for the first, the one files, a service's page or an exit node set by that ID reach. Each
now takes only the device `ts_status_lists_first` says is first, which now also counts the Mullvad
node in use first among the peers:
- `ask_where` in `src/ui/files.c`, the devices to send files to. No test: the dialog needs GTK.
  Rows 381 and 462, and item 365's row for `ask_where`, proved by group 2's pass B2, no longer
  cover it.
- `ts_service_hosts` in `src/core/services.c`, a service's hosts, counted and written alike at
  any cap, with a test. No row covers it.
- `find_exit_node` in `src/ui/actions.c`, the exit node named on the command line or over D-Bus,
  where a second device could make a name two exit nodes', or lend its own name to the first, with
  a test. Rows 257, 267, 272 and 308, proved by group 2's pass B, no longer cover it; 267's list of
  the devices searched now says more.
`ts_status_lists_first`, in `src/core/status.c`, has no row yet; it goes with the rows above on
`src/core` to the next run. Review round 3 found that it counted two Mullvad nodes first when
another with the ID of the one in use was listed before it, so that the preferences named one and
the exit node set was the other; it now counts the copy of the one in use, with a test. No other
row changes for it.

Review round 4 found the Mullvad page and the exit node menu still listing a stable ID twice:
`ts_mullvad_build` in `src/core/mullvad.c` made a city of every Mullvad node, so that two nodes with
one ID in two cities gave two switches, the second using the first's node. It now lists only the
nodes `ts_status_lists_first` says are first, which now goes by a node's place in the lists, not its
MagicDNS name; a node is left out when the first peer with its ID isn't Mullvad's, and with every
node left out the list has no countries or cities, which the page and the menu take as none. Tests
cover each case. Rows 372, 373 and 389 of `src/core`'s spec, proved by run 125, no longer cover it;
the rows on its helpers keep theirs, and `mullvad-page.c`'s rows 672 and 673, which take only the
list's shape, stay on condition (below).

The tray's tooltip named the first device flagged as the exit node in use, which, when the second
device with an ID is the one flagged, wasn't the device the rest of Tailspin shows: `exit_node_name`
in `src/ui/tray-status.c` now names the device `ts_status_find_peer` gives for that ID, with a test.
Rows 639, 656, 657 and 659, proved by run 152, no longer cover it, and rows 815, 818, 819 and 820,
proved by run 158, which take `ts_tray_status_text`'s published contract, 639's, as a premise, no
longer count as proved until a run states and proves it again; nor do rows 864, 865 and 867 of run
158, which take `update_tray`'s premises, 865 directly and 864 and 867 through `apply_snapshot`'s.
Of run 158's 66 proved, 58 keep their result, 843, 844, 855 and 856 of them on condition (below).
With the earlier rounds' rows, these 30 rows are out of the proved count, for a change in the code
or contract they state, until a run proves them again: `src/core`'s 329, 330, 331, 338, 372, 373,
389 and 432, and `src/ui`'s 257, 267, 272, 308, 381, 462, item 365's row for `ask_where`, 639, 644,
645, 656, 657, 659, 668, 671, 815, 818, 819, 820, 864, 865 and 867.

The rule for rows that rest on others. A row whose proof took a premise about a function another row
states keeps its result, on condition, while that row, as now worded, still promises every premise
the proof took, exactly as it took it, and is proved again at this head, or itself keeps its result
by this rule, #87 leaving its own code and contract alone, so that each chain ends at rows proved at
this head; it's counted as proved only then, and is listed here until it is. Where that row now
promises a premise only under a narrower condition that every caller at this head meets, the row
keeps its result under that condition, and is listed with it. A row proved before the function it
calls had a row of its own took that function's header comment as it then was, and stays on the same
condition if #87 keeps every promise that comment made. If a premise is no longer promised as the
proof took it, or if what the proof took can't be read, the row is out until a run proves it again.
The thread looked at every function whose code or header comment #87 changes, in the review's fixes
and in those before it (3baa1ca, 9914b30, db35192, 5870e4b, 1d80fa9, 4560d37, 67cb1aa, c016b33,
2a61e64, 00b0d3a and 36811b4), at its callers, and through helpers in the same file, a run covering
those by their bodies; it stopped where a call goes into another file through a function whose code
and header comment #87 leaves alone. A row past that point is on condition if what it stands on is,
and otherwise unaffected. A row whose own words take its input as another function leaves it waits
on that function's row too, until that row is proved at this head or keeps its result by this rule.

The rule's clauses on a row that rests on a row the rule keeps, and on a premise now promised under
a narrower condition, were added after the three runs below, in round 11 of the review: the record
keeps 843 and 844 on 452, itself kept, and rows on 671 and 372 only for statuses as
`ts_status_parse` gives them, which the rule as first worded didn't allow. The counts before the
runs used the first wording. The added clauses would have kept in none of the rows counted out: each
changed in its own code or in a contract its proof took, or its proof's premises can't be read, or
it rests on such a row, and 836's premise now holds only once the configuration is read, which no
caller can ensure.

So rows 815, 818 to 820, 864, 865 and 867 above are out: the run's published statement took
`ts_tray_status_text`'s whole contract, 639, which changed, though they use only its part that
didn't. Also out, so 58 rows in all:
- `src/ui`'s 646, `mullvad_page.toggle_without_node_changes_no_prefs`: run 152's published statement
  took part of it as `ts_mullvad_page_update`'s own contract, whose code d7f6794 changed;
- 313, `use_named_exit_node`, and 316, `on_fetched` in `actions.c`, callers of `find_exit_node`;
  274, `actions.only_listed_changes`, whose own words take its requests as rows 269 to 273 list
  them, 272 among them; and 260, 261, 262, 263, 265 and 266, `actions.c`'s rows on an action's
  whole course or on `on_fetched` by name, which reach `find_exit_node` through
  `use_named_exit_node`;
  461 and 465, `ts_files_send_opened` and `on_chooser_closed`, callers of `ask_where`; and GNOME's
  search, which reaches `ts_pins_account` through `own_state`: 43, 44, 45, 51, 75, 77, 78 and 82,
  and the sidebar's changed functions through `find` and `answer`: 47, 48, 74 and 76.
  They were proved on `main` by runs whose statements of what they took can no longer be read;
- 435, `show_peers`, and 373 and 396, `on_pin_changed`, in `window.c`, which reach
  `ts_pins_account` through helpers in the same file, proved on `main` while `pins.h`'s comment,
  which #87 changes, was what they could take;
- 836, `window.c`'s `ts_window_share_port`: run 158 took as a header fact that
  `ts_client_share_port_async` gives `TS_SERVE_INVALID` for a NULL or empty host, as `client.h` then
  said with no condition; since 3759e50 it says so only once the configuration is read, so the
  premise isn't promised as the proof took it.
These were on condition until the runs below, each waiting on the rows named:
- 672 and 673, the Mullvad page's `list_shape` and `make_rows`, on 372 and 373: the run's published
  statement took the list's layout, which 372 still promises, and nothing on its count of nodes;
- 855 and 856, `watch_devices` and `update_sidebar`, and 339, `main.c`'s `search_state`, and 275, on
  331: the run's published statement took of `ts_pins_account` only that it gives NULL or a new
  string, and 339 reaches it only through `ts_window_get_pins`, which #87 leaves alone with its
  comment, as does 275, `main.c`'s whole-file memory safety, through 339's `search_state`, and
  277, `main.search_callbacks`, which states `search_state`'s pins as `ts_window_get_pins` gives;
- 368, 374, 416, 452 and 453, `window.c`'s rows that reach `ts_mullvad_page_update` through
  `update_content`, on 671: proved before it had a row, they could take only `mullvad-page.h`,
  whose promises #87 keeps; and 843 and 844, whose run's published statement took 452, on 452;
- 376, `ts_window_add_tray`, which reaches `ts_tray_status_text` through `make_tray`, on 659:
  proved before it had a row, it could take only `tray-status.h`, which #87 leaves alone;
- `src/core`'s 374 and 375, `ts_mullvad_clear`, on 373 alone: the run's published statement took
  only the list's two blocks, NULL or allocated and owned, with both counts fitting in them;
- 676, `ts_mullvad_page_free`, on 671, for its words "possibly updated any number of times" only:
  the run's published statement took a page in any state, and no premise on the update;
- 402, `window.c`'s `ts_window_send_opened`, on 461: past the stop, as `ts_files_send_opened`'s code
  and comment are unchanged, but pass B2's request took `files.h`'s functions as runs 72 and 73
  proved them, and 461 is out.
`main.c`'s rows that call `window.c`, among them 337, 342 to 344 and 353 to 356, stand: pass B1's
request took `window.h`'s functions as their comments state them, and #87 keeps every promise in the
comments of those they call, adding to `ts_window_start_hidden`'s only that it's called once, as
`show_window` does. GNOME's search's 46, `ts_search_provider_free.nothing_called_back_after`,
stands: `search-provider.c` is as `main` has it, and the `on_read` its words name is the one for a
cancelled read, which returns before `own_state`, so it reaches nothing #87 changes. `window.c`'s
377, `on_exit_node_changed.only_enabled_through_actions`, stands: its proof took `ts_actions_run` as
`actions.h` states it, which #87 leaves alone with `ts_actions_run`'s code, and its words leave what
an action then sends, and when it refuses a target, to items 267 and 272, claiming nothing of it;
267, restated for a stable ID listed twice, is proved again below.
Superseded by rows that state the same functions at #87's code, each counting as that row does and
not twice: 507 by 855, 387 by 848, 459 by 818, 460 by 819, 479 by 865, 480 by 864, 400 by 844, 401
by 843, 492 by 854, 493 by 836 and 495 by 826. Unaffected: 848 and 366, as `ts_window_init` calls
`update_tray` before there's an icon, so not `ts_tray_status_text`; 835 and 491, as `send_edit`
doesn't reach `update_content`. No proved row covers the other callers of `ts_pins_account`,
`ts_window_get_pins`, `sample_traffic`, `read_account` and `ts_window_set_ssh_user` in `window.c`
and `update_ssh` in `peer-page.c`, nor `exit-node-menu.c` or `service-page.c`, which reach
`ts_mullvad_build` and `ts_service_hosts`, nor the callers of the earlier fixes in `peer-page.c` and
`traffic-graph.c` (the connection's and traffic's texts) or in `offer-route.c`, `share-port.c` and
`rename-share.c` (`ts_account_is_current`); `window.c`'s callers of those and of the dialogs' and
tray's fixes are run 158's rows, at that code, and `ts_window_present_dialog`'s proved callers in
`files.c` are out above. `src/ui`'s 55 and 63, on `search.c`'s rows of a device, take a row
`ts_sidebar_build` wrote and call nothing of it, and 285, 286 and 289, proved at the changed code,
still promise such rows: unaffected, as rows 13 to 16 are, 294 restating `ts_sidebar_group_rows`
with the change, proved.

Rows of `main`'s that state functions #87 changed, and that rows of #87's replace, aren't counted
for this head either, and need no new run: `src/core`'s rows on `ts_sidebar_groups`, `name_shared`
and `ts_sidebar_build`, as the sidebar's first peer with each stable ID (1d80fa9, 67cb1aa) changes
them. Where a status lists an ID twice, rows 8, 18, 28 and 30 no longer hold at this head (Alice's
and Bob's peers with one ID give Alice's group and row alone), nor do 9 to 11 and 17 as far as they
take row 8's grouped devices; and row 12, `ts_sidebar_groups`' memory safety, was proved for
`main`'s code, which didn't look up a stable ID, and row 291 restates it. Spec run 114's rows 285 to
316 state these functions as #87 has them, and run 118 proved them, as above. The counts of rows
held against the whole spec that runs 118 and 125 report are loopd's, which keep `main`'s results.

Before the runs below, that made 58 rows out, 19 on condition, 11 superseded and `main`'s nine
sidebar rows replaced. The runs to prove the 58 again, each on the owner's own card, after a review
round that needs no change to the code: one on `src/core`, for its 8 rows and new rows for
`ts_status_lists_first` and `ts_service_hosts`; one on `src/ui` without `window.c` (A), for the 39
rows of `tray-status.c`, `actions.c`, `files.c`, `preferences.c`, `mullvad-page.c` and
`search-provider.c`, after the first; and one on `window.c` (B), for its 11 rows, once A has proved
639 as restated. A's rows that use `ts_status_lists_first` or `ts_mullvad_build` take the `src/core`
run's statements as premises, and count as proved only if that run proves them as worded.

The `src/core` run, run 163, at 7edf478, proved all 14 of its properties, none refuted or
unresolved: rows 329, 330, 331, 338, 432, 372, 373 and 389 as restated, three new rows on
`ts_status_lists_first` (its result, the consequences `status.h` states, and its memory safety), two
on `ts_service_hosts` (its result and memory safety) and one on its helper `ts_peer_hosts_service`.
It corrected the statements, each correction stating less, the code unchanged: with every Mullvad
node left out, the list's blocks are allocated, with no entries, not NULL; the cases of 389 from
before the filter hold for nodes with distinct stable IDs no peer has; and the results of
`ts_status_lists_first` and `ts_service_hosts`, and which Mullvad nodes 372 and 389 keep, take every
peer's and Mullvad node's stable ID as non-empty, as `ts_status_parse` gives it, while their memory
safety holds for any status. 373 takes `ts_status_lists_first`'s contract, which the run proved from
`status.c`, as a premise. Rows 372 and 389 are prose only, resting on one added assumption, that
`qsort` leaves the array sorted by the comparison's order; 329 is mixed, its "NULL only when memory
runs out" prose, for keys shorter than `SIZE_MAX` bytes. All of it is partial correctness. With 331,
372 and 373 proved at this head and still promising what their proofs took, 672, 673, 374 and 375,
and 855, 856, 339, 275 and 277, keep their result, 672 and 673, on 372's layout, for statuses as
`ts_status_parse` gives them and under 372's `qsort` assumption.

For this run Aristotle moved `src/core`'s Lean project to the current Lean release and Mathlib, and
translated again at 7edf478 only the C files the run needed. In the run's words: "Older rows you
didn't ask me to re-prove were not re-checked and no longer build, so they are left out of the
default build. They need proving again before they count as proved: the other status.c functions,
sidebar groups/rows/build, json, fields, taildrop, tar, notices, watch, netcheck, derpmap, policy,
traffic, relay, prefix, prefs.c's URL routing and control-URL rows, and strbuf.c's JSON row 431."
Those rows stand as their own runs reported them, on the code those runs read, and this run didn't
check them again, so this record isn't one current build of the whole module. None is counted out
for this alone, as the move changes no code they state. `status.c`'s other rows go with group 3's
run on the parsers; the rest stay on their own runs, by the owner's choice.

Run A, run 165, on `src/ui` without `window.c`, at 7edf478, proved all 39 of its rows, none refuted,
with no code changed: `tray-status.c`'s 639, 656, 657 and 659, `preferences.c`'s 644 and 668 and
`mullvad-page.c`'s 645, 646 and 671 as published Lean; `actions.c`'s 13, `files.c`'s 5 and
`search-provider.c`'s 12 as prose only. 639 and 656 are restated for the tooltip's new exit node,
and all four tray rows take `ts_status_find_peer`'s contract, rows 244, 245 and 292, as a premise.
267, 381, 644 and 645 promise more: a stable ID listed twice is searched, offered or listed once, as
the device `ts_status_find_peer` gives, and the Mullvad page's countries are cleared with its
cities; 644's choices, and 645, 646 and 671 whole, are stated for statuses whose stable IDs are all
non-empty, as `ts_status_parse` gives them, so 671 claims no memory safety for any other. The three
Mullvad page rows rest on 372 as run 163 proved it, with its `qsort` assumption, for the list's
layout and names, on 373 for its blocks and for the status left as it was, and on the library
assumption `gettext_spec`. The `files.c` rows take two facts of GTK and libadwaita as assumptions (a
new alert dialog holds its floating reference and only reads its strings; a dialog never presented
is open on no window), and take six of `window.c`'s functions as `window.h` states them, not as
proved of `window.c`: `ts_window_get_files`, `ts_window_get_snapshot`, `ts_window_get_policy`,
`ts_window_toast`, `ts_window_files_changed` and `ts_window_report_files_refused`. All of it is
partial correctness.

The run also found, and proved, that if the window were outside its application when `ask_where`
presents the chooser, nothing would be presented and `asking` would stay set, so later files would
wait unasked. By reading, not by proof, that can't happen: a window is made only by `ts_window_new`,
in its application, with its files made after and `on_window_removed` connected before it returns;
it leaves only through `gtk_window_destroy`, whose removal frees its files in `stop_work`, and every
way into `ask_where` from `window.c` checks the files first.

With 461 and 671 proved at this head and still promising what their proofs took, 402, and 368, 374,
416, 452, 453 and 676, with 843 and 844 on 452, keep their result, the rows on 671 and 843 and 844,
so 400 and 401 with them, for statuses as `ts_status_parse` gives them. In Tailspin as installed,
without the screenshot mode, the window's statuses come only from `ts_status_parse`, which
`client.c` calls on each read; that's a reading, not proved by a run. 461 states as its caller
condition that `ts_files_send_opened` is called on the window's files, and `ts_window_send_opened`
calls it only when the window has them; 671 asks that the update run while the window is updating,
and `update_content` sets that flag around its call. 671 also asks for `ts_window_use_exit_node`'s
contract in every state of the window, while it's updating too, and for the item getters for any
item, which run B didn't show of `window.c` (row 395 states only `ts_window_use_exit_node`'s memory
safety). 671u, which run B proved from the same code and showed to imply 671, asks of the window
only what `window.c`'s own code is proved to give, and its other conditions hold at
`update_content`'s call for those statuses: texts under `INT_MAX`, and the page the one
`ts_window_init` made, kept until dispose; so these rows keep their result through 671u. 376 keeps
its, on 659, which takes `ts_status_find_peer`'s proved contract. So 47 of the 58 rows were proved
again, and `window.c`'s 11 waited on run B.

Run B, run 168, on `window.c`, at 7edf478, proved all 11 of its rows, none refuted, with no code
changed and no header missing; `window.c` gives the same model as the code run 158 proved. 815, 818,
819, 820, 836, 435 and 396 are published Lean; 864, 865 and 867 are prose only, each the published
statement with run 158's one added premise, that `g_object_get_data(window, "tailspin-focus-told")`
gives NULL or `GINT_TO_POINTER(TRUE)`; 373 is mixed. The four tray rows and the tray parts of 864,
865 and 867 take `ts_status_find_peer`'s proved contract as a premise, as run A's 639 names it, with
the same promise. 864, 865, 867 and 435 take the Mullvad page's update not as 671 but as 671u, a
stronger form the run proved from `mullvad-page.c` and showed to imply 671, which asks of the window
only what `window.c`'s own code is proved to give; they state less: when the read worked, every peer
and Mullvad node of its status has a non-empty stable ID, the page's texts are under `INT_MAX`, and
the window's page is the one `ts_window_init` made. 435, 373 and 396 take `ts_pins_account` as
`pins.h` now states it, run 163's 329 and 331; 435 no longer takes `main`'s premise that the
window's account key is a fixed function of the status and preferences, and 373 and 396 take
`ts_settings_set_pinned` as `settings.h` states it, `settings.c` not proved here. 396's "in any
state of the window" is read as any window that meets `apply_snapshot`'s caller conditions. 373
keeps "It sends tailscaled nothing" as worded: in the run's words, "on_pin_changed logs no request,
and every window member that tracks reads is unchanged". The path the run first reported, a failed
pin's toast opening the mini window, which reads, can't be taken: the toast needs a snapshot, and
the mini window reads only without one. 373's limits are those of `main`'s proof: the list's redraw
is stated only as `update_sidebar`'s contract, 856, which leaves the sidebar consistent but doesn't
say which rows show as pinned, and of the Pin button only the action's enabled flag is stated. 836
takes `client.h` as it now reads. Run 158's caveats stay: `g_steal_pointer` on the snapshot's error
(3296) is taken as GLib documents it, though strict ISO C aliasing doesn't define that access, and
864 and 867 hold while the main loop meets `on_fetched`'s condition. All of it is partial
correctness. The run's edit to the documentation in `Spec/UiWindowD2Safety5.lean` moved its later
declarations down by 2 or 3 lines, so the line ranges earlier runs' rows give into it, 829 to 835
among them, are in its earlier published version.

So, with the three runs, all 58 rows are proved again at 7edf478, and the 19 on condition keep their
result, under the conditions above: none is out or on condition now, 11 are superseded, each
counting as the row that supersedes it, and `main`'s nine sidebar rows are replaced. All 66 of run
158's proved rows count again, 864, 865 and 867 under 671u's conditions, and 843 and 844 under
452's.

What a repeated stable ID does elsewhere, as the thread read every use of the status's peers and
Mullvad nodes at this head in Tailspin as installed; `screenshot.c`, which only the test build's
screenshot mode runs, isn't among them. These are the limits kept on purpose:
- the lookups by ID give `ts_status_find_peer`'s device, some of them else the first Mullvad node
  with the ID: the device the lists show. They are `find_node` and `ssh_host_for` in `window.c`,
  `find_exit_node` in `networks.c`, `ts_suggestion_find` in `suggest.c`, `ts_watch_find` in
  `watch.c`, `ts_pins_listed` in `pins.c`, `ts_exit_node_label` in `exit-node-menu.c`,
  `update_settings` and `ts_peer_page_update_files` in `peer-page.c`, `peer_name` and `add` in
  `files.c`, `exit_node_name` in `tray-status.c`, and the sidebar's recommended Mullvad node, for
  the ID its callers pass, the node `ts_suggestion_find` gives, if any; so, when only the second
  device with an ID can take files, the device's page, showing the first, offers no send;
  `recommended_mullvad_node` in `sidebar.c`, as `main` has it, passes over only the peers with the
  ID that offer to be an exit node, so that a call naming the ID of a peer that doesn't, which no
  caller makes, would list a Mullvad node with it as recommended (a reading, not a proof);
- `ts_watch_find` and `ts_watch_listed` in `watch.c` give `ts_status_find_peer`'s device unless
  it's Mullvad's, and then none, so that a device listed after the Mullvad node in use with its ID
  can't be watched;
- the lists that keep each ID's first device go by `first_with_id` in `sidebar.c` and
  `ts_status_lists_first` in `status.c`, as above, and `find_exit_node` in `actions.c` matches a
  name, address or ID only among those;
- `exit_node_in_use` in `suggest.c` gives the ID of the first entry flagged in use, which names
  the same device by ID;
- `node_in_use` in `mullvad.c` takes the first Mullvad node flagged in use, else the first with the
  preferences' ID, without looking at the peers; `ts_mullvad_build` marks its city in use only if
  it lists that node, so that, when the first peer with the ID isn't Mullvad's, no city is in use;
- the lists built on the sidebar's rows, the search's, GNOME's search's, the exit node menu's and
  the window's groups, take the first device, as the sidebar does;
- `ts_traffic_read_status` in `traffic.c` samples each entry by its ID at the read's time, so that,
  of two devices with one ID, only the first's counters are kept: `ts_traffic_sample` refuses the
  second's sample at the same time, and the read returns false, which `window.c` doesn't look at;
  `mark_kept` keeps the ID's samples while either is listed;
- `online_exit_nodes` in `suggest.c` counts each entry, the Mullvad node in use twice, which only
  changes when Tailspin asks `tailscaled` for a suggestion again;
- a device's row in the window and in the search marks it in use from its own entry, as
  `ts_sidebar_section` in `sidebar.c` puts it among the exit nodes and the recommended row in
  `window.c` offers its Use button, so that, when the second device with an ID is the one in use,
  the first's row shows no mark, is among the exit nodes only if it offers to be one, and,
  recommended, offers Use;
- the device's page's Use This Exit Node switch, in `ts_peer_page_update`, is on when its own entry
  is flagged in use or the preferences' ID is its ID, so that it's on for the first device with the
  ID, the one the page shows, when the second is in use; it's shown by that first device alone,
  only when it offers an exit node or is flagged in use, so that, when only the second device with
  the ID does, the page shows no switch; and turning it on asks for the ID, which `find_exit_node`
  in `actions.c` takes as that first device;
- the sidebar shows its Mullvad row while the status lists any Mullvad node, though every one may
  be left out of the page.
The status's parser allows a stable ID listed twice; no fixture, and no answer from `tailscaled`
the thread has seen, lists one.

Review round 1 also found that `accounts.h`, CHANGELOG and the limit on dialogs without an account
said such a dialog acts only while Tailscale is on no account, where a failed read of the accounts
gives none too. The words now say so; the code, kept as the owner chose, and row 636 are unchanged.

### What's still open, at `main`'s 0721c9b

Each entry above was checked against the run records and against `main`'s code at 7837911, and again
at 0721c9b, from which only `tar.c` and `tar.h` differ in `src`: a proof made at a PR's head or an
older commit counts here only where `git diff` from that commit to 0721c9b leaves the functions it
proved as they were, or a later run proved those that changed. Of the 57 entries, 34 are proved
whole at that code, under the assumptions and limits their sections state, one of them only pointing
to another; and 23 have a part still open, each as its entry says:
- The event stream's thread, `src/ui/bus.c`: that a run of its two threads is a run of the model of
  one bus that rows 878 to 882 are proved of, argued in words, and with it that the last holder of
  the shared state, and it alone, frees it.
- `debug_info` and `ts_about_dialog_new` in `src/ui/about.c`: no run.
- `src/ui/client.c`'s reads, sends and transfers: no proof but `get`'s row, `netcheck_thread`'s
  call of the DERP lookups and, since, some of the transfers' rows, as the section on the window
  client's file transfers says, with 38 of them unresolved as worded, row 977 false and row 990
  refuted as worded; the reads and the other sends have no run.
- The window's handlers of `tailscaled`'s answers: what the entry asks, the memory safety of the
  functions no run covers, `ping-run.c`'s, `connection-check.c`'s and `watcher.c`'s among them, and
  rows 778, 796, 799 and 803.
- What the window sends for a change: what the entry asks, the clause on a dialog's account among
  it, row 798, and the memory safety of the functions no row names.
- The dialogs that check what the user types: `control-server.c`, `offer-route.c`, `share-port.c`,
  `rename-share.c` and `file-sharing-page.c`'s functions, with no run.
- The pages' controls: what the entry asks of most of them, `ts_menu_shape` injective among it.
- The requests built from outside input, each argued in words, not proved: that `delete_thread`
  matches the written model its contract, row 991, has since been proved of; that `ts_ping_path`
  gives NULL whenever `inet_pton` refuses the address; and that each builder that allocates gives
  NULL only when memory runs out.
- The tray's menu: its callers' condition on the window, row 797, with rows 760 and 774.
- The tray's icon: the same, `on_tray_activate`, with no run, and the gap on a late registration
  reply, which can't happen at this code.
- GNOME's search: that `window.c` gives `ts_search_row_device` only devices' rows, read, not proved.
- What GNOME's search and the D-Bus calls reach: `ts_window_get_snapshot`, `ts_window_get_pins` and
  `ts_window_shows_offline`, with no run, and row 793.
- The application's actions: `networks.c`'s call, which no run has checked against their callers'
  conditions.
- The actions' export: rows 788, 789 and 760, with row 789's assumption that no caller casts a menu
  back to a `GMenu`.
- The window's actions that take what a caller gives: rows 718, 738, 739, 741, 778, 790, 791, 792,
  795, 796 and 799 to 803, `files.c`'s part of the fact on the dialogs' handlers, `close_hidden`,
  `on_mini_close_request` and four getters, with no run, and `main.c`'s part of `on_mini_window`.
- The command line: `ts_window_new`, row 388, and row 794.
- The notification server: its callers' condition, row 798, with row 774.
- NetworkManager: the window's `ts_window_follow_networks`, `on_system_bus` and
  `ts_window_set_untrusted_exit_node`, with no run, `ts_window_set_network_trust` but for run 79's
  check of its key, row 798, the network's name as text in a rule's notification, and `client.c`'s
  part of the networks' conditions.
- The rest of the network check: row 172's three cases, which the proof can't state.
- A file received: `client.c`'s functions, but for `on_account`, `rename_new` and
  `delete_thread`'s memory safety, proved since: the others' rows are unresolved as worded, or
  proved of a written model only, and row 990 is refuted as worded.
- Which received files are saved without asking: `files.c`'s functions but three, with no run.
- A file sent: `client.c`'s `ts_client_send_file_async` and `send_file_thread`, stated since and
  unresolved as worded; `read_stream` is proved since.
- A folder sent, as a tar archive: the system-call premises run 213's results rest on, published
  only in words; and, argued in words, that the record of calls agrees with the real file system and
  that a folder still a link when next opened makes `walk`, or a read, fail with `ELOOP`.

Rows 788 to 803 are group 6's part D2's, and 718, 738, 739, 741, 760, 774 and 778 its part D1's,
each unresolved: D2's mostly for GLib's or GTK's behaviour or code outside the run's files, with no
further run planned, and D1's 760, 774 and 778 prose checked only by reading, 738, 739 and 741
proved but for each model step's match with its call's contract, which was read, and 718 proved for
`window-policy.c` alone, as those records say. Run 163 moved `src/core`'s Lean project to a newer
Lean, and the earlier rows it didn't take up no longer build there; they stand as their own runs
reported them, as group 6's records say, each counted here only where `main` has the code it proved.
Each result is partial correctness: it holds whenever the call returns.

## HTTP responses

`ts_http_parse_head` and `ts_http_parse_response` in `src/core/http.c`, with the static helpers they
call, at 80a6a9c2 in [#7](https://github.com/horststaley/tailspin/pull/7), a run for CDT-40: 15 of
15 properties proved, none refuted or unresolved. There, `http.c` and `http.h` are as #7 merged
them, as 95af029, which rewrote the parser, and `main` kept them so until
[#44](https://github.com/horststaley/tailspin/pull/44), merged as 79522fe, had both functions keep
where the last ETag header's value is, in two new fields of `ts_http_head` and `ts_http_response`,
which no run checked before run 179, at #91's 6e7a8f5, in the section on replies over the LocalAPI
socket, reading every other header as before, and added `ts_http_build_conditional_request`, which
asks with an If-Match header, to the requests `http.c` writes, which no run proved before run 179
either. `strbuf.c` and `strbuf.h` are the same as on `main`. So
were the Makefile's rules that build the core, until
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
[comment that reports the run](https://github.com/horststaley/tailspin/pull/7#issuecomment-7300843807)
says the code was built with the Makefile's `-D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64` on
x86-64 Linux, with signed `char` and 64-bit `size_t`. Its text stops partway through the first
property, on memory safety and what each call touches: for every `len`, including 0, and every
content of `buf[0, len)`, neither function has undefined behaviour or reads `buf` outside
`[0, len)`, and `ts_http_parse_head` never writes `buf`, writes only `*head`, and leaves `*head`
unchanged on an error. The run's own property list gives all 15. Eight were asked for: each
function's memory safety and result; that once `ts_http_parse_head` gives `TS_HTTP_OK` or
`TS_HTTP_ERR_MALFORMED`, more bytes never change its answer; that `ts_http_parse_response` agrees
with `ts_http_parse_head` on the same bytes, gives `TS_HTTP_ERR_TRUNCATED` for a body shorter than
its Content-Length, and parses an answer of a length the same whatever follows it; and the edge
cases of the head and of a chunked body, among them that a chunked answer cut short gives the same
answer or `TS_HTTP_ERR_TRUNCATED`, never `TS_HTTP_ERR_MALFORMED`. The other seven, which Aristotle
added, give the static helpers' memory safety and results. The comment lists the run's files as
`http.c`, `http.h` and the Makefile, which #7 changed, with `strbuf.c` and `strbuf.h` as context.

The run before, on `ts_http_parse_response` and its seven helpers at 42b3f915a4, which
[#1](https://github.com/horststaley/tailspin/pull/1) merged as 35cea96, covers the parser as it
was before #7: 13 of 13 properties proved, which cover the five properties asked for and the edge
cases listed with them. The first of the five: for every `len`, including 0, and every content of
`buf[0, len)`, there's no undefined behaviour (no out-of-bounds access, signed overflow or invalid
pointer arithmetic), and the function reads and writes only `buf[0, len)` and `*resp`, plus its
own locals and the string literals in `http.c`. The
[comment that reports that run](https://github.com/horststaley/tailspin/pull/1#issuecomment-7300840732)
states that one in full but stops partway through the second of the five; it lists the run's files
as `http.c`, `http.h`, `strbuf.c`, `strbuf.h` and the Makefile.

## JSON

`ts_json_tokenize` in `src/core/json.c` and the twelve static functions it calls, directly or
through each other, at 90e3c43 in [#6](https://github.com/horststaley/tailspin/pull/6), where
`json.c`, `json.h` and the Makefile are the same as on `main` at 9b3f31f: 15 of 15 properties
proved. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/6#issuecomment-7300841664)
says the three properties asked for, below, are proved for `json.c` exactly as it is at that commit,
built with `-std=c11 -D_POSIX_C_SOURCE=200809L` for Linux x86-64, and that each proof covers calls
that return: termination isn't claimed. Its text stops partway through the first of the three and
doesn't say what the 15 cover; it lists the run's files as `json.c`, with `json.h` and the Makefile
as context. `json.c` and `json.h` hadn't changed on `main` since 35cea96 added them until
[#46](https://github.com/horststaley/tailspin/pull/46), merged as 905feee, added
`ts_json_string_holds_nul`, which says whether a string token holds U+0000 without allocating, and
which the tokenizer doesn't call: the thirteen functions the run verified read the same. #46's run,
in the section on sharing a port, had `json.c` as #46 left it, and proved `ts_json_tokenize` memory
safe there, with at least 20 more of its functions, among the rows its comment shows. The Makefile's
rules that build the core hadn't changed either until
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
since #14 merged as 1b1ae95, and so is `strbuf.h`, which the run had as context, with `json.h`,
which [#46](https://github.com/horststaley/tailspin/pull/46) has given only
`ts_json_string_holds_nul`'s declaration, which `ping.c` doesn't call; the Makefile's rules that
build the core have changed since only as #13 and
[#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the HTTP section says.
`ts_ping_parse_seconds` reads a JSON number of seconds as whole microseconds, rounded half up
exactly, and `ts_ping_parse` reads with it the latency in tailscaled's answer to a ping. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/14#issuecomment-7300845826)
says the four properties asked for are proved of `ts_ping_parse_seconds`, with the behaviour of its
two helpers, against the code as written, built as C11 with `_POSIX_C_SOURCE=200809L` and
`_FILE_OFFSET_BITS=64` for Linux x86-64. It states the first two in full: for every `n`, including
0, every content of `s[0, n)`, NUL and non-ASCII bytes among them, and every `int64_t` `max_us`,
there's no out-of-bounds access, signed overflow, invalid conversion or read of an uninitialised
value, and the function reads only `s[0, n)` and writes only `*out_us` and its own locals; and it
returns only `false` or `true`, and when it returns `false`, `*out_us` holds exactly what it held
before. Its text stops partway through the third; it lists the run's files as `ping.c`, `ping.h` and
the Makefile, which #14 changed, with `json.h` and `strbuf.h` as context.

## Tailscale Services

All seven functions in `src/core/services.c`, with their eight static helpers, at 4090883 in
[#15](https://github.com/horststaley/tailspin/pull/15), a run for CDT-46: 22 of 22 properties
proved, none refuted or unresolved. `services.c` reads tailscaled's list of the Tailscale Services
this device can reach, finds one by name, makes its MagicDNS name, and works out which devices host
it for this device. `services.h` is the same on `main` as there since #15 merged as bae1bf8, and so
is `services.c` but for the static `service_from`, which
[#48](https://github.com/horststaley/tailspin/pull/48), merged as 841c81c, has had fail when a
service's key, which names it without a `Name`, couldn't be copied for want of memory, rather than
leave it without a name, and so out of the list, `ts_services_parse` failing then too. #48's run, in
the section on fields when memory runs out, proved both as they are now. Of the run's other files,
[#19](https://github.com/horststaley/tailspin/pull/19), merged as e31ae14, and
[#21](https://github.com/horststaley/tailspin/pull/21), merged as 0344b53, have since changed
`sidebar.c` and `sidebar.h`, [#44](https://github.com/horststaley/tailspin/pull/44) and
[#50](https://github.com/horststaley/tailspin/pull/50) have given `sidebar.h` a constant each for
the sharing pages' rows, and [#51](https://github.com/horststaley/tailspin/pull/51) has translated
`sidebar.c`'s section titles, though none of them has changed `ts_compare_ignoring_case`, the one
function of theirs `services.c` calls. #19 gave `status.h`'s `ts_peer`, which `services.c` reads,
another field, [#27](https://github.com/horststaley/tailspin/pull/27) added a function to
`status.h`, and [#28](https://github.com/horststaley/tailspin/pull/28) gave its `ts_status`, which
`services.c` reads too, another field and added a function; #44 has given `ts_status` this device's
capabilities, and [#49](https://github.com/horststaley/tailspin/pull/49) both structures a field
each, which `services.c` doesn't read, and #50 has added a function; and #19, #21,
[#18](https://github.com/horststaley/tailspin/pull/18), #27 and
[#31](https://github.com/horststaley/tailspin/pull/31) have changed `prefs.h`. Of the run's other
sources and headers, [#46](https://github.com/horststaley/tailspin/pull/46) has added
`ts_json_string_holds_nul` to `json.c` and `json.h`, which `service_from` now calls; #48 has had
`fields.c`'s `ts_field_string` and `ts_field_strings`, which `services.c` calls, fail when a copy
fails for want of memory, as its run proved them, and changed `ts_field_time`, which it doesn't,
`fields.h` saying so; and [#42](https://github.com/horststaley/tailspin/pull/42), #51 and
[#55](https://github.com/horststaley/tailspin/pull/55) have changed `format.c` and `format.h`, which
`services.c` doesn't call. The rest are as they were, and the Makefile's rules that build the core
have changed only as #13 and [#37](https://github.com/horststaley/tailspin/pull/37) changed them,
which the HTTP section says. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/15#issuecomment-7300846851)
says the code wasn't changed, that it was built with
`-std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64` for Linux x86-64, and that the results
are about calls that return: termination isn't claimed. It says the 22 are a property of no
undefined behaviour for each of the fifteen functions, the properties 2 to 7 asked for, and one for
the ticket's selection rules and edge cases. Its text stops partway through the second property, of
`ts_services_parse`, which it says holds whether or not allocations fail: the function reads `json`
only within `[0, len)`, and on `false`, `*out` is zeroed. That's before the caller conditions it
says the first property holds under. It doesn't say what the run assumed of `inet_pton` and
`strdup`, which `services.c` calls and which POSIX, not C11's standard library, defines. It lists
the run's files as `services.c`, `services.h`, `sidebar.h` and `sidebar.c`, which #15 changed, with
`status.h`, `format.h`, `prefs.h`, `taildrop.h`, `json.h`, `json.c`, `fields.h`, `fields.c`,
`format.c`, `strbuf.h`, `strbuf.c` and the Makefile as context.

## Pins and the sidebar

`ts_pins_rank` in `src/core/pins.c`, and `ts_sidebar_build` and `ts_sidebar_search_order` in
`src/core/sidebar.c`, at 6803696 in [#19](https://github.com/horststaley/tailspin/pull/19), a run
for CDT-45: 18 of 18 properties proved, none refuted or unresolved. `ts_pins_rank` gives the first
place a name has in a list of the pinned; `ts_sidebar_build` writes the sidebar's rows: this
device's, the peers' by section, the pinned first, Mullvad's when the status lists its exit nodes,
and the services'; and `ts_sidebar_search_order` gives the order a search lists those rows in, the
pinned first. #19 merged from that commit, as e31ae14. `pins.c` and `pins.h` are the same on `main`,
and so is `ts_sidebar_search_order`, and of the run's context, `services.h`, `taildrop.h`,
`strbuf.h` and `strbuf.c`. [#48](https://github.com/horststaley/tailspin/pull/48) has since changed
`services.c`'s static `service_from` and `fields.h`,
[#46](https://github.com/horststaley/tailspin/pull/46) has added `ts_json_string_holds_nul` to
`json.h`, and [#42](https://github.com/horststaley/tailspin/pull/42),
[#51](https://github.com/horststaley/tailspin/pull/51) and
[#55](https://github.com/horststaley/tailspin/pull/55) have changed `format.h`, none of which the
three functions call. And [#21](https://github.com/horststaley/tailspin/pull/21) has since changed
`sidebar.c` and `sidebar.h`: `ts_sidebar_build`, and `compare_rows` and `service_row`, which it
calls, read otherwise, and `ts_sidebar_entry`, whose rows `ts_sidebar_search_order` reads, has two
more fields; #21's own run, in the next section, verified `ts_sidebar_build` and those it calls as
`main` has them. [#44](https://github.com/horststaley/tailspin/pull/44) and
[#50](https://github.com/horststaley/tailspin/pull/50) have given `sidebar.h` a constant each for
the sharing pages' rows, which `ts_sidebar_build` writes none of, and #51 has translated the section
titles `ts_section_title` gives, in `sidebar.c`, which none of the three calls. #21,
[#18](https://github.com/horststaley/tailspin/pull/18),
[#27](https://github.com/horststaley/tailspin/pull/27) and
[#31](https://github.com/horststaley/tailspin/pull/31) have also changed `prefs.h`, #27 added a
function to `status.h`, which the run had too, and
[#28](https://github.com/horststaley/tailspin/pull/28) a function, and a field to its `ts_status`,
which `ts_sidebar_build` reads; #44 has given `ts_status` this device's capabilities,
[#49](https://github.com/horststaley/tailspin/pull/49) it and `ts_peer` a field each, and #50
`status.h` a function, none of which the three read; and the Makefile's rules that build the core
have changed only as [#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the
HTTP section says. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/19#issuecomment-7300848883)
says the three functions are verified as submitted, with every property asked for in items 1 to 3
and every edge case listed proved, built with the Makefile's
`-D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64 -Isrc`, and that each result is about calls that
return. It states what's proved of `ts_pins_rank`: it returns the least `i < n` with `pinned[i]` not
`NULL` and equal to `name` by `strcmp`, else `TS_PINS_NONE`, which it also returns when `pinned` or
`name` is `NULL`, and it reads only `pinned[0..n-1]` and their strings. Its text stops partway
through what's proved of `ts_sidebar_build`'s writes and completeness; it lists the run's files as
`sidebar.c`, `sidebar.h`, `pins.c`, `pins.h`, `status.h`, `prefs.h` and the Makefile, which #19
changed, with `services.h`, `services.c`, `format.h`, `taildrop.h`, `strbuf.h`, `strbuf.c`, `json.h`
and `fields.h` as context.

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
which these functions read; [#44](https://github.com/horststaley/tailspin/pull/44) has given
`ts_status` this device's capabilities, [#49](https://github.com/horststaley/tailspin/pull/49) it
and `ts_peer` a field each, and [#50](https://github.com/horststaley/tailspin/pull/50) `status.h` a
function, none of which they read. #44 and #50 have also given `sidebar.h` a constant each for the
sharing pages' rows, which `ts_sidebar_build` writes none of, and
[#51](https://github.com/horststaley/tailspin/pull/51) has translated `sidebar.c`'s section titles;
[#48](https://github.com/horststaley/tailspin/pull/48) has changed `services.c`'s static
`service_from` and `fields.h`, [#46](https://github.com/horststaley/tailspin/pull/46) has added a
function to `json.h`, and [#42](https://github.com/horststaley/tailspin/pull/42), #51 and
[#55](https://github.com/horststaley/tailspin/pull/55) have changed `format.h`, none of which these
functions call. The run's other sources and headers are as they were at the run, and the Makefile's
rules that build the core have changed since only as
[#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the HTTP section says.
The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/21#issuecomment-7300850853)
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

Its summary after the list stops partway; it lists the run's files as `sidebar.c`, `sidebar.h`,
`suggest.c`, `suggest.h`, `prefs.c` and `prefs.h`, which #21 changed, with `pins.h`, `pins.c`,
`services.h`, `services.c`, `status.h`, `fields.h`, `json.h`, `format.h`, `taildrop.h`, `strbuf.h`
and the Makefile as context.

## The recommended exit node on main

All of `src/core/suggest.c`'s functions but `ts_suggestion_parse`: `ts_suggestion_clear`,
`ts_suggestion_copy`, `ts_suggestion_find`, `ts_use_exit_node_available`, `ts_suggestion_asked_set`,
`ts_suggestion_asked_clear`, `ts_suggestion_due`, `ts_version_at_least`,
`ts_auto_exit_node_supported` and `ts_is_auto_exit_node`, with the static functions they call,
`find_in`, `online_exit_nodes`, `exit_node_in_use`, `self_id` and `read_number`, at e55426d in
[#35](https://github.com/horststaley/tailspin/pull/35), a run for CDT-41: 20 of 20 properties
proved, none refuted or unresolved. e55426d is on 293b36d, from which it changes only this note. The
run's sources and headers are as `main` has them, but for four headers, none in what these functions
call or read: `format.h`, to which [#42](https://github.com/horststaley/tailspin/pull/42), merged as
8d23958, has added a function, as has [#51](https://github.com/horststaley/tailspin/pull/51), with a
macro, and [#55](https://github.com/horststaley/tailspin/pull/55) a comment; `status.h`, to which
[#44](https://github.com/horststaley/tailspin/pull/44) has added this device's capabilities to
`ts_status`, [#49](https://github.com/horststaley/tailspin/pull/49) a field to it and one to
`ts_peer`, and [#50](https://github.com/horststaley/tailspin/pull/50) a function; `fields.h`, whose
string, strings and time fields [#48](https://github.com/horststaley/tailspin/pull/48) has changed;
and `json.h`, to which [#46](https://github.com/horststaley/tailspin/pull/46) has added a function.
Since the run, [#34](https://github.com/horststaley/tailspin/pull/34), merged as 6b9eb45, and #35,
merged as 0d7940b, have changed only this note, and of the run's files,
[#37](https://github.com/horststaley/tailspin/pull/37) has changed only the Makefile, as the HTTP
section says; [#39](https://github.com/horststaley/tailspin/pull/39), merged as 25f92f8, has since
changed the Makefile's rules that build and link the three tests that start a D-Bus daemon of their
own, [#40](https://github.com/horststaley/tailspin/pull/40), merged as 2ca2e47, the rule that builds
the window of the tests' Tailspin and two comments, adding rules that build, link and run the
watcher's test, and [#41](https://github.com/horststaley/tailspin/pull/41) those that build the ping
test. The PRs since that have changed the Makefile,
[#43](https://github.com/horststaley/tailspin/pull/43),
[#45](https://github.com/horststaley/tailspin/pull/45), #48, #51,
[#52](https://github.com/horststaley/tailspin/pull/52),
[#53](https://github.com/horststaley/tailspin/pull/53), #55 and
[#56](https://github.com/horststaley/tailspin/pull/56), haven't changed the rules that compile the
core.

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
[comment that reports the run](https://github.com/horststaley/tailspin/pull/35#issuecomment-7300858187)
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

Its summary after the list stops partway through what it says of the first property; it lists the
run's files as `suggest.c`, which #35 doesn't change, with `suggest.h`, `status.h`, `format.h`,
`prefs.h`, `prefix.h`, `taildrop.h`, `fields.h`, `json.h`, `strbuf.h`, `prefs.c` and the Makefile as
context.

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
In uses, with its key, so there were eleven items and keys where the run had nine; #18's comes
before the run's last three, which it renumbers. #27 also has `ts_daemon_policy_parse` read
tailscaled's `LoginURL` setting into a new field of `ts_daemon_policy`, and `ts_daemon_policy_sets`
give it for the control server's item; for offering routes it gives nothing. Since then,
[#43](https://github.com/horststaley/tailspin/pull/43) has added `TrustedNetworks`, marking networks
trusted or untrusted in Preferences, [#44](https://github.com/horststaley/tailspin/pull/44) `Serve`
and `Funnel`, sharing a port with the tailnet and with the internet,
[#49](https://github.com/horststaley/tailspin/pull/49) `SSH`, opening a terminal on another device,
and [#50](https://github.com/horststaley/tailspin/pull/50) `Taildrive`, sharing folders: sixteen
items and keys, the five after the eleven, renumbering none. `ts_daemon_policy_sets` gives nothing
for any of the five, #43 naming `TrustedNetworks` among the items it gives nothing for, the other
four reaching its default. `policy.c`'s other functions read the same,
[#46](https://github.com/horststaley/tailspin/pull/46) has added `ts_json_string_holds_nul` to
`json.c` and `json.h`, which `policy.c` doesn't call, the rest of them as they were, #18,
[#21](https://github.com/horststaley/tailspin/pull/21), #27 and
[#31](https://github.com/horststaley/tailspin/pull/31) have changed `prefs.h`, which the run had as
context, #21 adding a field to `ts_prefs`, whose `want_running` `ts_daemon_policy_sets` reads, and
the Makefile's rules that build the core have changed only as
[#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the HTTP section says.
The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/23#issuecomment-7300851822)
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
decision 5, then repeats decision 8 as the list states it; it lists the run's files as `policy.c`,
`policy.h` and the Makefile, which #23 changed, with `json.c`, `json.h` and `prefs.h` as context.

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
comments; [#39](https://github.com/horststaley/tailspin/pull/39) to
[#41](https://github.com/horststaley/tailspin/pull/41) changed rules that build tests, as the
section on the network check's parsers says; and those of the PRs since,
[#43](https://github.com/horststaley/tailspin/pull/43) to
[#56](https://github.com/horststaley/tailspin/pull/56), that have changed the Makefile haven't
changed the rules that compile the core. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/31#issuecomment-7300854796)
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
lists the run's files as `prefix.c` and `prefix.h`, which #31 changed, with the Makefile as context.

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
has also changed comments in `netcheck.h`, as has
[#56](https://github.com/horststaley/tailspin/pull/56), on what the report's
`mapping_varies_by_dest_ip` means. The functions the run verified read the same, and the run's other
sources and headers are as `main` has them. The Makefile's rules that build the core have changed
only as [#37](https://github.com/horststaley/tailspin/pull/37) changed them, and #37 has also added
rules that install Tailspin, both of which the HTTP section says;
[#33](https://github.com/horststaley/tailspin/pull/33), merged as 293b36d, has also changed one of
the Makefile's comments, [#39](https://github.com/horststaley/tailspin/pull/39), merged as 25f92f8,
the rules that build and link the three tests that start a D-Bus daemon of their own,
[#40](https://github.com/horststaley/tailspin/pull/40), merged as 2ca2e47, the rule that builds the
window of the tests' Tailspin and two comments, adding rules that build, link and run the watcher's
test, and #41 those that build the ping test. Those of the PRs since,
[#43](https://github.com/horststaley/tailspin/pull/43) to #56, that have changed the Makefile
haven't changed the rules that compile the core.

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
[comment that reports the run](https://github.com/horststaley/tailspin/pull/34#issuecomment-7300857059)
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

Its summary after the list stops partway through what it says of the second property; it lists the
run's files as `stun.c` and `netcheck.c`, which #34 doesn't change, with `stun.h`, `netcheck.h`,
`derpmap.h`, `strbuf.h` and the Makefile as context.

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
[comment that reports the run](https://github.com/horststaley/tailspin/pull/10#issuecomment-7300844741)
says the three properties asked for, below, are proved for the code as it is, under the assumptions
below as they're stated (the request numbered them 1 to 7; its sixth is the fourth and fifth bullets
here), for any sequence of events in a menu's life, and that they cover calls that return:
termination isn't claimed. It says the run took the app's build, where `TS_DBUS_MENU_MAX_ID` is
`G_MAXINT32`, with `-std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64` on Linux x86-64 and
GCC's implementation-defined behaviour, and compiled the file against GLib 2.84.4's headers, taking
GLib's behaviour to be 2.80's. Its text stops partway through the first of the three: of the GLib
and GDBus argument requirements it lists as checked at each call, it gets only as far as every
string made into a GVariant string being valid UTF-8. It doesn't say what the 42 cover; it lists the
run's files as `dbusmenu.c`, with `dbusmenu.h` and the Makefile as context.

The run before, at 54159b7 in [#8](https://github.com/horststaley/tailspin/pull/8), had
`dbusmenu.c` as it was before #7: 40 of 40 properties proved. It assumed two things this run
doesn't: that a menu gives out at most 2^31 − 1 new IDs, as one more would overflow the counter,
which only grew; and that the menu never holds the last reference to what it follows or to the
connection, so letting go of one runs no code, nor does anything change the menu model or the
actions, or call a function in `dbusmenu.h`, while a rebuild or `ts_dbus_menu_free` runs. This
run lets such code run, as the assumptions below say. Its property 2 spoke of a click after any
pending rebuild, as nothing could change the menu while it rebuilt, and its property 3 also said
that an ID whose key is gone from the menu is never given to an item again. The
[comment that reports that run](https://github.com/horststaley/tailspin/pull/8#issuecomment-7300842727)
says the three properties asked for are proved for the code as submitted, and that they cover
calls that return: termination isn't claimed. Its text stops partway through the first of the
three and doesn't say what the 40 cover; it lists the run's files as `dbusmenu.c`, with `dbusmenu.h`
and the Makefile as context. During that run, in a question the comment doesn't record, Aristotle
said it had only GLib 2.84.4's headers and compiled the file against them.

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
#16 merged as a480eef. The eight functions read the same on `main` but for the messages of
`find_exit_node` and `no_exit_node`, which [#51](https://github.com/horststaley/tailspin/pull/51)
has had gettext translate, changing nothing else of them, and no run has checked translated; and
`ts_search_fold` in `src/ui/search.c`, which they call, reads the same. Since the run,
[#20](https://github.com/horststaley/tailspin/pull/20),
[#23](https://github.com/horststaley/tailspin/pull/23) and
[#21](https://github.com/horststaley/tailspin/pull/21) have changed other parts of `actions.c` and
`actions.h`, as have [#43](https://github.com/horststaley/tailspin/pull/43) and #51, #51 declaring
`ts_action_failure_reason`, and [#56](https://github.com/horststaley/tailspin/pull/56) of
`actions.c`; [#18](https://github.com/horststaley/tailspin/pull/18) added a function to
`accounts.h`, whose labels #51 has had translated. Of the run's context,
[#15](https://github.com/horststaley/tailspin/pull/15),
[#19](https://github.com/horststaley/tailspin/pull/19) and
[#52](https://github.com/horststaley/tailspin/pull/52) have changed other parts of `search.c` and
`search.h`, #15 and #19 of `client.h`, and #23, #21,
[#28](https://github.com/horststaley/tailspin/pull/28),
[#44](https://github.com/horststaley/tailspin/pull/44),
[#45](https://github.com/horststaley/tailspin/pull/45) and
[#50](https://github.com/horststaley/tailspin/pull/50) of `client.h` too; #19 gave `status.h`'s
`ts_peer`, which these functions read, another field,
[#27](https://github.com/horststaley/tailspin/pull/27) added a function to `status.h`, and #28 gave
its `ts_status`, which they read too, another field and added a function; #44 has given it this
device's capabilities, [#49](https://github.com/horststaley/tailspin/pull/49) it and `ts_peer` a
field each, and #50 `status.h` a function, none of which they read; #19, #21, #18, #27 and
[#31](https://github.com/horststaley/tailspin/pull/31) have changed `prefs.h`; #44 has given
`localapi.h`'s response a field and added a function, and #45 another, which they don't call;
[#41](https://github.com/horststaley/tailspin/pull/41) has given `netcheck.h`'s report and options a
field each, which these functions don't read, and changed comments in it, as #56 has; and
[#42](https://github.com/horststaley/tailspin/pull/42), merged as 8d23958, has given `client.h` and
`format.h` a function each, and the snapshot, `TsSnapshot`, a field, which these functions don't
call or read; #51 has given `format.h` another, with a macro, and
[#55](https://github.com/horststaley/tailspin/pull/55) a comment. The run's other headers are as
they were, and the Makefile's rules that build `actions.c` have changed only as #13 and
[#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the HTTP section says.
The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/16#issuecomment-7300847884)
says each of the eight is proved from its own code: properties 1 to 7 for `find_exit_node`, and a
memory-safety and behaviour result for each helper, about calls that return; termination, its
property 8, isn't proved, and as agreed is only an observation. It states the first three in full:
the result is never `&status->self`; a result that isn't `NULL` has `exit_node_option` true; and the
first of `BY_ID`, `BY_ADDRESS`, `BY_DNS_NAME`, `BY_NAME` and `BY_HOST_NAME` under which any searched
device matches decides the result. Its text stops partway through the fourth, and doesn't say what
the run assumed of GLib, which these functions call, or of `ts_status_find_peer`, which
`find_exit_node` calls and whose `status.c` the run didn't have. It lists the run's files as
`actions.c`, `actions.h`, `accounts.h` and the Makefile, which #16 changed, with `client.h`,
`search.h` and `search.c`, and `status.h`, `format.h`, `prefs.h`, `profiles.h`, `taildrop.h`,
`localapi.h`, `derpmap.h`, `netcheck.h` and `ping.h` from `src/core`, as context.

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
other fourteen functions read the same until [#51](https://github.com/horststaley/tailspin/pull/51),
and #21 and #23 also changed `actions.h`. [#36](https://github.com/horststaley/tailspin/pull/36)'s
run, in the next section, verified the four that changed as `main` had them then, and `allowed`,
with eleven of the other fourteen, all but `what`, `run_free` and `ts_actions_error_quark`; the next
section says how eleven of the eighteen have changed since. The run's context is from before
[#19](https://github.com/horststaley/tailspin/pull/19) merged; since then, #19, #23, #21 and
[#28](https://github.com/horststaley/tailspin/pull/28) have changed `client.h`, #19 `search.h`,
[#18](https://github.com/horststaley/tailspin/pull/18) `accounts.h`, #19, #21, #18,
[#27](https://github.com/horststaley/tailspin/pull/27) and
[#31](https://github.com/horststaley/tailspin/pull/31) `prefs.h`, #19, #27 and #28 `status.h`, and
[#41](https://github.com/horststaley/tailspin/pull/41) `netcheck.h`, giving its report and options a
field each, which these functions don't read, and changing comments in it, and
[#42](https://github.com/horststaley/tailspin/pull/42), merged as 8d23958, `client.h` and
`format.h`, adding a function to each, and to the snapshot, `TsSnapshot`, a field, which these
functions don't call or read. Among those changes are fields that #19, #23 and #21 added to the
snapshot, `TsSnapshot`, #21 to `ts_prefs`, #19 to `ts_peer` and #28 to `ts_status`, four structures
these functions read; the rest was as it had been, and the PRs since #42 have changed these headers
as the next section says. The Makefile's rules that build `actions.c` have changed only as
[#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the HTTP section says.
The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/20#issuecomment-7300849869)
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
the run didn't have; and its summary after the list stops partway. It lists the run's files as
`actions.c`, `actions.h` and the Makefile, which #20 changed, with `client.h`, `accounts.h` and
`search.h`, and `localapi.h`, `prefs.h`, `profiles.h`, `status.h`, `format.h`, `taildrop.h`,
`derpmap.h`, `netcheck.h`, `ping.h` and `services.h` from `src/core`, as context.

## Holding Tailspin while an action runs, on main

`start_next`, `allowed`, `finish`, `fail`, `ts_actions_run_for`, `ts_actions_run`, `on_sent`,
`on_fetched`, `send_change`, `send_edit`, `mark_sent`, `use_exit_node`, `use_named_exit_node`,
`switch_account`, `in_tailnet` and `response_error` in `src/ui/actions.c`, sixteen of the functions
that run Tailspin's actions, at 9a7e197 in [#36](https://github.com/horststaley/tailspin/pull/36), a
run for CDT-41: 21 of 21 properties proved, none refuted or unresolved. 9a7e197 is on 0d7940b, from
which it changes only this note. The run's sources and headers were as `main` had them until
[#41](https://github.com/horststaley/tailspin/pull/41) gave `netcheck.h`'s report and options a
field each, which these functions don't read, and changed its comments, and
[#42](https://github.com/horststaley/tailspin/pull/42), merged as 8d23958, added a function each to
`client.h` and `format.h`, and to the snapshot, `TsSnapshot`, a field, which these functions don't
call or read. Since then, [#43](https://github.com/horststaley/tailspin/pull/43) has had
`start_next` emit "started" with the action's platform data too, and changed `actions.h`'s comment
on it; [#51](https://github.com/horststaley/tailspin/pull/51) has had gettext translate the messages
of ten of the sixteen, and those of `what`, `find_exit_node` and `find_account`, which they call,
and `use_named_exit_node` and `switch_account` put what failed before why through the new
`what_and_why` and a translation of "%s: %s", as `fail` now does; and
[#56](https://github.com/horststaley/tailspin/pull/56) has changed one of `switch_account`'s
messages. They change the messages and the signal's arguments, not the steps, the holds and the
results the run's properties are about, and no run has checked the functions as they are now. Of the
run's headers, #51 has also declared `ts_action_failure_reason` in `actions.h`, and translated
`accounts.h`'s labels; [#44](https://github.com/horststaley/tailspin/pull/44) and
[#50](https://github.com/horststaley/tailspin/pull/50) have given `client.h` functions, and
[#45](https://github.com/horststaley/tailspin/pull/45) has replaced `ts_client_fetch_keeping_async`
with `ts_client_fetch_some_async` and added `ts_snapshot_keep_unread`, the three giving the snapshot
fields, none of which these functions call or read, and #44 and #45 `localapi.h` a function each,
#44 its response a field too, likewise; [#52](https://github.com/horststaley/tailspin/pull/52) has
given `search.h` two functions and a macro; #44 has given `status.h`'s `ts_status` this device's
capabilities, [#49](https://github.com/horststaley/tailspin/pull/49) it and `ts_peer` a field each,
and #50 `status.h` a function, none of which they read; #43, #44, #49 and #50 have added the five
items to `policy.h` that the policy's section says, none of them an action's; #51 and
[#55](https://github.com/horststaley/tailspin/pull/55) have changed `format.h`; and #56 has changed
a comment in `netcheck.h`. Through #41, the Makefile had changed only as
[#37](https://github.com/horststaley/tailspin/pull/37) changed it, which the HTTP section says, as
[#39](https://github.com/horststaley/tailspin/pull/39), merged as 25f92f8, changed the rules that
build and link the three tests that start a D-Bus daemon of their own, as
[#40](https://github.com/horststaley/tailspin/pull/40), merged as 2ca2e47, changed the rule that
builds the window of the tests' Tailspin and two comments, adding rules that build, link and run the
watcher's test, and as #41 changed those that build the ping test; the PRs since that have changed
it haven't changed the rules that compile `actions.c`.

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
whose code is the same on `main` but for its messages, which #51 has had translated, and no run has
verified `find_account`. No property is about which change an action sends tailscaled, nor which
exit node or account it picks: the owner left what Tailspin sends tailscaled for a later ticket.

The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/36#issuecomment-7300859304)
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

Its summary after the list stops partway through what it says of the second property; it lists the
run's files as `actions.c`, `actions.h`, `accounts.h`, `client.h`, `policy-file.h` and `search.h`,
which #36 doesn't change, with `localapi.h`, `prefs.h`, `prefix.h`, `profiles.h`, `status.h`,
`suggest.h`, `policy.h`, `format.h`, `taildrop.h`, `derpmap.h`, `netcheck.h`, `ping.h` and
`services.h` from `src/core`, and the Makefile, as context.

## The mini window's exit node picker

Ten of the thirteen functions of `src/ui/exit-node-menu.c`, and that `ts_menu_shape` is injective,
at a02c2db in [#22](https://github.com/horststaley/tailspin/pull/22), a run for CDT-47: 12 of 13
properties proved, one unresolved and none refuted. `exit-node-menu.c` makes the mini window's exit
node picker, a menu, and says what the mini window shows of the exit node in use. a02c2db is a
commit of #22's branch, followed by four that changed neither `exit-node-menu.c` nor
`exit-node-menu.h`, and #22 merged as 5028cb2. Both files read the same on `main` but for the labels
and notes of five of the functions, `ts_exit_node_menu_new`, `exit_node_menus`, `mullvad_menu`,
`append_choice` and `ts_exit_node_label`, which
[#51](https://github.com/horststaley/tailspin/pull/51) has had gettext translate, changing nothing
else of them; no run has checked them translated. Of the run's other files,
[#28](https://github.com/horststaley/tailspin/pull/28) has since changed `client.h`,
[#18](https://github.com/horststaley/tailspin/pull/18) `accounts.h`,
[#27](https://github.com/horststaley/tailspin/pull/27) and #28 `status.h`, #18, #27 and
[#31](https://github.com/horststaley/tailspin/pull/31) `prefs.h`, and #18 and #27 `policy.h`, among
those changes fields that #28 added to `ts_status` and #27 to `ts_daemon_policy`, both held in the
snapshot these functions read; [#41](https://github.com/horststaley/tailspin/pull/41) has given
`netcheck.h`'s report and options a field each, which these functions don't read, and changed
comments in it; [#42](https://github.com/horststaley/tailspin/pull/42), merged as 8d23958, has given
`client.h` and `format.h` a function each, and the snapshot a field, which these functions don't
call or read; [#44](https://github.com/horststaley/tailspin/pull/44) and
[#50](https://github.com/horststaley/tailspin/pull/50) have given `client.h` functions, and
[#45](https://github.com/horststaley/tailspin/pull/45) has replaced `ts_client_fetch_keeping_async`
with `ts_client_fetch_some_async` and added `ts_snapshot_keep_unread`, the three giving the snapshot
fields, none of which they call or read either, and #44 and #45 `localapi.h` a function each, #44
its response a field too; #44 has given `ts_status` this device's capabilities,
[#49](https://github.com/horststaley/tailspin/pull/49) it and `ts_peer` a field each, and #50
`status.h` a function, none of which they read;
[#43](https://github.com/horststaley/tailspin/pull/43), #44, #49 and #50 have added the five items
to `policy.h` that the policy's section says; #44 and #50 have given `sidebar.h` a constant each for
the sharing pages' rows, which `ts_sidebar_build` writes none of; #51 has translated `accounts.h`'s
labels, and #51 and [#55](https://github.com/horststaley/tailspin/pull/55) have changed `format.h`;
and [#56](https://github.com/horststaley/tailspin/pull/56) has changed a comment in `netcheck.h`.
The rest are as they were, and the Makefile, which the run didn't have, builds `exit-node-menu.c` as
it did then, but for what [#37](https://github.com/horststaley/tailspin/pull/37) has changed, which
the HTTP section says. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/22#issuecomment-7300853753)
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
`--screenshot`, to compare the picker shown with the menu it should show. The comment lists the
run's files as `exit-node-menu.c` and `exit-node-menu.h`, which #22 changed, and `client.h`, which
it didn't, with `accounts.h`, and `status.h`, `format.h`, `prefs.h`, `mullvad.h`, `sidebar.h`,
`pins.h`, `services.h`, `profiles.h`, `localapi.h`, `derpmap.h`, `netcheck.h`, `ping.h`,
`taildrop.h`, `suggest.h` and `policy.h` from `src/core`, as context.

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
[#21](https://github.com/horststaley/tailspin/pull/21) and #51 have changed other parts of
`command-line.c`. [#53](https://github.com/horststaley/tailspin/pull/53) has changed
`shows_notifications` and `notify_failure`: in a Flatpak, as `ts_flatpak_sandboxed` in
`src/ui/flatpak.c` says, they ask the desktop's notification portal instead of the server. The run's
properties are of the six as the run had them; #57's run, at the section's end, has checked five of
them as they are, with `capitalize`, and takes `ts_notifier_body_markup` as given. Of the run's
other files, #21, [#43](https://github.com/horststaley/tailspin/pull/43) and #51 have changed
`actions.h`, #51 to declare `ts_action_failure_reason`;
[#18](https://github.com/horststaley/tailspin/pull/18) and #51 `accounts.h`, #51 to translate its
labels; and [#44](https://github.com/horststaley/tailspin/pull/44) and
[#45](https://github.com/horststaley/tailspin/pull/45) `localapi.h`; #53 has changed only
`command-line.h`'s comment on `ts_command_line_notify_failure`, which names the portal now; and the
Makefile's rules that build `command-line.c` have changed only as
[#37](https://github.com/horststaley/tailspin/pull/37) changed them, which the HTTP section says.
The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/25#issuecomment-7300852821)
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
input. Its summary after the list stops partway; it lists the run's files as `command-line.c`,
`command-line.h` and the Makefile, which #25 changed, with `actions.h`, `accounts.h` and
`localapi.h` as context.

#57's run, at 8c8b311, a run for CDT-75, had those five and `capitalize` as #53 left them, as they read on `main`. The
[comment that reports it](https://github.com/horststaley/tailspin/pull/57#issuecomment-7300879351)
counts 70 of 70 properties proved: 6 of them its own, one of each of those six functions; the other 64 are those
the search provider's run on that commit had, its 22 and #56's 42, which the comment lists as that
run's comment does, the run continuing that project, though its files include none of their
sources. It says the five properties asked for are proved of all six functions, of the code as
submitted, for calls that return, translated with `_POSIX_C_SOURCE=200809L` and
`_FILE_OFFSET_BITS=64` against GLib 2.84.4's headers, and that they rest on assumptions it lists,
which what it shows of its summary doesn't give whole. One of them, it says, is that
`ts_notifier_body_markup` escapes text correctly: the run didn't prove its code, so the escaped body
`notify_failure` sends with markup depends on it. Its rows state their conditions, among them an
action in range, an error whose message is valid UTF-8, and a user name, as `g_get_user_name` gives
it, that is valid UTF-8 too. Its six rows, all proved:

- `capitalize`: no undefined behaviour, and nothing left allocated; the text as it was when it's
  empty or not valid UTF-8, an embedded NUL counting as not valid, else its first character
  replaced by its title case, in UTF-8, longer or shorter, and the rest as it was.
- `failure_text`: no undefined behaviour, and nothing allocated; the translation of its own sentence
  for a Tailspin that didn't answer in time and for one that quit before saying how the action went,
  else the error's message.
- `hint`: no undefined behaviour, and nothing left allocated but its result; NULL but for the two
  errors that have advice, else the translated advice, the operator's with the command
  `ts_operator_command` gives in it; valid UTF-8 when the user name is.
- `shows_notifications`: no undefined behaviour, and nothing left allocated; exactly one call, in a
  Flatpak `Get` of the portal's `version` property, else the server's `GetCapabilities`; true
  exactly when it was answered, and markup off in a Flatpak, else exactly when the capabilities hold
  "body-markup".
- `notify_failure`: no undefined behaviour, and nothing left allocated; exactly one call, in a
  Flatpak the portal's `AddNotification` with the ID `FAILURE_ID` and a notification of a title and
  a body alone, else the server's `Notify` with "Tailspin", `replaces_id` 0, no icon, the summary,
  the body, no actions, the hint `desktop-entry` alone and the expire timeout -1. The title and the
  summary are `ts_action_get_failure`'s; the body is the reason `ts_action_failure_reason` gives of
  `failure_text`'s, its first character given its title case unless it starts with "tailscaled",
  then, when `hint` gives advice, a line break and the advice, escaped with
  `ts_notifier_body_markup` exactly when markup is on.
- `ts_command_line_notify_failure`, under `notify_failure`'s conditions: no undefined behaviour, and
  nothing left allocated; `shows_notifications`' one call, then at most `notify_failure`'s, only
  when the first was answered, the body escaped exactly when the server reads markup, which it never
  does in a Flatpak.

Its summary after the list stops partway through what it says of `failure_text`; it lists the run's
files as `command-line.c`, `command-line.h`, `notifier.c`, `notifier.h`, `flatpak.c`, `flatpak.h`,
`actions.h`, `accounts.h` and `client.h` from `src/ui`, none of which #57 changed, with `derpmap.h`,
`drive.h`, `format.h`, `localapi.h`, `netcheck.h`, `ping.h`, `policy.h`, `prefix.h`, `prefs.h`,
`profiles.h`, `serve.h`, `services.h`, `status.h`, `suggest.h` and `taildrop.h` from `src/core`, and
the Makefile, as context.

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
which [#41](https://github.com/horststaley/tailspin/pull/41) has changed. Of the PRs since,
[#43](https://github.com/horststaley/tailspin/pull/43) to
[#56](https://github.com/horststaley/tailspin/pull/56), those that have changed the Makefile have
changed neither the rule that compiles `tray-icon.c` nor those that build its test. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/32#issuecomment-7300855989)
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

Its summary after the list stops partway through what it says of the second property; it lists the
run's files as `tray-icon.c`, `tray-icon.h` and the Makefile, which #32 changed, and no others.

## Sizes, rates and times

`ts_format_bytes`, `ts_format_rate` and `ts_format_ago` in `src/core/format.c`, which give a count
of bytes, a rate and the time since an event as people read them, with `ts_format_trim` and the
static `finish`, `format_bytes` and `plural_count`, at 6f5c3db in
[#55](https://github.com/horststaley/tailspin/pull/55), a run for CDT-75: 10 of its 28 properties,
all proved. `format.c`'s other functions, `ts_time_parse_rfc3339` and the static `parse_digits`,
`is_leap_year`, `days_in_month` and `days_from_civil`, weren't part of it;
[#48](https://github.com/horststaley/tailspin/pull/48)'s run, in the section on fields when memory
runs out, has rows on their contracts. The other 18 are of `src/core/drive.c`, and of the functions
of `json.c` and `strbuf.c` it calls, in the section on Taildrive's shares. #55 merged from that
commit, as 6ffab7d, and `format.c` and `format.h` read the same on `main`, as do the run's other
files, but for comments in the Makefile, which
[#56](https://github.com/horststaley/tailspin/pull/56) has changed.

Two runs before it had these functions as they were then.
[#39](https://github.com/horststaley/tailspin/pull/39)'s, at 4ceb07d, a run for CDT-71, had
`ts_format_bytes` as `main` had it, in English alone: 3 of 3 properties proved. That for every
`int64_t` count and every `size` of 1 or more there's no undefined behaviour, and, `errno` aside, it
writes only within `buf[0, size)`, leaving a NUL-terminated string shorter than `size`; that its
text, before `snprintf` cuts it, is at most 8 characters, so that the callers' 32-byte buffers never
cut it; and what the text is. The
[comment that reports that run](https://github.com/horststaley/tailspin/pull/39#issuecomment-7300860378)
lists its files as `format.c`, which #39 didn't change, with `format.h` as context, and the
Makefile, which #39 changed. [#51](https://github.com/horststaley/tailspin/pull/51) then had the
three functions give their text through gettext, and cut it at a character's edge with the new
`ts_format_trim`, so that a translation cut short stays UTF-8; its run, at bfcc3c0, a commit of
#51's branch from before it was rewritten, a run for CDT-69, had `format.c` as #51 merged it, as
21b7e7b: 8 of 11 properties proved, 3 unresolved, none refuted, labelled COMPLETE_WITH_ERRORS,
"Review Suggested". The unresolved three were the same property for each of the three functions:
that there's no undefined behaviour, and that `buf` ends up holding a NUL-terminated string that
ends with no incomplete UTF-8 sequence. The run proved it only taking each gettext result to be its
msgid, or a valid UTF-8 translation with the same printf conversion specifications, shorter than
2^30 bytes, a limit the comment says the request hadn't approved, and what its text shows doesn't
say why. #55's description gives the cause it fixed: the code took `snprintf`'s result for granted,
and C lets `snprintf` fail for a text longer than `INT_MAX` bytes, leaving the buffer as it may,
without its NUL. The
[comment that reports that run](https://github.com/horststaley/tailspin/pull/51#issuecomment-7300873726)
lists its files as `format.c`, `format.h`, `i18n.h` and the Makefile, which #51 changed.

#55 has the three functions check `snprintf`'s result: each hands it to `finish`, which writes ""
when it's negative, and otherwise trims as `ts_format_trim` does; `ts_format_rate` writes "" too
when its size's `snprintf` fails, through `format_bytes`, which says whether it did. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/55#issuecomment-7300875953)
says all eight properties asked for are proved, of the code as submitted at 6f5c3db, with no
changes, and that the results are about calls that return; what it shows of its summary doesn't say
what the run assumed. Its rows take an `snprintf` to fail exactly when its text would be longer than
`INT_MAX` bytes, translations of any length included, and give the English text for when gettext
returns its msgid. It lists these ten rows of `format.c`, all proved:

- `ts_format_bytes`, `ts_format_rate` and `ts_format_ago`, for every input (NaNs, both infinities,
  `INT64_MIN`, `INT64_MAX` and `TS_TIME_NONE` among them) and every `size`, 0 and 1 among them: no
  undefined behaviour, including no conversion of a `double` to an integer out of its range; nothing
  in `buf` read or written for a `size` of 0; and otherwise a NUL-terminated, valid UTF-8 string in
  `buf[0, size)`: "" when an `snprintf` the call made failed, which happens exactly when its text
  would be longer than `INT_MAX` bytes, either of `ts_format_rate`'s two among them, and else the
  text cut to `size - 1` bytes and trimmed, which may be "" too. Translations may be of any length.
- Untranslated, the three give the English text, cut to the `size - 1` bytes that fit: "512 B",
  "1.0 kB" for 1000 and 1049, "1.1 kB" for 1050, "9.2 EB" for `INT64_MAX`, "0 B" for negative
  counts; "0 B/s" for NaN, for a negative rate and for one under half a byte a second, "9.2 EB/s"
  for +infinity; "Never", "Just now", "2 minutes ago", and "106751991167300 days ago" for `then`
  `INT64_MIN + 1` and `now` `INT64_MAX`; their `snprintf` calls never fail then.
- `ts_format_trim`, as #51's run stated it: with `size` 0 it does nothing; otherwise, with
  `buf[0, size)` holding a NUL-terminated string, it ends the string at the first byte of its last
  character when that character was cut short, and changes nothing else, so that UTF-8 cut at any
  byte stays UTF-8. `finish` returns whether `snprintf` succeeded, writes "" when it failed, and
  otherwise trims; `format_bytes` returns false exactly when its `snprintf` failed; and
  `plural_count`, for a count of 1 or more, gives the count below a million, else its last six
  digits plus a million, a number from a million to two million less one, congruent to the count
  modulo a million.

Its summary after the list stops partway through what it says of `format.c`; it lists the run's
files as `format.c`, `format.h`, `drive.c`, `drive.h` and the Makefile, which #55 changed, with
`i18n.h`, `json.h`, `json.c`, `strbuf.h` and `strbuf.c` as context.

## Devices watched

`ts_peer_path`, `ts_watch_start`, `ts_watch_pause` and `ts_watch_read` in `src/core/watch.c`, with
the static `lasted`, at 3180e29 in [#40](https://github.com/horststaley/tailspin/pull/40), a run for
CDT-56: 5 of 5 properties proved, none refuted or unresolved; `watch.c`'s other functions,
`ts_watch_shows`, `ts_watch_find` and `ts_watch_listed`, weren't part of it. `watch.c` follows a
device the user watches from read to read: whether it's online, and which way traffic to it goes,
directly, through a peer relay or through a DERP server, and tells a change once it has lasted, so
that one undone sooner isn't told. #40 merged from that commit, as 2ca2e47. Since then,
[#45](https://github.com/horststaley/tailspin/pull/45), merged as c242562, has added `ts_watch_due`
and its static `lasts_at` to `watch.c`, declaring `ts_watch_due` in `watch.h`, which give the time
an awaited change will have lasted, and no run has checked; the five functions the run verified read
the same. Of the run's context, [#44](https://github.com/horststaley/tailspin/pull/44),
[#49](https://github.com/horststaley/tailspin/pull/49) and
[#50](https://github.com/horststaley/tailspin/pull/50) have given `status.h` fields and a function,
none of which these functions read, and [#42](https://github.com/horststaley/tailspin/pull/42) and
[#51](https://github.com/horststaley/tailspin/pull/51) have each given `format.h` a function they
don't call, #51 with a macro, and [#55](https://github.com/horststaley/tailspin/pull/55) a comment.
The Makefile has changed since, but not its rules that compile the core. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/40#issuecomment-7300861452)
says the eight properties asked for are proved of the code as submitted, built as the Makefile
builds the core, on x86-64 Linux, with strict aliasing, relying on how GCC and Clang convert a
negative `int64_t` to a `uint64_t`, for calls that return. During the run, Aristotle found
`prefix.h`, which `prefs.h` includes, missing from its files; the request's author pasted it, and
the run used it unchanged. It lists the five as Aristotle states them, all proved:

- `ts_peer_path` reads only a peer's `online` and `active`, and the first byte of its `cur_addr`,
  `peer_relay` and `relay`, and gives no way for a peer offline or inactive; otherwise directly when
  it has a current address, else through a peer relay when it has one, else through DERP when it has
  a region, else none.
- `lasted` has no undefined behaviour for any `int64_t`, `now - since` computed without overflow,
  and is true exactly when `now` is at least `since` and `now - since` at least `hold`, as
  mathematical integers.
- `ts_watch_start` sets the state told to the peer's `online`, the way told to none, and awaits no
  change; `ts_watch_pause` keeps what was told and awaits no change.
- `ts_watch_read`, for any `now` and `hold`, and any watch reached from `ts_watch_start` through any
  calls of `ts_watch_read` and `ts_watch_pause`: no undefined behaviour, nothing touched but the
  watch and the peer's fields `ts_peer_path` reads, and a result that never tells online and offline
  together, nor a way with offline. It tells online, or offline, exactly when the peer's state
  differs from the one told, and the calls showing it since the first one, with no pause and none
  showing the state told, have lasted `hold`; then that state is told. It tells a way exactly when
  the way told isn't none, and the peer's way differs and has lasted `hold` likewise; then that way
  is told. With no way told, a way that has lasted becomes the way told, though the result doesn't
  tell a way.

Its summary after the list stops partway; it lists the run's files as `watch.c`, `watch.h` and the
Makefile, which #40 changed, with `status.h`, `format.h`, `prefs.h` and `taildrop.h` as context.

[#73](https://github.com/horststaley/tailspin/pull/73), for CDT-86, has changed `ts_watch_start`,
`ts_watch_pause`, `ts_watch_read` and `ts_watch_due` since, so that a sleeping laptop's brief wakes
aren't told: a device coming online is told once it has lasted `idle_hold`, or `hold` once a read
since found it in use, with a way known; going offline and the ways still last `hold`.
`ts_peer_path`, `lasted` and `lasts_at` read the same. #73's run for CDT-86, at cbfda2a, checked
them: 143 of 155 properties proved, 12 unresolved, none refuted; #73's commits after cbfda2a change
only this document. It checked the 11 properties of `src/core`'s spec stated for this change, rows
139 to 149 of the spec run that `src/core/aristotle-spec.md` names: all 11 held. The 12 unresolved
are CDT-77's and CDT-81's rows on `status.c`, `sidebar.c`, `taildrop.c` and `tar.c`, which #73
doesn't change.

The [comment that reports the
run](https://github.com/horststaley/tailspin/pull/73#issuecomment-7448293928) labels it COMPLETE,
and says each of the 11 has a machine-checked proof about `watch.c`'s code, for calls that return:
the functions have no loops or recursion, but their ending wasn't proved apart. They state that
`ts_watch` gains `online_used`, and `ts_watch_read` and `ts_watch_due` `idle_hold`, with the rest of
the interface as on `main`. `ts_watch_read` has no undefined behaviour for any `now`, `hold` and
`idle_hold`, on any watch reached from `ts_watch_start` through its calls and `ts_watch_pause`, and
never tells online and offline together, nor a way with offline. It tells going offline, and the
ways, as #40's properties have them. It tells coming online once the device has been read online for
`idle_hold`, or for `hold` once a read of that wait found it in use, whichever comes first. A wake
read online but never in use, ended before `idle_hold`, tells nothing, nor does its going offline
after, however many there are. Every end of a wait clears `online_used`. `ts_watch_due` gives the
time a read then tells the change awaited, a read before it telling nothing but at the first read to
find the device in use. `ts_watch_start` and `ts_watch_pause` await nothing. And the ticket's edge
cases go as those say. `watch.c`'s functions CDT-86 doesn't change, `ts_watch_shows`,
`ts_watch_find` and `ts_watch_listed`, were taken to meet contracts that describe `main`'s code, not
checked again.

## Why a connection is relayed

`ts_relay_cause_of` in `src/core/relay.c`, with its static `regions_v4`, and `ts_relay_describe`, at
7652e90 in [#41](https://github.com/horststaley/tailspin/pull/41), a run for CDT-57: 11 of 11
properties proved, none refuted or unresolved. `ts_relay_cause_of` gives the likely reason a
connection to another device is relayed, from this device's network check: UDP blocked, a hard NAT,
whether or not the router was asked about port mapping, no port mapping on the router, or none it
can tell; and `ts_relay_describe` gives each reason's title, explanation and suggestion for people.
7652e90 is a commit of #41's branch from before it was rewritten, and #41 merged as 8999570, with
`relay.c`, `relay.h`, `netcheck.h` and `derpmap.h` as the run had them, and the Makefile but for
what [#40](https://github.com/horststaley/tailspin/pull/40), merged first, changed: the rule that
builds the window of the tests' Tailspin and two comments, adding rules that build, link and run the
watcher's test. Since then, [#51](https://github.com/horststaley/tailspin/pull/51) has marked the
texts for translation, and [#56](https://github.com/horststaley/tailspin/pull/56), merged as
b01cba4, has reworded the hard NAT's two explanations and no port mapping's, as the network check
compares the address and the port, and added `ts_relay_address_varies`, which the Network group
shows and no run has checked; the three functions the run verified read the same, and the five
explanations still differ from each other. #51 has had `relay.h` say that `ts_relay_describe`'s
texts are in English, for gettext to translate, and #56 has declared `ts_relay_address_varies`
there, and reworded its comments on the hard NAT, on no port mapping and on `ts_relay_cause_of` as
it reworded the texts; #56 has also changed a comment in `netcheck.h`, which the run had. The
Makefile has changed since, but not its rules that compile the core. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/41#issuecomment-7300864812)
says all the properties asked for are proved of the code as of that commit, unchanged, built as the
Makefile builds the core, on Linux x86-64, for calls that return, with no external library involved.
It lists the 11 as Aristotle states them, all proved:

- No undefined behaviour in `ts_relay_cause_of`, for no report, or a report whose flags and found
  values are in range and whose latencies are `NULL` or readable, reading only the fields its result
  depends on and writing nothing but its locals; in `regions_v4`, which gives exactly the number of
  regions that answered over IPv4, 0 without latencies; and in `ts_relay_describe` for any value a
  `ts_relay_cause` can hold, out of range and negative ones among them, which gives the unknown
  reason's text for any value but the five, whose explanations all differ from each other.
- `ts_relay_cause_of`'s result, exactly what the run's model, `causeOf`, gives: no reason without a
  report; UDP blocked without a STUN answer, when a request was sent and no reply came over UDP,
  else none; none without an answer over IPv4, or with a router that maps ports; a hard NAT, the
  router asked or not, when the address varies with the server; no port mapping when it doesn't,
  servers of two regions or more having answered over IPv4, and the router was asked; else none. And
  that the result depends on those fields alone, and on whether a reply came over UDP only without a
  STUN answer.

Its summary after the list stops partway through what it says of the first property; it lists the
run's files as `relay.c`, `relay.h`, `netcheck.h` and the Makefile, which #41 changed, with
`derpmap.h` as context.

## Each device's traffic

All of `src/core/traffic.c`'s functions that sample a device's counters and give its traffic over
the hour, `ts_traffic_new`, `ts_traffic_sample`, `ts_traffic_keep`, `ts_traffic_read_status`,
`ts_traffic_get_hour`, `ts_traffic_slice_has_rate` and `ts_traffic_slice_rate`, with the static
functions they call, at 29cb640 in [#42](https://github.com/horststaley/tailspin/pull/42), a run for
CDT-59: 19 of 19 properties proved, none refuted or unresolved; `traffic.c`'s other functions,
`ts_traffic_free`, `ts_traffic_scale`, `ts_traffic_format_scale` and `ts_traffic_describe`, with the
static `whole_bytes` and `span_text`, weren't part of it. `traffic.c` keeps an hour of each device's
byte counters, as the window samples them at each read, in memory alone, and gives a device's
traffic in slices of 30 seconds, with its peaks and its rates now, for the graph on its page.
29cb640 is a commit of #42's branch from before it was rewritten, and #42 merged as 8d23958, with
the run's sources and headers as the run had them, and the Makefile but for what
[#40](https://github.com/horststaley/tailspin/pull/40), merged first, changed, as the section on why
a connection is relayed says; those functions read the same on `main`.
[#51](https://github.com/horststaley/tailspin/pull/51) has since had the summary for screen readers
and the graph's scale, which the run didn't cover, given through gettext; and
[#55](https://github.com/horststaley/tailspin/pull/55) has reworded `traffic.h`'s comments on
`ts_traffic_sample` and `ts_traffic_get_hour`, to say what the run found when memory runs out, as
below. Of the run's other files, #51 and #55 have changed `format.c` and `format.h`, as the section
on sizes, rates and times says, and [#44](https://github.com/horststaley/tailspin/pull/44),
[#49](https://github.com/horststaley/tailspin/pull/49) and
[#50](https://github.com/horststaley/tailspin/pull/50) have given `status.h` fields and a function,
none of which these functions read. The Makefile has changed since, but not its rules that compile
the core. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/42#issuecomment-7300862480)
says the five properties asked for are proved of the code as submitted, built with the Makefile's
settings, `-std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64 -DTS_VERSION="0.1.0" -Isrc`,
for calls that return, each contract keeping an invariant: the devices sorted by their IDs, each
device's sample times increasing and in range, its counters 0 or more, at most 4096 samples, no more
samples than room for them, and the latest read's time. And it says one case of running out of
memory didn't match `traffic.h`'s wording, though its explanation is past where its text stops. The
row on `ts_traffic_sample` says that the latest read's time becomes the later of it and `now`, and
that when memory runs out the result is false with no other change, but for a device new to the
history, which may stay in it without samples;
[#55](https://github.com/horststaley/tailspin/pull/55)'s description, and the code, say that the
call makes `now` the latest read's time, when it's later, before it looks for room. #55 fixed
`traffic.h`'s wording, not the code. The comment lists the 19 as Aristotle states them, all proved:

- `ts_traffic_sample`, for any time and counters, `INT64_MIN` and `INT64_MAX` among them: a time out
  of range changes nothing; otherwise the latest read's time becomes the later of it and `now`; a
  sample not after the device's last is left out; else the device's samples take it, as late when
  it's more than `TS_TRAFFIC_GAP_MAX` after the last, negative counters as 0, those older than the
  hour dropped but the last of them, at most 4096 kept, an idle sample between two folded but never
  across a late one, and a new device added in its place in the order. When memory runs out, it
  returns false with nothing else changed but a device new to the history, which may stay, without
  samples.
- `ts_traffic_keep` keeps exactly the devices among those listed, in order, with their samples;
  `ts_traffic_read_status` samples each peer, then each of Mullvad's exit nodes but the one in use,
  raises the latest read's time to `now`, when it's in range, and forgets devices only while
  `tailscaled` runs with this device's details, keeping exactly those it lists; and `ts_traffic_new`
  gives an empty history or `NULL`.
- `ts_traffic_get_hour`, where neither `id` nor the hour points into the history's memory, nor `id`
  into the hour, fills the hour with exactly what the run's model, `hourModel`, computes, in the
  code's own `double` arithmetic: at most `TS_TRAFFIC_SLICES` slices from the hour's start to the
  latest read, each covered for no more than its length, with no negative traffic; peaks at least
  each slice's rate and the rates now; and bytes only from steps whose second sample starts no run.
- No undefined behaviour in each of the static functions, under the conditions its row states, among
  them a divisor above 0 for `floor_div`, and buffers that don't overlap the history for `find` and
  `rates_now`, each with the result its row states: `find`, `room_for_one_more`, `find_or_add`,
  `device_clear`, `forget_unkept`, `mark_kept`, `floor_div`, `starts_run`, `spread`, `rates_now`,
  `drop_oldest` and `drop_old`; and in `ts_traffic_slice_has_rate` and `ts_traffic_slice_rate`,
  which never divides by 0.

Its summary after the list stops partway; it lists the run's files as `traffic.c`, `traffic.h`,
`format.h` and `format.c`, which #42 changed, with `status.h`, `prefs.h`, `prefix.h`, `taildrop.h`,
`strbuf.h`, `strbuf.c` and the Makefile as context.

## Exit node by network

All of `src/core/netrules.c`: `ts_network_key`, `ts_network_key_parse`, `ts_netrule_decide` and
`ts_netrule_exit_node_changed`, with the static `id_max`, `hex_value` and `or_empty`, at c48c02f in
[#43](https://github.com/horststaley/tailspin/pull/43), a run for CDT-54: 12 of 12 properties
proved, none refuted or unresolved; c48c02f is a commit of #43's branch from before it was
rewritten. `netrules.c` names the Wi-Fi networks and wired connections the user marks trusted or
untrusted, as keys of the settings, and decides, as the computer joins one, whether to turn the exit
node chosen on, or off. #43 merged as d925829, with `netrules.c` and `netrules.h` as the run had
them, and they read the same on `main`; of the run's context, #43's merge had `format.h` as
[#42](https://github.com/horststaley/tailspin/pull/42) changed it, which the run's commit didn't
have yet, adding a function these don't call, as
[#51](https://github.com/horststaley/tailspin/pull/51) has since, with a macro, and
[#55](https://github.com/horststaley/tailspin/pull/55) a comment, and
[#44](https://github.com/horststaley/tailspin/pull/44),
[#49](https://github.com/horststaley/tailspin/pull/49) and
[#50](https://github.com/horststaley/tailspin/pull/50) have given `status.h` fields and a function,
none of which these read. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/43#issuecomment-7300865881)
says the nine properties asked for are proved of the code as submitted, for calls that return,
without claiming termination or freedom from leaks. It lists the 12 as Aristotle states them, all
proved:

- `ts_network_key` has no undefined behaviour for any kind, length and ID, reading the ID only
  within its length and writing only within the key's 199 bytes; it refuses, with "", no ID, an
  empty one, a kind out of range, and an ID longer than 32 bytes for Wi-Fi or 64 for a wired
  connection; and otherwise writes "wifi:" or "wired:", then the ID, each byte from 0x20 to 0x7E but
  `%` as itself and the others as `%` and two hex digits.
- `ts_network_key_parse` has no undefined behaviour for any key, reading it only to its NUL; it
  takes exactly a key of either kind whose rest decodes to 1 byte or more, and no more than the
  kind's limit, writing only what it read, and nothing when it refuses one. A key written is read
  back as the same kind and bytes; a key it takes, written again with `ts_network_key`, reads back
  the same; and a key `ts_network_key` wrote is written again unchanged.
- `ts_netrule_decide`: nothing for a network neither trusted nor untrusted; on a trusted one, the
  exit node off when one is in use; on an untrusted one, nothing without an exit node chosen, the
  Automatic choice when that's the one chosen and not already in use, and else the chosen exit node,
  unless it's already in use.
- `ts_netrule_exit_node_changed` is true exactly when the automatic choice differs from the one
  seen, or both are none and the exit node differs.
- `id_max` gives a kind's most bytes, 32 for Wi-Fi and 64 for a wired connection, and 0 for any
  other kind; `hex_value` a hex digit's value, in either case, else -1; and `or_empty` its text, or
  "" for `NULL`.

`ts_netrule_decide`'s row states its result through `ts_prefs_uses_exit_node`,
`ts_prefs_uses_auto_exit_node` and `ts_is_auto_exit_node`, of `prefs.c` and `suggest.c`, which the
run didn't have, and the comment doesn't say what it took of them. Its summary after the list stops
partway; it lists the run's files as `netrules.c` and `netrules.h`, which #43 changed, with
`prefs.h`, `prefix.h`, `suggest.h`, `status.h`, `format.h` and `taildrop.h` as context.

## Sharing a port

`src/core/serve.c`, with the functions of `src/core/json.c` it reaches, at cc28b56 in
[#46](https://github.com/horststaley/tailspin/pull/46), a run for CDT-53: 102 of 102 properties
proved. `serve.c` reads what this device shares through Tailscale Serve, with the tailnet, and
Funnel, with the internet, from `tailscaled`'s serve configuration; writes the edits that share a
local port, or stop a share, keeping the rest of the configuration as it is; gives a share's link;
and says whether a share is allowed, as `tailscaled`'s HTTPS certificates, Funnel and its ports have
it. [#44](https://github.com/horststaley/tailspin/pull/44) added it, and #46 merged from that
commit, as 905feee: `serve.c`, `serve.h`, `json.c` and `json.h` read the same on `main`.

#44's own run, at bc21dca, a commit of #44's branch from before it was rewritten, also a run for
CDT-53, proved 99 of its 102 properties and refuted 3, none unresolved. Two refutations were of the
code. One was when memory runs out: `ts_share_allowed` could allow Funnel when an allocation failed
while `ts_funnel_ports` read the tailnet's Funnel ports, as it then skipped the query pair as for a
bad escape and could read a later `ports`; #44 fixed it before it merged, as 79522fe, so that
`ts_funnel_ports` gives NULL then and Funnel is refused. The other was an edit answering
`TS_SERVE_MALFORMED` rather than `TS_SERVE_NOMEM` when a string's copy failed for want of memory, as
the static `string_failure` told U+0000 from a lack of memory by a probe copy of "" that could still
succeed: #46 fixed that, with the new `ts_json_string_holds_nul` in `json.c`, which `copy_string`
asks before it copies, so that a copy that fails failed for want of memory alone. The third was the
wording's fault: property 2's last clause said the parser refuses U+0000 in any handler's string,
but it reads only the strings it serves, as `tailscaled` does, and copies the others byte for byte.
#44's description says which is which, and the
[comment that reports that run](https://github.com/horststaley/tailspin/pull/44#issuecomment-7300863622)
lists its files as `serve.c`, `serve.h` and `status.h`, which #44 changed, with `format.h`,
`prefs.h`, `prefix.h`, `taildrop.h`, `suggest.h`, `json.h`, `strbuf.h`, `fields.h`, `json.c`,
`strbuf.c`, `fields.c`, `suggest.c` and the Makefile as context.

The
[comment that reports #46's run](https://github.com/horststaley/tailspin/pull/46#issuecomment-7300866940)
says all eight properties asked for are proved, of #46's code at that commit, with no
counterexamples, built with `-std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64`, for calls
that return. Its rows 3a to 3d, on `ts_serve_share_port`, set allocation failures aside, as the
request asked, and take `qsort` to sort by its comparator, lengths of at most 2^60 bytes, and a host
that's NULL or of ASCII letters, digits, `-` and `.`, of at most 2^60 characters, 3b a
MagicDNS-style one; rows 4a to 4c, on `ts_serve_stop_share`, refer to conditions the comment doesn't
show, and the out-of-memory clause covers what happens when an allocation fails. It lists 84 of the
102 rows, all proved, and says there are 18 more. The 84:

- Memory safety of `ts_shares_parse`, `ts_serve_share_port` and `ts_serve_stop_share`, for any `len`
  bytes in `json`: they read only `json[0, len)`, `*out` is NULL unless the result is
  `TS_SERVE_EDITED`, and nothing leaks; and of most of `serve.c`'s other functions and 21 of
  `json.c`'s, each under the caller obligations it states.
- When memory runs out, #46's fix: if any `malloc`, `calloc`, `realloc`, `strdup` or `strndup`
  fails, `ts_shares_parse` returns false and both edits return `TS_SERVE_NOMEM`, leaking nothing.
  It's stated with a token that each failed allocation hands out, which the contracts can't drop and
  hand back only with the out-of-memory result, so that a call in which an allocation failed can
  only end that way.
- Property 2, in its corrected wording: what `ts_shares_parse` takes, strictly, and how it gives the
  shares, each with a host, a mount and a target, at a port from 1 to 65535 that its list of ports
  taken holds, sorted by port, then the configuration's own before a terminal's, then by host and
  mount, the ports ascending without duplicates; and on false, the shares all zero.
- Properties 3a to 3d, of `ts_serve_share_port`: `TS_SERVE_INVALID` exactly for no host, or a port
  or local port of 0, else `TS_SERVE_MALFORMED` exactly when `ts_shares_parse` refuses the
  configuration, else `TS_SERVE_TAKEN` exactly when the port is taken, else `TS_SERVE_EDITED`. An
  edit's configuration reads back as the shares there were, each equal field by field, and exactly
  one more, a proxy at that port and host, mounted at `/`, to the local port; it lists every
  top-level member in order, those it doesn't change as their bytes were; and of `AllowFunnel`'s
  keys it adds or removes the new share's alone, as `funnel` says.
- Properties 4a to 4c, of `ts_serve_stop_share`: with the configuration's own share in the share's
  place, as the page read it, it removes that one and changes no other of the configuration's own
  shares, nor gives any share Funnel, though a terminal's share at that port may lose it, only when
  a key of the configuration's own `AllowFunnel` that gave it goes. Otherwise it answers
  `TS_SERVE_CHANGED` when another of the configuration's own shares is in that place, as when
  another app changed it after the page read it, `TS_SERVE_HELD` when a terminal's is, and
  `TS_SERVE_GONE` when none is, and `TS_SERVE_MALFORMED` for a configuration `ts_shares_parse`
  refuses. Like `ts_serve_share_port`, it lists every top-level member in order, those it doesn't
  change as their bytes were.
- Property 5, `ts_serve_parse_port`: true exactly for a port from 1 to 65535 in ASCII digits,
  leading zeros allowed, among spaces or tabs, setting the port to it; else false, the port
  unchanged.
- Property 6, `ts_share_link`: a web share's link, its scheme, its host, in brackets when it holds a
  colon, its port unless it's the scheme's own, and its mount unless it's `/`; a TCP share's host,
  else the fallback, and its port; NULL only when memory runs out.
- Property 7, `ts_share_allowed`: with memory, its checks in order: no DNS name; no HTTPS
  certificates, as `tailscaled` tells it from 1.48 on and before; allowed without Funnel; no Funnel;
  and allowed only on a port of the tailnet's Funnel ports, as `ts_funnel_ports` reads them, alone
  or in a range. When an allocation fails, it never allows what it wouldn't with memory, as
  `ts_funnel_ports` gives NULL then, and Funnel is refused with `TS_SHARE_FUNNEL_PORT`. And
  `ts_funnel_ports` reads the list of the first Funnel ports capability as `tailscaled` does, and
  `ts_shares_port_taken` is true exactly for a port its list holds.

Its summary after the list stops partway, saying that #44's counterexample on memory no longer
applies as `copy_string` checks the token's type and `ts_json_string_holds_nul` before copying; it
lists the run's files as `serve.c`, `json.c` and `json.h`, which #46 changed, with `serve.h`,
`status.h`, `format.h`, `prefs.h`, `prefix.h`, `taildrop.h`, `suggest.h`, `strbuf.h`, `fields.h`,
`strbuf.c`, `fields.c`, `suggest.c` and the Makefile as context. Of those,
[#49](https://github.com/horststaley/tailspin/pull/49) and
[#50](https://github.com/horststaley/tailspin/pull/50) have since given `status.h` fields and a
function `serve.c` doesn't read; [#51](https://github.com/horststaley/tailspin/pull/51) and
[#55](https://github.com/horststaley/tailspin/pull/55) have changed `format.h`, none of whose
functions `serve.c` calls; and [#48](https://github.com/horststaley/tailspin/pull/48) has changed
`fields.c`'s string, strings and time fields, and `fields.h` with them, which `serve.c` doesn't
call, leaving `ts_field_bool`, which it does, as it was. The Makefile has changed since, but not its
rules that compile the core.

## The event stream

`src/core/ipnbus.c`, which reads `tailscaled`'s event stream, the IPN bus: its reader,
`ts_ipnbus_reader_init`, `ts_ipnbus_reader_feed`, `ts_ipnbus_reader_close` and
`ts_ipnbus_reader_free`, takes the answer's head, then its body, chunked, of a length or till the
connection ends, in pieces of any size, and hands each line of it to a callback; `ts_notify_parse`
reads what a message tells of, `ts_notify_reads` what it calls for reading again, and
`ts_notify_spaced` whether that read may wait; `ts_ipnbus_unstreamed_reads` says what the stream
doesn't tell, `ts_ipnbus_read_all` when a read reads everything, and `ts_ipnbus_backoff_ms` how long
to wait before watching again.

[#45](https://github.com/horststaley/tailspin/pull/45) added it. Its run, at 17240c2, a run for
CDT-70, proved 35 of its 36 properties and refuted one, none unresolved: that each
`ts_ipnbus_reader_feed` call takes time linear in the bytes it's given, plus the callbacks' cost,
which a C program the run wrote showed false. In
[a comment on #45](https://github.com/horststaley/tailspin/pull/45#issuecomment-7165126854),
CDT-70's thread says both the wording and the code were wrong. A single call can't be linear, as the
buffer grows by doubling, and a feed that makes it grow copies all it keeps; what was meant was a
whole answer, linear in its bytes. But until the head was whole, each feed parsed all of it received
so far again, so that a head that came in small pieces took time quadratic in its length, up to the
head's limit of 64 KiB: 0.89 s for one of 65,500 bytes fed a byte at a time, though `tailscaled`
sends its head, a few hundred bytes, in one write. The run proved the reader memory safe for any
bytes, cut in any way, with any callback; its head's, message's and refusal's bounds, the lines it
gives, its results, which stay once reached, the framing's rules and what closing gives; that how
the bytes are cut changes nothing, where every callback returns true and no allocation fails, and
that a read that runs out of memory has given messages that begin the full list; and the other
functions' contracts. The
[comment that reports that run](https://github.com/horststaley/tailspin/pull/45#issuecomment-7300868160)
lists its files as `ipnbus.c`, `ipnbus.h` and the Makefile, which #45 changed, with `http.h`,
`http.c`, `strbuf.h`, `strbuf.c`, `json.h`, `json.c`, `status.h`, `format.h`, `prefs.h`, `prefix.h`
and `taildrop.h` as context. #45 merged from that commit, as c242562, after
[#46](https://github.com/horststaley/tailspin/pull/46), so that `json.c` and `json.h` there have
#46's `ts_json_string_holds_nul`, which the run's didn't.

[#47](https://github.com/horststaley/tailspin/pull/47) fixed the head: the reader now looks for the
head's end only in the bytes each feed adds, with the new static `find_after`, and parses what has
come of the head only as its first five bytes come, as its first line ends, and as its end comes,
the first two so that an answer that isn't HTTP is still refused at once, each through the new
`parse_head`. Its run, at b22ce9a, a run for CDT-70, had `ipnbus.c` as #47 merged it, as ef4d2b8: 40
of 41 properties proved, one unresolved, none refuted. The
[comment that reports that run](https://github.com/horststaley/tailspin/pull/47#issuecomment-7300869238)
labels it COMPLETE_WITH_ERRORS, "Review Suggested", and says the reader's properties 2 to 7 are
proved of the code as it is, with the rewritten `take_head` and the new `find_after` and
`parse_head`: among them that the head is parsed at most three times an answer, however it's cut,
and what the reader does at the head's end and with a head it refuses. The unresolved one is the
bound, restated for a whole answer: that its calls, however many, take at most a number of steps
linear in its bytes and the calls, not counting the callbacks. The comment says the run's proofs
show what holds when a function returns, and can't count the steps a C function takes, so the bound
can't even be stated. Its other rows are proved: the rest of the reader's, the contracts of
`ts_notify_parse`, `ts_notify_reads`, `ts_notify_spaced`, `ts_ipnbus_unstreamed_reads`,
`ts_ipnbus_read_all` and `ts_ipnbus_backoff_ms`, and of `ts_notify_clear` and each static helper. It
lists the run's files as `ipnbus.c` and `ipnbus.h`, which #47 changed, with the context of #45's run
and the Makefile.

Since then, [#50](https://github.com/horststaley/tailspin/pull/50) has had `tells_of` read
`DriveShares`, the folders this device shares through Taildrive, `ts_notify_reads` call for reading
them again, and `ts_notify_spaced` let that read wait, as it lets one of devices, with the new
`TS_NOTIFY_DRIVE` and `TS_READ_DRIVE` in `ipnbus.h`, which `TS_READ_ALL` now holds too, rewording
`ipnbus.h`'s comments on what the stream tells, on `ts_notify_reads` and on `ts_notify_spaced` to
match; and [#55](https://github.com/horststaley/tailspin/pull/55) has had `string_of`, which copies
a message's `ErrMessage` and `SuggestedExitNode`, no longer read a copy that failed for want of
memory as "", but fail the message's read, telling a string that holds U+0000, which still reads as
"", with `ts_json_string_holds_nul` first. #47's rows on those four are of the code before, and so
are its rows 9 and 10, of `ts_notify_parse`, whose own code reads the same, as they state what
`string_of` gave then. #56's run, below, proved `string_of`, `tells_of` and `ts_notify_parse` as
they are; no run checked `ts_notify_reads` and `ts_notify_spaced` as #50 left them till run 196,
which group 3's part D, in the section on replies from `tailscaled`, records. The reader and the
other functions read the same on `main`. Of the run's context,
[#49](https://github.com/horststaley/tailspin/pull/49) and #50 have given `status.h` fields and a
function, none of which `ipnbus.c` reads, and [#51](https://github.com/horststaley/tailspin/pull/51)
has given `format.h` a function and a macro, which it doesn't use, and #55 a comment. The Makefile
has changed since, but not its rules that compile the core.

[#56](https://github.com/horststaley/tailspin/pull/56)'s run, at f5f1ed1, a run for CDT-75, #56
having merged from that commit, as b01cba4, had `ipnbus.c` and `ipnbus.h` as they read on `main`.
The
[comment that reports it](https://github.com/horststaley/tailspin/pull/56#issuecomment-7300877090)
counts 42 of 42 properties proved: the run continued the Aristotle project of #55's, and besides its
own 14 rows the comment lists #55's 28, those of the sections on sizes, rates and times and on
Taildrive's shares, as #55's comment states them, though this run's files include neither `format.c`
nor `drive.c`. Of its 14, ten are of `ipnbus.c`, the other four of `ssh.c` and `strbuf.c`, in the
section on opening a terminal over SSH. It says the four properties asked for are proved, of the
code as submitted, for calls that return, and that the request's answers during the run settled two
conditions: that `json` doesn't overlap `*out`, which is the caller's to keep, and that the message
is shorter than `PTRDIFF_MAX` bytes. Its rows of `ipnbus.c`:

- `string_of`, for a value `ts_notify_parse` found in a message `ts_json_tokenize` took: no
  undefined behaviour; NULL only when an allocation fails, `ts_json_parse`'s, `ts_json_get_string`'s
  or `strdup`'s; else the decoded string, or "" for another kind of value or for a string holding
  U+0000; and nothing else it allocated left.
- `ts_notify_parse`, as #47's properties 9 and 10 with the new copies: no undefined behaviour and no
  leak; false only when an allocation fails while copying a non-null top-level `ErrMessage` or
  `SuggestedExitNode`, `ts_json_get_string`'s refusal of a raw length over (`SIZE_MAX` - 1) / 3
  bytes counted as one, and `*out` then cleared; on true, `tells` the bits `tells_of` gives the
  top-level keys whose values aren't null, or `TS_NOTIFY_UNREAD` alone for no message or one that
  isn't a JSON object `ts_json_tokenize` takes, `state` the last non-null `State` as `state_of` maps
  it, and `error` and `suggested` the decoded string of their key's last non-null value, "" for one
  that isn't a string or holds U+0000, never "" for a copy that failed, and NULL without one.
- `ts_notify_clear` frees both strings and leaves the cleared state; and the static `is_space`,
  `skip_space`, `skip_string`, `skip_value`, `key_is`, `state_of` and `tells_of` meet their
  contracts.

Its summary after the list stops partway through what it says of `ssh.c`; it lists the run's files
as the Makefile, which #56 changed, and `ssh.c`, `ssh.h`, `ipnbus.c` and `ipnbus.h`, which it
didn't, with `strbuf.h`, `strbuf.c`, `i18n.h`, `status.h`, `prefs.h`, `prefix.h`, `format.h`,
`taildrop.h`, `json.h`, `json.c`, `http.h` and `http.c` as context.

## Fields when memory runs out

Eleven functions, at 36e9e3f in [#48](https://github.com/horststaley/tailspin/pull/48), a run for
CDT-73: `ts_field_string`, `ts_field_strings` and `ts_field_time` in `src/core/fields.c`, with the
static `copy_string`; `ts_services_parse` in `src/core/services.c`, with the static `service_from`;
and `ts_derp_map_parse` in `src/core/derpmap.c`, with the static `region_id`, `parse_scores`,
`parse_region` and `parse_node`. 53 of the run's 55 properties are proved, 2 refuted, none
unresolved. #48 has these fail, rather than read a string whose copy failed for want of memory as
"", in a field of `tailscaled`'s answer, the Tailscale Services this device can reach and the DERP
map alike; a string that holds U+0000, which Tailspin's strings can't, is found with
`ts_json_string_holds_nul` before the copy is tried, and reads as it did. #48 merged from that
commit, as 841c81c, and `fields.c`, `fields.h`, `services.c` and `derpmap.c` read the same on
`main`.

The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/48#issuecomment-7300870321)
says it verified the code as submitted, unchanged, built with
`-std=c11 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64` on x86-64 Linux, for calls that return;
and its row on `ts_json_parse` takes `ts_json_tokenize` to meet its contract, as CDT-73's thread's
comment, below, repeats; none of the run's rows proves that contract. Whether or not allocations
fail, the eleven have no undefined behaviour, the rows on `ts_services_parse`, `ts_derp_map_parse`
and `parse_scores` for a text of at most 2^62 bytes, and nine of them leak nothing; each of the
three fields, the services and the DERP map gives what it read when it returns true, which it does
only when no allocation failed, and on false it leaves nothing: `NULL`, none or `TS_TIME_NONE`. A
copy counts as failed, too, when, as the rows put it, the document's text is longer than
(`SIZE_MAX` - 1) / 3 bytes. The regions come ordered by ID, and the services by label, ignoring
ASCII case, then by label exactly, then by name, `qsort` being taken to sort as C11 has it. The
run's other rows are the contracts of the functions these call, in `fields.c`, `services.c` and
`derpmap.c`, and in `json.c`, `format.c` and `sidebar.c`.

The two refuted are the clause of the request's first property that when a call returns false,
nothing it allocated remains, for `parse_node` and for `parse_region`; a program the run wrote shows
they leave what they copied. In
[a comment on #48](https://github.com/horststaley/tailspin/pull/48#issuecomment-7200635759),
CDT-73's thread says the wording was wrong, not the code: it was never the contract of those two
static helpers, which #48 doesn't change, and which leave what they copied for their caller to free.
`parse_region` frees a node that failed, and `ts_derp_map_parse` counts a region that failed among
the map's, so that `ts_derp_map_clear` frees it with the rest. The run proved that contract for
both, every block they allocate ending up owned through the node or the region, and that
`ts_derp_map_parse`, through which alone both are reached, leaves nothing allocated when it returns
false. The comment that reports the run lists its files as `fields.c`, `fields.h`, `services.c`,
`derpmap.c` and the Makefile, which #48 changed, with `json.h`, `json.c`, `format.h`, `format.c`,
`services.h`, `status.h`, `prefs.h`, `prefix.h`, `taildrop.h`, `sidebar.h`, `pins.h`, `sidebar.c`,
`strbuf.h`, `strbuf.c` and `derpmap.h` as context. Of those,
[#51](https://github.com/horststaley/tailspin/pull/51) and
[#55](https://github.com/horststaley/tailspin/pull/55) have since changed `format.c` and `format.h`
but for `ts_time_parse_rfc3339` and its helpers, which `ts_field_time` calls, and #51 has translated
`sidebar.c`'s section titles, leaving `ts_compare_ignoring_case`, which `ts_services_parse` sorts
with, as it was; [#49](https://github.com/horststaley/tailspin/pull/49) and
[#50](https://github.com/horststaley/tailspin/pull/50) have given `status.h` fields and a function,
and #50 a `sidebar.h` constant, none of which the eleven read. The Makefile has changed since, but
not its rules that compile the core.
[#85](https://github.com/horststaley/tailspin/pull/85) has since changed `parse_scores`: it ignores
a score that isn't finite, such as one too large for a double, which `number_value` reads as
infinity, as it ignores one of 0 or below. This run's rows on `parse_scores` and
`ts_derp_map_parse` are of the code before that change. Run 86, in the section on the network
check, proved the map's shape at #85's code, but not these rows again. Run 196, which group 3's part
D, in the section on replies from `tailscaled`, records, proved every function of `derpmap.c` at
20aa14c, #97's head, its code as `main` has it.

## Opening a terminal over SSH

`src/core/ssh.c`, with which Tailspin opens a terminal on another device over Tailscale SSH:
`ts_ssh_host` gives the name or address `ssh` goes to; `ts_ssh_user_problem` says what's wrong with
a user name, if anything; `ts_terminal_find` finds the first terminal installed of those Tailspin
knows, and `ts_terminals_missing` says, when none is, what to install; `ts_ssh_command` gives the
command line that opens it, and `ts_ssh_command_free` frees it; and `ts_ssh_command_text` gives the
`ssh` command that a Flatpak's Copy Command copies.

[#49](https://github.com/horststaley/tailspin/pull/49) added it. Its run, at 7ff8fb3, a run for
CDT-55, proved 14 of its 16 properties and left 2 unresolved, none refuted. The
[comment that reports that run](https://github.com/horststaley/tailspin/pull/49#issuecomment-7300871459)
labels it COMPLETE_WITH_ERRORS, "Review Suggested", and says it found no bug. It proved, of the code
at that commit, built with `strbuf.c` as it was, for calls that return: that `ts_ssh_user_problem`
takes exactly the user names of 1 to 255 bytes that don't start with a hyphen and hold no control
character, none of the 14 bytes a shell reads specially, and no hyphen after a space, and otherwise
gives one of its six messages; that `ts_ssh_host` gives nothing for a device that doesn't run
Tailscale SSH, else its DNS name exactly when MagicDNS and Tailscale DNS are on and the name is
valid, else its first IPv4 address, else its first IPv6 one, else nothing; that `ts_ssh_command`
gives nothing unless the terminal's and `ssh`'s paths are absolute, the user name is taken and the
host is a valid name or address, and that a command it gives is the terminal's path, its option, if
any, `ssh`'s path, `-l`, the user, `--` and the host, none of the four given starting with a hyphen;
that `ts_ssh_command_free` frees it all; that `ts_terminals_missing` gives nothing or the message
that names every terminal; and the contracts of the static helpers and of the `strbuf.c` functions
they call. Its rows give an address as a text `inet_pton` takes for its family, and the comment
doesn't say what the run took of `inet_pton`. Two were left: `ts_terminal_find`, for one case of the
callback that looks for a program, and that `ts_terminals_missing` gives nothing only when memory
runs out. The comment says Aristotle asked twice whether narrower forms of those would do, and got
no answer. It lists the run's files as `ssh.c`, `ssh.h` and `status.h`, which #49 changed, with
`prefs.h`, `prefix.h`, `format.h`, `taildrop.h`, `strbuf.h`, `strbuf.c` and the Makefile as context.
#49 merged from that commit, as 3e01334, after
[#48](https://github.com/horststaley/tailspin/pull/48), whose rules link the unit test with
allocators that can fail, which the run's Makefile didn't have.

Since then, [#51](https://github.com/horststaley/tailspin/pull/51) has had `ts_ssh_user_problem`'s
messages translated, and `ts_terminals_missing` make its text from a translation with `snprintf`;
and [#53](https://github.com/horststaley/tailspin/pull/53) has added `ts_ssh_command_text`, with the
static `shell_plain` and `append_shell_word`. `ts_ssh_host`, `ts_terminal_find`, `ts_ssh_command`,
`ts_ssh_command_free` and the static `dns_name_ok`, `address_ok` and `host_ok` read as #49 merged
them; #49's rows on `ts_ssh_user_problem` and `ts_terminals_missing` are of the code before, and
#53's run, below, proved `ts_ssh_user_problem` again, and #56's run, at the section's end,
`ts_terminals_missing`. Of the run's other files, #53 has declared `ts_ssh_command_text` in `ssh.h`,
with its comment, the rest of it as it was; [#50](https://github.com/horststaley/tailspin/pull/50)
has given `status.h` a function, which `ssh.c` doesn't call, #51 has given `format.h` a function and
a macro, and [#55](https://github.com/horststaley/tailspin/pull/55) a comment, and the Makefile has
changed, but not its rules that compile the core. #53's run, at 331e747, a run for CDT-66, had
`ssh.c` as #53 merged it, as 47d6d3f, and as it reads on `main`: 18 of its 26 properties are of
`ssh.c` and `strbuf.c`, all proved, the other 8 being of `src/ui/flatpak.c`, in the section on a
Flatpak's lent paths. The
[comment that reports that run](https://github.com/horststaley/tailspin/pull/53#issuecomment-7300874734)
says all twelve properties asked for are proved, six of each function, of the code as submitted,
built as the Makefile builds it, for calls that return, with `inet_pton` and gettext's `_()` taken
as the rows state them, `_()` giving a message. Of `ts_ssh_command_text`, with
`ts_ssh_user_problem`, `host_ok` and the helpers it calls: no undefined behaviour, and nothing left
allocated but its result, whichever allocation fails; nothing when the user name or the host isn't
taken, or when an allocation fails, and never a command cut short; else `ssh -l`, the user, `--` and
the host, each as it is when a shell takes it so, else in single quotes, which no user name or host
taken holds; a text in which a POSIX shell reads exactly those five words, byte for byte, with no
newline or other control character; and which user names and hosts it takes, as
`ts_ssh_user_problem` and `host_ok` say. The comment's summary stops partway through those six; it
lists the run's files as `ssh.c`, `flatpak.c`, `ssh.h`, `flatpak.h` and the Makefile, which #53
changed, with `strbuf.h`, `strbuf.c`, `i18n.h`, `prefs.h`, `prefix.h`, `status.h`, `format.h`,
`taildrop.h` and `localapi.h` as context. Since that run, #55 has given `format.h` a comment, and
#55 and [#56](https://github.com/horststaley/tailspin/pull/56) have changed the Makefile, #55 to
wrap `snprintf` in the unit test's link too, and #56 only in comments; the rest of its files read
the same on `main`.

#56's run, in the section on the event stream, had `ssh.c` at f5f1ed1, as it reads on `main`, and
proved its two properties of `ssh.c` in the narrower forms CDT-75 asked for, in three rows, with a
fourth of `strbuf.c`:

- `ts_terminal_find`, for `path` the caller's own and a `find` that reads only its program's string,
  what `data` points to and `errno`, writes nothing else, and returns NULL or a NUL-terminated
  string: no undefined behaviour; it asks `find` of the terminals in order, at most 8 times,
  stopping at the first answer that isn't NULL, and gives that terminal with `*path` the answer, or
  NULL with `*path` NULL; and it writes nothing but `*path`.
- `ts_terminals_missing`, with gettext giving its msgid or a valid UTF-8 translation of any length
  with the same conversion specifications, ", " empty or longer than English among them, and
  `snprintf` failing only for a text longer than `INT_MAX` bytes: no undefined behaviour and no
  leak; NULL only when an allocation fails or the text would be that long; else the translated
  message with the first terminal's name, the names between joined by the translation of ", ", and
  the last's. Untranslated, NULL only when an allocation fails, else exactly the English message.
- `strbuf.c` meets the contracts `ts_terminals_missing` relies on.

## Taildrive's shares

All sixteen functions of `src/core/drive.c`, at 6f5c3db in
[#55](https://github.com/horststaley/tailspin/pull/55), a run for CDT-75: 18 of its 28 properties,
all proved, the other 10 being `format.c`'s, in the section on sizes, rates and times. `drive.c`
reads the folders this device shares through Taildrive from `tailscaled`'s answer, checks and makes
a share's name as `tailscaled` takes it, and writes the requests that share a folder or rename a
share, and the address at which the file manager opens other devices' shares.
[#50](https://github.com/horststaley/tailspin/pull/50) added it, and #55 merged from that commit, as
6ffab7d: `drive.c` and `drive.h` read the same on `main`.

#50's own run, at 92de2ab, a commit of #50's branch from before it was rewritten, a run for CDT-60,
had the code #50 merged, as 85efb04: 21 of 23 properties proved, 2 refuted, none unresolved. It
proved every function memory safe, and free of leaks, whether or not memory runs out, but
`ts_drive_name_for_folder` only taking `snprintf` to behave as glibc's does, which its comment
doesn't describe before its text stops; and it refuted that `ts_drive_shares_parse` reads the list
strictly, and that `ts_drive_name_normalize` gives the name as `tailscaled` keeps it, both where the
output overlaps the input, which `drive.h` then allowed: where they overlap, the comment says, the
parser zeroes `*out` and returns false. It proved both for separate buffers. In
[a comment on #50](https://github.com/horststaley/tailspin/pull/50#issuecomment-7209853434),
CDT-60's thread says that glibc's `snprintf` writes the name whole even when it's longer than
`INT_MAX` bytes, that `ts_drive_name_normalize` writes `out[0]` before it reads `text`, and that
both refutations were the request's wording's fault, not the code's, as no caller overlaps the
buffers; and the
[comment that reports that run](https://github.com/horststaley/tailspin/pull/50#issuecomment-7300872643)
lists its files as `drive.c` and `drive.h`, which #50 changed, with `json.h`, `json.c`, `strbuf.h`,
`strbuf.c` and the Makefile as context.

#55 has `drive.h` say that the buffers mustn't overlap, and `ts_drive_name_for_folder` write the
number after a taken name's base itself, with the new static `write_number`, rather than have
`snprintf` write the whole name. The
[comment that reports #55's run](https://github.com/horststaley/tailspin/pull/55#issuecomment-7300875953)
has rows of `drive.c` that say nothing of `snprintf`, which `drive.c` no longer calls, and that
state their results with memory allowed to run out: with an allocator that never fails, the name is
always made; the list is read exactly when it's valid and memory doesn't run out; and the rest holds
whether or not memory runs out. A string too long for `json.c` to copy, over (`SIZE_MAX` - 1) / 3
bytes, counts with the copies that failed for want of memory, as the rows put it. It lists these
rows of `drive.c`, all proved, and two more, that `json.c` and `strbuf.c` meet the contracts of the
functions `drive.c` calls:

- No undefined behaviour, and no leak, whether or not memory runs out, in each of the sixteen
  functions: `is_space`, `name_char`, `lower` and `unreserved`, for any `char`; `share_clear`,
  `ts_drive_shares_clear` and `ts_drive_shares_find`; `string_field`; `ts_drive_shares_parse`, for
  any bytes, fewer than `PTRDIFF_MAX` of them, `*out` not overlapping them;
  `ts_drive_name_normalize`, for a text shorter than `PTRDIFF_MAX`, `out` not overlapping it;
  `write_number`, which writes " (N)" and its NUL in the 28 bytes `NUMBER_ROOM` gives it, for any
  `size_t`; `ts_drive_name_for_folder`, for a folder's name shorter than `PTRDIFF_MAX` bytes, longer
  than `INT_MAX` bytes too; and `checked_json`, `ts_drive_share_body`, `ts_drive_rename_body` and
  `ts_drive_folder_uri`, the last three for strings shorter than `PTRDIFF_MAX`.
- `ts_drive_shares_parse` reads `tailscaled`'s list strictly, for separate buffers: true exactly for
  one JSON value, its strings valid UTF-8 and its nesting at most `TS_JSON_MAX_DEPTH`, that is
  `null`, or an array of objects whose first `"name"` is a non-empty string and whose first `"path"`
  and `"who"`, where present, are strings, none holding U+0000, memory not running out; then one
  share for each element, as copies of those strings, "" for a missing `"path"` or `"who"`; and on
  false, `*out` empty.
- `ts_drive_name_normalize`, for separate buffers, tells a name of nothing but white space as empty;
  takes one that, trimmed of white space at both ends and with `A` to `Z` lowered, is letters,
  digits, `_`, `(`, `)` and spaces alone, and gives it so, a name it then takes again as it is; and
  refuses any other as invalid, giving "" for those two.
- `ts_drive_name_for_folder` gives the folder's name with `A` to `Z` lowered, each run of bytes
  other than letters, digits, `_`, `(`, `)` and spaces as one underscore, and the spaces at its ends
  trimmed, or "folder" when no letter or digit is left; and when a share has that name, the name and
  " (N)", for the least N of 2 or more that no share has: a name that `ts_drive_name_normalize`
  takes as it is.
- The others' results: `ts_drive_shares_find` gives the first share with that name, or NULL,
  changing nothing; `string_field` a copy of the member's string, "" for a missing one, refuses one
  that isn't a string or holds U+0000, and fails when memory runs out or the string is too long to
  copy; `checked_json` gives the buffer's text only when no append failed and it's JSON, else NULL;
  and `ts_drive_share_body`, `ts_drive_rename_body` and `ts_drive_folder_uri` give NULL, or exactly
  `{"name":NAME,"path":PATH}`, `["FROM","TO"]`, the strings JSON-escaped, and `TS_DRIVE_URI`, then
  the tailnet's name with each byte but letters, digits, `-`, `.`, `_` and `~` percent-encoded, as
  are the dots of a name of dots alone, then `/` unless the name is empty.

Its summary after the list stops partway, as the section on sizes, rates and times says, which gives
the run's files.

## GNOME's search

All sixteen functions of `src/ui/search-provider.c`, Tailspin's search provider for GNOME Shell, at
8c8b311 in [#57](https://github.com/horststaley/tailspin/pull/57), a run for CDT-75: 22 of its 64
properties, all proved. The other 42 are #56's, those of the sections on sizes, rates and times, on
the event stream, on opening a terminal over SSH and on Taildrive's shares, which the comment lists
as #56's comment states them, the run continuing that project, though this run's files include none
of their sources. [#52](https://github.com/horststaley/tailspin/pull/52) added the provider, which
GNOME's search asks over D-Bus for the tailnet's devices and services that match what's typed, and
which shows the page of the one chosen; no run had verified it. #57 changes only this note, so the
provider reads at that commit as it does on `main`.

The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/57#issuecomment-7300878261)
says the sixteen functions and the seven properties asked for are proved of the code as written,
with no bugs found, for calls that return, and that the code was translated with
`_POSIX_C_SOURCE=200809L` and `_FILE_OFFSET_BITS=64` against GLib 2.84.4's headers. What it shows of
its summary doesn't say what else the run assumed of GLib, GDBus and gettext; its rows state their
own conditions, among them that GDBus calls `on_method_call` only for the five methods, with
arguments of their declared types, and that the strings `add_result` and `long_enough` read, and the
terms `answer` and `search` take, are valid UTF-8. It lists these rows, all proved:

- No undefined behaviour, and no leak, in each of the sixteen functions, under the conditions its
  row states: `result_free`, `address_to_copy`, `add_result`, `long_enough`, `lists_devices`,
  `find`, `own_state`, `answer`, `on_read`, `search`, `meta`, `metas`, `activate`, `on_method_call`,
  `ts_search_provider_new` and `ts_search_provider_free`, each with the result its row states.
- Every call is answered exactly once, over any sequence of calls in a provider's life: the two
  searches at once, or once the provider's read of `tailscaled`'s state ends, or with an error if
  the provider is freed first; the other three at once.
- `hold` and `release` balance: the holds not yet released are exactly the searches waiting, and
  once `ts_search_provider_free` returns, every hold has been released.
- Nothing is called back after `ts_search_provider_free` returns: it unregisters the object, cancels
  the read, answers and releases the searches waiting and frees the provider, and an `on_read` for
  the cancelled read touches nothing of it.
- The results: none for terms that, joined by spaces, have fewer than 2 characters that aren't
  spaces; otherwise, for a snapshot that worked, read while `tailscaled` runs, with this device's
  details, the sidebar's rows in its search order, the pinned first, but for the Automatic choice,
  Mullvad's, Web Sharing and File Sharing, and for devices offline unless they're shown, each whose
  search text matches the folded query, as `device:ID`, "" for this device, or `service:NAME`, each
  followed, when it has an address, by a `copy:` result whose clipboard text is its first IPv4
  address, else its first; at most one result for each ID; and none for any other state.
- `GetResultMetas` gives the metas of the IDs asked, in the order asked, leaving out those no search
  since the last first search found; `ActivateResult` shows the device or the service an ID names,
  and nothing for any other ID, a `copy:` one among them; and `LaunchSearch` calls the `search`
  callback with the terms joined by spaces.
- Without a window: a first search reads `tailscaled`'s state, as does one that narrows the last
  while no read runs and the last read lists no devices; and the searches that come while a read
  runs wait for it, and are answered in the order they came, with what it read, or with what the
  window shows if one opened meanwhile.

Its summary after the list stops partway through what it says of the sixteen functions; it lists the
run's files as `search-provider.c`, `search-provider.h`, `client.h`, `search.h` and `settings.h`
from `src/ui`, and `sidebar.h`, `suggest.h`, `pins.h`, `services.h`, `status.h`, `ipnbus.h`,
`localapi.h`, `http.h`, `prefs.h`, `prefix.h` and `format.h` from `src/core`, none of which #57
changed, with `taildrop.h`, `derpmap.h`, `drive.h`, `netcheck.h`, `netrules.h`, `ping.h`,
`policy.h`, `profiles.h`, `serve.h`, `search.c` and the Makefile as context.

## A Flatpak's lent paths

`ts_flatpak_host_path` in `src/ui/flatpak.c`, with the static `lent` and GLib's inline `g_strdup`,
at 331e747 in [#53](https://github.com/horststaley/tailspin/pull/53), a run for CDT-66: 8 of its 26
properties, all proved, the other 18 being of `ssh.c` and `strbuf.c`, in the section on opening a
terminal over SSH; `flatpak.c`'s other functions, `ts_flatpak_sandboxed`, `ts_flatpak_display_name`
and `ts_flatpak_unreachable_hint`, weren't part of it. In a Flatpak, the desktop's document portal
lends Tailspin a folder the user chooses to share through Taildrive at a path of its own, which
`tailscaled`, outside the sandbox, can't read; `ts_flatpak_host_path` gives the folder's path on the
host, which the portal keeps in the lent folder's `user.document-portal.host-path` attribute, and
any other path as it is. #53 merged from that commit, as 47d6d3f, and `flatpak.c` and `flatpak.h`
read the same on `main`.

The comment that reports the run, which the section on opening a terminal over SSH links to, says
the six properties asked for of `ts_flatpak_host_path` are proved, for any path, for an `error` that
is NULL or points to NULL, and for any results of `getxattr` the run's assumptions allow, which its
summary, cut short, doesn't give. Of GLib, its rows check the inline `g_strdup` as GLib's header
compiles it into `flatpak.c`, whichever way its tests of constants go, and take a path as lent
exactly when it starts with `g_get_user_runtime_dir()` and `/doc/`; they don't say what the run
takes of GLib's other functions. The six: no undefined behaviour, the attribute's buffer read and
written only within what it allocated, and nothing left allocated but its result or its error; a
path that isn't lent copied, without a `getxattr` call; for a lent one, a result that starts with
`/`, holds no NUL, and is what the last read gave, without its trailing NULs; on failure, NULL, with
an error that says the attribute isn't supported when `getxattr` left `ENODATA` or `ENOTSUP`, the
error `getxattr` gave otherwise, and invalid data for an attribute that's empty without its trailing
NULs, doesn't start with `/` or holds a NUL before them; no read after a size of 0; and never both a
result and an error.

## Devices by person

`ts_status_parse` in `src/core/status.c`, which reads each device's owner's name and whether it's
tagged, and `ts_person_name`, `ts_sidebar_groups` and `ts_sidebar_group_rows` in
`src/core/sidebar.c`, which group the sidebar's devices by the person who owns each, at ecea940 in
[#60](https://github.com/horststaley/tailspin/pull/60), a run for CDT-77: 79 of 81 properties
proved, 2 unresolved, none refuted. It checked the 18 properties of `src/core`'s spec, which
`src/core/aristotle-spec.md` holds, stated for CDT-77 before #60's code was written: 17 held, and
one is among the 2 unresolved. ecea940 is a commit of #60's branch, and #60 merged as a1fa3e1, with
`status.c`, `status.h`, `sidebar.c`, `sidebar.h` and the run's other sources and headers as the run
had them. Since then, [#62](https://github.com/horststaley/tailspin/pull/62), merged as cbc6382, has
had `ts_section_title`, which none of the run's functions calls, give no title for the devices
online and offline, and said so in `sidebar.h`; the functions the run verified read the same on
`main`. The Makefile has changed since, its version, which `TS_VERSION` gives and none of these
functions reads, among the rest, but not its rules that compile the core.

The [comment that reports the
run](https://github.com/horststaley/tailspin/pull/60#issuecomment-7331365047) labels it
COMPLETE_WITH_ERRORS, "Review Suggested", and says it found no counterexample, that the results are
machine-checked proofs about the code as submitted, built as C11 with `-D_POSIX_C_SOURCE=200809L
-D_FILE_OFFSET_BITS=64` on x86-64 Linux, and that each holds if the call returns, none claiming that
it does. It lists the 81 as Aristotle states them:

- Proved, of `ts_status_parse`: no undefined behaviour for any `len` bytes, JSON that isn't a
  status, a `User` map or entries of unexpected types, a `UserID` that isn't an integer and `Tags`
  of any type among them; on true, every node's `owner_name` the `DisplayName` of its user in the
  `User` map, found by its `UserID` in the entry its `owner` takes `LoginName` from, `""` when
  there's none, it isn't a string or it holds U+0000, never NULL; `tagged` true exactly when `Tags`
  is a non-empty array or the owner is `tagged-devices`; and, when memory runs out, `owner_name`'s
  copy among the rest, false with `*out` empty. And `ts_status_clear` frees every node's
  `owner_name` with its other strings, leaving the status all zeros.
- Proved, of the sidebar: `ts_person_name` gives the owner's name, else the login name; which
  devices `ts_sidebar_groups` groups, the peers online and offline but for exit nodes, this device
  and Mullvad's; the group of each, tagged, unknown or a person's, a person being a name, a login
  name and a user ID; their order, this device's owner first, then the others by name ignoring ASCII
  case, then the tagged and the unknown devices; what each group's entry holds, and that a `cap` too
  small for every group gives the first `cap` of them; no undefined behaviour, reading only the
  status and writing only `groups[0, cap)`; and of `ts_sidebar_group_rows`, the rows from the first
  device's on sorted stably by their group, the rows before it kept, none lost, doubled or changed,
  each row's group in `row_groups`, a row given no wrong group whatever `groups` holds, and no
  undefined behaviour, writing only `rows[0, n)` and `row_groups[0, n)`. And, with
  `ts_sidebar_build`, the devices' rows last, contiguous by group in the groups' order, the pinned
  first within each group's online and offline rows; and the ticket's edge cases.
- Proved: the contracts of the functions these call, directly or through each other, in `status.c`,
  `sidebar.c`, `pins.c`, `services.c`, `fields.c` and `json.c`, among them `ts_sidebar_build`,
  `ts_pins_rank`, `ts_services_find`, `ts_json_tokenize`, `ts_json_parse` and its accessors, and
  `ts_field_string`, `ts_field_strings` and `ts_field_time`, and the static helpers of `json.c`'s
  tokenizer and of the status's parse; and that #60 declares the interface the spec states. The rows
  on `ts_status_parse`, `user_entry`, `parse_peer`, `parse_peers` and `parse_caps` claim no freedom
  from leaks, nor does the row on `ts_json_parse` for its error path, which the run in the section
  on fields when memory runs out proves.
- Unresolved: that nothing else `ts_status_parse` gives changes, compared with its code before #60,
  at 0948c3f, which the comment says is proved only in part; and that `ts_sidebar_group_rows`, with
  no rows, has no undefined behaviour for a `row_groups` that points to no `size_t` it can write,
  such as one past an array's end.

Its summary stops partway through what it says of `ts_person_name`, saying it's whole on the run's
page on Aristotle's site, and the comment lists the run's files as `status.c`, `status.h`,
`sidebar.c` and `sidebar.h`, which #60 changed, with `pins.h`, `pins.c`, `services.h`, `services.c`,
`format.h`, `prefs.h`, `prefix.h`, `taildrop.h`, `fields.h`, `fields.c`, `json.h`, `json.c`,
`strbuf.h`, `strbuf.c`, `i18n.h` and the Makefile as context.
[#62](https://github.com/horststaley/tailspin/pull/62), the second of CDT-77's PRs, had no run.

## Taildrop's names, the tar archive and the received files' notices

`src/core/taildrop.c`, which names the files Tailspin saves and sends and builds their requests'
paths, `src/core/tar.c`, which makes the archive a folder is sent as, and `src/core/notices.c`,
which decides which received files a notification tells of, at 5a55ecf in
[#71](https://github.com/horststaley/tailspin/pull/71), a run for CDT-81, group 1: 125 of 138
properties proved, 13 unresolved, none refuted. At 5a55ecf, before #71 changed `tar.c`, as below,
these files, their headers and the run's context read as on `main` at cced063, where
[#70](https://github.com/horststaley/tailspin/pull/70) merged them. It checked the 20 properties of
`src/core`'s spec stated for CDT-81 before #70's code was written, which
`src/core/aristotle-spec.md` lists in part: 10 held, 10 unresolved. The spec's run had refuted two
of them, on the archive's names and on the bytes it reads, at 6728ff7, before #70 fixed the code;
this run refutes neither. The other rows are CDT-77's, as in the section on devices by person, and
the contracts the run proved to support its own.

The [comment that reports the
run](https://github.com/horststaley/tailspin/pull/71#issuecomment-7405288666) labels it
COMPLETE_WITH_ERRORS, "Review Suggested". It lists the 20 as Aristotle states them:

- Proved, of `taildrop.c`: `ts_taildrop_name_ok` takes exactly a name that's one path segment, not
  empty, `.` or `..` and holding no `/`; and `ts_taildrop_send_name`'s result, the name a file is
  sent under, as the inventory states it; `ts_taildrop_target_from_int`, `ts_taildrop_can_send` and
  `ts_taildrop_target_reason`, which say whether and why a device can take files.
- Proved, of `tar.c`: `ts_tar_open` refuses a folder name that's empty, `.` or `..`, or holds a `/`,
  with `EINVAL`, before it allocates or reads anything.
- Proved, of `notices.c`: no undefined behaviour; `ts_notices_told` writes into `out` at most
  `after->n_files` indexes, each below it and each once; and `ts_notices_find` and
  `ts_notices_account` as `notices.h` states them.
- Unresolved, each proved but for the clauses below, which, the run's whole summary says, the C
  model its proofs use has no way to state, as it can't observe that an allocation failed, doesn't
  track file descriptors, and can't say what `lstat` or `readdir` reported: that
  `ts_taildrop_file_path`, `ts_taildrop_put_path` and `ts_taildrop_send_name` give NULL only when
  memory runs out; of `ts_tar_read`'s bytes, that the archive ends early only for a file that shrank
  or stopped being a regular file, that it fails only for a failed `open`, `fstat`, `read` or
  allocation, with `errno` `ENOMEM` for the last, and that running out of memory leaves
  `ts_tar_failed` NULL, its prefix, its two endings, its sticky failure and a read of 0 bytes being
  proved; of the entries' names, that their segments are the names `readdir` gave, their shape, each
  once, and none under a link being proved, a name `readdir` gives twice among the rest; of the
  headers, that each holds the time and size `lstat` gave, their format being proved; of the kinds
  of entry, that sockets, pipes and devices are left out, every entry being proved a file, a folder
  or a link, owned by 0 and 0, with its mode's last nine bits; of memory safety, that every
  descriptor is closed; and of the ticket's edge cases, those that turn on what the file system
  held, the names, the folder names refused, reads of 0 bytes, the sticky failure and the archive
  staying well formed while the folder changes being proved. These are stated here, not asked of
  another run.
- Unresolved in this run for a name of 2^31 − 8192 bytes or more, beyond the clauses above: the
  archive's freedom from undefined behaviour and leaks, which the run proved for shorter names, as
  `ts_tar_open` wrote the folder's own entry name with `snprintf`, which can't write more than
  `INT_MAX` bytes, so that it could leave the name unset. Tailspin gives it a folder's basename, at
  most 255 bytes, or `_`. #71 has `ts_tar_open` copy the name instead, in c0f95c6, and a second run,
  below, proves it.
- Unresolved, and not a property of the code, the summary says: that #70 changes the interface of
  `taildrop.h`, `tar.h` and `notices.h` only by adding `ts_taildrop_name_ok`. It says a comparison
  with 6728ff7 found that it holds; that comparison isn't a proof.

The summary also says that the two bugs the spec's run found at 6728ff7, a name `readdir` gives
twice and an entry skipped when memory ran out, don't happen at cced063, by a test of its own, which
fails at 6728ff7 and passes at cced063, not by a proof; since #70, `tests/unit.c` tests the second,
as `readdir` can't be made to repeat a name there. During the run, Aristotle asked to take two
conditions as assumptions, and the ticket's thread agreed: that an entry's name and its link's
target together are shorter than 8 GiB less 64 bytes, as `put_octal` writes only 11 octal digits of
a PAX header's size, which always holds on Linux, where `lstat` and `readlink` take paths of at most
4096 bytes; and that `read` writes only the bytes it returns, and none when it returns 0 or -1, as
Linux's does, which POSIX doesn't promise. It assumes too: x86-64 Linux, the C library's calls
behaving as POSIX states, each able to fail, and those that fail setting `errno` to other than 0;
the names `readdir` gives not empty, holding no `/`, and at most 255 bytes; `stat` and `lstat`
succeeding only for paths shorter than 4096 bytes; `qsort` sorting; `n` at most `SSIZE_MAX`, and the
archive's size modulo 2^64; and contracts for gettext and `ts_prefs_hold_login` in `prefs.c`, whose
code the run didn't have. It doesn't claim that any call returns. The comment lists the run's files
as `tar.c`, `tar.h`, `taildrop.c`, `taildrop.h`, `notices.c` and `notices.h`, with `strbuf.h`,
`strbuf.c`, `fields.h`, `fields.c`, `i18n.h`, `json.h`, `json.c`, `prefs.h`, `status.h` and the
Makefile as context.

A second run, at 2257372 in #71, with c0f95c6, on `tar.c` and `tar.h` with `strbuf.h`, `strbuf.c`
and the Makefile as context, continuing the project: 126 of 138 properties proved, 12 unresolved,
none refuted, as the [comment that reports
it](https://github.com/horststaley/tailspin/pull/71#issuecomment-7409170808) says, labelling it
COMPLETE. It proves a row the first run proposed: `ts_tar_open`'s copy of the folder's name has no
undefined behaviour and no leak for a name of any length, and names the folder's own entry exactly
the name and a `/`. And it proves the archive's freedom from undefined behaviour and leaks, in
`ts_tar_open`, `ts_tar_size`, `ts_tar_read`, `ts_tar_failed` and `ts_tar_free`, with one more
condition on their caller, which the ticket's thread chose when the run asked: that the name is
shorter than 2^31 − 8192 bytes, as the entries under the folder are still named by `join` with
`snprintf`, and each name starts with the folder's. Tailspin's one caller, `send_file_thread`,
meets it. That row stays unresolved for its one clause on descriptors, which the model can't state.
Every other proof of `tar.c` passes on the changed code, the summary says, and the other rows read
as in the first run.

## The tray's menu and icon and GNOME's search, on `main`

All of `src/ui/dbusmenu.c`, the tray's menu, `src/ui/tray.c`, the tray's icon,
`src/ui/search-provider.c`, Tailspin's search provider for GNOME Shell, and `src/ui/search.c`, which
folds the terms a search sends and the names it matches them against, at e18ab9e in
[#72](https://github.com/horststaley/tailspin/pull/72), a run for CDT-81, group 2's first pass: 115
of 147 properties proved, 32 unresolved, none refuted. #72 changes none of their code, so these
files, their headers and the run's context read as on `main` at 5f121a9. It checked the 26
properties of `src/ui`'s spec stated for this pass, items 32 to 57 of the spec run that
`src/ui/aristotle-spec.md` names: all 26 held. Of the 32 unresolved, 31 are group 1's rows of that
spec, on `client.c` and `files.c`, which this run didn't have; the other is a row the run proposed,
below.

The [comment that reports the
run](https://github.com/horststaley/tailspin/pull/72#issuecomment-7444308719) labels it COMPLETE. It
lists the 26 as Aristotle states them, and proves, besides, a row of memory safety for each function
of the four files:

- Of `dbusmenu.c`, #10's three properties again, for any sequence of D-Bus calls, signals and
  changes to the menu's models and actions in a menu's life, from `ts_dbus_menu_new` to
  `ts_dbus_menu_free` and after it: no undefined behaviour, and once `ts_dbus_menu_free` has
  returned, nothing reaches the freed menu; only an existing item's action runs, for a click, once
  the menu has rebuilt until current, at most once per click, with the item's target, only while
  its group has it, enabled and taking that target, a click made while a rebuild reads the menu
  activating nothing; and every item has an ID of its own, the root 0
  and every other a distinct positive one up to `TS_DBUS_MENU_MAX_ID`, which it keeps across a
  rebuild while the layout before had an item with its key. And, new since
  [#17](https://github.com/horststaley/tailspin/pull/17), a second `ts_dbus_menu_export` fails with
  `G_IO_ERROR_EXISTS` before it allocates anything but that error, the menu staying exported where
  it was.
- Of `tray.c`, for any sequence of calls, property reads, name and watcher changes and signals in an
  icon's life, from `ts_tray_new` or `ts_tray_new_for_address` to `ts_tray_free` and after it: no
  undefined behaviour and no leak; `Activate` is answered once, then calls the activate callback,
  when there is one, once, with the token `ts_tray_take_token` gives then; `ts_tray_take_token`
  gives the last `ProvideXdgActivationToken`'s token at most once, and only within
  `TS_TRAY_TOKEN_MS` of the later of its arrival and the last click in the menu; each token is freed
  once; `ContextMenu`, `SecondaryActivate` and `Scroll` are answered once and do nothing else; only
  the 16 declared properties are answered, each with a value of its type; and once `ts_tray_free`
  has returned, no call, signal, reply or click reaches the freed icon.
- Of `search-provider.c`, #57's properties again, for any sequence of calls in a provider's life:
  no undefined behaviour and no leak; every call answered exactly once, a search waiting for the
  provider's read answered when it ends, or with an error if the provider is freed first; holds and
  releases balance; nothing called back once `ts_search_provider_free` has returned; the results
  each search gives, now in the order of the groups of devices by person
  ([#62](https://github.com/horststaley/tailspin/pull/62)), each followed, when it has an address,
  by a `copy:` result whose text is its first address holding a `.`, else its first; the metas of
  the IDs asked, in the order asked, of those a search found since the last `GetInitialResultSet`
  came, the others left out; `ActivateResult` showing only the device or service an ID
  names; `LaunchSearch` calling the search callback with the terms joined by spaces; and which state
  a search is answered with, and when it reads `tailscaled`'s, a search without a window using the
  pins of the snapshot's account and the choice of showing offline devices as the settings have them
  when it's answered.
- Of `search.c`: no undefined behaviour and no leak for any valid UTF-8 terms and names; a match
  exactly when each word of the folded terms is in the folded text; for a device's row
  `ts_sidebar_build` gave, its device within the status's own device, peers or Mullvad's nodes; a
  group's person a peer only for an index below the status's peers, else none; and a group's title
  as `search.h` states it.
- Unresolved, a row the run proposes beyond the spec's: that the icon counts as registered, and
  `ts_tray_get_state` gives `TS_TRAY_SHOWN`, only while it owns its bus name. The code doesn't hold
  to it: `on_name_lost` clears `registered`, but a reply to a `RegisterStatusNotifierItem` call made
  before then, if it comes after and succeeds, sets it again. As the code reads, that can't happen
  at 5f121a9: the icon asks for its name without queueing and without letting another program
  replace it, and only registers once it has the name, so it loses the name only as its connection
  closes, when such a call fails instead. Not fixed here, as #72 changes only what a run refutes;
  it's left open.

The proofs take as conditions on their callers, which the ticket's thread chose when the run asked,
and which pass B of this group, on the window's code, is to check, as the code meets them at
5f121a9:

- The menu's models are `GMenu`s, whose reading runs no code of Tailspin's, as `window.c` builds
  the tray's menu, its sections and its accounts' submenu with `g_menu_new` alone. While a rebuild
  reads them or lets go of one, no code calls `dbusmenu.h`'s functions on the menu but
  `ts_dbus_menu_click`, and none at all as a rebuild lets go of the models it watched before.
- The menu's click function changes nothing the menu uses, as `tray.c`'s `on_menu_click` only sets
  the token's time. An action a click activates may change the menu's models and actions, but calls
  no function of `dbusmenu.h` on the menu.
- From the icon's activate and state callbacks, and the actions a click in its menu activates, the
  window calls on that icon only `ts_tray_get_state`, `ts_tray_take_token` and `ts_tray_set_status`,
  with one of `ts_tray_icon`'s values and text that isn't NULL and is valid UTF-8; and none of the
  menu's click function, the actions a click activates, the icon's callbacks or the search
  provider's six frees the menu, the icon or the provider, or runs a nested main loop on the default
  main context, as `main.c`'s `on_quit` only queues `quit_windows` from an idle.
- `ts_search_row_device` is given devices' rows only, as `find` and `window.c` skip the others.
- `ts_dbus_menu_export` is called at most once on a menu, and `ts_dbus_menu_free`, `ts_tray_free`
  and `ts_search_provider_free` each exactly once on what they free; the window frees each token it
  takes; and none of the search provider's six callbacks is NULL.

It assumes too, as the ticket's thread agreed when the run asked: that the strings of a snapshot
that `search.c` folds and matches are valid UTF-8, as `json.c` makes them, which no run has stated
as a property yet; that gettext's translation of "Copy Address" is valid UTF-8, as
`ts_translations_init` binds Tailspin's translations to UTF-8 first thing in `main`, and `po/` has
no catalogue yet; and, for the copy result, the code's own test, a `.` in the address, not a parse
of it, which for the addresses `tailscaled` gives is its first IPv4 address. The run's summary also
lists as assumptions: x86-64 Linux and C11; GLib's, GIO's and GDBus's functions behaving as their
documentation says, and as GLib 2.80 does where the code relies on more; allocation never failing,
as GLib aborts instead; callbacks running on the main context, once each, after the call that queued
them returns; and GDBus checking a call's arguments against the introspection data before a handler
runs, and answering a call still queued for an object unregistered with an error; `g_steal_pointer`
doing as documented, and `GVariantType` aligned on 1 byte; fewer than 2^32 peers, Mullvad nodes,
services and pins; and the functions of `src/core` and `client.h` doing as their headers state, and
`ts_tray_icon_pixmaps` as `tray-icon.h` states it. The proofs show partial correctness: they don't
claim that any call returns. They cover the production build only, with `TS_TRAY_TOKEN_MS` 5000 and
`TS_DBUS_MENU_MAX_ID` `G_MAXINT32`, not the tests' build, which sets 500 and 200.

The comment lists the run's files as `dbusmenu.c`, `tray.c`, `search-provider.c`, `search.c`, and
`dbusmenu.h`, `tray.h`, `search-provider.h`, `search.h`, `tray-icon.h`, `client.h` and `settings.h`,
with the Makefile and fifteen of `src/core`'s headers as context: `localapi.h`, `pins.h`,
`drive.h`, `netcheck.h`, `policy.h`, `prefs.h`, `serve.h`, `services.h`, `status.h`, `suggest.h`,
`taildrop.h`, `netrules.h`, `sidebar.h`, `ipnbus.h` and `http.h`. A run's context takes 16 files, so
the request gave five more, `profiles.h`, `format.h`, `prefix.h`, `ping.h` and `derpmap.h`, in its
text, as they are at e18ab9e but for their comments.

## The command line's service, the desktop's notifications and NetworkManager's networks

`src/ui/command-line.c`, which hands an action to the Tailspin running and is its D-Bus service for
that, `src/ui/notifier.c`, which sends the desktop's notifications and takes their clicks, and
`src/ui/networks.c`, which follows NetworkManager and runs a network's rule, in
[#76](https://github.com/horststaley/tailspin/pull/76), group 2's second pass, three runs for
CDT-81. They checked the 14 properties of `src/ui`'s spec stated for this pass, items 148 to 161 of
the spec run that `src/ui/aristotle-spec.md` names, which #76 brings in: 148 to 150 on the command
line, 151 to 156 on the notifications, 157 to 161 on NetworkManager. The first run refuted three of
the notifier's, #76 fixed `notifier.c`, and the third proved all six at #76's b8f330b. All 14 hold,
the command line's and NetworkManager's at `main`'s code, the notifier's at #76's. The 32 properties
each run left unresolved are rows on files it didn't have: group 1's on `client.c` and `files.c`,
and, as the second and third runs' comments list, the row on the tray's registration that the first
pass's run proposed, in the section on the tray's menu and icon and GNOME's search, on `main`.

The first run, at 5c13afe, before #76 changed any code, so that the three files and their headers
read as on `main` at 5f121a9: 220 of 255 properties proved, 3 refuted, 32 unresolved. The [comment
that reports it](https://github.com/horststaley/tailspin/pull/76#issuecomment-7459836898) labels it
COMPLETE. Of the 14, 11 held, and each function of the three files has a row of memory safety
proved:

- Of `command-line.c`'s service: every `Run` call is answered exactly once, with
  `G_DBUS_ERROR_NOT_SUPPORTED` for an action Tailspin doesn't have and `G_DBUS_ERROR_INVALID_ARGS`
  for a parameter of the wrong shape, exactly one string for `exit-node` and `switch-account` and
  none for the others, running nothing and holding nothing in either case; else after
  `ts_actions_run_for` has run the action once, with its target and the call's platform data, the
  application held till the answer, with the action's error if it failed. An empty target goes to
  the action, which refuses it before it asks `tailscaled` anything. Once
  `ts_command_line_service_free` has returned, no call and no action's answer reaches the freed
  service, and a second service for an application already served fails, leaving the first as it
  was. And no undefined behaviour and no leak, for any arguments of the declared types, in the
  service and in the side that hands an action over, `ts_command_line_add_options`,
  `ts_command_line_get_action`, `ts_command_line_run`, `hand_over`, `run_here`, `on_ran_here`,
  `object_path`, `platform_data`, `nobody_answers` and `report`.
- Of `notifier.c`: no undefined behaviour and no leak for any answers and signals, with any values,
  and the server appearing, vanishing and being replaced at any point; `ts_notifier_body_markup`
  escaping `&`, `<` and `>`, as its contract in the spec states; and, once `ts_notifier_free` has
  returned, no answer or signal reaching the freed notifier.
- Of `networks.c`: no undefined behaviour and no leak, for any answers and signals of
  NetworkManager's, with any values, an SSID of any length or bytes among them, and any of
  `tailscaled`'s and the actions'; the current network's key only from the latest read of an
  activated wired connection's UUID, or an activated Wi-Fi connection's SSID whose mode isn't `ap`,
  as `ts_network_key` writes it, its name valid UTF-8; rules one at a time, each for a network the
  computer joined, beginning only while it's marked and the administrator's policy neither hides the
  marks nor stops the user choosing exit nodes, and running at most the action `ts_netrule_decide`
  gives, and none while `tailscaled`'s own policy sets the exit node, after a failed read, once the
  network was marked anew or an exit node chosen by hand, or for a node not in `tailscaled`'s
  status; the rule of the network joined last running after any begun before it; and, once a
  `TsNetworks` is disposed, no answer or signal of NetworkManager's reaching it and no rule
  beginning, a rule still out starting no action. The known limit the section on
  security-critical code states stands, and the run states it as one: a rule begun for a network may
  still act once the computer has left it.

It refuted the other three, 152 to 154, that a click activates only one of Tailspin's notifications
still shown, that an activation token goes only with the click it came for, and that a body is
escaped exactly when the server it goes to takes markup, with a program that runs `notifier.c`
against two fake notification servers. A server's answer counted for the server after it once
Tailspin had seen it vanish or be replaced: a late answer to `Notify` put its ID among Tailspin's
shown notifications, so that a click on another program's notification with that ID on the new
server ran Tailspin's action and took the token given for it, and Tailspin's next notification of
that kind asked the new server to replace it; and a late answer to `GetCapabilities` decided markup
and actions for the notifications waiting, which went to the new server. The ticket's thread had
asked the owner, during the spec's run, whether to require it; the owner chose to require it, and to
fix the code if a run refuted it.

3722edf fixes it as the run's summary proposed. The notifier counts the servers it has seen go,
`forget_server` adding one; each `Notify` and `GetCapabilities` call keeps the count it was sent
with; `on_notified` and `on_capabilities` ignore an answer whose count no longer matches; and when
the server goes while the capabilities are asked, `forget_server` asks again, so that the waiting
notifications go out with what the next server says, or are dropped if none answers. A second run,
at 3722edf, labelled COMPLETE_WITH_ERRORS, Review Suggested, in the [comment that reports
it](https://github.com/horststaley/tailspin/pull/76#issuecomment-7462948507): 223 of 256 properties
proved, 1 refuted, 32 unresolved. It proved 151, 152, 153, 155 and 156 at 3722edf, and refuted 154
another way: a live server can answer `GetCapabilities` with the D-Bus error
`org.gtk.GDBus.UnmappedGError.Quark._g_2dio_2derror_2dquark.Code19`, which GDBus gives as
`G_IO_ERROR_CANCELLED`, and `on_capabilities` took that for Tailspin's own cancel, so that the
notifications waiting were never sent while that server stayed. The owner chose to require this too,
and to fix the code if refuted. f7428b4 has `on_capabilities` tell the notifier's own cancel by its
cancellable, a reference to which each `GetCapabilities` call keeps, not by the error's code, so
that any error from a live server counts as no server; and `on_portal_added` likewise, which had the
same test, and left a notification a portal refused with that error counted as shown.
`tests/notifier_test.c` tests both fixes, after the runs' programs, and fails against the code
before each; b8f330b changes only those tests, which made the notifier before the fake server took
the name.

The third run, at b8f330b, on `notifier.c` and `notifier.h` with the Makefile as context: 224 of 256
properties proved, none refuted, 32 unresolved. The [comment that reports
it](https://github.com/horststaley/tailspin/pull/76#issuecomment-7466589792) labels it COMPLETE, and
its summary says all six of the notifier's hold, with a row of memory safety for each of the file's
18 functions:

- 151: no undefined behaviour and no leak, each `Sent` and each `Asked` freed exactly once,
  cancellation included, and each reference to the cancellable they keep dropped exactly once.
- 152 and 153: a click activates only one of Tailspin's notifications that is still shown, with its
  kind, an answer from a server Tailspin has seen vanish or be replaced making no ID count as shown,
  however many replacements come while it is out; and a token goes only with the first click on its
  notification after it, as the ticket's thread chose, a token that comes after its click going with
  the next click on that notification, and once.
- 154, with no exception but the limit below: a body is escaped, and the action offered, exactly as
  the capabilities of the server the `Notify` goes to say, and an answer from a server since gone,
  an error included, never decides them for the server after it; any error from a live server
  counts as no server, so that the waiting notifications are dropped and the next asks again; and a
  body goes to the portal as text.
- 155: `ts_notifier_body_markup`, unchanged, meets its contract.
- 156: once `ts_notifier_free` has returned, nothing reaches the freed notifier, though a second ask
  or a portal's call is still out: its callback sees the cancel through its own reference to the
  cancellable, drops it and touches only its own record.

The two programs with which the runs refuted 152 to 154, run again at b8f330b under AddressSanitizer
and UndefinedBehaviorSanitizer, the summary says, report nothing and exit 0: a test, not a proof.
Aristotle's formal contracts for `notifier.c`'s functions, which the second run couldn't deliver for
3722edf, so that until the third its contracts for `ts_notifier_show`'s side and the callbacks
described `main`'s code, now describe b8f330b; this repository doesn't keep them.

A known limit, which the runs state on 154's row, not as a property, and which no fix of this kind
can meet: a `Notify` sent after the bus has handed `org.freedesktop.Notifications` to another
server, but before Tailspin's watch of the name reports it, still goes out with the old server's
markup and actions, and its answer counts only until the watch reports the change. Meeting it would
mean sending each call to the server's unique name. The fix errs the other way too: an answer the
new server gives to a call sent before the watch reports the change is ignored, so that
notification shows, but Tailspin takes no click on it and doesn't replace it.

The proofs take as conditions on their callers, which the ticket's thread chose when the spec's run
asked, and which pass B of this group, on the window's code, is to check:

- `ts_networks_set_trust` is given a `key` that neither the list of networks nor the settings own,
  valid till it returns, its `changed` handlers included, as Preferences, its one caller through
  `ts_window_set_network_trust`, passes a copy.
- The notifier's `activated` callback never frees the notifier, and the `changed` and `ruled`
  handlers of a `TsNetworks` never dispose it or drop its last reference; none of them runs a nested
  main loop on the default main context. The window's are `on_notification_clicked`,
  `on_networks_changed` and `on_network_ruled`.
- `actions.h` as the command line uses it: the actions' names, which take a target, that
  `ts_actions_run_for` copies its arguments and calls back exactly once, and the signatures of the
  `started` and `done` signals, which pass B's first half proves of `actions.c`.
- `ts_client_fetch_finish` gives NULL when the cancellable given to the fetch was cancelled before
  it, as GTask's check of the cancellable does, which no call that reads `tailscaled` turns off but
  the transfers'.

They assume, too, as the summaries list: x86-64 Linux and C11, in the production build, with
behaviour the C standard leaves to the implementation as GCC and Clang give it there; GLib's, GIO's
and GDBus's functions behaving as their documentation says, and as GLib 2.80 does where the code
relies on more; allocation never failing; callbacks running on the main context, once each, after
the call that queued them returns, a cancelled call's seeing `G_IO_ERROR_CANCELLED`, and each
getting its own call's data and result; GLib's watch of a name reporting a new owner as the old one
vanishing, then the new appearing; GObject's own `dispose` and `finalize` using only GLib's part of
a `TsNetworks`; the functions of `src/core`, `actions.h`, `client.h`, `settings.h`, `policy-file.h`
and `netrules.h` doing as their headers state; and fewer than 2^32 rises of `networks.c`'s `reading`
and `listing` counts while one read is out, of its `hand_chosen` while one rule runs, and of the
notifier's count of servers while one call is out. The fix adds three about cancellables:
`g_cancellable_is_cancelled` gives TRUE once the cancellable is cancelled and FALSE before;
`g_object_ref` and `g_object_unref` add and drop a reference to it; and a reference to it points to
a live object, whose `struct _GCancellable` needs no more alignment than its `GTypeInstance`, as the
cast in GLib's `g_object_ref` macro relies on. Any other program may send any signal the code
subscribes to, and a server may answer any call late, with any value or error, or vanish or be
replaced at any time. The proofs show partial correctness: they don't claim that any call returns.

The runs' files: the first had `command-line.c`, `notifier.c`, `networks.c`, `command-line.h`,
`client.h`, `notifier.h`, `networks.h` and `settings.h`, with the Makefile and eleven of
`src/core`'s headers as context, `localapi.h`, `drive.h`, `netcheck.h`, `policy.h`, `prefs.h`,
`serve.h`, `services.h`, `status.h`, `suggest.h`, `taildrop.h` and `netrules.h`, and the request
gave nine more in its text, as they are at 5c13afe but for their comments: `actions.h`,
`accounts.h`, `flatpak.h` and `policy-file.h` of `src/ui`, and `profiles.h`, `format.h`, `prefix.h`,
`ping.h` and `derpmap.h` of `src/core`. The second and third had `notifier.c` and `notifier.h`, with
the Makefile as context. Since 5c13afe, `main` has changed the Makefile only in the tests' build and
in targets it adds, and none of the runs' other files.

## The actions and the application's start

`src/ui/actions.c`, which runs Tailspin's actions one at a time for the window, the tray, GNOME's
search, the command line and any program that activates the actions GLib exports, and
`src/ui/main.c`, which reads the command line, starts the application and exports its actions and
its D-Bus callbacks, in [#78](https://github.com/horststaley/tailspin/pull/78), the first half of
group 2's pass B, two runs for CDT-81. They checked the 28 properties of `src/ui`'s spec stated for
this pass, items 257 to 284 of the spec run that `src/ui/aristotle-spec.md` names, which #78 brings
in: 257 to 274 on the actions, 275 to 284 on `main.c`. The first run refuted one of the actions',
#78 fixed `actions.c`, and the second proved all 28 at #78's 66b0b65, with a row of memory safety
for each function of the two files, and proved again pass A2's properties of `command-line.c` under
a contract that run had stated wrongly. All 28 hold, the actions' at #78's code, `main.c`'s at
`main`'s. The 32 properties the second run left unresolved are rows on files it didn't have: group
1's on `client.c` and `files.c`, and the row on the tray's registration that the first pass's run
proposed, in the section on the tray's menu and icon and GNOME's search, on `main`.

The first run, at 92dc91e, before #78 changed any code, so that the two files and their headers read
as on `main` at 5e60123: 287 of 363 properties proved, 1 refuted, 75 unresolved. The [comment that
reports it](https://github.com/horststaley/tailspin/pull/78#issuecomment-7473865539) labels it
COMPLETE_WITH_ERRORS, Review Suggested. It proved 17 of the actions' 18 properties, and each
function of `actions.c` with its own row of memory safety, 46 in all: the actions' names and the
targets they take; that `ts_actions_add_to` adds exactly the six actions, and an activation runs
only the action activated, with the target of its declared type; `ts_actions_run_for` keeping its
own copies and calling back once, after the action's `done`; `find_exit_node` and `find_account`; no
undefined behaviour and no leak; #36's five properties, the application held exactly while an action
runs and released once, the actions run one at a time in the order asked, the policy's refusal and
consistent bookkeeping; and what each action sends `tailscaled`, as the inventory states it, and
that no action changes anything else. It could check none of `main.c`'s 10 properties nor its 33
rows: `main.c` includes `<adwaita.h>`, and GTK 4's headers through `window.h`, `mini-window.h` and
`popover-grab.h`, and the run had neither.

It refuted 266, that however many actions wait, the depth of nested calls doesn't grow with them,
with a program that queues 400000 actions refused before any request and overflows the stack, at
about 48 bytes a level: `finish` called `start_next`, which started the next action, whose own
`finish` called `start_next` again. The ticket's thread had asked the owner, during the spec's run,
whether to require it; the owner chose to require it, and to fix the code if a run refuted it.
66b0b65 fixes it as the run's summary proposed: `finish` no longer starts the next action; when
actions wait, it queues `start_waiting` on the main context, with a reference to the `TsActions`,
and hands it the ended action's hold on the application, which `start_waiting` releases, with its
reference, once the next action has taken its own; and `start_next` starts nothing while that start
waits. `test_long_queue` in `tests/actions_test.c` queues 100000 such actions behind a connect and
checks that they end in order and the stack grows by less than 64 KiB; against `main`'s code it
overflows the stack.

The run noted a conflict with pass A2's: its proofs of `command-line.c` had assumed that
`ts_action_get_name` and `ts_action_get_failure` hand their string to the caller. They don't: each
gives a borrowed `const char *`, a static string or gettext's translation, valid for the process's
life, and `command-line.c` only borrows it, so its code was right and the assumption wrong.

The second run, at 66b0b65, on `actions.c`, `main.c` and `command-line.c`: 332 of 364 properties
proved, none refuted, 32 unresolved. The [comment that reports
it](https://github.com/horststaley/tailspin/pull/78#issuecomment-7499613448) labels it COMPLETE, and
its summary says every property asked about holds:

- Of `actions.c`: 266, `finish` never starting the next action itself, so that the depth of nested
  calls doesn't grow with the actions waiting, with nothing reaching freed actions and the ended
  action's hold released only once the next has taken its own; and again 257 to 265 and 267 to 274,
  the hold's and the order's among them, with a row of memory safety for each function,
  `start_waiting` included.
- Of `main.c`, in the production build, with all 33 of its rows of memory safety, one for each
  function: no undefined behaviour and no leak, for any arguments, options, `$TAILSPIN_SOCKET`,
  files named, search terms, IDs, platform data and activations; pass A1's obligation, that the
  actions a tray click activates and the search provider's six callbacks free neither the tray, its
  menu nor the provider, and run no nested main loop on the default main context, `on_quit` only
  queueing `quit_windows`; what GNOME's search reaches, `search_state` giving the snapshot the
  window shows, the pins of its account and its choice of offline devices, or nothing without a
  window, `search_hold` and `search_release` only holding and releasing, and the three that show a
  device, a service or the search's terms passing them, unchanged, only to the full window;
  `tailspin-hidden`, sent only by a start with `--hidden` and read only as a boolean, keeping hidden
  only the window its activation makes; a failed action told in a notification only when no window
  is open and its caller doesn't say it reports failures itself; each exported action reaching only
  its own handler, with the target type declared, and any other name or type none; a notification's
  kind passed only to the window's `ts_window_open_notification`, unchanged; quitting closing the
  windows only from an idle, over a copy of their list; files opened handed only to the window's
  `ts_window_send_opened`, unchanged and in order; and `main` and `on_handle_local_options` reading
  `--version`, the socket, the action, the files and the other options as item 284 states, an
  address that doesn't parse or a malformed action ending the process with no action run and no
  window, an action run once through `ts_command_line_run` with the application ID for that socket,
  and every window made talking to that socket.
- Of `command-line.c`: 148 to 150 and the rows of memory safety 179 to 198 again, under the contract
  as it is, which the run proves follows from its proofs of `actions.c`.

The proofs of the three files take each other's functions as their headers state them, each such
contract matched to a property proved of the other file at 66b0b65, as the ticket's thread chose
when the run asked, not one proof across the three. Two parts of them no run proves: that
`ts_action_failure_reason` gives valid UTF-8 for a message in valid UTF-8, which follows if
gettext's translations are, and that the target `ts_command_line_get_action` finds is valid UTF-8,
which rests on GLib's documented guarantee for a string `GVariant`. The run found no condition on
its callers that `main.c` fails to meet.

The proofs take as conditions on their callers, as the first run stated them, which pass B's second
half, on the window's code, is to check: `ts_actions_run_for` and `ts_actions_run` are given a live
`TsActions`, a target NULL or a NUL-terminated string, and platform data NULL or a live `GVariant`
of any type; they are called while no action runs, or from inside the running one's `started` or
`sent`, while it waits for `tailscaled`, or from an ended action's `done` handler or callback; and
there is one `TsActions` per process, finalized only while no action runs or waits.

They assume, as the summaries list: x86-64 Linux and C11, in the production build, without
`TS_TEST_SCREENSHOTS`; GLib's, GIO's and GDBus's functions behaving as their documentation says, and
as GLib 2.80 does where the code relies on more, those that run `main.c`'s own code, such as
`g_application_run` running its handlers, only as its proofs show that code behaves; allocation
never failing; callbacks and signal handlers running on the main context, once each, after the call
that queued them returns; another program's activation reaching an action's handler only through
`g_simple_action_activate`, which does nothing for a disabled action or a target missing or of
another type; GCC and Clang giving the incomplete `GVariantType` and `GAction` alignment 1;
gettext's translations being valid UTF-8 and keeping their formats' conversions; and the functions
of `window.h`, `mini-window.h`, `client.h`, `notifier.h`, `settings.h`, `search-provider.h`,
`accounts.h`, `policy-file.h`, `search.h`, `popover-grab.h`, `translations.h` and `src/core` doing
as their headers state, `ts_settings_free` accepting NULL. For `main.c`, the second run had, in
place of GTK 4's and libadwaita's headers, two stand-ins declaring only the names `main.c` and the
headers it includes use, which
[`docs/verification/standin/gtk/gtk.h`](verification/standin/gtk/gtk.h) and
[`docs/verification/standin/adwaita.h`](verification/standin/adwaita.h) keep, each of their
declarations unchanged, with the names pass B2's files use added, and took the functions they
declare to behave as GTK 4.14's and libadwaita 1.5's documentation says:
`gtk_application_get_windows` giving a list the application owns, valid till a window is added or
removed; `gtk_application_set_accels_for_action` copying what it's given; `gtk_window_close` asking
the window to close, which may free it; `gtk_disable_setlocale` only keeping GTK from calling
`setlocale`; and `gdk_display_get_default` giving the default display or NULL. Any other program may
activate any exported action, with any target of any type, in any order, any number of times, and
send any platform data. The proofs show partial correctness: they don't claim that any call returns.
Not proved: the build with `TS_TEST_SCREENSHOTS`, `window.c` and the window's own actions, which are
pass B2's, and the code behind `client.h` and `src/core`'s headers.

The runs' files: the first had `actions.c` and `main.c` with fourteen of `src/ui`'s headers, and the
Makefile and fifteen of `src/core`'s headers as context, `localapi.h`, `prefs.h`, `profiles.h`,
`status.h`, `suggest.h`, `policy.h`, `netcheck.h`, `serve.h`, `sidebar.h`, `traffic.h`,
`taildrop.h`, `drive.h`, `netrules.h`, `services.h` and `derpmap.h`, and the request gave five more
in its text, as they are at 92dc91e but for their comments: `translations.h` of `src/ui`, and
`pins.h`, `relay.h`, `ping.h` and `notices.h` of `src/core`. The second had `actions.c`, `main.c`
and `command-line.c` with thirteen of `src/ui`'s headers, `actions.h`, `client.h`, `command-line.h`,
`window.h`, `notifier.h`, `search-provider.h`, `settings.h`, `accounts.h`, `policy-file.h`,
`search.h`, `connection-check.h`, `ping-run.h` and `flatpak.h`, with the same context, and gave in
its text those five, `popover-grab.h` and `mini-window.h`, as they are at 66b0b65 but for their
comments, and the two stand-ins. Since 5e60123, `main` has changed, of the runs' files, only the
Makefile's version, which `--version` prints.

## The window's Taildrop

`ts_files_send_opened` and `ask_where` in `src/ui/files.c`, which ask which device to send the files
opened with Tailspin to, and `on_drop` in `src/ui/peer-page.c`, which sends a device files another
program drops on its page, in [#81](https://github.com/horststaley/tailspin/pull/81), the first part
of group 2's pass B2 for CDT-81. Pass B2 states 22 properties of `src/ui`'s spec, items 365 to 386
of the spec run that `src/ui/aristotle-spec.md` names, which #81 brings in, on `window.c`, `files.c`
and the pages. Two runs asked for all 22 at #81's e489897 and settled none of them: the first
stopped when the credits ran out, with 334 of its 472 properties proved and none refuted, and the
second was cancelled at the same count. The owner chose to split the pass into runs of a few files
each, `window.c` last.

The third run, at e489897, checked item 369 on `on_drop`; item 381 on the files opened, but for its
first sentence, which is `window.c`'s; and item 365's rows of memory safety for the functions of
`files.c`, `peer-page.c`, `sharing-page.c` and `file-sharing-page.c` that it names. It proved item
381's part: `ts_files_send_opened` refuses the files while the policy, read again, locks Taildrop,
keeping none; the dialog lists only the devices that a read with `tailscaled` running shows
`ts_taildrop_can_send` able to take files; Send is enabled only once the user picks a row;
`on_chooser_response` calls `ts_files_send` once, with the picked device's stable ID and exactly the
dialog's files, only for Send with a device chosen and while the window has its files' state; and
one dialog asks at a time. It proved memory safety for `ts_files_send_opened`, `ask_where`,
`on_chooser_activated`, `on_chooser_response`, `on_chooser_closed`, `ask_new`, `ask_free`,
`ask_closure_free`, `on_drop_accept`, `ts_sharing_unavailable` and `ts_file_sharing_unavailable`.

It refuted item 369 and `on_drop`'s row of memory safety: `on_drop` counted the dropped list in a
`guint`, so for a drop of 2^32 - 1 files `n + 1` wrapped to 0 and it wrote through the NULL that
`g_new0` gave, and for one of 2^32 or more it wrote past the array's end. For any drop of fewer
files it proved both: exactly the dropped files go, in order, to the device the page shows, and only
while it can take them, and `on_drop_accept` and `ts_peer_page_update_files` match the item. Its
reproducer ran drops of 0, 3 and 1,000 files clean under AddressSanitizer and UBSan, and showed the
allocation giving NULL for that count; the drop of 2^32 - 1 files, whose list needs 64 GiB, wasn't
run. The owner decided the limit on card 800: in #81, `on_drop` counts the list in a `gsize`, in
`ts_files_list_array` in `files.c`, and refuses a drop of `G_MAXUINT` files or more, sending nothing
and returning FALSE before any array is allocated, and item 369 says so. The files test checks
`ts_files_list_array` with the limit set to 4 files in the tests' build.

The fourth run, at #81's 0c521b1, checked the fix: it proved item 369 whole, with the limit, for a
drop of any length, `on_drop`'s row of memory safety, and a row for `ts_files_list_array`, which
counts in a `gsize` that never wraps, and, for a list of `G_MAXUINT` files or more, allocates
nothing and gives NULL. It checked the third run's other results again at 0c521b1, and they hold.
That run had item 369's text from the request, which quoted the limit, not the spec file. It assumed
what the third run did, and that no `window.c` function frees the `TsFiles` or the page, that GTK
calls the handlers with a page `ts_peer_page_new` made, on a window `ts_window_new` made, that
`ts_files_list_array` gets a well-formed list and a writable `guint`, and that
`ts_taildrop_can_send` does as `taildrop.h` states.

The third run assumed of `window.c` what item 381's first sentence says, that
`ts_window_send_opened` hands the files opened to `ts_files_send_opened` only while the window has
its files' state, and that the window's functions behave as `window.h` states, among them
`ts_window_present_dialog`, which "one dialog at a time" relies on; pass B2's runs on `window.c`
proved the first and that contract, in the section on what shows the window. It took GLib's and
GIO's functions to behave as GLib 2.80 documents them, and those of GTK 4.14 and libadwaita 1.5 as
their documentation says, through the stand-ins
[`docs/verification/standin/gtk/gtk.h`](verification/standin/gtk/gtk.h) and
[`docs/verification/standin/adwaita.h`](verification/standin/adwaita.h), relying on no GTK or
libadwaita struct's size or fields; allocations never failing; callbacks running on the main
context, once each; a drop's value being any value GTK's drop target gives; and the functions of
`client.h`, `settings.h`, the other headers of `src/ui` and `src/core` doing as their headers state.
The proofs show partial correctness: they don't claim that any call returns. Not proved: the build
with `TS_TEST_SCREENSHOTS`, `window.c`, and items 366 to 368, 370 to 380 and 382 to 386.

The run's files were `files.c`, `peer-page.c`, `sharing-page.c` and `file-sharing-page.c`, with
`src/ui`'s `files.h`, `peer-page.h`, `sharing-page.h`, `file-sharing-page.h`, `window.h`,
`accounts.h`, `exit-node-menu.h`, `flatpak.h`, `traffic-graph.h`, `client.h` and `settings.h`, and
as context the two stand-ins and `src/core`'s `taildrop.h`, `prefix.h`, `prefs.h`, `status.h`,
`localapi.h`, `format.h`, `ping.h`, `pins.h`, `relay.h`, `services.h`, `ssh.h`, `serve.h`, `drive.h`
and `notices.h`. It used from the module's project, where the run of
[#78](https://github.com/horststaley/tailspin/pull/78) at 66b0b65 had put them, `src/core`'s
`derpmap.h`, `netcheck.h`, `netrules.h`, `policy.h`, `profiles.h`, `suggest.h` and `traffic.h`,
`src/ui`'s `connection-check.h`, `ping-run.h` and `policy-file.h`, each unchanged at e489897, and
the Makefile, whose only change since is its version. #81 has changed, of the run's files,
`peer-page.c`'s `on_drop`, `files.c` and `files.h` by adding `ts_files_list_array`, and `files.c`'s
`on_saved`, as the section on what holds across the window's code records, with the run that proved
it again.

## The window's actions that change `tailscaled`

The actions in `src/ui/window.c` that change `tailscaled`, which switch the account, log out, use or
change the exit node and connect, in [#81](https://github.com/horststaley/tailspin/pull/81), the
second part of group 2's pass B2 for CDT-81, after the window's Taildrop. One run at #81's 0c521b1,
the first on `window.c` since the owner split the pass (card 782), checked items 366, 367, 370, 371,
377, 380 and 386 of `src/ui`'s spec, item 379's first bullet, and item 365's rows of memory safety
for sixteen functions of `window.c`. It refuted nothing, so the run asked no change of the code.

It proved three items whole, and item 379's first bullet. Item 366: `ts_window_init` adds exactly
the 23 actions of its table, each exported name reaching only its own handler, with the target type
and first state the table declares, and `why-locked` is never enabled; the run took
`g_action_map_add_action_entries` as GIO 2.80 documents it, for the one call `ts_window_init` makes,
and checked the table's 23 entries one by one. Item 371: the logout dialog's body is plain text,
with the command `ts_operator_command` gives only when the operator `tailscaled` names is the user
running Tailspin, and the control server's URL, as text, only when it isn't Tailscale's server. Item
377: `on_exit_node_changed` changes the exit node only while its action is enabled, and only through
one action run by `ts_actions_run`, nothing when the target is the choice the window shows, and
`on_use_exit_node_changed` and `on_connected_changed`, with `set_connected`, run one action each,
only while theirs is enabled. Item 379's first bullet: the window gives `ts_actions_run` and
`ts_actions_run_for` a live `TsActions` and calls them only at the times pass B1's proofs require,
and `on_action_started`, `on_action_sent` and `on_action_done` call no `ts_actions_` function, but
for `ts_actions_error_quark`, and finalize nothing; its other bullets are for a later run. It proved
item 365's rows for `ts_window_init`, `update_accounts`, `has_account`, `on_account_changed`,
`on_logout_action`, `on_logout_response`, `logout_body`, `has_other_accounts`,
`on_exit_node_changed`, `ts_window_use_exit_node`, `on_use_exit_node_changed`,
`on_connected_changed`, `set_connected`, `on_action_started`, `on_action_sent` and `on_action_done`:
no undefined behaviour and no leak.

Four items stay open, with each call's part proved. For item 367, it proved what `update_accounts`
does on each call, each account's target its profile's ID as `tailscaled` gave it, and that the ten
menus `build_menu` and `build_tray_menu` make are different objects. For items 370, 380 and 386, it
proved what `on_logout_response` and `on_account_changed` do on each call, and that from a logout's
or a switch's send its flag stays set until `on_fetched` shows a read begun after the answer, a read
it cancels or drops leaving the flag set. What C's semantics can't show from these functions alone
is that the window's other functions leave the menus, the flags and the change counts alone between
the calls. The run stated what is left, for the runs on the rest of `window.c`; the section on what
holds across the window's code says how far they took it:

- for item 367: every `window.c` function other than `update_accounts`, `update_policy`,
  `update_menus`, `update_tray`, `menu_button`, `build_menu`, `build_tray_menu` and
  `ts_window_finalize` leaves the six menu pointers, the items of `accounts`, `menu` and
  `tray_accounts`, `accounts_shown`, and `item_reasons[TS_POLICY_ACCOUNTS]` as they were, except
  through those functions;
- for items 370, 380 and 386: between a logout's or switch's send and the read after its answer,
  every other `window.c` function that runs leaves `logout_pending`, `switch_pending`,
  `edit_changes` and `edits_pending` alone, except through `change_sent`, `change_answered`,
  `ts_window_changed` and `apply_snapshot`;
- and for those three: each `change_answered` answers a change that an earlier `change_sent` counted
  and that hasn't been answered yet, so `edits_pending` counts exactly the changes still waiting for
  an answer.

The proofs of items 370, 380 and 386 hold under two limits the owner kept. The window counts the
changes it sends and their answers in `edit_changes`, a `guint`, to drop a read that began before
one of them; the proofs hold for fewer than 2^32 counted changes during any one read, the owner's
limit on card 841. It counts the changes still waiting for their answers in `edits_pending`, another
`guint`; the proofs hold for fewer than 2^32 - 1 changes waiting for their answers at once, a
separate limit the owner kept on card 851.

The run assumed item 384, that `update_actions` enables each action as its menu item would be, which
item 386 and the enabled checks of items 370, 377 and 380 rely on, and `window.c`'s contract for
`apply_snapshot`, as the ticket's thread gave it: it is reached only from `on_fetched`, for a read
that isn't dropped; it sets `logout_pending` and `switch_pending` to FALSE and leaves `edit_changes`
and `edits_pending` as they were; it doesn't finalize or dispose of the window; it calls
`update_actions` before it returns; and it runs no action and sends no logout. The section on the
window's reads and its counts of changes proves the contract; item 384 stays open, as the section on
what enables the window's actions states. It took `actions.h`'s functions as pass B1 proved them,
`notifier.h`'s and `networks.h`'s as pass A2 did, `tray.h`'s as pass A1 did, `files.h`'s as the runs
on the window's Taildrop did, and the other headers' functions as they state; text to be UTF-8 where
the headers say so; GLib's, GIO's and GDBus's functions to behave as their documentation says, and
as GLib 2.80 does where the code relies on more, and GTK 4.14's and libadwaita 1.5's as theirs does,
through the stand-ins; an activation from another program to reach an action's handler only as GLib
2.80's `g_simple_action_activate` and `g_action_change_state` let it, with any target of its type,
in any order and any state of the window; allocations never failing; callbacks running on the main
context, once each, after the call that queued them returns; and x86-64 Linux and C11. The proofs
show partial correctness: they don't claim that any call returns. Not proved: the build with
`TS_TEST_SCREENSHOTS`, items 368, 372 to 376, 378, 379's other bullets, 381's first sentence, 382 to
385 and item 365's other rows, and what remains of items 367, 370, 380 and 386.

The run's files were `window.c`, with `src/ui`'s `window.h`, `actions.h`, `accounts.h`,
`exit-node-menu.h`, `files.h`, `peer-page.h`, `notifier.h`, `networks.h`, `tray.h`, `settings.h`,
`client.h` and `policy-file.h`, and as context the two stand-ins and `src/core`'s `prefs.h`,
`prefix.h`, `status.h`, `profiles.h`, `policy.h`, `localapi.h`, `http.h`, `ipnbus.h`, `taildrop.h`,
`format.h`, `pins.h`, `sidebar.h`, `suggest.h` and `traffic.h`. `window.c` reaches 57 of the
repository's headers; the run used the other 31 from the module's project, each unchanged at 0c521b1
since the run that put it there: `src/core`'s `notices.h`, `ping.h`, `relay.h`, `ssh.h` and
`watch.h` and `src/ui`'s `about.h`, `automatic-page.h`, `bus.h`, `control-server.h`,
`file-sharing-page.h`, `mini-window.h`, `mullvad-page.h`, `offer-route.h`, `preferences.h`,
`rename-share.h`, `service-page.h`, `share-port.h`, `sharing-page.h`, `tray-status.h` and
`watcher.h`, from the first two runs of pass B2, at e489897; `src/core`'s `drive.h`, `serve.h` and
`services.h` and `src/ui/flatpak.h`, from the run on the window's Taildrop at e489897; `src/core`'s
`derpmap.h`, `netcheck.h` and `netrules.h` and `src/ui`'s `connection-check.h`, `ping-run.h` and
`search.h`, from the run of [#78](https://github.com/horststaley/tailspin/pull/78) at 66b0b65; and
`src/ui/tray-icon.h`, from group 2's first run, at e18ab9e. It used the Makefile of #78's run, whose
only changes since are its version and the files test's `TS_FILES_MAX`, which the production build
doesn't set.

## What enables the window's actions

What decides which of the actions in `src/ui/window.c` are enabled, and the policy's locks on them,
in [#81](https://github.com/horststaley/tailspin/pull/81), the third part of group 2's pass B2 for
CDT-81, after the actions that change `tailscaled`. One run at #81's bcceec9, whose code is that of
0c521b1, checked items 373, 384 and 385 of `src/ui`'s spec, item 365's rows of memory safety for
sixteen functions of `window.c`, and, for each of them, the conditions the run on the actions that
change `tailscaled` left: that it leaves the menus, the logout's and switch's flags and the counts
of changes alone, and that it pairs each answer with a change sent. It refuted nothing.

It proved item 373 whole: `on_pin_changed` does nothing, leaving the window as it was, while the pin
action is disabled or `shown_pin` gives no ID, and otherwise, with the list of devices shown, the
account known and a service's page or another device's shown, writes only that ID's pin on that
account, with the value asked for, as `ts_settings_set_pinned` does, shows a toast exactly when that
write fails, keeping the pins, redraws the list and the Pin button, and sends `tailscaled` nothing.
It proved item 365's rows for `update_actions`, `set_action_enabled`, `can_change_control_server`,
`logged_out_idle`, `set_switches`, `update_pin`, `shown_pin`, `on_pin_changed`, `update_policy`,
`ts_window_get_item_state`, `ts_window_get_item_reason`, `ts_window_get_policy`, `show_message`,
`show_peers`, `holds_login` and `ts_window_read_policy`: no undefined behaviour and no leak. It
proved that all sixteen leave `logout_pending`, `switch_pending`, `edit_changes` and `edits_pending`
as they were; that fifteen leave the menus, `accounts_shown` and the accounts' reason as they were,
and `update_policy`, which may change them, changes only the reasons, each from the policy it just
read, so long as the menus are distinct, as `ts_window_init` leaves them; and that none calls
`change_sent`, `change_answered` or `ts_window_changed`, directly or through any callee, so the
pairing of answers with changes asks nothing of them.

Items 384 and 385 stay open, with each call's part proved. For item 384, that each action is enabled
exactly as its menu item would be, it proved that each of the sixteen keeps the item, and that the
item holds along any run of these calls and of other code that keeps it. What is left, in the run's
words: the other `window.c` functions must keep item 384; `drop_ping`, `update_pins`,
`update_sidebar`, `update_content`, `toast_error`, `update_menus`, `set_banner`,
`update_sidebar_banner`, `update_accounts` and `allowed` must keep the page the window's stack shows
and both connect switches' sensitivity; and the Pin button must not be one of the stack's pages. For
item 385, that no action the policy locks or hides is enabled, it proved that `update_actions`
enables the ten actions the item lists only while their item is shown, and `open-shared-folders`
only while Taildrive isn't hidden, that `why-locked` is never enabled, and that the getters give
exactly the window's item states, reasons and policy, and `TS_ITEM_LOCKED` and NULL for an item out
of range. What is left: `apply_snapshot` and `ts_window_init` must run `update_actions` after
`update_policy`, and item 384's condition must hold. Items 367 and 370 stay open on their conditions
for the rest of `window.c`, as the section on what holds across the window's code states. The spec
file in the repository cuts item 384's text short; the run proved it as the spec run states it
whole.

The run assumed what the run on the actions that change `tailscaled` did, the owner's two limits on
the counts of changes and `apply_snapshot`'s contract among them, and two contracts more: that
`ts_preferences_update` and `ts_mini_window_update` set only their own dialog's or mini window's
widgets, so they change neither the page the window's stack shows nor the connect switches'
sensitivity. It took GTK's stack and widgets to behave as GTK 4.14 documents them. The proofs show
partial correctness: they don't claim that any call returns. Not proved: the build with
`TS_TEST_SCREENSHOTS`, items 368, 372, 374 to 376, 378, 379's other bullets, 381's first sentence,
382, 383 and item 365's other rows, and what remains of items 367, 370, 380, 384, 385 and 386.

The run remarked, as no property, that `update_sidebar` sets `updating`, which keeps the pages'
controls from sending a change while the window sets them, back to FALSE at its end, not to the
value it had, as `sync_rows` does. Read at bcceec9, that loses nothing: no code that runs while
`updating` is TRUE reaches `update_sidebar`, `update_content`, `set_switches` or
`ts_window_files_changed`, the functions that set it FALSE. `update_sidebar` runs only from
`show_peers`, which `apply_snapshot` calls, and from the pin action's handler; the window's handlers
that reach those four return at once while `updating` is TRUE, but for `on_action_sent`, which runs
from the main loop; and the pages' handlers of a control the window sets return while
`ts_window_is_updating` holds. This is a reading of the code, not a proof.

The run's files were those of the run on the actions that change `tailscaled`, `window.c` and twelve
of `src/ui`'s headers, with the same sixteen files as context, and it used the same 31 headers and
the Makefile from the module's project, each unchanged at bcceec9.

## The window's reads and its counts of changes

How `src/ui/window.c` counts the changes it sends `tailscaled`, and which of its reads it shows, in
[#81](https://github.com/horststaley/tailspin/pull/81), the fourth part of group 2's pass B2 for
CDT-81, after what enables the window's actions. The runs on the actions that change `tailscaled`
and on what enables the actions assumed `apply_snapshot`'s contract, as the ticket's thread gave it,
and left the pairing of each answer with a change sent; one run at #81's cf3feea, whose code is that
of 0c521b1, on the production build, without `TS_TEST_SCREENSHOTS`, checked them for sixteen
functions: `apply_snapshot`, `on_fetched`, `change_sent`, `change_answered`, `ts_window_changed`,
`send_change`, `on_change_sent`, `on_logout_sent`, `drive_change_sent`, `on_share_changed`,
`on_folder_shared`, `on_control_server_read`, `on_control_url_set`, `ts_window_share_folder`,
`ts_window_share_port` and `ts_window_stop_share`. It refuted nothing.

It proved `apply_snapshot`'s contract: it is reached only from `on_fetched`, for a read that isn't
dropped; it sets `logout_pending` and `switch_pending` to FALSE and leaves `edit_changes` and
`edits_pending` as they were; it doesn't finalize or dispose of the window, runs no action and sends
no logout; and it calls `update_actions` before it returns. It proved, for item 385, that
`apply_snapshot` and `ts_window_init` each run `update_actions` after `update_policy`, with nothing
between that sets what `update_actions` reads back to an older state. It proved that each answer is
counted once for one change counted before it: `change_answered` runs once for each request whose
send `change_sent` counted, from `send_change`, `ts_window_share_port`, `ts_window_stop_share` or
`ts_window_share_folder`, after its count, or once for each action, from `on_action_done` while an
action runs; a request cancelled as the window closes, and a logout that worked after the window was
hidden to close, leave their count in `edits_pending`, which nothing reads once the window is gone.
It proved that `on_fetched` shows a read only while no change waits, when no change was sent or
answered since the read began, and when the read isn't stale, and otherwise drops it, leaving
`logout_pending` and `switch_pending` set. It proved item 365's rows for the sixteen functions, and
for thirteen helpers they call: no undefined behaviour and no leak. And it proved, for each of the
sixteen, the conditions the earlier runs left: that it changes the menus only through
`update_accounts`, `update_policy`, `update_menus` and `update_tray`, exactly what it does to the
flags and the counts of changes, and that it keeps item 384 whenever it returns to the main loop.

These results hold under the owner's two limits, fewer than 2^32 counted changes during any one read
(card 841) and fewer than 2^32 - 1 changes waiting for their answers at once (card 851). The run
proved from `ts_window_init` what `apply_snapshot` needs when it is called, that the window's list
of files told of exists and that no window function is running, given that the rest of `window.c`,
`ts_window_new` after `ts_window_init` among it, keeps that between returns to the main loop. It
assumed that the functions of `window.c` outside the run keep the page the window's stack shows and
the connect switches' sensitivity; that `switch_window` and `ts_files_update` keep the list of files
told of; and, of `src/core/status.c`, which no run has proved yet, that `ts_logged_out` holds only
in `tailscaled`'s NeedsLogin state, as its code at cf3feea says. It assumed what the runs on the
actions that change `tailscaled` and on what enables the actions did, and took each callback of
`client.h`'s and GLib's to run once, on the main context. The proofs show partial correctness: they
don't claim that any call returns. Items 367, 370, 380, 384, 385 and 386 stay open across the rest
of `window.c`, as the section on what holds across the window's code states.

The run's files, context and headers from the module's project were those of the two runs before it,
each unchanged at cf3feea.

## What shows the window: notifications, pages, the tray and quitting

What in `src/ui/window.c` shows the window and its pages, puts its icon in the tray and ends it, in
[#81](https://github.com/horststaley/tailspin/pull/81), the fifth part of group 2's pass B2 for
CDT-81. The owner capped what was left of the pass at 3,000 credits (card 895), and set this run's
share at 1,000, without the conditions on each function across `window.c` (card 896), which the
section on what holds across the window's code takes up. One run at #81's bc7c047, whose code is
that of 0c521b1, on the production build, without `TS_TEST_SCREENSHOTS`, checked items 368, 372,
374, 375, 376, 378 and 383 of `src/ui`'s spec, item 379's bullets but the first, the first sentence
of item 381, the contract on `ts_window_present_dialog` that the runs on the window's Taildrop
assumed, and item 365's rows for sixteen functions. It refuted nothing, and used 287 credits.
Aristotle marked it for review; its statements match the items as asked, with the conditions below
added.

It proved items 368, 372, 374, 376 and 383 whole: a notification's kind shows only what it names,
after presenting the window with the click's or the tray's activation token: `"files"` this device's
page at the files received, `"watch "` and an ID a device's page only for a device the snapshot
lists, a login's `"connection"` the full window, and any other kind nothing more, nothing sent
`tailscaled`; quitting closes the windows but for a dialog open in the window in use, call by call;
`ts_window_show_peer` and `ts_window_show_service` show only a device or service the snapshot lists,
and remember one asked for before a snapshot, and `ts_window_search` searches for `ts_search_fold`
of the terms given, which must be valid UTF-8, as the desktop's search gives them; the window keeps
`tailscaled`'s address, makes its icon at exactly the session bus's address and the application's
ID, and disconnects the actions' handlers in `stop_work`; and showing the mini window or the full
window only switches between them, keeps the choice and sends nothing. It proved the first sentence
of item 381, that `ts_window_send_opened` passes exactly the files given to `files.c` while the
window is in the application, and nothing after, and the contract the runs on the window's Taildrop
assumed: `ts_window_present_dialog` opens the dialog it's given in the full window, any `closed`
handlers it runs being other dialogs', so that Taildrop's chooser asks one dialog at a time. It
proved item 365's rows for `ts_window_open_notification`, `on_notification_clicked`,
`ts_window_show_peer`, `ts_window_show_service`, `ts_window_search`, `ts_window_present_mini`,
`ts_window_present_dialog`, `switch_window`, `present`, `present_from_tray`,
`ts_window_start_hidden`, `on_start_timeout`, `ts_window_add_tray`, `make_tray`, `ts_window_quit`
and `ts_window_send_opened`: no undefined behaviour and no leak, under three conditions on their
callers, which Tailspin meets. `ts_window_add_tray` is called at most once for a window, and
`ts_window_start_hidden` at most once: `main.c`'s `show_window` calls each once, right after
`ts_window_new` makes the window, before it can leave the application. A second `ts_window_add_tray`
after the window had left would leak the copy of the application's ID it kept. And
`ts_window_present_dialog` isn't given one of the window's own dialogs once the window has left the
application: those dialogs open only from the window's actions, which GTK no longer exports once the
window is removed, on a window that, destroyed, takes no input. The conditions are read from the
code, not proved.

Items 375, 378 and 379 are proved in part. For item 375, each call of `ts_window_start_hidden` and
`on_start_timeout` is proved, with the ten seconds' wait and each way it ends; open, that a window
started hidden isn't otherwise presented unless asked. For item 378, it proved that only `stop_work`
and `ts_window_set_tray_icon` free the tray, and nothing calls the latter, that only
`on_window_removed` and `ts_window_dispose` call `stop_work`, that no `dbusmenu.h` function is
called and no nested main loop run, that every model of the tray's menu is a `GMenu`, and that the
actions a tray's click activates and the tray's callbacks return with the window in its application
and the same tray; open, that the tray isn't freed, nor `stop_work` reached, during those calls. For
item 379, it proved that `ts_window_set_network_trust` passes its key on unchanged, that only
`stop_work` frees the notifier or disposes of the networks, that nothing calls
`g_application_activate`, and that the notifier's and the networks' handlers return with the window
in its application; open, that nothing frees them during those calls, and that a click that switches
windows keeps them. The run stopped there, at its share of the credits. The owner chose on card 912
that pass B2's last run, across `window.c`, settle these from the code's call graph; it argued them
from the graph, and they stay open, as the section on what holds across the window's code states.

The run assumed what the runs before it on `window.c` did, and that `gtk_window_set_startup_id`,
`gtk_editable_set_text` and `gtk_editable_get_text`, `g_signal_connect` and
`g_signal_handlers_disconnect_by_data` behave as GTK and GObject document them,
`ts_tray_take_token`, `ts_search_fold`, `ts_search_has_words` and `ts_bus_new` as their headers
state, and the notifier and the networks as `notifier.h` and `networks.h` state. The proofs show
partial correctness: they don't claim that any call returns. The run's files, context and headers
from the module's project were those of the runs before it, each unchanged at bc7c047.

Items 384 and 385, that each action is enabled exactly as its menu item would be and that none the
policy locks or hides is, stay open across the rest of `window.c`, with each call's part proved,
until the window's code is split. What is left of them isn't a fact the code's text settles:
`update_actions` reads fields that many of `window.c`'s functions write, so closing them takes a
proof for each of those functions, which a split into smaller files makes smaller. The owner chose
this on card 896.

## The window's actions without a target

What the actions without a target in `src/ui/window.c` do, in
[#81](https://github.com/horststaley/tailspin/pull/81), the sixth part of group 2's pass B2 for
CDT-81. The owner set this run's share of the 3,000 credits left for the pass (card 895) at 600,
without the conditions on each function across `window.c` (card 896), which the section on what
holds across the window's code takes up. One run at #81's 028c41d, whose code is that of 0c521b1, on
the production build, without `TS_TEST_SCREENSHOTS`, checked item 382 of `src/ui`'s spec, item 365's
rows for the sixteen actions without a target but the logout, which the section on the window's
actions that change `tailscaled` covers, and its rows for six static helpers they call. It refuted
nothing, and used 334 credits. Nothing it found calls for a change to the code.

It proved item 365's rows for `on_refresh_action`, `on_share_folder_action`,
`on_open_shared_folders_action`, `on_admin_console_action`, `on_show_offline_changed`,
`on_add_account_action`, `on_show_this_device_action` and `on_copy_address_action`, and for the
helpers `on_shared_folders_mounted`, `command_label`, `window_active`, `surface_focused`,
`on_window_event` and `on_copy_timeout`: no undefined behaviour and no leak, for any input, any
number of times. The rows for `on_preferences_action`, `on_about_action`,
`on_control_server_action`, `on_offer_route_action`, `on_share_port_action`, `on_present_action` and
`on_mini_window_action`, and for `on_search_action` while the mini window is in use, are proved
given a fact on the dialogs' handlers, and stay open until it is proved. The fact is that in the
window's GTK state every handler connected to any object's `closed` or `response` signal is one of
`window.c`'s `on_permission_dialog_closed`, `on_about_closed` or `on_logout_response`, with the
window as data, `src/ui/files.c`'s `on_chooser_closed` or `on_chooser_response`, with the files'
window as data, or its `on_delete_response`, with any data, or a function defined outside
`window.c`, `files.c`, `peer-page.c`, `sharing-page.c` and `file-sharing-page.c`; that
`ts_window_new` sets this up and every later function of `window.c` keeps it, connections left by
dialogs already finalized aside. During the run, the ticket's thread answered Aristotle's question
to keep to the run's share and leave this fact, which holds across `window.c`, for the pass's last
run. The code's text agrees with it: those six are the only handlers those five files connect to
either signal. But no run has proved it: pass B2's last run checked those connections by machine and
argued the rest, and the fact stays open, as the section on what holds across the window's code
states.

Item 382 stays open, with each action's part proved, some given that fact. No action sends
`tailscaled` a request, and the only reads are the window's own. `refresh` forgets when it last
asked which exit node `tailscaled` recommends, and a read of `tailscaled`'s state is under way after
it. `preferences` and `about` open their dialog, one at a time, in the full window, through
`ts_window_present_dialog`, given the fact. `control-server`, `offer-route` and `share-port` read
the policy again, and say in a toast why if it locks the item, else open its dialog, one at a time,
given the fact. `share-folder`, with a snapshot, and the policy, read again, not locking Taildrive,
opens the chooser with the account current then, and passes the folder chosen to
`ts_window_share_folder` with that account, but not once the window has left the application.
`open-shared-folders`, with access, mounts the folder, or asks the file manager in a Flatpak, and
with a problem toasts exactly what `ts_drive_access_problem` returned; the mount's callback opens
the folder on success or when it's already mounted, does nothing on a cancel or an error already
handled, and brings the window forward with any other error's message. `admin-console` opens the
console's URL only when it's known and the policy allows it. `search` shows the full window first,
given the fact while the mini window is in use, then the list, the search bar and the focus in its
entry. `show-offline` sets the state, redraws the list and keeps the setting. `add-account` brings
the window forward, reads the policy again and, if accounts aren't locked, shows the dialog with
exactly `ts_add_account_command`'s command for the user and the server. `present` and `mini-window`
switch windows through `switch_window`, given the fact. `show-this-device` shows the window in use
at this device's page, and copies this device's address at once exactly when `window_active` says
the window is active, else on a focus within the three seconds' wait; `copy-address` copies the
address `ts_tray_device_address` gives, then says so in a toast. `logout`'s part, opening the
confirmation dialog only, is item 370's, as the section on the window's actions that change
`tailscaled` records it.

The run assumed what the runs before it on `window.c` did; that `window.c`'s static data,
`update_menus`'s table of items and three functions' `__func__` names, is set up before `main` and
only read, which it took rather than proved, as `window.c` has no `main`; that
`ts_suggestion_asked_clear` clears only its record of when it last asked, that the text of
`ts_drive_access_problem` depends only on the snapshot, and that `ts_add_account_command` behaves as
`accounts.h` states; that GTK 4.14, libadwaita 1.5, GObject and GIO 2.80 behave as documented, with
the window's state and its focus reported as they say, and `g_file_mount_enclosing_volume_finish`
reporting the outcome of the result it's given; and that the mount's callback is given the file made
for Taildrive's address. The proofs show partial correctness: they don't claim that any call
returns. The run's files and context were those of the runs before it, but for four headers it read
from the module's project, `peer-page.h`, `notifier.h`, `networks.h` and `tray.h`, each unchanged at
028c41d.

## What holds across the window's code

What the runs on `src/ui/window.c` left to hold across all of it, in
[#81](https://github.com/horststaley/tailspin/pull/81), the last part of group 2's pass B2 for
CDT-81. The owner had planned (card 855) that this run close items 367, 370, 380 and 386 of
`src/ui`'s spec across `window.c` from a check of the code's text, assuming that every function of
`window.c` has no undefined behaviour, and (card 912) settle the open parts of items 375, 378 and
379 from the code's call graph, with run 78's condition on the list of files told of and the fact on
the dialogs' handlers that run 81 left. One run at #81's 941d2a6, whose code is that of 0c521b1, on
the production build, without `TS_TEST_SCREENSHOTS`, with a share of 1,000 credits, used 90 and
refuted nothing, but proved nothing new: Aristotle stopped early, as proving those facts over every
run of the code would take far more than the share, and marked the run for review. On card 959 the
owner chose to record them as open, each with what the run checked and the argument it gave, which
replaces card 855's plan: what is left goes to the split of `window.c` (CDT-89), with items 384 and
385.

What the run checked, by machine, on the compiled code of all 292 of `window.c`'s functions,
assuming that none has undefined behaviour, an assumption no run has proved function by function:
that only the functions the request listed name the six menu pointers, `accounts_shown`,
`item_reasons`, the logout's and switch's flags, the counts of changes and the list of files told
of; that each menu pointer is written only by the function that builds it, `accounts_shown` only by
`update_accounts` and `item_reasons` only by `update_policy`; that the flags are written only by
`apply_snapshot`, which clears them, `on_logout_response` and `on_action_sent`, and the counts only
by `change_sent`, `change_answered` and `ts_window_changed`; that the list of files told of is
stored only by `ts_window_init`, and changed only in `notify_changes` and freed only in
`ts_window_finalize`; that the fields' addresses are taken only to clear them, and none is kept;
that in `window.c`, `files.c`, `peer-page.c`, `sharing-page.c` and `file-sharing-page.c` the only
handlers connected to a `closed` or `response` signal are the six that run 81's fact names, by names
written out in the code; and that no function outside those that end the window, `stop_work`,
`on_window_removed`, `close_hidden`, `drop_mini`, `ts_window_quit`, `ts_window_dispose`,
`ts_window_finalize`, `ts_window_set_tray_icon`, `on_mini_close_request` and `on_logout_sent`, can
reach one of them, or destroy or close a window, quit the application, free the tray or the notifier
or dispose of the networks, unless one of those runs within the call.

What the run only argued from the code, and no run has proved: the step from those facts to every
run of the code. That is, that every other function of `window.c` leaves the menus, the flags and
the counts of changes as items 367, 370, 380 and 386 need, which run 75 stated; that the list of
files told of is kept as run 78 assumed; that the fact on the dialogs' handlers holds from
`ts_window_new` on, so that run 81's eight rows that rest on it, and item 382's parts that do, stay
open; and that the tray, the notifier and the networks aren't freed during the calls items 378 and
379 name, the handlers GTK runs within a call among them, and that switching windows keeps the
notifier and the networks. For items 370 and 380, `apply_snapshot`'s other conditions between
callbacks are argued too. Item 386 also rests on the open part of item 384: in `window.c` only
`update_actions` enables the seven actions it names, but nothing shows that no other code does. Run
79's contract on `ts_window_present_dialog` doesn't rest on the fact on the dialogs' handlers, and
stays proved.

The run found one way a window started hidden was brought up without anyone asking, against item
375: an automatic save of a received file that `tailscaled` refused for lack of the operator's
rights showed the operator's dialog, through `reveal`, in `files.c`'s `on_saved`. The owner chose to
fix it after the run (card 953), and #81's 7000000 tells that refusal as it tells the other failed
automatic saves, in a toast and on the file's row, without bringing the window up; the files test
checks it. One run at #81's 3236e84, run 83, on the production build, without `TS_TEST_SCREENSHOTS`,
with a share of 150 credits from the reserve, used 271 and refuted nothing, and Aristotle marked it
for review. It proved that, for an automatic save and whatever its result, `on_saved` calls none of
the window's functions that can present it. Its only calls that touch the window are `toastf`,
`hold`, `tell_done`, `start_next`, `ts_window_files_changed` and `ts_window_changed`. A check of
`window.c`'s text, not a proof, shows that the window's three of those reach no function that
presents a window. It also proved item 365's rows for `on_saved`, for `count_done` and for
`transfer_free` of a finished transfer: no undefined behaviour and no leak, for any result, while
the files' state is alive and after `ts_files_free`. For `count_done`, its stated contract had to
say that, without a device's ID, it hands back to the window the empty key it borrows. It proved
that the refusal reaches the toast and the row the fix gives them, with the save held to be tried
again, and that only a save by hand with no path and no local error reaches
`ts_window_report_failure`, with its answer. It didn't prove that `on_saved` makes no other toast or
hold on those paths, which would take a proof that records its calls to `files.c`'s own functions,
beyond the share. Nor did it prove that the calls are made before `on_saved` returns, which, as the
ticket's thread answered, is read from the code; the files test checks the refusal's case by
running. The run took `on_saved`'s callers to give it a started transfer and its operation's result,
and, while the files' state is alive, the transfer to be in that state's list on a window
`ts_window_new` made, and the files' settings to be the window's. It took GLib, GIO, GTK 4.14 and
libadwaita 1.5 to behave as documented, allocating memory never to fail, callbacks to run once each
on the main context, `g_hash_table_lookup` on the finished saves to give the one stored, which the
caller may change in place, `strcmp` and `g_strlcpy` to behave as C17 and GLib define them,
`ts_client_transfer_finish`, `ts_transfer_free`, `ts_localapi_succeeded`,
`ts_localapi_describe_failure`, `ts_taildrop_access_denied` and `window.h`'s functions to do as
their headers state, `gettext` to give the catalogue's translation, the translations to keep the
formats' conversions, as `msgfmt --check-format` checks when the catalogues are built, and
`files.c`'s `toastf`, `hold`, `tell_done` and `start_next` as the earlier runs proved them. The rest
of item 375, that nothing else presents a window started hidden unless asked, is argued from the
call graph, as above. The proofs show partial correctness: they don't claim that any call returns.

What is left of all this is a proof, for each of `window.c`'s functions, that it keeps these facts,
which a split of `window.c` into smaller files makes cheaper, as for items 384 and 385. The owner
chose to leave it to that split (CDT-89) on card 959. Pass B2's runs after the owner capped them
(card 895) used 982 of the 3,000 credits: 287, 334, 90 and 271.

Run 82 assumed what the runs before it on `window.c` did: that GLib 2.80, GIO, GTK 4.14 and
libadwaita 1.5 behave as documented, that allocating memory never fails, and the earlier runs'
proofs as they proved them. Its files and context were those of the run before it; it read
`files.c`, `peer-page.c`, `sharing-page.c` and `file-sharing-page.c` from the module's project, as
uploaded at 0c521b1 and unchanged at 941d2a6.

## The window's code split, and the archive's I/O kept apart

The split of `src/ui/window.c` for CDT-89, and the deciding taken out of the I/O in
`src/core/tar.c` and `src/core/taildrop.c`, change nothing Tailspin does. They move code so that
runs on a few small files can settle two things: what pass B2 left open across `window.c`, and the
clauses of #71's runs that the C model couldn't state. No run has checked this layout. The owner's
ticket on card 894 says CDT-81's thread runs the affected properties again after this change
merges, in the same projects, and card 983 puts CDT-81's groups 3 and 6 after it. This section
says:

- what each new file keeps to itself;
- which open conditions that settles from C's scoping or makes local;
- which results carry over unchanged;
- and what to run again.

### Where the window's state went

Each part keeps its state in a struct defined only in its own `.c` file. `window.c` holds a pointer
to it, made in `ts_window_init` and freed in `ts_window_finalize`, and reaches it only through the
part's header. So only the functions of one file can change a field, and a frame condition on that
field needs no other function of `window.c`.

**`src/ui/window-changes.c`** holds the counts of changes and the waits. `edits_pending` is now
`waiting`, `edit_changes` is now `count`, and `shown_changes` is now `shown`; `logout_pending`,
`switch_pending` and `action_running` keep their names. Only its 15 functions read or write them.

- Eight of `window.c`'s functions change them, each through one call, or two calls in
  `on_action_sent`'s case:

  | `window.c`'s function | Calls |
  | --- | --- |
  | `change_sent` | `ts_window_changes_sent` |
  | `change_answered` | `ts_window_changes_answered` |
  | `ts_window_changed` | `ts_window_changes_made` |
  | `on_fetched` | `ts_window_changes_read_shown` |
  | `ts_window_logout_confirmed` | `ts_window_changes_logout_sent` |
  | `on_action_started` | `ts_window_changes_action_started` |
  | `on_action_sent` | `ts_window_changes_action_sent` and `ts_window_changes_switch_sent` |
  | `on_action_done` | `ts_window_changes_action_done` |

- The rest of `window.c` only reads them, through `ts_window_changes_read_begun`,
  `ts_window_changes_read_shows`, `ts_window_changes_shows_last` and
  `ts_window_changes_logout_or_switch`.
- An action's count used to be kept by `on_action_started`, `on_action_sent` and `on_action_done`,
  through `change_sent`, `change_answered` and the window's `action_running`. It is now kept within
  this file, so pairing an action's answer with its send concerns this file alone.
- `ts_window_changes_read_shown` clears the flags. `on_fetched` calls it for a read it shows, just
  before `apply_snapshot`, which no longer clears them. Nothing between the two calls reads the
  flags.

**`src/ui/window-policy.c`** holds the policy as last read: the `TsPolicy`, `item_states`,
`item_reasons` and the banner. Only `ts_window_policy_read` writes them, and only `update_policy`
calls it.

- `ts_window_policy_enabled` decides which actions are enabled, and `use-exit-node`'s state. Its
  result depends only on what it's given: the policy, the snapshot, `login_pending`, and whether a
  logout or a switch waits.
- `update_actions` works all of that out first, then sets the actions from the result, in the order
  it did before. `exit-node`'s state is still `ts_exit_node_choice` of the snapshot, set where it
  was.
- `logged_out_idle` and `can_change_control_server` call this file's `ts_window_logged_out_idle` and
  `ts_window_policy_can_change_control_server`.

**`src/ui/window-menus.c`** holds the menus and the tray's icon: the six menu pointers and the
accounts section, `accounts_shown`, `menus_shown`, `device_label`, the icon, and the bus's address
and ID the icon is made with.

- `build_menu`, `build_tray_menu`, `append_item` and `ACCOUNTS_SECTION` moved here.
- `update_menus` is now `ts_window_menus_update_items`.
- `update_accounts`'s work is now `ts_window_menus_update_accounts`, which is given the snapshot,
  the policy and the `account` action.
- `update_tray`'s label of This Device is now `ts_window_menus_update_device`.
- Three functions free the icon, each called from one place:
  - `ts_window_menus_drop_tray`, called only by `ts_window_set_tray_icon`;
  - `ts_window_menus_stop_tray`, called only by `stop_work`;
  - `ts_window_menus_free`, called only by `ts_window_finalize`.

**`src/ui/window-notify.c`** holds the notifications: the notifier, the list of files told of, and
`login_told`.

- `ts_window_notify_new` makes the list, `ts_window_notify_free` frees it, and only
  `ts_window_notify_changes` changes it. That function holds what `notify_changes` did after its
  first test.
- Only `ts_window_notify_make`, formerly `make_notifier`, makes the notifier. It is freed only by
  `ts_window_notify_stop`, which only `stop_work` calls, and by `ts_window_notify_free`.
- `ts_window_connection_notice` and `ts_window_files_notice` moved here with their declarations,
  unchanged.

**`src/ui/window-dialogs.c`** holds the dialogs: the permission dialog, the About window, the
preferences, and the dialogs that offer a route, share a port and change the control server. Each
opens one at a time.

- `command_label` is now `ts_window_command_label`.
- `keep_about`, `on_permission_dialog_closed`, `on_about_closed` and the logout's question moved
  here.
- `ts_window_dialogs_free` removes the weak pointers of the dialogs still open, and disconnects the
  About window's handler if it's open; `on_about_closed` disconnects itself as it closes. The About
  window outlives the window, kept by `keep_about`, where `g_signal_connect_object` used to
  disconnect the handler as the window went.

**`src/ui/window-accounts.c`** holds what decides an account switch and a logout from a read alone.

- `has_account` and `has_other_accounts` moved here unchanged.
- `logout_body` was renamed `ts_window_accounts_logout_body`.
- `ts_window_accounts_may_switch` and `ts_window_accounts_may_log_out` are the tests that
  `on_account_changed` and `on_logout_response` used to make.
- `on_logout_response` is now in `window-dialogs.c`. For the response `"logout"` alone, it calls
  `window.c`'s `ts_window_logout_confirmed`, which does the rest of what it did.

`window.c` keeps the widgets, `login_pending`, the reads and the rest, and calls these parts.
`po/POTFILES` lists the four new files that hold strings; the catalogue's messages are unchanged.

### What a run can now settle locally

- **Items 370, 380 and 386.** Run 75 stated a condition: between a logout's or switch's send and
  the read after its answer, every other function leaves `logout_pending`, `switch_pending`,
  `edit_changes` and `edits_pending` alone. That condition now holds from scoping: only
  `window-changes.c` names those fields, and `window.c` changes them only through the eight
  functions above. Pairing each answer with a send is what's left:
  - For requests, the pairing is at `change_sent`'s and `change_answered`'s call sites. The run on
    the window's reads and its counts of changes proved it at 0c521b1, and this change doesn't
    touch those sites.
  - For actions, the pairing is within `window-changes.c`.
- **Item 367.** The menus, `accounts_shown` and the accounts' reason can change only in
  `window-menus.c` and in `ts_window_policy_read`. One condition is left. The getters give the
  menus out as `GMenuModel`s, to the menu buttons, the mini window and the tray, which only read a
  model. A run should state that no caller casts one back to a `GMenu` to change it.
- **Items 384 and 385.** The item states change only in `ts_window_policy_read`, and the waits
  change only as above. Each action's enabling is one function of its inputs. What's left for a run
  on `window.c`: after each change to an input, `update_actions` runs before the window returns to
  the main loop. The inputs are:
  - the snapshot, changed by `apply_snapshot`;
  - a wait, changed by the calls above;
  - the policy, changed by `update_policy`;
  - `login_pending`, which `window.c` still keeps.
- **Run 78's condition on the list of files told of** is settled from scoping, as above.
- **Run 81's fact on the dialogs' handlers**, which run 81's eight rows and item 382's parts rest
  on. Of the window's files, only `window-dialogs.c` and `files.c` connect a handler to a `closed`
  or `response` signal, so a run on those two files settles the fact. `window.c` adds only that it
  connects no handler to either signal, which its text shows.

  The fact's own text changes with the move. `on_permission_dialog_closed`, `on_about_closed` and
  `on_logout_response` are now `window-dialogs.c`'s. The first two take the dialogs' struct as
  data; `on_logout_response` takes the window.
- **Items 378 and 379.** The tray and the notifier are freed only where the lists above say. So the
  condition is now that no handler a click or a notification reaches can reach `stop_work`,
  `ts_window_set_tray_icon` or `ts_window_finalize`.

### The owner's limits

- **Cards 841 and 851.** The counts of changes are now a `gsize`, as wide as the address space. The
  limits stay. On the 64-bit systems the runs assume, they are now 2^64 changes during one read and
  2^64 - 1 changes waiting at once. A 32-bit build keeps 2^32.
- **Card 800.** The limit, `on_drop` refusing `G_MAXUINT` files or more, is in `files.c` and
  `peer-page.c`. This change leaves both files as #81 made them.
- **#71's second run.** It kept a condition on `tar.c`: a folder's name shorter than 2^31 - 8192
  bytes. That condition is no longer needed. `join` copies names with `memcpy`, and neither
  `ts_tar_open` nor `ts_tar_read` calls `snprintf`; the unit test checks this.

### `tar.c` and `taildrop.c`

The deciding is now in plain functions, given what the I/O read. They allocate, read and write
nothing but the memory they're given. Only `walk`, `list_names`, `join`, `entry_head`, `add`,
`failed_at`, `ts_tar_open`, `ts_tar_read` and `ts_tar_free` call the file system or allocate.

- **Entries.** `entry_from_stat` takes an entry's kind, mode, time and size from the
  `struct stat` that `lstat` gave, and leaves out sockets, pipes and devices.
- **Headers.** `put_head` writes an entry's headers from the entry alone, into `head_len(e)`
  bytes.
- **Links.** `link_cap` sizes a link's target from `lstat`'s result, and `link_result` judges what
  `readlink` returned.
- **Names.** `listed` and `keep_unique` choose which of `readdir`'s names to keep.
- **Reading.** `next_step` decides `ts_tar_read`'s next step from the archive's state alone.
  `opened` decides from what `open` and `fstat` found, and `data_read` from what `read` returned;
  each is given the call's result and its `errno`.

So #71's first run's clauses on what the calls reported can now be stated of these functions:

- the archive ends early only for a file that shrank or stopped being a regular file;
- it fails only for a failed `open`, `fstat`, `read` or allocation, with `ENOMEM` for the last;
- the headers hold the time and size that `lstat` gave;
- sockets, pipes and devices are left out;
- a name that `readdir` gives twice is listed once.

`ts_tar_open` now works out the archive's size from the headers' lengths, without building the
headers. So when memory runs out, it no longer fails with `ENOMEM` for a header it built only to
measure.

In `taildrop.c`, `ts_taildrop_put_path`, `ts_taildrop_file_path` and `ts_taildrop_send_name` each
work out a length, allocate it, and call a function that writes into it. So, besides
`ts_taildrop_put_path` and `ts_taildrop_file_path` refusing a name `ts_taildrop_name_ok` refuses,
as before, each gives NULL only when `malloc` does, or when the length wouldn't fit a `size_t`. This
is the clause #71's first run left.

One clause still needs the model's view of descriptors: that every descriptor is closed.

### What carries over, and what CDT-81 should run again

This list comes from comparing each function's text at this change with `main` at 182bf3e, where
#81 merged. Of `window.c`'s 292 functions, 219 read exactly as they did, 5 of them now in a new
file; 2 changed only their names; and 71 changed, 62 in `window.c` and 9 moved to a new file.

**Results that carry over unchanged**, as their functions' text is the same:

- every row of item 365 for a function of `window.c` not named below. Among them are run 75's rows
  for `on_exit_node_changed`, `ts_window_use_exit_node`, `on_use_exit_node_changed`,
  `on_connected_changed` and `set_connected`, and run 81's for `on_refresh_action`,
  `on_share_folder_action`, `on_open_shared_folders_action`, `on_admin_console_action`,
  `on_show_offline_changed`, `on_show_this_device_action` and `on_copy_address_action`;
- the rows for `has_account` and `has_other_accounts`, which moved to `window-accounts.c`;
- the rows for `logout_body` and `command_label`, which only changed their names, to
  `ts_window_accounts_logout_body` and `ts_window_command_label`;
- items 373, 374 and 377, the first sentence of item 381, and run 79's contract on
  `ts_window_present_dialog`;
- the results for `files.c` and the pages, including item 369 and run 83's, as this change leaves
  those files alone. `window.h` lost only the declarations of `ts_window_connection_notice` and
  `ts_window_files_notice`, which are now in `window-notify.h`;
- in `tar.c`: `add`, `cancelled`, `compare_names`, `entry_clear`, `failed_at`, `free_names`,
  `mtime_of`, `padding`, `put_checksum`, `put_magic`, `put_octal`, `smaller`, `ts_tar_failed`,
  `ts_tar_free` and `ts_tar_size`;
- in `taildrop.c`: every function but the three named below, among them `ts_taildrop_name_ok`,
  `ts_taildrop_target_from_int`, `ts_taildrop_can_send` and `ts_taildrop_target_reason`.

**What to run again**, as the code it describes changed:

- On `window.c` and the six new files, with `window.h` and the new headers:
  - items 366, 367, 368, 370, 371, 372, 375, 376, 378, 379, 380, 382, 383, 384, 385 and 386, with
    the conditions above;
  - `apply_snapshot`'s contract, which no longer has it clear the flags;
  - run 81's fact on the dialogs' handlers, restated as above.
- On those same files, item 365's rows for every function of the six new files, for
  `ts_window_logout_confirmed`, new in `window.c` with what `on_logout_response` did after its test,
  and for the 71 functions whose text changed. Most of the 71 changed only by reaching a field
  through a part's function.
  - In `window.c` (62): `allowed`, `apply_snapshot`, `can_change_control_server`,
    `change_answered`, `change_sent`, `logged_out_idle`, `make_tray`, `menu_button`,
    `notify_changes`, `on_about_action`, `on_account_changed`, `on_action_done`, `on_action_sent`,
    `on_action_started`, `on_add_account_action`, `on_bus_changed`, `on_control_server_action`,
    `on_fetched`, `on_logout_action`, `on_network_ruled`, `on_networks_changed`,
    `on_notification_clicked`, `on_offer_route_action`, `on_preferences_action`,
    `on_share_port_action`, `on_tray_state_changed`, `present_from_tray`, `read_parts`,
    `show_control_server`, `show_logout_failure`, `show_operator_dialog`, `stop_work`,
    `tray_shown`, `ts_window_add_tray`, `ts_window_changed`, `ts_window_files_changed`,
    `ts_window_finalize`, `ts_window_get_accounts_menu`, `ts_window_get_item_reason`,
    `ts_window_get_item_state`, `ts_window_get_policy`, `ts_window_get_tray_menu`,
    `ts_window_init`, `ts_window_offer_route`, `ts_window_open_notification`,
    `ts_window_read_policy`, `ts_window_rename_share`, `ts_window_set_tray_icon`,
    `ts_window_share_folder`, `ts_window_share_port`, `ts_window_shows_last_change`,
    `ts_window_start_hidden`, `ts_window_stop_share`, `ts_window_stop_sharing_folder`,
    `ts_window_tells_of_files`, `update_accounts`, `update_actions`, `update_policy`,
    `update_sidebar`, `update_sidebar_banner`, `update_tray` and `watch_devices`.
  - Moved to a new file with changes (9): `append_item`, `build_menu`, `build_tray_menu`,
    `keep_about`, `on_about_closed`, `on_logout_response` and `on_permission_dialog_closed`, and
    `update_menus` and `make_notifier`, now `ts_window_menus_update_items` and
    `ts_window_notify_make`.
- On `tar.c` and `taildrop.c`: #71's properties, with the clauses above now stated of the plain
  functions.
  - In `tar.c`, `ts_tar_open`, `ts_tar_read`, `walk`, `list_names`, `join`, `entry_head`,
    `put_name` and `decimal_digits` changed, and `pax_record` was removed.
  - In `taildrop.c`, `ts_taildrop_put_path`, `ts_taildrop_file_path` and `ts_taildrop_send_name`
    changed, and `append_escaped` was removed.

The owner chose on card 1137 where these go: the window's part with CDT-81's group 6, whose fixes
change window code too, and the part on `tar.c` and `taildrop.c`, which is Taildrop's ground, with
group 3, the next group on `src/core`, as a spec run of its own.

## The network check

`src/core/netcheck.c`, which checks the network from the replies of DERP servers and the router,
and the DERP map's scores in `src/core/derpmap.c`, in
[#85](https://github.com/horststaley/tailspin/pull/85), group 4's first part for CDT-81. Spec run
84, at 182bf3e, stated rows 156 to 172 of `src/core`'s spec for them. It refuted row 162, as the
inventory's network replies say, and its questions led to the changes to `parse_scores` and
`generate_204`. One run at #85's d93f3b8, run 86, a run for CDT-81 on the production build,
checked the 17 rows. It proved 4, left 13 unresolved and refuted none. Aristotle labels it
COMPLETE_WITH_ERRORS, "Review Suggested". Against `src/core`'s whole spec it counts 147 held, none
failed and 25 unresolved. The other 12 unresolved are earlier tickets' rows on code #85 doesn't
change, as their sections record.

The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/85#issuecomment-7715478201)
says it proved row 171, `ts_derp_map_parse.map_shape`, which Aristotle now names
`Tailspin.CDT81.DerpMapC.ts_derp_map_parse_spec`, its English the same, with a published Lean
statement, in `Spec/DerpMapC.lean`: when `ts_derp_map_parse` returns true, the regions' IDs are
above 0, each once, in ascending order, every score is 0 or finite and above 0, and every string is
non-NULL and NUL-terminated; when it returns false, `*out` is `{NULL, 0}`. Its Lean statement
assumes that `qsort` sorts as C11 has it (`qsort_sorts`), that the contracts earlier runs proved of
`json.c` and `fields.c` hold (`JsonSpecs`, `JsonModelSpecs` and `FieldsSpecs`), and that the text is
at most 2^63 - 2^17 bytes. The comment's summary is cut before it names the other three rows proved.
During the run, Aristotle said it would still check rows 158, 169 and 170, the contracts of
`ts_netcheck_report_clear`, `ts_netcheck_address_version` and `ts_netcheck_private_ipv4`, which are
proved with a published Lean statement, in `Spec/NetcheckC.lean`, as run 87's summary says.

The 13 rows on `ts_netcheck_run`, 156, 157, 159 to 168 and 172, are unresolved: no result, not a
bug. Aristotle found that `parse_ip` and `set_port` wrote a `struct sockaddr_storage` through casts
to `struct sockaddr_in` and `struct sockaddr_in6`, and that `set_port`, `conn_open` and
`is_loopback` read its family back through `struct sockaddr_storage` and `struct sockaddr`, as
`is_loopback` also did of `port_map_start`'s `struct sockaddr_in`. The build uses `-O2`, which
turns on strict aliasing. In the C model, as in ISO C's rule on it, accessing one object as two
unrelated struct types is undefined behaviour. The ticket's thread had answered that POSIX defines
`sockaddr_storage` for use through such casts. But the model can't take that contract as an
assumption, or model a build with `-fno-strict-aliasing`, so a proof under it would be empty. No
miscompilation is known. The owner chose, on card 1019, to have the run report the 13 unresolved
and then fix the code. #85's e5e590a builds each address as its own type and copies its bytes into
the storage, writes the port as bytes, and has `is_loopback` copy the address out before reading
it. Only `ss_family` is read from the storage, as its own member, and the system calls still take
it as a `struct sockaddr`, as POSIX declares them. Behaviour is unchanged. The network check's
tests cover IPv4 and IPv6 probes and their ports, but `is_loopback` matters only where the system
has a default route, which the tests' sandbox may lack.

One run at #85's 99d3df1, run 87, a run for CDT-81, checked the 13 rows at that code, built as the
Makefile builds the core, with `-O2`'s strict aliasing. Aristotle labels it COMPLETE; against
`src/core`'s whole spec it counts 159 held, 1 failed and 12 unresolved, the 12 being the earlier
tickets' rows above. The
[comment that reports it](https://github.com/horststaley/tailspin/pull/85#issuecomment-7725148992)
says it proved rows 156, `ts_netcheck_run.memory_safety`, 157 and 159 to 168, each against a prose
statement only, as the public contract language has no model of sockets, datagrams, `poll`'s results
or the clock: that e5e590a removes what stopped run 86, and nothing else in `netcheck.c` stops these
rows; and that row 160 holds without an assumption on the request's `snprintf`, a result below 0 or
of 256 or more having its connection closed, its slot given back and nothing sent. It rechecked rows
158, 169, 170 and 171 at that code, which still hold. It also proved a row of memory safety for each
of the 49 functions `ts_netcheck_run` reaches, every static helper among them, with
`ts_netcheck_default_route`, `ts_netcheck_default_route6` and `ts_netcheck_default_route_files`,
each stating what its callers must give it, such as a check that `plan` set up, and which of its
arguments mustn't overlap, each against a prose statement only. The proofs show partial correctness:
they don't claim that `ts_netcheck_run` returns.

Run 87 refuted row 172, the ticket's edge cases, on one case: once a `poll` reports `cancel_fd`
readable during the check, the result is `TS_NETCHECK_CANCELLED`, with the report all zeros. When
`tcp_start`'s look at `cancel_fd` found it readable, `tcp_start` only stopped opening connections;
with nothing else left to wait for, the main loop then ended before its own look at `cancel_fd`, and
the check returned `TS_NETCHECK_OK` with a report. Aristotle's program shows it with a cancel that
comes as the check's clock first reads 3 s, when it turns to TCP; in Tailspin, another thread
cancelling at that moment would do it. #85's e29f570 fixes it: `tcp_start` records the cancel it
sees, and the main loop then ends the check cancelled, the report cleared. The integration test,
linked with `poll` wrapped, makes the cancel fd readable just as `tcp_start` looks at it, and checks
that the check ends cancelled; its 2 checks fail without the fix. The rest of row 172 is proved: the
map's, the addresses', the ports' and the system's cases; the four results, with the report all
zeros for any but `TS_NETCHECK_OK`; `TS_NETCHECK_CANCELLED` only after a look at `cancel_fd` found
it readable; and the cases of STUN, HTTP and port-mapping answers, against a prose statement only.
Three of its cases aren't stated by the proof, and no counterexample is known for them: going on
after a `poll` that `EINTR` interrupted, but stopping after any other failure of `poll`, as the
proof doesn't follow `errno`; what sockets that can't be made lead to; and the generator used
without `/dev/urandom`.

One run at #85's 88452fa, run 90, a run for CDT-81, checked row 172 at e29f570's code, and the
rows of `tcp_start` and `ts_netcheck_run`, the two functions e29f570 changed. Aristotle labels it
COMPLETE: against `src/core`'s whole spec it counts 159 held, none failed and 13 unresolved, row
172 and the 12 earlier tickets' rows above. The
[comment that reports it](https://github.com/horststaley/tailspin/pull/85#issuecomment-7727889062)
says that row 172's case of a cancel during the check now holds, against a prose statement only,
in two forms the ticket's thread agreed to during the run:
- With no further assumption: once any `poll` of the call, a `cancelled()` check's or the main
  loop's, reports `cancel_fd` readable, the result is `TS_NETCHECK_CANCELLED`, with the report all
  zeros and everything closed and freed, but for one case. The main loop's `poll` reports it
  readable, and the `cancelled()` check right after it, the next system call, doesn't: it finds
  `cancel_fd` not readable, or its `poll` fails.
- As the row words it, with no such case, given two assumptions: that nothing reads or drains
  `cancel_fd` while `ts_netcheck_run` runs, which Tailspin meets, as `cancel_fd` is a
  `GCancellable`'s, readable once it's cancelled until `g_cancellable_reset`, which Tailspin never
  calls, and `netcheck.c` only polls it; and that once a `poll` has reported `cancel_fd` readable,
  every later `poll` that includes it succeeds and reports it readable. The second doesn't follow
  from the first: with `cancel_fd` readable, the `cancelled()` check's `poll` of it alone, without
  a timeout, can fail only when the kernel runs out of memory, which the ticket leaves outside what
  the check must handle.

The main loop's `poll` is meant to wake it, and `cancelled()` to decide, so neither form calls for
a change to the code. Aristotle's program for run 87's case now finds the check cancelled. Row 172
stays unresolved, with no counterexample known, only for the three cases the proof can't state,
above. Run 90 proved rows 156 to 171 again at 88452fa, and the 49 rows of memory safety,
`tcp_start`'s among them, against a prose statement only. It changed the wording of `tcp_start`'s
row to say that it sets `cancel_seen` and returns when its `cancelled()` check reports `cancel_fd`
readable, though the run reports no property reopened. It used 77 credits, and assumed what run 87
did.

During spec run 84 the ticket's thread gave these assumptions, which runs 86, 87 and 90 also had:
- `clock_gettime(CLOCK_MONOTONIC)` succeeds, with 0 <= `tv_sec` < 2^62 / 10^6.
- The map `ts_netcheck_run` is given has region IDs above 0, each once, in ascending order, and
  finite scores, as row 171 proves of a map `ts_derp_map_parse` gives. `ts_derp_map_find` never
  returns NULL for an ID the map has.
- In `getifaddrs`' list, only `ifa_addr` may be NULL.
- `TS_NETCHECK_NOMEM` comes only from `plan`'s allocations, and any other that fails is handled as
  the code handles it.

Runs 87 and 90 also assumed, as the ticket's thread answered it, that `cancel_fd`, unless -1, is
open for the whole call, as `netcheck_thread` in `src/ui/client.c` keeps it from
`g_cancellable_get_fd` until after the call, and that the kernel never gives a descriptor that's
already open; that `clock_gettime(CLOCK_MONOTONIC)` never goes back; that the system calls read or
write only the bytes of the object they're given, for the length given; that `stun.h`'s functions
behave as it states; and that the C library behaves as documented, allocations allowed to fail.

Row 160 needs no assumption on `snprintf`, as `generate_204` now checks its result. The run's files
were `netcheck.c` and `derpmap.c`, with `netcheck.h`, `derpmap.h`, `stun.h`, `stun.c`, `strbuf.h`,
`strbuf.c`, `fields.h`, `fields.c`, `json.h`, `json.c`, `format.h`, `format.c`, `i18n.h` and the
Makefile as context, and runs 87's and 90's the same. Between d93f3b8 and 99d3df1, #85 changed only
`netcheck.c`: e5e590a in `parse_ip`, `set_port`, `is_loopback` and `bind_device` and the calls to
`bind_device`, and review round 1's fix in `generate_204`, whose dropped request now gives its
connection's slot back. Since 99d3df1, e29f570 has changed only `tcp_start` and `ts_netcheck_run`'s
loop in `netcheck.c`, with the field of the check that carries the cancel between them, and, outside
the run's files, the integration test and the Makefile's rule that links it. Run 90 checked that
code.

Run 90 added no properties: `src/core`'s spec had 221 before it and after it.

## The DERP servers' lookups

`netcheck_thread` in `src/ui/client.c` reads the DERP map from `tailscaled`, and before the check
probes it, `look_up_servers` asks the system's resolver, through GLib, for the addresses the map
leaves empty. All the lookups run at once on a main context of their own, for 2 seconds at most.
`on_looked_up` writes each answer into its node's field, `cancel_lookups` passes on a cancel of the
caller's `GCancellable`, and `on_lookups_late` cancels the lookups when their time is up. Spec run
85, on `main` at 0b4bb05, a run for CDT-81, group 4, stated rows 526 to 532 of the spec run that
`src/ui/aristotle-spec.md` names, and refuted none.

One run at #85's 01a8406, run 91, a run for CDT-81, checked those rows. #85 doesn't change
`client.c`, so the code it checked is `main`'s. Aristotle labels it COMPLETE: against `src/ui`'s
whole spec it counts 459 held, none failed and 73 unresolved, none of them rows 526 to 532. The
[comment that reports it](https://github.com/horststaley/tailspin/pull/85#issuecomment-7746077990)
says that all seven rows hold, with no change to the code. Rows 526, 527 and 529 are three readings
of one Lean statement, `ui_client.Spec.look_up_servers_spec`: the lookups asked for are exactly the
map's, each field looked up holds its own lookup's answer or is as it was, and everything else is as
it was, with the map, the caller's `cancellable` and the thread's contexts handed back.
- Row 526: `look_up_servers`, `on_looked_up`, `cancel_lookups` and `on_lookups_late` have no
  undefined behaviour and leak nothing, for any map and any resolver answers, cancelled or not.
  Proved with a published Lean statement.
- Row 527: `look_up_servers` asks for exactly the map's lookups, in order, each for IPv4 only or
  IPv6 only. Proved with a published Lean statement.
- Row 528: each answer goes to the field it was asked for. Proved with a published Lean statement,
  `ui_client.Spec.on_looked_up_spec`, but for one part, proved against a prose statement only: a
  field is left as it was only if its own callback's `strdup` returned NULL. The Lean statement
  lets the field be as it was, but can't refer to what `strdup` returned, so it doesn't say that
  happens only then.
- Row 529: `look_up_servers` returns only once every lookup it began has called back, and the map
  is the caller's again. Proved with a published Lean statement.
- Rows 530 and 531: `cancel_lookups` and `on_lookups_late` are safe, and only cancel the lookups.
  Proved with a published Lean statement, `ui_client.Spec.cancel_lookups_spec` and
  `ui_client.Spec.on_lookups_late_spec`.
- Row 532, `netcheck_thread.look_up_servers_call`: `netcheck_thread` calls `look_up_servers` only
  as its caller conditions allow. Aristotle proved the whole of `netcheck_thread`'s body, checking
  the call against `look_up_servers`' statement. Proved against a prose statement only, as Lean
  statements of this kind can't express a zeroed C object or a struct's padding, which the proof
  needs: it relies on `g_new0` zeroing the `Netchecked` and `TsNetcheck` it allocates, and on all
  of `*done` going to `g_task_return_pointer`.
- A row the run added, `get`'s safety: row 532's proof needed `get`, which `netcheck_thread` reads
  the map with, so Aristotle proved it from its body and gave it a published Lean statement of its
  own, `ui_client.Spec.get_spec`.

The proofs show partial correctness: they don't claim that `look_up_servers` returns, only what
holds when it does. The rows' Lean statement, as spec run 85 published it, couldn't be proved as it
stood, and the run corrected it in five places, each of which the ticket's thread agreed to during
the run. None changes what a row says in English: each makes the Lean statement say what the row
already does. So the statement proved is not the one spec run 85 published; the run published it
again.
1. A share of the one reference to the lookups' `GCancellable` can be split and put back together.
   `look_up_servers` owns that reference, and lends shares of it to `cancel_lookups`, to each
   lookup and to the timeout, which take no reference of their own; row 530 says so.
2. The ID that `g_cancellable_connect` returns is a `gulong`, from 0 to 2^64 - 1, as GLib declares
   it. The statement had let it be any integer, which `look_up_servers`' `gulong` could turn into
   0, and then skip disconnecting the handler.
3. A caller's `cancellable` that isn't NULL is a live object, its header shared with
   `look_up_servers` and handed back as it was. Row 526 says it's NULL or a `GCancellable`, and
   `look_up_servers` compares it with NULL. `netcheck_thread`'s is its task's, which `g_task_new`
   keeps a reference to for the task's life.
4. When a lookup's callback returns, it hands the `GAsyncResult` and the resolver back to GLib, as
   GIO documents. The statement had GLib give them to the code again, which left the code holding
   them twice.
5. Each region and node of the map is a whole element of its array, so `&map->regions[r]` and
   `&map->regions[r].nodes[i]` are valid pointers. Row 526 says the map is as `derpmap.h` describes
   it, and `ts_derp_map_parse` allocates both arrays.

The run assumed the rows' caller conditions: that the map is the caller's, as `derpmap.h`
describes it, with every node's `host_name`, `ipv4` and `ipv6` non-NULL and NUL-terminated and
`ipv4` and `ipv6` malloc'd; that `cancellable` is NULL or a `GCancellable`, which another thread may
cancel at any time; and that there are at most `G_MAXUINT` lookups to begin, so their count never
wraps, which the ticket's thread answered during spec run 85 is a condition on the caller, not a
change to the code. It also assumed:
- that GLib and GIO 2.80 behave as documented, as the rows' Lean statement states them. Two of its
  conditions are the code's to meet, and the run proved that it does: the lookups' main context is
  unreferenced only once nothing is pending on it, and their `GCancellable` only once the share
  lent to `cancel_lookups` is back;
- that `strdup` and `free` behave as the C library's;
- for row 532 and `get`'s row, that the core's functions and GLib's behave as their headers state;
  that `ts_localapi_request` keeps a reply's body to `TS_LOCALAPI_MAX_RESPONSE`, 64 MiB; that a map
  `ts_derp_map_parse` gives has no more lookups to begin than its reply has bytes, which follows
  from JSON's form but wasn't proved of the parser, and with the 64 MiB limit meets the `G_MAXUINT`
  condition; and that `netcheck_thread`'s job's address is one `ts_localapi_addr_parse` could make.

The run's files were `client.c` and `client.h`, with the Makefile and the headers in `src/core` that
`client.c` reaches as context: `derpmap.h`, `netcheck.h`, `localapi.h`, `drive.h`, `ipnbus.h`,
`ping.h`, `policy.h`, `prefs.h`, `profiles.h`, `serve.h`, `services.h`, `status.h`, `suggest.h`,
`taildrop.h` and `tar.h`. A run takes at most 16 context files, so four headers those include were
left out: `format.h`, `http.h` and `prefix.h` in `src/core`, and `src/ui/flatpak.h`, none of which
declares anything the lookups use. It used 246 credits. Since 01a8406, `client.c` has changed only
in [#103](https://github.com/horststaley/tailspin/pull/103), which gives each request's GTask no
source object, and which neither row reaches.

## The policy file and the Flatpak functions

`ts_policy_read` in `src/ui/policy-file.c` reads the administrator's policy file, at the path
`ts_policy_file_path` gives, and its other functions word what the policy refuses, locks or
enforces. `src/ui/flatpak.c` tells whether Tailspin runs in a Flatpak, names a path for people and
gives the hint for an unreachable socket. Spec run 92, on `main` at c685831, a run for CDT-81, group
5, stated rows 534 to 542 of its spec, and refuted none.
The owner chose, on card 1066, that a file with its `[Policy]` header twice is one group, as GLib
loads it, and row 537 states it so.

One run at #86's 11d076f, run 94, a run for CDT-81, checked those rows. #86 doesn't change either
file, so the code it checked is `main`'s, built as the release build is: `TS_POLICY_FILE` is
`"/etc/tailspin/policy.ini"`, and `TS_TEST_FLATPAK_ENV` is undefined. Aristotle labels it COMPLETE:
against `src/ui`'s whole spec it counts 468 held, none failed and 74 unresolved, none of them rows
534 to 542, and over the whole project, 480 of 553 properties proved, none refuted and 73
unresolved. The
[comment that reports it](https://github.com/horststaley/tailspin/pull/86#issuecomment-7851083021)
says that all nine rows hold, with no change to the code.

Run 94 split row 540 into five rows, one for each function, and gave `ts_policy_free` and each
static helper a row of its own, and so numbered the rows anew. Its summary lists no correction to a
statement, but with the split it worded two rows anew, each saying more than before, not less. Row
534 leaves `ts_policy_free` and the helpers to their own rows, and adds that `ts_policy_read` calls
`open` once and closes a descriptor it gets as its last system call. Row 538 adds that when the
message quotes a `g_strerror` text, that text is its whole reason. The spec that spec run 106
published after it, which `src/ui/aristotle-spec.md` holds, has the rows so, numbered from spec run
92's as follows, and the PR comments before it use spec run 92's:
- rows 534 to 539: as before;
- row 540, the five functions: rows 542 to 546, `ts_policy_file_path`, `ts_policy_lock_reason`,
  `ts_policy_banner`, `ts_policy_refusal` and `ts_policy_enforced_reason`;
- row 541, `ts_flatpak_display_name`: row 540;
- row 542, `ts_flatpak_unreachable_hint`: row 541;
- `ts_policy_free`'s part of row 534: row 547;
- the static helpers `fail`, `nothing_there`, `read_contents`, `quoted`, `parse_error` and
  `take_values`: rows 548 to 553.

Below, the rows are as spec run 92 numbered them.
- Row 534: `ts_policy_read`, with its static helpers `fail`, `nothing_there`, `read_contents`,
  `quoted`, `parse_error` and `take_values`, has no undefined behaviour, and leaves only the
  `TsPolicy` it returns, with its `error`, which `ts_policy_free` frees. Proved against a prose
  statement only, but for `ts_policy_free`'s part, which the run gave a published Lean statement of
  its own, `ui_policy_file.Spec.ts_policy_free_spec`, and proved with it. Each static helper has a
  row of its own, proved against a prose statement only: `quoted` and `parse_error` use a string
  literal that a published statement could name only by an identifier that can't be published.
- Row 535: `ts_policy_read` calls `open` once, closes a descriptor it opens exactly once, and calls
  `read` only after `fstat` finds a regular file of at most 64 KiB, reading at most 65537 bytes and
  going on after `EINTR`. Proved against a prose statement only.
- Row 536: the state is `TS_POLICY_NONE` exactly when nothing is on the path. Proved against a
  prose statement only.
- Row 537: the state is `TS_POLICY_READ` exactly for a file that is exactly a policy. Proved against
  a prose statement only.
- Row 538: the error message is valid UTF-8, at most 1024 + 6 × `strlen(path)` bytes, and when it
  quotes a `g_strerror` text, that text is its whole reason, and only its length is added. Proved
  against a prose statement only.
- Row 539: `ts_flatpak_sandboxed` keeps its first answer, with any number of threads calling it at
  once. Proved against a prose statement only.
- Row 540: `ts_policy_refusal`, `ts_policy_lock_reason`, `ts_policy_enforced_reason`,
  `ts_policy_banner` and `ts_policy_file_path`. The run split it into five rows, one for each, each
  proved with a published Lean statement, `ui_policy_file.Spec.ts_policy_refusal_spec` and the like.
- Rows 541 and 542: `ts_flatpak_display_name` and `ts_flatpak_unreachable_hint`. Proved with a
  published Lean statement, `ui_flatpak.Spec.ts_flatpak_display_name_spec` and
  `ui_flatpak.Spec.ts_flatpak_unreachable_hint_spec`.

The proofs show partial correctness: each result holds for calls that return. The run assumed:
- that GLib 2.80 behaves as documented, and that its allocating functions never return NULL;
- that the key-file loader either fails or loads the file as its format reads it;
- that the file system may change between calls, and that system calls may fail with any `errno`
  POSIX allows;
- that `_()` is the identity;
- that `ts_flatpak_host_path`, `ts_policy_item_from_key` and `ts_policy_value_parse` behave as their
  headers state: each key its own item, below `TS_POLICY_N_ITEMS`, and exactly `show`, `lock` and
  `hide` taken as values;
- that `errno` is the calling thread's, and that the GLib calls between a system call and the code's
  read of `errno` don't change it;
- that `g_utf8_make_valid` and `g_utf8_substring` give valid UTF-8; for row 538's count, that
  `g_filename_display_name` gives at most 3 bytes for each byte, `g_utf8_substring` at most 4 for
  each character, and `g_path_get_dirname` no more bytes than its argument has;
- for row 539, that `g_once_init_enter` and `g_once_init_leave` work as documented across threads,
  and that `g_file_test` returns exactly 0 or 1.

It didn't check the bodies of GLib, the C library, `ts_flatpak_host_path`, or `src/core`'s
`ts_policy_item_from_key` and `ts_policy_value_parse`; the proofs rely on their contracts above. The
run's files were `policy-file.c`, `policy-file.h`, `flatpak.c` and `flatpak.h`, with `policy.h`,
`policy.c`, `json.h`, `prefs.h`, `prefix.h` and `localapi.h` in `src/core` and the Makefile as
context. It used 402 credits.

## The route tables and `policy.c`'s decisions

`ts_netcheck_default_route` and `ts_netcheck_default_route6` in `src/core/netcheck.c` find the
default route in `/proc/net/route`'s and `/proc/net/ipv6_route`'s text, which
`ts_netcheck_default_route_files` reads with `read_text`. `src/core/policy.c` holds the
administrator's policy's decisions, and reads `tailscaled`'s system policy with
`ts_daemon_policy_parse`. Spec run 93, on `main` at c685831, a run for CDT-81, group 5, stated rows
222 to 230 of its spec, and listed run 87's rows of memory safety as rows 173 to 221. It refuted none,
but noted that the route readers read the tables' numbers with `sscanf`, which #86's a420c68
replaces, as the inventory's routing tables entry says.

One run at #86's c972f2a, run 107, a run for CDT-81, checked rows 215 to 230 at the fixed code,
built for x86-64 with the Makefile's defines. Aristotle labels it COMPLETE: against `src/core`'s
whole spec it counts 217 held, none failed and 13 unresolved, the same 13 as after run 90, none of
them these rows, and over the whole project, 230 of 243 properties proved, none refuted and 13
unresolved. The
[comment that reports it](https://github.com/horststaley/tailspin/pull/86#issuecomment-7858492902)
says that every row asked for holds, with no change to the code.
- Rows 215 to 219, the memory safety of `read_text`, `ts_netcheck_default_route_files`,
  `default_route`, `tunnel_interface` and `next_line`, on code the fix doesn't change: proved again,
  against a prose statement only.
- Rows 220 and 221, the memory safety of `ts_netcheck_default_route` and
  `ts_netcheck_default_route6`: restated for the fields `route_fields` cuts and the numbers
  `route_number` reads, and proved against a prose statement only.
- Rows 222 and 223, which default route each function finds: restated so, and proved against a prose
  statement only, which says the result is `route4` and `route6` of the published model
  `Spec/RouteModel.lean`. Spec run 93 had named row 222 `Tailspin.CDT81.RouteC.ts_netcheck_default_route_spec`;
  no Lean statement is published for either row now.
- Row 224, the default route from the two files: proved against a prose statement only, which says
  the result is `routeFiles` of `Spec/RouteModel.lean`.
- A new row for `route_fields`, proved with a published Lean statement,
  `Tailspin.CDT81.RouteC.route_fields_spec`: it cuts a line in place at white space into at most `n`
  fields, as `cutFields` of `Spec/RouteC.lean` has it.
- A new row for `route_number`'s memory safety, proved against a prose statement only.
- Rows 225 to 229, `policy.c`'s memory safety and decisions 1 to 8, with a row of memory safety for
  each function: proved, each with a published Lean statement in `Spec/PolicyC.lean`, as their names
  say. Row 229, decision 8, is `ts_daemon_policy_parse_spec` with `ts_daemon_policy_sets_spec`. The
  run ties it to what `ts_daemon_policy_parse`'s own `ts_json_parse` call returns: it returns true
  only for JSON null or an object nested at most 64 deep, with `*out` as decision 8 reads it, and
  otherwise false with `*out` all zeros; for a valid null or object, false only when that call ran
  out of memory.
- Row 230, group 5's edge cases: restated for the fixed code and proved against a prose statement
  only.

The run restated these rows' English. Each restatement, set against spec run 93's:
- Rows 220 to 223: a line is a route by the fields `route_fields` cuts and the numbers
  `route_number` reads, where spec run 93 said by what `sscanf` reads. For the kernel's own text
  they say the same. For other text they mostly say less is a route: a field with a plus sign, a
  `0x`, a sign where none is allowed or a number out of range, or numbers run together, make no
  route, as the fix means them to. In one way rows 221 and 223 say something else. Neither reader
  checks an IPv6 line's source, source length or next hop, but `sscanf`'s widths (`%39s` and `%3s`)
  split one longer than 39 or 3 bytes and moved the fields after it, so the old reader read the
  rest from the wrong columns: mostly no route, by chance, but sometimes a route through another
  "interface", such as a number from the line's flags. `route_fields` keeps such a field whole, so
  the line is read by its own fields: a route if they make it one. The kernel writes those fields
  32, 2 and 32 bytes long. A review of #86 found it, after the run. Rows 220 and 221 also allow
  the functions to write `errno`, as `strtoul` may, where spec run 93 said they write only their
  outputs: they say a little less.
- Row 224: the same, naming the field reading and the model, saying neither more nor less.
- Row 230: `"eth0 00000000 0102A8C0 3+0+0+7 00000000"` is no route now, where spec run 93 said it
  was, as the fix means it; and it adds what the fields and numbers make no route. The run also
  corrected its case on a negative IPv4 metric: metrics compare as unsigned values, so `-5` reads as
  2^64 - 5 and ranks after every positive priority the kernel writes, as the kernel's own unsigned
  order has it, but before a larger number, such as `18446744073709551614`. #86's unit tests check
  that case. It says more than before.
- Row 229: tied to `ts_json_parse`'s outcomes, it says what the thread answered during spec run 93,
  neither more nor less.

The run named two readings of the thread's to the owner, on the card for the run (1124), which the
owner agreed to without objecting to either. They are the thread's readings, not the owner's
decisions:
1. `read_text` takes a failed `read`, but for `EINTR`, as the file's end, so a route may come from a
   partial read of `/proc`, though only from a line of the table's form (question 6438402f).
2. A leading `-` stays allowed on IPv4's RefCnt and Metric, which the kernel writes with `%d`. `-1`
   reads as `ULONG_MAX` and is never a route, and a priority of 2^31 or more reads as at least
   2^64 - 2^31, after every positive priority the kernel writes. A sign on any other field makes the
   line no route.

A review of #86 found, after the run, that the second reading's "which the kernel writes with `%d`"
holds of older kernels only. The kernel writes RefCnt with `%d`, always as 0. It wrote Metric with
`%d`, so that a priority of 2^31 or more showed negative, but current kernels write it with `%u`,
so on them it carries no sign and a priority of 2^31 or more reads as itself. The rows state the
code's rule, a leading `-` allowed on both fields and read as `strtoul` reads it, which holds either
way, and the kernel's own text reads as it did under both.

The route rows hold for callers that meet their obligations, which the rows state:
- `ts_netcheck_default_route`: `table` points to a NUL-terminated string, `ifname` to 16 writable
  `char`s and `gateway` to 4 writable `uint8_t`s, and none of the three overlaps another.
- `ts_netcheck_default_route6`: `table` points to a NUL-terminated string and `ifname` to 16
  writable `char`s that don't overlap it.
- `ts_netcheck_default_route_files`: `route` and `route6` are NUL-terminated strings, `ifname`
  points to 16 writable `char`s and `gateway` to 4 writable `uint8_t`s, and none of the four
  overlaps another.
- `route_fields`: `line` points to a writable NUL-terminated string and `fields` to `n` writable
  `char *`s that don't overlap it.
- `route_number`: `field` points to a NUL-terminated string, `base` is 10 or 16, and `out` is
  NULL or points to a writable `unsigned long`; it may write the thread's `errno`.

The clarifications the thread gave during spec run 93 apply to all the rows: `ifname` and `gateway`
don't overlap the inputs; JSON nested deeper than 64 levels, or a parse that runs out of memory,
counts as unparseable; and a key given twice is read where it first appears.

The proofs show partial correctness: each result holds for calls that return. The run assumed that
the C library behaves as POSIX and C11 state, for `strtoul`, `strspn`, `strcspn`, `read` with
`EINTR`, `open`, `close` and `memset`, and that `ts_strbuf` and `ts_json` behave as their headers
state, with `ts_json_parse`'s 64 levels and its three error codes. It also checked the rows with a
test of its own, with edge cases written by hand and 3000 generated tables of each kind compared
with `Spec/RouteModel.lean`, which isn't in this repository. The netcheck edge cases' row from group
4, row 172, stays unresolved, as three of its cases aren't stated yet. The run's files were
`netcheck.c`, `netcheck.h` and `policy.c`, with `derpmap.h`, `strbuf.h`, `stun.h`, `policy.h`,
`prefs.h`, `prefix.h` and `json.h` in `src/core` and the Makefile as context. It used 417 credits.

## The settings file

`src/ui/settings.c` reads Tailspin's settings file, at the path `ts_settings_default_path` makes in
the user's configuration folder, and writes each change back over it. Spec run 106, on `main` at
c685831, a run for CDT-81, group 5, stated rows 554 to 561 of the spec run that
`src/ui/aristotle-spec.md` names. It found the two bugs #86's c972f2a fixes, and rows 558 and 559
state the fixed code.

The duplicate-key fix has a cost the rows don't state: a change to a key the file sets n times reads
the whole file again up to n times, so its time grows with the square of n. A file Tailspin wrote
sets each key once. A review of #86 measured a change at 0.1 seconds with 1,000 lines of one key and
7 seconds with 8,000, which only a hand edit or damage to the user's own file could give. The fix
is kept as the runs proved it.

One run at #86's 1fa5b53, run 108, a run for CDT-81, checked those rows, with a row of memory
safety for each of the file's 66 functions. Aristotle labels it COMPLETE: against `src/ui`'s whole
spec it counts 486 held, 2 failed and 73 unresolved, the 73 earlier tickets' rows, and over the
whole project, 552 of 629 properties proved, 4 refuted and 73 unresolved: rows 554 and 561 and the
memory safety of the two setters below are the 4. The
[comment that reports it](https://github.com/horststaley/tailspin/pull/86#issuecomment-7867887386)
says that rows 555 to 560 hold, with c972f2a's two fixes, and that rows 554 and 561 don't.

Rows 554 and 561 are refuted, with the memory safety of `ts_settings_set_receive_folder` and
`ts_settings_set_untrusted_exit_node`. Each setter freed the value it held and then copied the one
it was given. A caller may pass the string the matching getter returned, which `settings.h`
allows, and the setter then read it after freeing it. Today's callers pass strings of their own: a
path from the file chooser, and an ID from the preferences. #86's 24cd4f6 fixes it: each setter
copies the new value before the old one goes. The client test sets each from its own getter, and
AddressSanitizer reports the use after free without the fix. Rows 554 and 561 keep their wording,
which allows that call; run 109 proved them at the fixed code, as below.

- Row 555: the refresh interval is always 1 to 60 seconds, from the file or a setter. Proved with a
  published Lean statement, `ui_settings.Spec.ts_settings_get_refresh_seconds_spec`, for the getter,
  and against a prose statement only for how the file's value and the setter's are read: mixed.
- Row 556: an SSH user is kept only as `ts_ssh_user_problem` takes it, under a key `ssh_key` escapes
  so that `ssh_key_id` gives the device's ID back. Proved against a prose statement only.
- Row 557: a network is kept only by the key `ts_network_key` writes, never in both lists. Proved
  with a published Lean statement, `ui_settings.Spec.settings_networks_getters_spec`, for
  `ts_settings_get_networks` and `ts_settings_get_trust`, and against a prose statement only for
  how the file's lists are read and what `ts_settings_set_trust` does: mixed.
- Row 558: a change is written over the file as it is then, changing only its own keys, through
  links to where they lead, never over a file it can't read, leaving one line of its key or none.
  Proved in two parts, against a prose statement only. For any file system, whatever changes between calls, the calls the code
  makes: the new file goes only where `write_target` ends, the first path whose read gave `EINVAL`
  or `ENOENT`, or after 40 links read the 40th's target, unread; it is made with the mode `g_stat`
  gave, or 0666 if `g_stat` failed, as on a first write, and when `g_stat` gave one, `g_chmod` is
  then called on the same path with it; and a link it can't read for another reason means nothing
  is written. And on a model of the files, for a call during which no other process changes the
  chain, the file or its folder: every link is kept, a successful change leaves the new file with
  the old one's mode, and nothing else changes but folders made where there were none.
  Part 2 assumes that `g_chmod` succeeds: an assumption of the proof, not only a limit. The code
  doesn't look at what `g_chmod` returns, as on `main`, so if it fails, the change still returns
  TRUE, with the file at the mode `g_file_set_contents_full` gave it through the umask, which never
  has a bit the old file lacked. A review of #86 found it, after the runs.
- Row 559: each account's pins, devices watched, groups collapsed and SSH users are kept apart, in
  groups `list_group` names. Proved against a prose statement only.
- Row 560: the drop functions take out exactly what `listed` says is gone. Proved against a prose
  statement only, for a `listed` that returns any value, any nonzero one counting as TRUE.
- Of the 66 rows of memory safety, 64 are proved, each against a prose statement only; the other
  two are the setters above. The getters are proved even when given a string the settings own.
- The getters' contracts, `ui_settings.Spec.settings_free_null_and_flags_spec` and
  `ui_settings.Spec.settings_folder_exit_getters_spec`, for row 554's and row 561's getters, are
  proved with a published Lean statement in `Spec/UiSettings.lean`. Rows 554 and 561 themselves
  are stated in prose only.

During the run the thread answered five questions, and the owner then agreed, on card 1130, to
what they led to. Row 558's clause on links reads "If reading a link fails for any reason but
`EINVAL` or `ENOENT`, it writes nothing": the thread's answer during spec run 106 had named `EINVAL`
alone, by mistake, as the code and the intent take `ENOENT` as nothing there yet. The rows hold
under these caller conditions, each kept apart in its row so that it can be dropped, which the
thread proposed and the owner accepted:
- no white space around a setter's `id`, `group`, SSH `user` or exit node `id`;
- `ts_settings_set_trust`'s `key` is one `ts_network_key` writes;
- every value a setter writes is valid UTF-8; without it, a value that isn't reads back as unset,
  or, in a list, as an empty list;
- within one drop call, `listed` gives the same answer for the same `id`;
- a setter's or drop function's strings don't point into memory the settings own;
- for row 558's second part, no other process changes the chain, the file or its folder during the
  call.

Row 558 states these limits, which the owner accepted, each from another process running as the
same user, which could write the file itself:
- what another process writes between a change's read and its write is lost, an unreadable file
  included;
- if the file is replaced by a link between `g_file_set_contents_full` and `g_chmod`, the mode goes
  to the file the link leads to;
- if the file's folder is replaced by a link before the write, the file is written where that link
  leads;
- if the chain is made 40 links or longer, or made to loop, after the first read, the new file can
  replace a link already read.

The thread also found what row 559 allowed: a pin, watched or collapsed list in the file that GLib
can't read, as with a byte that isn't UTF-8 from a hand edit, an older Tailspin or a damaged file,
read as empty, so the next change wrote it over, or a drop took it out, losing every item in it. The
owner chose, on card 1130, to refuse such a list, as `ts_settings_set_trust` already refuses the
networks' lists, rather than keep it so or save the items GLib can read. #86's 80bdff4 does: a pin,
watch or collapse fails, saying the list couldn't be read and is left as it is, and a drop is made
in memory alone. The client test's lists written by hand fail without it.

The proofs show partial correctness: each result holds for calls that return. Run 108 assumed that
GLib 2.80 behaves as documented, as the ticket states it of the key file, `g_file_set_contents_full`
and the file system; that the headers in `src/core` it reaches behave as they state; that a
`TsPinListed` callback returns and touches no `TsSettings`; that `g_set_error` and
`g_propagate_prefixed_error` are relied on only with formats whose `%s` conversions match the
strings passed, which the run proved of each format `settings.c` passes them; and that a
translation of such a format keeps its `%s` conversions, as `msgfmt --check-format` checks. Row
558's part 2 also assumes that `g_chmod` succeeds, as that row records. Run 108 used 875 credits.

One run at #86's 58f2a42, run 109, a run for CDT-81, checked the eight rows again at the fixed code.
Aristotle labels it COMPLETE: against `src/ui`'s whole spec it counts 488 held, none failed and 73
unresolved, the same 73, and over the whole project, 556 of 629 properties proved, none refuted and
73 unresolved. The
[comment that reports it](https://github.com/horststaley/tailspin/pull/86#issuecomment-7875889209)
says that all eight rows hold, with no further change to the code:
- Rows 554 and 561, with the memory safety of `ts_settings_set_receive_folder` and
  `ts_settings_set_untrusted_exit_node`: proved with a setter given its own getter's string, with a
  path and without, so neither row needs the condition that a setter's strings don't point into
  memory the settings own. The other setters and the drop functions still need it:
  `ts_settings_set_ssh_user`, `ts_settings_set_pinned`, `ts_settings_set_watched`,
  `ts_settings_set_collapsed` and `ts_settings_set_trust`.
- Row 559, restated as the owner's choice has it, saying more than before: "A list the file holds
  that GLib can't read is left as it is: the change writes nothing and returns FALSE with `error`
  set", for `ts_settings_set_pinned`, `ts_settings_set_watched` and `ts_settings_set_collapsed`,
  the list in memory as it was.
- Row 560 names that case as one where a drop is made in memory alone, the file as it was; row
  558's clause on unreadable lists names the Pinned, Watched and Collapsed lists too.
- `list_readable`'s memory safety, at both its callers, and rows 555 to 558 again: proved.
- All 66 rows of memory safety, and the getters' published Lean statements in
  `Spec/UiSettings.lean`, which didn't change: proved.

The rows' kinds are as run 108's: rows 555 and 557 mixed, the getters' contracts with a published
Lean statement, and the rest, `list_readable`'s row among them, against a prose statement only.

The run assumed what run 108 did, and its report spells out what the ticket's assumptions on GLib
and the key file come to:
- GLib 2.80 behaves as documented, and its allocations never return NULL;
- the key-file loader either fails or loads what the file's format gives, and `g_key_file_to_data`
  writes back everything the key file holds, so that loading it again gives the same. Rows 558 and
  559's one line of a key, or none, and `reread`, rest on this;
- `g_file_set_contents_full` with `G_FILE_SET_CONTENTS_CONSISTENT` replaces the file whole or leaves
  it as it was, keeping its mode;
- the file system may hold anything, and may change between calls;
- the headers in `src/core` it reaches behave as they state;
- a `TsPinListed` callback returns and touches no `TsSettings`;
- a translation of each format keeps its `%s` conversions.

Row 558's part 2 also assumes, as in run 108, that `g_chmod` succeeds. It used 75 credits.

## The window client's file transfers

`src/ui/client.c` sends files and folders through Taildrop, saves received ones and deletes them,
each on a worker thread that hands its answer back to the main one. A spec run on `main` at 2efcd97,
a run for CDT-81, stated 71 properties of its 29 functions that do so, rows 923 to 993 of
`src/ui/aristotle-spec.md`. It proved none, as it was asked only to state them.
[#109](https://github.com/horststaley/tailspin/pull/109) was to hold the proof, but its request was
refused as too long before anything ran, so #109 merged with corrections to this file only.

One proof run, at [#110](https://github.com/horststaley/tailspin/pull/110)'s 0d14684, then checked
65 of the 71. **It proved 25 as stated, 14 of them only of a written model of a transfer, left 39
unresolved, one of those false as worded, and refuted one as worded. It found no bug in the code**,
and #110 changes none: `client.c` and `client.h` at 0d14684 are as at `main`'s b31bc95, `client.c`
as the spec run read it and `client.h` with only a comment changed since, by
[#108](https://github.com/horststaley/tailspin/pull/108), which added this section. What the run
came to is below and under each row.

The rows are for the build as released, with `TS_SAVE_FALLBACK` undefined: `no_link` and
`no_renameat2`, which only the tests' builds have, get none.
- Rows 923 to 938 and 943 to 947: `new_task` and `on_reply`, which hand an answer back; the progress
  reports, `progress_clear`, `progress_release`, `report_progress`, `on_progress`, `progress_whole`
  and `progress_finish`; and `job_free`, `ts_transfer_free`, `transfer_free`, `start_job` and
  `return_transfer`, which hold a transfer's data.
- Rows 939 to 942: `request_cancellable` and `on_account`, which reads the account `tailscaled` is
  on.
- Rows 948 to 953 and 989: a send, `read_stream`, `send_file_thread` and
  `ts_client_send_file_async`.
- Rows 954 to 969 and 990: a save, `rename_new`, `open_temp`, `link_temp`, `same_contents`, `place`,
  `sync_folder`, `save_thread` and `ts_client_save_file_async`.
- Rows 970 to 973 and 991: a delete, `delete_thread` and `ts_client_delete_file_async`; and rows 974
  and 975, `ts_client_transfer_finish`.
- Rows 976 to 988, 992 and 993: what holds across a whole transfer, stated of a small model of the
  main thread, one worker and the requests, whose steps are the functions' contracts. That the model
  matches the code is in words.

Rows 951 and 953 replace row 22, rows 967 and 969 row 19, and rows 971 and 973 row 20: the memory
safety of the three requests, stated before #103. Of the six, only 971 is proved as worded.

### What the proof run was asked for

65 of the 71, as the rows state them. Aristotle's project already holds the rows' text, so the
request named 62 by name and row number alone, and wrote out only the corrections to the other
three. Left out:
- 950, 966, 970, 984 and 987, each replaced by its `.long_text` form, rows 989 to 993 in that order.
  The five claim that every message a transfer builds with `g_strdup_printf` is there, however long;
  the spec run expected that to fail from `INT_MAX` bytes on, where GLib 2.80 gives NULL. The
  `.long_text` forms claim a message whose length has no bound only when it's shorter than that;
- 982, which is prose about limits and claims nothing.

Three were asked for in other words than the rows', as the notes under the rows say:
- 990 and 992: a name that's refused makes no request, and no file-system call that uses the name or
  changes anything, where the rows say no file-system call. In a Flatpak, `save_thread` reads the
  name to show for the folder chosen, an extended attribute of that folder, before it checks the
  file's name;
- 990 also: when `tailscaled` is asked to delete its copy, `response` is its answer, as row 986
  says, so that a delete that failed is told there, `path` set and `local_error` NULL;
- 979: that the premises allow a normal transfer, shown by an example of a send and of a save too.
  The spec run had checked one of a delete only.

### What the proof run found

The [comment that reports the
run](https://github.com/horststaley/tailspin/pull/110#issuecomment-8288130993) counts 123 properties
proved, 7 refuted and 39 unresolved, of 169: the 65, the corrected statements the run added, and
earlier rows it checked again. What's here is from that comment, which cuts the run's summary before
its end. It was compared with the rows' text, but the formal statements the run proved aren't in
this repository, so that each is its row's, word for word, is the report's claim and wasn't checked.

Each result is for the code at 0d14684, built for x86-64 as released, with GLib 2.80's headers, and
rests on the row's own premises. It says what holds if a call returns, not that it returns. A row
marked "mixed" has a part in words, which is argued, not proved.

**Proved as stated, 11, of the functions themselves**: rows 939 to 942, `request_cancellable` and
`on_account`; 943 and 944, `ts_transfer_free` and `transfer_free`; 948 and 949, `read_stream`; 954
and 955, `rename_new`; and 971, `delete_thread`'s memory safety.

**Proved as stated, 14, of the written model**: rows 976, 978 to 981, 983, 985, 986, 988, 992 and
993, which hold across a transfer, 979 and 992 as corrected above; and 974, 975 and 991,
`ts_client_transfer_finish` and `delete_thread`'s contract. The report lists those three among the
statements about the model, though their text speaks of the functions, so they're recorded as the
weaker statement. That the model matches `client.c` is argued in words. Row 983 doesn't use its
premise that the worker returned once.

**Unresolved as worded, 38, each with a corrected statement proved in a row of its own**: 923 to
938, 945 to 947, 951 to 953, 956 to 965, 967 to 969, 972, 973 and 989. Their words leave out
something the code needs, which isn't a bug in it. The corrected statements don't replace the rows,
and aren't counted as the rows proved. In 951 to 953 and 989, the premise on the read callback lists
its arguments in another order than the code's `data`, `buf`, `n`. The corrected statements add
these premises:
- a transfer's `Progress` lock is live while it's held or lent;
- the casts to `GFile *` and `Progress *` in `start_job`, and `G_INPUT_STREAM` in
  `send_file_thread`, are of aligned pointers;
- the descriptors `open` and `g_mkstemp_full` give are below 2^31;
- `open_temp`, `link_temp` and `place` are lent the string literals they use, and give them back;
- the value `on_reply` leaves in `reply->source`, and those `job_free` leaves in `file` and
  `progress`, are as the code clears them;
- a GObject, or the tar archive in `send_file_thread`, is live when its pointer is compared with
  NULL;
- `g_io_error_quark`'s result fits a `GQuark`;
- the progress a streamed request logs comes from the progress callback it was given.

The run didn't prove that these premises can all hold together with each statement's others, so a
corrected statement could be empty.

**Unresolved, and false as worded, 1**: row 977, that no progress is told after a transfer's own
callback. The model allows a delete with a progress callback, which breaks it; the code has none.
Limited to deletes without one, it's proved, of the model, in a row of its own.

**Refuted as worded, 1**: row 990, `save_thread`'s contract, by its clause on `other_account` alone.
When `ts_profile_parse` fails on a good answer that names the save's own account, as when memory
runs out in it, `other_account` is TRUE, and the program that shows it expected FALSE. The run's
summary words this the other way round. The code is right, as `client.h` says `other_account` is set
when the account "couldn't be read", and nothing is fetched or deleted then. The row's note restates
the clause by what the first account check came to. The report says that form is proved, but it's no
row, so it isn't counted. Row 966, the strict form, has the same clause.

The run also refuted six of the first rows on these functions, stated before the code they ask for
was written. In each the code does what its documentation and the later rows say, and the statement
is wrong, so each row's note restates it and no code changes:
- 1 and 6: a refused save, delete or send that was already cancelled gives NULL, as any cancelled
  transfer does, not a result with `local_error`;
- 2: with a `profile_id` of "" no account is read, as with NULL;
- 3: where the file system has no `O_TMPFILE`, hard links or rename that refuses to replace, a save
  can replace a file made in the moment between the check and the rename, the limit stated below;
- 5 and 16: `same_contents` looks at the cancellable only before it compares a piece. A cancel it
  doesn't see comes too late: the file is saved, `tailscaled`'s copy is deleted, and the save is
  told as saved, not as cancelled. More looks would leave fewer such cancels, never none. The
  function's comment, "or -1 with errno ECANCELED once cancellable is", says more than the code
  does; it stays as it is here so that `client.c` stays the file the run checked.

Of the earlier rows it checked again, the report says that `get`'s, the DERP lookups', all of
`files.c`'s it checked, and those of `update_exit_node`, `update_network_rows` and row 644's part in
`preferences.c` still hold. `files.c`'s `on_saved` now keeps the whole error text, so an earlier
supporting statement that it keeps 511 bytes no longer fits and wasn't restated, and
`ts_files_model_array` has no property.

### What the rows assume

Each row names its premises. They are of three kinds:
- that Linux and GLib and GIO 2.80 behave as documented, and the C library as Aristotle's model has
  it;
- that functions of other files behave as earlier runs stated them: `localapi.c`'s at #91's 6e7a8f5,
  `profiles.c`'s at #92's 9f77e6e, `taildrop.c`'s at #95's 24fa096, `tar.c`'s at #101's ce5fcfa and
  `ts_flatpak_display_name` at #86's 11d076f. Those functions are the same at `main`'s 27303ed;
- conditions on the caller, such as an address filled as `ts_localapi_addr_parse` fills one, a name
  and a device's ID that aren't NULL, and a cancellable nobody resets while the worker runs.

The spec run added five assumptions, which neither the request nor the documentation gives:
- `ts_localapi_request_stream` calls its progress callback only during the call, on the thread that
  made it (rows 976, 978 and 979);
- `g_strerror`'s texts and the three formats of a save's messages, translated, are each under 128
  bytes (rows 967 to 969 and 990);
- `g_strdup_printf` gives NULL, with nothing allocated, for a text of `INT_MAX` bytes or more, as
  GLib 2.80 does without documenting it (the workers' and the three requests' rows, and 992 and 993
  through them);
- a translation keeps each format's `%s` arguments (the same rows);
- `ts_flatpak_display_name`'s text for a path shorter than `PATH_MAX` is under `INT_MAX` - 256 bytes
  (rows 967 to 969, 979, 986 and 990).

### What the rows don't claim

- That a call returns: each says what holds if it does.
- On a file system with neither hard links nor a rename that refuses to replace, that a save
  replaces nothing: a file made under the name between `rename_new`'s check and its `rename` is
  replaced. `client.h` says so since #108, as `docs/usage.md` did.
- That a switch of `tailscaled`'s account between the check and the request is seen, or that the
  file a request names is still the one listed, as a request names no account and a file by its name
  alone.
- That the order of a save's calls puts the file on the disk, which is in words, or that a file
  already there with the same contents, taken as the one saved, was synced: only its folder is.
- That a send's bytes are the file's, which is in words.
