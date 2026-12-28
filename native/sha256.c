/* sha256.c - SHA-256 (FIPS 180-4), because a download that merely *looks* like
   an executable can still be a truncated or corrupted one.

   The release workflow publishes a SHA256SUMS asset next to the binaries;
   `prism update` fetches it and refuses to install anything whose hash does not
   match.  This catches the failure that the header sniff cannot: a connection
   that dies mid-download leaves a file that starts with MZ or \x7fELF and is
   still broken.

   It is not a signature - the checksum travels the same path as the binary, so
   it proves integrity, not authorship.  See SECURITY.md.

   Small, no allocation, no platform code: tested against the NIST vectors in
   native/test/test_update.c. */

#include "prism.h"

#include <string.h>

#define ROTR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
#define CH(x, y, z)  (((x) & (y)) ^ (~(x) & (z)))
#define MAJ(x, y, z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define BSIG0(x) (ROTR(x, 2) ^ ROTR(x, 13) ^ ROTR(x, 22))
#define BSIG1(x) (ROTR(x, 6) ^ ROTR(x, 11) ^ ROTR(x, 25))
#define SSIG0(x) (ROTR(x, 7) ^ ROTR(x, 18) ^ ((x) >> 3))
#define SSIG1(x) (ROTR(x, 17) ^ ROTR(x, 19) ^ ((x) >> 10))

static const uint32_t K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static void block(uint32_t h[8], const unsigned char *p)
{
    uint32_t w[64], a, b, c, d, e, f, g, k, t1, t2;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    for (i = 16; i < 64; i++)
        w[i] = SSIG1(w[i - 2]) + w[i - 7] + SSIG0(w[i - 15]) + w[i - 16];
    a = h[0]; b = h[1]; c = h[2]; d = h[3];
    e = h[4]; f = h[5]; g = h[6]; k = h[7];
    for (i = 0; i < 64; i++) {
        t1 = k + BSIG1(e) + CH(e, f, g) + K[i] + w[i];
        t2 = BSIG0(a) + MAJ(a, b, c);
        k = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += k;
}

void sha256_init(Sha256 *s)
{
    s->h[0] = 0x6a09e667u; s->h[1] = 0xbb67ae85u; s->h[2] = 0x3c6ef372u;
    s->h[3] = 0xa54ff53au; s->h[4] = 0x510e527fu; s->h[5] = 0x9b05688cu;
    s->h[6] = 0x1f83d9abu; s->h[7] = 0x5be0cd19u;
    s->len = 0;
    memset(s->buf, 0, sizeof s->buf);
}

void sha256_update(Sha256 *s, const void *data, size_t n)
{
    const unsigned char *p = (const unsigned char *)data;
    size_t fill = (size_t)(s->len & 63);
    s->len += n;
    if (fill) {
        size_t take = 64 - fill;
        if (take > n) take = n;
        memcpy(s->buf + fill, p, take);
        p += take; n -= take;
        if (fill + take < 64) return;
        block(s->h, s->buf);
    }
    while (n >= 64) { block(s->h, p); p += 64; n -= 64; }
    if (n) memcpy(s->buf, p, n);
}

void sha256_final(Sha256 *s, unsigned char out[32])
{
    unsigned char pad[72];
    size_t fill = (size_t)(s->len & 63);
    uint64_t bits = (uint64_t)s->len * 8;
    size_t padlen = (fill < 56) ? (56 - fill) : (120 - fill);
    int i;
    memset(pad, 0, sizeof pad);
    pad[0] = 0x80;
    for (i = 0; i < 8; i++) pad[padlen + i] = (unsigned char)(bits >> (56 - 8 * i));
    sha256_update(s, pad, padlen + 8);
    for (i = 0; i < 8; i++) {
        out[i * 4 + 0] = (unsigned char)(s->h[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(s->h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(s->h[i] >> 8);
        out[i * 4 + 3] = (unsigned char)(s->h[i]);
    }
}

void sha256_hex(const void *data, size_t n, char out[65])
{
    static const char *hex = "0123456789abcdef";
    unsigned char d[32];
    Sha256 s;
    int i;
    sha256_init(&s);
    sha256_update(&s, data, n);
    sha256_final(&s, d);
    for (i = 0; i < 32; i++) {
        out[i * 2] = hex[d[i] >> 4];
        out[i * 2 + 1] = hex[d[i] & 15];
    }
    out[64] = 0;
}

int sha256_file(const char *path, char out[65])
{
    unsigned char buf[4096];
    Sha256 s;
    FILE *f = fopen(path, "rb");
    size_t n;
    if (!f) return 0;
    sha256_init(&s);
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) sha256_update(&s, buf, n);
    if (ferror(f)) { fclose(f); return 0; }
    fclose(f);
    {
        unsigned char d[32];
        static const char *hex = "0123456789abcdef";
        int i;
        sha256_final(&s, d);
        for (i = 0; i < 32; i++) {
            out[i * 2] = hex[d[i] >> 4];
            out[i * 2 + 1] = hex[d[i] & 15];
        }
        out[64] = 0;
    }
    return 1;
}

/* SHA256SUMS is the format coreutils writes and every Unix tool reads:
   "<64 hex chars>  <file name>" or "<64 hex chars> *<file name>". */
int sha256_sums_lookup(const char *sums, const char *name, char out[65])
{
    size_t nlen;
    const char *p = sums;
    if (!sums || !name || !out) return 0;
    nlen = strlen(name);
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t linelen = eol ? (size_t)(eol - p) : strlen(p);
        if (linelen > 66) {
            const char *fname = p + 66;          /* 64 hex + space + [*] */
            size_t rest = linelen - 66;
            if (*fname == '*') { fname++; rest--; }
            while (rest > 0 && (fname[rest - 1] == '\r' || fname[rest - 1] == ' ')) rest--;
            if (rest == nlen && !memcmp(fname, name, nlen)) {
                int i;
                for (i = 0; i < 64; i++) {
                    char c = p[i];
                    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
                        return 0;
                    out[i] = (char)((c >= 'A' && c <= 'F') ? c - 'A' + 'a' : c);
                }
                out[64] = 0;
                return 1;
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    return 0;
}
