#include "app.h"
#include "gfx.h"
#include <math.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>

App A;

void lcd_render(double t, double since, double dt);
void lcd_blit(int x0, int y0, int sc, uint32_t bg, uint32_t fg);

#define C_BG     0x000000
#define C_PANEL  0x0B0603
#define C_GRID   0x1D0F05
#define C_OR     0xFF8A1E
#define C_ORL    0xFFB060
#define C_ORD    0xA0561A
#define C_ORDD   0x4A2608
#define C_BAR    0x3A1C05
#define C_GRN    0x4BE65A
#define C_GRNL   0x8CFF96
#define C_GRND   0x0E3A14
#define C_RED    0xFF4B3A
#define C_REDD   0x3A0B07
#define C_YEL    0xFFD23A
#define C_LCDBG  0xFF8A1E
#define C_LCDFG  0x1E0E02

enum {
    ID_NONE, ID_MIN, ID_CLOSE, ID_TAB0, ID_TAB1, ID_TAB2, ID_ROW_IMG, ID_ROW_DRV, ID_FLASH,
    ID_LINK_IMG, ID_LINK_DRV, ID_LOGS, ID_CANCEL, ID_RESULT_OK,
    ID_OPT_VERIFY, ID_OPT_ALL, ID_OPT_SOUND, ID_LANG_RU, ID_LANG_EN, ID_LANG_ZH, ID_ISO_AUTO, ID_ISO_RAW, ID_ISO_FILES,
    ID_TOOL_BACKUP, ID_TOOL_FORMAT, ID_TOOL_HASH,
    ID_OV_BG, ID_OV_CLOSE, ID_OV_REFRESH, ID_CONF_YES, ID_CONF_NO, ID_LOG_OPEN, ID_LOGAREA,
    ID_DRV0, ID_MAX = ID_DRV0 + 32
};

typedef struct { int x, y, w, h, id; } Hit;
static Hit hits[96]; static int nhits;
static float hv[ID_MAX];
static int hoverId, pressId, mx = -1, my = -1;

static int tab;
static int overlay;
static double ovT, ovA;
static double busyA;
static double bootT0 = -1, now, plugA, shakeT = -10, doneT = -10;
static int logScroll;
static double logsA;
static int logsOpen;

typedef struct { float x, y, vx, vy, life; uint32_t c; int s; } Part;
static Part parts[160]; static int nparts;

static double clampd(double v, double a, double b) { return v < a ? a : v > b ? b : v; }
static double eoc(double t) { t = clampd(t, 0, 1); t = 1 - t; return 1 - t * t * t; }
static double eob(double t) { t = clampd(t, 0, 1); double c1 = 1.70158, c3 = c1 + 1; return 1 + c3 * pow(t - 1, 3) + c1 * pow(t - 1, 2); }
static double approach(double v, double tg, double rate, double dt) { double k = 1 - exp(-rate * dt); return v + (tg - v) * k; }

static void hit(int x, int y, int w, int h, int id) {
    if (nhits < 96) { hits[nhits].x = x + G.ox; hits[nhits].y = y + G.oy; hits[nhits].w = w; hits[nhits].h = h; hits[nhits].id = id; nhits++; }
}
int ui_hit(int x, int y) {
    for (int i = nhits - 1; i >= 0; i--)
        if (x >= hits[i].x && y >= hits[i].y && x < hits[i].x + hits[i].w && y < hits[i].y + hits[i].h) return hits[i].id;
    return 0;
}
static float H(int id) { return id >= 0 && id < ID_MAX ? hv[id] : 0; }

static void fmt_size(wchar_t *o, int n, uint64_t b) {
    double v = (double)b;
    if (b >= (1ull << 40)) swprintf(o, n, L"%.2f TB", v / (1ull << 40));
    else if (b >= (1ull << 30)) swprintf(o, n, L"%.1f GB", v / (1ull << 30));
    else if (b >= (1ull << 20)) swprintf(o, n, L"%.0f MB", v / (1ull << 20));
    else if (b >= 1024) swprintf(o, n, L"%.0f KB", v / 1024);
    else swprintf(o, n, L"%llu B", (unsigned long long)b);
}
static void ellipsize(wchar_t *o, const wchar_t *s, int maxc) {
    int n = (int)wcslen(s);
    if (n <= maxc) { wcscpy(o, s); return; }
    int a = (maxc - 1) * 2 / 3, b = maxc - 1 - a;
    wmemcpy(o, s, a); o[a] = 0x2026; wmemcpy(o + a + 1, s + n - b, b); o[maxc] = 0;
}
static const wchar_t *busname(int b) {
    static const wchar_t *n[] = {L"USB", L"SD", L"SATA", L"NVME", L"VHD", L"OTHER"};
    return n[b < 0 || b > 5 ? 5 : b];
}
static DiskInfo *seldisk(void) { return A.sel >= 0 && A.sel < A.ndisks ? &A.disks[A.sel] : NULL; }
static int can_flash(void) { return A.hasImage && seldisk() && !A.busy; }

static void underline_text(int x, int y, const wchar_t *s, int sc, uint32_t c, int phase) {
    g_text(x, y, s, sc, c);
    g_hdash(x, y + 8 * sc + 1, g_textw(s, sc), sc > 1 ? 2 : 1, 1000, 0, 0, c);
    (void)phase;
}

static uint32_t *bgcache; static int bgw, bgh;
static void build_bg(int w, int h) {
    free(bgcache); bgcache = malloc(sizeof(uint32_t) * w * h); bgw = w; bgh = h;
    double cx = w * 0.55, cy = h * 0.45;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        double d = sqrt((x - cx) * (x - cx) / (w * w * 0.36) + (y - cy) * (y - cy) / (h * h * 0.5));
        int glow = (int)(clampd(1 - d, 0, 1) * 34);
        uint32_t c = mixc(C_PANEL, 0x2A1406, glow * 4);
        if ((x % 22) == 11 || (y % 22) == 11) c = mixc(c, C_GRID + 0x080400, 150 + glow);
        bgcache[y * w + x] = c;
    }
}
static void draw_bg(int x, int y, int w, int h) {
    if (!bgcache || bgw != w || bgh != h) build_bg(w, h);
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) g_px(x + i, y + j, bgcache[j * w + i]);
}

