#include "disk.h"
#include <winioctl.h>
#include <stdio.h>

const wchar_t *errhint(DWORD e) {
    switch (e) {
    case ERROR_WRITE_PROTECT:
        return L3(L"Носитель защищён от записи: проверьте переключатель Lock на карте или адаптере",
                  L"The drive is write-protected: check the Lock switch on the card or adapter",
                  L"设备写保护：请检查存储卡或读卡器上的锁定开关");
    case ERROR_NOT_READY: case ERROR_WRITE_FAULT: case ERROR_GEN_FAILURE: case ERROR_IO_DEVICE: case ERROR_CRC:
    case ERROR_SECTOR_NOT_FOUND: case ERROR_DEVICE_HARDWARE_ERROR:
        return L3(L"Носитель не принимает запись: вероятно, он неисправен или заблокирован. Попробуйте другую флешку или порт",
                  L"The drive refuses writes: it is probably faulty or locked. Try another drive or USB port",
                  L"设备拒绝写入：可能已损坏或被锁定。请更换U盘或USB接口");
    case ERROR_DEVICE_NOT_CONNECTED: case ERROR_NO_SUCH_DEVICE: case ERROR_FILE_NOT_FOUND:
        return L3(L"Носитель отключился во время работы", L"The drive was disconnected", L"设备已断开连接");
    case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION:
        return L3(L"Носитель занят другой программой: закройте окна проводника и программы, открывшие флешку",
                  L"Another program is using the drive: close Explorer windows and apps that opened it",
                  L"设备被其他程序占用：请关闭打开该设备的窗口和程序");
    }
    return NULL;
}

const wchar_t *errstr(DWORD e) {
    static __thread wchar_t b[300];
    int k = swprintf(b, 300, L"WIN %lu: ", e);
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, e, 0, b + k, 280, NULL);
    while (n && (b[k + n - 1] == L'\n' || b[k + n - 1] == L'\r' || b[k + n - 1] == L'.')) b[k + --n] = 0;
    if (!n) b[k - 2] = 0;
    return b;
}

static int vol_disks(HANDLE h, int *disks, int max) {
    BYTE buf[sizeof(VOLUME_DISK_EXTENTS) + 16 * sizeof(DISK_EXTENT)];
    DWORD r;
    if (!DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0, buf, sizeof buf, &r, NULL)) return 0;
    VOLUME_DISK_EXTENTS *v = (VOLUME_DISK_EXTENTS *)buf;
    int n = 0;
    for (DWORD i = 0; i < v->NumberOfDiskExtents && n < max; i++) disks[n++] = (int)v->Extents[i].DiskNumber;
    return n;
}

