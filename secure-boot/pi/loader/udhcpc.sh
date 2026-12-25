#!/bin/sh
# Called by udhcpc with the lease in the environment. No DNS is needed.
[ "$1" = bound ] || [ "$1" = renew ] || exit 0
ip addr flush dev "$interface"
ip addr add "$ip/${mask:-24}" broadcast + dev "$interface"
for gw in $router; do ip route add default via "$gw" dev "$interface"; break; done
exit 0
