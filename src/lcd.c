#include "app.h"
#include "gfx.h"
#include <math.h>
#include <string.h>
#include <stdio.h>

#define LW 128
#define LH 64
static uint8_t fb[LH][LW];
static float persist[LH][LW];

enum { SC_BOOT, SC_NOIMG, SC_NODRIVE, SC_READY, SC_WRITE, SC_VERIFY, SC_COPY, SC_DONE, SC_ERR, SC_HASH, SC_READ };

static void lp(int x, int y, int v) { if (x >= 0 && y >= 0 && x < LW && y < LH) fb[y][x] = (uint8_t)v; }
static void lfill(int x, int y, int w, int h, int v) { for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) lp(x + i, y + j, v); }
static void lrect(int x, int y, int w, int h) { lfill(x, y, w, 1, 1); lfill(x, y + h - 1, w, 1, 1); lfill(x, y, 1, h, 1); lfill(x + w - 1, y, 1, h, 1); }
static void lhdots(int x, int y, int w, int ph) { for (int i = 0; i < w; i++) if (((i + ph) % 4) < 2) lp(x + i, y, 1); }
static int lcd_v;
static void lfillc(int x, int y, int w, int h, uint32_t c) { (void)c; lfill(x, y, w, h, lcd_v); }
static int ltext(int x, int y, const wchar_t *s, int sc, int v) {
    lcd_v = v;
    for (; *s; s++) x += font_char(x, y, *s, sc, 0, 1, lfillc);
    return x;
}
static int ltw(const wchar_t *s, int sc) { return g_textw(s, sc); }
static void ltextc(int cx, int y, const wchar_t *s, int sc) { ltext(cx - ltw(s, sc) / 2, y, s, sc, 1); }

static void mascot(int x, int y, double t, int mood, int legs) {
    int w = 22, h = 26, cut = 6;
    for (int j = 0; j < h; j++) {
        int x1 = w - 1 - (j < cut ? cut - j : 0);
        lp(x, y + j, 1); lp(x + x1, y + j, 1);
        for (int i = 1; i < x1; i++) lp(x + i, y + j, 0);
    }
    for (int i = 0; i < w - cut; i++) lp(x + i, y, 1);
    for (int i = 0; i < w; i++) lp(x + i, y + h - 1, 1);
    for (int k = 0; k < cut; k++) lp(x + w - cut + k, y + k, 1);
    for (int k = 0; k < 4; k++) lfill(x + 3 + k * 3, y + 3, 2, 4, 1);
    int ex = x + 6, ey = y + 12, look = mood == 4 ? -1 : 0;
    double bl = fmod(t, 3.7);
    int blink = bl > 3.55;
    if (mood == 2) {
        for (int e = 0; e < 2; e++) { int cx = ex + e * 8; lp(cx, ey, 1); lp(cx + 2, ey, 1); lp(cx + 1, ey + 1, 1); lp(cx, ey + 2, 1); lp(cx + 2, ey + 2, 1); }
        lfill(x + 8, y + 19, 6, 1, 1); lp(x + 7, y + 20, 1); lp(x + 14, y + 20, 1);
    } else if (mood == 1) {
        for (int e = 0; e < 2; e++) { int cx = ex + e * 8; lp(cx, ey + 1, 1); lp(cx + 1, ey, 1); lp(cx + 2, ey + 1, 1); }
        lp(x + 7, y + 17, 1); lp(x + 14, y + 17, 1); lfill(x + 8, y + 18, 6, 1, 1); lfill(x + 9, y + 19, 4, 1, 1);
    } else if (mood == 3) {
        for (int e = 0; e < 2; e++) lfill(ex + e * 8, ey + 1, 3, 1, 1);
        lfill(x + 9, y + 18, 4, 1, 1);
    } else {
        for (int e = 0; e < 2; e++) {
            if (blink) lfill(ex + e * 8, ey + 2, 3, 1, 1);
            else { lfill(ex + e * 8, ey, 3, 4, 1); lp(ex + e * 8 + (look < 0 ? 0 : 1), ey + 1, 0); }
        }
        lp(x + 8, y + 18, 1); lp(x + 13, y + 18, 1); lfill(x + 9, y + 19, 4, 1, 1);
    }
    if (legs) {
        int a = (int)(t * 6) & 1;
        lfill(x + 5, y + h, 1, 3 - (legs == 2 && a), 1); lfill(x + 4, y + h + 3 - (legs == 2 && a), 2, 1, 1);
        lfill(x + 15, y + h, 1, 3 - (legs == 2 && !a), 1); lfill(x + 15, y + h + 3 - (legs == 2 && !a), 2, 1, 1);
    }
}

