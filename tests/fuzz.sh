#!/bin/sh
set -e
cd "$(dirname "$0")"
W=work/fuzz
N=${1:-300}
SEED=${2:-1}
mkdir -p $W
python3 make_corpus.py $W/corpus
cc -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -o $W/fuzz fuzz_decomp.c ../src/decomp.c
cd $W
ASAN_OPTIONS=exitcode=20:detect_leaks=0 UBSAN_OPTIONS=exitcode=21 ./fuzz "$N" "$SEED" corpus/* 2>/dev/null
