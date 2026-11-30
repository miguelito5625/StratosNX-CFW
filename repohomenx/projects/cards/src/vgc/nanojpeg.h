/*
 * nanojpeg.h — Decodificador JPEG Baseline compacto en C puro (sin dependencias externas)
 * Basado en NanoJPEG v1.35 (Martin J. Fiedler, licencia KeyJ BSD-style) adaptado como header-only
 * para decodificar caratulas icon_*.dat (256x256 JPEG de Nintendo Switch Control NCA) y covers .jpg.
 */
#ifndef NANOJPEG_H
#define NANOJPEG_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    NJ_OK = 0,
    NJ_NOT_JPEG,
    NJ_UNSUPPORTED,
    NJ_OUT_OF_MEM,
    NJ_INTERNAL_ERR,
    NJ_SYNTAX_ERR,
    NJ_FINISHED = 100
} nj_result_t;

typedef struct {
    int cid;
    int ssx, ssy;
    int width, height;
    int stride;
    int qtsel;
    int actabsel, dctabsel;
    int dcpred;
    uint8_t *pixels;
} nj_component_t;

typedef struct {
    uint8_t bits, code;
} nj_vlc_code_t;

typedef struct {
    nj_result_t error;
    const uint8_t *pos;
    int size;
    int length;
    int width, height;
    int mbwidth, mbheight;
    int mbsizex, mbsizey;
    int ncomp;
    nj_component_t comp[3];
    int qtused, qtavail;
    uint8_t qtab[4][64];
    nj_vlc_code_t vlctab[4][65536];
    int buf, bufbits;
    int block[64];
    int rstinterval;
    uint8_t *rgb;
} nj_context_t;

static nj_context_t g_nj;