int disk_system_number(void) {
    wchar_t win[MAX_PATH], p[16];
    GetSystemWindowsDirectoryW(win, MAX_PATH);
    swprintf(p, 16, L"\\\\.\\%c:", win[0]);
    HANDLE h = CreateFileW(p, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return -1;
    int d[16], n = vol_disks(h, d, 16);
    CloseHandle(h);
    return n ? d[0] : -1;
}

static void trim(wchar_t *s) {
    int n = (int)wcslen(s);
    while (n && s[n - 1] == L' ') s[--n] = 0;
    int i = 0; while (s[i] == L' ') i++;
    if (i) memmove(s, s + i, (wcslen(s + i) + 1) * sizeof(wchar_t));
}

int disk_list(DiskInfo *out, int max, int showAll) {
    int sys = disk_system_number();
    wchar_t letters[64][16]; memset(letters, 0, sizeof letters);
    DWORD mask = GetLogicalDrives();
    for (int L = 0; L < 26; L++) {
        if (!(mask & (1u << L))) continue;
        wchar_t p[16]; swprintf(p, 16, L"\\\\.\\%c:", 'A' + L);
        HANDLE h = CreateFileW(p, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        int d[16], n = vol_disks(h, d, 16);
        CloseHandle(h);
        for (int i = 0; i < n; i++) if (d[i] >= 0 && d[i] < 64 && wcslen(letters[d[i]]) < 12) {
            wchar_t s[4] = {(wchar_t)('A' + L), L':', 0};
            if (letters[d[i]][0]) wcscat(letters[d[i]], L" ");
            wcscat(letters[d[i]], s);
        }
    }
    int cnt = 0;
    for (int num = 0; num < 64 && cnt < max; num++) {
        if (num == sys) continue;
        wchar_t p[40]; swprintf(p, 40, L"\\\\.\\PhysicalDrive%d", num);
        HANDLE h = CreateFileW(p, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        STORAGE_PROPERTY_QUERY q = {StorageDeviceProperty, PropertyStandardQuery, {0}};
        BYTE buf[1024] = {0}; DWORD r;
        DiskInfo d; memset(&d, 0, sizeof d); d.num = num;
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, buf, sizeof buf, &r, NULL)) {
            STORAGE_DEVICE_DESCRIPTOR *sd = (STORAGE_DEVICE_DESCRIPTOR *)buf;
            d.removable = sd->RemovableMedia;
            switch (sd->BusType) {
                case BusTypeUsb: d.bus = BUS_USB; break;
                case BusTypeSd: case BusTypeMmc: d.bus = BUS_SD; break;
                case BusTypeSata: case BusTypeAta: case BusTypeScsi: case BusTypeSas: case BusTypeRAID: d.bus = BUS_SATA; break;
                case BusTypeNvme: d.bus = BUS_NVME; break;
                case BusTypeFileBackedVirtual: case BusTypeVirtual: d.bus = BUS_VHD; break;
                default: d.bus = BUS_OTHER;
            }
            char m[128] = "";
            if (sd->VendorIdOffset && sd->VendorIdOffset < r) { strncat(m, (char *)buf + sd->VendorIdOffset, 60); strcat(m, " "); }
            if (sd->ProductIdOffset && sd->ProductIdOffset < r) strncat(m, (char *)buf + sd->ProductIdOffset, 60);
            MultiByteToWideChar(CP_ACP, 0, m, -1, d.model, 63);
            trim(d.model);
            wchar_t *s = d.model, *o = d.model; int sp = 0;
            for (; *s; s++) { if (*s == L' ') { if (!sp) *o++ = *s; sp = 1; } else { *o++ = *s; sp = 0; } }
            *o = 0;
        }
        DISK_GEOMETRY_EX g;
        if (!DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, NULL, 0, &g, sizeof g, &r, NULL)) { CloseHandle(h); continue; }
        CloseHandle(h);
        d.size = (uint64_t)g.DiskSize.QuadPart;
        d.sector = g.Geometry.BytesPerSector ? g.Geometry.BytesPerSector : 512;
        if (!d.size) continue;
        int okBus = d.bus == BUS_USB || d.bus == BUS_SD || d.removable;
        if (!okBus && !showAll) continue;
        if (!d.model[0]) wcscpy(d.model, L"Disk");
        wcscpy(d.letters, letters[num]);
        out[cnt++] = d;
    }
    return cnt;
}

int disk_lock_volumes(int num, VolLocks *L) {
    wchar_t name[MAX_PATH];
    HANDLE f = FindFirstVolumeW(name, MAX_PATH);
    if (f == INVALID_HANDLE_VALUE) return 0;
    do {
        size_t n = wcslen(name);
        if (n && name[n - 1] == L'\\') name[n - 1] = 0;
        HANDLE h = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        int d[16], k = vol_disks(h, d, 16), mine = 0;
        for (int i = 0; i < k; i++) if (d[i] == num) mine = 1;
        if (!mine || L->n >= 32) { CloseHandle(h); continue; }
        DWORD r; int locked = 0;
        for (int tries = 0; tries < 25 && !locked; tries++) {
            if (DeviceIoControl(h, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &r, NULL)) locked = 1;
            else Sleep(100);
        }
        DeviceIoControl(h, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &r, NULL);
        log_add(L"DSK", L"Volume %ls %ls", name + 4, locked ? L"locked + dismounted" : L"dismounted (lock failed)");
        L->h[L->n++] = h;
    } while (FindNextVolumeW(f, name, MAX_PATH));
    FindVolumeClose(f);
    return L->n;
}

void disk_unlock_volumes(VolLocks *L) {
    DWORD r;
    for (int i = 0; i < L->n; i++) { DeviceIoControl(L->h[i], FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &r, NULL); CloseHandle(L->h[i]); }
    L->n = 0;
}

