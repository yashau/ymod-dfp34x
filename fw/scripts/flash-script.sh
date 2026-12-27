#!/bin/sh
# Print tools/flash-inactive-bank.sh for one image: with its MD5s and the
# stock kernel and version of the model it is for.
#
#   flash-script.sh <rootfs.bin>                  an image: its model is the
#                                                 one in <rootfs.bin>.manifest
#   flash-script.sh <stock-rootfs-dump> <model>   a dump, to restore a bank
#
# fw/build-image.sh writes the first to <rootfs.bin>.flash.sh.
set -eu

fail() { echo "flash-script: $*" >&2; exit 1; }
FW=$(cd "$(dirname "$0")/.." && pwd)
val() { sed -n "s/^$1 = \"\\(.*\\)\"\$/\\1/p" "$IMG.manifest"; }
IMG=${1-}
md5=$(md5sum < "$IMG" | cut -d' ' -f1) || fail "cannot read $IMG"
case $# in
1)
	MODEL=$(val device) # whatever MODEL is in the environment
	want=$(val padded_md5)
	[ "$(sha256sum < "$IMG" | cut -d' ' -f1)" = "$(val image_sha256)" ] ||
		fail "$IMG is not the image $IMG.manifest describes" ;;
2) MODEL=$2 want=$md5 ;;
*) echo "usage: $0 <rootfs.bin> | <stock-rootfs-dump> <model>" >&2; exit 2 ;;
esac
echo "$want" | grep -qxE '[0-9a-f]{32}' || fail "$IMG.manifest: no padded_md5"
# shellcheck source=../models/model.sh
. "$FW/models/model.sh"
[ $# -eq 1 ] || [ "$(wc -c < "$IMG")" -eq $((MODEL_ROOTFS_SIZE)) ] ||
	fail "$IMG is not a dump of a whole rootfs partition"
sed -e "s|^IMG_MD5=\$|IMG_MD5=$md5|" -e "s|^WANT=\$|WANT=$want|" \
	-e "s|^DEVICE=\$|DEVICE=$MODEL_DEVICE|" -e "s|^VERSION=\$|VERSION=$MODEL_STOCK_VERSION|" \
	-e "s|^KERNEL=\$|KERNEL='$MODEL_STOCK_KERNEL'|" "$FW/../tools/flash-inactive-bank.sh"