static const uint8_t njZZ[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15,
    23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

static inline uint8_t njClip(const int x) {
    return (x < 0) ? 0 : ((x > 0xFF) ? 0xFF : (uint8_t)x);
}

#define W1 2841
#define W2 2676
#define W3 2408
#define W5 1609
#define W6 1108
#define W7 565

static void njRowIDCT(int *blk) {
    int x0, x1, x2, x3, x4, x5, x6, x7, x8;
    if (!((x1 = blk[4] << 11) | (x2 = blk[6]) | (x3 = blk[2]) | (x4 = blk[1]) |
          (x5 = blk[7]) | (x6 = blk[5]) | (x7 = blk[3]))) {
        blk[0] = blk[1] = blk[2] = blk[3] = blk[4] = blk[5] = blk[6] = blk[7] = blk[0] << 3;
        return;
    }
    x0 = (blk[0] << 11) + 128;
    x8 = W7 * (x4 + x5);
    x4 = x8 + (W1 - W7) * x4;
    x5 = x8 - (W1 + W7) * x5;
    x8 = W3 * (x6 + x7);
    x6 = x8 - (W3 - W5) * x6;
    x7 = x8 - (W3 + W5) * x7;
    x8 = x0 + x1;
    x0 -= x1;
    x1 = W6 * (x3 + x2);
    x2 = x1 - (W2 + W6) * x2;
    x3 = x1 + (W2 - W6) * x3;
    x1 = x4 + x6;
    x4 -= x6;
    x6 = x5 + x7;
    x5 -= x7;
    x7 = x8 + x3;
    x8 -= x3;
    x3 = x0 + x2;
    x0 -= x2;
    x2 = (181 * (x4 + x5) + 128) >> 8;
    x4 = (181 * (x4 - x5) + 128) >> 8;
    blk[0] = (x7 + x1) >> 8;
    blk[1] = (x3 + x2) >> 8;
    blk[2] = (x0 + x4) >> 8;
    blk[3] = (x8 + x6) >> 8;
    blk[4] = (x8 - x6) >> 8;
    blk[5] = (x0 - x4) >> 8;
    blk[6] = (x3 - x2) >> 8;
    blk[7] = (x7 - x1) >> 8;
}

static void njColIDCT(const int *blk, uint8_t *out, int stride) {
    int x0, x1, x2, x3, x4, x5, x6, x7, x8;
    if (!((x1 = blk[8 * 4] << 8) | (x2 = blk[8 * 6]) | (x3 = blk[8 * 2]) | (x4 = blk[8 * 1]) |
          (x5 = blk[8 * 7]) | (x6 = blk[8 * 5]) | (x7 = blk[8 * 3]))) {
        x1 = njClip(((blk[0] + 32) >> 6) + 128);
        for (x0 = 8; x0; --x0) { *out = (uint8_t)x1; out += stride; }
        return;
    }
    x0 = (blk[0] << 8) + 8192;
    x8 = W7 * (x4 + x5) + 4;
    x4 = (x8 + (W1 - W7) * x4) >> 3;
    x5 = (x8 - (W1 + W7) * x5) >> 3;
    x8 = W3 * (x6 + x7) + 4;
    x6 = (x8 - (W3 - W5) * x6) >> 3;
    x7 = (x8 - (W3 + W5) * x7) >> 3;
    x8 = x0 + x1;
    x0 -= x1;
    x1 = W6 * (x3 + x2) + 4;
    x2 = (x1 - (W2 + W6) * x2) >> 3;
    x3 = (x1 + (W2 - W6) * x3) >> 3;
    x1 = x4 + x6;
    x4 -= x6;
    x6 = x5 + x7;
    x5 -= x7;
    x7 = x8 + x3;
    x8 -= x3;
    x3 = x0 + x2;
    x0 -= x2;
    x2 = (181 * (x4 + x5) + 128) >> 8;
    x4 = (181 * (x4 - x5) + 128) >> 8;
    *out = njClip(((x7 + x1) >> 14) + 128); out += stride;
    *out = njClip(((x3 + x2) >> 14) + 128); out += stride;
    *out = njClip(((x0 + x4) >> 14) + 128); out += stride;
    *out = njClip(((x8 + x6) >> 14) + 128); out += stride;
    *out = njClip(((x8 - x6) >> 14) + 128); out += stride;
    *out = njClip(((x0 - x4) >> 14) + 128); out += stride;
    *out = njClip(((x3 - x2) >> 14) + 128); out += stride;
    *out = njClip(((x7 - x1) >> 14) + 128);
}

#define njThrow(e) do { g_nj.error = e; return; } while (0)
#define njCheckError() do { if (g_nj.error) return; } while (0)

static int njShowBits(int bits) {
    uint8_t newbyte;
    if (!bits) return 0;
    while (g_nj.bufbits < bits) {
        if (g_nj.size <= 0) {
            g_nj.buf = (g_nj.buf << 8) | 0xFF;
            g_nj.bufbits += 8;
            continue;
        }
        newbyte = *g_nj.pos++;
        g_nj.size--;
        g_nj.bufbits += 8;
        g_nj.buf = (g_nj.buf << 8) | newbyte;
        if (newbyte == 0xFF) {
            if (g_nj.size) {
                uint8_t marker = *g_nj.pos++;
                g_nj.size--;
                switch (marker) {
                    case 0x00:
                    case 0xFF:
                        break;
                    case 0xD9:
                        g_nj.size = 0;
                        break;
                    default:
                        if ((marker & 0xF8) != 0xD0)
                            g_nj.error = NJ_SYNTAX_ERR;
                        else {
                            g_nj.buf = (g_nj.buf << 8) | marker;
                            g_nj.bufbits += 8;
                        }
                }
            } else {
                g_nj.error = NJ_SYNTAX_ERR;
            }
        }
    }
    return (g_nj.buf >> (g_nj.bufbits - bits)) & ((1 << bits) - 1);
}

static inline void njSkipBits(int bits) {
    if (g_nj.bufbits < bits) (void)njShowBits(bits);
    g_nj.bufbits -= bits;
}

static inline int njGetBits(int bits) {
    int res = njShowBits(bits);
    njSkipBits(bits);
    return res;
}

static inline void njByteAlign(void) {
    g_nj.bufbits &= ~7;
}

static void njSkip(int count) {
    g_nj.pos += count;
    g_nj.size -= count;
    g_nj.length -= count;
    if (g_nj.size < 0) g_nj.error = NJ_SYNTAX_ERR;
}

static inline uint16_t njDecode16(const uint8_t *pos) {
    return ((uint16_t)pos[0] << 8) | pos[1];
}

static void njDecodeLength(void) {
    if (g_nj.size < 2) njThrow(NJ_SYNTAX_ERR);
    g_nj.length = njDecode16(g_nj.pos);
    if (g_nj.length < 2 || g_nj.length > g_nj.size) njThrow(NJ_SYNTAX_ERR);
    njSkip(2);
}

static void njSkipMarker(void) {
    njDecodeLength();
    njSkip(g_nj.length);
}

static void njDecodeSOF(void) {
    int i, ssxmax = 0, ssymax = 0;
    nj_component_t *c;
    njDecodeLength();
    njCheckError();
    if (g_nj.length < 9) njThrow(NJ_SYNTAX_ERR);
    if (g_nj.pos[0] != 8) njThrow(NJ_UNSUPPORTED);
    g_nj.height = njDecode16(g_nj.pos + 1);
    g_nj.width = njDecode16(g_nj.pos + 3);
    if (!g_nj.width || !g_nj.height || g_nj.width > 2048 || g_nj.height > 2048) njThrow(NJ_UNSUPPORTED);
    g_nj.ncomp = g_nj.pos[5];
    njSkip(6);
    switch (g_nj.ncomp) {
        case 1:
        case 3:
            break;
        default:
            njThrow(NJ_UNSUPPORTED);
    }
    if (g_nj.length < (g_nj.ncomp * 3)) njThrow(NJ_SYNTAX_ERR);
    for (i = 0, c = g_nj.comp; i < g_nj.ncomp; ++i, ++c) {
        c->cid = g_nj.pos[0];
        if (!(c->ssx = g_nj.pos[1] >> 4)) njThrow(NJ_SYNTAX_ERR);
        if (c->ssx & (c->ssx - 1)) njThrow(NJ_UNSUPPORTED);
        if (!(c->ssy = g_nj.pos[1] & 15)) njThrow(NJ_SYNTAX_ERR);
        if (c->ssy & (c->ssy - 1)) njThrow(NJ_UNSUPPORTED);
        if ((c->qtsel = g_nj.pos[2]) & 0xFC) njThrow(NJ_SYNTAX_ERR);
        njSkip(3);
        g_nj.qtused |= 1 << c->qtsel;
        if (c->ssx > ssxmax) ssxmax = c->ssx;
        if (c->ssy > ssymax) ssymax = c->ssy;
    }
    if (g_nj.ncomp == 1) {
        c = g_nj.comp;
        c->ssx = c->ssy = ssxmax = ssymax = 1;
    }
    g_nj.mbsizex = ssxmax << 3;
    g_nj.mbsizey = ssymax << 3;
    g_nj.mbwidth = (g_nj.width + g_nj.mbsizex - 1) / g_nj.mbsizex;
    g_nj.mbheight = (g_nj.height + g_nj.mbsizey - 1) / g_nj.mbsizey;
    for (i = 0, c = g_nj.comp; i < g_nj.ncomp; ++i, ++c) {
        c->width = (g_nj.width * c->ssx + ssxmax - 1) / ssxmax;
        c->height = (g_nj.height * c->ssy + ssymax - 1) / ssymax;
        c->stride = g_nj.mbwidth * c->ssx << 3;
        if (((c->width < 3) && (c->ssx != ssxmax)) || ((c->height < 3) && (c->ssy != ssymax))) njThrow(NJ_UNSUPPORTED);
        if (!(c->pixels = (uint8_t *)malloc(c->stride * g_nj.mbheight * c->ssy << 3))) njThrow(NJ_OUT_OF_MEM);
    }
    if (g_nj.ncomp == 3) {
        g_nj.rgb = (uint8_t *)malloc(g_nj.width * g_nj.height * g_nj.ncomp);
        if (!g_nj.rgb) njThrow(NJ_OUT_OF_MEM);
    }
    njSkip(g_nj.length);
}

static void njDecodeDHT(void) {
    int codelen, currcnt, remain, spread, i, j;
    nj_vlc_code_t *vlc;
    static uint8_t counts[16];
    njDecodeLength();
    njCheckError();
    while (g_nj.length >= 17) {
        i = g_nj.pos[0];
        if (i & 0xEC) njThrow(NJ_SYNTAX_ERR);
        if (i & 0x02) njThrow(NJ_UNSUPPORTED);
        i = (i | (i >> 3)) & 3;
        for (codelen = 1; codelen <= 16; ++codelen)
            counts[codelen - 1] = g_nj.pos[codelen];
        njSkip(17);
        vlc = &g_nj.vlctab[i][0];
        remain = spread = 65536;
        for (codelen = 1; codelen <= 16; ++codelen) {
            spread >>= 1;
            currcnt = counts[codelen - 1];
            if (!currcnt) continue;
            if (g_nj.length < currcnt) njThrow(NJ_SYNTAX_ERR);
            remain -= currcnt << (16 - codelen);
            if (remain < 0) njThrow(NJ_SYNTAX_ERR);
            for (i = 0; i < currcnt; ++i) {
                uint8_t code = g_nj.pos[i];
                for (j = spread; j; --j) {
                    vlc->bits = (uint8_t)codelen;
                    vlc->code = code;
                    ++vlc;
                }
            }
            njSkip(currcnt);
        }
        while (remain--) {
            vlc->bits = 0;
            ++vlc;
        }
    }
    if (g_nj.length) njThrow(NJ_SYNTAX_ERR);
}

static void njDecodeDQT(void) {
    int i;
    uint8_t *t;
    njDecodeLength();
    njCheckError();
    while (g_nj.length >= 65) {
        i = g_nj.pos[0];
        if (i & 0xFC) njThrow(NJ_SYNTAX_ERR);
        g_nj.qtavail |= 1 << i;
        t = &g_nj.qtab[i][0];
        for (i = 0; i < 64; ++i)
            t[i] = g_nj.pos[i + 1];
        njSkip(65);
    }
    if (g_nj.length) njThrow(NJ_SYNTAX_ERR);
}

static void njDecodeDRI(void) {
    njDecodeLength();
    njCheckError();
    if (g_nj.length < 2) njThrow(NJ_SYNTAX_ERR);
    g_nj.rstinterval = njDecode16(g_nj.pos);
    njSkip(g_nj.length);
}

static int njGetVLC(nj_vlc_code_t *vlc, uint8_t *code) {
    int value = njShowBits(16);
    int bits = vlc[value].bits;
    if (!bits) { g_nj.error = NJ_SYNTAX_ERR; return 0; }
    njSkipBits(bits);
    value = vlc[value].code;
    if (code) *code = (uint8_t)value;
    bits = value & 15;
    if (!bits) return 0;
    value = njGetBits(bits);
    if (value < (1 << (bits - 1)))
        value += (int)(~0u << bits) + 1;
    return value;
}

static void njDecodeBlock(nj_component_t *c, uint8_t *out) {
    uint8_t code = 0;
    int value, coef = 0;
    memset(g_nj.block, 0, sizeof(g_nj.block));
    c->dcpred += njGetVLC(&g_nj.vlctab[c->dctabsel][0], NULL);
    njCheckError();
    g_nj.block[0] = (c->dcpred) * g_nj.qtab[c->qtsel][0];
    do {
        value = njGetVLC(&g_nj.vlctab[c->actabsel][0], &code);
        njCheckError();
        if (!code) break;
        if (!(code & 0x0F) && (code != 0xF0)) njThrow(NJ_SYNTAX_ERR);
        coef += (code >> 4) + 1;
        if (coef > 63) njThrow(NJ_SYNTAX_ERR);
        g_nj.block[(int)njZZ[coef]] = value * g_nj.qtab[c->qtsel][coef];
    } while (coef < 63);
    for (coef = 0; coef < 64; coef += 8)
        njRowIDCT(&g_nj.block[coef]);
    for (coef = 0; coef < 8; ++coef)
        njColIDCT(&g_nj.block[coef], &out[coef], c->stride);
}

static void njDecodeScan(void) {
    int i, mbx, mby, sbx, sby;
    int rstcount = g_nj.rstinterval, nextrst = 0;
    nj_component_t *c;
    njDecodeLength();
    njCheckError();
    if (g_nj.length < (4 + 2 * g_nj.ncomp)) njThrow(NJ_SYNTAX_ERR);
    if (g_nj.pos[0] != g_nj.ncomp) njThrow(NJ_UNSUPPORTED);
    njSkip(1);
    for (i = 0, c = g_nj.comp; i < g_nj.ncomp; ++i, ++c) {
        if (g_nj.pos[0] != c->cid) njThrow(NJ_SYNTAX_ERR);
        if (g_nj.pos[1] & 0xEE) njThrow(NJ_SYNTAX_ERR);
        c->dctabsel = g_nj.pos[1] >> 4;
        c->actabsel = (g_nj.pos[1] & 1) | 2;
        njSkip(2);
    }
    if (g_nj.pos[0] || (g_nj.pos[1] != 63) || g_nj.pos[2]) njThrow(NJ_UNSUPPORTED);
    njSkip(g_nj.length);
    for (mbx = mby = 0;;) {
        for (i = 0, c = g_nj.comp; i < g_nj.ncomp; ++i, ++c)
            for (sby = 0; sby < c->ssy; ++sby)
                for (sbx = 0; sbx < c->ssx; ++sbx) {
                    njDecodeBlock(c, &c->pixels[((mby * c->ssy + sby) * c->stride + mbx * c->ssx + sbx) << 3]);
                    njCheckError();
                }
        if (++mbx >= g_nj.mbwidth) {
            mbx = 0;
            if (++mby >= g_nj.mbheight) break;
        }
        if (g_nj.rstinterval && !(--rstcount)) {
            njByteAlign();
            i = njGetBits(16);
            if (((i & 0xFFF8) != 0xFFD0) || ((i & 7) != nextrst)) njThrow(NJ_SYNTAX_ERR);
            nextrst = (nextrst + 1) & 7;
            rstcount = g_nj.rstinterval;
            for (i = 0; i < 3; ++i)
                g_nj.comp[i].dcpred = 0;
        }
    }
    g_nj.error = NJ_FINISHED;
}

#define CF4A (-9)
#define CF4B (111)
#define CF4C (29)
#define CF4D (-3)
#define CF3A (28)
#define CF3B (109)
#define CF3C (-9)
#define CF3X (104)
#define CF3Y (27)
#define CF3Z (-3)
#define CF2A (139)
#define CF2B (-11)
#define CF(x) njClip(((x) + 64) >> 7)

static void njUpsampleH(nj_component_t *c) {
    const int xmax = c->width - 3;
    uint8_t *out, *lin, *lout;
    int x, y;
    out = (uint8_t *)malloc((c->width * c->height) << 1);
    if (!out) njThrow(NJ_OUT_OF_MEM);
    lin = c->pixels;
    lout = out;
    for (y = c->height; y; --y) {
        lout[0] = CF(CF2A * lin[0] + CF2B * lin[1]);
        lout[1] = CF(CF3X * lin[0] + CF3Y * lin[1] + CF3Z * lin[2]);
        lout[2] = CF(CF3A * lin[0] + CF3B * lin[1] + CF3C * lin[2]);
        for (x = 0; x < xmax; ++x) {
            lout[(x << 1) + 3] = CF(CF4A * lin[x] + CF4B * lin[x + 1] + CF4C * lin[x + 2] + CF4D * lin[x + 3]);
            lout[(x << 1) + 4] = CF(CF4D * lin[x] + CF4C * lin[x + 1] + CF4B * lin[x + 2] + CF4A * lin[x + 3]);
        }
        lin += c->stride;
        lout += c->width << 1;
        lout[-3] = CF(CF3A * lin[-1] + CF3B * lin[-2] + CF3C * lin[-3]);
        lout[-2] = CF(CF3X * lin[-1] + CF3Y * lin[-2] + CF3Z * lin[-3]);
        lout[-1] = CF(CF2A * lin[-1] + CF2B * lin[-2]);
    }
    c->width <<= 1;
    c->stride = c->width;
    free(c->pixels);
    c->pixels = out;
}

static void njUpsampleV(nj_component_t *c) {
    const int w = c->width, s1 = c->stride, s2 = s1 + s1;
    uint8_t *out, *cin, *cout;
    int x, y;
    out = (uint8_t *)malloc((c->width * c->height) << 1);
    if (!out) njThrow(NJ_OUT_OF_MEM);
    for (x = 0; x < w; ++x) {
        cin = &c->pixels[x];
        cout = &out[x];
        *cout = CF(CF2A * cin[0] + CF2B * cin[s1]); cout += w;
        *cout = CF(CF3X * cin[0] + CF3Y * cin[s1] + CF3Z * cin[s2]); cout += w;
        *cout = CF(CF3A * cin[0] + CF3B * cin[s1] + CF3C * cin[s2]); cout += w;
        cin += s1;
        for (y = c->height - 3; y; --y) {
            *cout = CF(CF4A * cin[-s1] + CF4B * cin[0] + CF4C * cin[s1] + CF4D * cin[s2]); cout += w;
            *cout = CF(CF4D * cin[-s1] + CF4C * cin[0] + CF4B * cin[s1] + CF4A * cin[s2]); cout += w;
            cin += s1;
        }
        cin += s1;
        *cout = CF(CF3A * cin[0] + CF3B * cin[-s1] + CF3C * cin[-s2]); cout += w;
        *cout = CF(CF3X * cin[0] + CF3Y * cin[-s1] + CF3Z * cin[-s2]); cout += w;
        *cout = CF(CF2A * cin[0] + CF2B * cin[-s1]);
    }
    c->height <<= 1;
    c->stride = c->width;
    free(c->pixels);
    c->pixels = out;
}

static void njConvert(void) {
    int i;
    nj_component_t *c;
    for (i = 0, c = g_nj.comp; i < g_nj.ncomp; ++i, ++c) {
        while ((c->width < g_nj.width) || (c->height < g_nj.height)) {
            if (c->width < g_nj.width) njUpsampleH(c);
            njCheckError();
            if (c->height < g_nj.height) njUpsampleV(c);
            njCheckError();
        }
        if ((c->width < g_nj.width) || (c->height < g_nj.height)) njThrow(NJ_INTERNAL_ERR);
    }
    if (g_nj.ncomp == 3) {
        int x, yy;
        uint8_t *prgb = g_nj.rgb;
        const uint8_t *py  = g_nj.comp[0].pixels;
        const uint8_t *pcb = g_nj.comp[1].pixels;
        const uint8_t *pcr = g_nj.comp[2].pixels;
        for (yy = g_nj.height; yy; --yy) {
            for (x = 0; x < g_nj.width; ++x) {
                int y = py[x] << 8;
                int cb = pcb[x] - 128;
                int cr = pcr[x] - 128;
                *prgb++ = njClip((y + 359 * cr + 128) >> 8);
                *prgb++ = njClip((y - 88 * cb - 183 * cr + 128) >> 8);
                *prgb++ = njClip((y + 454 * cb + 128) >> 8);
            }
            py += g_nj.comp[0].stride;
            pcb += g_nj.comp[1].stride;
            pcr += g_nj.comp[2].stride;
        }
    }
}

static void njDone(void) {
    int i;
    for (i = 0; i < 3; ++i)
        if (g_nj.comp[i].pixels) free(g_nj.comp[i].pixels);
    if (g_nj.rgb) free(g_nj.rgb);
    memset(&g_nj, 0, sizeof(g_nj));
}

static nj_result_t njDecode(const void *jpeg, const int size) {
    njDone();
    g_nj.pos = (const uint8_t *)jpeg;
    g_nj.size = size & 0x7FFFFFFF;
    if (g_nj.size < 2) return NJ_NOT_JPEG;
    if ((g_nj.pos[0] ^ 0xFF) | (g_nj.pos[1] ^ 0xD8)) return NJ_NOT_JPEG;
    njSkip(2);
    while (!g_nj.error) {
        if (g_nj.size < 2 || g_nj.pos[0] != 0xFF) return NJ_SYNTAX_ERR;
        while (g_nj.size > 0 && g_nj.pos[0] == 0xFF) njSkip(1);
        if (g_nj.size < 1) return NJ_SYNTAX_ERR;
        uint8_t marker = g_nj.pos[0];
        njSkip(1);
        switch (marker) {
            case 0xC0:
            case 0xC1: njDecodeSOF();  break;
            case 0xC4: njDecodeDHT();  break;
            case 0xDB: njDecodeDQT();  break;
            case 0xDD: njDecodeDRI();  break;
            case 0xDA: njDecodeScan(); break;
            case 0xFE: njSkipMarker(); break;
            case 0xD9: g_nj.error = NJ_FINISHED; break;
            default:
                if ((marker & 0xF0) == 0xE0)
                    njSkipMarker();
                else
                    return NJ_UNSUPPORTED;
        }
    }
    if (g_nj.error != NJ_FINISHED) return g_nj.error;
    g_nj.error = NJ_OK;
    njConvert();
    return g_nj.error;
}

static inline int njGetWidth(void)  { return g_nj.width; }
static inline int njGetHeight(void) { return g_nj.height; }
static inline int njIsColor(void)   { return (g_nj.ncomp != 1); }
static inline uint8_t* njGetImage(void) { return (g_nj.ncomp == 1) ? g_nj.comp[0].pixels : g_nj.rgb; }

#endif /* NANOJPEG_H */
