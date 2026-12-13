#include "decomp.h"
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <stdio.h>

static uint32_t T32[8][256];
static uint64_t T64[256];
static volatile int crc_ready;

void crc_init(void) {
    if (crc_ready) return;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i; uint64_t d = i;
        for (int k = 0; k < 8; k++) {
            c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            d = (d & 1) ? 0xC96C5795D7870F42ull ^ (d >> 1) : d >> 1;
        }
        T32[0][i] = c; T64[i] = d;
    }
    for (int i = 0; i < 256; i++)
        for (int t = 1; t < 8; t++)
            T32[t][i] = (T32[t-1][i] >> 8) ^ T32[0][T32[t-1][i] & 0xFF];
    crc_ready = 1;
}

uint32_t crc32_update(uint32_t c, const void *pv, size_t n) {
    const uint8_t *p = pv;
    c = ~c;
    while (n && ((uintptr_t)p & 7)) { c = T32[0][(c ^ *p++) & 0xFF] ^ (c >> 8); n--; }
    while (n >= 8) {
        uint32_t a, b; memcpy(&a, p, 4); memcpy(&b, p + 4, 4);
        a ^= c;
        c = T32[7][a & 0xFF] ^ T32[6][(a >> 8) & 0xFF] ^ T32[5][(a >> 16) & 0xFF] ^ T32[4][a >> 24] ^
            T32[3][b & 0xFF] ^ T32[2][(b >> 8) & 0xFF] ^ T32[1][(b >> 16) & 0xFF] ^ T32[0][b >> 24];
        p += 8; n -= 8;
    }
    while (n--) c = T32[0][(c ^ *p++) & 0xFF] ^ (c >> 8);
    return ~c;
}

