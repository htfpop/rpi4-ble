# After a secure boot the Wi-Fi chip can fail to start ("mmc1: Failed to
# initialize"). Restarting its SD controller power-cycles it. What happened is
# written to netdiag.txt on the boot drive, to read on a PC.
dev=fe300000.mmcnr
platform=/sys/bus/platform
out=/boot/firmware/netdiag.txt
note() { echo "$(cut -d' ' -f1 /proc/uptime)s $*" >> $out; sync; }
chip() { grep -i -e 'WL_ON' -e 'WL_REG' /sys/kernel/debug/gpio 2>/dev/null; }

: > $out
note "kernel $(uname -r)"
sleep 8
driver=$(readlink -f $platform/devices/$dev/driver)
for try in 1 2 3 4; do
    [ -e /sys/class/net/wlan0 ] && break
    note "no wlan0, restarting $dev (try $try); $(chip)"
    [ -e $platform/devices/$dev/driver ] && echo $dev > $driver/unbind
    sleep $try
    echo $dev > $driver/bind || note "could not restart $dev"
    sleep 6
done
if [ -e /sys/class/net/wlan0 ]; then note "wlan0 is present"; else note "wlan0 still missing"; fi
sleep 30
{
    ip -br address
    lsmod | grep brcm
    dmesg | grep -i -e brcmf -e mmc1 -e mmcnr -e pwrseq
} >> $out 2>&1
sync
