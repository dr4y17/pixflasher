#!/bin/sh
set -e
cd "$(dirname "$0")"
CC=${CC:-x86_64-w64-mingw32-gcc}
WINDRES=${WINDRES:-x86_64-w64-mingw32-windres}
mkdir -p out
$WINDRES -I res res/app.rc -O coff -o out/res.o
$CC -Os -std=gnu11 -municode -mwindows -s -flto -ffunction-sections \
  -fno-asynchronous-unwind-tables -Wall -Wextra -Wno-unused-parameter -Wno-missing-braces -Wno-missing-field-initializers -Wno-cast-function-type \
  src/main.c src/ui.c src/lcd.c src/gfx.c src/strings.c src/disk.c src/job.c src/decomp.c out/res.o \
  -o out/Pixflash.exe -Wl,--gc-sections -static-libgcc \
  -lgdi32 -lcomdlg32 -lshell32 -lole32 -luuid -lwinmm -lbcrypt
ls -l out/Pixflash.exe
