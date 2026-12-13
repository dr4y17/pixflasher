#include <windows.h>
#include <winioctl.h>
#include <bcrypt.h>
#include <stdio.h>
#include <wctype.h>
#include <math.h>
#include "app.h"
#include "disk.h"
#include "decomp.h"

ImgInfo g_img;
static volatile long g_cancel;
volatile uint64_t g_written;
static HANDLE g_thread;
static wchar_t g_outPath[520];
HWND g_hwnd;
volatile int g_jobres;
#define WM_JOBDONE (WM_APP + 1)

static void setmsg(const wchar_t *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vswprintf(A.jobMsg, 256, fmt, ap); va_end(ap);
}

static void write_fail(DWORD e) {
    const wchar_t *h = errhint(e);
    if (h) setmsg(L"%ls (%ls)", h, errstr(e));
    else setmsg(L"%ls: %ls", L3(L"Ошибка записи", L"Write failed", L"写入失败"), errstr(e));
}

static int64_t f_read(void *c, void *b, int64_t n) {
    DWORD r = 0;
    if (n > (1 << 24)) n = 1 << 24;
    if (!ReadFile((HANDLE)c, b, (DWORD)n, &r, NULL)) return -1;
    return r;
}
static int f_seek(void *c, uint64_t off) {
    LARGE_INTEGER li; li.QuadPart = (LONGLONG)off;
    return SetFilePointerEx((HANDLE)c, li, NULL, FILE_BEGIN) ? 0 : 1;
}

static int64_t peek_read(void *c, void *b, int64_t n) { return f_read(c, b, n); }
typedef struct { uint8_t *buf; size_t n, cap; } Peek;
static int peek_sink(void *c, const uint8_t *p, size_t n) {
    Peek *k = c; size_t m = k->cap - k->n; if (n > m) n = m;
    memcpy(k->buf + k->n, p, n); k->n += n;
    return k->n >= k->cap;
}

int job_probe(const wchar_t *path) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (f == INVALID_HANDLE_VALUE) { log_add(L"ERR", L"Cannot open image: %ls", errstr(GetLastError())); return 0; }
    LARGE_INTEGER sz; GetFileSizeEx(f, &sz);
    DReader r = {peek_read, f_seek, f};
    char err[256] = "";
    ImgInfo ii;
    if (img_probe(&r, (uint64_t)sz.QuadPart, &ii, err)) { CloseHandle(f); log_add(L"ERR", L"Image: %hs", err); return 0; }
    Peek pk = {calloc(1, 65536), 0, 65536};
    volatile uint64_t cons = 0;
    int rc = img_decode(&r, &ii, peek_sink, &pk, NULL, &cons, err);
    CloseHandle(f);
    if (rc == DE_ERR && pk.n < 1024) { free(pk.buf); log_add(L"ERR", L"Image: %hs", err); return 0; }
    g_img = ii;
    const wchar_t *nm = wcsrchr(path, L'\\');
    wcsncpy(A.imgPath, path, 519);
    wcsncpy(A.imgName, nm ? nm + 1 : path, 259);
    A.imgFileSize = (uint64_t)sz.QuadPart; A.imgOutSize = ii.outSize; A.imgKind = ii.kind; A.imgExact = ii.outExact;
    uint8_t *b = pk.buf;
    A.imgIso = pk.n >= 0x8028 + 32 && !memcmp(b + 0x8001, "CD001", 5);
    A.imgHybrid = pk.n >= 512 && b[510] == 0x55 && b[511] == 0xAA;
    A.imgPT = 0;
    if (pk.n >= 1024 && !memcmp(b + 512, "EFI PART", 8)) A.imgPT = 2;
    else if (A.imgHybrid) A.imgPT = 1;
    A.isoLabel[0] = 0;
    if (A.imgIso) {
        char l[33]; memcpy(l, b + 0x8028, 32); l[32] = 0;
        for (int i = 31; i >= 0 && l[i] == ' '; i--) l[i] = 0;
        MultiByteToWideChar(CP_ACP, 0, l, -1, A.isoLabel, 39);
    }
    free(pk.buf);
    if (A.imgIso && ii.kind == IMG_RAW)
        A.mode = A.isoMode == 1 ? MODE_RAW : A.isoMode == 2 ? MODE_FILES : (A.imgHybrid ? MODE_RAW : MODE_FILES);
    else A.mode = MODE_RAW;
    A.hasImage = 1;
    A.hash[0] = 0;
    static const wchar_t *kn[] = {L"raw", L"gzip", L"xz", L"zip"};
    log_add(L"IMG", L"%ls: %ls, %llu bytes%ls%ls", A.imgName, kn[ii.kind], (unsigned long long)ii.outSize, ii.outExact ? L"" : L" (estimate)",
            A.imgIso ? (A.imgHybrid ? L", hybrid ISO" : L", ISO (non-hybrid)") : A.imgPT == 2 ? L", GPT" : A.imgPT == 1 ? L", MBR" : L"");
    if (ii.kind == IMG_ZIP) log_add(L"IMG", L"zip member: %hs", ii.zipName);
    if (A.isoLabel[0]) log_add(L"IMG", L"ISO label: %ls", A.isoLabel);
    if (A.mode == MODE_FILES) log_add(L"IMG", L"Non-hybrid ISO: files will be copied to FAT32 (UEFI boot)");
    return 1;
}

