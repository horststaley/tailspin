#include "prefix.h"

#include <arpa/inet.h>
#include <string.h>
#include <sys/socket.h>

/* Room for the longest address inet_pton reads, "ffff:ffff:ffff:ffff:ffff:ffff:255.255.255.255",
 * and its NUL. */
#define ADDRESS_TEXT_SIZE 46

bool ts_prefix_parse(const char *text, ts_prefix *out)
{
    const char *slash = strchr(text, '/');
    char address[ADDRESS_TEXT_SIZE];
    const char *digit;
    unsigned max;
    ts_prefix p;
    size_t n;

    if (slash == NULL)
        return false;
    n = (size_t)(slash - text);
    if (n >= sizeof address)
        return false;
    memcpy(address, text, n);
    address[n] = '\0';
    memset(&p, 0, sizeof p);
    if (inet_pton(AF_INET, address, p.addr) == 1) {
        p.v6 = false;
    } else {
        memset(p.addr, 0, sizeof p.addr);
        if (inet_pton(AF_INET6, address, p.addr) != 1)
            return false;
        p.v6 = true;
    }
    max = p.v6 ? 128 : 32;
    digit = slash + 1;
    if (*digit == '\0' || (digit[0] == '0' && digit[1] != '\0'))
        return false;
    for (; *digit != '\0'; digit++) {
        if (*digit < '0' || *digit > '9')
            return false;
        p.bits = p.bits * 10 + (unsigned)(*digit - '0');
        if (p.bits > max)
            return false;
    }
    *out = p;
    return true;
}

void ts_prefix_mask(ts_prefix *p)
{
    unsigned bytes = p->v6 ? 16 : 4;

    for (unsigned i = 0; i < bytes; i++) {
        unsigned kept = p->bits > 8 * i ? p->bits - 8 * i : 0; /* of this byte's 8 */

        if (kept < 8)
            p->addr[i] = (unsigned char)(p->addr[i] & (0xffu << (8 - kept)));
    }
}

bool ts_prefix_is_masked(const ts_prefix *p)
{
    ts_prefix masked = *p;

    ts_prefix_mask(&masked);
    return memcmp(masked.addr, p->addr, sizeof masked.addr) == 0;
}

/* Writes c at out[*at], and moves *at past it. */
static void put(char *out, unsigned *at, char c)
{
    out[*at] = c;
    (*at)++;
}

/* Writes n, at most 999, in decimal. */
static void put_decimal(char *out, unsigned *at, unsigned n)
{
    if (n >= 100)
        put(out, at, (char)('0' + n / 100));
    if (n >= 10)
        put(out, at, (char)('0' + n / 10 % 10));
    put(out, at, (char)('0' + n % 10));
}

/* Writes an IPv4 address in dotted decimal. */
static void put_v4(char *out, unsigned *at, const unsigned char addr[4])
{
    for (unsigned i = 0; i < 4; i++) {
        if (i > 0)
            put(out, at, '.');
        put_decimal(out, at, addr[i]);
    }
}

/* Writes a 16-bit group in lowercase hexadecimal, without leading zeros. */
static void put_group(char *out, unsigned *at, unsigned group)
{
    static const char hex[] = "0123456789abcdef";
    bool started = false;

    for (unsigned shift = 16; shift > 0;) {
        unsigned digit;

        shift -= 4;
        digit = (group >> shift) & 0xfu;
        if (digit != 0 || started || shift == 0) {
            put(out, at, hex[digit]);
            started = true;
        }
    }
}

/* Writes an IPv6 address as Go's netip.Addr.String does for one that isn't IPv4-mapped. */
static void put_v6(char *out, unsigned *at, const unsigned char addr[16])
{
    unsigned groups[8];
    /* The first of the longest runs of two or more zero groups, as [zero_start, zero_end); none
     * while zero_start is 8. */
    unsigned zero_start = 8, zero_end = 8;

    for (unsigned i = 0; i < 8; i++)
        groups[i] = (unsigned)addr[2 * i] << 8 | addr[2 * i + 1];
    for (unsigned i = 0; i < 8; i++) {
        unsigned j = i;

        while (j < 8 && groups[j] == 0)
            j++;
        if (j - i >= 2 && j - i > zero_end - zero_start) {
            zero_start = i;
            zero_end = j;
        }
    }
    for (unsigned i = 0; i < 8; i++) {
        if (i == zero_start) {
            put(out, at, ':');
            put(out, at, ':');
            i = zero_end;
            if (i >= 8)
                break;
        } else if (i > 0) {
            put(out, at, ':');
        }
        put_group(out, at, groups[i]);
    }
}

void ts_prefix_format(const ts_prefix *p, char out[TS_PREFIX_TEXT_SIZE])
{
    static const unsigned char mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    unsigned at = 0;

    if (!p->v6) {
        put_v4(out, &at, p->addr);
    } else if (memcmp(p->addr, mapped, sizeof mapped) == 0) {
        for (const char *s = "::ffff:"; *s != '\0'; s++)
            put(out, &at, *s);
        put_v4(out, &at, p->addr + 12);
    } else {
        put_v6(out, &at, p->addr);
    }
    put(out, &at, '/');
    put_decimal(out, &at, p->bits);
    out[at] = '\0';
}
