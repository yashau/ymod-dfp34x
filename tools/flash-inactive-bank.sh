#!/bin/sh
# Run ON THE STICK, on a stock base (on yMod: odi system firmware install).
# Writes /var/tmp/rootfs-mod.bin to the inactive bank, copies the running
# kernel next to it, verifies both, and arms a one-time trial boot.
#
#   python3 tools/stick-nc.py push rootfs-mod.bin tools/flash-inactive-bank.sh
#   sh /var/tmp/flash-inactive-bank.sh <expected-padded-md5>      (on the stick)
#
# It outlasts the telnet bridge's 60 s limit: run it in the background, as
# docs/models/dfp-34x-2iy3/first-flash.md does. <expected-padded-md5> is printed by
# fw/build-image.sh (or tools/padded-md5.py).
# It writes nothing unless the running kernel is the one yMod is built for: the
# image's kernel modules fit no other, and another model has another kernel.
# Before the first erase, sw_commit (the bank of every normal boot) is made the
# running bank if it is not, or nothing is written. So a power cut while
# writing, and a power cycle after the trial boot, return to the running bank;
# with a trial of the other bank still armed from earlier (sw_tryactive), after
# one failed boot of it. The new bank is not committed: do that with
# `nv setenv sw_commit <bank>` once it works.

IMG=/var/tmp/rootfs-mod.bin
WANT=$1
# The 2IY3's stock V1.1.4-250620, as /proc/version has it
KERNEL='#221 Fri Jun 20 16:57:13 CST 2025 [V1.7.1]'

fail() { echo "ERROR: $*"; exit 1; }
# nv_is <name> <value>: the whole line, as nv prints its errors (which also
# hold a "=<n>") on stdout
nv_is() { nv getenv "$1" | grep -q "^$1=$2\$"; }
nv_set() { nv setenv "$1" "$2" && nv_is "$1" "$2"; }

[ -n "$WANT" ] || fail "usage: sh -s <expected-padded-md5>"
[ ! -f /bin/nv.real ] || fail "this is yMod, whose nv refuses bank variables: use odi system firmware install; nothing written"
V=$(cat /proc/version)
case $V in
*"$KERNEL"*) ;;
*) fail "this stick does not run the 2IY3's stock V1.1.4-250620, the only one yMod is for: $V; nothing written" ;;
esac
[ -f "$IMG" ] || fail "$IMG not found"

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
