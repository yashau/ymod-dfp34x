#!/bin/sh
# Tests of tools/flash-inactive-bank.sh as fw/scripts/flash-script.sh makes it
# for an image of each model: with its paths moved to a fake root (files as
# partitions), stub nv and flash_eraseall that log their calls, and a PATH
# with only the stick's commands it may use. And that no model's script writes
# on another model's stick, or another image.
#
#   sh tools/test-flash-inactive-bank.sh        (from anywhere)
set -u

T=$(mktemp -d "${TMPDIR:-.}/flash-bank.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
R=$T/root
fails=0 n=0
FW=$(cd "$(dirname "$0")/../fw" && pwd)
models=$(for d in "$FW"/models/*/model.conf; do d=${d%/*}; echo "${d##*/}"; done)

ok() { n=$((n + 1)); }
bad() { n=$((n + 1)); fails=$((fails + 1)); echo "FAIL: $case: $*" >&2; cat "$T/out" "$T/log" >&2; }
has() { if grep -q -- "$1" "$2"; then ok; else bad "$2 lacks: $1"; fi; }
lacks() { if grep -q -- "$1" "$2"; then bad "$2 has: $1"; else ok; fi; }
same() { if cmp -s "$1" "$2"; then ok; else bad "$1 differs from $2"; fi; }

mkdir -p "$T/bin" "$R/proc" "$R/dev" "$R/etc" "$R/var/tmp" "$R/bin"
for c in cat cut grep md5sum rm; do ln -s "$(command -v $c)" "$T/bin/$c"; done
# script <image> [<model>]: made for it, with the stick's paths under $R
script() {
	sh "$FW/scripts/flash-script.sh" "$@" >"$T/made" || return
	sed -e "s,/proc/cmdline,$R&,g; s,/proc/version,$R&,g; s,/etc/version,$R&,g; s,/dev/mtd,$R&,g" \
		-e "s,/var/tmp/,$R&,g; s,/bin/nv\.real,$R&,g" "$T/made" >"$T/script"
}
# image <file> <model>: a stand-in with its manifest. The padded MD5 is the
# file's own: the fake partitions aren't padded.
image() {
	echo "image for $2" >"$1"
	printf 'device = "%s"\nimage_sha256 = "%s"\npadded_md5 = "%s"\n' "$2" \
		"$(sha256sum <"$1" | cut -d' ' -f1)" "$(md5sum <"$1" | cut -d' ' -f1)" >"$1.manifest"
}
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
# leaves it empty. WRITE_LOST=1: what is written after it is lost.
cat >"$T/bin/flash_eraseall" <<EOF
#!$SH
echo "erase \${1##*/}" >>"$T/log"
[ -z "\${WRITE_LOST:-}" ] || { rm "\$1"; $(command -v ln) -s /dev/null "\$1"; }
: >"\$1"
EOF
chmod +x "$T/bin/nv" "$T/bin/flash_eraseall"

kernel() { echo "Linux version 2.6.30.9 (root@ubuntu) (gcc version 4.4.6 (Realtek RSDK-1.5.6p2) ) $1" >"$R/proc/version"; }
# stick <model>: its stock firmware runs
stick() {
	# shellcheck source=../fw/models/model.sh disable=SC2034 # model.sh reads MODEL
	(MODEL=$1; . "$FW/models/model.sh"; echo "$MODEL_STOCK_KERNEL" >"$T/kernel"; echo "$MODEL_STOCK_VERSION" >"$T/version")
	kernel "$(cat "$T/kernel")"
	echo "$(cat "$T/version") --  Thu Jan 1 00:00:00 CST 1970" >"$R/etc/version"
}
# setup <case> <running rootfs mtd> <sw_commit>
setup() {
	case="$m: $1"
	echo "console=ttyS0 root=31:$2 rootfstype=squashfs" >"$R/proc/cmdline"
	stick "$m"
	for p in 4 5 6 7; do
		rm -f "$R/dev/mtd$p"
		echo "old $p" >"$R/dev/mtd$p"
		ln -sf "mtd$p" "$R/dev/mtdblock$p"
		cp "$R/dev/mtd$p" "$T/before.$p"
	done
	echo "$3" >"$T/env.sw_commit"
	echo 2 >"$T/env.sw_tryactive"
	cp "$T/img" "$R/var/tmp/rootfs-mod.bin"
	: >"$T/log"
}
# flash <want rc>
flash() {
	PATH=$T/bin "$SH" "$T/script" >"$T/out" 2>&1 </dev/null
	rc=$?
	if [ $rc = "$1" ]; then ok; else bad "exit status $rc, want $1"; fi
}
env_is() { if [ "$(cat "$T/env.$1")" = "$2" ]; then ok; else bad "$1 is $(cat "$T/env.$1"), want $2"; fi; }
nothing_written() {
	lacks '^erase' "$T/log"
	for p in 4 5 6 7; do same "$R/dev/mtd$p" "$T/before.$p"; done
}

for m in $models; do
image "$T/img" "$m"
script "$T/img"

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
WRITE_LOST=1 flash 1
has 'rootfs verify failed, only sw_commit changed$' "$T/out"
env_is sw_commit 1
env_is sw_tryactive 2

setup "a bad image, sw_commit right" 7 1
WRITE_LOST=1 flash 1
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

# Every other model's script on this model's stick, and another image.
for o in $models; do
	[ "$o" != "$m" ] || continue
	image "$T/other" "$o"
	script "$T/other"
	refused="^ERROR: the image is for a $o with stock .*; nothing written\$"
	setup "the $o's script and image" 7 0
	cp "$T/other" "$R/var/tmp/rootfs-mod.bin"
	flash 1
	has "$refused" "$T/out"
	env_is sw_commit 0
	nothing_written

	# the kernel and the version each refuse it alone
	for f in etc/version proc/version; do
		setup "the $o's script and image, this model's /$f only" 7 0
		cp "$R/$f" "$T/v"; stick "$o"; cp "$T/v" "$R/$f"
		cp "$T/other" "$R/var/tmp/rootfs-mod.bin"
		flash 1
		has "$refused" "$T/out"
		env_is sw_commit 0
		nothing_written
	done

	script "$T/img"
	setup "this model's script, the $o's image" 7 0
	cp "$T/other" "$R/var/tmp/rootfs-mod.bin"
	flash 1
	has '^ERROR: .* is not the image this script was made for .*; nothing written$' "$T/out"
	env_is sw_commit 0
	nothing_written
done

setup "another stock version: a later build" 7 1
kernel "$(sed 's/^#./#9/' "$T/kernel")"
flash 1
has '; nothing written$' "$T/out"
nothing_written

setup "no /etc/version" 7 1
rm "$R/etc/version"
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

done

case="not made for an image"
: >"$T/log"
sed "s,/bin/nv\.real,$R&,g" "$FW/../tools/flash-inactive-bank.sh" >"$T/script"
flash 1
has '^ERROR: this copy is for no image' "$T/out"

case="made for an image its manifest does not describe"
echo more >>"$T/img"
if script "$T/img" 2>"$T/out"; then bad "accepted"; else ok; fi
has 'is not the image' "$T/out"

case="made for a stock dump"
if script "$T/img" "$m" 2>"$T/out"; then bad "a short dump accepted"; else ok; fi
has 'not a dump of a whole rootfs partition' "$T/out"
head -c $((0x274000)) /dev/zero >"$T/dump"
if script "$T/dump" "$m" 2>"$T/out"; then ok; else bad "refused"; fi
if script "$T/dump" no-such-model 2>"$T/out"; then bad "an unknown model accepted"; else ok; fi

echo "flash-inactive-bank: $n checks, $fails failed"
[ $fails = 0 ]
