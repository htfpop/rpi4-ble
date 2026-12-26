#!/bin/bash
# Build time, arm64: collect the initramfs tree (/opt/initroot) and boot files (/opt/boot).
set -euo pipefail
R=/opt/initroot
B=/opt/boot
KVER=$(cat /opt/kernel/version)

mkdir -p $R/{proc,sys,dev,run,boot,etc,usr/bin,usr/sbin,usr/lib,usr/lib/firmware/brcm,usr/share} $B/overlays
ln -s usr/bin $R/bin; ln -s usr/sbin $R/sbin; ln -s usr/lib $R/lib

# A program and every library it loads.
add() {
    cp -L "$1" "$R$2"
    for lib in $(ldd "$1" | grep -o '/[^ ]*' ); do
        mkdir -p "$R$(dirname "$lib")"
        cp -L "$lib" "$R$lib"
    done
}
cp /usr/bin/busybox $R/usr/bin/busybox
for applet in $(busybox --list); do
    case $applet in busybox|modprobe|kexec) ;; *) ln -sf busybox "$R/usr/bin/$applet" ;; esac
done
add "$(command -v kmod)" /usr/sbin/modprobe
add "$(command -v wpa_supplicant)" /usr/sbin/wpa_supplicant
add "$(command -v kexec)" /usr/sbin/kexec
add /tmp/sbloader /usr/sbin/sbloader
cp /tmp/wlreset $R/usr/sbin/wlreset
# Larger console text (sbfont.c) for the loader, the check stage and the system.
F=$R/usr/share/sbfont
mkdir -p $F
cp /tmp/sbfont $F/
for size in 24x12 32x16; do
    zcat /tmp/fonts/usr/share/consolefonts/Uni3-TerminusBold$size.psf.gz > $F/$size.psf
done
cp /tmp/loader/stage2/wifi-state $R/usr/bin/wifi-state
chmod 755 $R/usr/bin/wifi-state
# A second, tiny initramfs for the decrypted kernel. It holds no keys.
S=/tmp/stage2
mkdir -p $S/bin
cp /usr/bin/busybox /tmp/wlreset $S/bin/
cp /tmp/loader/stage2/wifi-state $S/bin/
cp /tmp/loader/stage2/init $S/init
chmod 755 $S/init $S/bin/*
cp -r $F $S/font
ln -s busybox $S/bin/sh
(cd $S && find . | LC_ALL=C sort | busybox cpio -o -H newc -R 0:0 | gzip -9) > $R/usr/share/stage2.gz
cp /tmp/loader/init $R/init
cp /tmp/loader/report.sh $R/usr/bin/sbreport
chmod 755 $R/usr/bin/sbreport
cp /tmp/loader/handover.sh $R/usr/bin/sbhandover
chmod 755 $R/usr/bin/sbhandover
mkdir -p $R/usr/share/extras
cp /tmp/loader/extras/* $R/usr/share/extras/
chmod 644 $R/usr/share/extras/*
cp /tmp/loader/udhcpc.sh $R/etc/udhcpc.sh
chmod 755 $R/init $R/etc/udhcpc.sh

M=/usr/lib/modules/$KVER
mkdir -p $R$M
for m in ledtrig_timer sdhci_iproc mmc_block vfat nls_cp437 nls_ascii brcmfmac brcmfmac_cyw brcmfmac_wcc brcmfmac_bca ext4; do
    modprobe -S "$KVER" --show-depends "$m" | awk '/^insmod/{print $2}'
done | sort -u | while read -r ko; do cp --parents "$ko" $R; done
# Unpacked here: modprobe needs a library the image does not carry to read .xz.
find $R$M -name '*.ko.xz' -exec xz -d {} +
cp $M/modules.builtin $M/modules.order $R$M/
cp $M/modules.builtin.modinfo $R$M/ 2>/dev/null || true
depmod -b $R/usr "$KVER"
grep -q "brcmfmac\.ko:" $R$M/modules.dep
# The Pi 4's chip is Cypress: without its vendor module the driver gives up.
grep -q "brcmfmac-cyw\.ko:" $R$M/modules.dep
# The same driver options Raspberry Pi OS sets.
mkdir -p $R/etc/modprobe.d
echo "options brcmfmac roamoff=1 feature_disable=0x282000" > $R/etc/modprobe.d/brcmfmac.conf

for f in /usr/lib/firmware/brcm/brcmfmac43455-sdio*; do
    [ -e "$f" ] && cp -L "$f" $R/usr/lib/firmware/brcm/
done
cp -L /usr/lib/firmware/regulatory.db /usr/lib/firmware/regulatory.db.p7s $R/usr/lib/firmware/

cp /usr/lib/raspi-firmware/start4.elf /usr/lib/raspi-firmware/fixup4.dat $B/
cp /opt/kernel/bcm2711-rpi-4-b.dtb /opt/kernel/Image.gz $B/
cp /opt/kernel/overlays/* $B/overlays/
gzip -t $B/Image.gz
echo "$KVER" > $B/kernel-version