#define NBUF 4
#define BUFSZ (4u << 20)
typedef struct {
    uint8_t *buf[NBUF]; DWORD len[NBUF];
    HANDLE semFree, semFull;
    int wi, fill; uint8_t *cur;
    volatile long abort;
    DReader r; int rc; char err[256];
} Pipe;

static int pipe_sink(void *ctx, const uint8_t *p, size_t n) {
    Pipe *P = ctx;
    while (n) {
        if (P->abort) return 1;
        if (!P->cur) { WaitForSingleObject(P->semFree, INFINITE); if (P->abort) return 1; P->cur = P->buf[P->wi % NBUF]; P->fill = 0; }
        size_t k = BUFSZ - P->fill; if (k > n) k = n;
        memcpy(P->cur + P->fill, p, k); P->fill += (int)k; p += k; n -= k;
        if (P->fill == (int)BUFSZ) { P->len[P->wi % NBUF] = BUFSZ; P->wi++; P->cur = NULL; ReleaseSemaphore(P->semFull, 1, NULL); }
    }
    return 0;
}
static DWORD WINAPI decoder_thread(void *arg) {
    Pipe *P = arg;
    P->rc = img_decode(&P->r, &g_img, pipe_sink, P, &g_cancel, &A.done, P->err);
    if (!P->abort) {
        if (P->cur && P->fill) { P->len[P->wi % NBUF] = P->fill; P->wi++; P->cur = NULL; ReleaseSemaphore(P->semFull, 1, NULL); }
        if (!P->cur) WaitForSingleObject(P->semFree, INFINITE);
        if (!P->abort) { P->len[P->wi % NBUF] = 0; P->wi++; }
    }
    ReleaseSemaphore(P->semFull, 1, NULL);
    return 0;
}

static DiskInfo g_disk;

static int verify_disk(HANDLE d, uint64_t len, uint32_t want, uint8_t *buf) {
    A.phase = PH_VERIFY; A.done = 0; A.total = len; g_written = 0;
    uint32_t crc = 0;
    for (uint64_t off = 0; off < len;) {
        if (g_cancel) return -2;
        DWORD n = (DWORD)(len - off < BUFSZ ? len - off : BUFSZ);
        if (!disk_read_at(d, off, buf, n)) { setmsg(L"%ls: %ls", L3(L"Ошибка чтения", L"Read-back failed", L"回读失败"), errstr(GetLastError())); return -1; }
        crc = crc32_update(crc, buf, n);
        off += n; A.done = off; g_written = off;
    }
    return crc == want ? 1 : 0;
}

