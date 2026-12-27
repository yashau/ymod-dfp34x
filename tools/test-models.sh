#!/bin/sh
# Tests of the stick models (fw/models): each model.conf is whole and read the
# same by sh and make and names a board and a datapath odi has, the config
# code knows no model (seen in its includes), an unknown MODEL is refused before anything
# is built, and a change of model or of its values rebuilds odi. Builds
# nothing and needs no Docker (a stub that logs its calls).
#
#   sh tools/test-models.sh        (from anywhere)
set -u
unset MODEL MODELS

FW=$(cd "$(dirname "$0")/../fw" && pwd)
T=$(mktemp -d "${TMPDIR:-.}/models.XXXXXX") || exit 1
T=$(cd "$T" && pwd)
trap 'rm -rf "$T"' EXIT
fails=0 n=0
ok() { n=$((n + 1)); }
bad() { n=$((n + 1)); fails=$((fails + 1)); echo "FAIL: $*" >&2; }
is() { if [ "$2" = "$3" ]; then ok; else bad "$1: '$2', want '$3'"; fi; }

mkdir "$T/bin"
printf '#!/bin/sh\necho "$*" >>"%s/docker.log"\n' "$T" >"$T/bin/docker"
chmod +x "$T/bin/docker"
: >"$T/docker.log"
export PATH="$T/bin:$PATH"

# make's view of a model: the -D flags odi is compiled with
flags() { # <make variable>...
	make -s -n -B -C "$FW/odi" FLAVOUR_STAMP= "$@" odi | tr ' ' '\n' |
		grep -E '^-D(ODI_DEVICE|ODI_MODEL_NAME|OMCI_STOCK_SW_VERSION|ODI_LAN_DEV)=' | LC_ALL=C sort | tr '\n' ' '
}

known=
for d in "$FW"/models/*/model.conf; do
	d=${d%/model.conf}
	m=$(basename "$d")
	known="$known $m"
	# shellcheck disable=SC2016 # expanded by the inner shell
	vals=$(FW=$FW MODEL=$m sh -euc '. "$FW/models/model.sh"
		echo "$MODEL_DEVICE|$MODEL_NAME|$MODEL_STOCK_VERSION|$MODEL_BOARD|$MODEL_DATAPATH|$((MODEL_ROOTFS_SIZE))|$MODEL_LAN_DEV|$MODEL_STOCK_KERNEL"') ||
		{ bad "$m: model.conf does not load"; continue; }
	IFS='|' read -r dev name ver board dp size lan kernel <<-END
		$vals
	END
	is "$m: MODEL_DEVICE" "$dev" "$m"
	if [ "$size" -gt 0 ] && [ -n "$kernel" ]; then ok; else bad "$m: size '$size', kernel '$kernel'"; fi
	is "$m: make's values" "$(flags MODEL="$m")" \
		"-DODI_DEVICE='\"$dev\"' -DODI_LAN_DEV='\"$lan\"' -DODI_MODEL_NAME='\"$name\"' -DOMCI_STOCK_SW_VERSION='\"$ver\"' "
	is "$m: the board files make compiles" "$(make -s -n -B -C "$FW/odi" FLAVOUR_STAMP= MODEL="$m" odi |
		grep -o 'src/board_[^ ]*' | sort -u | tr '\n' ' ')" "src/board_$board.c "
	if [ -n "$board" ] && [ -s "$FW/odi/src/board_$board.c" ]; then ok; else bad "$m: no board '$board'"; fi
	is "$m: the datapath files make compiles" "$(make -s -n -B -C "$FW/odi" FLAVOUR_STAMP= MODEL="$m" odi |
		grep -o 'src/dp_[^ ]*' | LC_ALL=C sort -u | tr '\n' ' ')" \
		"$(cd "$FW/odi" && find src -name "dp_$dp.c" -o -name "dp_${dp}_*.c" | LC_ALL=C sort | tr '\n' ' ')"
	if [ -n "$dp" ] && [ -s "$FW/odi/src/dp_$dp.c" ]; then ok; else bad "$m: no datapath '$dp'"; fi
	# what its stock has in br0 (docs/models/<model>/management.md)
	case $m in dfp-34x-2iy3) want=eth0.2 ;; dfp-34x-2c3) want=eth0 ;; *) want="(add the model here)" ;; esac
	is "$m: br0's port" "$lan" "$want"
	if [ -s "$d/keep" ]; then ok; else bad "$m: no keep list"; fi
done
# One odi.toml is valid on every model (docs/design/models.md): what loads,
# checks, sets and imports a config reaches no board or datapath header, not
# through another header either, and none of the model's values.
for c in toml reg cfg import ctl sds pvid; do
	if deps=$(cd "$FW/odi" && ${CC:-cc} -std=c99 -D_GNU_SOURCE -MM "src/$c.c"); then ok; else bad "$c.c: cc -MM failed"; continue; fi
	is "$c.c: board and datapath headers it includes" \
		"$(echo "$deps" | grep -oE '(board|datapath|dp_)[^ /]*\.h' | tr '\n' ' ')" ""
	is "$c.c: model values it uses" \
		"$(grep -oE 'ODI_DEVICE|ODI_MODEL_NAME|OMCI_STOCK_SW_VERSION|ODI_LAN_DEV' "$FW/odi/src/$c.c" | tr '\n' ' ')" ""
done
is "the default model" "$(flags)" "$(flags MODEL="$(cat "$FW/models/default")")"

# refused <what> <command...>: fails, lists every known model, runs no docker
refused() {
	what=$1; shift
	if "$@" >"$T/out" 2>&1; then bad "$what: accepted"; else ok; fi
	if grep -q "unknown MODEL" "$T/out"; then ok; else bad "$what: does not say why"; cat "$T/out" >&2; fi
	for k in $known; do
		if grep -q "known models:" "$T/out" && grep -qwF -- "$k" "$T/out"; then ok; else bad "$what: does not list $k"; fi
	done
	if [ -s "$T/docker.log" ]; then bad "$what: ran docker: $(cat "$T/docker.log")"; : >"$T/docker.log"; else ok; fi
}
echo 'ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIFakeFakeFakeFakeFakeFakeFakeFakeFakeFakeFake test' >"$T/keys"
: >"$T/dump"
# a directory without a model.conf (a model not ready to build) is no model
unready=
for d in "$FW"/models/*/; do [ -e "$d/model.conf" ] || unready="$unready $(basename "$d")"; done
# shellcheck disable=SC2086 # $unready is a list of names
for bad in no-such-model '' .. $unready; do
	refused "build.sh, MODEL='$bad'" env MODEL="$bad" sh "$FW/build.sh"
	refused "build-image.sh, MODEL='$bad'" env MODEL="$bad" sh "$FW/build-image.sh" "$T/dump" "$T/keys" "$T/rootfs.bin"
	refused "lint.sh, MODEL='$bad'" env MODEL="$bad" sh "$FW/lint.sh" test
	refused "lint.sh test MODEL='$bad'" sh "$FW/lint.sh" test MODEL="$bad"
	refused "make, MODEL='$bad'" make -n -C "$FW/odi" FLAVOUR_STAMP= MODEL="$bad" odi
