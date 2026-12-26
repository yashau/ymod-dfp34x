#!/bin/sh
# SFTP and scp end to end: the host's OpenSSH client (sftp, scp, scp -O)
# against the firmware's own dropbear and sftp-server from fw/out.
#
#   sudo sh fw/scripts/test-sftp.sh <fw/out> <work dir>
#
# Runs on the CI runner (.github/workflows/model.yml, firmware job), not in the
# builder container: it needs root (chroot, device nodes), the MIPS binaries
# run through binfmt_misc (qemu-user-static), the OpenSSH client and
# python3-seccomp.
#
# Why a chroot under binfmt_misc and not qemu-mips on each program: dropbear
# starts every command, the sftp subsystem included, as "<login shell> -c
# <command>" (run_shell_command in its dbutil.c), and the shell then execs
# sftp-server or scp; qemu-user can't follow a guest's execve into another
# MIPS program, binfmt_misc can. The chroot is laid out as the image is: our
# BusyBox (/bin/sh, root's login shell), dropbearmulti as /bin/dropbear and
# /bin/scp, sftp-server at $SFTP_SERVER, root's home /, its key in
# /.ssh/authorized_keys. dropbear runs as odi sshd starts it (-F -E -s -r),
# on 127.0.0.1; networking under qemu-user is the host's.
#
# Each login shell in turn: BusyBox ash, and yash when fw/out has it.
# Each one: sftp (put, ls, rename, get, rm, mkdir, rmdir), scp over SFTP
# (OpenSSH's default) and legacy scp -O (dropbear's scp -t/-f), with a text
# file, a binary one holding every byte value and runs of NULs, and 4 MiB of
# random data; every file comes back with the same sha256, and the stick's
# own sha256sum agrees.
set -eu

[ $# -eq 2 ] || { echo "usage: $0 <fw/out> <work dir>" >&2; exit 2; }
OUT=$(cd "$1" && pwd)
D=$2
FW=$(cd "$(dirname "$0")/.." && pwd)
# shellcheck source=env.sh
. "$FW/scripts/env.sh"
PORT=${SFTP_TEST_PORT:-50022}
fails=0
pass() { echo "test-sftp: $*: ok"; }
fail() { echo "test-sftp: $*: FAIL" >&2; fails=$((fails + 1)); }
die() { echo "test-sftp: $*" >&2; exit 1; }

[ "$(id -u)" -eq 0 ] || die "needs root (chroot, mknod)"
for b in busybox dropbearmulti sftp-server; do
	[ -f "$OUT/$b" ] || die "$OUT/$b missing: run fw/build.sh first"
done
for c in ssh sftp scp ssh-keygen ssh-keyscan python3; do
	command -v "$c" > /dev/null || die "no $c on the host"
done
BF=/proc/sys/fs/binfmt_misc/qemu-mips
grep -qx enabled "$BF" 2>/dev/null || die "binfmt_misc has no qemu-mips handler (install qemu-user-static)"
"$OUT/busybox" true || die "$OUT/busybox does not run through binfmt_misc"

# The root, as the image lays it out.
R=$D/root
rm -rf "$D" && mkdir -p "$D" "$R/bin" "$R/etc/dropbear" "$R/dev" "$R/var/run" "$R/.ssh" "$R/srv" "$R/usr"
chmod 755 "$R"
install -m 755 "$OUT/busybox" "$OUT/dropbearmulti" "$R/bin/"
for a in $("$OUT/busybox" --list); do
	ln -s busybox "$R/bin/$a"
done
for a in dropbear dropbearkey scp; do
	ln -s dropbearmulti "$R/bin/$a"
done
ln -s ../bin "$R/usr/bin"
install -D -m 755 "$OUT/sftp-server" "$R$SFTP_SERVER"
shells="/bin/sh"
if [ -f "$OUT/yash" ]; then
	install -m 755 "$OUT/yash" "$R/bin/"
	shells="$shells /bin/yash"
fi
printf '%s\n' /bin/sh /bin/ash /bin/yash > "$R/etc/shells"
echo 'root:x:0:' > "$R/etc/group"
mknod -m 666 "$R/dev/null" c 1 3
mknod -m 666 "$R/dev/zero" c 1 5
mknod -m 666 "$R/dev/random" c 1 8
mknod -m 666 "$R/dev/urandom" c 1 9
# dropbear re-execs itself for every connection (DROPBEAR_REEXEC):
# fexecve() on an O_CLOEXEC descriptor of its own binary (svr-main.c).
# musl's fexecve is execveat(fd, "", AT_EMPTY_PATH), and only when that
# fails with ENOSYS execve("/proc/self/fd/<fd>") (src/process/fexecve.c).
# The stick's kernel (2.6.30) predates execveat (3.19): ENOSYS there, so it
# takes the /proc path (rcS mounts /proc). This kernel has execveat, and
# refuses it for a close-on-exec descriptor of anything that needs an
# interpreter, binfmt_misc included, whatever the handler's flags: the
# binary's path (/dev/fd/<fd>) is gone after the exec
# (BINPRM_FLAGS_PATH_INACCESSIBLE, -ENOENT). The probe below shows which
# of the two ways works here, with the real handler, on our busybox; then
# dropbear runs with execveat answering ENOSYS (a seccomp filter), as on
# the stick's kernel, so it re-execs the stick's way.
echo "test-sftp: kernel $(uname -r)"
# every handler for 32-bit big-endian ELF, MIPS or not: which one matches
for e in /proc/sys/fs/binfmt_misc/*; do
	case ${e##*/} in register | status) continue ;; esac
	grep -q '^magic 7f454c460102' "$e" || continue
	echo "test-sftp: binfmt ${e##*/}: $(head -n 1 "$e"), flags $(sed -n 's/^flags: //p' "$e"), $(sed -n 's/^interpreter //p' "$e"), magic $(sed -n 's/^magic //p' "$e")"