static void btn_frame(int x, int y, int w, int h, int id, uint32_t fg, uint32_t fill, const wchar_t *txt, int sc, const Icon *ic) {
    float hvv = H(id);
    int press = pressId == id && hoverId == id;
    y += press;
    uint32_t f = mixc(fill, mixc(fill, fg, 90), (int)(hvv * 256));
    g_fillch(x, y, w, h, 5, f);
    g_framech(x, y, w, h, 2, 5, mixc(fg, 0xFFFFFF, (int)(hvv * 60)));
    int tw = txt ? g_textw(txt, sc) : 0, iw = ic ? ic->w * 2 + (txt ? 10 : 0) : 0;
    int sx = x + (w - tw - iw) / 2;
    if (ic) g_icon(sx, y + (h - ic->h * 2) / 2, ic, 2, fg);
    if (txt) g_text(sx + iw, y + (h - 7 * sc) / 2, txt, sc, fg);
    hit(x, y - press, w, h, id);
}

static void checkbox(int x, int y, int on, const wchar_t *txt, int id) {
    float hvv = H(id);
    uint32_t c = mixc(C_OR, C_ORL, (int)(hvv * 256));
    g_rect(x, y, 16, 16, 2, c);
    if (on) g_fill(x + 4, y + 4, 8, 8, C_GRN);
    g_text(x + 26, y + 1, txt, 2, on ? c : mixc(C_ORD, C_OR, (int)(hvv * 256)));
    hit(x - 4, y - 4, 26 + g_textw(txt, 2) + 8, 24, id);
}
static void segment(int x, int y, const wchar_t **items, int n, int sel, int id0) {
    for (int i = 0; i < n; i++) {
        int w = g_textw(items[i], 2) + 16;
        int on = i == sel; float hvv = H(id0 + i);
        if (on) g_fill(x, y - 4, w, 22, C_OR);
        else g_rect(x, y - 4, w, 22, 2, mixc(C_ORDD, C_ORD, (int)(hvv * 256)));
        g_text(x + 8, y, items[i], 2, on ? C_BG : mixc(C_ORD, C_OR, (int)(hvv * 256)));
        hit(x, y - 4, w, 22, id0 + i);
        x += w + 6;
    }
}

static void info_row(int x, int y, int lab, const wchar_t *val, uint32_t vc, int id) {
    if (id) {
        float hvv = H(id);
        if (hvv > 0.01f) { int a = G.a; G.a = (int)(a * hvv * 0.6); g_fill(x + 4, y - 4, 314, 22, C_ORDD); G.a = a; }
        hit(x + 4, y - 4, 314, 22, id);
    }
    g_textr(x + 116, y, T(lab), 2, C_ORD);
    g_text(x + 128, y, val, 2, vc);
    if (id && H(id) > 0.3f) g_fill(x + 128, y + 16, g_textw(val, 2), 2, vc);
}

