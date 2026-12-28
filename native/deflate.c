/* deflate.c - a real DEFLATE compressor, so PRISM's PNGs are small.

   This is a fixed-Huffman DEFLATE encoder with a hash-chain LZ77 matcher: the
   same class of compressor zlib uses at its lowest levels, in ~200 lines, with
   no library to link. It is used by png.c; there is also a stored-block writer
   there for the pathological case where compression makes things bigger.

   The output is an ordinary zlib stream (RFC 1950 wrapping RFC 1951), so any
   decoder reads it.
   =========================== */
#include "prism.h"

#include <stdlib.h>
#include <string.h>

#define WSIZE    32768       /* deflate window */
#define WMASK    (WSIZE - 1)
#define HBITS    15
#define HSIZE    (1 << HBITS)
#define MAXMATCH 258
#define MINMATCH 3
#define MAXCHAIN 128

typedef struct {
    unsigned char *out;
    size_t  cap, len;        /* bytes emitted */
    uint32_t bitbuf;         /* bits pending, LSB first */
    int      bitcnt;
    int      ok;
} BitOut;

static void bo_byte(BitOut *b, unsigned v)
{
    if (b->len >= b->cap) { b->ok = 0; return; }
    b->out[b->len++] = (unsigned char)v;
}

/* raw bits, least significant first: extra bits and block headers */
static void bo_bits(BitOut *b, unsigned value, int n)
{
    b->bitbuf |= (uint32_t)value << b->bitcnt;
    b->bitcnt += n;
    while (b->bitcnt >= 8) {
        bo_byte(b, b->bitbuf & 0xFF);
        b->bitbuf >>= 8;
        b->bitcnt -= 8;
    }
}

/* Huffman codes are stored most significant bit first, so reverse them */
static unsigned reverse_bits(unsigned code, int n)
{
    unsigned r = 0;
    int i;
    for (i = 0; i < n; i++) {
        r = (r << 1) | (code & 1);
        code >>= 1;
    }
    return r;
}

static void bo_code(BitOut *b, unsigned code, int n)
{
    bo_bits(b, reverse_bits(code, n), n);
}

/* the fixed literal/length code of RFC 1951 3.2.6 */
static void emit_lit(BitOut *b, unsigned lit)
{
    if (lit < 144) bo_code(b, 0x30 + lit, 8);
    else if (lit < 256) bo_code(b, 0x190 + (lit - 144), 9);
    else if (lit < 280) bo_code(b, lit - 256, 7);
    else bo_code(b, 0xC0 + (lit - 280), 8);
}

static const int len_base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const int len_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                  3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const int dist_base[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                                  193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
                                  6145, 8193, 12289, 16385, 24577};
static const int dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
                                   7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static void emit_match(BitOut *b, int len, int dist)
{
    int i;
    for (i = 28; i >= 0; i--)
        if (len >= len_base[i]) break;
    /* literal/length codes 256..279 are seven bits, 280..287 are eight */
    {
        unsigned lc = 257u + (unsigned)i;
        if (lc < 280) bo_code(b, lc - 256, 7);
        else bo_code(b, 0xC0 + (lc - 280), 8);
    }
    if (len_extra[i]) bo_bits(b, (unsigned)(len - len_base[i]), len_extra[i]);

    for (i = 29; i >= 0; i--)
        if (dist >= dist_base[i]) break;
    bo_code(b, (unsigned)i, 5);
    if (dist_extra[i]) bo_bits(b, (unsigned)(dist - dist_base[i]), dist_extra[i]);
}

static unsigned hash3(const unsigned char *p)
{
    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
    return (v * 2654435761u) >> (32 - HBITS);
}

/* ---------------------------------------------------------------- stored */
static size_t deflate_stored(const unsigned char *src, size_t n, unsigned char *dst)
{
    size_t o = 0, off = 0;
    dst[o++] = 0x78;
    dst[o++] = 0x01;
    while (off < n || (n == 0 && off == 0)) {
        size_t chunk = n - off;
        if (chunk > 65535) chunk = 65535;
        int final = (off + chunk >= n);
        dst[o++] = (unsigned char)(final ? 1 : 0);
        dst[o++] = (unsigned char)(chunk & 0xFF);
        dst[o++] = (unsigned char)(chunk >> 8);
        dst[o++] = (unsigned char)(~chunk & 0xFF);
        dst[o++] = (unsigned char)((~chunk >> 8) & 0xFF);
        if (chunk) memcpy(dst + o, src + off, chunk);
        o += chunk;
        off += chunk;
        if (n == 0) break;
    }
    return o;
}

