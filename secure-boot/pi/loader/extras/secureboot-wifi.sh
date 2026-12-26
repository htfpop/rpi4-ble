# Record on the boot drive (netdiag.txt, readable on a PC) whether Wi-Fi came up
# after a secure boot.
out=/boot/firmware/netdiag.txt
{
    echo "kernel $(uname -r)"
    sleep 30
    if [ -e /sys/class/net/wlan0 ]; then echo "wlan0 is present"; else echo "wlan0 is missing"; fi
    ip -br address
    lsmod | grep brcm
    grep -i -e WL_ON /sys/kernel/debug/gpio
    dmesg | grep -i -e brcmf -e mmc1 -e mmcnr
} > $out 2>&1
sync
