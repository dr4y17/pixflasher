#pragma once
#include <stdint.h>
#include <wchar.h>

#define APP_NAME    L"PIXFLASH"
#define APP_VERSION L"1.0.0"

#define WIN_W   860
#define WIN_H0  540
#define LOGS_H  236

enum { BUS_USB, BUS_SD, BUS_SATA, BUS_NVME, BUS_VHD, BUS_OTHER };

typedef struct {
    int num; uint64_t size; int bus; int removable; uint32_t sector;
    wchar_t model[64]; wchar_t letters[16];
} DiskInfo;

enum { JB_NONE, JB_WRITE, JB_BACKUP, JB_FORMAT, JB_HASH };
enum { PH_PREP, PH_WRITE, PH_VERIFY, PH_COPY, PH_SPLIT, PH_FINISH, PH_READ, PH_HASH, PH_FORMAT };
enum { RES_NONE, RES_OK, RES_ERR, RES_CANCEL };
enum { MODE_RAW, MODE_FILES };
enum { ST_INFO, ST_OK, ST_WARN, ST_ERR };

typedef struct {
    int hasImage; wchar_t imgPath[520]; wchar_t imgName[260];
    uint64_t imgFileSize, imgOutSize; int imgKind, imgExact;
    int imgIso, imgHybrid, imgPT;
    wchar_t isoLabel[40]; wchar_t innerName[260];
    int mode;
    DiskInfo disks[32]; int ndisks; int sel;
    int verify, showAll, sound, lang, isoMode;
    volatile int busy, jobType, phase, result;
    volatile uint64_t done, total;
    double speed, eta;
    wchar_t jobMsg[256];
    wchar_t hash[80];
    wchar_t status[256]; int statusKind; double statusT;
} App;

extern App A;

void log_add(const wchar_t *tag, const wchar_t *fmt, ...);
int  log_count(void);
const wchar_t *log_line(int i);

void plat_minimize(void);
void plat_close(void);
void plat_pick_image(void);
void plat_refresh_drives(void);
void plat_start_flash(void);
void plat_start_tool(int tool);
void plat_cancel(void);
void plat_open_log(void);
void plat_save_settings(void);
void plat_set_logs(int open);
void plat_beep(int ok);

void ui_init(void);
void ui_frame(double t, double dt, int h);
int  ui_hit(int x, int y);
void ui_mouse_move(int x, int y);
void ui_mouse_down(int x, int y);
void ui_mouse_up(int x, int y);
void ui_wheel(int delta);
void ui_key(int vk);
void ui_set_status(int kind, const wchar_t *fmt, ...);
void ui_job_finished(int result);
void ui_image_changed(void);
void ui_drives_changed(void);
int  ui_logs_open(void);
double ui_logs_anim(void);

enum {
    S_IMAGE, S_SIZE, S_FORMAT, S_MODE, S_DRIVE, S_CAPACITY, S_BUS, S_VOLUMES,
    S_NONE, S_PICK, S_FLASH, S_PICK_IMG, S_PICK_DRIVE, S_LOGS, S_READY,
    S_NO_IMAGE, S_NO_DRIVE, S_MODE_RAW, S_MODE_FILES, S_WRITING, S_VERIFYING, S_COPYING,
    S_SPLITTING, S_PREPARING, S_FINISHING, S_DONE, S_ERROR, S_CANCELLED, S_CANCEL, S_OKBTN,
    S_DONT_UNPLUG, S_OPT_VERIFY, S_OPT_ALL, S_OPT_SOUND, S_OPT_LANG, S_OPT_ISO,
    S_ISO_AUTO, S_ISO_RAW, S_ISO_FILES, S_TOOL_BACKUP, S_TOOL_FORMAT, S_TOOL_HASH,
    S_SEL_DRIVE, S_REFRESH, S_NO_DRIVES, S_NO_DRIVES_HINT, S_CONFIRM_T, S_CONFIRM_1, S_CONFIRM_2,
    S_YES_FLASH, S_LEFT, S_TITLE_WRITE, S_TITLE_BACKUP, S_TITLE_FORMAT, S_TITLE_HASH,
    S_OPEN_LOG, S_READING, S_HASHING, S_FORMATTING, S_TOO_BIG, S_LCD_PICK, S_LCD_DROP,
    S_LCD_INSERT, S_LCD_DONE, S_LCD_ERR, S_CONNECTED, S_TAB_INFO, S_TAB_OPT, S_TAB_TOOLS,
    S_TOOLS_HINT, S_CONFIRM_FMT, S_YES_FORMAT, S_DROP_HINT, S_SPEED, S_MATCH, S_NOMATCH,
    S_COUNT
};
const wchar_t *T(int id);
#define L3(ru, en, zh) (A.lang == 2 ? (zh) : A.lang == 1 ? (en) : (ru))