/* ----------------------------------------------------------------- main */
static int deflate_fixed(const unsigned char *src, size_t n, unsigned char *dst, size_t cap,
                         size_t *out_len)
{
    BitOut b;
    b.out = dst;
    b.cap = cap;
    b.len = 0;
    b.bitbuf = 0;
    b.bitcnt = 0;
    b.ok = 1;

    bo_byte(&b, 0x78);          /* zlib: deflate, 32K window */
    bo_byte(&b, 0x01);
    bo_bits(&b, 1, 1);          /* BFINAL */
    bo_bits(&b, 1, 2);          /* BTYPE = fixed Huffman */

    int *head = (int *)malloc(sizeof(int) * HSIZE);
    int *prev = (int *)malloc(sizeof(int) * WSIZE);
    if (!head || !prev) {
        free(head);
        free(prev);
        return -1;
    }
    int i;
    for (i = 0; i < HSIZE; i++) head[i] = -1;
    for (i = 0; i < WSIZE; i++) prev[i] = -1;

    size_t pos = 0;
    while (pos < n && b.ok) {
        int best_len = 0, best_dist = 0;
        if (pos + MINMATCH <= n) {
            unsigned h = hash3(src + pos);
            int cand = head[h];
            int chain = MAXCHAIN;
            size_t maxlen = n - pos;
            if (maxlen > MAXMATCH) maxlen = MAXMATCH;
            while (cand >= 0 && chain-- > 0) {
                size_t dist = pos - (size_t)cand;
                if (dist == 0 || dist > WSIZE) break;
                const unsigned char *a = src + cand, *c = src + pos;
                size_t l = 0;
                while (l < maxlen && a[l] == c[l]) l++;
                if ((int)l > best_len) {
                    best_len = (int)l;
                    best_dist = (int)dist;
                    if (l >= maxlen) break;
                }
                cand = prev[cand & WMASK];
            }
            /* remember this position for later matches */
            prev[pos & WMASK] = head[h];
            head[h] = (int)pos;
        }
        if (best_len >= MINMATCH) {
            emit_match(&b, best_len, best_dist);
            /* insert the skipped positions so future matches can find them */
            size_t k;
            for (k = 1; k < (size_t)best_len && pos + k + MINMATCH <= n; k++) {
                unsigned h2 = hash3(src + pos + k);
                prev[(pos + k) & WMASK] = head[h2];
                head[h2] = (int)(pos + k);
            }
            pos += (size_t)best_len;
        } else {
            emit_lit(&b, src[pos]);
            pos++;
        }
    }
    emit_lit(&b, 256);                  /* end of block */
    if (b.bitcnt > 0) bo_byte(&b, b.bitbuf & 0xFF);   /* pad with zeroes */

    free(head);
    free(prev);
    if (!b.ok) return -1;

    /* adler32 of the uncompressed data */
    uint32_t a = 1, c = 0;
    for (i = 0; (size_t)i < n; i++) {
        a = (a + src[i]) % 65521u;
        c = (c + a) % 65521u;
    }
    uint32_t ad = (c << 16) | a;
    bo_byte(&b, (ad >> 24) & 0xFF);
    bo_byte(&b, (ad >> 16) & 0xFF);
    bo_byte(&b, (ad >> 8) & 0xFF);
    bo_byte(&b, ad & 0xFF);
    if (!b.ok) return -1;
    *out_len = b.len;
    return 0;
}

/* compresses src into a fresh buffer; returns NULL on failure */
unsigned char *deflate_all(const unsigned char *src, size_t n, size_t *out_len)
{
    size_t cap = (size_t)((double)n * 1.02) + 4096;
    unsigned char *dst = (unsigned char *)malloc(cap);
    if (!dst) return NULL;
    size_t len = 0;
    /* worst case for fixed Huffman is 9 bits per literal; fall back to stored
       when that would be bigger than the input */
    size_t stored = n + (n / 65535 + 1) * 5 + 6;
    if (cap < stored + 64) {
        unsigned char *bigger = (unsigned char *)realloc(dst, stored + 64);
        if (!bigger) { free(dst); return NULL; }
        dst = bigger;
        cap = stored + 64;
    }
    if (deflate_fixed(src, n, dst, cap, &len) != 0) {
        len = deflate_stored(src, n, dst);
    }
    if (len >= stored) {
        /* incompressible: stored blocks are smaller and always valid */
        len = deflate_stored(src, n, dst);
    }
    *out_len = len;
    return dst;
}
