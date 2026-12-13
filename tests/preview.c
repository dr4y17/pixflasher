#include "../src/app.h"
#include "../src/gfx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

static wchar_t logs[64][200];
static int nl;
void log_add(const wchar_t *tag, const wchar_t *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    wchar_t m[160]; vswprintf(m, 160, fmt, ap); va_end(ap);
    swprintf(logs[nl % 64], 200, L"[12:%02d:%02d] [%ls] %ls", nl / 6, (nl * 7) % 60, tag, m);
    nl++;
}
int log_count(void) { return nl < 64 ? nl : 64; }
const wchar_t *log_line(int i) { return logs[i]; }
void plat_minimize(void) {}
void plat_close(void) {}
void plat_pick_image(void) {}
void plat_refresh_drives(void) {}
void plat_start_flash(void) {}
void plat_start_tool(int t) { (void)t; }
void plat_cancel(void) {}
void plat_open_log(void) {}
void plat_save_settings(void) {}
void plat_set_logs(int o) { (void)o; }
void plat_beep(int ok) { (void)ok; }

static uint32_t fb[WIN_W * (WIN_H0 + LOGS_H)];
static const char *outdir;
static double Tm;
static int animOn, animN, animH = WIN_H0;
static double animNext;

static void save(const char *name, int h) {
    char fn[512]; snprintf(fn, sizeof fn, "%s/%s.ppm", outdir, name);
    FILE *f = fopen(fn, "wb");
    fprintf(f, "P6 %d %d 255\n", WIN_W, h);
    for (int i = 0; i < WIN_W * h; i++) { uint32_t c = fb[i]; fputc(c >> 16, f); fputc((c >> 8) & 255, f); fputc(c & 255, f); }
    fclose(f);
}
static void run(double dur, int h) {
    for (double e = 0; e < dur; e += 1 / 60.0) {
        Tm += 1 / 60.0;
        g_init(fb, WIN_W, h);
        ui_frame(Tm, 1 / 60.0, h);
        if (animOn && Tm >= animNext) { char n[32]; snprintf(n, 32, "anim_%04d", animN++); save(n, h); animNext += 1 / 15.0; }
    }
}
static void setup_image(void) {
    A.hasImage = 1;
    wcscpy(A.imgName, L"ubuntu-24.04.1-desktop-amd64.iso");
    A.imgFileSize = A.imgOutSize = 6114656256ull; A.imgExact = 1; A.imgIso = 1; A.imgHybrid = 1; A.imgPT = 1;
    wcscpy(A.isoLabel, L"UBUNTU 24.04.1 LTS AMD64");
}
static void setup_drives(void) {
    A.ndisks = 2;
    A.disks[0] = (DiskInfo){3, 31914983424ull, BUS_USB, 1, 512, L"SanDisk Ultra USB 3.0", L"E:"};
    A.disks[1] = (DiskInfo){4, 15931539456ull, BUS_SD, 1, 512, L"Generic SD/MMC", L"F:"};
    A.sel = 0;
}
static void write_phase(double from, double to, double dur) {
    A.busy = 1; A.jobType = JB_WRITE; A.phase = PH_WRITE; A.total = 1000; A.speed = 38.4;
    for (double e = 0; e < dur; e += 1 / 15.0) {
        double p = from + (to - from) * e / dur;
        A.done = (uint64_t)(p * 1000); A.eta = (1 - p) * 160;
        run(1 / 15.0, animH);
    }
}

int main(int argc, char **argv) {
    outdir = argc > 1 ? argv[1] : ".";
    A.lang = 1; A.verify = 1; A.sound = 1;
    ui_init();
    for (int i = 0; i < 6; i++) log_add(L"DSK", L"Disk %d enumerated", i);

    animOn = 1;
    run(3.0, WIN_H0);
    setup_image(); ui_image_changed(); run(1.5, WIN_H0);
    setup_drives(); ui_drives_changed(); run(2.0, WIN_H0);
    ui_key(13); run(1.2, WIN_H0); ui_key(27); run(0.3, WIN_H0);
    write_phase(0, 1, 3.0);
    A.phase = PH_VERIFY; write_phase(0, 1, 1.0);
    A.busy = 0; A.done = A.total; wcscpy(A.jobMsg, L"Written 5.69 GB, verified"); ui_job_finished(RES_OK);
    run(2.5, WIN_H0);
    animOn = 0;

    memset(&A, 0, sizeof A); A.lang = 1; ui_init(); Tm += 10; run(3, WIN_H0); save("empty_en", WIN_H0);
    for (int L = 0; L < 3; L++) {
        static const char *sfx[] = {"ru", "en", "zh"};
        char n[64];
        memset(&A, 0, sizeof A); A.lang = L; ui_init(); Tm += 10; A.verify = 1; A.sound = 1;
        setup_image(); setup_drives(); ui_image_changed();
        run(3, WIN_H0); snprintf(n, 64, "ready_%s", sfx[L]); save(n, WIN_H0);
        ui_key('D'); run(0.6, WIN_H0); snprintf(n, 64, "drives_%s", sfx[L]); save(n, WIN_H0); ui_key(27); run(0.4, WIN_H0);
        ui_key(13); run(0.6, WIN_H0); snprintf(n, 64, "confirm_%s", sfx[L]); save(n, WIN_H0); ui_key(27); run(0.4, WIN_H0);
        ui_key(9); run(0.4, WIN_H0); snprintf(n, 64, "settings_%s", sfx[L]); save(n, WIN_H0);
        ui_key(9); run(0.4, WIN_H0); snprintf(n, 64, "tools_%s", sfx[L]); save(n, WIN_H0); ui_key(9);
        A.busy = 1; A.jobType = JB_WRITE; A.phase = PH_WRITE; A.total = 100; A.done = 42; A.speed = 34.2; A.eta = 83;
        run(1.5, WIN_H0); snprintf(n, 64, "write_%s", sfx[L]); save(n, WIN_H0);
        A.busy = 0; A.done = 100;
        wcscpy(A.jobMsg, L == 0 ? L"Записано 5.69 GB, проверка пройдена" : L == 1 ? L"Written 5.69 GB, verified" : L"已写入 5.69 GB，校验通过");
        ui_job_finished(RES_OK); run(0.5, WIN_H0); snprintf(n, 64, "done_%s", sfx[L]); save(n, WIN_H0);
        run(3, WIN_H0); A.result = RES_NONE;
        wcscpy(A.jobMsg, L == 0 ? L"Ошибка записи @1048576: устройство не готово" : L == 1 ? L"Write failed @1048576: device not ready" : L"写入失败 @1048576：设备未就绪");
        A.done = 63; ui_job_finished(RES_ERR); run(0.3, WIN_H0); snprintf(n, 64, "error_%s", sfx[L]); save(n, WIN_H0);
        A.result = RES_NONE; run(1, WIN_H0);
        ui_key('L'); run(1, WIN_H0 + LOGS_H); snprintf(n, 64, "logs_%s", sfx[L]); save(n, WIN_H0 + LOGS_H); ui_key('L');
    }
    return 0;
}
