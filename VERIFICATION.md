# Formal verification

Parts of Tailspin's core are checked with Aristotle, Harmonic's formal verification agent. It
states properties of the C code as it is and proves or refutes them with machine-checked proofs.
A result holds for the code at the commit it names, under the assumptions it states, and in
Aristotle's model of C on Linux/x86-64. The proofs don't show that the code terminates. A change
to the code needs a new run.

## HTTP responses

`ts_http_parse_response` in `src/core/http.c` and its seven helpers, at 42b3f915a4, which
[#1](https://github.com/horststaley/tailspin/pull/1) merged as 35cea96: 13 of 13 properties
proved. The first: no input, of any length or content, leads to undefined behaviour (no
out-of-bounds access, signed overflow or invalid pointer arithmetic), and the parser reads and
writes only the response buffer, its result, its own variables and the string literals in
`http.c`. The [comment that reports the run](https://github.com/horststaley/tailspin/pull/1#issuecomment-6927507605)
states that one in full but stops partway through the second; the run on Aristotle's site, which
it links to, states all 13 and their assumptions. `http.c`, `http.h`, `strbuf.c` and `strbuf.h`
haven't changed on `main` since.

## JSON

Aristotle is to be asked, once the owner approves the run, to prove three properties of
`ts_json_tokenize` in `src/core/json.c` and the twelve static functions it calls, directly or
through each other. There's no result yet. The run gets `json.c` and `json.h` as they are at
9b3f31f; they haven't changed since 35cea96 added them. The properties cover every input length,
including 0, and every content of the input, including NUL bytes and invalid UTF-8, when `src`
points to `len` readable, initialised bytes, `tokens` is `NULL` or points to `cap` writable
tokens, `ntokens` points to a writable `size_t`, and none of them overlap:

1. **No undefined behaviour.** No out-of-bounds access, signed overflow, invalid pointer
   arithmetic or read of an uninitialised value. It reads the input only within `src[0, len)`
   and never writes it, and writes only `tokens[0, cap)`, `*ntokens` and its own variables,
   among them its stack of 64 nesting levels.
2. **Every token lies within the input and the token array.** When it returns `TS_JSON_OK` with
   a token array, it sets `*ntokens` to the number of tokens it wrote, between 1 and `cap`, and
   each token `i` below `*ntokens` has `start <= end <= len` and `i < next <= *ntokens`.
3. **Counting and writing agree.** If a call without a token array returns `TS_JSON_OK` with
   `*ntokens` set to `n`, a call on the same input with a token array returns `TS_JSON_OK` with
   `n` tokens when `cap >= n`, and `TS_JSON_ERR_NOMEM` when `cap < n`. If the call without a
   token array fails, every call with one on the same input fails too.

`ts_json_parse` relies on property 3: it counts the tokens, allocates that many, and writes
them. It isn't part of the run itself.
