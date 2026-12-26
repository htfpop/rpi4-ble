#!/bin/sh
# sbreport BUNDLE KERNEL ORIGINAL
# Shows the kernel as it sat on the card (encrypted), after decryption, and
# unpacked, then sums up what it is. Never touches or prints the key.
bundle=$1 kernel=$2 original=$3
C=$(printf '\033[1;36m') G=$(printf '\033[1;32m') Y=$(printf '\033[1;33m') N=$(printf '\033[0m')

title() { printf '\n%s== %s%s\n' "$C" "$*" "$N"; }
row() { printf '  %-16s %s\n' "$1" "$2"; }
byte() { od -A n -t u1 -j "$1" -N 1 "$bundle" | tr -d ' '; }

# The ciphertext follows a 28-byte header and the kernel command line.
start=$((28 + $(byte 6) + 256 * $(byte 7)))

title "1. ENCRYPTED, as stored on the card (payload.sbb from byte $start)"
xxd -s $start -l 64 "$bundle"

title "2. DECRYPTED with the Pico's key (1f8b = gzip, a compressed kernel)"
xxd -l 64 "$kernel"

head=/run/kernel-head
zcat "$kernel" | head -c 64 > $head
title "3. UNPACKED kernel header (ARMd at byte 0x38 = 64-bit ARM Linux)"
xxd $head

title "4. SUMMARY"
if [ "$(dd if=$head bs=1 skip=56 count=4 2>/dev/null)" = ARMd ]; then
    row "Type" "${G}Linux kernel image, ARM 64-bit${N}"
else
    row "Type" "${Y}NOT an ARM 64-bit kernel${N}"
fi
rm -f $head
row "Version" "$(zcat "$kernel" | strings | grep -m1 '^Linux version ' | cut -d' ' -f3)"
row "Compressed" "$(wc -c < "$kernel") bytes"
row "Unpacked" "$(zcat "$kernel" | wc -c) bytes"
sum=$(sha256sum "$kernel" | cut -d' ' -f1)
row "SHA-256" "$sum"
if [ ! -f "$original" ]; then
    row "Matches card" "no kernel8.img on the card to compare with"
elif [ "$(sha256sum "$original" | cut -d' ' -f1)" = "$sum" ]; then
    row "Matches card" "${G}yes, identical to kernel8.img${N}"
else
    row "Matches card" "${Y}no: kernel8.img changed since the bundle was built${N}"
fi