static void fileicon(int x, int y, const wchar_t *ext) {
    int w = 22, h = 27;
    lfill(x, y, w, h, 0);
    for (int j = 0; j < h; j++) { lp(x, y + j, 1); lp(x + w - 1, y + j, j >= 6); }
    lfill(x, y, w - 6, 1, 1); lfill(x, y + h - 1, w, 1, 1);
    for (int k = 0; k < 6; k++) { lp(x + w - 6 + k, y + k, 1); lp(x + w - 6, y + k, 1); }
    lfill(x + w - 6, y + 6, 6, 1, 1);
    wchar_t e[4] = {0}; wcsncpy(e, ext, 3);
    ltext(x + w / 2 - ltw(e, 1) / 2, y + 13, e, 1, 1);
}

static const wchar_t *kindExt(void) {
    if (!A.hasImage) return L"IMG";
    const wchar_t *d = wcsrchr(A.imgName, L'.');
    static wchar_t buf[4];
    if (d && wcslen(d + 1) >= 2) { for (int i = 0; i < 3; i++) buf[i] = d[1 + i] >= L'a' && d[1 + i] <= L'z' ? d[1 + i] - 32 : d[1 + i]; buf[3] = 0; if (!buf[2]) buf[2] = 0; return buf; }
    return L"IMG";
}

static void topbar(double t, double prog, int showProg) {
    ltext(2, 1, APP_NAME, 1, 1);
    lfill(0, 9, LW, 1, 1);
    lrect(LW - 25, 1, 22, 7); lfill(LW - 3, 3, 2, 3, 1);
    if (showProg) lfill(LW - 23, 3, (int)(18 * prog + 0.5), 3, 1);
    else if (A.sel >= 0 && A.sel < A.ndisks) lfill(LW - 23, 3, 18, 3, 1);
    else if (((int)(t * 2)) & 1) lfill(LW - 23, 3, 3, 3, 1);
    if (A.sel >= 0) { lfill(LW - 36, 3, 6, 3, 1); lfill(LW - 30, 4, 2, 1, 1); }
}

static void marquee(int y, const wchar_t *s, double t) {
    int w = ltw(s, 1);
    if (w <= LW - 4) { ltextc(LW / 2, y, s, 1); return; }
    int off = (int)(t * 24) % (w + 40);
    ltext(2 - off, y, s, 1, 1);
    ltext(2 - off + w + 40, y, s, 1, 1);
}