static int write_raw(void) {
    HANDLE f = CreateFileW(A.imgPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (f == INVALID_HANDLE_VALUE) { setmsg(L"%ls", errstr(GetLastError())); return RES_ERR; }
    Pipe P; memset(&P, 0, sizeof P);
    for (int i = 0; i < NBUF; i++) P.buf[i] = VirtualAlloc(NULL, BUFSZ, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    P.semFree = CreateSemaphoreW(NULL, NBUF, NBUF, NULL); P.semFull = CreateSemaphoreW(NULL, 0, NBUF + 2, NULL);
    P.r.read = f_read; P.r.seek = f_seek; P.r.ctx = f;
    int res = RES_ERR;
    VolLocks L = {0};
    A.phase = PH_PREP;
    HANDLE d = disk_acquire(g_disk.num, g_disk.size, g_disk.sector, &L);
    if (d == INVALID_HANDLE_VALUE) { write_fail(GetLastError()); goto out; }
    log_add(L"WRT", L"Writing %ls → PhysicalDrive%d", A.imgName, g_disk.num);
    A.phase = PH_WRITE; A.done = 0; A.total = g_img.kind == IMG_ZIP ? g_img.packSize : A.imgFileSize; g_written = 0;
    HANDLE th = CreateThread(NULL, 0, decoder_thread, &P, 0, NULL);
    uint64_t off = 0; uint32_t crc = 0; int ri = 0, werr = 0;
    for (;;) {
        WaitForSingleObject(P.semFull, INFINITE);
        if (ri >= P.wi) break;
        DWORD n = P.len[ri % NBUF]; uint8_t *b = P.buf[ri % NBUF]; ri++;
        if (!n) break;
        DWORD pad = (n + g_disk.sector - 1) / g_disk.sector * g_disk.sector;
        if (pad > n) memset(b + n, 0, pad - n);
        if (off + pad > g_disk.size) { setmsg(L"%ls", T(S_TOO_BIG)); werr = 1; }
        else if (!werr && !disk_write_at(d, off, b, pad)) { DWORD e = GetLastError(); write_fail(e); log_add(L"ERR", L"Write @%llu: %ls", (unsigned long long)off, errstr(e)); werr = 1; }
        if (werr) { P.abort = 1; ReleaseSemaphore(P.semFree, 1, NULL); break; }
        crc = crc32_update(crc, b, pad);
        off += pad; g_written = off;
        ReleaseSemaphore(P.semFree, 1, NULL);
        if (g_cancel) { P.abort = 1; ReleaseSemaphore(P.semFree, 1, NULL); break; }
    }
    if (P.abort) ReleaseSemaphore(P.semFree, NBUF, NULL);
    WaitForSingleObject(th, INFINITE); CloseHandle(th);
    if (g_cancel) { res = RES_CANCEL; log_add(L"WRT", L"Cancelled at %llu bytes", (unsigned long long)off); goto out; }
    if (werr) { log_add(L"ERR", L"%ls", A.jobMsg); goto out; }
    if (P.rc == DE_ERR) { setmsg(L"%hs", P.err); log_add(L"ERR", L"Decode: %hs", P.err); goto out; }
    FlushFileBuffers(d);
    log_add(L"WRT", L"Written %llu bytes, CRC32 %08X", (unsigned long long)off, crc);
    if (A.verify) {
        log_add(L"VRF", L"Verifying…");
        int v = verify_disk(d, off, crc, P.buf[0]);
        if (v == -2) { res = RES_CANCEL; goto out; }
        if (v == -1) { log_add(L"ERR", L"%ls", A.jobMsg); goto out; }
        if (v == 0) { setmsg(L"%ls", L3(L"ПРОВЕРКА НЕ ПРОЙДЕНА: данные отличаются (поддельная или изношенная карта?)", L"Verification FAILED: data on drive differs (fake or worn-out card?)", L"校验失败：设备数据不一致（假卡或已损坏？）")); log_add(L"ERR", L"%ls", A.jobMsg); goto out; }
        log_add(L" OK", L"Verification passed");
    }
    A.phase = PH_FINISH;
    wchar_t sz[32]; swprintf(sz, 32, L"%.2f GB", off / 1073741824.0);
    setmsg(L3(L"Записано %ls%ls", L"Written %ls%ls", L"已写入 %ls%ls"), sz, A.verify ? (L3(L", проверка пройдена", L", verified", L"，校验通过")) : L"");
    res = RES_OK;
out:
    if (d != INVALID_HANDLE_VALUE) { disk_refresh(d); CloseHandle(d); }
    disk_unlock_volumes(&L);
    CloseHandle(f);
    for (int i = 0; i < NBUF; i++) VirtualFree(P.buf[i], 0, MEM_RELEASE);
    CloseHandle(P.semFree); CloseHandle(P.semFull);
    return res;
}

typedef struct { ULONG DeviceId; GUID VendorId; } VST;
typedef DWORD (WINAPI *pOpenVD)(VST *, PCWSTR, int, int, void *, HANDLE *);
typedef DWORD (WINAPI *pAttachVD)(HANDLE, PSECURITY_DESCRIPTOR, int, ULONG, void *, LPOVERLAPPED);
typedef DWORD (WINAPI *pDetachVD)(HANDLE, int, ULONG);
typedef DWORD (WINAPI *pPathVD)(HANDLE, PULONG, PWSTR);

static uint64_t tree_size(const wchar_t *dir, int *big, wchar_t *bigName) {
    wchar_t p[1024]; swprintf(p, 1024, L"%ls*", dir);
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(p, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    uint64_t s = 0;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { swprintf(p, 1024, L"%ls%ls\\", dir, fd.cFileName); s += tree_size(p, big, bigName); }
        else {
            uint64_t fs = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow; s += fs;
            if (fs >= 0xFFFFFFFFull) { (*big)++; swprintf(bigName, 512, L"%ls%ls", dir, fd.cFileName); }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return s;
}

static int copy_tree(const wchar_t *src, const wchar_t *dst, uint8_t *buf, const wchar_t *skip) {
    wchar_t p[1024], q[1024]; swprintf(p, 1024, L"%ls*", src);
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(p, &fd);
    if (h == INVALID_HANDLE_VALUE) { setmsg(L"%ls: %ls", src, errstr(GetLastError())); return 0; }
    int ok = 1;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        swprintf(p, 1024, L"%ls%ls", src, fd.cFileName); swprintf(q, 1024, L"%ls%ls", dst, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            CreateDirectoryW(q, NULL);
            wcscat(p, L"\\"); wcscat(q, L"\\");
            ok = copy_tree(p, q, buf, skip);
        } else {
            if (skip && !_wcsicmp(p, skip)) continue;
            HANDLE a = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
            HANDLE b = CreateFileW(q, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (a == INVALID_HANDLE_VALUE || b == INVALID_HANDLE_VALUE) { setmsg(L"%ls: %ls", fd.cFileName, errstr(GetLastError())); ok = 0; }
            while (ok) {
                DWORD r = 0, w = 0;
                if (g_cancel) { ok = 0; break; }
                if (!ReadFile(a, buf, BUFSZ, &r, NULL)) { setmsg(L"%ls: %ls", fd.cFileName, errstr(GetLastError())); ok = 0; break; }
                if (!r) break;
                if (!WriteFile(b, buf, r, &w, NULL) || w != r) { setmsg(L"%ls: %ls", fd.cFileName, errstr(GetLastError())); ok = 0; break; }
                A.done += r; g_written += r;
            }
            if (a != INVALID_HANDLE_VALUE) CloseHandle(a);
            if (b != INVALID_HANDLE_VALUE) CloseHandle(b);
        }
    } while (ok && FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

static int run_wait(wchar_t *cmd, const wchar_t *watchFile, uint64_t expect) {
    STARTUPINFOW si = {sizeof si}; PROCESS_INFORMATION pi;
    si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return -1;
    uint64_t base = A.done;
    while (WaitForSingleObject(pi.hProcess, 300) == WAIT_TIMEOUT) {
        if (g_cancel) { TerminateProcess(pi.hProcess, 1); break; }
        if (watchFile) {
            wchar_t pat[600]; swprintf(pat, 600, L"%ls*.swm", watchFile);
            WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(pat, &fd); uint64_t s = 0;
            if (h != INVALID_HANDLE_VALUE) { do s += ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow; while (FindNextFileW(h, &fd)); FindClose(h); }
            if (s > expect) s = expect;
            A.done = base + s; g_written = A.done;
        }
    }
    DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return (int)code;
}

static int write_files(void) {
    HMODULE vd = LoadLibraryW(L"virtdisk.dll");
    pOpenVD OpenVD = vd ? (pOpenVD)GetProcAddress(vd, "OpenVirtualDisk") : NULL;
    pAttachVD AttachVD = vd ? (pAttachVD)GetProcAddress(vd, "AttachVirtualDisk") : NULL;
    pDetachVD DetachVD = vd ? (pDetachVD)GetProcAddress(vd, "DetachVirtualDisk") : NULL;
    pPathVD PathVD = vd ? (pPathVD)GetProcAddress(vd, "GetVirtualDiskPhysicalPath") : NULL;
    if (!OpenVD || !AttachVD) { setmsg(L"virtdisk.dll unavailable (Windows 8+ required)"); return RES_ERR; }
    A.phase = PH_PREP;
    VST vst = {1  , {0xEC984AEC, 0xA0F9, 0x47e9, {0x90, 0x1F, 0x71, 0x41, 0x5A, 0x66, 0x34, 0x5B}}};
    HANDLE vh = NULL; int res = RES_ERR; VolLocks L = {0}; HANDLE d = INVALID_HANDLE_VALUE;
    uint8_t *buf = VirtualAlloc(NULL, BUFSZ, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    DWORD e = OpenVD(&vst, A.imgPath, 0x000d0000  , 0, NULL, &vh);
    if (e) { setmsg(L"ISO open: %ls", errstr(e)); goto out; }
    e = AttachVD(vh, NULL, 0x1  , 0, NULL, NULL);
    if (e) { setmsg(L"ISO mount: %ls", errstr(e)); goto out; }
    wchar_t phys[MAX_PATH] = L""; ULONG pl = sizeof phys;
    PathVD(vh, &pl, phys);
    int cdn = -1; const wchar_t *dg = phys + wcslen(phys);
    while (dg > phys && dg[-1] >= L'0' && dg[-1] <= L'9') dg--;
    cdn = _wtoi(dg);
    wchar_t isoRoot[MAX_PATH] = L"";
    for (int tries = 0; tries < 50 && !isoRoot[0]; tries++) {
        DWORD mask = GetLogicalDrives();
        for (int Lt = 0; Lt < 26 && !isoRoot[0]; Lt++) {
            if (!(mask & (1u << Lt))) continue;
            wchar_t rp[4] = {(wchar_t)('A' + Lt), L':', L'\\', 0};
            if (GetDriveTypeW(rp) != DRIVE_CDROM) continue;
            wchar_t dp[8]; swprintf(dp, 8, L"\\\\.\\%c:", 'A' + Lt);
            HANDLE h = CreateFileW(dp, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            if (h == INVALID_HANDLE_VALUE) continue;
            STORAGE_DEVICE_NUMBER sdn; DWORD r;
            if (DeviceIoControl(h, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &sdn, sizeof sdn, &r, NULL) && (int)sdn.DeviceNumber == cdn) {
                wchar_t fsn[32];
                if (GetVolumeInformationW(rp, NULL, 0, NULL, NULL, NULL, fsn, 32)) wcscpy(isoRoot, rp);
            }
            CloseHandle(h);
        }
        if (!isoRoot[0]) Sleep(200);
    }
    if (!isoRoot[0]) { setmsg(L"ISO mounted as %ls but no drive letter appeared", phys); goto out; }
    log_add(L"ISO", L"Mounted %ls at %ls", phys, isoRoot);
    int big = 0; wchar_t bigName[512] = L"";
    uint64_t total = tree_size(isoRoot, &big, bigName);
    wchar_t wim[600]; swprintf(wim, 600, L"%lssources\\install.wim", isoRoot);
    if (big > 1 || (big == 1 && _wcsicmp(bigName, wim))) { setmsg(L"%ls > 4 GB: FAT32 can't hold it", bigName); goto out; }
    if (total + (64ull << 20) > g_disk.size) { setmsg(L"%ls", T(S_TOO_BIG)); goto out; }
    log_add(L"ISO", L"%llu bytes to copy%ls", (unsigned long long)total, big ? L" (install.wim will be split)" : L"");
    A.phase = PH_FORMAT;
    d = disk_acquire(g_disk.num, g_disk.size, g_disk.sector, &L);
    if (d == INVALID_HANDLE_VALUE) { write_fail(GetLastError()); goto out; }
    uint64_t po, plen;
    wchar_t label[12]; wcsncpy(label, A.isoLabel[0] ? A.isoLabel : L"PIXFLASH", 11); label[11] = 0;
    if (!disk_partition_fat32(d, g_disk.size, g_disk.sector, label, &po, &plen)) { setmsg(L"%ls", L3(L"Не удалось разметить носитель (см. лог)", L"Partitioning failed (see log)", L"分区失败（见日志）")); goto out; }
    CloseHandle(d); d = INVALID_HANDLE_VALUE;
    disk_unlock_volumes(&L);
    wchar_t vol[MAX_PATH] = L"", dst[8] = L"";
    for (int tries = 0; tries < 100 && !vol[0]; tries++) { if (!disk_find_volume(g_disk.num, vol, MAX_PATH)) Sleep(200); }
    if (!vol[0] || !disk_ensure_letter(vol, dst)) { setmsg(L"%ls", L3(L"Новый том FAT32 не появился", L"New FAT32 volume did not appear", L"新的 FAT32 分区未出现")); goto out; }
    log_add(L"ISO", L"Target volume %ls", dst);
    A.phase = PH_COPY; A.done = 0; A.total = total; g_written = 0;
    if (!copy_tree(isoRoot, dst, buf, big ? wim : NULL)) { res = g_cancel ? RES_CANCEL : RES_ERR; if (res == RES_ERR) log_add(L"ERR", L"%ls", A.jobMsg); goto out; }
    if (big) {
        A.phase = PH_SPLIT;
        WIN32_FILE_ATTRIBUTE_DATA fa; GetFileAttributesExW(wim, GetFileExInfoStandard, &fa);
        uint64_t ws = ((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
        wchar_t cmd[1400], swm[600];
        swprintf(swm, 600, L"%lssources\\install", dst);
        swprintf(cmd, 1400, L"dism.exe /English /Split-Image /ImageFile:\"%ls\" /SWMFile:\"%ls.swm\" /FileSize:3800", wim, swm);
        log_add(L"ISO", L"Splitting install.wim with DISM…");
        int rc = run_wait(cmd, swm, ws);
        if (g_cancel) { res = RES_CANCEL; goto out; }
        if (rc) { setmsg(L"DISM split failed (code %d)", rc); log_add(L"ERR", L"%ls", A.jobMsg); goto out; }
    }
    A.phase = PH_FINISH;
    wchar_t bs[600]; swprintf(bs, 600, L"%lsboot\\bootsect.exe", isoRoot);
    if (GetFileAttributesW(bs) != INVALID_FILE_ATTRIBUTES) {
        wchar_t cmd[800]; swprintf(cmd, 800, L"\"%ls\" /nt60 %c: /mbr /force", bs, dst[0]);
        int rc = run_wait(cmd, NULL, 0);
        log_add(rc ? L"WRN" : L" OK", L"bootsect /nt60 → %d%ls", rc, rc ? L" (BIOS boot unavailable, UEFI still works)" : L"");
    }
    {
        wchar_t vp[8]; swprintf(vp, 8, L"\\\\.\\%c:", dst[0]);
        HANDLE vhh = CreateFileW(vp, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (vhh != INVALID_HANDLE_VALUE) { FlushFileBuffers(vhh); CloseHandle(vhh); }
    }
    setmsg(L3(L"Файлы скопированы на %ls (FAT32, UEFI)", L"Files copied to %ls (FAT32, UEFI)", L"文件已复制到 %ls (FAT32, UEFI)"), dst);
    res = RES_OK;
out:
    if (d != INVALID_HANDLE_VALUE) CloseHandle(d);
    disk_unlock_volumes(&L);
    if (vh) { if (DetachVD) DetachVD(vh, 0, 0); CloseHandle(vh); }
    if (buf) VirtualFree(buf, 0, MEM_RELEASE);
    return res;
}

static int do_backup(void) {
    HANDLE d = disk_open(g_disk.num, 0);
    if (d == INVALID_HANDLE_VALUE) { setmsg(L"%ls", errstr(GetLastError())); return RES_ERR; }
    uint64_t len = g_disk.size;
    BYTE lb[sizeof(DRIVE_LAYOUT_INFORMATION_EX) + 128 * sizeof(PARTITION_INFORMATION_EX)]; DWORD r;
    if (DeviceIoControl(d, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, lb, sizeof lb, &r, NULL)) {
        DRIVE_LAYOUT_INFORMATION_EX *dl = (DRIVE_LAYOUT_INFORMATION_EX *)lb;
        if (dl->PartitionStyle == PARTITION_STYLE_MBR) {
            uint64_t end = 0;
            for (DWORD i = 0; i < dl->PartitionCount; i++) {
                PARTITION_INFORMATION_EX *p = &dl->PartitionEntry[i];
                if (p->PartitionLength.QuadPart) { uint64_t e = (uint64_t)(p->StartingOffset.QuadPart + p->PartitionLength.QuadPart); if (e > end) end = e; }
            }
            if (end && end < len) { len = (end + (1 << 20) - 1) / (1 << 20) * (1 << 20); if (len > g_disk.size) len = g_disk.size; log_add(L"BAK", L"MBR: image trimmed to last partition (%llu bytes)", (unsigned long long)len); }
        }
    }
    HANDLE f = CreateFileW(g_outPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (f == INVALID_HANDLE_VALUE) { setmsg(L"%ls", errstr(GetLastError())); CloseHandle(d); return RES_ERR; }
    uint8_t *b = VirtualAlloc(NULL, BUFSZ, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    A.phase = PH_READ; A.done = 0; A.total = len; g_written = 0;
    int res = RES_OK;
    for (uint64_t off = 0; off < len;) {
        if (g_cancel) { res = RES_CANCEL; break; }
        DWORD n = (DWORD)(len - off < BUFSZ ? len - off : BUFSZ), w;
        if (!disk_read_at(d, off, b, n)) { setmsg(L"Read @%llu: %ls", (unsigned long long)off, errstr(GetLastError())); res = RES_ERR; break; }
        if (!WriteFile(f, b, n, &w, NULL) || w != n) { setmsg(L"%ls", errstr(GetLastError())); res = RES_ERR; break; }
        off += n; A.done = off; g_written = off;
    }
    VirtualFree(b, 0, MEM_RELEASE);
    CloseHandle(f); CloseHandle(d);
    if (res != RES_OK) DeleteFileW(g_outPath);
    else { const wchar_t *nm = wcsrchr(g_outPath, L'\\'); setmsg(L3(L"Сохранено: %ls", L"Saved %ls", L"已保存：%ls"), nm ? nm + 1 : g_outPath); }
    return res;
}

static int do_format(void) {
    VolLocks L = {0};
    A.phase = PH_FORMAT; A.total = 1; A.done = 0;
    HANDLE d = disk_acquire(g_disk.num, g_disk.size, g_disk.sector, &L);
    if (d == INVALID_HANDLE_VALUE) { write_fail(GetLastError()); disk_unlock_volumes(&L); return RES_ERR; }
    uint64_t po, pl;
    int ok = disk_partition_fat32(d, g_disk.size, g_disk.sector, L"PIXFLASH", &po, &pl);
    CloseHandle(d);
    disk_unlock_volumes(&L);
    if (!ok) { setmsg(L"%ls", L3(L"Ошибка форматирования (см. лог)", L"Format failed (see log)", L"格式化失败（见日志）")); return RES_ERR; }
    wchar_t vol[MAX_PATH] = L"", let[8] = L"";
    for (int t = 0; t < 50 && !vol[0]; t++) if (!disk_find_volume(g_disk.num, vol, MAX_PATH)) Sleep(200);
    if (vol[0]) disk_ensure_letter(vol, let);
    A.done = 1;
    setmsg(L3(L"Носитель очищен, FAT32 %ls", L"Drive wiped, FAT32 %ls", L"设备已清空，FAT32 %ls"), let);
    return RES_OK;
}

static int do_hash(void) {
    HANDLE f = CreateFileW(A.imgPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (f == INVALID_HANDLE_VALUE) { setmsg(L"%ls", errstr(GetLastError())); return RES_ERR; }
    BCRYPT_ALG_HANDLE alg; BCRYPT_HASH_HANDLE hh;
    BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0);
    BCryptCreateHash(alg, &hh, NULL, 0, NULL, 0, 0);
    uint8_t *b = VirtualAlloc(NULL, BUFSZ, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    A.phase = PH_HASH; A.done = 0; A.total = A.imgFileSize; g_written = 0;
    int res = RES_OK; DWORD r;
    while (ReadFile(f, b, BUFSZ, &r, NULL) && r) {
        if (g_cancel) { res = RES_CANCEL; break; }
        BCryptHashData(hh, b, r, 0);
        A.done += r; g_written += r;
    }
    BYTE dg[32];
    BCryptFinishHash(hh, dg, 32, 0);
    BCryptDestroyHash(hh); BCryptCloseAlgorithmProvider(alg, 0);
    VirtualFree(b, 0, MEM_RELEASE); CloseHandle(f);
    if (res != RES_OK) return res;
    for (int i = 0; i < 32; i++) swprintf(A.hash + i * 2, 3, L"%02x", dg[i]);
    log_add(L"SHA", L"%ls", A.hash);
    int cmp = 0;
    if (OpenClipboard(NULL)) {
        HANDLE cd = GetClipboardData(CF_UNICODETEXT);
        const wchar_t *ct = cd ? GlobalLock(cd) : NULL;
        if (ct) {
            for (const wchar_t *p = ct; *p && !cmp; p++) {
                int n = 0; while (iswxdigit(p[n])) n++;
                if (n == 64) cmp = _wcsnicmp(p, A.hash, 64) ? -1 : 1;
                p += n ? n - 1 : 0;
            }
            GlobalUnlock(cd);
        }
        CloseClipboard();
    }
    if (cmp == 1) { setmsg(L"SHA-256 ✓ %ls", T(S_MATCH)); log_add(L" OK", L"%ls", T(S_MATCH)); }
    else if (cmp == -1) { setmsg(L"%ls", T(S_NOMATCH)); log_add(L"ERR", L"%ls", T(S_NOMATCH)); return RES_ERR; }
    else setmsg(L"SHA-256: %.16ls…", A.hash);
    return RES_OK;
}

static DWORD WINAPI job_thread(void *arg) {
    (void)arg;
    int res;
    DWORD t0 = GetTickCount();
    if (A.jobType == JB_WRITE) res = A.mode == MODE_FILES ? write_files() : write_raw();
    else if (A.jobType == JB_BACKUP) res = do_backup();
    else if (A.jobType == JB_FORMAT) res = do_format();
    else res = do_hash();
    if (res == RES_CANCEL) setmsg(L"%ls", T(S_CANCELLED));
    g_jobres = res;
    log_add(res == RES_OK ? L" OK" : res == RES_CANCEL ? L"WRN" : L"ERR", L"%ls (%.1f s)", A.jobMsg, (GetTickCount() - t0) / 1000.0);
    PostMessageW(g_hwnd, WM_JOBDONE, (WPARAM)res, 0);
    return 0;
}

int job_start(int type, DiskInfo *d, const wchar_t *outPath) {
    if (A.busy) return 0;
    if (d) g_disk = *d;
    if (outPath) wcsncpy(g_outPath, outPath, 519);
    g_cancel = 0; g_written = 0;
    A.jobType = type; A.result = RES_NONE; A.phase = PH_PREP; A.done = 0; A.total = 0; A.speed = 0; A.eta = 0; A.jobMsg[0] = 0;
    A.busy = 1;
    g_thread = CreateThread(NULL, 0, job_thread, NULL, 0, NULL);
    return 1;
}
void job_cancel(void) { if (A.busy) { g_cancel = 1; log_add(L"WRN", L"Cancelling…"); } }
void job_join(void) { if (g_thread) { WaitForSingleObject(g_thread, INFINITE); CloseHandle(g_thread); g_thread = NULL; } A.busy = 0; }

void job_tick(double dt) {
    static uint64_t lastW, lastD; static double sp, rate;
    if (!A.busy) { lastW = 0; lastD = 0; sp = 0; rate = 0; return; }
    uint64_t w = g_written, dn = A.done;
    if (w < lastW) lastW = w;
    if (dn < lastD) { lastD = dn; rate = 0; }
    double inst = (w - lastW) / dt / 1048576.0, ir = (dn - lastD) / dt;
    double k = 1 - exp(-dt * 1.5);
    sp += (inst - sp) * k; rate += (ir - rate) * k;
    lastW = w; lastD = dn;
    A.speed = sp;
    A.eta = rate > 1 && A.total > dn ? (A.total - dn) / rate : 0;
}