static void left_panel(int x0, int y0) {
    const Icon *ics[3] = {&IC_INFO, &IC_GEAR, &IC_TOOLS};
    for (int i = 0; i < 3; i++) {
        int tx = x0 + i * 46, on = tab == i, id = ID_TAB0 + i;
        float hvv = H(id);
        if (on) { g_fill(tx, y0, 46, 36, C_OR); g_icon(tx + 14, y0 + 9, ics[i], 2, C_BG); }
        else {
            g_rect(tx, y0, 46, 36, 2, C_OR);
            if (hvv > 0) { int a = G.a; G.a = (int)(a * hvv); g_fill(tx + 2, y0 + 2, 42, 32, C_ORDD); G.a = a; }
            g_icon(tx + 14, y0 + 9, ics[i], 2, C_OR);
        }
        hit(tx, y0, 46, 36, id);
    }
    static const int tl[3] = {S_TAB_INFO, S_TAB_OPT, S_TAB_TOOLS};
    g_text(x0 + 148, y0 + 22, T(tl[tab]), 1, C_ORD);
    int by = y0 + 34, bw = 330, bh = 218;
    g_rect(x0, by, bw, bh, 2, C_OR);
    g_fill(x0 + 2, by, 134, 2, tab == 0 ? C_OR : C_OR);
    wchar_t v[96], e[32];
    int y = by + 16;
    if (tab == 0) {
        if (A.hasImage) { ellipsize(e, A.imgName, 15); info_row(x0, y, S_IMAGE, e, C_OR, ID_ROW_IMG); }
        else info_row(x0, y, S_IMAGE, T(S_PICK), C_GRN, ID_ROW_IMG);
        y += 24;
        if (A.hasImage) {
            fmt_size(v, 32, A.imgOutSize);
            if (!A.imgExact) { wmemmove(v + 1, v, wcslen(v) + 1); v[0] = L'~'; }
        } else wcscpy(v, L"—");
        info_row(x0, y, S_SIZE, A.hasImage ? v : L"-", C_OR, 0); y += 24;
        if (A.hasImage) {
            static const wchar_t *kn[] = {L"", L"GZ→", L"XZ→", L"ZIP→"};
            const wchar_t *in = A.imgIso ? (A.imgHybrid ? L"ISO HYBRID" : L"ISO") : A.imgPT == 2 ? L"GPT DISK" : A.imgPT == 1 ? L"MBR DISK" : L"RAW";
            swprintf(v, 96, L"%ls%ls", kn[A.imgKind & 3], in);
            ellipsize(e, v, 15);
        } else wcscpy(e, L"-");
        info_row(x0, y, S_FORMAT, e, C_OR, 0); y += 24;
        info_row(x0, y, S_MODE, A.hasImage ? T(A.mode == MODE_FILES ? S_MODE_FILES : S_MODE_RAW) : L"-", C_OR, 0); y += 24;
        g_hdash(x0 + 14, y - 6, bw - 28, 2, 2, 4, 0, C_ORDD);
        y += 4;
        DiskInfo *d = seldisk();
        if (d) { ellipsize(e, d->model, 15); info_row(x0, y, S_DRIVE, e, C_OR, ID_ROW_DRV); }
        else info_row(x0, y, S_DRIVE, T(S_PICK), C_GRN, ID_ROW_DRV);
        y += 24;
        if (d) fmt_size(v, 32, d->size); else wcscpy(v, L"-");
        uint32_t cc = C_OR;
        if (d && A.hasImage && A.mode == MODE_RAW && A.imgOutSize > d->size && A.imgExact) cc = C_RED;
        info_row(x0, y, S_CAPACITY, v, cc, 0); y += 24;
        info_row(x0, y, S_BUS, d ? busname(d->bus) : L"-", C_OR, 0); y += 24;
        info_row(x0, y, S_VOLUMES, d && d->letters[0] ? d->letters : L"-", C_OR, 0);
    } else if (tab == 1) {
        checkbox(x0 + 18, y, A.verify, T(S_OPT_VERIFY), ID_OPT_VERIFY); y += 32;
        checkbox(x0 + 18, y, A.showAll, T(S_OPT_ALL), ID_OPT_ALL); y += 32;
        checkbox(x0 + 18, y, A.sound, T(S_OPT_SOUND), ID_OPT_SOUND); y += 40;
        g_text(x0 + 18, y, T(S_OPT_LANG), 2, C_ORD);
        const wchar_t *lg[3] = {L"RU", L"EN", L"中文"};
        segment(x0 + 140, y, lg, 3, A.lang, ID_LANG_RU); y += 38;
        g_text(x0 + 18, y, T(S_OPT_ISO), 2, C_ORD);
        const wchar_t *im[3] = {T(S_ISO_AUTO), T(S_ISO_RAW), T(S_ISO_FILES)};
        segment(x0 + 70, y, im, 3, A.isoMode, ID_ISO_AUTO);
        if (A.showAll) g_text(x0 + 18, by + bh - 18, L3(L"! ОСТОРОЖНО: ВИДНЫ ВСЕ ДИСКИ", L"! CAREFUL: FIXED DISKS SHOWN", L"! 注意：已显示固定磁盘"), 1, C_RED);
    } else {
        const Icon *ti[3] = {&IC_DRIVE, &IC_WARN, &IC_HASH};
        int tid[3] = {ID_TOOL_BACKUP, ID_TOOL_FORMAT, ID_TOOL_HASH}, ts[3] = {S_TOOL_BACKUP, S_TOOL_FORMAT, S_TOOL_HASH};
        for (int i = 0; i < 3; i++) {
            int en = i == 2 ? A.hasImage : seldisk() != NULL;
            float hvv = en ? H(tid[i]) : 0;
            uint32_t c = en ? mixc(C_OR, C_ORL, (int)(hvv * 256)) : C_ORDD;
            int bx = x0 + 16, byy = y - 4 + i * 46;
            g_fillch(bx, byy, 298, 36, 4, mixc(C_PANEL, C_ORDD, (int)(hvv * 200)));
            g_framech(bx, byy, 298, 36, 2, 4, c);
            g_icon(bx + 12, byy + 9, ti[i], 2, c);
            g_text(bx + 40, byy + 11, T(ts[i]), 2, c);
            if (en) hit(bx, byy, 298, 36, tid[i]);
        }
        DiskInfo *d = seldisk();
        wchar_t s[96];
        if (d) { fmt_size(e, 32, d->size); swprintf(s, 96, L"%ls: %ls %ls", T(S_TOOLS_HINT), busname(d->bus), e); }
        else swprintf(s, 96, L"%ls: -", T(S_TOOLS_HINT));
        g_text(x0 + 18, by + bh - 40, s, 1, C_ORD);
        if (A.hash[0]) { wchar_t h1[40]; wcsncpy(h1, A.hash, 32); h1[32] = 0; g_text(x0 + 18, by + bh - 26, h1, 1, C_GRN); g_text(x0 + 18, by + bh - 16, A.hash + 32, 1, C_GRN); }
    }
}

static void device(int cx, int y, double t, uint32_t col, int plugged) {
    int bw = 322, bh = 176, cw = 34;
    int x = cx - (bw + cw) / 2 + cw;
    int plugOff = (int)lround((1 - plugA) * 14);
    x += plugOff;
    int cy = y + bh / 2;
    g_fill(x - cw, cy - 34, cw + 2, 68, C_PANEL);
    g_rect(x - cw, cy - 34, cw + 2, 68, 3, col);
    g_rect(x - cw + 9, cy - 20, 10, 10, 2, col);
    g_rect(x - cw + 9, cy + 10, 10, 10, 2, col);
    g_fillch(x, y, bw, bh, 22, mixc(C_PANEL, 0x1A0D04, 200));
    g_framech(x, y, bw, bh, 3, 22, col);
    g_framech(x + 6, y + 6, bw - 12, bh - 12, 1, 18, mixc(C_PANEL, col, 70));
    int lx = x + 18, ly = y + 14;
    g_fillch(lx, ly, 266, 138, 4, 0x150A02);
    g_framech(lx, ly, 266, 138, 2, 4, col);
    int lit = plugged ? 256 : 120;
    uint32_t lbg = mixc(0x2A1404, C_LCDBG, lit), lfg = mixc(0x2A1404, C_LCDFG, lit);
    lcd_blit(lx + 5, ly + 5, 2, lbg, lfg);
    uint32_t led = C_ORDD;
    if (A.busy) led = ((int)(t * 14) + (rand() & 3)) & 1 ? C_ORL : C_ORDD;
    else if (A.result == RES_OK) led = C_GRN;
    else if (A.result == RES_ERR) led = ((int)(t * 4)) & 1 ? C_RED : C_REDD;
    else if (plugged) led = mixc(C_GRND, C_GRN, (int)(180 + 70 * sin(t * 2)));
    g_fill(x + 293, y + 26, 12, 12, led);
    g_rect(x + 291, y + 24, 16, 16, 2, col);
    g_framech(x + 290, y + 104, 18, 34, 2, 5, col);
    wchar_t lab[32];
    DiskInfo *d = seldisk();
    if (d) fmt_size(lab, 32, d->size); else wcscpy(lab, APP_NAME);
    g_textb(lx + 133 - g_textw(lab, 2) / 2 - 3, y + bh - 20, lab, 2, col);
}

