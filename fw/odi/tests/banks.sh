#!/bin/sh
# What `odi show` and `odi system firmware status` say each firmware bank
# holds, with odi-host (fake backend) on a fake root and synthetic images
# (tests/mkbank.py). Needs python3.
# usage: sh tests/banks.sh ./odi-host
set -u

ODI=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
HERE=$(cd "$(dirname "$0")" && pwd)
command -v python3 >/dev/null || { echo "banks: python3 is needed" >&2; exit 1; }
T=$(mktemp -d "${TMPDIR:-.}/odi-banks.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
R=$T/root
export ODI_CONFIG_DIR="$T/cfg" ODI_RUN_DIR="$T/run" ODI_FAKE_LOG="$T/log" ODI_FAKE_ROOT="$R"
export ODI_MANIFEST="$T/own"
mkdir -p "$T/cfg" "$T/run" "$R/proc" "$R/dev" "$R/fake"
fails=0 n=0

ok() { n=$((n + 1)); }
bad() { n=$((n + 1)); fails=$((fails + 1)); echo "FAIL: $*" >&2; }
run() {
	want=$1; shift
	timeout 60 "$ODI" "$@" >"$T/out" 2>&1 </dev/null
	rc=$?
	if [ "$rc" = "$want" ]; then ok; else bad "odi $* -> rc $rc, want $want"; cat "$T/out" >&2; fi
}
has() { if grep -q -- "$1" "$2"; then ok; else bad "$2 lacks: $1"; cat "$2" >&2; fi; }
lacks() { if grep -q -- "$1" "$2"; then bad "$2 has: $1"; cat "$2" >&2; else ok; fi; }

SIZE=131072
cat >"$R/proc/mtd" <<'EOF'
dev:    size   erasesize  name
mtd1: 00000400 00001000 "env"
mtd4: 00004000 00001000 "k0"
mtd5: 00020000 00001000 "r0"
mtd6: 00004000 00001000 "k1"
mtd7: 00020000 00001000 "r1"
EOF
echo "console=ttyS0 root=31:5" >"$R/proc/cmdline"
head -c 16384 /dev/zero >"$R/dev/mtd4"
head -c 16384 /dev/zero >"$R/dev/mtd6"
head -c $SIZE /dev/zero | tr '\0' '\377' >"$T/erased"
cp "$T/erased" "$R/dev/mtd5"

manifest() { # <version>
	cat <<EOF
# odi image manifest (fw/scripts/assemble-rootfs.sh)
device = "${MODEL_DEVICE:?run by make}"
version = "$1"
commit = "0123456789abcdef0123456789abcdef01234567"
build_time = 1765000000
payload_sha256 = "$(printf '%064d' 0)"
EOF
}
manifest 0.1.0+g0123456789ab >"$T/own"
manifest 0.1.0-debug+gba9876543210 >"$T/other"
STOCK="$MODEL_STOCK_VERSION --  Fri Jun 20 04:58:34 PM CST 2025"
mkbank() { out=$1; shift; python3 -I "$HERE/mkbank.py" "$out" size=$SIZE "$@" || bad "mkbank $*"; }
OWN='0: yMod 0.1.0+g0123456789ab (running, committed)'

# is <what bank 1 holds>: both commands say so, the same way
is() {
	run 0 system firmware status
	if grep -qxF "banks       $OWN; 1: $1" "$T/out"; then ok; else bad "status: not \"$1\" ($what)"; cat "$T/out" >&2; fi
	grep '^banks \|^olt version ' "$T/out" >"$T/status"
	run 0 show
	grep '^banks \|^olt version ' "$T/out" | cmp -s - "$T/status" || bad "show and status differ ($what)"
}
# holds <what> <mkbank argument>...: an image in bank 1
holds() { what=$1; shift; mkbank "$R/dev/mtd7" "$@"; is "$what"; }

# -- images that are whole, in every layout squashfs has for these files
for how in "" raw=1 nofrag=1 ext=1 noend=1 fill=600 "fill=600 ext=1 nofrag=1"; do
	# shellcheck disable=SC2086 # options, split on purpose
	holds 'yMod 0.1.0-debug+gba9876543210' manifest="$T/other" version="$STOCK" $how
	# shellcheck disable=SC2086
	holds "stock $MODEL_STOCK_VERSION" version="$STOCK" $how
done
holds 'unknown firmware'
# an odi image whose manifest is missing or broken is not stock
holds 'yMod, version unknown' odidir=1 version="$STOCK"
printf 'version = "1\n' >"$T/broken"
holds 'yMod, version unknown' manifest="$T/broken" version="$STOCK"
holds 'stock, version unknown' version=
holds 'stock, version unknown' version="$(printf '\033[2J')"
holds 'no valid image' version="$STOCK" slack=1
holds 'unknown (not a squashfs 4.0 LZMA image)' version="$STOCK" comp=1

# -- no image, or not a whole one
what=erased; cp "$T/erased" "$R/dev/mtd7"; is 'no valid image'
what=zeros; head -c $SIZE /dev/zero >"$R/dev/mtd7"; is 'no valid image'
what=noise; head -c $SIZE /dev/urandom >"$R/dev/mtd7"; is 'no valid image'
what=unreadable; rm "$R/dev/mtd7"; is 'unknown (mtd7 not readable)'
mkbank "$T/new" manifest="$T/other" version="$STOCK" fill=500
mkbank "$T/old" version="$STOCK" fill=600
used=$(python3 -I -c 'import struct,sys; print(struct.unpack("<Q", open(sys.argv[1], "rb").read()[40:48])[0])' "$T/new")
# half written: the new image's start over an erased bank, or an older image
for cut in 96 1024 4096 $((used / 2)) $((used - 4096)); do
	for under in erased old; do
		what="$cut bytes over $under"
		{ head -c "$cut" "$T/new"; tail -c +$((cut + 1)) "$T/$under"; } >"$R/dev/mtd7"
		is 'no valid image'
	done
done
what="all but the last byte"
{ head -c $((used - 1)) "$T/new"; cat "$T/erased"; } | head -c $SIZE >"$R/dev/mtd7"
is 'no valid image'
# a superblock that points outside the image, or claims more than the bank
poke() { # <offset> <hex bytes>
	what="$2 at $1"
	cp "$T/new" "$R/dev/mtd7"
	python3 -I -c 'import sys; f = open(sys.argv[1], "r+b"); f.seek(int(sys.argv[2])); f.write(bytes.fromhex(sys.argv[3]))' "$R/dev/mtd7" "$1" "$2"
}
for at in 40 48 64 72 80; do
	poke $at ffffffffffffff7f; is 'no valid image'
	poke $at 0000000000000000; is 'no valid image'
done
poke 32 ffffffffffff0000; is 'no valid image' # the root inode
poke 16 00000000; is "no valid image" # no fragments
poke 12 ffffffff; is 'no valid image' # block size

# -- a bank's part in the boot, and the version the OLT is told
cp "$T/new" "$R/dev/mtd7"
O='yMod 0.1.0-debug+gba9876543210'
FAKE_TRYACTIVE=1 run 0 system firmware status
has "^banks       $OWN; 1: $O (trial at the next boot)\$" "$T/out"
lacks 'sw_' "$T/out"
FAKE_TRYACTIVE=2 run 0 show
has "^banks       $OWN; 1: $O\$" "$T/out"
lacks 'sw_version\|sw_active' "$T/out"
has '^olt version V1$' "$T/out" # U-Boot's sw_version0
# on trial: bank 1 runs, bank 0 (read from its MTD) is the committed one
cp "$T/old" "$R/dev/mtd5"
echo "console=ttyS0 root=31:7" >"$R/proc/cmdline"
run 0 show
has "^banks       0: stock $MODEL_STOCK_VERSION (committed); 1: yMod 0.1.0+g0123456789ab (running)\$" "$T/out"
has "^olt version $MODEL_STOCK_VERSION\$" "$T/out" # sw_version1 is unset: stock's
FAKE_COMMIT=x run 0 show
has '1: yMod 0.1.0+g0123456789ab (running); no bank committed$' "$T/out"
printf '[omci]\nolt_mode = "huawei"\n' >"$T/cfg/odi.toml"
run 0 show
has '^olt version V1R007C00S001$' "$T/out"
printf '[omci]\nsw_version = ["A1", "B2"]\n' >"$T/cfg/odi.toml"
run 0 show
has '^olt version B2$' "$T/out"
ln -s "$ODI" "$T/flash"
"$T/flash" get OMCI_SW_VER2 >"$T/out" 2>&1
has '^OMCI_SW_VER2=B2$' "$T/out"
# one omci_app set in this boot wins, as in `flash get`
"$T/flash" set OMCI_SW_VER2 C3 >"$T/out" 2>&1
run 0 show
has '^olt version C3$' "$T/out"
rm "$T/cfg/odi.toml" "$T/run/flash-set"
# what cannot be read is said
rm "$T/own"
run 0 show
has '1: yMod, version unknown (running)$' "$T/out"
manifest 0.1.0+g0123456789ab >"$T/own"
cp "$R/proc/mtd" "$T/mtd"
sed '/"env"/d' "$T/mtd" >"$R/proc/mtd"
run 1 system firmware status
has '(running); U-Boot environment not readable$' "$T/out"
sed '/"r1"/d' "$T/mtd" >"$R/proc/mtd"
run 0 show
has '^banks       (/proc/mtd has no k0, r0, k1 and r1 partitions)$' "$T/out"
cp "$T/mtd" "$R/proc/mtd"

# -- while an install writes the bank: no image until it is whole, and the
# install is not disturbed. Each step feeds it some blocks and waits until it
# has written them.
echo "console=ttyS0 root=31:5" >"$R/proc/cmdline"
cp "$T/old" "$R/dev/mtd7"
head -c "$used" "$T/new" >"$T/img"
{
	manifest 0.1.0-debug+gba9876543210
	echo "image_size = $used"
	echo "image_sha256 = \"$(sha256sum <"$T/img" | cut -d' ' -f1)\""
	echo "partition_size = $SIZE"
	echo "padded_md5 = \"$(md5sum <"$T/new" | cut -d' ' -f1)\""
} >"$T/img.manifest"
: >"$T/log"
mkfifo "$T/pipe"
"$ODI" system firmware install --manifest "$T/img.manifest" <"$T/pipe" >"$T/install" 2>&1 &
pid=$!
exec 8>"$T/pipe"
blocks=$((used / 4096)) at=0
for upto in 1 2 $((blocks / 2)) "$blocks"; do
	tail -c +$((at * 4096 + 1)) "$T/img" | head -c $(((upto - at) * 4096)) >&8
	at=$upto i=0
	until head -c $((at * 4096)) "$R/dev/mtd7" | cmp -s -n $((at * 4096)) - "$T/img"; do
		i=$((i + 1))
		[ $i -lt 300 ] || { bad "the install did not write block $at"; break; }
		sleep 0.1
	done
	what="$at blocks installed"
	is 'no valid image'
done
tail -c +$((at * 4096 + 1)) "$T/img" >&8
exec 8>&-
if wait $pid; then ok; else bad "install failed"; cat "$T/install" >&2; fi
has '^armed: the next boot tries bank 1 once' "$T/install"
if cmp -s "$T/new" "$R/dev/mtd7"; then ok; else bad "bank 1 is not the image"; fi
what=installed; is "$O"

echo "banks: $n checks, $fails failed"
[ "$fails" = 0 ]