static double sat(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static int scene(double since) {
    if (since < 1.2) return SC_BOOT;
    if (A.busy || A.result != RES_NONE) {
        if (A.result == RES_OK) return SC_DONE;
        if (A.result == RES_ERR || A.result == RES_CANCEL) return SC_ERR;
        if (A.jobType == JB_HASH) return SC_HASH;
        if (A.jobType == JB_BACKUP) return SC_READ;
        if (A.phase == PH_VERIFY) return SC_VERIFY;
        if (A.phase == PH_COPY || A.phase == PH_SPLIT) return SC_COPY;
        return SC_WRITE;
    }
    if (!A.hasImage) return SC_NOIMG;
    if (A.sel < 0) return SC_NODRIVE;
    return SC_READY;
}

void lcd_render(double t, double since, double dt) {
    memset(fb, 0, sizeof fb);
    int sc = scene(since);
    double prog = A.total ? (double)A.done / (double)A.total : 0;
    if (prog > 1) prog = 1;
    wchar_t buf[96];
    switch (sc) {
    case SC_BOOT: {
        double p = since / 1.2;
        int rows = (int)(sat(p * 1.6) * LH);
        for (int y = 0; y < rows; y++) if ((y & 1) == 0) lhdots(0, y, LW, y);
        if (p > 0.45) {
            int n = (int)((p - 0.45) / 0.55 * 12);
            wchar_t s[16]; wcsncpy(s, APP_NAME, 15); s[n < 15 ? n : 15] = 0;
            lfill(20, 22, 88, 20, 0); lrect(20, 22, 88, 20);
            ltextc(LW / 2, 29, s, 1);
        }
        break;
    }
    case SC_NOIMG: {
        topbar(t, 0, 0);
        int bob = (int)lround(sin(t * 2.4) * 1.5);
        mascot(12, 20 + bob, t, 0, 1);
        int qy = 13 + (int)lround(sin(t * 3.1) * 2);
        ltext(36, qy, L"?", 1, 1);
        ltext(48, 22, T(S_LCD_PICK), 1, 1);
        int ex = ltext(48, 32, T(S_LCD_DROP), 1, 1);
        if (((int)(t * 2.5)) & 1) lfill(ex, 32, 5, 7, 1);
        ltext(48, 50, L3(L"ИЛИ БРОСЬ", L"OR DROP", L"或拖入"), 1, 1);
        break;
    }
    case SC_NODRIVE: {
        topbar(t, 0, 0);
        fileicon(10, 15, kindExt());
        int ph = (int)(t * 10);
        lhdots(38, 28, 46, -ph);
        lp(83, 27, 1); lp(83, 29, 1); lp(82, 26, 1); lp(82, 30, 1);
        if (((int)(t * 2)) & 1) {
            for (int i = 0; i < 22; i += 3) { lp(94 + i, 15, 1); lp(94 + i, 41, 1); }
            for (int j = 0; j < 27; j += 3) { lp(94, 15 + j, 1); lp(115, 15 + j, 1); }
            ltext(102, 25, L"?", 1, 1);
        }
        ltextc(LW / 2, 51, T(S_LCD_INSERT), 1);
        break;
    }
    case SC_READY: {
        topbar(t, 0, 0);
        fileicon(8, 13, kindExt());
        int ph = (int)(t * 12);
        for (int i = 0; i < 44; i++) if (((i + 100 - ph % 100) % 6) < 3) lp(36 + i, 26, 1);
        lp(79, 25, 1); lp(79, 27, 1); lp(78, 24, 1); lp(78, 28, 1);
        mascot(92, 12 + (int)lround(sin(t * 2.0)), t, 4, 0);
        const wchar_t *nm = A.isoLabel[0] ? A.isoLabel : A.imgName;
        lfill(0, 44, LW, 1, 1);
        marquee(50, nm, t);
        break;
    }
    case SC_WRITE: case SC_COPY: case SC_READ: {
        topbar(t, prog, 1);
        swprintf(buf, 96, L"%d%%", (int)(prog * 100));
        ltextc(LW / 2, 14, buf, 2);
        if (sc == SC_READ) { mascot(8, 14, t, 3, 0); fileicon(98, 14, L"IMG"); }
        else { fileicon(6, 14, sc == SC_COPY ? L"ISO" : kindExt()); mascot(98, 14, t, 3, 0); }
        for (int k = 0; k < 9; k++) {
            double ph = fmod(t * 1.3 + k * 0.37, 1.0);
            int bx = 32 + (int)(ph * 62);
            int by = 33 + (int)lround(sin(k * 2.1 + t * 4) * 3);
            if (sc == SC_COPY) lrect(bx, by - 2, 5, 6);
            else { lfill(bx, by, 2, 2, 1); if (k & 1) lp(bx + 3, by, 1); }
        }
        lfill(0, 45, LW, 1, 1);
        if (A.speed > 0.05) swprintf(buf, 96, L"%.1f %ls", A.speed, T(S_SPEED));
        else wcscpy(buf, A.phase == PH_PREP ? T(S_PREPARING) : L"…");
        ltextc(LW / 2, 51, buf, 1);
        break;
    }
    case SC_VERIFY: {
        topbar(t, prog, 1);
        swprintf(buf, 96, L"%d%%", (int)(prog * 100));
        ltext(6, 16, buf, 2, 1);
        mascot(80, 13, t, 3, 0);
        int mx = 74 + (int)lround(sin(t * 3) * 10), my = 20 + (int)lround(cos(t * 2.3) * 4);
        for (int a = 0; a < 24; a++) { double an = a * 6.2832 / 24; lp(mx + 8 + (int)lround(cos(an) * 6), my + 8 + (int)lround(sin(an) * 6), 1); }
        for (int k = 0; k < 5; k++) lfill(mx + 12 + k, my + 12 + k, 2, 2, 1);
        lfill(0, 45, LW, 1, 1);
        ltextc(LW / 2, 51, T(S_VERIFYING), 1);
        break;
    }
    case SC_HASH: {
        topbar(t, prog, 1);
        ltextc(LW / 2, 13, L"SHA-256", 1);
        swprintf(buf, 96, L"%d%%", (int)(prog * 100));
        ltextc(LW / 2, 24, buf, 2);
        static const wchar_t hx[] = L"0123456789ABCDEF";
        wchar_t row[22]; for (int i = 0; i < 21; i++) row[i] = hx[(int)(i * 7 + t * 17 + i * i) & 15]; row[21] = 0;
        ltext(1, 50, row, 1, 1);
        break;
    }
    case SC_DONE: {
        topbar(t, 1, 1);
        double j = fabs(sin(t * 5.0));
        mascot(14, 30 - (int)lround(j * 10), t, 1, 1);
        for (int k = 0; k < 6; k++) {
            double ph = fmod(t * 1.5 + k * 0.19, 1.0);
            if (ph > 0.6) continue;
            int sx = 8 + (k * 37) % 40, sy = 12 + (k * 23) % 22;
            lp(sx, sy - 1, 1); lp(sx, sy + 1, 1); lp(sx - 1, sy, 1); lp(sx + 1, sy, 1);
        }
        ltext(42, 20, T(S_LCD_DONE), 2, 1);
        if (A.jobType == JB_HASH && A.hash[0]) { wchar_t h[22]; wcsncpy(h, A.hash, 21); h[21] = 0; ltext(1, 50, h, 1, 1); }
        else { ltext(48, 42, L3(L"МОЖНО", L"SAFE TO", L"可以安全"), 1, 1); ltext(48, 51, L3(L"ИЗВЛЕКАТЬ", L"UNPLUG", L"拔出了"), 1, 1); }
        break;
    }
    case SC_ERR: {
        topbar(t, 0, 0);
        int sh = (since < 99 && ((int)(t * 20) & 1)) ? 1 : 0;
        mascot(10 + sh, 18, t, 2, 1);
        ltext(44, 18, T(A.result == RES_CANCEL ? S_CANCELLED : S_LCD_ERR), 2 - (A.result == RES_CANCEL), 1);
        lfill(0, 47, LW, 1, 1);
        marquee(52, A.jobMsg[0] ? A.jobMsg : T(S_ERROR), t);
        break;
    }
    }
    float up = (float)(dt * 30), dn = (float)(dt * 22);
    if (up > 1) up = 1;
    if (dn > 1) dn = 1;
    for (int y = 0; y < LH; y++) for (int x = 0; x < LW; x++) {
        float v = persist[y][x], tg = fb[y][x] ? 1.f : 0.f;
        v += (tg - v) * (tg > v ? up : dn);
        persist[y][x] = v;
    }
}

void lcd_blit(int x0, int y0, int sc, uint32_t bg, uint32_t fg) {
    for (int y = 0; y < LH; y++) for (int x = 0; x < LW; x++) {
        int a = (int)(persist[y][x] * 256);
        uint32_t c = mixc(bg, fg, a);
        g_fill(x0 + x * sc, y0 + y * sc, sc, sc, c);
        if (sc > 1 && a < 128) g_px(x0 + x * sc + sc - 1, y0 + y * sc + sc - 1, mixc(bg, 0x000000, 20));
    }
}
