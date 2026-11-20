#include "stun.h"

#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>

#define HEADER_LEN 20
#define MAGIC_COOKIE 0x2112A442u
#define BINDING_REQUEST 0x0001
#define BINDING_SUCCESS 0x0101
#define ATTR_MAPPED_ADDRESS 0x0001
#define ATTR_XOR_MAPPED_ADDRESS 0x0020
#define ATTR_XOR_MAPPED_ADDRESS_OLD 0x8020 /* the number some servers used before RFC 5389 */
#define ATTR_SOFTWARE 0x8022
#define ATTR_FINGERPRINT 0x8028
#define FINGERPRINT_XOR 0x5354554Eu

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)((unsigned)p[0] << 8 | p[1]);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, (uint16_t)(v >> 16));
    put16(p + 2, (uint16_t)v);
}

/* CRC-32 as zlib's, a bit at a time: a request has 32 bytes to sum. */
static uint32_t crc32(const uint8_t *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;

    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

void ts_stun_request(const uint8_t txid[TS_STUN_TXID_LEN], uint8_t out[TS_STUN_REQUEST_LEN])
{
    put16(out, BINDING_REQUEST);
    put16(out + 2, TS_STUN_REQUEST_LEN - HEADER_LEN);
    put32(out + 4, MAGIC_COOKIE);
    memcpy(out + 8, txid, TS_STUN_TXID_LEN);
    put16(out + 20, ATTR_SOFTWARE);
    put16(out + 22, 8);
    memcpy(out + 24, "tailnode", 8); /* 8 bytes: no padding */
    /* Over the message before it, its length already counting it (RFC 5389 section 15.5). */
    put16(out + 32, ATTR_FINGERPRINT);
    put16(out + 34, 4);
    put32(out + 36, crc32(out, 32) ^ FINGERPRINT_XOR);
}

/* An address attribute's value a[0, n), XOR'ed with the header's cookie and transaction ID if xor. */
static bool read_address(const uint8_t *a, size_t n, bool xor, const uint8_t *header, ts_stun_addr *out)
{
    static const uint8_t v4_mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
    size_t addr_len;

    if (n < 4)
        return false;
    if (a[1] == 0x01)
        addr_len = 4;
    else if (a[1] == 0x02)
        addr_len = 16;
    else
        return false;
    if (n - 4 < addr_len)
        return false;
    memset(out, 0, sizeof *out);
    out->is_v6 = addr_len == 16;
    out->port = get16(a + 2);
    memcpy(out->addr, a + 4, addr_len);
    if (xor) {
        out->port ^= (uint16_t)(MAGIC_COOKIE >> 16);
        for (size_t i = 0; i < addr_len; i++)
            out->addr[i] ^= header[4 + i]; /* the cookie's 4 bytes, then the transaction ID's */
    }
    if (out->is_v6 && memcmp(out->addr, v4_mapped, sizeof v4_mapped) == 0) {
        memmove(out->addr, out->addr + 12, 4);
        memset(out->addr + 4, 0, 12);
        out->is_v6 = false;
    }
    return true;
}

ts_stun_error ts_stun_parse_response(const uint8_t *buf, size_t len,
                                     uint8_t txid[TS_STUN_TXID_LEN], ts_stun_addr *mapped)
{
    ts_stun_addr xor_addr, plain_addr;
    bool have_xor = false, have_plain = false;
    size_t end, pos;

    if (len < HEADER_LEN || (buf[0] & 0xC0) != 0 || get32(buf + 4) != MAGIC_COOKIE)
        return TS_STUN_NOT_STUN;
    if (get16(buf) != BINDING_SUCCESS)
        return TS_STUN_NOT_SUCCESS;
    if (get16(buf + 2) > len - HEADER_LEN)
        return TS_STUN_MALFORMED;
    end = HEADER_LEN + get16(buf + 2);
    for (pos = HEADER_LEN; pos < end;) {
        uint16_t type;
        size_t n, padded;

        if (end - pos < 4)
            return TS_STUN_MALFORMED;
        type = get16(buf + pos);
        n = get16(buf + pos + 2);
        padded = (n + 3) & ~(size_t)3;
        pos += 4;
        if (padded > end - pos)
            return TS_STUN_MALFORMED;
        if (type == ATTR_XOR_MAPPED_ADDRESS || type == ATTR_XOR_MAPPED_ADDRESS_OLD) {
            if (!read_address(buf + pos, n, true, buf, &xor_addr))
                return TS_STUN_MALFORMED;
            have_xor = true;
        } else if (type == ATTR_MAPPED_ADDRESS) {
            if (!read_address(buf + pos, n, false, buf, &plain_addr))
                return TS_STUN_MALFORMED;
            have_plain = true;
        }
        pos += padded;
    }
    if (!have_xor && !have_plain)
        return TS_STUN_MALFORMED;
    memcpy(txid, buf + 8, TS_STUN_TXID_LEN);
    *mapped = have_xor ? xor_addr : plain_addr;
    return TS_STUN_OK;
}

void ts_stun_addr_format(const ts_stun_addr *addr, char *buf, size_t size)
{
    char ip[INET6_ADDRSTRLEN];

    if (size == 0)
        return;
    if (inet_ntop(addr->is_v6 ? AF_INET6 : AF_INET, addr->addr, ip, sizeof ip) == NULL)
        ip[0] = '\0';
    if (addr->is_v6)
        snprintf(buf, size, "[%s]:%u", ip, (unsigned)addr->port);
    else
        snprintf(buf, size, "%s:%u", ip, (unsigned)addr->port);
}
