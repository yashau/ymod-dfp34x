#!/bin/sh
# Build the custom firmware's rootfs image for a stick model.
#
#   fw/build-image.sh <stock-rootfs-dump.bin> <authorized_keys> <rootfs.bin>
#
# The dump is the owner's own (python tools/stick-nc.py dump ..., the r0 or
# r1 partition); the image takes the vendor's OMCI stack from it, so neither
# the dump nor the image may be published or committed. Builds fw/out/ first
# (fw/build.sh), then assembles and checks the image in the builder
# container. Prints a size breakdown and the padded MD5, and writes the script
# that puts this image on a stock stick (tools/flash-inactive-bank.sh) to
# <rootfs.bin>.flash.sh, the image's tree to <rootfs.bin>.tree and its manifest (what /etc/odi/manifest says, plus the
# image's size, sha256 and padded MD5) to <rootfs.bin>.manifest.
# The byte patches in fw/models/<model>/patches are applied to copies of the dump's
# files (fw/scripts/patch-bin.py); the build fails if a file's md5 or the
# patched bytes are not the ones a patch is for.
# MODEL picks the stick model (fw/README.md, "Models").
# ODI_DEBUG=1 builds the debug image (docs/models/dfp-34x-2iy3/first-flash.md, "Debug image").
set -eu

[ $# -eq 3 ] || { echo "usage: $0 <stock-rootfs-dump.bin> <authorized_keys> <rootfs.bin>" >&2; exit 2; }

absdir() { (cd "$1" && { pwd -W 2>/dev/null || pwd; }); }
FW=$(absdir "$(dirname "$0")")
IN_DIR=$(absdir "$(dirname "$1")"); IN_FILE=$(basename "$1")
KEY_DIR=$(absdir "$(dirname "$2")"); KEY_FILE=$(basename "$2")
OUT_DIR=$(absdir "$(dirname "$3")"); OUT_FILE=$(basename "$3")
export MSYS_NO_PATHCONV=1
# shellcheck source=models/model.sh
. "$FW/models/model.sh"
export MODEL

# Before the build: dropbear takes ed25519 keys only.
sh "$FW/scripts/check-keys.sh" "$2"
sh "$FW/build.sh"
IMAGE=$(sh "$FW/build.sh" tag)
# Reproducible: the same dump, keys and commit give the same image and padded
# MD5; every timestamp in it is the commit's time. The manifest records the
# version and commit.
eval "$(sh "$FW/build.sh" vars)"
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/var/tmp \
	-e ODI_VERSION="$ODI_VERSION" -e ODI_COMMIT="$ODI_COMMIT" -e SOURCE_DATE_EPOCH="$SOURCE_DATE_EPOCH" \
	-e ODI_DEBUG="${ODI_DEBUG:-}" -e MODEL="$MODEL" \
	-v "$FW:/repo/fw:ro" -v "$FW/out:/fwout:ro" \
	-v "$IN_DIR:/in:ro" -v "$KEY_DIR:/key:ro" -v "$OUT_DIR:/img" \
	-e IN_FILE="$IN_FILE" -e KEY_FILE="$KEY_FILE" -e OUT_FILE="$OUT_FILE" \
	"$IMAGE" sh -euc '
		OUT=/fwout sh /repo/fw/scripts/assemble-rootfs.sh \
			"/in/$IN_FILE" "/key/$KEY_FILE" "/img/$OUT_FILE"
	'
sh "$FW/scripts/flash-script.sh" "$3" > "$3.flash.sh"
echo "to write it from stock: $3.flash.sh"