done

# odi is out of date after a switch of model or a changed value, and only
# then: made-up models beside a copy of the sources. MODEL_NAME is not the
# directory's name: models that software cannot tell apart share one.
mkdir -p "$T/fw/models/one" "$T/fw/models/two"
cp -R "$FW/odi" "$T/fw/odi"
: >"$T/fw/odi/src/board_one.c"
: >"$T/fw/odi/src/board_two.c"
: >"$T/fw/odi/src/dp_one.c"
: >"$T/fw/odi/src/dp_two.c"
conf() { # <model> <stock version> [board] [name] [datapath]
	printf 'MODEL_DEVICE=%s\nMODEL_NAME=%s\nMODEL_STOCK_VERSION=%s\nMODEL_BOARD=%s\nMODEL_DATAPATH=%s\n' \
		"$1" "${4:-SHARED-NAME}" "$2" "${3:-one}" "${5:-one}" >"$T/fw/models/$1/model.conf"
}
conf one V1
conf two V1
echo one >"$T/fw/models/default"
stale() { # <what> <0: up to date, 1: rebuild> <make variable>...
	what=$1 want=$2; shift 2
	make -s -q -C "$T/fw/odi" "$@" odi >"$T/out" 2>&1
	is "$what: make -q" $? "$want"
	cat "$T/out" >&2
	touch "$T/fw/odi/odi"
}
make -s -n -C "$T/fw/odi" odi >/dev/null
touch "$T/fw/odi/odi"
stale "same model" 0
stale "another model" 1 MODEL=two
stale "the same one again" 0 MODEL=two
conf two V2
stale "a new value in model.conf" 1 MODEL=two
conf two V2 two
stale "another board in model.conf" 1 MODEL=two
conf two V2 two OTHER-NAME
stale "another name in model.conf" 1 MODEL=two
conf two V2 two OTHER-NAME two
stale "another datapath in model.conf" 1 MODEL=two
stale "back to the default" 1

echo "models:$known: $n checks, $fails failed"
[ $fails = 0 ]
