#!/bin/sh
# Tests of tools/flash-inactive-bank.sh: the script with its paths moved to a
# fake root (files as partitions), stub nv and flash_eraseall that log their
# calls, and a PATH with only the stick's commands it may use.
#
#   sh tools/test-flash-inactive-bank.sh        (from anywhere)
set -u

SCRIPT=$(cd "$(dirname "$0")" && pwd)/flash-inactive-bank.sh
T=$(mktemp -d "${TMPDIR:-.}/flash-bank.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
R=$T/root
fails=0 n=0
FW=$(cd "$(dirname "$0")/../fw" && pwd)
# shellcheck source=../fw/models/model.sh
. "$FW/models/model.sh"

ok() { n=$((n + 1)); }
bad() { n=$((n + 1)); fails=$((fails + 1)); echo "FAIL: $case: $*" >&2; cat "$T/out" "$T/log" >&2; }
has() { if grep -q -- "$1" "$2"; then ok; else bad "$2 lacks: $1"; fi; }
lacks() { if grep -q -- "$1" "$2"; then bad "$2 has: $1"; else ok; fi; }
same() { if cmp -s "$1" "$2"; then ok; else bad "$1 differs from $2"; fi; }

mkdir -p "$T/bin" "$R/proc" "$R/dev" "$R/var/tmp" "$R/bin"
for c in cat cut grep md5sum rm; do ln -s "$(command -v $c)" "$T/bin/$c"; done
sed -e "s,/proc/cmdline,$R&,g; s,/proc/version,$R&,g; s,/dev/mtd,$R&,g; s,/var/tmp/,$R&,g; s,/bin/nv\.real,$R&,g" \
	"$SCRIPT" >"$T/script"
SH=$(command -v sh)

# Stock nv: getenv prints name=value; errors go to stdout with status 5.
# NV_FAIL=<name>: setting it fails; NV_LOST=<name>: reported done, not stored.
cat >"$T/bin/nv" <<EOF
#!$SH
echo "nv \$*" >>"$T/log"
case \$1 in
getenv)
	[ -z "\${NV_UNREADABLE:-}" ] || { echo "Error: rtk_env_get failed. rv=1"; exit 5; }
	echo "\$2=\$(cat "$T/env.\$2")" ;;
setenv)
	[ "\${NV_FAIL:-}" != "\$2" ] || { echo "Error: rtk_env_set failed. rv=1"; exit 5; }
	[ "\${NV_LOST:-}" = "\$2" ] || echo "\$3" >"$T/env.\$2" ;;
esac
EOF
# A partition is one file under both its names (mtdN, mtdblockN); an erase
# leaves it empty.
cat >"$T/bin/flash_eraseall" <<EOF
#!$SH
echo "erase \${1##*/}" >>"$T/log"
: >"\$1"
EOF
chmod +x "$T/bin/nv" "$T/bin/flash_eraseall"

kernel() { echo "Linux version 2.6.30.9 (root@ubuntu) (gcc version 4.4.6 (Realtek RSDK-1.5.6p2) ) $1" >"$R/proc/version"; }
# setup <case> <running rootfs mtd> <sw_commit>
setup() {
	case=$1
	echo "console=ttyS0 root=31:$2 rootfstype=squashfs" >"$R/proc/cmdline"
	kernel "$MODEL_STOCK_KERNEL"
	for m in 4 5 6 7; do
		echo "old $m" >"$R/dev/mtd$m"
		ln -sf "mtd$m" "$R/dev/mtdblock$m"
		cp "$R/dev/mtd$m" "$T/before.$m"
	done
	echo "$3" >"$T/env.sw_commit"
	echo 2 >"$T/env.sw_tryactive"
	echo "new image" >"$R/var/tmp/rootfs-mod.bin"
	cp "$R/var/tmp/rootfs-mod.bin" "$T/img"
	md5=$(md5sum <"$T/img" | cut -d' ' -f1)
	: >"$T/log"
}
# flash <want rc> [<md5>]
flash() {
	PATH=$T/bin "$SH" "$T/script" "${2-$md5}" >"$T/out" 2>&1 </dev/null
	rc=$?
	if [ $rc = "$1" ]; then ok; else bad "exit status $rc, want $1"; fi
}
env_is() { if [ "$(cat "$T/env.$1")" = "$2" ]; then ok; else bad "$1 is $(cat "$T/env.$1"), want $2"; fi; }
nothing_written() {
	lacks '^erase' "$T/log"
	for m in 4 5 6 7; do same "$R/dev/mtd$m" "$T/before.$m"; done
}

