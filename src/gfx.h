#pragma once
#include <stdint.h>
#include <wchar.h>

typedef struct {
    uint32_t *px; int w, h;
    int cx0, cy0, cx1, cy1;
    int a;
    int ox, oy;
} Canvas;

extern Canvas G;

void g_init(uint32_t *px, int w, int h);
void g_clip(int x, int y, int w, int h);
void g_noclip(void);
void g_px(int x, int y, uint32_t c);
void g_fill(int x, int y, int w, int h, uint32_t c);
void g_rect(int x, int y, int w, int h, int t, uint32_t c);
void g_fillch(int x, int y, int w, int h, int ch, uint32_t c);
void g_framech(int x, int y, int w, int h, int t, int ch, uint32_t c);
void g_hdash(int x, int y, int w, int t, int on, int off, int phase, uint32_t c);
void g_vdash(int x, int y, int h, int t, int on, int off, int phase, uint32_t c);
void g_line(int x0, int y0, int x1, int y1, int t, uint32_t c);
void g_dim(uint32_t c, int alpha);

void font_init(void);
int  g_textw(const wchar_t *s, int sc);
void g_text(int x, int y, const wchar_t *s, int sc, uint32_t c);
void g_textb(int x, int y, const wchar_t *s, int sc, uint32_t c);
void g_textc(int cx, int y, const wchar_t *s, int sc, uint32_t c);
void g_textr(int rx, int y, const wchar_t *s, int sc, uint32_t c);
int  g_textn(int x, int y, const wchar_t *s, int n, int sc, uint32_t c);
const uint8_t *font_glyph(wchar_t ch);
typedef void (*FillFn)(int x, int y, int w, int h, uint32_t c);
int font_char(int x, int y, wchar_t ch, int sc, int bw, uint32_t c, FillFn fill);
int font_adv(wchar_t ch, int sc);

typedef struct { int w, h; const char *rows[16]; } Icon;
void g_icon(int x, int y, const Icon *ic, int sc, uint32_t c);
extern const Icon IC_INFO, IC_GEAR, IC_TOOLS, IC_CHEVD, IC_CHEVU, IC_CLOSE, IC_MIN, IC_USB,
                  IC_CHECK, IC_WARN, IC_FILE, IC_DRIVE, IC_ARROWR, IC_REFRESH, IC_BACK, IC_HASH;

static inline uint32_t mixc(uint32_t a, uint32_t b, int t  ) {
    uint32_t rb = ((a & 0xFF00FF) * (256 - t) + (b & 0xFF00FF) * t) >> 8 & 0xFF00FF;
    uint32_t g  = ((a & 0x00FF00) * (256 - t) + (b & 0x00FF00) * t) >> 8 & 0x00FF00;
    return rb | g;
}
