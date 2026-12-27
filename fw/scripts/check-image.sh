#!/bin/sh
# Check an assembled rootfs image. Runs in the builder container.
#
#   check-image.sh <rootfs.bin>
#
# Writes the image's tree to <rootfs.bin>.tree, then fails if:
#  - anything of the stock firmware that must not ship is in it (web UI,
#    telnet, diag, configd and the rest of the vendor settings stack); of
#    the names that stack has, /bin/mib must be odi's shim, and
#    /lib/libmib.so.0 our empty stub: no code, no symbols, no NEEDED;
#  - an ELF is neither one of ours (audited with fw/build/audit.sh), nor in
#    the keep list (KEEP, default $MODEL_DIR/keep), nor a patched copy
#    (PATCHES, default $MODEL_DIR/patches), or a patched copy's md5 is not
#    its patch's;
#  - a vendor ELF's interpreter or NEEDED library is missing;
#  - dropbearmulti would allocate UNIX98 PTYs, which the kernel lacks
#    (dropbear_pty_check in env.sh);
#  - SFTP or scp would not work: dropbearmulti's sftp subsystem path
#    (SFTPSERVER_PATH) must be $SFTP_SERVER, which must be our audited,
#    executable sftp-server; /bin/scp must be dropbearmulti, with scp in it;
#  - a way in would be locked: root's login shell in /etc/passwd (SSH)
#    and in /etc/odi/passwd.safe (SSH in safe mode) must be in the image,
#    executable, listed in /etc/shells (dropbear refuses a login whose
#    shell is not), and run `-c 'echo ok'` under qemu; the ttyS0
#    console's shell (inittab) the same, but for /etc/shells;
#  - /etc/odi/manifest is missing, malformed, for another device, or its
#    payload_sha256 isn't the image's (fw/scripts/payload-sha256.py); or the
#    sidecar <rootfs.bin>.manifest, if there is one, doesn't match the image.
set -eu
umask 022
# shellcheck source=env.sh
. "${FW:-/repo/fw}/scripts/env.sh"

