/*
 * IP prefixes, ADDRESS/BITS, such as the subnet routes a node offers: read strictly, and written as
 * tailscaled writes them (Go's net/netip), so that a prefix is always the same text.
 */
#ifndef TAILSPIN_PREFIX_H
#define TAILSPIN_PREFIX_H

#include <stdbool.h>
#include <stddef.h>

/* Room for the longest prefix ts_prefix_format writes, and its NUL:
 * "ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff/128". */
#define TS_PREFIX_TEXT_SIZE 44

typedef struct {
    bool v6;
    unsigned char addr[16]; /* an IPv4 address in the first 4 bytes, the others zero */
    unsigned bits;          /* how many of the address's leading bits: at most 32, or 128 */
} ts_prefix;

/*
 * Reads all of text as ADDRESS/BITS: an IPv4 address in dotted decimal, no part with a leading
 * zero, or an IPv6 address without a zone, as inet_pton reads them; and BITS in decimal, without a
 * sign or a leading zero, at most the address's length. False, and *out as it was, if it isn't one.
 */
bool ts_prefix_parse(const char *text, ts_prefix *out);

/* Clears the address's bits past the prefix's: the network it's in. */
void ts_prefix_mask(ts_prefix *p);

/* Whether those bits are clear already, as in a network's own prefix. */
bool ts_prefix_is_masked(const ts_prefix *p);

/* Whether p holds every address q does: both of one family, p no longer than q, and their
 * addresses alike in p's bits. */
bool ts_prefix_contains(const ts_prefix *p, const ts_prefix *q);

/*
 * Whether the n prefixes in set hold every address p does between them, however they overlap, and
 * however small they are: many small prefixes cover what one large one would. Those of the other
 * family hold none of p's.
 */
bool ts_prefixes_cover(const ts_prefix *set, size_t n, const ts_prefix *p);

/*
 * Writes p as Go's netip.Prefix.String does: IPv4 in dotted decimal; IPv6 as lowercase hexadecimal
 * groups without leading zeros, the first of the longest runs of two or more zero groups written
 * "::", and an IPv4-mapped address as "::ffff:" and dotted decimal.
 */
void ts_prefix_format(const ts_prefix *p, char out[TS_PREFIX_TEXT_SIZE]);

#endif