static void progress_bar(int x, int y, int w, int h, double p, double t) {
    g_fillch(x, y, w, h, 6, 0x140A03);
    int fw = (int)((w - 8) * clampd(p, 0, 1));
    Canvas save = G;
    g_clip(x + 4, y + 4, fw, h - 8);
    g_fill(x + 4, y + 4, w - 8, h - 8, C_OR);
    int ph = (int)(t * 40) % 24;
    for (int k = -h; k < w + h; k += 24) for (int j = 0; j < h - 8; j++) g_fill(x + 4 + k + j + ph - 24, y + 4 + j, 10, 1, 0xE5761A);
    wchar_t s[16]; swprintf(s, 16, L"%d%%", (int)(p * 100 + 1e-9));
    g_textb(x + w / 2 - g_textw(s, 3) / 2 - 3, y + (h - 21) / 2, s, 3, C_BG);
    G.cx0 = save.cx0; G.cy0 = save.cy0; G.cx1 = save.cx1; G.cy1 = save.cy1;
    g_clip(x + 4 + fw, y, w - fw, h);
    g_textb(x + w / 2 - g_textw(s, 3) / 2 - 3, y + (h - 21) / 2, s, 3, C_OR);
    G.cx0 = save.cx0; G.cy0 = save.cy0; G.cx1 = save.cx1; G.cy1 = save.cy1;
    g_framech(x, y, w, h, 2, 6, C_OR);
}

static void burst(int x, int y, int n) {
    static const uint32_t cols[] = {C_OR, C_ORL, C_GRN, C_GRNL, 0xFFFFFF, C_YEL};
    for (int i = 0; i < n && nparts < 160; i++) {
        Part *p = &parts[nparts++];
        double a = (rand() % 1000) / 1000.0 * 6.2832, s = 120 + rand() % 360;
        p->x = (float)x; p->y = (float)y; p->vx = (float)(cos(a) * s); p->vy = (float)(sin(a) * s - 220);
        p->life = 1.4f + (rand() % 100) / 100.0f; p->c = cols[rand() % 6]; p->s = 2 + (rand() % 3) * 2;
    }
}

static void overlay_box(int cx, int cy, int w, int h, double a, uint32_t col, int *ox, int *oy) {
    double s = 0.85 + 0.15 * eob(a);
    int ww = (int)(w * s), hh = (int)(h * s);
    *ox = cx - ww / 2; *oy = cy - hh / 2 + (int)((1 - eoc(a)) * 20);
    g_fillch(*ox, *oy, ww, hh, 10, 0x0D0703);
    g_framech(*ox, *oy, ww, hh, 2, 10, col);
    g_framech(*ox + 5, *oy + 5, ww - 10, hh - 10, 1, 7, mixc(0x0D0703, col, 60));
    *ox += (ww - w) / 2; *oy += (hh - h) / 2;
}

