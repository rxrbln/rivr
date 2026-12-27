#!/bin/sh
# Run only in a disposable krnl guest with the rivr tools on PATH.
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
# checks: ip ifconfig route arp
set -eu
test -e /dev/net/interfaces
ip addr show dev lo | grep -q 'inet 127.0.0.1/8'
ifconfig eth0 | grep -q '^eth0: UP mtu 1500'
if ip link show no-such-device; then exit 1; fi
ip addr add 192.0.2.1/24 dev eth0
ifconfig eth0 | grep -q 'inet 192.0.2.1/24'
route add 198.51.100.0/24 dev eth0 metric 4
ip route show dev eth0 | grep -q '^198.51.100.0/24 dev eth0 metric 4$'
ip route del 198.51.100.0/24 dev eth0
if route -n | grep -q '^198.51.100.0/24 '; then exit 1; fi
ip addr del 192.0.2.1/24 dev eth0
if ip addr show dev eth0 | grep -q 'inet 192.0.2.1/24'; then exit 1; fi
ifconfig eth0 mtu 1400
ip link show eth0 | grep -q '^eth0: UP mtu 1400'
ip link set dev eth0 mtu 1500
arp -n | grep -q '^Address Device HWaddress Flags'
ip neigh show dev eth0 | grep -q '^Address Device HWaddress Flags'
echo ok
