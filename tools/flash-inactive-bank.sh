#!/bin/sh
# Runs ON THE STICK, on a stock base (on yMod: odi system firmware install).
# Not this file: fw/build-image.sh writes <rootfs.bin>.flash.sh, a copy of it
# for one image (fw/scripts/flash-script.sh), with the image's MD5s and its
# model's stock kernel and version below. It writes
# /var/tmp/rootfs-mod.bin to the inactive bank, copies the running kernel
# next to it, verifies both, and arms a one-time trial boot.
#
#   cp rootfs.bin rootfs-mod.bin; cp rootfs.bin.flash.sh flash.sh
#   python3 tools/stick-nc.py push rootfs-mod.bin flash.sh
#   sh /var/tmp/flash.sh                                          (on the stick)
#
# It outlasts the telnet bridge's 60 s limit: run it in the background, as
# docs/models/dfp-34x-2iy3/first-flash.md does.
# It writes nothing unless the stick runs the stock firmware the image is built
# for: the image's kernel modules fit no other kernel, and another model has
# another one; nor does it write any image but the one it was made for.
# Before the first erase, sw_commit (the bank of every normal boot) is made the
# running bank if it is not, or nothing is written. So a power cut while
# writing, and a power cycle after the trial boot, return to the running bank;
# with a trial of the other bank still armed from earlier (sw_tryactive), after
# one failed boot of it. The new bank is not committed: do that with
# `nv setenv sw_commit <bank>` once it works.

IMG=/var/tmp/rootfs-mod.bin
# Filled in by fw/scripts/flash-script.sh
IMG_MD5=
WANT=
DEVICE=
VERSION=
KERNEL=

fail() { echo "ERROR: $*"; exit 1; }
# nv_is <name> <value>: the whole line, as nv prints its errors (which also
# hold a "=<n>") on stdout
nv_is() { nv getenv "$1" | grep -q "^$1=$2\$"; }
nv_set() { nv setenv "$1" "$2" && nv_is "$1" "$2"; }

[ -n "$IMG_MD5$WANT$DEVICE$VERSION$KERNEL" ] ||
	fail "this copy is for no image: use the <rootfs.bin>.flash.sh that fw/build-image.sh writes; nothing written"
[ ! -f /bin/nv.real ] || fail "this is yMod, whose nv refuses bank variables: use odi system firmware install; nothing written"
V=$(cat /proc/version)
case $V in
*"$KERNEL"*) ;;
*) fail "the image is for a $DEVICE with stock $VERSION; this stick's kernel is another: $V; nothing written" ;;
esac
read -r V _ < /etc/version
[ "$V" = "$VERSION" ] ||
	fail "the image is for a $DEVICE with stock $VERSION; this stick's /etc/version is '$V'; nothing written"
[ -f "$IMG" ] || fail "$IMG not found"
GOT=$(md5sum "$IMG" | cut -d" " -f1)
[ "$GOT" = "$IMG_MD5" ] || fail "$IMG is not the image this script was made for (md5 $GOT, want $IMG_MD5); nothing written"

if grep -q "root=31:5" /proc/cmdline; then
	BANK=1; K_SRC=/dev/mtdblock4; K_DST=6; R_DST=7
elif grep -q "root=31:7" /proc/cmdline; then
	BANK=0; K_SRC=/dev/mtdblock6; K_DST=4; R_DST=5
else
	fail "cannot tell which bank is running"
fi
RUN=$((1 - BANK))
echo "running bank $RUN, writing bank $BANK (mtd$K_DST kernel, mtd$R_DST rootfs)"

KEPT="boot settings untouched"
if ! nv_is sw_commit $RUN; then
	nv_set sw_commit $RUN || fail "cannot set sw_commit to the running bank $RUN; nothing written"
	echo "sw_commit was not the running bank: set to $RUN"
	KEPT="only sw_commit changed"
fi

echo "erasing rootfs mtd$R_DST"
flash_eraseall /dev/mtd$R_DST > /dev/null || fail "erase mtd$R_DST"
cat "$IMG" > /dev/mtd$R_DST || fail "write mtd$R_DST"
rm -f "$IMG"   # free RAM before handling the kernel
GOT=$(md5sum /dev/mtdblock$R_DST | cut -d" " -f1)
echo "rootfs md5 $GOT (want $WANT)"
[ "$GOT" = "$WANT" ] || fail "rootfs verify failed, $KEPT"

echo "erasing kernel mtd$K_DST, copying $K_SRC"
flash_eraseall /dev/mtd$K_DST > /dev/null || fail "erase mtd$K_DST"
cat $K_SRC > /dev/mtd$K_DST || fail "write mtd$K_DST"
KS=$(md5sum $K_SRC | cut -d" " -f1)
KD=$(md5sum /dev/mtdblock$K_DST | cut -d" " -f1)
echo "kernel md5 $KD (want $KS)"
[ "$KS" = "$KD" ] || fail "kernel verify failed, $KEPT"

nv_set sw_tryactive $BANK || fail "cannot set sw_tryactive"
echo "armed: sw_tryactive=$(nv getenv sw_tryactive | cut -d= -f2), sw_commit=$(nv getenv sw_commit | cut -d= -f2)"
echo "reboot to try bank $BANK; commit afterwards with: nv setenv sw_commit $BANK"
