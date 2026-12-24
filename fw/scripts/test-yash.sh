#!/bin/sh
# yash, root's login shell, as the stick runs it, under qemu-user in the
# builder container (fw/build.sh), after build-yash.sh: the scripts the
# image gives it parse, and fw/scripts/test-yash.py drives it on a
# pseudo-terminal (line editing per terminal type, history, completion of
# yash's built-ins and of odi, from the built odi's __complete; the login
# message from the image's profile). After build-odi.sh.
set -eu
# shellcheck source=env.sh
. "${FW:-/repo/fw}/scripts/env.sh"

TMP=$WORK/test-yash
rm -rf "$TMP" && mkdir -p "$TMP"
fails=0
for f in "$OUT"/yash-lib/completion/* "$FW/image/root/.yashrc" "$FW/image/root/.yash_profile" \
	"$FW/image/root/etc/profile"; do
	if out=$(qemu-mips "$OUT/yash" -n "$f" 2>&1) && [ -z "$out" ]; then
		echo "test-yash: $(basename "$f") parses: ok"
	else
		echo "test-yash: $(basename "$f") parses: FAIL: $out" >&2
		fails=$((fails + 1))
	fi
done
python3 -I "$FW/scripts/test-yash.py" "$OUT/yash" "$OUT/yash-lib" "$FW/image/root" "$OUT/odi" "$TMP" ||
	fails=$((fails + 1))
rm -rf "$TMP"
[ $fails -eq 0 ] || { echo "test-yash: failed" >&2; exit 1; }
