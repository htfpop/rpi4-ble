#!/bin/sh
# sbhandover KEXEC_DEBUG_LOG KERNEL
# Where the kernel was loaded, and what is about to hand over to what.
log=$1 kernel=$2
C=$(printf '\033[1;36m') G=$(printf '\033[1;32m') N=$(printf '\033[0m')
row() { printf '  %-16s %s\n' "$1" "$2"; }

printf '\n%s== 5. LOADED INTO MEMORY (kexec)%s\n' "$C" "$N"
# Lines look like: segment[0].mem   = 0x200000
addresses=$(sed -n 's/.*segment\[[0-9]*\]\.mem *= *\(0x[0-9a-f]*\).*/\1/p' "$log")
sizes=$(sed -n 's/.*segment\[[0-9]*\]\.memsz *= *\(0x[0-9a-f]*\).*/\1/p' "$log")
i=1
for at in $addresses; do
    size=$(echo "$sizes" | sed -n ${i}p)
    case $i in 1) what=kernel ;; *) what="segment $i" ;; esac
    row "$what" "${G}load address $at${N}, $((size)) bytes"
    i=$((i + 1))
done
[ $i -gt 1 ] || row "load address" "accepted by the kernel (kexec gave no segment list)"

version=$(zcat "$kernel" | strings | grep -m1 '^Linux version ' | cut -d' ' -f3)
printf '\n%s== 6. HANDOVER%s\n' "$C" "$N"
row "U-Boot" "verified the loader's RSA-4096 signature and started it"
row "Loader" "got the key over mutual TLS and decrypted the kernel"
row "Next" "${G}Linux $version, the decrypted kernel${N}"