done
probe=$(python3 -I - "$OUT/busybox" <<'PY'
import os, sys
b = sys.argv[1]
def run(name, how):
    r, w = os.pipe()
    pid = os.fork()
    if pid == 0:
        os.close(r)
        try:
            fd = os.open(b, os.O_RDONLY)          # Python opens with O_CLOEXEC
            if how == "inheritable":
                os.set_inheritable(fd, True)
            if how == "proc":
                os.execv("/proc/self/fd/%d" % fd, ["busybox", "true"])
            os.execve(fd, ["busybox", "true"], {})  # glibc: execveat(AT_EMPTY_PATH)
        except OSError as e:
            os.write(w, os.strerror(e.errno).encode())
            os._exit(127)
    os.close(w)
    err = os.read(r, 200).decode()
    st = os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1])
    print("%s: %s" % (name, err or "ran, exit %d" % st))
run("execveat, O_CLOEXEC fd (dropbear here)", "cloexec")
run("execveat, inheritable fd", "inheritable")
run("execve /proc/self/fd, O_CLOEXEC fd (dropbear on the stick)", "proc")
PY
) || die "the exec probe failed"
echo "$probe" | sed 's/^/test-sftp: exec probe: /'
if echo "$probe" | grep -qx 'execve /proc/self/fd, O_CLOEXEC fd (dropbear on the stick): ran, exit 0'; then
	pass "the stick's re-exec path (execve of /proc/self/fd/<fd>) runs a MIPS binary"
else
	fail "the stick's re-exec path (execve of /proc/self/fd/<fd>) runs a MIPS binary"
fi
mkdir -p "$R/proc"
mount -t proc proc "$R/proc"
trap 'umount "$R/proc" 2> /dev/null || true' EXIT
# Without binfmt's F flag the kernel opens the interpreter in the chroot.
if ! grep -q '^flags:.*F' "$BF"; then
	interp=$(sed -n 's/^interpreter //p' "$BF")
	mkdir -p "$R$(dirname "$interp")"
	cp -L "$interp" "$R$interp"
