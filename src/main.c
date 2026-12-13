#define COBJMACROS
#include <windows.h>
#include <shellapi.h>
#include <commdlg.h>
#include <dbt.h>
#include <shobjidl.h>
#include <mmsystem.h>
#include <stdio.h>
#include <math.h>
#include "app.h"
#include "gfx.h"
#include "disk.h"
#include "decomp.h"

extern HWND g_hwnd;
extern volatile int g_jobres;
int  job_probe(const wchar_t *path);
int  job_start(int type, DiskInfo *d, const wchar_t *outPath);
void job_cancel(void);
void job_join(void);
void job_tick(double dt);
#define WM_JOBDONE (WM_APP + 1)

static uint32_t *fbpx; static HBITMAP fbbmp; static HDC fbdc;
static int scale = 1, curH = WIN_H0;
static LARGE_INTEGER qpf, qp0;
static double lastT;
static ITaskbarList3 *taskbar;
static UINT taskbarMsg;
static wchar_t iniPath[MAX_PATH];

#define LOGMAX 4000
static wchar_t *logs[LOGMAX]; static int logN, logHead;
static CRITICAL_SECTION logCs;
void log_add(const wchar_t *tag, const wchar_t *fmt, ...) {
    wchar_t m[400], l[480];
    va_list ap; va_start(ap, fmt); vswprintf(m, 400, fmt, ap); va_end(ap);
    SYSTEMTIME st; GetLocalTime(&st);
    swprintf(l, 480, L"[%02d:%02d:%02d] [%ls] %ls", st.wHour, st.wMinute, st.wSecond, tag, m);
    EnterCriticalSection(&logCs);
    int i = (logHead + logN) % LOGMAX;
    if (logN == LOGMAX) { free(logs[logHead]); logHead = (logHead + 1) % LOGMAX; i = (logHead + logN - 1) % LOGMAX; } else logN++;
    logs[i] = _wcsdup(l);
    LeaveCriticalSection(&logCs);
}
int log_count(void) { return logN; }
const wchar_t *log_line(int i) { return logs[(logHead + i) % LOGMAX]; }

static void load_settings(void) {
    GetModuleFileNameW(NULL, iniPath, MAX_PATH);
    wchar_t *d = wcsrchr(iniPath, L'.'); if (d) wcscpy(d, L".ini");
    int pl = PRIMARYLANGID(GetUserDefaultUILanguage()), def = pl == LANG_RUSSIAN ? 0 : pl == LANG_CHINESE ? 2 : 1;
    A.verify = GetPrivateProfileIntW(L"pixflash", L"verify", 1, iniPath);
    A.showAll = 0;
    A.sound = GetPrivateProfileIntW(L"pixflash", L"sound", 1, iniPath);
    A.lang = GetPrivateProfileIntW(L"pixflash", L"lang", def, iniPath);
    A.isoMode = GetPrivateProfileIntW(L"pixflash", L"iso", 0, iniPath);
}
void plat_save_settings(void) {
    wchar_t v[8];
    swprintf(v, 8, L"%d", A.verify); WritePrivateProfileStringW(L"pixflash", L"verify", v, iniPath);
    swprintf(v, 8, L"%d", A.sound); WritePrivateProfileStringW(L"pixflash", L"sound", v, iniPath);
    swprintf(v, 8, L"%d", A.lang); WritePrivateProfileStringW(L"pixflash", L"lang", v, iniPath);
    swprintf(v, 8, L"%d", A.isoMode); WritePrivateProfileStringW(L"pixflash", L"iso", v, iniPath);
}

