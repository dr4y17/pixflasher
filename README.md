<div align="center">

# PIXFLASH

**A tiny, portable image writer for USB drives and memory cards, with a pixel-art soul.**

One `Pixflash.exe`, **~170 KB**, no installer, no runtime, no dependencies.

[Русский](README.ru.md) · English

<img src="docs/demo.gif" alt="Pixflash demo" width="860">

</div>

## Why

| | Size | Install | Runtime |
|---|---|---|---|
| **Pixflash** | **~170 KB** | none, single exe | Windows itself |
| Rufus (portable) | 1.9 MB | none | Windows itself |
| balenaEtcher | 261 MB | installer | Electron / Chromium |

Every byte is accounted for. The UI is drawn by a small software renderer with an original 5×7 pixel font. The gzip / xz / zip decoders, the FAT32 formatter and the partitioning code are written from scratch. The binary imports only DLLs that ship with Windows.

## Features

- **Write any disk image**: `.img` `.iso` `.bin` `.raw` `.dd` `.wic` `.sdcard` `.hddimg` `.vhd`.
- **Compressed images on the fly**: `.gz` (multi-member), `.xz` (LZMA2, multi-block, concatenated streams), `.zip` (deflate / stored, ZIP64). They are streamed straight to the drive with no temp files, and every format's checksum is verified while writing.
- **Linux & hybrid ISOs** are written byte-for-byte (dd mode) and boot as-is.
- **Windows & other non-hybrid ISOs**: the ISO is mounted read-only, the drive gets a fresh MBR and FAT32, and the files are copied so the drive boots in UEFI mode. An `install.wim` larger than 4 GB is split with DISM, and BIOS boot code is added when the ISO ships `bootsect.exe`.
- **Read-back verification** compares a CRC32 of the data written with a CRC32 of the data read back from the device. This catches fake-capacity and worn-out cards.
- **Tools**: back up a drive to `.img` (MBR drives are trimmed to the last partition), wipe and format FAT32 (including drives over 32 GB), and compute an image's SHA-256. The SHA-256 is compared automatically with a hash on your clipboard.
- **Safety**: the system disk is never listed; fixed disks appear only after you enable *Show all disks*; every destructive action needs a confirmation; volumes are locked and dismounted before raw access.
- **Comfort**: drag & drop, USB hot-plug detection, auto-selection when only one removable drive is present, taskbar progress, speed and ETA, a full log, synthesized chiptune sounds, per-monitor DPI with crisp integer scaling.
- **Languages**: English, Русский, 中文.
- **Command line** for scripting (see below).

## Download

Grab [`bin/Pixflash.exe`](bin/Pixflash.exe) (or the copy in [Releases](../../releases)) and run it. Raw disk access requires administrator rights, so Windows asks for elevation. Settings are stored in `Pixflash.ini` next to the exe.

Requirements: Windows 8 or newer, x64 (the ISO→FAT32 mode uses the built-in ISO mounting of Windows 8+; everything else also runs on Windows 7).

## Usage

1. Pick an image: click **IMAGE** / *Select image*, press `Ctrl+O`, or drop a file onto the window.
2. Pick a drive. It is selected automatically if only one removable drive is plugged in.
3. Press **FLASH!** and confirm.

After a Linux ISO is written, Explorer may offer to format the drive: decline, Windows just cannot read Linux partitions. Windows may also rewrite the GPT header in sector 1 to match the real drive size, so comparing the whole drive against the ISO with another tool can differ in that one sector. This is expected and does not affect booting.

| Key | Action |
|---|---|
| `Enter` | flash / confirm |
| `Esc` | close dialog |
| `Ctrl+O` | open image |
| `Ctrl+D` | drive list |
| `Ctrl+L` | toggle log panel |
| `Tab` | switch tabs |
| `F5` | rescan drives |

### Command line

```
Pixflash.exe --list [--all]
Pixflash.exe --write IMAGE DISK --yes [--no-verify] [--raw | --files] [--all]
Pixflash.exe --format DISK --yes [--all]
Pixflash.exe --backup DISK OUT.img --yes [--all]
Pixflash.exe --hash IMAGE
```

`DISK` is the number shown by `--list` (the same as `\\.\PhysicalDriveN`). `--all` includes fixed and virtual disks, `--raw` / `--files` force the ISO mode. Pixflash is a GUI-subsystem program, so in `cmd` use `start /wait "" Pixflash.exe ...` to wait for it. PowerShell's `Start-Process -Wait` works too. `Ctrl+C` cancels a running job cleanly: the drive is unlocked and the exit code is `6`.

## Error codes

Every failure is shown in the status bar and in the log (`LOGS` → *Open full log*).

### Command line exit codes

| Code | Meaning |
|---|---|
| `0` | success |
| `1` | unknown command / usage |
| `2` | image cannot be read, or disk number not found |
| `3` | `--yes` missing for a destructive command |
| `4` | the job failed (see the `result:` line and the log) |
| `5` | the image is larger than the drive |
| `6` | cancelled (`Ctrl+C` or the window was closed) |

CLI progress lines show the phase: `prepare`, `write`, `verify`, `copy`, `split`, `finish`, `read`, `hash`, `format`.

### Windows errors (`WIN n: …`)

Errors reported by Windows are prefixed with their system error number. The most common ones:

