#!/bin/sh
set -e
cd "$(dirname "$0")"
W=work
mkdir -p $W
cc -O2 -o $W/decomp_test decomp_test.c ../src/decomp.c
python3 make_archives.py $W
fail=0
for f in plain.gz multi.gz p6.xz p9e.xz concat.xz lclppb.xz deflate.zip stored.zip; do
  if $W/decomp_test $W/$f $W/out.bin >/dev/null && cmp -s $W/out.bin $W/ref.bin; then echo "PASS  $f"; else echo "FAIL  $f"; fail=1; fi
done
for f in bad_crc.xz bad_crc.gz truncated.xz; do
  if $W/decomp_test $W/$f $W/out.bin >/dev/null; then echo "FAIL  $f (corruption not detected)"; fail=1; else echo "PASS  $f (rejected)"; fi
done
cc -O1 -o $W/preview preview.c ../src/ui.c ../src/gfx.c ../src/lcd.c ../src/strings.c -lm
mkdir -p $W/frames
$W/preview $W/frames
echo "PASS  ui render ($(ls $W/frames | wc -l) frames)"
exit $fail