static BYTE wavOk[44 + 22050], wavErr[44 + 22050];
static void synth(BYTE *w, const float *notes, int n, float dur) {
    int rate = 22050, len = 0;
    BYTE *d = w + 44;
    for (int k = 0; k < n; k++) {
        int ns = (int)(rate * dur);
        for (int i = 0; i < ns && len < 22050; i++, len++) {
            float t = (float)i / rate, env = 1.0f - (float)i / ns;
            int sq = fmodf(t * notes[k], 1.0f) < 0.5f ? 1 : -1;
            d[len] = (BYTE)(128 + sq * 34 * env * env);
        }
    }
    memcpy(w, "RIFF", 4); *(DWORD *)(w + 4) = 36 + len; memcpy(w + 8, "WAVEfmt ", 8);
    *(DWORD *)(w + 16) = 16; *(WORD *)(w + 20) = 1; *(WORD *)(w + 22) = 1; *(DWORD *)(w + 24) = rate; *(DWORD *)(w + 28) = rate;
    *(WORD *)(w + 32) = 1; *(WORD *)(w + 34) = 8; memcpy(w + 36, "data", 4); *(DWORD *)(w + 40) = len;
}
void plat_beep(int ok) {
    if (!A.sound) return;
    PlaySoundW((LPCWSTR)(ok ? wavOk : wavErr), NULL, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

void plat_minimize(void) { ShowWindow(g_hwnd, SW_MINIMIZE); }
void plat_close(void) {
    if (A.busy) {
        if (MessageBoxW(g_hwnd, L3(L"Идёт операция. Прервать и выйти?", L"A job is running. Abort it and quit?", L"正在执行任务。中止并退出？"), APP_NAME, MB_YESNO | MB_ICONWARNING) != IDYES) return;
        job_cancel(); job_join();
    }
    DestroyWindow(g_hwnd);
}
static void load_image(const wchar_t *path) {
    if (A.busy) return;
    if (job_probe(path)) { A.result = RES_NONE; ui_image_changed(); }
    else ui_set_status(ST_ERR, L"%ls", L3(L"НЕ УДАЛОСЬ ПРОЧИТАТЬ ОБРАЗ (СМ. ЛОГ)", L"CANNOT READ IMAGE (SEE LOG)", L"无法读取镜像（见日志）"));
}
void plat_pick_image(void) {
    wchar_t f[520] = L"";
    OPENFILENAMEW o = {sizeof o};
    o.hwndOwner = g_hwnd; o.lpstrFile = f; o.nMaxFile = 520;
    o.lpstrFilter = L"Images (*.img *.iso *.bin *.raw *.gz *.xz *.zip *.wic *.dd *.sdcard *.vhd)\0*.img;*.iso;*.bin;*.raw;*.gz;*.xz;*.zip;*.wic;*.dd;*.sdcard;*.hddimg;*.vhd;*.img.gz;*.img.xz\0All files\0*.*\0";
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    if (GetOpenFileNameW(&o)) load_image(f);
}
void plat_refresh_drives(void) {
    if (A.busy) return;
    int prevNum = A.sel >= 0 ? A.disks[A.sel].num : -1; uint64_t prevSize = A.sel >= 0 ? A.disks[A.sel].size : 0;
    int oldN = A.ndisks; DiskInfo old[32]; memcpy(old, A.disks, sizeof old);
    A.ndisks = disk_list(A.disks, 32, A.showAll);
    A.sel = -1;
    for (int i = 0; i < A.ndisks; i++) {
        int seen = 0;
        for (int j = 0; j < oldN; j++) if (old[j].num == A.disks[i].num && old[j].size == A.disks[i].size) seen = 1;
        if (!seen) log_add(L"DSK", L"Disk %d: %ls, %.1f GB, %ls", A.disks[i].num, A.disks[i].model, A.disks[i].size / 1073741824.0, A.disks[i].letters);
        if (A.disks[i].num == prevNum && A.disks[i].size == prevSize) A.sel = i;
    }
    if (A.sel < 0) {
        int cand = -1, n = 0;
        for (int i = 0; i < A.ndisks; i++) if (A.disks[i].bus == BUS_USB || A.disks[i].bus == BUS_SD) { cand = i; n++; }
        if (n == 1) A.sel = cand;
    }
    ui_drives_changed();
}
void plat_start_flash(void) {
    if (A.sel < 0 || !A.hasImage) return;
    DiskInfo *d = &A.disks[A.sel];
    if (A.mode == MODE_RAW && A.imgExact && A.imgOutSize > d->size) { ui_set_status(ST_ERR, L"%ls", T(S_TOO_BIG)); return; }
    log_add(L"JOB", L"Flash %ls → disk %d (%ls)", A.imgName, d->num, d->model);
    job_start(JB_WRITE, d, NULL);
}
void plat_start_tool(int tool) {
    if (tool == 2) { if (A.hasImage) job_start(JB_HASH, NULL, NULL); return; }
    if (A.sel < 0) return;
    DiskInfo *d = &A.disks[A.sel];
    if (tool == 0) {
        wchar_t f[520]; SYSTEMTIME st; GetLocalTime(&st);
        swprintf(f, 520, L"backup_%04d%02d%02d_%02d%02d.img", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
        OPENFILENAMEW o = {sizeof o};
        o.hwndOwner = g_hwnd; o.lpstrFile = f; o.nMaxFile = 520; o.lpstrFilter = L"Disk image (*.img)\0*.img\0"; o.lpstrDefExt = L"img";
        o.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER;
        if (GetSaveFileNameW(&o)) { log_add(L"JOB", L"Backup disk %d → %ls", d->num, f); job_start(JB_BACKUP, d, f); }
    } else { log_add(L"JOB", L"Wipe + FAT32 disk %d", d->num); job_start(JB_FORMAT, d, NULL); }
}
void plat_cancel(void) { job_cancel(); }
void plat_open_log(void) {
    wchar_t p[MAX_PATH]; GetTempPathW(MAX_PATH, p); wcscat(p, L"pixflash.log");
    HANDLE f = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD w; WriteFile(f, "\xEF\xBB\xBF", 3, &w, NULL);
    EnterCriticalSection(&logCs);
    for (int i = 0; i < logN; i++) {
        char u[1500]; int n = WideCharToMultiByte(CP_UTF8, 0, log_line(i), -1, u, 1490, NULL, NULL);
        if (n > 0) { u[n - 1] = '\r'; u[n] = '\n'; WriteFile(f, u, n + 1, &w, NULL); }
    }
    LeaveCriticalSection(&logCs);
    CloseHandle(f);
    ShellExecuteW(g_hwnd, L"open", p, NULL, NULL, SW_SHOWNORMAL);
}
void plat_set_logs(int open) { (void)open; }

static double now_s(void) { LARGE_INTEGER q; QueryPerformanceCounter(&q); return (double)(q.QuadPart - qp0.QuadPart) / qpf.QuadPart; }

static void resize_to(int h) {
    if (h == curH) return;
    curH = h;
    RECT r; GetWindowRect(g_hwnd, &r);
    SetWindowPos(g_hwnd, NULL, 0, 0, WIN_W * scale, h * scale, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void frame(void) {
    double t = now_s(), dt = t - lastT;
    if (dt > 0.1) dt = 0.1;
    if (dt <= 0) dt = 1.0 / 60;
    lastT = t;
    job_tick(dt);
    int want = WIN_H0 + (int)lround(LOGS_H * ui_logs_anim());
    if (abs(want - curH) <= 1) want = ui_logs_open() ? WIN_H0 + LOGS_H : WIN_H0;
    resize_to(want);
    g_init(fbpx, WIN_W, WIN_H0 + LOGS_H);
    ui_frame(t, dt, curH);
    static int lastPct = -2, lastBusy;
    int pct = A.busy && A.total ? (int)(A.done * 100 / A.total) : -1;
    if (pct != lastPct || lastBusy != A.busy) {
        if (taskbar) {
            if (A.busy) { ITaskbarList3_SetProgressState(taskbar, g_hwnd, TBPF_NORMAL); ITaskbarList3_SetProgressValue(taskbar, g_hwnd, pct < 0 ? 0 : pct, 100); }
            else ITaskbarList3_SetProgressState(taskbar, g_hwnd, TBPF_NOPROGRESS);
        }
        wchar_t tt[64];
        if (A.busy && pct >= 0) swprintf(tt, 64, L"%d%% · %ls", pct, APP_NAME); else wcscpy(tt, APP_NAME);
        SetWindowTextW(g_hwnd, tt);
        lastPct = pct; lastBusy = A.busy;
    }
    HDC dc = GetDC(g_hwnd);
    if (scale == 1) BitBlt(dc, 0, 0, WIN_W, curH, fbdc, 0, 0, SRCCOPY);
    else { SetStretchBltMode(dc, COLORONCOLOR); StretchBlt(dc, 0, 0, WIN_W * scale, curH * scale, fbdc, 0, 0, WIN_W, curH, SRCCOPY); }
    ReleaseDC(g_hwnd, dc);
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_NCHITTEST: {
        POINT p; p.x = (short)LOWORD(l); p.y = (short)HIWORD(l);
        ScreenToClient(h, &p);
        int id = ui_hit(p.x / scale, p.y / scale);
        return id ? HTCLIENT : HTCAPTION;
    }
    case WM_NCMOUSEMOVE: ui_mouse_move(-100, -100); return DefWindowProcW(h, m, w, l);
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) { SetCursor(LoadCursor(NULL, IDC_HAND)); return TRUE; }
        SetCursor(LoadCursor(NULL, IDC_ARROW)); return TRUE;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT te = {sizeof te, TME_LEAVE, h, 0}; TrackMouseEvent(&te);
        ui_mouse_move((short)LOWORD(l) / scale, (short)HIWORD(l) / scale); return 0;
    }
    case WM_MOUSELEAVE: ui_mouse_move(-100, -100); return 0;
    case WM_LBUTTONDOWN: SetCapture(h); ui_mouse_down((short)LOWORD(l) / scale, (short)HIWORD(l) / scale); return 0;
    case WM_LBUTTONUP: ReleaseCapture(); ui_mouse_up((short)LOWORD(l) / scale, (short)HIWORD(l) / scale); return 0;
    case WM_MOUSEWHEEL: ui_wheel(GET_WHEEL_DELTA_WPARAM(w)); return 0;
    case WM_KEYDOWN: {
        int ctrl = GetKeyState(VK_CONTROL) < 0;
        if (w == 'O' && !ctrl) return 0;
        if ((w == 'L' || w == 'D') && ctrl) return 0;
        ui_key((int)w); return 0;
    }
    case WM_TIMER:
        if (w == 2) { KillTimer(h, 2); plat_refresh_drives(); }
        else if (!IsIconic(h)) frame();
        return 0;
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); frame(); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_DROPFILES: {
        wchar_t f[520];
        if (DragQueryFileW((HDROP)w, 0, f, 520)) load_image(f);
        DragFinish((HDROP)w);
        SetForegroundWindow(h);
        return 0;
    }
    case WM_DEVICECHANGE:
        if (w == DBT_DEVICEARRIVAL || w == DBT_DEVICEREMOVECOMPLETE || w == DBT_DEVNODES_CHANGED) SetTimer(h, 2, 700, NULL);
        return TRUE;
    case WM_JOBDONE:
        job_join();
        ui_job_finished((int)w);
        if (taskbar) ITaskbarList3_SetProgressState(taskbar, h, (int)w == RES_OK ? TBPF_NOPROGRESS : TBPF_ERROR);
        FlashWindow(h, TRUE);
        SetTimer(h, 2, 1200, NULL);
        return 0;
    case WM_DPICHANGED: {
        int dpi = HIWORD(w); scale = dpi / 96 < 1 ? 1 : dpi / 96;
        RECT *r = (RECT *)l;
        SetWindowPos(h, NULL, r->left, r->top, WIN_W * scale, curH * scale, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_CLOSE: plat_close(); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    default:
        if (m == taskbarMsg && !taskbar) {
            CoCreateInstance(&CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskbarList3, (void **)&taskbar);
            return 0;
        }
    }
    return DefWindowProcW(h, m, w, l);
}

static HANDLE cout; static int coutCon;
static void cprint(const wchar_t *fmt, ...) {
    wchar_t m[1024]; va_list ap; va_start(ap, fmt); vswprintf(m, 1024, fmt, ap); va_end(ap);
    DWORD w;
    if (!cout) return;
    if (coutCon) { WriteConsoleW(cout, m, (DWORD)wcslen(m), &w, NULL); return; }
    char u[3072]; int n = WideCharToMultiByte(CP_UTF8, 0, m, -1, u, sizeof u, NULL, NULL);
    if (n > 1) WriteFile(cout, u, n - 1, &w, NULL);
}
static BOOL WINAPI on_ctrl(DWORD ev) {
    if (A.busy) { cprint(L"\r\ncancelling...\r\n"); job_cancel(); }
    if (ev == CTRL_CLOSE_EVENT) { for (int i = 0; i < 40 && A.busy; i++) Sleep(100); }
    return TRUE;
}
static int cli(int argc, wchar_t **argv) {
    cout = GetStdHandle(STD_OUTPUT_HANDLE);
    int attached = AttachConsole(ATTACH_PARENT_PROCESS);
    if (!cout || cout == INVALID_HANDLE_VALUE || GetFileType(cout) == FILE_TYPE_UNKNOWN) {
        if (!attached) AllocConsole();
        cout = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    }
    DWORD cm; coutCon = GetConsoleMode(cout, &cm) != 0;
    SetConsoleCtrlHandler(on_ctrl, TRUE);
    A.lang = 1; A.verify = 1; A.showAll = 0;
    int yes = 0;
    for (int i = 1; i < argc; i++) {
        if (!wcscmp(argv[i], L"--yes")) yes = 1;
        if (!wcscmp(argv[i], L"--all")) A.showAll = 1;
        if (!wcscmp(argv[i], L"--no-verify")) A.verify = 0;
        if (!wcscmp(argv[i], L"--files")) A.isoMode = 2;
        if (!wcscmp(argv[i], L"--raw")) A.isoMode = 1;
    }
    const wchar_t *cmd = argv[1];
    A.ndisks = disk_list(A.disks, 32, A.showAll);
    if (!wcscmp(cmd, L"--list")) {
        for (int i = 0; i < A.ndisks; i++) {
            DiskInfo *d = &A.disks[i];
            static const wchar_t *bn[] = {L"USB", L"SD", L"SATA", L"NVME", L"VHD", L"OTHER"};
            cprint(L"disk %d\t%-5ls\t%10.2f GB\t%ls\t%ls\r\n", d->num, bn[d->bus], d->size / 1073741824.0, d->model, d->letters);
        }
        if (!A.ndisks) cprint(L"no removable drives (use --all to include fixed disks)\r\n");
        return 0;
    }
    int needDisk = !wcscmp(cmd, L"--write") || !wcscmp(cmd, L"--format") || !wcscmp(cmd, L"--backup");
    int argi = 2;
    if (!wcscmp(cmd, L"--write") || !wcscmp(cmd, L"--hash")) {
        if (argc < 3 || !job_probe(argv[2])) { cprint(L"error: cannot read image\r\n"); for (int i = 0; i < logN; i++) cprint(L"%ls\r\n", log_line(i)); return 2; }
        argi = 3;
    }
    DiskInfo *d = NULL;
    if (needDisk) {
        int num = argc > argi ? _wtoi(argv[argi]) : -1;
        for (int i = 0; i < A.ndisks; i++) if (A.disks[i].num == num) d = &A.disks[i];
        if (!d) { cprint(L"error: disk %d not found (see --list)\r\n", num); return 2; }
        if (!yes) { cprint(L"error: refusing to touch disk %d without --yes\r\n", num); return 3; }
    }
    int type = !wcscmp(cmd, L"--write") ? JB_WRITE : !wcscmp(cmd, L"--format") ? JB_FORMAT : !wcscmp(cmd, L"--backup") ? JB_BACKUP : !wcscmp(cmd, L"--hash") ? JB_HASH : -1;
    if (type < 0) { cprint(L"usage: pixflash [--list] [--write IMG DISK --yes] [--format DISK --yes] [--backup DISK OUT --yes] [--hash IMG]\r\n          options: --all --no-verify --files --raw\r\n"); return 1; }
    if (type == JB_WRITE && A.mode == MODE_RAW && A.imgExact && A.imgOutSize > d->size) { cprint(L"error: image (%llu bytes) is larger than disk %d\r\n", (unsigned long long)A.imgOutSize, d->num); return 5; }
    job_start(type, d, type == JB_BACKUP && argc > argi + 1 ? argv[argi + 1] : NULL);
    static const wchar_t *phn[] = {L"prepare", L"write", L"verify", L"copy", L"split", L"finish", L"read", L"hash", L"format"};
    int lastp = -1, lastph = -1; double t = 0;
    while (A.busy && g_jobres == 0) {
        Sleep(250); t += 0.25; job_tick(0.25);
        int p = A.total ? (int)(A.done * 100 / A.total) : 0;
        if (p / 5 != lastp / 5 || A.phase != lastph) { cprint(L"  %-8ls %3d%%  %.1f MB/s\r\n", phn[A.phase < 9 ? A.phase : 0], p, A.speed); lastp = p; lastph = A.phase; }
    }
    job_join();
    for (int i = 0; i < logN; i++) cprint(L"%ls\r\n", log_line(i));
    static const wchar_t *rn[] = {L"NONE", L"OK", L"ERROR", L"CANCELLED"};
    if (A.jobMsg[0] && _wcsicmp(A.jobMsg, rn[g_jobres & 3])) cprint(L"result: %ls: %ls\r\n", rn[g_jobres & 3], A.jobMsg);
    else cprint(L"result: %ls\r\n", rn[g_jobres & 3]);
    if (A.hash[0]) cprint(L"sha256: %ls\r\n", A.hash);
    return g_jobres == RES_OK ? 0 : g_jobres == RES_CANCEL ? 6 : 4;
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE hp, PWSTR cmdl, int show) {
    (void)hp; (void)cmdl;
    InitializeCriticalSection(&logCs);
    QueryPerformanceFrequency(&qpf); QueryPerformanceCounter(&qp0);
    crc_init();
    font_init();
    int argc; wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc > 1 && argv[1][0] == L'-' && argv[1][1] == L'-') return cli(argc, argv);

    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    typedef BOOL (WINAPI *SDAC)(HANDLE); SDAC sdac = (SDAC)GetProcAddress(u32, "SetProcessDpiAwarenessContext");
    if (!sdac || !sdac((HANDLE)-4)) SetProcessDPIAware();
    typedef UINT (WINAPI *GDFS)(void); GDFS gdfs = (GDFS)GetProcAddress(u32, "GetDpiForSystem");
    UINT dpi = gdfs ? gdfs() : 96;
    scale = dpi / 96 < 1 ? 1 : (int)(dpi / 96);

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    load_settings();
    ui_init();
    log_add(L"APP", L"%ls %ls started", APP_NAME, APP_VERSION);
    { static const float ok[] = {523.25f, 659.25f, 783.99f, 1046.5f}, er[] = {311.13f, 207.65f};
      synth(wavOk, ok, 4, 0.09f); synth(wavErr, er, 2, 0.18f); }

    BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), WIN_W, -(WIN_H0 + LOGS_H), 1, 32, BI_RGB}};
    fbdc = CreateCompatibleDC(NULL);
    fbbmp = CreateDIBSection(fbdc, &bi, DIB_RGB_COLORS, (void **)&fbpx, NULL, 0);
    SelectObject(fbdc, fbbmp);

    WNDCLASSEXW wc = {sizeof wc};
    wc.style = CS_DROPSHADOW; wc.lpfnWndProc = wndproc; wc.hInstance = hi;
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1)); wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.lpszClassName = L"PixflashWnd";
    RegisterClassExW(&wc);
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int W = WIN_W * scale, Hh = WIN_H0 * scale;
    g_hwnd = CreateWindowExW(WS_EX_ACCEPTFILES | WS_EX_APPWINDOW, wc.lpszClassName, APP_NAME, WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU,
                             wa.left + (wa.right - wa.left - W) / 2, wa.top + (wa.bottom - wa.top - Hh - LOGS_H * scale) / 2, W, Hh, NULL, NULL, hi, NULL);
    typedef BOOL (WINAPI *CWMFE)(HWND, UINT, DWORD, void *);
    CWMFE cw = (CWMFE)GetProcAddress(u32, "ChangeWindowMessageFilterEx");
    if (cw) { cw(g_hwnd, WM_DROPFILES, 1, NULL); cw(g_hwnd, WM_COPYDATA, 1, NULL); cw(g_hwnd, 0x0049, 1, NULL); }
    taskbarMsg = RegisterWindowMessageW(L"TaskbarButtonCreated");
    if (cw) cw(g_hwnd, taskbarMsg, 1, NULL);
    DragAcceptFiles(g_hwnd, TRUE);
    timeBeginPeriod(1);
    SetTimer(g_hwnd, 1, 15, NULL);
    plat_refresh_drives();
    if (argc > 1) load_image(argv[1]);
    ShowWindow(g_hwnd, show);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    timeEndPeriod(1);
    return 0;
}