uint64_t crc64_update(uint64_t c, const void *pv, size_t n) {
    const uint8_t *p = pv;
    c = ~c;
    while (n--) c = T64[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return ~c;
}

#define FLUSHSZ (1u << 20)

typedef struct {
    uint16_t choice, choice2, low[16][8], mid[16][8], high[256];
} LenDec;

typedef struct {
    jmp_buf jb; int err; char *errmsg;
    DReader *r; volatile long *cancel; volatile uint64_t *consumed;
    uint8_t ib[1 << 16]; int ip, in; uint64_t left; uint64_t nread;
    uint8_t *w; uint64_t wsize, wmask, pos, flushed, hist, dictsz;
    DSink sink; void *sctx; uint32_t crc; uint64_t crc64; int want64; int nocrc;
    uint64_t bitbuf; int bitcnt, padbytes;
    uint16_t tlit[1 << 15], tdist[1 << 15], tcl[1 << 15];
    int lc, lp, pb, state; uint32_t range, code, rep[4];
    uint16_t isMatch[12 << 4], isRep[12], isRepG0[12], isRepG1[12], isRepG2[12], isRep0Long[12 << 4];
    uint16_t posSlot[4][64], posDec[1 + 114], align[16], lit[0x300 << 4];
    LenDec len, repLen;
} Ctx;

static void fail(Ctx *c, int code, const char *msg) {
    c->err = code;
    if (msg && c->errmsg) snprintf(c->errmsg, 256, "%s", msg);
    longjmp(c->jb, 1);
}

static void refill(Ctx *c) {
    if (c->cancel && *c->cancel) fail(c, DE_CANCEL, "cancelled");
    int64_t want = sizeof c->ib;
    if ((uint64_t)want > c->left) want = (int64_t)c->left;
    c->ip = 0; c->in = 0;
    if (want <= 0) return;
    int64_t n = c->r->read(c->r->ctx, c->ib, want);
    if (n < 0) fail(c, DE_ERR, "read error");
    c->in = (int)n; c->left -= (uint64_t)n;
    if (c->consumed) *c->consumed += (uint64_t)n;
}
static inline int getb(Ctx *c) {
    if (c->ip == c->in) { refill(c); if (!c->in) fail(c, DE_ERR, "unexpected end of compressed data"); }
    c->nread++;
    return c->ib[c->ip++];
}
static int getb_eof(Ctx *c) {
    if (c->ip == c->in) { refill(c); if (!c->in) return -1; }
    c->nread++;
    return c->ib[c->ip++];
}

static void out_flush(Ctx *c) {
    while (c->flushed < c->pos) {
        uint64_t off = c->flushed & c->wmask, n = c->pos - c->flushed;
        if (n > c->wsize - off) n = c->wsize - off;
        const uint8_t *p = c->w + off;
        if (!c->nocrc) c->crc = crc32_update(c->crc, p, n);
        if (c->want64) c->crc64 = crc64_update(c->crc64, p, n);
        if (c->sink(c->sctx, p, n)) fail(c, DE_SINK, NULL);
        c->flushed += n;
    }
}
static void out_init(Ctx *c, uint64_t dict) {
    uint64_t need = dict + 2 * FLUSHSZ, s = 1 << 21;
    while (s < need) s <<= 1;
    if (c->w && c->wsize >= s) return;
    out_flush(c);
    free(c->w);
    c->w = malloc(s);
    if (!c->w) fail(c, DE_ERR, "out of memory (dictionary too large)");
    c->wsize = s; c->wmask = s - 1;
}
static inline void putb(Ctx *c, uint8_t b) {
    c->w[c->pos & c->wmask] = b;
    if (++c->pos - c->flushed >= FLUSHSZ) out_flush(c);
}
static inline void copy_match(Ctx *c, uint64_t dist, unsigned len) {
    if (dist > c->pos - c->hist || dist > c->dictsz) fail(c, DE_ERR, "corrupt data (bad distance)");
    uint64_t m = c->wmask; uint8_t *w = c->w;
    while (len--) putb(c, w[(c->pos - dist) & m]);
}

static inline void needbits(Ctx *c, int n) {
    while (c->bitcnt < n) {
        int b = getb_eof(c);
        if (b < 0) { if (++c->padbytes > 8) fail(c, DE_ERR, "unexpected end of deflate data"); b = 0; }
        c->bitbuf |= (uint64_t)b << c->bitcnt;
        c->bitcnt += 8;
    }
}
static inline unsigned getbits(Ctx *c, int n) {
    if (!n) return 0;
    needbits(c, n);
    unsigned v = (unsigned)(c->bitbuf & ((1u << n) - 1));
    c->bitbuf >>= n; c->bitcnt -= n;
    return v;
}
static int nextbyte(Ctx *c) {
    if (c->bitcnt >= 8) {
        if (c->bitcnt / 8 <= c->padbytes) return -1;
        int v = (int)(c->bitbuf & 0xFF); c->bitbuf >>= 8; c->bitcnt -= 8; return v;
    }
    return c->padbytes ? -1 : getb_eof(c);
}
static int nextbyte_req(Ctx *c) { int b = nextbyte(c); if (b < 0) fail(c, DE_ERR, "unexpected end of data"); return b; }

static void build(uint16_t *t, const uint8_t *lens, int n) {
    int cnt[16] = {0}, next[16] = {0};
    for (int i = 0; i < n; i++) cnt[lens[i]]++;
    cnt[0] = 0;
    int code = 0;
    for (int b = 1; b < 16; b++) { code = (code + cnt[b - 1]) << 1; next[b] = code; }
    memset(t, 0, sizeof(uint16_t) << 15);
    for (int s = 0; s < n; s++) {
        int l = lens[s]; if (!l) continue;
        int cd = next[l]++, r = 0;
        for (int k = 0; k < l; k++) { r = (r << 1) | (cd & 1); cd >>= 1; }
        for (int i = r; i < (1 << 15); i += 1 << l) t[i] = (uint16_t)((s << 4) | l);
    }
}
static inline int hdec(Ctx *c, const uint16_t *t) {
    needbits(c, 15);
    unsigned e = t[c->bitbuf & 0x7FFF];
    int l = e & 15;
    if (!l) fail(c, DE_ERR, "corrupt deflate data");
    c->bitbuf >>= l; c->bitcnt -= l;
    return (int)(e >> 4);
}

static const uint16_t lbase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const uint8_t  lext[29]  = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const uint16_t dbase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const uint8_t  dext[30]  = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

static void inflate_stream(Ctx *c) {
    c->bitbuf = 0; c->bitcnt = 0; c->padbytes = 0;
    c->hist = c->pos; c->dictsz = 32768;
    int final;
    do {
        final = (int)getbits(c, 1);
        int type = (int)getbits(c, 2);
        if (type == 0) {
            getbits(c, c->bitcnt & 7);
            unsigned len = (unsigned)nextbyte_req(c); len |= (unsigned)nextbyte_req(c) << 8;
            unsigned nl = (unsigned)nextbyte_req(c); nl |= (unsigned)nextbyte_req(c) << 8;
            if ((len ^ 0xFFFF) != nl) fail(c, DE_ERR, "corrupt stored block");
            while (len && c->bitcnt) { putb(c, (uint8_t)nextbyte_req(c)); len--; }
            while (len--) putb(c, (uint8_t)getb(c));
        } else if (type == 1 || type == 2) {
            uint8_t lens[320];
            int hlit, hdist;
            if (type == 1) {
                hlit = 288; hdist = 30;
                for (int i = 0; i < 144; i++) lens[i] = 8;
                for (int i = 144; i < 256; i++) lens[i] = 9;
                for (int i = 256; i < 280; i++) lens[i] = 7;
                for (int i = 280; i < 288; i++) lens[i] = 8;
                for (int i = 0; i < 30; i++) lens[288 + i] = 5;
            } else {
                static const uint8_t ord[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
                hlit = (int)getbits(c, 5) + 257; hdist = (int)getbits(c, 5) + 1;
                int hclen = (int)getbits(c, 4) + 4;
                uint8_t cl[19] = {0};
                for (int i = 0; i < hclen; i++) cl[ord[i]] = (uint8_t)getbits(c, 3);
                build(c->tcl, cl, 19);
                int i = 0, tot = hlit + hdist;
                while (i < tot) {
                    int s = hdec(c, c->tcl);
                    if (s < 16) lens[i++] = (uint8_t)s;
                    else {
                        int r, v = 0;
                        if (s == 16) { if (!i) fail(c, DE_ERR, "corrupt deflate header"); v = lens[i - 1]; r = 3 + (int)getbits(c, 2); }
                        else if (s == 17) r = 3 + (int)getbits(c, 3);
                        else r = 11 + (int)getbits(c, 7);
                        if (i + r > tot) fail(c, DE_ERR, "corrupt deflate header");
                        while (r--) lens[i++] = (uint8_t)v;
                    }
                }
                if (!lens[256]) fail(c, DE_ERR, "corrupt deflate header");
            }
            build(c->tlit, lens, hlit);
            build(c->tdist, lens + hlit, hdist);
            for (;;) {
                int s = hdec(c, c->tlit);
                if (s < 256) putb(c, (uint8_t)s);
                else if (s == 256) break;
                else {
                    s -= 257; if (s >= 29) fail(c, DE_ERR, "corrupt deflate data");
                    unsigned len = lbase[s] + getbits(c, lext[s]);
                    int d = hdec(c, c->tdist); if (d >= 30) fail(c, DE_ERR, "corrupt deflate data");
                    copy_match(c, dbase[d] + getbits(c, dext[d]), len);
                }
            }
        } else fail(c, DE_ERR, "corrupt deflate block type");
    } while (!final);
    getbits(c, c->bitcnt & 7);
}

static void gzip_run(Ctx *c) {
    int first = 1;
    for (;;) {
        int b0 = first ? getb(c) : nextbyte(c);
        if (b0 < 0 || b0 == 0) break;
        int b1 = first ? getb(c) : nextbyte_req(c);
        if (b0 != 0x1F || b1 != 0x8B) { if (first) fail(c, DE_ERR, "not a gzip file"); break; }
        int (*nb)(Ctx *) = first ? getb : nextbyte_req;
        if (nb(c) != 8) fail(c, DE_ERR, "unsupported gzip method");
        int fl = nb(c);
        for (int i = 0; i < 6; i++) nb(c);
        if (fl & 4) { int x = nb(c); x |= nb(c) << 8; while (x--) nb(c); }
        if (fl & 8) while (nb(c)) {}
        if (fl & 16) while (nb(c)) {}
        if (fl & 2) { nb(c); nb(c); }
        out_flush(c); c->crc = 0;
        uint64_t start = c->pos;
        inflate_stream(c);
        out_flush(c);
        uint32_t crc = 0, isz = 0;
        for (int i = 0; i < 4; i++) crc |= (uint32_t)nextbyte_req(c) << (8 * i);
        for (int i = 0; i < 4; i++) isz |= (uint32_t)nextbyte_req(c) << (8 * i);
        if (crc != c->crc) fail(c, DE_ERR, "gzip CRC mismatch: file is damaged");
        if (isz != (uint32_t)(c->pos - start)) fail(c, DE_ERR, "gzip size mismatch: file is damaged");
        first = 0;
    }
}

static void lz_reset(Ctx *c) {
    uint16_t *a; size_t n;
#define R(x) do { a = (uint16_t *)(x); n = sizeof(x) / 2; while (n--) *a++ = 1024; } while (0)
    R(c->isMatch); R(c->isRep); R(c->isRepG0); R(c->isRepG1); R(c->isRepG2); R(c->isRep0Long);
    R(c->posSlot); R(c->posDec); R(c->align); R(c->lit);
    R(c->len.low); R(c->len.mid); R(c->len.high); R(c->repLen.low); R(c->repLen.mid); R(c->repLen.high);
#undef R
    c->len.choice = c->len.choice2 = c->repLen.choice = c->repLen.choice2 = 1024;
    c->state = 0; c->rep[0] = c->rep[1] = c->rep[2] = c->rep[3] = 0;
}
static inline int rbit(Ctx *c, uint16_t *p) {
    uint32_t bound = (c->range >> 11) * *p; int b;
    if (c->code < bound) { c->range = bound; *p += (2048 - *p) >> 5; b = 0; }
    else { c->range -= bound; c->code -= bound; *p -= *p >> 5; b = 1; }
    if (c->range < (1u << 24)) { c->range <<= 8; c->code = (c->code << 8) | (uint32_t)getb(c); }
    return b;
}
static inline unsigned rtree(Ctx *c, uint16_t *p, int bits) {
    unsigned m = 1;
    for (int i = 0; i < bits; i++) m = (m << 1) | (unsigned)rbit(c, p + m);
    return m - (1u << bits);
}
static inline unsigned rtree_rev(Ctx *c, uint16_t *p, int bits) {
    unsigned m = 1, s = 0;
    for (int i = 0; i < bits; i++) { unsigned b = (unsigned)rbit(c, p + m); m = (m << 1) | b; s |= b << i; }
    return s;
}
static inline unsigned rdirect(Ctx *c, int bits) {
    unsigned r = 0;
    while (bits--) {
        c->range >>= 1; c->code -= c->range;
        uint32_t t = 0 - (c->code >> 31);
        c->code += c->range & t;
        r = (r << 1) + (t + 1);
        if (c->range < (1u << 24)) { c->range <<= 8; c->code = (c->code << 8) | (uint32_t)getb(c); }
    }
    return r;
}
static unsigned lendec(Ctx *c, LenDec *d, unsigned ps) {
    if (!rbit(c, &d->choice)) return rtree(c, d->low[ps], 3);
    if (!rbit(c, &d->choice2)) return 8 + rtree(c, d->mid[ps], 3);
    return 16 + rtree(c, d->high, 8);
}

static void lzma_chunk(Ctx *c, uint64_t target) {
    uint32_t pbm = (1u << c->pb) - 1, lpm = (1u << c->lp) - 1;
    while (c->pos < target) {
        uint64_t rel = c->pos - c->hist;
        unsigned ps = (unsigned)rel & pbm;
        int st = c->state;
        if (!rbit(c, &c->isMatch[(st << 4) + ps])) {
            unsigned prev = rel ? c->w[(c->pos - 1) & c->wmask] : 0;
            uint16_t *p = c->lit + 0x300 * ((((unsigned)rel & lpm) << c->lc) + (prev >> (8 - c->lc)));
            unsigned s = 1;
            if (st >= 7) {
                if ((uint64_t)c->rep[0] + 1 > rel) fail(c, DE_ERR, "corrupt LZMA data");
                unsigned mb = c->w[(c->pos - c->rep[0] - 1) & c->wmask];
                do {
                    unsigned bit = (mb >> 7) & 1; mb <<= 1;
                    unsigned b = (unsigned)rbit(c, p + ((1 + bit) << 8) + s);
                    s = (s << 1) | b;
                    if (bit != b) break;
                } while (s < 0x100);
            }
            while (s < 0x100) s = (s << 1) | (unsigned)rbit(c, p + s);
            putb(c, (uint8_t)s);
            c->state = st < 4 ? 0 : st < 10 ? st - 3 : st - 6;
            continue;
        }
        unsigned len;
        if (!rbit(c, &c->isRep[st])) {
            c->rep[3] = c->rep[2]; c->rep[2] = c->rep[1]; c->rep[1] = c->rep[0];
            len = lendec(c, &c->len, ps);
            c->state = st < 7 ? 7 : 10;
            unsigned ls = len < 3 ? len : 3;
            unsigned slot = rtree(c, c->posSlot[ls], 6);
            uint32_t dist;
            if (slot < 4) dist = slot;
            else {
                int nd = (int)(slot >> 1) - 1;
                dist = (2 | (slot & 1)) << nd;
                if (slot < 14) dist += rtree_rev(c, c->posDec + dist - slot, nd);
                else { dist += rdirect(c, nd - 4) << 4; dist += rtree_rev(c, c->align, 4); }
            }
            if (dist == 0xFFFFFFFFu) fail(c, DE_ERR, "unexpected LZMA end marker");
            c->rep[0] = dist;
        } else {
            if (!rel) fail(c, DE_ERR, "corrupt LZMA data");
            if (!rbit(c, &c->isRepG0[st])) {
                if (!rbit(c, &c->isRep0Long[(st << 4) + ps])) {
                    c->state = st < 7 ? 9 : 11;
                    copy_match(c, (uint64_t)c->rep[0] + 1, 1);
                    continue;
                }
            } else {
                uint32_t d;
                if (!rbit(c, &c->isRepG1[st])) d = c->rep[1];
                else {
                    if (!rbit(c, &c->isRepG2[st])) d = c->rep[2];
                    else { d = c->rep[3]; c->rep[3] = c->rep[2]; }
                    c->rep[2] = c->rep[1];
                }
                c->rep[1] = c->rep[0]; c->rep[0] = d;
            }
            len = lendec(c, &c->repLen, ps);
            c->state = st < 7 ? 8 : 11;
        }
        len += 2;
        if (c->pos + len > target) fail(c, DE_ERR, "corrupt LZMA data (overrun)");
        copy_match(c, (uint64_t)c->rep[0] + 1, len);
    }
}

static void lzma2_run(Ctx *c) {
    int needDict = 1, needProps = 1;
    for (;;) {
        int ctl = getb(c);
        if (ctl == 0) break;
        if (ctl == 1 || ctl == 2) {
            if (ctl == 1) { c->hist = c->pos; needDict = 0; } else if (needDict) fail(c, DE_ERR, "corrupt LZMA2 data");
            unsigned n = ((unsigned)getb(c) << 8) + (unsigned)getb(c) + 1;
            while (n--) putb(c, (uint8_t)getb(c));
            continue;
        }
        if (ctl < 0x80) fail(c, DE_ERR, "corrupt LZMA2 control byte");
        uint32_t U = ((uint32_t)(ctl & 0x1F) << 16) + ((uint32_t)getb(c) << 8); U += (uint32_t)getb(c) + 1;
        uint32_t P = ((uint32_t)getb(c) << 8); P += (uint32_t)getb(c) + 1;
        int reset = (ctl >> 5) & 3;
        if (reset == 3) { c->hist = c->pos; needDict = 0; } else if (needDict) fail(c, DE_ERR, "corrupt LZMA2 data");
        if (reset >= 2) {
            int pr = getb(c);
            if (pr >= 225) fail(c, DE_ERR, "bad LZMA properties");
            c->lc = pr % 9; pr /= 9; c->lp = pr % 5; c->pb = pr / 5;
            if (c->lc + c->lp > 4) fail(c, DE_ERR, "bad LZMA properties");
            needProps = 0;
        } else if (needProps) fail(c, DE_ERR, "corrupt LZMA2 data");
        if (reset >= 1) lz_reset(c);
        uint64_t start = c->nread;
        c->range = 0xFFFFFFFFu; c->code = 0;
        if (getb(c) != 0) fail(c, DE_ERR, "corrupt LZMA data");
        for (int i = 0; i < 4; i++) c->code = (c->code << 8) | (uint32_t)getb(c);
        lzma_chunk(c, c->pos + U);
        uint64_t used = c->nread - start;
        if (used > P) fail(c, DE_ERR, "corrupt LZMA2 chunk");
        while (used++ < P) getb(c);
    }
}

static uint64_t vli(const uint8_t *b, int *i, int lim) {
    uint64_t v = 0;
    for (int k = 0; k < 9 && *i < lim; k++) {
        uint8_t x = b[(*i)++];
        v |= (uint64_t)(x & 0x7F) << (7 * k);
        if (!(x & 0x80)) return v;
    }
    return ~0ull;
}
static uint64_t vli_s(Ctx *c, uint64_t *cnt) {
    uint64_t v = 0;
    for (int k = 0; k < 9; k++) {
        int x = getb(c); (*cnt)++;
        v |= (uint64_t)(x & 0x7F) << (7 * k);
        if (!(x & 0x80)) return v;
    }
    fail(c, DE_ERR, "corrupt xz index"); return 0;
}

static void xz_run(Ctx *c) {
    static const uint8_t magic[6] = {0xFD, '7', 'z', 'X', 'Z', 0};
    int firstStream = 1;
    for (;;) {
        uint8_t h[12];
        if (firstStream) { for (int i = 0; i < 12; i++) h[i] = (uint8_t)getb(c); }
        else {
            int b;
            do { b = getb_eof(c); } while (b == 0);
            if (b < 0) return;
            h[0] = (uint8_t)b;
            for (int i = 1; i < 12; i++) h[i] = (uint8_t)getb(c);
        }
        if (memcmp(h, magic, 6)) { if (firstStream) fail(c, DE_ERR, "not an xz file"); return; }
        if (crc32_update(0, h + 6, 2) != (uint32_t)(h[8] | h[9] << 8 | h[10] << 16 | (uint32_t)h[11] << 24))
            fail(c, DE_ERR, "xz header CRC mismatch");
        int check = h[7] & 0x0F;
        int csize = check == 0 ? 0 : 4 << ((check - 1) / 3);
        firstStream = 0;
        for (;;) {
            int hs = getb(c);
            if (hs == 0) {
                uint64_t cnt = 1;
                uint64_t nrec = vli_s(c, &cnt);
                for (uint64_t i = 0; i < nrec; i++) { vli_s(c, &cnt); vli_s(c, &cnt); }
                while (cnt & 3) { getb(c); cnt++; }
                for (int i = 0; i < 4 + 12; i++) getb(c);
                break;
            }
            int hlen = (hs + 1) * 4;
            uint8_t bh[1024]; bh[0] = (uint8_t)hs;
            for (int i = 1; i < hlen; i++) bh[i] = (uint8_t)getb(c);
            if (crc32_update(0, bh, hlen - 4) != (uint32_t)(bh[hlen-4] | bh[hlen-3] << 8 | bh[hlen-2] << 16 | (uint32_t)bh[hlen-1] << 24))
                fail(c, DE_ERR, "xz block header CRC mismatch");
            int flags = bh[1], nf = (flags & 3) + 1, i = 2;
            if (flags & 0x40) vli(bh, &i, hlen - 4);
            if (flags & 0x80) vli(bh, &i, hlen - 4);
            uint32_t dict = 0; int lz2 = 0;
            for (int f = 0; f < nf; f++) {
                uint64_t id = vli(bh, &i, hlen - 4), ps = vli(bh, &i, hlen - 4);
                if (ps > (uint64_t)(hlen - 4 - i)) fail(c, DE_ERR, "corrupt xz block header");
                if (id == 0x21 && ps == 1) {
                    int b = bh[i] & 0x3F;
                    if (b > 40) fail(c, DE_ERR, "bad xz dictionary size");
                    dict = b == 40 ? 0xFFFFFFFFu : (2u | (b & 1)) << (b / 2 + 11);
                    lz2 = 1;
                } else fail(c, DE_ERR, "unsupported xz filter (only LZMA2 is supported)");
                i += (int)ps;
            }
            if (!lz2) fail(c, DE_ERR, "xz block without LZMA2");
            if (dict > (1u << 30)) fail(c, DE_ERR, "xz dictionary too large");
            out_flush(c);
            out_init(c, dict);
            c->dictsz = dict;
            c->crc = 0; c->crc64 = 0; c->want64 = check == 4;
            uint64_t start = c->nread;
            lzma2_run(c);
            out_flush(c);
            uint64_t used = (uint64_t)hlen + (c->nread - start);
            while (used & 3) { if (getb(c)) fail(c, DE_ERR, "corrupt xz block padding"); used++; }
            uint8_t ck[64];
            for (int k = 0; k < csize; k++) ck[k] = (uint8_t)getb(c);
            if (check == 1) {
                uint32_t v = ck[0] | ck[1] << 8 | ck[2] << 16 | (uint32_t)ck[3] << 24;
                if (v != c->crc) fail(c, DE_ERR, "xz CRC32 mismatch: file is damaged");
            } else if (check == 4) {
                uint64_t v = 0; for (int k = 0; k < 8; k++) v |= (uint64_t)ck[k] << (8 * k);
                if (v != c->crc64) fail(c, DE_ERR, "xz CRC64 mismatch: file is damaged");
            }
            c->want64 = 0;
        }
    }
}

static int rd_at(DReader *r, uint64_t off, void *buf, int64_t n) {
    if (r->seek(r->ctx, off)) return -1;
    uint8_t *p = buf; int64_t got = 0;
    while (got < n) { int64_t k = r->read(r->ctx, p + got, n - got); if (k <= 0) break; got += k; }
    return (int)got;
}
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }

static int is_image_name(const char *n) {
    const char *e = strrchr(n, '.'); if (!e) return 0;
    static const char *ext[] = {".img", ".iso", ".bin", ".raw", ".dd", ".wic", ".sdcard", ".hddimg", ".vhd", 0};
    for (int i = 0; ext[i]; i++) {
        const char *a = e, *b = ext[i];
        while (*a && *b && (*a | 32) == *b) { a++; b++; }
        if (!*a && !*b) return 1;
    }
    return 0;
}

static int probe_zip(DReader *r, uint64_t fs, ImgInfo *o, char *err) {
    uint8_t tail[66000];
    uint64_t tl = fs < sizeof tail ? fs : sizeof tail;
    if (rd_at(r, fs - tl, tail, (int64_t)tl) != (int)tl) { strcpy(err, "read error"); return DE_ERR; }
    int e = -1;
    for (int i = (int)tl - 22; i >= 0; i--) if (le32(tail + i) == 0x06054b50) { e = i; break; }
    if (e < 0) { strcpy(err, "zip: central directory not found"); return DE_ERR; }
    uint64_t cdoff = le32(tail + e + 16), cdsz = le32(tail + e + 12), nent = le16(tail + e + 10);
    if (e >= 20 && le32(tail + e - 20) == 0x07064b50) {
        uint8_t z[56]; uint64_t zo = le64(tail + e - 20 + 8);
        if (rd_at(r, zo, z, 56) == 56 && le32(z) == 0x06064b50) { nent = le64(z + 32); cdsz = le64(z + 40); cdoff = le64(z + 48); }
    }
    if (cdsz > (64u << 20)) { strcpy(err, "zip: directory too large"); return DE_ERR; }
    uint8_t *cd = malloc(cdsz + 1);
    if (!cd || rd_at(r, cdoff, cd, (int64_t)cdsz) != (int)cdsz) { free(cd); strcpy(err, "zip: read error"); return DE_ERR; }
    int best = -1, bestImg = 0; uint64_t bestSz = 0, bestCs = 0, bestLo = 0; uint32_t bestCrc = 0; int bestM = 0;
    char bestName[260] = "";
    uint64_t p = 0;
    for (uint64_t k = 0; k < nent && p + 46 <= cdsz; k++) {
        if (le32(cd + p) != 0x02014b50) break;
        int m = le16(cd + p + 10); uint32_t crc = le32(cd + p + 16);
        uint64_t cs = le32(cd + p + 20), us = le32(cd + p + 24);
        int nl = le16(cd + p + 28), xl = le16(cd + p + 30), cl = le16(cd + p + 32);
        uint64_t lo = le32(cd + p + 42);
        if (p + 46 + (uint64_t)nl + xl + cl > cdsz) break;
        const uint8_t *x = cd + p + 46 + nl, *xe = x + xl;
        while (x + 4 <= xe) {
            int id = le16(x), sz = le16(x + 2); const uint8_t *q = x + 4;
            if (x + 4 + sz > xe) break;
            if (id == 1) {
                if (us == 0xFFFFFFFF && q + 8 <= x + 4 + sz) { us = le64(q); q += 8; }
                if (cs == 0xFFFFFFFF && q + 8 <= x + 4 + sz) { cs = le64(q); q += 8; }
                if (lo == 0xFFFFFFFF && q + 8 <= x + 4 + sz) { lo = le64(q); q += 8; }
            }
            x += 4 + sz;
        }
        char name[260]; int n = nl < 259 ? nl : 259; memcpy(name, cd + p + 46, n); name[n] = 0;
        int isdir = n && name[n - 1] == '/';
        int img = is_image_name(name);
        if (!isdir && (m == 0 || m == 8) && ((img && !bestImg) || (img == bestImg && us > bestSz))) {
            best = (int)k; bestImg = img; bestSz = us; bestCs = cs; bestLo = lo; bestCrc = crc; bestM = m;
            strcpy(bestName, name);
        }
        p += 46 + nl + xl + cl;
    }
    free(cd);
    if (best < 0) { strcpy(err, "zip: no suitable file inside"); return DE_ERR; }
    uint8_t lh[30];
    if (rd_at(r, bestLo, lh, 30) != 30 || le32(lh) != 0x04034b50) { strcpy(err, "zip: bad local header"); return DE_ERR; }
    o->dataOff = bestLo + 30 + le16(lh + 26) + le16(lh + 28);
    o->packSize = bestCs; o->outSize = bestSz; o->outExact = 1; o->zipMethod = bestM; o->zipCrc = bestCrc;
    strcpy(o->zipName, bestName);
    return DE_OK;
}

static int probe_xz(DReader *r, uint64_t fs, ImgInfo *o) {
    uint64_t end = fs, total = 0;
    while (end >= 24) {
        uint8_t f[12];
        if (rd_at(r, end - 12, f, 12) != 12) return 0;
        if (!f[10] && !f[11] && !f[8] && !f[9]) { end -= 4; continue; }
        if (f[10] != 'Y' || f[11] != 'Z') return 0;
        uint64_t isz = ((uint64_t)le32(f + 4) + 1) * 4;
        if (isz > (16u << 20) || isz + 12 > end) return 0;
        uint8_t *ix = malloc(isz);
        if (!ix || rd_at(r, end - 12 - isz, ix, (int64_t)isz) != (int)isz || ix[0]) { free(ix); return 0; }
        int i = 1, lim = (int)isz - 4;
        uint64_t n = vli(ix, &i, lim), packed = 0;
        for (uint64_t k = 0; k < n; k++) {
            uint64_t up = vli(ix, &i, lim), us = vli(ix, &i, lim);
            packed += (up + 3) & ~3ull; total += us;
        }
        free(ix);
        uint64_t sstart = end - 12 - isz - packed - 12;
        if (sstart > end) return 0;
        end = sstart;
        if (end == 0) { o->outSize = total; o->outExact = 1; return 1; }
    }
    return 0;
}

int img_probe(DReader *r, uint64_t fs, ImgInfo *o, char *err) {
    crc_init();
    memset(o, 0, sizeof *o);
    o->fileSize = fs; o->outSize = fs; o->outExact = 1; o->kind = IMG_RAW;
    uint8_t h[16] = {0};
    int n = rd_at(r, 0, h, 16);
    if (n < 0) { strcpy(err, "read error"); return DE_ERR; }
    if (n >= 3 && h[0] == 0x1F && h[1] == 0x8B && h[2] == 8) {
        o->kind = IMG_GZ; o->outExact = 0;
        uint8_t t[4];
        if (fs >= 18 && rd_at(r, fs - 4, t, 4) == 4) {
            uint64_t s = le32(t);
            while (s < fs) s += 1ull << 32;
            o->outSize = s;
        }
    } else if (n >= 6 && !memcmp(h, "\xFD" "7zXZ\0", 6)) {
        o->kind = IMG_XZ; o->outExact = 0; o->outSize = fs * 3;
        probe_xz(r, fs, o);
    } else if (n >= 4 && le32(h) == 0x04034b50) {
        o->kind = IMG_ZIP;
        int e = probe_zip(r, fs, o, err);
        if (e) return e;
    }
    return DE_OK;
}

int img_decode(DReader *r, const ImgInfo *ii, DSink sink, void *sctx,
               volatile long *cancel, volatile uint64_t *consumed, char *err) {
    crc_init();
    if (ii->kind == IMG_RAW) {
        if (r->seek(r->ctx, 0)) { strcpy(err, "seek error"); return DE_ERR; }
        size_t bs = 1 << 20; uint8_t *b = malloc(bs);
        if (!b) { strcpy(err, "out of memory"); return DE_ERR; }
        int rc = DE_OK;
        for (;;) {
            if (cancel && *cancel) { rc = DE_CANCEL; break; }
            int64_t k = r->read(r->ctx, b, (int64_t)bs);
            if (k < 0) { strcpy(err, "read error"); rc = DE_ERR; break; }
            if (k == 0) break;
            if (consumed) *consumed += (uint64_t)k;
            if (sink(sctx, b, (size_t)k)) { rc = DE_SINK; break; }
        }
        free(b);
        return rc;
    }
    Ctx *c = calloc(1, sizeof *c);
    if (!c) { strcpy(err, "out of memory"); return DE_ERR; }
    c->r = r; c->cancel = cancel; c->consumed = consumed; c->errmsg = err;
    c->sink = sink; c->sctx = sctx; c->left = ~0ull;
    int rc = DE_OK;
    if (setjmp(c->jb)) { rc = c->err; goto done; }
    out_init(c, 32768);
    if (ii->kind == IMG_GZ) {
        if (r->seek(r->ctx, 0)) fail(c, DE_ERR, "seek error");
        gzip_run(c);
    } else if (ii->kind == IMG_XZ) {
        if (r->seek(r->ctx, 0)) fail(c, DE_ERR, "seek error");
        xz_run(c);
    } else {
        if (r->seek(r->ctx, ii->dataOff)) fail(c, DE_ERR, "seek error");
        c->left = ii->packSize; c->crc = 0;
        if (ii->zipMethod == 8) inflate_stream(c);
        else { uint64_t n = ii->packSize; c->dictsz = 1; c->hist = 0; while (n--) putb(c, (uint8_t)getb(c)); }
        out_flush(c);
        if (c->crc != ii->zipCrc) fail(c, DE_ERR, "zip CRC mismatch: file is damaged");
    }
    out_flush(c);
done:
    free(c->w);
    free(c);
    return rc;
}
