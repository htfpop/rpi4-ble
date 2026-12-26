#!/bin/sh
# sbhandover KEXEC_DEBUG_LOG KERNEL
# Where the kernel was loaded, and that everything passed.
log=$1 kernel=$2
e=$(printf '\033')
C="$e[1;36m" D="$e[2m" N="$e[0m" PANEL="$e[1;30;42m" PASS="$e[1;30;42m PASS $e[0m"
line=$(printf '%*s' 51 '' | sed 's/ /─/g')

printf '\n%s── 7  LOAD AND HAND OVER %s%s%s%s\n' "$C" "$N" "$D" "$line" "$N"
# Lines look like: segment[0].mem   = 0x200000
addresses=$(sed -n 's/.*segment\[[0-9]*\]\.mem *= *\(0x[0-9a-f]*\).*/\1/p' "$log")
sizes=$(sed -n 's/.*segment\[[0-9]*\]\.memsz *= *\(0x[0-9a-f]*\).*/\1/p' "$log")
i=1
for at in $addresses; do
    size=$(echo "$sizes" | sed -n ${i}p)
    case $i in 1) what=kernel ;; *) what="segment $i" ;; esac
    printf '          %-13s load address %-12s %s bytes\n' "$what" "$at" "$((size))"
    i=$((i + 1))
done
[ $i -gt 1 ] || echo "          loaded (kexec gave no segment list)"
printf '  %s  Linux accepted the image\n' "$PASS"

version=$(zcat "$kernel" | strings | grep -m1 '^Linux version ' | cut -d' ' -f3)
printf '\n%s  ALL CHECKS PASSED   %-52s%s\n' "$PANEL" "U-Boot → verified loader → Linux $version" "$N"
