#!/bin/sh
# Runs inside the sb-pico container: /src (this folder), /keys, /out.
set -e
cp -r /src /tmp/src
cmake -S /tmp/src -B /tmp/b -G Ninja >/tmp/cmake.log 2>&1 || { tail -20 /tmp/cmake.log; exit 1; }
ninja -C /tmp/b >/tmp/ninja.log 2>&1 || { grep -E -B3 -A8 'error|FAILED' /tmp/ninja.log | head -40; exit 1; }
grep -E 'main\.c.*warning' /tmp/ninja.log || true
cp /tmp/b/keypico.uf2 /out/keypico.uf2
arm-none-eabi-size /tmp/b/keypico.elf