[ $# -eq 1 ] || { echo "usage: $0 <rootfs.bin>" >&2; exit 2; }
IMG=$1
KEEP=${KEEP:-$MODEL_DIR/keep}
PATCHES=${PATCHES:-$MODEL_DIR/patches}
X=$WORK/check
OURS="bin/busybox bin/dropbearmulti ${SFTP_SERVER#/} bin/odi bin/yash"
bad=0
problem() { echo "check-image: $*" >&2; bad=1; }

unsquashfs -lls "$IMG" | sed -n 's|^\([^ ]*\) .* squashfs-root\(/.*\)$|\1 \2|p' > "$IMG.tree"
echo "check-image: $(wc -l < "$IMG.tree") entries, tree in $IMG.tree"

# Not shipped: the web UI, telnet/login, diag, the vendor settings stack and
# router daemons (docs/models/dfp-34x-2iy3/image.md, "What is dropped"). A pattern is a
# path component, with or without an extension (/libmib matches libmib.so).
for pat in /home/httpd /boa /telnetd /inetd /login /diag /configd /xmlconfig /libmib \
	/startup /systemd /mib /dnsmasq /udhcpd /dhcpd /spppd /pondetect /sfpapp; do
	# odi's mib shim and the libmib stub (checked below) are ours
	hits=$(awk '!/ \/bin\/mib -> odi$/ && !/^-[^ ]* \/lib\/libmib\.so\.0$/ { print $2 }' "$IMG.tree" | grep -E "${pat}(\$|/|\\.)" | head -3 | tr '\n' ' ')
	[ -z "$hits" ] || problem "must not ship: $hits"
done

# Extract without device nodes (no root needed).
rm -rf "$X"
unsquashfs -n -d "$X" "$IMG" > "$WORK/check-unsquashfs.log" 2>&1 || true
[ -x "$X/bin/busybox" ] || { cat "$WORK/check-unsquashfs.log" >&2; problem "could not extract $IMG"; exit 1; }

# The manifest: exactly these keys, well-formed, this device, this payload.
M=$X/etc/odi/manifest
mval() { sed -n "s/^$1 = \"\{0,1\}\([^\"]*\)\"\{0,1\}\$/\1/p" "$2"; }
if [ ! -f "$M" ]; then
	problem "no /etc/odi/manifest"
else
	keys=$(grep -vE '^(#|$)' "$M" | sed 's/ = .*//' | tr '\n' ' ')
	[ "$keys" = "device version commit build_time payload_sha256 " ] ||
		problem "manifest: keys are '$keys', want device version commit build_time payload_sha256"
	[ "$(mval device "$M")" = "$MODEL_DEVICE" ] || problem "manifest: device '$(mval device "$M")', want $MODEL_DEVICE"
	mval version "$M" | grep -qxE '[A-Za-z0-9._+-]{1,64}' || problem "manifest: bad version"
	mval commit "$M" | grep -qxE '[0-9a-f]{40}' || problem "manifest: bad commit"
	mval build_time "$M" | grep -qxE '[0-9]{1,12}' || problem "manifest: bad build_time"
	want=$(mval payload_sha256 "$M")
	got=$(python3 -I "$FW/scripts/payload-sha256.py" "$X")
	[ "$got" = "$want" ] || problem "manifest: payload_sha256 $want, but the image's payload is $got"
	S=$IMG.manifest
	if [ -f "$S" ]; then
		head -n "$(wc -l < "$M")" "$S" | cmp -s - "$M" || problem "sidecar $S: doesn't start with the image's manifest"
		[ "$(mval image_sha256 "$S")" = "$(sha256sum < "$IMG" | cut -d' ' -f1)" ] ||
			problem "sidecar $S: image_sha256 isn't the image's"
		[ "$(mval image_size "$S")" = "$(wc -c < "$IMG")" ] || problem "sidecar $S: image_size isn't the image's"
	fi
fi

grep -vE '^[[:space:]]*(#|$)' "$KEEP" | sed 's|^bin/nv$|bin/nv.real|' > "$WORK/keep.list"
for p in "$PATCHES"/*.patch; do
	[ -e "$p" ] || continue
	sed -n 's/^out[[:space:]]\{1,\}\([^[:space:]#]*\).*/\1/p' "$p" >> "$WORK/keep.list"
	python3 -I "$FW/scripts/patch-bin.py" --check "$p" "$X" || problem "$(basename "$p"): patched copy wrong"
done
kept() { # <path relative to the root>: is it in the keep list?
	while read -r kp; do
		# shellcheck disable=SC2254 # $kp is a pattern
		case $1 in $kp) return 0 ;; esac
	done < "$WORK/keep.list"
	return 1
}
# A library the vendor loader finds: /lib/<name>, following links in the image.
has_lib() {
	hl_p=$X/lib/$1
	hl_n=0
	while [ -L "$hl_p" ] && [ $hl_n -lt 8 ]; do
		hl_t=$(readlink "$hl_p")
		case $hl_t in /*) hl_p=$X$hl_t ;; *) hl_p=$(dirname "$hl_p")/$hl_t ;; esac
		hl_n=$((hl_n + 1))
	done
	[ -f "$hl_p" ]
}

vendor=0 ours=0 stub=0
for f in $(cd "$X" && find . -type f | sed 's|^\./||' | LC_ALL=C sort); do
	[ "$(head -c 4 "$X/$f" | od -An -c | tr -d ' ')" = '177ELF' ] || continue
	case " $OURS " in
	*" $f "*)
		sh "$FW/build/audit.sh" "$X/$f" > /dev/null || problem "$f fails the audit"
		[ "$f" != bin/dropbearmulti ] || dropbear_pty_check "$X/$f" || problem "$f: not BSD PTYs"
		ours=$((ours + 1))
		continue ;;
	esac
	if [ "$f" = lib/libmib.so.0 ]; then
		if [ -n "$("$T-readelf" -lW "$X/$f" | awk '$1 == "LOAD" && / R?W?E +0x/')" ] ||
			"$T-readelf" -dW "$X/$f" | grep -qE '\((NEEDED|INIT|FINI|INIT_ARRAY|FINI_ARRAY)\)' ||
			! "$T-readelf" -W --dyn-syms "$X/$f" | grep -q "^Symbol table '.dynsym' contains 1 entry:"; then
			problem "must not ship: /$f that is not the empty stub"
		fi
		stub=1
		continue
	fi
	kept "$f" || { problem "$f: an ELF that is neither ours nor in the keep list"; continue; }
	vendor=$((vendor + 1))
	interp=$("$T-readelf" -lW "$X/$f" | sed -n 's/.*program interpreter: \(.*\)]$/\1/p')
	if [ -n "$interp" ] && ! has_lib "${interp#/lib/}"; then
		problem "$f: interpreter $interp missing"
	fi
	for lib in $("$T-readelf" -dW "$X/$f" | sed -n 's/.*Shared library: \[\(.*\)\]$/\1/p'); do
		has_lib "$lib" || problem "$f: NEEDED $lib missing"
	done
done

# The ways in. A path in the image, links followed inside it (at most 8).
in_image() { # <absolute path>: prints the file it names in $X, or fails
	ii_p=$X$1
	ii_n=0
	while [ -L "$ii_p" ] && [ $ii_n -lt 8 ]; do
		ii_t=$(readlink "$ii_p")
		case $ii_t in /*) ii_p=$X$ii_t ;; *) ii_p=$(dirname "$ii_p")/$ii_t ;; esac
		ii_n=$((ii_n + 1))
	done
	[ -f "$ii_p" ] && echo "$ii_p"
}
shell_ok() { # <what> <shell> <in /etc/shells: 1 or 0>
	so_f=$(in_image "$2") || { problem "$1: $2 is not in the image"; return; }
	[ -x "$so_f" ] || { problem "$1: $2 is not executable"; return; }
	if [ "$3" = 1 ] && ! grep -qxF "$2" "$X/etc/shells" 2>/dev/null; then
		problem "$1: $2 is not in /etc/shells: dropbear would refuse the login"
	fi
	# argv[0] is the shell's own name (BusyBox picks the applet by it)
	so_out=$(qemu-mips -0 "$2" "$so_f" -c 'echo ok' 2>&1) || true
	[ "$so_out" = ok ] || problem "$1: $2 -c 'echo ok' printed '$so_out'"
}
root_shell() { # <passwd file>: root's shell, or nothing
	sed -n 's/^root:[^:]*:0:0:[^:]*:[^:]*:\(.*\)$/\1/p' "$1" 2>/dev/null | head -n 1
}
logins=
for pw in etc/passwd etc/odi/passwd.safe; do
	s=$(root_shell "$X/$pw")
	logins="$logins $s"
	if [ -z "$s" ]; then
		problem "/$pw: no root entry (uid 0) with a shell"
	else
		shell_ok "/$pw (root's login shell)" "$s" 1
	fi
done
c=$(sed -n 's/^ttyS0::respawn:-\{0,1\}\([^ ]*\).*$/\1/p' "$X/etc/inittab" 2>/dev/null | head -n 1)
if [ -z "$c" ]; then
	problem "/etc/inittab: no shell respawned on ttyS0"
else
	shell_ok "ttyS0 console" "$c" 0
fi
# SFTP and scp. dropbear runs the sftp subsystem as "<login shell> -c
# <SFTPSERVER_PATH>", and legacy "scp -O" as "<login shell> -c 'scp -t
# ...'", which finds /bin/scp on dropbear's PATH.
sp=$(grep -aoE '/[A-Za-z0-9/._-]*/sftp-server' "$X/bin/dropbearmulti" | LC_ALL=C sort -u | tr '\n' ' ')
[ "$sp" = "$SFTP_SERVER " ] || problem "dropbearmulti's sftp subsystem runs '${sp% }', want $SFTP_SERVER"
if [ -L "$X$SFTP_SERVER" ] || [ ! -f "$X$SFTP_SERVER" ]; then
	problem "$SFTP_SERVER: not in the image (as a file)"
elif [ ! -x "$X$SFTP_SERVER" ]; then
	problem "$SFTP_SERVER: not executable"
fi
[ "$(readlink "$X/bin/scp" 2>/dev/null)" = dropbearmulti ] || problem "/bin/scp: not a link to dropbearmulti"
qemu-mips -0 scp "$X/bin/dropbearmulti" 2>&1 | head -n 1 | grep -q '^usage: scp ' ||
	problem "dropbearmulti: no scp in it"
[ ! -e "$X/etc/scripts/rtkbosa.sh" ] || [ "$(readlink "$X/bin/mib" 2>/dev/null)" = odi ] ||
	problem "/bin/mib: not a link to odi (rtkbosa.sh asks it)"
rm -rf "$X"

[ $ours -eq 5 ] || problem "expected our 5 binaries, found $ours"
[ $bad -eq 0 ] || { echo "check-image: FAIL" >&2; exit 1; }
echo "check-image: ok ($ours audited binaries, $vendor vendor ELFs from the keep list, $stub empty libmib, all NEEDED present, manifest verified, root's shells$logins and the console's $c run, sftp-server at $SFTP_SERVER, scp)"
