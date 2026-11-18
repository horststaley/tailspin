# Formal verification

Aristotle, Harmonic's formal verification agent, is asked to prove properties of parts of
Tailspin's core, in the C code as it is. It proves a property with a machine-checked proof,
refutes it with a concrete counterexample, or leaves it unresolved, which means no result, not a
bug. A proof holds for the code at the commit its run names, under the assumptions it states, and
in Aristotle's model of C on Linux/x86-64, and it doesn't show that the code terminates. Aristotle
doesn't return its proofs of C code, so this note records what its reports say. A change to the
code needs a new run.

## HTTP responses

`ts_http_parse_response` in `src/core/http.c` and its seven helpers, at 42b3f915a4, which
[#1](https://github.com/horststaley/tailspin/pull/1) merged as 35cea96: 13 of 13 properties
proved, which cover the five properties asked for and the edge cases listed with them. The first
of the five: for every `len`, including 0, and every content of `buf[0, len)`, there's no
undefined behaviour (no out-of-bounds access, signed overflow or invalid pointer arithmetic), and
the function reads and writes only `buf[0, len)` and `*resp`, plus its own locals and the string
literals in `http.c`. The
[comment that reports the run](https://github.com/horststaley/tailspin/pull/1#issuecomment-6927507605)
states that one in full but stops partway through the second of the five; it links to the run's
project on Aristotle's site. It lists the run's files as `http.c`, `http.h`, `strbuf.c`, `strbuf.h`
and the Makefile. The four source files haven't changed on `main` since, nor have the Makefile's
rules that build the core.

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
`json.h` haven't changed on `main` since 35cea96 added them, nor have the Makefile's rules that
build the core.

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
