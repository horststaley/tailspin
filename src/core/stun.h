/* STUN (RFC 5389) Binding requests and their answers, as Tailscale's DERP servers take and give them. */
#ifndef TAILSPIN_STUN_H
#define TAILSPIN_STUN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TS_STUN_TXID_LEN 12

/* A request's size: the header, a SOFTWARE attribute and a FINGERPRINT. */
#define TS_STUN_REQUEST_LEN 40

/* An address and port, as a STUN server saw this device's. */
typedef struct {
    bool is_v6;
    uint8_t addr[16]; /* the first 4 bytes for IPv4 */
    uint16_t port;
} ts_stun_addr;

typedef enum {
    TS_STUN_OK = 0,
    TS_STUN_NOT_STUN,    /* no STUN message */
    TS_STUN_NOT_SUCCESS, /* a STUN message, but no Binding Success Response */
    TS_STUN_MALFORMED,   /* a Binding Success Response whose attributes don't fit, or give no address */
} ts_stun_error;

/*
 * Writes a Binding Request with the transaction ID txid, its SOFTWARE
 * attribute "tailnode" and its FINGERPRINT, as Tailscale's DERP servers
 * answer only such requests.
 */
void ts_stun_request(const uint8_t txid[TS_STUN_TXID_LEN], uint8_t out[TS_STUN_REQUEST_LEN]);

/*
 * Parses a Binding Success Response in buf[0, len): on TS_STUN_OK, its
 * transaction ID goes to txid and the address its XOR-MAPPED-ADDRESS gives,
 * or, without one, its MAPPED-ADDRESS, to mapped, an IPv4-mapped IPv6 address
 * as IPv4. Bytes after the message's length are ignored.
 */
ts_stun_error ts_stun_parse_response(const uint8_t *buf, size_t len,
                                     uint8_t txid[TS_STUN_TXID_LEN], ts_stun_addr *mapped);

/* addr as "192.0.2.1:41641" or "[2001:db8::1]:41641", cut to size. */
void ts_stun_addr_format(const ts_stun_addr *addr, char *buf, size_t size);

#endif
