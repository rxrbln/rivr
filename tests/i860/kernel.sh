#!/bin/bash
# Build the Linux/i860 boot disk with the batch init (tests/i860/init.c) out
# of tree into objs/i860/linux, cached; prints the path of bootdisk.img.
# Exit 77: the i860 tree (toolchain, kernel source, config) is missing.
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
source /etc/profile
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
I860=${I860:-$HOME/src/i860}
objs=$root/objs/i860
tc=$I860/objs/install/bin
src=$I860/objs/linux-src
base=$I860/objs/linux-i860/.config
sysroot=$I860/objs/linux-i860/sysroot/include
cmdline=${I860_CMDLINE:-console=ttyS0,9600 loglevel=3}
cross=i860-unknown-linux-gnu-
out=$objs/linux
disk=$out/arch/i860/boot/bootdisk.img

skip() { echo "i860 kernel: $*" >&2; exit 77; }
[ -x $tc/${cross}gcc ] || skip "no cross compiler $tc/${cross}gcc"
[ -f $src/Makefile ] && [ -e $src/arch/i860 ] || skip "no kernel source $src"
[ -f $base ] || skip "no kernel config $base"
[ -f $sysroot/nolibc.h ] || skip "no nolibc sysroot $sysroot"
export PATH=$tc:$PATH

mkdir -p $objs/init $out
exec 9> $objs/kernel.lock
flock 9

# rebuild when our sources, the base config or the i860 tree's kernel build change
stamp=$( { cat "$here/kernel.sh" "$here/init.c" $base; echo "$cmdline";
	stat -c '%n %Y' $I860/objs/linux-i860/vmlinux $tc/${cross}gcc 2> /dev/null; } | sha256sum)
if [ -f $disk ] && [ "$(cat $objs/kernel.stamp 2> /dev/null)" = "$stamp" ]; then
	echo $disk
	exit 0
fi
rm -f $objs/kernel.stamp

log=$objs/kernel-build.log
${cross}gcc -Os -static -nostdlib -fno-use-linker-plugin -fno-asynchronous-unwind-tables \
	-Wall -Wextra -include nolibc.h -isystem $sysroot -o $objs/init/init "$here/init.c" -lgcc > $log 2>&1 &&
	${cross}strip -s $objs/init/init >> $log 2>&1 || { cat $log >&2; echo "i860 kernel: init build failed" >&2; exit 1; }
cat > $objs/init/initramfs.list <<LIST
dir /dev 0755 0 0
nod /dev/console 0600 0 0 c 5 1
dir /proc 0755 0 0
dir /bin 0755 0 0
dir /run 0755 0 0
dir /tmp 1777 0 0
file /init $objs/init/init 0755 0 0
LIST

cp $base $out/.config
# the frame buffer console costs seconds of emulated time at boot
$src/scripts/config --file $out/.config \
	--set-str INITRAMFS_SOURCE $objs/init/initramfs.list \
	--set-str CMDLINE "$cmdline" --enable CMDLINE_FORCE \
	--disable FRAMEBUFFER_CONSOLE
kmake() { make -C $src O=$out ARCH=i860 CROSS_COMPILE=$cross "$@"; }
start=$(date +%s)
if ! { kmake olddefconfig && kmake -j$(nproc) bootdisk; } >> $log 2>&1; then
	tail -30 $log >&2
	echo "i860 kernel: build failed, see $log" >&2
	exit 1
fi
# the image is loaded at the kernel base and must end below the firmware area
end=$(${cross}nm $out/vmlinux | awk '$3 == "_end" { print $1 }')
if [ -z "$end" ] || [ $((0x$end)) -gt $((0xfffae000)) ]; then
	echo "i860 kernel: image end 0x$end overlaps the firmware area" >&2
	exit 1
fi
echo "i860 kernel: built in $(( $(date +%s) - start )) s" >&2
echo "$stamp" > $objs/kernel.stamp
echo $disk