static void draw_overlay(int H_, double t) {
    if (!overlay) return;
    double a = ovA;
    Canvas save = G;
    G.a = 256; g_noclip();
    g_dim(0x000000, (int)(170 * eoc(a)));
    hit(0, 0, WIN_W, H_, ID_OV_BG);
    G.a = (int)(256 * eoc(a * 1.5));
    int ox, oy;
    if (overlay == 1) {
        int n = A.ndisks, rows = n ? n : 2;
        int w = 600, h = 96 + rows * 42 + 54;
        overlay_box(WIN_W / 2, 250, w, h, a, C_OR, &ox, &oy);
        hit(ox, oy, w, h, ID_NONE);
        g_icon(ox + 22, oy + 22, &IC_DRIVE, 3, C_OR);
        g_textb(ox + 64, oy + 24, T(S_SEL_DRIVE), 3, C_OR);
        g_hdash(ox + 20, oy + 62, w - 40, 2, 2, 4, (int)(t * 12), C_ORDD);
        btn_frame(ox + w - 48, oy + 18, 30, 30, ID_OV_CLOSE, C_OR, 0x0D0703, NULL, 2, &IC_CLOSE);
        int y = oy + 76;
        if (!n) {
            g_textc(ox + w / 2, y + 8, T(S_NO_DRIVES), 2, C_OR);
            g_textc(ox + w / 2, y + 36, T(S_NO_DRIVES_HINT), 2, C_ORD);
        }
        for (int i = 0; i < n; i++) {
            DiskInfo *d = &A.disks[i];
            int id = ID_DRV0 + i, on = i == A.sel;
            double ra = eoc((now - ovT) * 4 - i * 0.12);
            int rx = ox + 20 + (int)((1 - ra) * 40);
            int a0 = G.a; G.a = (int)(a0 * ra);
            float hvv = H(id);
            uint32_t c = d->bus >= BUS_SATA ? C_RED : C_OR;
            g_fillch(rx, y, w - 40, 36, 4, on ? C_ORDD : mixc(0x0D0703, C_ORDD, (int)(hvv * 200)));
            g_framech(rx, y, w - 40, 36, 2, 4, mixc(c, C_ORL, (int)(hvv * 200)));
            wchar_t s[128], sz[32], m[40];
            fmt_size(sz, 32, d->size); ellipsize(m, d->model, 20);
            g_fill(rx + 10, y + 9, 48, 18, c);
            g_textc(rx + 34, y + 11, busname(d->bus), 2, C_BG);
            swprintf(s, 128, L"%ls", m);
            g_text(rx + 70, y + 11, s, 2, c);
            swprintf(s, 128, L"%ls %ls", d->letters, sz);
            g_textr(rx + w - 54, y + 11, s, 2, c);
            G.a = a0;
            hit(rx, y, w - 40, 36, id);
            y += 42;
        }
        if (!n) y += 84;
        btn_frame(ox + w / 2 - 90, oy + h - 50, 180, 34, ID_OV_REFRESH, C_OR, 0x0D0703, T(S_REFRESH), 2, &IC_REFRESH);
    } else {
        int w = 520, h = 262, isfmt = overlay == 3;
        overlay_box(WIN_W / 2, 250, w, h, a, C_RED, &ox, &oy);
        hit(ox, oy, w, h, ID_NONE);
        int blink = ((int)(t * 3)) & 1;
        g_icon(ox + w / 2 - 27, oy + 22, &IC_WARN, 6, blink ? C_RED : mixc(C_RED, C_BG, 80));
        g_textb(ox + w / 2 - g_textw(T(S_CONFIRM_T), 3) / 2 - 4, oy + 80, T(S_CONFIRM_T), 3, C_RED);
        g_textc(ox + w / 2, oy + 116, T(isfmt ? S_CONFIRM_FMT : S_CONFIRM_1), 2, C_OR);
        if (!isfmt) g_textc(ox + w / 2, oy + 138, T(S_CONFIRM_2), 2, C_OR);
        DiskInfo *d = seldisk();
        if (d) {
            wchar_t s[128], sz[32], m[32]; fmt_size(sz, 32, d->size); ellipsize(m, d->model, 18);
            swprintf(s, 128, L"%ls %ls %ls", busname(d->bus), m, sz);
            g_textc(ox + w / 2, oy + 166, s, 2, C_ORL);
        }
        btn_frame(ox + 40, oy + h - 62, 200, 42, ID_CONF_NO, C_OR, 0x0D0703, T(S_CANCEL), 2, NULL);
        btn_frame(ox + w - 240, oy + h - 62, 200, 42, ID_CONF_YES, C_RED, C_REDD, T(isfmt ? S_YES_FORMAT : S_YES_FLASH), 2, NULL);
    }
    G = save;
}

void ui_init(void) { font_init(); A.sel = -1; tab = 0; ui_set_status(ST_INFO, L"%ls", T(S_NO_IMAGE)); }

