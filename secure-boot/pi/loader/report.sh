#!/bin/sh
# sbreport BUNDLE KERNEL ORIGINAL
# Shows the kernel as it sat on the card (encrypted), after decryption, and
# unpacked, then sums up what it is. Never touches or prints the key.
bundle=$1 kernel=$2 original=$3
e=$(printf '\033')
C="$e[1;36m" G="$e[1;32m" R="$e[31m" D="$e[2m" B="$e[1m" N="$e[0m"
PASS="$e[1;30;42m PASS $N" WARN="$e[1;30;43m NOTE $N"

section() {
    line=$(printf '%*s' $((68 - ${#1})) '' | sed 's/ /─/g')
    printf '\n%s── %s %s%s%s%s\n' "$C" "$1" "$N" "$D" "$line" "$N"
}
row() { printf '          %-13s %s\n' "$1" "$2"; }
byte() { od -A n -t u1 -j "$1" -N 1 "$bundle" | tr -d ' '; }

# The ciphertext follows a 28-byte header and the kernel command line.
start=$((28 + $(byte 6) + 256 * $(byte 7)))

section "5  CIPHERTEXT -> PLAINTEXT"
printf '  %sON THE CARD%s  encrypted, payload.sbb from byte %s\n%s' "$B" "$N" $start "$R"
xxd -s $start -l 48 "$bundle"
printf '%s                              ▼  AES-256-GCM with the key from your Pico  ▼\n' "$N"
printf '  %sIN MEMORY%s    decrypted, 1f8b = gzip (a compressed kernel)\n%s' "$B" "$N" "$G"
xxd -l 48 "$kernel"
printf '%s' "$N"

head=/run/kernel-head
zcat "$kernel" | head -c 64 > $head
section "6  KERNEL IMAGE"
xxd -l 16 $head
xxd -s 48 -l 16 $head
if [ "$(dd if=$head bs=1 skip=56 count=4 2>/dev/null)" = ARMd ]; then
    printf '  %s  Valid 64-bit ARM Linux image  (magic "ARMd" at byte 0x38)\n' "$PASS"
else
    printf '  %s  NOT an ARM 64-bit kernel\n' "$WARN"
fi
rm -f $head
sum=$(sha256sum "$kernel" | cut -d' ' -f1)
row "Version" "$(zcat "$kernel" | strings | grep -m1 '^Linux version ' | cut -d' ' -f3)"
row "Size" "$(wc -c < "$kernel") bytes, $(zcat "$kernel" | wc -c) unpacked"
printf '  SHA-256 %s\n' "$sum"
if [ ! -f "$original" ]; then
    printf '  %s  No kernel8.img on the card to compare with\n' "$WARN"
elif [ "$(sha256sum "$original" | cut -d' ' -f1)" = "$sum" ]; then
    printf '  %s  Identical to the original kernel8.img\n' "$PASS"
else
    printf '  %s  kernel8.img changed since the bundle was built\n' "$WARN"
fi
