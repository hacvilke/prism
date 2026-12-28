/* png.c - PNG writer with no compression library: the zlib stream is produced
   by deflate.c, PRISM's own fixed-Huffman encoder. */
#include "prism.h"

#include <stdlib.h>
#include <string.h>

static uint32_t crc_table[256];
static int crc_ready = 0;

static void crc_init(void)
{
    uint32_t c;
    int n, k;
    for (n = 0; n < 256; n++) {
        c = (uint32_t)n;
        for (k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
    crc_ready = 1;
}


static void put32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

static int write_chunk(FILE *f, const char *tag, const unsigned char *data, size_t len)
{
    unsigned char hdr[8];
    put32(hdr, (uint32_t)len);
    memcpy(hdr + 4, tag, 4);
    if (fwrite(hdr, 1, 8, f) != 8) return -1;
    if (len && fwrite(data, 1, len, f) != len) return -1;
    unsigned char crcbuf[4];
    uint32_t c = 0xFFFFFFFFu;
    /* crc over tag + data */
    {
        size_t i;
        c = 0xFFFFFFFFu;
        for (i = 0; i < 4; i++) c = crc_table[(c ^ (unsigned char)tag[i]) & 0xFF] ^ (c >> 8);
        for (i = 0; i < len; i++) c = crc_table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
        c ^= 0xFFFFFFFFu;
    }
    put32(crcbuf, c);
    if (fwrite(crcbuf, 1, 4, f) != 4) return -1;
    return 0;
}

int png_write(const char *path, const unsigned char *rgb, int w, int h)
{
    if (!crc_ready) crc_init();
    FILE *f = fopen(path, "wb");
    if (!f) {
        /* the directory may not exist yet: out/ in a fresh checkout */
        ensure_parent_dir(path);
        f = fopen(path, "wb");
        if (!f) return -1;
    }

    static const unsigned char sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    fwrite(sig, 1, 8, f);

    unsigned char ihdr[13];
    put32(ihdr, (uint32_t)w);
    put32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8;   /* bit depth */
    ihdr[9] = 2;   /* truecolour */
    ihdr[10] = 0;
    ihdr[11] = 0;
    ihdr[12] = 0;
    write_chunk(f, "IHDR", ihdr, 13);

    size_t rawlen = (size_t)h * ((size_t)w * 3 + 1);
    unsigned char *raw = (unsigned char *)malloc(rawlen);
    int y;
    for (y = 0; y < h; y++) {
        raw[(size_t)y * ((size_t)w * 3 + 1)] = 0;
        memcpy(raw + (size_t)y * ((size_t)w * 3 + 1) + 1, rgb + (size_t)y * (size_t)w * 3,
               (size_t)w * 3);
    }

    size_t zlen = 0;
    unsigned char *z = deflate_all(raw, rawlen, &zlen);

    write_chunk(f, "IDAT", z, zlen);
    write_chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(raw);
    free(z);
    return 0;
}

int bmp_write(const char *path, const unsigned char *rgb, int w, int h)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int rowsize = (w * 3 + 3) & ~3;
    int datalen = rowsize * h;
    unsigned char hdr[54];
    memset(hdr, 0, sizeof hdr);
    hdr[0] = 'B'; hdr[1] = 'M';
    put32(hdr + 2, (uint32_t)(54 + datalen));
    put32(hdr + 10, 54);
    put32(hdr + 14, 40);
    put32(hdr + 18, (uint32_t)w);
    put32(hdr + 22, (uint32_t)h);
    hdr[26] = 1;
    hdr[28] = 24;
    put32(hdr + 34, (uint32_t)datalen);
    fwrite(hdr, 1, 54, f);
    unsigned char *row = (unsigned char *)calloc((size_t)rowsize, 1);
    int y, x;
    for (y = h - 1; y >= 0; y--) {
        for (x = 0; x < w; x++) {
            row[x * 3 + 0] = rgb[((size_t)y * w + x) * 3 + 2];
            row[x * 3 + 1] = rgb[((size_t)y * w + x) * 3 + 1];
            row[x * 3 + 2] = rgb[((size_t)y * w + x) * 3 + 0];
        }
        fwrite(row, 1, (size_t)rowsize, f);
    }
    free(row);
    fclose(f);
    return 0;
}