void ui_frame(double t, double dt, int Hh) {
    now = t;
    if (bootT0 < 0) bootT0 = t;
    double since = t - bootT0;
    nhits = 0;
    G.a = 256; G.ox = G.oy = 0; g_noclip();
    g_fill(0, 0, WIN_W, Hh, C_BG);

    busyA = approach(busyA, (A.busy || A.result != RES_NONE) ? 1 : 0, 7, dt);
    ovA = approach(ovA, overlay ? 1 : 0, 12, dt);
    plugA = approach(plugA, seldisk() ? 1 : 0, 9, dt);
    logsA = approach(logsA, logsOpen ? 1 : 0, 10, dt);
    for (int i = 0; i < ID_MAX; i++) hv[i] = (float)approach(hv[i], i == hoverId ? 1 : 0, 16, dt);

    double boot = eoc(since / 0.7);
    g_framech(4, 4, WIN_W - 8, Hh - 8, 2, 10, C_ORDD);
    {
        float h1 = H(ID_MIN), h2 = H(ID_CLOSE);
        if (h1 > 0.01f) { G.a = (int)(h1 * 256); g_fill(782, 12, 30, 26, C_ORDD); G.a = 256; }
        if (h2 > 0.01f) { G.a = (int)(h2 * 256); g_fill(816, 12, 30, 26, 0x6A1A10); G.a = 256; }
        g_icon(790, 18, &IC_MIN, 2, C_OR); hit(782, 12, 30, 26, ID_MIN);
        g_icon(824, 18, &IC_CLOSE, 2, h2 > 0.5f ? C_RED : C_OR); hit(816, 12, 30, 26, ID_CLOSE);
        g_textb(32, 18, APP_NAME, 2, C_ORD);
        g_icon(150, 20, &IC_USB, 2, C_ORDD);
    }

    int shx = 0;
    if (t - shakeT < 0.5) shx = (int)lround(sin((t - shakeT) * 60) * 10 * (1 - (t - shakeT) / 0.5));
    G.ox = shx;

    int px = 28, py = 42, pw = 804, ph = 404;
    Canvas sv = G;
    g_clip(px, py, pw, ph);
    draw_bg(px, py, pw, ph);
    G.cx0 = sv.cx0; G.cy0 = sv.cy0; G.cx1 = sv.cx1; G.cy1 = sv.cy1;
    {
        int lw = (int)(pw * boot), lh = (int)(ph * boot);
        g_fill(px, py, lw, 2, C_OR); g_fill(px + pw - lw, py + ph - 2, lw, 2, C_OR);
        g_fill(px, py + ph - lh, 2, lh, C_OR); g_fill(px + pw - 2, py, 2, lh, C_OR);
    }
    g_textr(px + pw - 12, py + 10, L"V" APP_VERSION, 1, C_ORD);

    double content = eoc((since - 0.35) / 0.6);
    double bA = eoc(busyA);
    lcd_render(t, since, dt);

    g_clip(px + 2, py + 2, pw - 4, ph - 4);
    G.a = (int)(256 * content * (1 - bA));
    if (G.a > 4) left_panel(56 - (int)(bA * 360) - (int)((1 - content) * 30), py + 30);

    G.a = (int)(256 * content * (1 - bA));
    if (G.a > 4) {
        g_textb(446, py + 30, APP_NAME, 4, C_OR);
        DiskInfo *d = seldisk();
        int cx = 668;
        if (d) {
            int blink = (int)((t - 0) * 1.2) % 6 != 0;
            g_fill(cx, py + 30, 104, 14, C_GRND);
            g_text(cx + 4, py + 34, T(S_CONNECTED), 1, C_GRN);
            if (blink) g_icon(cx + 82, py + 33, &IC_USB, 1, C_GRN);
            wchar_t s[40]; swprintf(s, 40, L"DISK %d %ls", d->num, d->letters);
            g_fill(cx, py + 48, 104, 14, C_GRND);
            g_text(cx + 4, py + 52, s, 1, C_GRN);
        } else {
            g_rect(cx, py + 30, 104, 14, 1, C_ORDD);
            g_text(cx + 4, py + 34, L3(L"НЕТ НОСИТЕЛЯ", L"NO DRIVE", L"无设备"), 1, C_ORD);
        }
    }
    G.a = (int)(256 * bA);
    if (G.a > 4) {
        int tt = A.jobType == JB_BACKUP ? S_TITLE_BACKUP : A.jobType == JB_FORMAT ? S_TITLE_FORMAT : A.jobType == JB_HASH ? S_TITLE_HASH : S_TITLE_WRITE;
        const wchar_t *title = A.result == RES_OK ? T(S_DONE) : A.result == RES_ERR ? T(S_ERROR) : A.result == RES_CANCEL ? T(S_CANCELLED) : T(tt);
        uint32_t tc = A.result == RES_OK ? C_GRN : A.result == RES_ERR ? C_RED : C_OR;
        g_textb(430 - (g_textw(title, 4) + (int)wcslen(title) * 2) / 2, py + 22 - (int)((1 - bA) * 20), title, 4, tc);
    }

    G.a = (int)(256 * content);
    int dcx = (int)(616 + (430 - 616) * bA), dy = py + 78 + (int)(bA * 0);
    if (G.a > 4) device(dcx, dy - (int)((1 - content) * 20), t, seldisk() ? C_OR : C_ORD, seldisk() != NULL);

    G.a = (int)(256 * content * (1 - bA));
    if (G.a > 4) {
        int bx = 478, by = py + 270, bw = 276, bh = 56;
        int en = can_flash();
        if (en) {
            float hvv = H(ID_FLASH);
            int press = pressId == ID_FLASH && hoverId == ID_FLASH;
            double pulse = 0.5 + 0.5 * sin(t * 3.2);
            uint32_t fill = mixc(C_GRND, 0x1C6A26, (int)(pulse * 70 + hvv * 150));
            int yy = by + press * 2;
            for (int k = 1; k <= 3; k++) { int a0 = G.a; G.a = (int)(a0 * (0.10 + 0.10 * pulse) / k); g_framech(bx - k * 3, yy - k * 3, bw + k * 6, bh + k * 6, 3, 8 + k * 3, C_GRN); G.a = a0; }
            g_fillch(bx, yy, bw, bh, 8, fill);
            g_framech(bx, yy, bw, bh, 3, 8, mixc(C_GRN, C_GRNL, (int)(hvv * 256)));
            const wchar_t *s = T(S_FLASH);
            g_textb(bx + bw / 2 - (g_textw(s, 4) + (int)wcslen(s) * 2) / 2, yy + 14, s, 4, mixc(C_GRN, C_GRNL, (int)(hvv * 256)));
            hit(bx, by, bw, bh, ID_FLASH);
        } else {
            g_fillch(bx, by, bw, bh, 8, 0x120903);
            g_framech(bx, by, bw, bh, 3, 8, C_ORDD);
            const wchar_t *s = T(S_FLASH);
            g_textb(bx + bw / 2 - (g_textw(s, 4) + (int)wcslen(s) * 2) / 2, by + 14, s, 4, C_ORDD);
        }
        const wchar_t *l1 = T(S_PICK_IMG), *l2 = T(S_PICK_DRIVE);
        int w1 = g_textw(l1, 2), w2 = g_textw(l2, 2), gap = 24, lx = 616 - (w1 + w2 + gap) / 2, ly = py + 344;
        underline_text(lx, ly, l1, 2, mixc(C_GRN, C_GRNL, (int)(H(ID_LINK_IMG) * 256)), 0);
        hit(lx - 4, ly - 4, w1 + 8, 26, ID_LINK_IMG);
        underline_text(lx + w1 + gap, ly, l2, 2, mixc(C_OR, C_ORL, (int)(H(ID_LINK_DRV) * 256)), 0);
        hit(lx + w1 + gap - 4, ly - 4, w2 + 8, 26, ID_LINK_DRV);
    }

    G.a = (int)(256 * bA);
    if (G.a > 4) {
        double p = A.total ? (double)A.done / (double)A.total : 0;
        if (A.result == RES_OK) p = 1;
        int by = py + 272 + (int)((1 - bA) * 30);
        progress_bar(230, by, 400, 50, p, t);
        wchar_t s[160], sp[48] = L"", et[48] = L"";
        int phs = A.phase == PH_VERIFY ? S_VERIFYING : A.phase == PH_COPY ? S_COPYING : A.phase == PH_SPLIT ? S_SPLITTING :
                 A.phase == PH_PREP ? S_PREPARING : A.phase == PH_FINISH ? S_FINISHING : A.phase == PH_READ ? S_READING :
                 A.phase == PH_HASH ? S_HASHING : A.phase == PH_FORMAT ? S_FORMATTING : S_WRITING;
        if (A.result != RES_NONE) {
            wcsncpy(s, A.jobMsg, 159); s[159] = 0;
            if (!s[0]) wcscpy(s, T(A.result == RES_OK ? S_DONE : S_ERROR));
        } else {
            if (A.speed > 0.05) swprintf(sp, 48, L" · %.1f %ls", A.speed, T(S_SPEED));
            if (A.eta > 0.5 && A.eta < 360000) swprintf(et, 48, L" · %ls %d:%02d", T(S_LEFT), (int)A.eta / 60, (int)A.eta % 60);
            swprintf(s, 160, L"%ls%ls%ls", T(phs), sp, et);
        }
        wchar_t s2[70]; ellipsize(s2, s, 64);
        uint32_t sc = A.result == RES_ERR ? C_RED : A.result == RES_OK ? C_GRN : C_OR;
        g_textc(430, by + 64, s2, 2, sc);
        if (A.result == RES_NONE) {
            if (A.busy) btn_frame(370, by + 92, 120, 32, ID_CANCEL, C_OR, 0x0D0703, T(S_CANCEL), 2, NULL);
        } else btn_frame(370, by + 92, 120, 32, ID_RESULT_OK, A.result == RES_OK ? C_GRN : C_OR, A.result == RES_OK ? C_GRND : 0x0D0703, T(S_OKBTN), 2, NULL);
    }

    G.a = 256;
    for (int i = 0; i < nparts; i++) {
        Part *p = &parts[i];
        p->life -= (float)dt; p->vy += (float)(620 * dt); p->vx *= (float)(1 - 1.2 * dt);
        p->x += (float)(p->vx * dt); p->y += (float)(p->vy * dt);
        if (p->life <= 0 || p->y > py + ph) { parts[i--] = parts[--nparts]; continue; }
        G.a = p->life < 0.5f ? (int)(p->life * 512) : 256;
        g_fill((int)p->x, (int)p->y, p->s, p->s, p->c);
    }
    G.a = 256;
    G.cx0 = sv.cx0; G.cy0 = sv.cy0; G.cx1 = sv.cx1; G.cy1 = sv.cy1;
    G.ox = 0;

    G.a = (int)(256 * content);
    {
        int y = 456;
        float hvv = H(ID_LOGS);
        g_fillch(28, y, 108, 40, 4, mixc(C_BG, C_ORDD, (int)(hvv * 200)));
        g_framech(28, y, 108, 40, 2, 4, C_OR);
        g_icon(42, y + 16, logsOpen ? &IC_CHEVU : &IC_CHEVD, 2, C_OR);
        g_text(64, y + 13, T(S_LOGS), 2, C_OR);
        hit(28, y, 108, 40, ID_LOGS);
        int sk = A.busy ? ST_WARN : A.statusKind;
        uint32_t bc = sk == ST_ERR ? C_REDD : sk == ST_OK ? 0x0C2A0E : C_BAR;
        uint32_t tc = sk == ST_ERR ? C_RED : sk == ST_OK ? C_GRN : sk == ST_WARN ? C_YEL : C_OR;
        g_fill(148, y, 684, 40, bc);
        g_icon(160, y + 11, sk == ST_WARN || sk == ST_ERR ? &IC_WARN : sk == ST_OK ? &IC_CHECK : &IC_INFO, 2, tc);
        const wchar_t *st = A.busy ? T(S_DONT_UNPLUG) : A.status;
        int n = (int)((t - A.statusT) * 70);
        wchar_t e[64]; ellipsize(e, st, 52);
        int ex = g_textn(190, y + 13, e, n, 2, tc);
        if (n < (int)wcslen(e) || ((int)(t * 2.5)) & 1) g_fill(ex, y + 13, 10, 14, tc);
    }

    if (Hh > WIN_H0 + 8) {
        int ly = 508, lh = Hh - 508 - 18;
        g_clip(0, 0, WIN_W, Hh - 10);
        g_fill(28, ly, 804, lh, 0x080402);
        g_rect(28, ly, 804, lh, 2, C_ORDD);
        hit(28, ly, 804, lh, ID_LOGAREA);
        int lines = (lh - 34) / 18, cnt = log_count();
        if (logScroll > cnt - lines) logScroll = cnt - lines;
        if (logScroll < 0) logScroll = 0;
        int first = cnt - lines - logScroll; if (first < 0) first = 0;
        Canvas s2 = G;
        g_clip(32, ly + 4, 796, lh - 30);
        for (int i = 0; i < lines && first + i < cnt; i++) {
            const wchar_t *l = log_line(first + i);
            uint32_t c = wcsstr(l, L"[ERR]") ? C_RED : wcsstr(l, L"[ OK]") ? C_GRN : C_OR;
            wchar_t e[72]; ellipsize(e, l, 66);
            g_text(40, ly + 10 + i * 18, e, 2, mixc(C_ORD, c, 200));
        }
        G.cx0 = s2.cx0; G.cy0 = s2.cy0; G.cx1 = s2.cx1; G.cy1 = s2.cy1;
        const wchar_t *ol = T(S_OPEN_LOG);
        int ow = g_textw(ol, 1);
        underline_text(430 - ow / 2, ly + lh - 18, ol, 1, mixc(C_OR, C_ORL, (int)(H(ID_LOG_OPEN) * 256)), 0);
        hit(430 - ow / 2 - 6, ly + lh - 22, ow + 12, 18, ID_LOG_OPEN);
        g_noclip();
    }

    draw_overlay(Hh, t);
    if (mx >= 0) hoverId = ui_hit(mx, my);
}

