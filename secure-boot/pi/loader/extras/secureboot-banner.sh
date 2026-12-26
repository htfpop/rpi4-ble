# Put the secure boot result on the login screen. The loader adds sb.* to the
# kernel command line, so a normal boot shows nothing. /run is emptied at boot.
value() { tr ' ' '\n' < /proc/cmdline | sed -n "s/^sb\.$1=//p" | tail -1; }
[ "$(value verified)" = 1 ] || exit 0
e=$(printf '\033')
G="$e[1;32m" C="$e[1;36m" D="$e[2m" N="$e[0m" PANEL="$e[1;30;42m" PASS="$e[1;30;42m PASS $e[0m"
rule=$(printf '%*s' 70 '' | sed 's/ /─/g')
banner() {
    printf '\n %s%-70s%s\n' "$PANEL" "   SECURE BOOT PASSED   ·   VERIFIED AND DECRYPTED" "$N"
    printf ' %s%s%s\n' "$D" "$rule" "$N"
    printf '  %s  Loader signature          %sRSA-4096, checked by U-Boot%s\n' "$PASS" "$C" "$N"
    printf '  %s  Kernel bundle signature   %sRSA-4096 PSS%s\n' "$PASS" "$C" "$N"
    printf '  %s  Key released by Pico W    %smutual TLS + BOOTSEL press%s\n' "$PASS" "$C" "$N"
    printf '  %s  Kernel decrypted          %sAES-256-GCM, tag verified%s\n' "$PASS" "$C" "$N"
    printf ' %s%s%s\n' "$D" "$rule" "$N"
    printf '  Kernel      %s%s%s\n' "$G" "$(uname -r)" "$N"
    printf '  SHA-256     %s…\n' "$(value sha256)"
    printf '  Key server  %s\n\n' "$(value pico)"
}
mkdir -p /run/issue.d /run/motd.d
# Clear the boot messages above the login prompt.
{ printf '%s[2J%s[H' "$e" "$e"; banner; } > /run/issue.d/10-secureboot.issue
banner > /run/motd.d/10-secureboot