# The script runs alone on the stick, with its own copy of these.
case="the script's copy of model.conf"
: >"$T/out"; : >"$T/log"
if grep -qxF "KERNEL='$MODEL_STOCK_KERNEL'" "$SCRIPT"; then ok; else
	bad "KERNEL is not $MODEL's MODEL_STOCK_KERNEL ($MODEL_STOCK_KERNEL)"
fi

setup "sw_commit is the running bank (0)" 5 0
flash 0
lacks 'setenv sw_commit' "$T/log"
lacks 'sw_commit was' "$T/out"
has '^running bank 0, writing bank 1 (mtd6 kernel, mtd7 rootfs)$' "$T/out"
has '^armed: sw_tryactive=1, sw_commit=0$' "$T/out"
same "$R/dev/mtd7" "$T/img"
same "$R/dev/mtd6" "$T/before.4"
same "$R/dev/mtd4" "$T/before.4"
same "$R/dev/mtd5" "$T/before.5"

setup "sw_commit is the bank to be written (0)" 7 0
flash 0
has '^sw_commit was not the running bank: set to 1$' "$T/out"
has '^armed: sw_tryactive=0, sw_commit=1$' "$T/out"
case $(grep -E '^(erase|nv setenv)' "$T/log") in
'nv setenv sw_commit 1
erase mtd5
erase mtd4
nv setenv sw_tryactive 0') ok ;;
*) bad "wrong order of writes" ;;
esac

setup "a bad image after sw_commit was set" 7 0
flash 1 00000000000000000000000000000000
has 'rootfs verify failed, only sw_commit changed$' "$T/out"
env_is sw_commit 1
env_is sw_tryactive 2

setup "a bad image, sw_commit right" 7 1
flash 1 00000000000000000000000000000000
has 'rootfs verify failed, boot settings untouched$' "$T/out"

setup "sw_commit can't be set" 7 0
NV_FAIL=sw_commit flash 1
has '^ERROR: cannot set sw_commit to the running bank 1; nothing written$' "$T/out"
nothing_written

setup "sw_commit doesn't stick" 7 0
NV_LOST=sw_commit flash 1
has '^ERROR: cannot set sw_commit' "$T/out"
nothing_written

setup "sw_commit can't be read" 7 1
NV_UNREADABLE=1 flash 1
has '^ERROR: cannot set sw_commit' "$T/out"
nothing_written

setup "sw_tryactive can't be set" 7 1
NV_FAIL=sw_tryactive flash 1
has '^ERROR: cannot set sw_tryactive$' "$T/out"
lacks '^armed' "$T/out"

setup "no image: sw_commit left alone" 7 0
rm "$R/var/tmp/rootfs-mod.bin"
flash 1
has 'not found$' "$T/out"
env_is sw_commit 0
nothing_written

setup "another model: the 2C3's kernel" 7 0
kernel '#141 Fri Sep 23 19:36:10 CST 2022 [V1.0-]'
flash 1
has "^ERROR: this stick does not run the ${MODEL_NAME##*-}'s stock $MODEL_STOCK_VERSION, .*#141 .*; nothing written$" "$T/out"
env_is sw_commit 0
nothing_written

setup "another stock version: a later build" 7 1
kernel '#222 Fri Jun 20 16:57:13 CST 2025 [V1.7.1]'
flash 1
has '; nothing written$' "$T/out"
nothing_written

setup "no /proc/version" 7 1
rm "$R/proc/version"
flash 1
has '; nothing written$' "$T/out"
nothing_written

setup "yMod" 7 1
: >"$R/bin/nv.real"
flash 1
has '^ERROR: this is yMod' "$T/out"
nothing_written
rm "$R/bin/nv.real"

echo "flash-inactive-bank: $n checks, $fails failed"
[ $fails = 0 ]