void ui_set_status(int kind, const wchar_t *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    wchar_t s[256]; vswprintf(s, 256, fmt, ap); va_end(ap);
    if (wcscmp(s, A.status) || kind != A.statusKind) { wcscpy(A.status, s); A.statusKind = kind; A.statusT = now; }
}
void ui_job_finished(int result) {
    A.result = result;
    if (result == RES_OK) { doneT = now; burst(430, 200, 90); burst(250, 260, 30); burst(610, 260, 30); plat_beep(1); ui_set_status(ST_OK, L"%ls", A.jobMsg[0] ? A.jobMsg : T(S_DONE)); }
    else if (result == RES_ERR) { shakeT = now; plat_beep(0); ui_set_status(ST_ERR, L"%ls", A.jobMsg); }
    else ui_set_status(ST_WARN, L"%ls", T(S_CANCELLED));
}
static void ready_status(void) {
    DiskInfo *d = seldisk();
    if (!A.hasImage) ui_set_status(ST_INFO, L"%ls", T(S_NO_IMAGE));
    else if (!d) ui_set_status(ST_INFO, L"%ls", T(S_NO_DRIVE));
    else if (A.mode == MODE_RAW && A.imgExact && A.imgOutSize > d->size) ui_set_status(ST_ERR, L"%ls", T(S_TOO_BIG));
    else ui_set_status(ST_OK, L"%ls", T(S_READY));
}
void ui_image_changed(void) { ready_status(); }
void ui_drives_changed(void) { ready_status(); }
int ui_logs_open(void) { return logsOpen; }
double ui_logs_anim(void) { return logsA; }

