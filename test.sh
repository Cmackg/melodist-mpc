#!/usr/bin/env bash
# Offline tests (x86, ASan/UBSan), before anything goes to an MPC:
#   1. tests/melodist_test.c: the phrase generator, pitches against the chords, timing against the song position
#      (loops, MPC's jitter, tempo jumps), the free clock, pads, both outputs, the echo filter, the screen, the state
#   2. the toolchain's host test of the wrapped plugin (parameters, state, two instances, threads)
#
#   MV=../mpc-vst-plugins ./test.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
MV="${MV:-$HERE/../mpc-vst-plugins}"
cd "$HERE"
mkdir -p vst/build
cp "$MV/wrapper/engine.h" vst/build/
echo "== 1. engine"
gcc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer -g -O1 \
    -Isrc -Ivst/build tests/melodist_test.c src/melodist.c src/theory.c src/seq_out.c src/synth.c \
    -lm -ldl -lpthread -o vst/build/melodist_test
vst/build/melodist_test
echo "== 2. host test (ASan/UBSan)"
"$MV/tools/test_port.sh" vst/vst.json | tail -3
