#include "gfx.h"
#include <string.h>
#include <stdlib.h>

Canvas G;

void g_init(uint32_t *px, int w, int h) {
    G.px = px; G.w = w; G.h = h; G.a = 256; G.ox = G.oy = 0;
    g_noclip();
}
void g_noclip(void) { G.cx0 = 0; G.cy0 = 0; G.cx1 = G.w; G.cy1 = G.h; }
void g_clip(int x, int y, int w, int h) {
    x += G.ox; y += G.oy;
    if (x > G.cx0) G.cx0 = x;
    if (y > G.cy0) G.cy0 = y;
    if (x + w < G.cx1) G.cx1 = x + w;
    if (y + h < G.cy1) G.cy1 = y + h;
}

static inline void put(int x, int y, uint32_t c) {
    uint32_t *p = &G.px[y * G.w + x];
    *p = G.a >= 256 ? c : mixc(*p, c, G.a);
}
void g_px(int x, int y, uint32_t c) {
    x += G.ox; y += G.oy;
    if (x < G.cx0 || y < G.cy0 || x >= G.cx1 || y >= G.cy1 || G.a <= 0) return;
    put(x, y, c);
}
void g_fill(int x, int y, int w, int h, uint32_t c) {
    x += G.ox; y += G.oy;
    int x0 = x < G.cx0 ? G.cx0 : x, y0 = y < G.cy0 ? G.cy0 : y;
    int x1 = x + w > G.cx1 ? G.cx1 : x + w, y1 = y + h > G.cy1 ? G.cy1 : y + h;
    if (x0 >= x1 || y0 >= y1 || G.a <= 0) return;
    for (int j = y0; j < y1; j++) {
        uint32_t *p = &G.px[j * G.w + x0];
        if (G.a >= 256) for (int i = x0; i < x1; i++) *p++ = c;
        else for (int i = x0; i < x1; i++, p++) *p = mixc(*p, c, G.a);
    }
}
void g_rect(int x, int y, int w, int h, int t, uint32_t c) {
    g_fill(x, y, w, t, c); g_fill(x, y + h - t, w, t, c);
    g_fill(x, y + t, t, h - 2 * t, c); g_fill(x + w - t, y + t, t, h - 2 * t, c);
}
static int inset(int row, int h, int ch) {
    int d = row < h - 1 - row ? row : h - 1 - row;
    return d >= ch ? 0 : ch - d;
}
void g_fillch(int x, int y, int w, int h, int ch, uint32_t c) {
    for (int r = 0; r < h; r++) { int i = inset(r, h, ch); g_fill(x + i, y + r, w - 2 * i, 1, c); }
}
void g_framech(int x, int y, int w, int h, int t, int ch, uint32_t c) {
    int ich = ch > t / 2 ? ch - t / 2 : 0;
    for (int r = 0; r < h; r++) {
        int o = inset(r, h, ch);
        int ir = r - t;
        if (ir < 0 || ir >= h - 2 * t) { g_fill(x + o, y + r, w - 2 * o, 1, c); continue; }
        int ii = inset(ir, h - 2 * t, ich) + t;
        g_fill(x + o, y + r, ii - o, 1, c);
        g_fill(x + w - ii, y + r, ii - o, 1, c);
    }
}
void g_hdash(int x, int y, int w, int t, int on, int off, int phase, uint32_t c) {
    int per = on + off; phase %= per; if (phase < 0) phase += per;
    for (int i = -phase; i < w; i += per) {
        int a = i < 0 ? 0 : i, b = i + on > w ? w : i + on;
        if (b > a) g_fill(x + a, y, b - a, t, c);
    }
}
void g_vdash(int x, int y, int h, int t, int on, int off, int phase, uint32_t c) {
    int per = on + off; phase %= per; if (phase < 0) phase += per;
    for (int i = -phase; i < h; i += per) {
        int a = i < 0 ? 0 : i, b = i + on > h ? h : i + on;
        if (b > a) g_fill(x, y + a, t, b - a, c);
    }
}
void g_line(int x0, int y0, int x1, int y1, int t, uint32_t c) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (;;) {
        g_fill(x0, y0, t, t, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}
void g_dim(uint32_t c, int alpha) {
    for (int j = G.cy0; j < G.cy1; j++) {
        uint32_t *p = &G.px[j * G.w + G.cx0];
        for (int i = G.cx0; i < G.cx1; i++, p++) *p = mixc(*p, c, alpha);
    }
}

#include "font.inc"
#define NG (int)(sizeof FONT / sizeof FONT[0])
static uint8_t glyphs[NG][7];
static int16_t asciiMap[128], cyrMap[0x60];

void font_init(void) {
    for (int i = 0; i < 128; i++) asciiMap[i] = -1;
    for (int i = 0; i < 0x60; i++) cyrMap[i] = -1;
    for (int g = 0; g < NG; g++) {
        for (int r = 0; r < 7; r++) {
            uint8_t b = 0;
            for (int k = 0; k < 5; k++) if (FONT[g].r[r][k] == '#') b |= (uint8_t)(0x10 >> k);
            glyphs[g][r] = b;
        }
        wchar_t c = FONT[g].c;
        if (c < 128) asciiMap[c] = (int16_t)g;
        else if (c >= 0x400 && c < 0x460) cyrMap[c - 0x400] = (int16_t)g;
    }
    static const wchar_t same[][2] = {{0x410,'A'},{0x412,'B'},{0x415,'E'},{0x41A,'K'},{0x41C,'M'},{0x41D,'H'},
        {0x41E,'O'},{0x420,'P'},{0x421,'C'},{0x422,'T'},{0x425,'X'}};
    for (unsigned i = 0; i < sizeof same / sizeof same[0]; i++) cyrMap[same[i][0] - 0x400] = asciiMap[same[i][1]];
    for (int i = 0x430; i < 0x450; i++) cyrMap[i - 0x400] = cyrMap[i - 0x20 - 0x400];
    cyrMap[0x51] = cyrMap[0x01];
    for (int i = 'a'; i <= 'z'; i++) asciiMap[i] = asciiMap[i - 32];
}

const uint8_t *font_glyph(wchar_t ch) {
    int g = -1;
    if (ch < 128) g = asciiMap[ch];
    else if (ch >= 0x400 && ch < 0x460) g = cyrMap[ch - 0x400];
    else for (int i = 0; i < NG; i++) if (FONT[i].c == ch) { g = i; break; }
    if (g < 0) g = asciiMap['?'];
    return glyphs[g];
}

#include "cjk.inc"
static int cjk_find(wchar_t c) {
    if (c < 0x2E80) return -1;
    int lo = 0, hi = (int)(sizeof CJK12 / sizeof CJK12[0]) - 1;
    while (lo <= hi) { int m = (lo + hi) / 2; if (CJK12[m].c == c) return m; if (CJK12[m].c < c) lo = m + 1; else hi = m - 1; }
    return -1;
}
int font_adv(wchar_t ch, int sc) {
    if (cjk_find(ch) < 0) return 6 * sc;
    return (sc & 1) ? 8 * sc : 12 * (sc / 2);
}
int font_char(int x, int y, wchar_t ch, int sc, int bw, uint32_t c, FillFn fill) {
    int i = cjk_find(ch);
    if (i >= 0) {
        if (sc & 1) {
            int k = sc, oy = y + (7 * sc - 8 * k) / 2;
            for (int r = 0; r < 8; r++) for (int b = 0; b < 8; b++)
                if (CJK8[i].r[r] & (0x80 >> b)) fill(x + b * k, oy + r * k, k + bw, k, c);
            return 8 * k;
        }
        int k = sc / 2, oy = y + (7 * sc - 12 * k) / 2;
        for (int r = 0; r < 12; r++) for (int b = 0; b < 12; b++)
            if (CJK12[i].r[r] & (0x800 >> b)) fill(x + b * k, oy + r * k, k + bw, k, c);
        return 12 * k;
    }
    if (ch != L' ') {
        const uint8_t *gl = font_glyph(ch);
        for (int r = 0; r < 7; r++) for (int k = 0; k < 5; k++)
            if (gl[r] & (0x10 >> k)) fill(x + k * sc, y + r * sc, sc + bw, sc, c);
    }
    return 6 * sc;
}
int g_textw(const wchar_t *s, int sc) {
    int w = 0;
    for (; *s; s++) w += font_adv(*s, sc);
    return w ? w - sc : 0;
}
int g_textn(int x, int y, const wchar_t *s, int n, int sc, uint32_t c) {
    for (int i = 0; s[i] && i < n; i++) x += font_char(x, y, s[i], sc, 0, c, g_fill);
    return x;
}
void g_text(int x, int y, const wchar_t *s, int sc, uint32_t c) { g_textn(x, y, s, 1 << 30, sc, c); }
void g_textb(int x, int y, const wchar_t *s, int sc, uint32_t c) {
    int bw = sc > 1 ? sc / 2 : 1;
    for (; *s; s++) x += font_char(x, y, *s, sc, bw, c, g_fill) + bw;
}
void g_textc(int cx, int y, const wchar_t *s, int sc, uint32_t c) { g_text(cx - g_textw(s, sc) / 2, y, s, sc, c); }
void g_textr(int rx, int y, const wchar_t *s, int sc, uint32_t c) { g_text(rx - g_textw(s, sc), y, s, sc, c); }

void g_icon(int x, int y, const Icon *ic, int sc, uint32_t c) {
    for (int r = 0; r < ic->h; r++)
        for (int k = 0; k < ic->w; k++)
            if (ic->rows[r][k] == '#') g_fill(x + k * sc, y + r * sc, sc, sc, c);
}

const Icon IC_INFO = {9, 9, {"..#####..", ".#.....#.", "#...#...#", "#.......#", "#...#...#", "#...#...#", "#...#...#", ".#.....#.", "..#####.."}};
const Icon IC_GEAR = {9, 9, {"....#....", ".#.###.#.", "..#####..", ".##...##.", "###...###", ".##...##.", "..#####..", ".#.###.#.", "....#...."}};
const Icon IC_TOOLS = {9, 9, {"######...", "#....##..", "#.##.#.#.", "#....####", "#.#####.#", "#.......#", "#.#####.#", "#.......#", "#########"}};
const Icon IC_CHEVD = {7, 4, {"#.....#", ".#...#.", "..#.#..", "...#..."}};
const Icon IC_CHEVU = {7, 4, {"...#...", "..#.#..", ".#...#.", "#.....#"}};
const Icon IC_CLOSE = {7, 7, {"#.....#", ".#...#.", "..#.#..", "...#...", "..#.#..", ".#...#.", "#.....#"}};
const Icon IC_MIN = {7, 7, {".......", ".......", ".......", ".......", ".......", ".......", "#######"}};
const Icon IC_USB = {9, 5, {"......#..", ".#..##.#.", "#########", ".#.....#.", "....##..."}};
const Icon IC_CHECK = {7, 6, {"......#", ".....##", "#...##.", "##.##..", ".###...", "..#...."}};
const Icon IC_WARN = {9, 8, {"....#....", "...#.#...", "...#.#...", "..#.#.#..", "..#.#.#..", ".#.....#.", ".#..#..#.", "#########"}};
const Icon IC_FILE = {7, 9, {"####...", "#..##..", "#..#.#.", "#..####", "#.....#", "#.....#", "#.....#", "#.....#", "#######"}};
const Icon IC_DRIVE = {9, 7, {"..#######", ".#......#", "#.##.##.#", "#.......#", "#.......#", "#.......#", "#########"}};
const Icon IC_ARROWR = {5, 9, {"#....", ".#...", "..#..", "...#.", "....#", "...#.", "..#..", ".#...", "#...."}};
const Icon IC_REFRESH = {9, 9, {"..####.#.", ".#....##.", "#....###.", "#........", "#.......#", "........#", ".###....#", ".##....#.", ".#.####.."}};
const Icon IC_BACK = {5, 9, {"....#", "...#.", "..#..", ".#...", "#....", ".#...", "..#..", "...#.", "....#"}};
const Icon IC_HASH = {9, 9, {"..#...#..", "..#...#..", "#########", "..#...#..", "..#...#..", "..#...#..", "#########", "..#...#..", "..#...#.."}};