void ui_mouse_move(int x, int y) { mx = x; my = y; hoverId = ui_hit(x, y); }
void ui_mouse_down(int x, int y) { mx = x; my = y; pressId = ui_hit(x, y); }
static void action(int id);
void ui_mouse_up(int x, int y) {
    int id = ui_hit(x, y);
    if (id && id == pressId) action(id);
    pressId = 0;
}
void ui_wheel(int d) { logScroll += d > 0 ? 3 : -3; if (logScroll < 0) logScroll = 0; }

static void open_overlay(int o) { overlay = o; ovT = now; ovA = 0; }

void ui_key(int vk) {
    if (vk == 27) { if (overlay) overlay = 0; else if (A.result != RES_NONE && !A.busy) A.result = RES_NONE; }
    else if (vk == 13) {
        if (overlay == 2 || overlay == 3) action(ID_CONF_YES);
        else if (!overlay && can_flash() && A.result == RES_NONE) action(ID_FLASH);
        else if (A.result != RES_NONE && !A.busy) action(ID_RESULT_OK);
    } else if (vk == 'O') { if (!A.busy) plat_pick_image(); }
    else if (vk == 0x74) plat_refresh_drives();
    else if (vk == 'L') action(ID_LOGS);
    else if (vk == 'D') { if (!A.busy) action(ID_LINK_DRV); }
    else if (vk == 9) { if (!A.busy && !overlay) tab = (tab + 1) % 3; }
}

static void action(int id) {
    if (A.busy && id != ID_CANCEL && id != ID_LOGS && id != ID_MIN && id != ID_CLOSE && id != ID_LOG_OPEN) return;
    switch (id) {
    case ID_MIN: plat_minimize(); break;
    case ID_CLOSE: plat_close(); break;
    case ID_TAB0: case ID_TAB1: case ID_TAB2: tab = id - ID_TAB0; break;
    case ID_ROW_IMG: case ID_LINK_IMG: plat_pick_image(); break;
    case ID_ROW_DRV: case ID_LINK_DRV: plat_refresh_drives(); open_overlay(1); break;
    case ID_FLASH: if (can_flash()) open_overlay(2); break;
    case ID_LOGS: logsOpen = !logsOpen; plat_set_logs(logsOpen); break;
    case ID_CANCEL: plat_cancel(); break;
    case ID_RESULT_OK: A.result = RES_NONE; ready_status(); break;
    case ID_OPT_VERIFY: A.verify = !A.verify; plat_save_settings(); break;
    case ID_OPT_ALL: A.showAll = !A.showAll; plat_save_settings(); plat_refresh_drives(); break;
    case ID_OPT_SOUND: A.sound = !A.sound; plat_save_settings(); if (A.sound) plat_beep(1); break;
    case ID_LANG_RU: case ID_LANG_EN: case ID_LANG_ZH: A.lang = id - ID_LANG_RU; plat_save_settings(); ready_status(); break;
    case ID_ISO_AUTO: case ID_ISO_RAW: case ID_ISO_FILES:
        A.isoMode = id - ID_ISO_AUTO; plat_save_settings();
        if (A.hasImage && A.imgIso && A.imgKind == 0) A.mode = A.isoMode == 1 ? MODE_RAW : A.isoMode == 2 ? MODE_FILES : (A.imgHybrid ? MODE_RAW : MODE_FILES);
        break;
    case ID_TOOL_BACKUP: plat_start_tool(0); break;
    case ID_TOOL_FORMAT: open_overlay(3); break;
    case ID_TOOL_HASH: plat_start_tool(2); break;
    case ID_OV_BG: case ID_OV_CLOSE: case ID_CONF_NO: overlay = 0; break;
    case ID_OV_REFRESH: plat_refresh_drives(); ovT = now; break;
    case ID_CONF_YES: {
        int o = overlay; overlay = 0;
        if (o == 2) plat_start_flash(); else if (o == 3) plat_start_tool(1);
        break;
    }
    case ID_LOG_OPEN: plat_open_log(); break;
    default:
        if (id >= ID_DRV0 && id < ID_DRV0 + 32) { A.sel = id - ID_DRV0; overlay = 0; ready_status(); }
    }
}