HANDLE disk_open(int num, int write) {
    wchar_t p[40]; swprintf(p, 40, L"\\\\.\\PhysicalDrive%d", num);
    return CreateFileW(p, GENERIC_READ | (write ? GENERIC_WRITE : 0), FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                       FILE_FLAG_NO_BUFFERING | (write ? FILE_FLAG_WRITE_THROUGH : 0), NULL);
}

int disk_write_at(HANDLE h, uint64_t off, const void *buf, DWORD len) {
    OVERLAPPED o = {0}; o.Offset = (DWORD)off; o.OffsetHigh = (DWORD)(off >> 32);
    DWORD w = 0, e = 0;
    for (int tries = 0; tries < 4; tries++) {
        SetLastError(0);
        BOOL ok = WriteFile(h, buf, len, &w, &o);
        if (ok && w == len) return 1;
        e = ok ? ERROR_WRITE_FAULT : GetLastError();
        if (!e) e = ERROR_WRITE_FAULT;
        if (e != ERROR_IO_DEVICE && e != ERROR_SEM_TIMEOUT && e != ERROR_GEN_FAILURE) break;
        Sleep(200);
    }
    SetLastError(e);
    return 0;
}
int disk_read_at(HANDLE h, uint64_t off, void *buf, DWORD len) {
    OVERLAPPED o = {0}; o.Offset = (DWORD)off; o.OffsetHigh = (DWORD)(off >> 32);
    DWORD r = 0;
    SetLastError(0);
    BOOL ok = ReadFile(h, buf, len, &r, &o);
    if (ok && r == len) return 1;
    if (ok || !GetLastError()) SetLastError(ERROR_READ_FAULT);
    return 0;
}
void disk_refresh(HANDLE h) {
    DWORD r;
    DeviceIoControl(h, IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &r, NULL);
}

int disk_wipe_ends(HANDLE h, uint64_t size, uint32_t sec) {
    DWORD n = 1 << 20;
    void *z = VirtualAlloc(NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!z) return 0;
    int ok = disk_write_at(h, 0, z, n);
    if (ok && size > 2 * (uint64_t)n) ok = disk_write_at(h, (size - n) / sec * sec, z, n);
    DWORD e = GetLastError();
    VirtualFree(z, 0, MEM_RELEASE);
    SetLastError(e);
    return ok;
}

HANDLE disk_acquire(int num, uint64_t size, uint32_t sec, VolLocks *L) {
    DWORD r, e = 0;
    disk_lock_volumes(num, L);
    HANDLE d = disk_open(num, 1);
    if (d == INVALID_HANDLE_VALUE) return d;
    if (DeviceIoControl(d, IOCTL_DISK_DELETE_DRIVE_LAYOUT, NULL, 0, NULL, 0, &r, NULL)) {
        log_add(L"DSK", L"Old partition table removed");
        disk_refresh(d);
        CloseHandle(d);
        disk_unlock_volumes(L);
        Sleep(300);
        disk_lock_volumes(num, L);
        d = disk_open(num, 1);
        if (d == INVALID_HANDLE_VALUE) return d;
    }
    for (int attempt = 0; attempt < 4; attempt++) {
        if (disk_wipe_ends(d, size, sec)) {
            if (attempt) log_add(L"DSK", L"Drive released, attempt %d ok", attempt + 1);
            return d;
        }
        e = GetLastError();
        log_add(L"WRN", L"Raw write blocked: %ls", errstr(e));
        if (e == ERROR_WRITE_PROTECT || e == ERROR_DEVICE_NOT_CONNECTED || e == ERROR_NO_SUCH_DEVICE || e == ERROR_FILE_NOT_FOUND) break;
        DeviceIoControl(d, IOCTL_DISK_DELETE_DRIVE_LAYOUT, NULL, 0, NULL, 0, &r, NULL);
        disk_refresh(d);
        CloseHandle(d);
        disk_unlock_volumes(L);
        Sleep(700 + attempt * 800);
        disk_lock_volumes(num, L);
        d = disk_open(num, 1);
        if (d == INVALID_HANDLE_VALUE) return d;
    }
    CloseHandle(d);
    SetLastError(e);
    return INVALID_HANDLE_VALUE;
}

static void put16(BYTE *p, unsigned v) { p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); }
static void put32(BYTE *p, uint32_t v) { p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 16); p[3] = (BYTE)(v >> 24); }

