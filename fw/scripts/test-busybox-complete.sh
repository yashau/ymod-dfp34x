#!/bin/sh
# ash's Tab completion of odi's words (fw/busybox/odi-completion.patch),
# and the login message ash prints in safe mode (docs/design/ssh.md, "Login
# message"), end to end: BusyBox with the patch and odi, both built for the host, and
# an interactive ash driven through a pty (test-busybox-complete.py).
# Runs in the builder container (fw/build.sh), after build-busybox.sh.
set -eu
# shellcheck source=env.sh
. "${FW:-/repo/fw}/scripts/env.sh"

D=$WORK/bb-complete
rm -rf "$D" && mkdir -p "$D/bin" "$D/home"

# the stick's BusyBox has the hook
grep -qaF '__complete' "$OUT/busybox" ||
	{ echo "test-busybox-complete: $OUT/busybox lacks the odi completion hook" >&2; exit 1; }

# BusyBox for the host: ash with line editing, Tab completion and test
V=$(src_version busybox)
mkdir -p "$D/src"
tar xf "$DL/$(sed -n "s/^\\(busybox-$V\\.tar\\.[a-z0-9]*\\) .*/\\1/p" "$FW/sources")" -C "$D/src"
cd "$D/src/busybox-$V"
bb_patch
make allnoconfig > "$D/bb.log" 2>&1
want="CONFIG_SHELL_ASH CONFIG_ASH CONFIG_ASH_ECHO CONFIG_ASH_TEST CONFIG_FEATURE_EDITING"
want="$want CONFIG_FEATURE_TAB_COMPLETION"
for o in $want; do
	sed -i "/^# $o is not set\$/d; /^$o=/d" .config
	echo "$o=y" >> .config
done
yes '' | make oldconfig >> "$D/bb.log" 2>&1
for o in $want; do
	grep -qx "$o=y" .config || { echo "test-busybox-complete: host BusyBox lacks $o" >&2; exit 1; }
done
make -j"$(nproc)" busybox >> "$D/bb.log" 2>&1 ||
	{ grep -iE 'error' "$D/bb.log" | head -30 >&2; tail -10 "$D/bb.log" >&2; exit 1; }
warn_summary "$D/bb.log"
cp busybox "$D/bin/busybox"

# odi for the host (completion reads only its tables)
cp -R "$FW/odi" "$D/odi"
make -s -C "$D/odi" MODELS="$FW/models" clean
make -s -C "$D/odi" MODELS="$FW/models" odi CC=gcc CFLAGS=-O1 > "$D/odi.log" 2>&1 || { cat "$D/odi.log" >&2; exit 1; }
cp "$D/odi/odi" "$D/bin/odi"

cd "$D/home"
python3 "$FW/scripts/test-busybox-complete.py" "$D/bin/busybox" "$D/bin" "$FW/image/root/etc/profile"
