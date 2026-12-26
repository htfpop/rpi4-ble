# Record on the boot drive (netdiag.txt, readable on a PC) whether Wi-Fi came up
# after a secure boot: once as soon as the system starts, and again 30 s later.
out=/boot/firmware/netdiag.txt
report() {
    echo "== $1, up $(cut -d' ' -f1 /proc/uptime) s, kernel $(uname -r)"
    if [ -e /sys/class/net/wlan0 ]; then echo "wlan0 is present"; else echo "wlan0 is missing"; fi
    ip -br address
    lsmod | grep brcm
    grep -i -e WL_ON /sys/kernel/debug/gpio
    dmesg | grep -i -e brcmf -e mmc1 -e mmcnr
}
report "system started" > $out 2>&1
sync
sleep 30
report "30 s later" >> $out 2>&1
sync