| Code | Windows text | What it usually means |
|---|---|---|
| `WIN 2` / `WIN 3` | file / path not found | the image was moved or the path is wrong |
| `WIN 5` | access is denied | not elevated, or antivirus blocked raw disk access |
| `WIN 19` | media is write protected | lock switch on the SD card / adapter, or a write-protected USB stick |
| `WIN 21` | device is not ready | card removed or reader went to sleep |
| `WIN 23` | data error (CRC) | bad sectors, so the card is failing |
| `WIN 29` | cannot write to the device | the drive accepts reads but silently drops writes: worn-out or fake flash that switched itself to read-only. Windows `diskpart clean` fails on it too; the drive needs replacing |
| `WIN 31` | device not functioning | the drive's controller gave up; re-plug it and try another port |
| `WIN 32` | file in use | another program (Explorer, antivirus, backup tool) holds the drive |
| `WIN 87` | parameter is incorrect | unusual sector size or an unsupported device |
| `WIN 112` | not enough space | the image does not fit, or a file is too big for FAT32 |
| `WIN 1117` | I/O device error | flaky cable/hub/port or a dying drive |
| `WIN 1167` | device not connected | the drive was unplugged during the operation |

Any other number can be looked up in Microsoft's [system error code list](https://learn.microsoft.com/windows/win32/debug/system-error-codes).

### Pixflash errors

| Message | Cause |
|---|---|
| `IMAGE IS LARGER THAN DRIVE` | use a bigger drive |
| `Verification FAILED: data on drive differs` | what was read back is not what was written, usually a fake-capacity or worn-out card |
| `gzip / xz / zip CRC mismatch: file is damaged` | the download is corrupted; download it again |
| `unexpected end of compressed data` | the archive is truncated (incomplete download) |
| `corrupt deflate / LZMA data`, `bad distance` | the archive is damaged |
| `unsupported xz filter (only LZMA2 is supported)` | the `.xz` uses BCJ/delta filters; decompress it first |
| `xz dictionary too large` | the `.xz` needs more than 1 GiB of dictionary |
| `zip: no suitable file inside` | the zip holds no disk image (or uses another compression method) |
| `… > 4 GB: FAT32 can't hold it` | an ISO file other than `install.wim` is too big for FAT32 |
| `DISM split failed (code n)` | splitting `install.wim` failed; `n` is DISM's exit code |
| `ISO open / ISO mount: …` | Windows could not mount the ISO (corrupt or not an ISO) |
| `New FAT32 volume did not appear` | Windows did not mount the new partition; re-plug and retry |
| `Partitioning failed` / `Format failed` | see the log for the exact Windows error |

## Building

Cross-compile on Linux with mingw-w64:

```sh
sudo apt install gcc-mingw-w64-x86-64
./build.sh                # -> out/Pixflash.exe
```

The Chinese glyphs are baked from the font into `src/cjk.inc`. Regenerate them after adding new Chinese strings:

```sh
python3 tools/gen_cjk.py fusion-pixel-12px-monospaced-zh_hans.otf fusion-pixel-8px-monospaced-zh_hans.otf
```

## Tests

```sh
tests/run_local.sh
```

This runs the decoder tests (gzip, multi-member gzip, xz presets, concatenated xz, unusual lc/lp/pb, zip deflate/stored, and detection of damaged and truncated files) and renders every UI screen headlessly. The UI renderer is platform independent, so this works on Linux.

```sh
tests/fuzz.sh 2000
```

Fuzzes the gzip/xz/zip decoders under AddressSanitizer and UndefinedBehaviorSanitizer: every mutated archive runs in its own process with a 5-second limit, and any crash or hang is saved to `tests/work/fuzz` for replay. A damaged download must produce a clean error, never a crash.

Hardware tests run on Windows as administrator against a temporary 512 MB VHD and never touch real disks:

```powershell
python tests\make_hwdata.py $env:TEMP\pixhw
powershell -ExecutionPolicy Bypass -File tests\windows\hw_test.ps1 -Exe out\Pixflash.exe -Data $env:TEMP\pixhw
```

They cover CLI guards, writing raw/gz/xz/zip images with byte-exact read-back, writing while a file on the drive is open, wipe + FAT32 with `chkdsk`, ISO→FAT32 copy, SHA-256, and a GUI start-up smoke test. `python3 tests/render_docs.py <frames> docs` rebuilds `docs/demo.gif`.

## Project layout

| Path | Contents |
|---|---|
| `src/main.c` | Win32 window, DPI, input, CLI, settings, log, sounds, taskbar |
| `src/ui.c` | layout, widgets, animations, dialogs |
| `src/lcd.c` | the 128×64 LCD, its scenes and the mascot |
| `src/gfx.c` | software renderer, chamfered shapes, text |
| `src/font.inc`, `src/cjk.inc` | 5×7 Latin/Cyrillic font, baked CJK glyphs |
| `src/strings.c` | EN / RU / ZH strings |
| `src/decomp.c` | inflate, gzip, zip, xz/LZMA2, CRC32/CRC64 |
| `src/disk.c` | drive enumeration, volume locking, raw I/O, MBR, FAT32 |
| `src/job.c` | background jobs: write, verify, ISO→FAT32, backup, format, hash |
| `res/` | icon, manifest, version info |
| `tests/` | decoder tests, fuzzer, UI renderer, hardware test suite |
| `tools/gen_cjk.py` | CJK glyph baker |

## License

Pixflash is free software released under the [GNU General Public License](LICENSE), version 3 or (at your option) any later version. You may use, study, modify and redistribute it; distributed modified versions must also be released under GPLv3 with their source code. It comes with **no warranty**: this tool overwrites disks, so double-check the target drive.

## Credits

Chinese glyphs: [Fusion Pixel Font](https://github.com/TakWolf/fusion-pixel-font) by TakWolf, SIL Open Font License 1.1 (`third_party/fusion-pixel-font-OFL.txt`). All other code and art are original to this project.
