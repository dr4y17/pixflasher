#pragma once
#include <windows.h>
#include "app.h"

int  disk_list(DiskInfo *out, int max, int showAll);
int  disk_system_number(void);

typedef struct { HANDLE h[32]; int n; } VolLocks;
int  disk_lock_volumes(int num, VolLocks *L);
void disk_unlock_volumes(VolLocks *L);

HANDLE disk_open(int num, int write);
HANDLE disk_acquire(int num, uint64_t size, uint32_t sec, VolLocks *L);
int    disk_write_at(HANDLE h, uint64_t off, const void *buf, DWORD len);
int    disk_read_at(HANDLE h, uint64_t off, void *buf, DWORD len);
void   disk_refresh(HANDLE h);
int    disk_partition_fat32(HANDLE h, uint64_t size, uint32_t sector, const wchar_t *label, uint64_t *partOff, uint64_t *partLen);
int    disk_wipe_ends(HANDLE h, uint64_t size, uint32_t sector);
int    disk_find_volume(int num, wchar_t *volGuid, int cap);
int    disk_ensure_letter(const wchar_t *volGuid, wchar_t *letter);

const wchar_t *errstr(DWORD e);
const wchar_t *errhint(DWORD e);