static int fat32_format(HANDLE h, uint64_t off, uint64_t len, uint32_t bps, const wchar_t *label) {
    uint64_t ts = len / bps;
    uint32_t cl = len <= (8ull << 30) ? 4096 : len <= (16ull << 30) ? 8192 : len <= (32ull << 30) ? 16384 : 32768;
    if (cl < bps) cl = bps;
    uint32_t spc = cl / bps, res = 32;
    while (spc > 1 && (ts - res) / spc < 65525) spc >>= 1;
    uint64_t fatsz = (((ts - res) / spc + 2) * 4 + bps - 1) / bps;
    while ((res + 2 * fatsz) % spc) res++;
    uint64_t clusters = (ts - res - 2 * fatsz) / spc;
    if (clusters > 0x0FFFFFF5 || ts > 0xFFFFFFFFull) { log_add(L"FAT", L"Partition too large for FAT32"); return 0; }
    DWORD bufsz = 1 << 20;
    BYTE *b = VirtualAlloc(NULL, bufsz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!b) return 0;
    int ok = 1;
    uint64_t zlen = ((uint64_t)res + 2 * fatsz + spc) * bps, z = 0;
    while (ok && z < zlen) {
        DWORD n = (DWORD)(zlen - z < bufsz ? zlen - z : bufsz);
        n = (n + bps - 1) / bps * bps;
        ok = disk_write_at(h, off + z, b, n); z += n;
    }
    char lab[12] = "NO NAME    ";
    for (int i = 0; i < 11 && label && label[i]; i++) { wchar_t c = label[i]; if (c >= 'a' && c <= 'z') c -= 32; lab[i] = (c < 128 && c > 32 && !strchr("\"*+,./:;<=>?[\\]|", (int)c)) ? (char)c : '_'; }
    memset(b, 0, bps * 8);
    BYTE *s = b;
    s[0] = 0xEB; s[1] = 0x58; s[2] = 0x90; memcpy(s + 3, "MSWIN4.1", 8);
    put16(s + 11, bps); s[13] = (BYTE)spc; put16(s + 14, res); s[16] = 2; s[21] = 0xF8;
    put16(s + 24, 63); put16(s + 26, 255); put32(s + 28, (uint32_t)(off / bps)); put32(s + 32, (uint32_t)ts);
    put32(s + 36, (uint32_t)fatsz); put32(s + 44, 2); put16(s + 48, 1); put16(s + 50, 6);
    s[64] = 0x80; s[66] = 0x29; put32(s + 67, GetTickCount() ^ 0x5EED1234); memcpy(s + 71, lab, 11); memcpy(s + 82, "FAT32   ", 8);
    static const BYTE stub[] = {0xFA, 0xF4, 0xEB, 0xFD};
    memcpy(s + 90, stub, sizeof stub);
    s[510] = 0x55; s[511] = 0xAA;
    BYTE *fi = b + bps;
    put32(fi, 0x41615252); put32(fi + 484, 0x61417272); put32(fi + 488, (uint32_t)(clusters - 1)); put32(fi + 492, 3);
    put32(fi + 508, 0xAA550000);
    memcpy(b + 6 * bps, b, 2 * bps);
    ok = ok && disk_write_at(h, off, b, bps * 8);
    memset(b, 0, bps);
    put32(b, 0x0FFFFFF8); put32(b + 4, 0x0FFFFFFF); put32(b + 8, 0x0FFFFFFF);
    ok = ok && disk_write_at(h, off + (uint64_t)res * bps, b, bps);
    ok = ok && disk_write_at(h, off + ((uint64_t)res + fatsz) * bps, b, bps);
    memset(b, 0, bps);
    memcpy(b, lab, 11); b[11] = 0x08;
    ok = ok && disk_write_at(h, off + ((uint64_t)res + 2 * fatsz) * bps, b, bps);
    DWORD le = GetLastError();
    VirtualFree(b, 0, MEM_RELEASE);
    SetLastError(le);
    log_add(L"FAT", L"FAT32: %llu clusters x %u B, FAT %llu sectors", (unsigned long long)clusters, spc * bps, (unsigned long long)fatsz);
    return ok;
}