fi
chroot "$R" /bin/dropbearkey -t ed25519 -f /etc/dropbear/key > /dev/null 2>&1 || die "dropbearkey failed in the chroot"
ssh-keygen -q -t ed25519 -N '' -C test -f "$D/id"
cp "$D/id.pub" "$R/.ssh/authorized_keys"
chmod 700 "$R/.ssh"
chmod 600 "$R/.ssh/authorized_keys"

# execveat answers ENOSYS, as on the stick's kernel (above)
python3 -I -c 'import errno, os, sys, seccomp
f = seccomp.SyscallFilter(seccomp.ALLOW)
f.add_rule(seccomp.ERRNO(errno.ENOSYS), "execveat")
f.load()
os.execvp(sys.argv[1], sys.argv[1:])' \
	chroot "$R" /bin/dropbear -F -E -s -p "127.0.0.1:$PORT" -r /etc/dropbear/key > "$D/dropbear.log" 2>&1 &
SPID=$!
# Stop dropbear. Its SIGTERM handler only sets a flag, which main_noinetd
# (svr-main.c) looks at before a select() without a timeout: a signal between
# the two is lost until the next one. So send it again, and SIGKILL after 5 s.
# A zombie (state Z) is gone: only wait is left to do.
running() { # <pid>
	case $(sed 's/.*) //' "/proc/$1/stat" 2> /dev/null) in '' | Z*) return 1 ;; esac
}
stop() {
	n=0
	while running "$SPID"; do
		if [ $n -ge 50 ]; then
			echo "test-sftp: dropbear still runs 5 s after SIGTERM: SIGKILL" >&2
			kill -KILL "$SPID" 2> /dev/null || true
			break
		fi
		[ $((n % 5)) -ne 0 ] || kill "$SPID" 2> /dev/null || true
		sleep 0.1
		n=$((n + 1))
	done
	wait "$SPID" 2> /dev/null || true
	umount "$R/proc" 2> /dev/null || true
	[ "$fails" -eq 0 ] || { echo "test-sftp: dropbear's log:" >&2; sed 's/^/  /' "$D/dropbear.log" >&2; }
}
trap stop EXIT
n=0
until ssh-keyscan -t ed25519 -p "$PORT" 127.0.0.1 > "$D/known_hosts" 2> /dev/null && [ -s "$D/known_hosts" ]; do
	n=$((n + 1))
	[ $n -lt 60 ] || { fails=1; die "dropbear did not come up on port $PORT"; }
	sleep 1
done

O="-F /dev/null -o BatchMode=yes -o IdentitiesOnly=yes -i $D/id -o UserKnownHostsFile=$D/known_hosts
	-o StrictHostKeyChecking=yes -o LogLevel=ERROR"
H=root@127.0.0.1
# shellcheck disable=SC2086 # $O is a list of options
ssh_() { ssh $O -p "$PORT" "$H" "$@"; }
# shellcheck disable=SC2086
sftp_() { sftp $O -P "$PORT" -b "$1" "$H"; }
# shellcheck disable=SC2086
scp_() { scp $O -P "$PORT" "$@"; }

# The files: text, every byte value (and NUL runs), 4 MiB of random data.
L=$D/local
mkdir -p "$L"
printf 'hello from %s\nline two\n' "$(uname -n)" > "$L/text"
python3 -I -c 'import sys; sys.stdout.buffer.write(bytes(range(256)) * 64 + bytes(4096) + bytes(range(255, -1, -1)) * 16)' > "$L/bytes"
head -c 4194304 /dev/urandom > "$L/big"
sum() { sha256sum < "$1" | cut -d' ' -f1; }
same() { # <name> <file> <file>
	if [ -f "$3" ] && [ "$(sum "$2")" = "$(sum "$3")" ]; then pass "$1"; else fail "$1"; fi
}
remote_sum() { # <name> <local file> <remote path>: the stick's sha256sum agrees
	if [ "$(ssh_ "sha256sum $3" 2>&1 | cut -d' ' -f1)" = "$(sum "$2")" ]; then pass "$1"; else fail "$1"; fi
}

