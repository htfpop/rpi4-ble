#!/bin/bash
# Run time: add your keys and Wi-Fi, sign, and write /out/sdcard.  Mounts: /keys, /out
set -euo pipefail
W=/tmp/work
mkdir -p $W && cd $W
cp -a /opt/initroot root
mkdir root/etc/sb
cp /keys/pico.crt /keys/pi.crt /keys/pi.key /keys/sign.pub root/etc/sb/
chmod 600 root/etc/sb/pi.key

value() { sed -n "s/^$1=//p" /keys/wifi.conf | tr -d '\r' | head -1; }
SSID=$(value SSID); PASSWORD=$(value PASSWORD); COUNTRY=$(value COUNTRY)
[ -n "$SSID" ] && [ ${#PASSWORD} -ge 8 ] || { echo "error: fill in SSID and PASSWORD in wifi.conf"; exit 1; }
printf 'country=%s\nnetwork={\n ssid="%s"\n psk="%s"\n}\n' "${COUNTRY:-US}" "$SSID" "$PASSWORD" \
    > root/etc/wpa_supplicant.conf
chmod 600 root/etc/wpa_supplicant.conf

(cd root && find . | LC_ALL=C sort | cpio -o -H newc -R 0:0 --quiet | gzip -9) > initramfs.gz
cp /opt/boot/Image.gz /opt/pi/loader.its .
# mkimage writes the public key into this .dtb; the firmware passes it to U-Boot.
cp /opt/boot/bcm2711-rpi-4-b.dtb control.dtb
/opt/uboot/mkimage -f loader.its -k /keys -K control.dtb -r loader.itb > mkimage.log 2>&1 || { cat mkimage.log; exit 1; }
fdtget control.dtb /signature/key-sign required | grep -qx conf

echo "checking the signature the way U-Boot will..."
/opt/uboot/fit_check_sign -f loader.itb -k control.dtb -c conf > check.log 2>&1 || { cat check.log; exit 1; }
# An image nobody signed must fail the same check, or the check means nothing.
/opt/uboot/mkimage -f loader.its unsigned.itb > /dev/null
if /opt/uboot/fit_check_sign -f unsigned.itb -k control.dtb -c conf > check2.log 2>&1; then
    echo "error: an unsigned image passed verification"; exit 1
fi
echo "signature OK; unsigned copy rejected"

rm -rf /out/sdcard && mkdir -p /out/sdcard
cp -r /opt/boot/start4.elf /opt/boot/fixup4.dat /opt/boot/overlays /out/sdcard/
cp control.dtb /out/sdcard/bcm2711-rpi-4-b.dtb
cp /opt/uboot/u-boot.bin loader.itb /out/sdcard/
# U-Boot hangs on a Pi 4 unless the UART is enabled.
cat > /out/sdcard/config.txt <<'END'
arm_64bit=1
kernel=u-boot.bin
enable_uart=1
disable_splash=1

# Fill the TV: no black border, and the standard 1080p TV picture (CEA mode 16).
# Remove the hdmi_ lines to let the firmware choose the mode by itself.
disable_overscan=1
hdmi_group:0=1
hdmi_mode:0=16
hdmi_group:1=1
hdmi_mode:1=16
END
du -sh /out/sdcard