int disk_partition_fat32(HANDLE h, uint64_t size, uint32_t sec, const wchar_t *label, uint64_t *partOff, uint64_t *partLen) {
    DWORD r;
    uint64_t off = 1 << 20, len = (size - off) / (1 << 20) * (1 << 20);
    if (len > 0xFFFFFFFFull * sec) len = 0xFFFFFFFFull * sec / (1 << 20) * (1 << 20);
    if (!disk_wipe_ends(h, size, sec)) { log_add(L"ERR", L"Wipe failed: %ls", errstr(GetLastError())); return 0; }
    if (!fat32_format(h, off, len, sec, label)) { log_add(L"ERR", L"FAT32 format failed: %ls", errstr(GetLastError())); return 0; }
    CREATE_DISK cd = {0}; cd.PartitionStyle = PARTITION_STYLE_MBR; cd.Mbr.Signature = GetTickCount() | 1;
    if (!DeviceIoControl(h, IOCTL_DISK_CREATE_DISK, &cd, sizeof cd, NULL, 0, &r, NULL)) { log_add(L"ERR", L"CREATE_DISK: %ls", errstr(GetLastError())); return 0; }
    BYTE buf[sizeof(DRIVE_LAYOUT_INFORMATION_EX) + 4 * sizeof(PARTITION_INFORMATION_EX)] = {0};
    DRIVE_LAYOUT_INFORMATION_EX *dl = (DRIVE_LAYOUT_INFORMATION_EX *)buf;
    dl->PartitionStyle = PARTITION_STYLE_MBR; dl->PartitionCount = 4; dl->Mbr.Signature = cd.Mbr.Signature;
    PARTITION_INFORMATION_EX *p = &dl->PartitionEntry[0];
    p->PartitionStyle = PARTITION_STYLE_MBR; p->StartingOffset.QuadPart = (LONGLONG)off; p->PartitionLength.QuadPart = (LONGLONG)len;
    p->PartitionNumber = 1; p->RewritePartition = TRUE;
    p->Mbr.PartitionType = 0x0C; p->Mbr.BootIndicator = TRUE; p->Mbr.RecognizedPartition = TRUE; p->Mbr.HiddenSectors = (DWORD)(off / sec);
    for (int i = 1; i < 4; i++) dl->PartitionEntry[i].RewritePartition = TRUE;
    if (!DeviceIoControl(h, IOCTL_DISK_SET_DRIVE_LAYOUT_EX, dl, sizeof buf, NULL, 0, &r, NULL)) { log_add(L"ERR", L"SET_DRIVE_LAYOUT: %ls", errstr(GetLastError())); return 0; }
    disk_refresh(h);
    *partOff = off; *partLen = len;
    log_add(L"DSK", L"MBR partition table written, FAT32 at 1 MiB");
    return 1;
}

int disk_find_volume(int num, wchar_t *out, int cap) {
    wchar_t name[MAX_PATH];
    HANDLE f = FindFirstVolumeW(name, MAX_PATH);
    if (f == INVALID_HANDLE_VALUE) return 0;
    int found = 0;
    do {
        size_t n = wcslen(name);
        name[n - 1] = 0;
        HANDLE h = CreateFileW(name, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        name[n - 1] = L'\\';
        if (h == INVALID_HANDLE_VALUE) continue;
        int d[16], k = vol_disks(h, d, 16);
        CloseHandle(h);
        for (int i = 0; i < k; i++) if (d[i] == num) { wcsncpy(out, name, cap - 1); out[cap - 1] = 0; found = 1; }
    } while (!found && FindNextVolumeW(f, name, MAX_PATH));
    FindVolumeClose(f);
    return found;
}

int disk_ensure_letter(const wchar_t *vol, wchar_t *letter) {
    wchar_t names[512]; DWORD r;
    if (GetVolumePathNamesForVolumeNameW(vol, names, 512, &r) && names[0] && names[1] == L':') { wcsncpy(letter, names, 3); letter[3] = 0; return 1; }
    DWORD mask = GetLogicalDrives();
    for (int L = 25; L >= 3; L--) {
        if (mask & (1u << L)) continue;
        wchar_t mp[4] = {(wchar_t)('A' + L), L':', L'\\', 0};
        if (SetVolumeMountPointW(mp, vol)) { wcscpy(letter, mp); return 1; }
    }
    return 0;
}