for sh in $shells; do
	echo "root:*:0:0::/:$sh" > "$R/etc/passwd"
	t="$sh"
	B=$D/back-$(basename "$sh")
	rm -rf "$B" && mkdir -p "$B"
	# shellcheck disable=SC2016 # $0 is the login shell's, on the stick
	if [ "$(ssh_ 'echo $0' 2>&1)" = "$(basename "$sh")" ]; then pass "$t: ssh runs the login shell"; else fail "$t: ssh runs the login shell"; fi

	# sftp: every operation in one batch; a failing command fails it.
	cat > "$D/batch" <<-EOF
		mkdir /srv/t
		cd /srv/t
		put $L/text text
		put $L/bytes bytes
		put $L/big big
		ls -1
		rename big big2
		ls -1
		get text $B/text
		get bytes $B/bytes
		get big2 $B/big
		rm text
		mkdir sub
		rmdir sub
	EOF
	if sftp_ "$D/batch" > "$D/sftp.log" 2>&1; then
		pass "$t: sftp batch (mkdir, put, ls, rename, get, rm, rmdir)"
	else
		cat "$D/sftp.log" >&2; fail "$t: sftp batch (mkdir, put, ls, rename, get, rm, rmdir)"
	fi
	# the two listings: before and after the rename
	if awk '/^sftp> ls -1$/ { n++; on = 1; next } /^sftp> / { on = 0; next }
		on && n == 1 { a = a " " $0 } on && n == 2 { b = b " " $0 }
		END { exit !(a == " big bytes text" && b == " big2 bytes text") }' "$D/sftp.log"; then
		pass "$t: sftp ls before and after rename"
	else
		cat "$D/sftp.log" >&2; fail "$t: sftp ls before and after rename"
	fi
	same "$t: sftp text round trip" "$L/text" "$B/text"
	same "$t: sftp every byte value round trip" "$L/bytes" "$B/bytes"
	same "$t: sftp 4 MiB round trip" "$L/big" "$B/big"
	remote_sum "$t: sftp put, the stick's sha256sum" "$L/big" /srv/t/big2
	if [ "$(ssh_ 'ls -1 /srv/t' 2>&1 | tr '\n' ' ')" = "big2 bytes " ]; then
		pass "$t: sftp rm and rmdir"
	else
		fail "$t: sftp rm and rmdir"
	fi

	# scp: OpenSSH's default (over SFTP), then legacy (-O, dropbear's scp)
	for mode in sftp legacy; do
		case $mode in sftp) f= ;; legacy) f=-O ;; esac
		rm -f "$B"/scp-*
		# shellcheck disable=SC2086 # $f is empty or one option
		if scp_ $f "$L/bytes" "$L/big" "$H:/srv/t/" > "$D/scp.log" 2>&1 &&
			scp_ $f "$H:/srv/t/bytes" "$B/scp-bytes" >> "$D/scp.log" 2>&1 &&
			scp_ $f "$H:/srv/t/big" "$B/scp-big" >> "$D/scp.log" 2>&1; then
			pass "$t: scp $f put and get ($mode)"
		else
			cat "$D/scp.log" >&2; fail "$t: scp $f put and get ($mode)"
		fi
		same "$t: scp $f every byte value round trip" "$L/bytes" "$B/scp-bytes"
		same "$t: scp $f 4 MiB round trip" "$L/big" "$B/scp-big"
		remote_sum "$t: scp $f put, the stick's sha256sum" "$L/bytes" /srv/t/bytes
		ssh_ 'rm -f /srv/t/bytes /srv/t/big' || fail "$t: clean up after scp $f"
	done
	ssh_ 'rm -rf /srv/t' || fail "$t: clean up"
done

# Every connection went through dropbear's re-exec, the stick's way.
if grep -q 'fexecve failed' "$D/dropbear.log"; then
	grep 'fexecve' "$D/dropbear.log" | head -3 >&2
	fail "dropbear re-execs itself for each connection (execveat ENOSYS, /proc/self/fd)"
else
	pass "dropbear re-execs itself for each connection (execveat ENOSYS, /proc/self/fd)"
fi

[ $fails -eq 0 ] || { echo "test-sftp: $fails failure(s)" >&2; exit 1; }
echo "test-sftp: all passed"
