#!/bin/sh
# Trial-guard tests: `odi init` on a trial boot of a new bank (running
# bank != sw_commit), with odi-host (fake backend) on a fake root. The
# guard checks every 100 ms here instead of 5 s.
# usage: sh tests/guard.sh ./odi-host
set -u

ODI=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
T=$(mktemp -d "${TMPDIR:-.}/odi-guard.XXXXXX") || exit 1
R=$T/root
SLEEPER=
# within <command>: until it succeeds, 20 s at most
within() {
	i=0
	while ! "$@"; do
		[ $i -lt 200 ] || return 1
		sleep 0.1
		i=$((i + 1))
	done
}
# no process has this test's run directory in its environment: the guard,
# forked by odi init, is gone
no_guard() { ! env -u ODI_RUN_DIR grep -qzxF "ODI_RUN_DIR=$T/run" /proc/[0-9]*/environ 2>/dev/null; }
# edit the guard state as its writers do: under its lock (src/guard.c)
gedit() { flock "$T/run/trial-guard.lock" sed -i "$1" "$T/run/trial-guard"; }
cleanup() {
	[ -n "$SLEEPER" ] && kill "$SLEEPER" 2>/dev/null
	# stop any guard still armed, then let it see that
	[ -f "$T/run/trial-guard" ] && gedit 's/^state=armed$/state=committed/'
	within no_guard
	rm -rf "$T"
}
trap cleanup EXIT
trap "exit 1" HUP INT PIPE TERM # dash runs no EXIT trap for a signal
export ODI_CONFIG_DIR="$T/cfg" ODI_RUN_DIR="$T/run" ODI_FAKE_LOG="$T/log" ODI_NO_TIMER=1
export ODI_BAKED_KEYS="$T/baked_keys" ODI_FAKE_ROOT="$R" ODI_GUARD_TICK_MS=100
fails=0 n=0

ok() { n=$((n + 1)); }
bad() { n=$((n + 1)); fails=$((fails + 1)); echo "FAIL: $*" >&2; }
run() {
	want=$1; shift
	# each init here follows a boot that was healthy, unless a test counts
	# boots (safe mode): KEEP_BOOTS=1
	[ "$1" != init ] || [ -n "${KEEP_BOOTS:-}" ] || rm -f "$ODI_CONFIG_DIR/odi.boots"
	# bounded: a guard holding a lock must fail the test, not hang it
	timeout 30 "$ODI" "$@" >"$T/out" 2>&1 </dev/null
	rc=$?
	if [ "$rc" = "$want" ]; then ok; else bad "odi $* -> rc $rc, want $want"; cat "$T/out" >&2; fi
}
# has/lacks on a file that is not there fail: a missing file proves nothing
has() { if [ ! -e "$2" ]; then bad "no file $2 (has $1)"; elif grep -q -- "$1" "$2"; then ok; else bad "$2 lacks: $1"; cat "$2" >&2; fi; }
lacks() { if [ ! -e "$2" ]; then bad "no file $2 (lacks $1)"; elif grep -q -- "$1" "$2"; then bad "$2 has: $1"; cat "$2" >&2; else ok; fi; }
absent() { if [ -e "$1" ]; then bad "should not exist: $1"; else ok; fi; }
# wait_state <state>: the guard reaches it ("rebooting": and has called
# reboot, which comes after it saves the state)
in_state() {
	grep -q "^state=$1\$" "$T/run/trial-guard" 2>/dev/null &&
		{ [ "$1" != rebooting ] || grep -q '^reboot' "$T/log"; }
}
wait_state() {
	if within in_state "$1"; then ok; else
		bad "guard state never became $1"
		cat "$T/run/trial-guard" >&2
	fi
}
# checks: the guard makes two whole checks from now on, as many as it needs
# to call a boot healthy. fake/omci-looks gets a line in the middle of each
# (tests/fake_hw.c): the first may have begun before, the fourth says that
# the third is over.
looked() { [ "$(wc -l <"$R/fake/omci-looks")" -ge 4 ]; }
checks() {
	mkdir -p "$R/fake"
	: >"$R/fake/omci-looks"
	if within looked; then ok; else bad "the guard makes no checks"; fi
	rm "$R/fake/omci-looks"
}
# guard_ends: the guard's process is gone, so nothing changes any more
guard_ends() { if within no_guard; then ok; else bad "the guard still runs"; fi; }
# a fresh boot: RAM gone, empty log
boot() {
	[ -f "$T/run/trial-guard" ] && gedit 's/^state=armed$/state=committed/'
	guard_ends
	rm -rf "${T:?}/run"
	: >"$T/log"
	mkdir -p "$T/run"
}
# odi daemon "running": a live pid in the pid file
daemon_up() { echo "$SLEEPER" >"$T/run/daemon.pid"; }
# frames <line>...: what br0 receives (tests/fake_hw.c, frame_recv), one
# "<host|other> <destination MAC>" per line; br0's MAC is the fake
# kernel's, $BR0. No argument: nothing.
BR0=00:e0:4c:86:70:01
frames() {
	mkdir -p "$R/fake"
	: >"$R/fake/frames"
	for f in "$@"; do printf '%s\n' "$f" >>"$R/fake/frames"; done
}

mkdir -p "$R/proc/net" "$R/etc" "$T/cfg"
# the image's patched files (board.h): odi init mounts those of its model
mkdir -p "$R/lib/odi" && echo patched >"$R/lib/odi/mib_Dot1RateLimiter.so" &&
	echo patched >"$R/lib/odi/pf_rg.ko" && echo patched >"$R/lib/odi/libomci_mib.so" &&
	echo patched >"$R/lib/odi/omci_app" &&
	echo patched >"$R/lib/odi/mib_OnuRemoteDbg.so" && echo patched >"$R/lib/odi/mib_hsq_default.so"
cat >"$R/proc/mtd" <<'EOF'
dev:    size   erasesize  name
mtd1: 00000400 00001000 "env"
mtd3: 00100000 00001000 "config"
mtd4: 00004000 00001000 "k0"
mtd5: 00010000 00001000 "r0"
mtd6: 00004000 00001000 "k1"
mtd7: 00010000 00001000 "r1"
EOF
printf 'mib\n' >"$R/etc/omci_mib.cfg"
printf 'opt\n' >"$R/etc/omci_custom_opt.conf"
cat >"$R/proc/net/tcp" <<'EOF'
  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode
   0: 00000000:0016 00000000:0000 0A 00000000:00000000 00:00000000 00000000     0        0 1234
EOF
printf '[identity]\ngpon_sn = "ABCD12345678"\n' >"$T/cfg/odi.toml"
: >"$T/cfg/dropbear_ed25519_host_key"
# the host's traffic reaches br0 unless a test says otherwise
frames "host $BR0"
env -u ODI_RUN_DIR sleep 600 & # not taken for a guard
SLEEPER=$!

# -- the committed bank: no guard
echo "console=ttyS0 root=31:5" >"$R/proc/cmdline"
boot
run 0 init
lacks 'trial' "$T/out"
absent "$T/run/trial-guard"
# U-Boot arms the watchdog for a trial only: here it is left alone up to
# the last step (a debug build sets it first thing, on every boot)
wd=$(grep '^write /proc/watchdog/\|^run_tool ' "$T/log" | cut -c1-9 | tr '\n' ,)
want="run_tool ,write /pr,"
[ "${ODI_DEBUG_BUILD:-}" = 1 ] && want="write /pr,$want"
if [ "$wd" = "$want" ]; then ok; else bad "watchdog on the committed bank: $wd"; fi
run 0 system firmware status
has '^trial       no (bank 0 is committed)$' "$T/out"

# -- a trial boot (bank 1 running, sw_commit 0) that comes up healthy
echo "console=ttyS0 root=31:7" >"$R/proc/cmdline"
boot
daemon_up
FAKE_OMCI=1 run 0 init
has 'trial boot of bank 1: rebooting to the committed bank unless healthy in time' "$T/out"
# armed before anything else, and before the watchdog flag
first=$(grep -n 'odi init: ' "$T/out" | head -n 1)
case $first in *'trial guard'*) ok ;; *) bad "guard not the first step: $first" ;; esac
if [ "$(grep -n 'trial guard' "$T/out" | cut -d: -f1)" -lt \
	"$(grep -n 'odi init: watchdog' "$T/out" | cut -d: -f1)" ]; then ok; else bad "watchdog before guard"; fi
has '^timeout=180$' "$T/run/trial-guard"
has '^0$' "$T/run/init-done"
wait_state healthy
has '^unicast=1$' "$T/run/trial-guard"
lacks '^reboot' "$T/log"
# the laser tools may outlast the watchdog U-Boot armed: fed from just
# before them on, with the guard up
wd=$(grep '^write /proc/watchdog/\|^run_tool ' "$T/log" | grep -B 1 '^run_tool ' | head -n 1)
if [ "$wd" = "write /proc/watchdog/watchdog_flag 1" ]; then ok; else bad "watchdog not fed before the laser tools: $wd"; fi
run 0 system firmware status
has '^trial       yes: bank 1 runs once; a reboot returns to bank 0$' "$T/out"
has '^guard       stood down: the boot was healthy$' "$T/out"
has 'odi system firmware install --commit' "$T/out"

# -- odi init fails (config partition does not mount): reboot at once
boot
daemon_up
FAKE_OMCI=1 FAKE_MOUNT_FAIL=1 run 1 init
wait_state rebooting
has '^why=odi init finished with 1 failure: config partition$' "$T/run/trial-guard"
has '^reboot' "$T/log"
run 0 system firmware status
has '^guard       rebooting: odi init finished with 1 failure: config partition$' "$T/out"

# -- a management rule that pf_rtk's switch refuses is no failure of odi
# init's: the host's traffic decides
if [ "$MODEL_DATAPATH" = rtk ]; then
	boot
	daemon_up
	FAKE_OMCI=1 FAKE_SET_FAIL=10223 run 0 init
	has 'NOT in the switch: 2 of 2 rules' "$T/out"
	wait_state healthy
	lacks '^reboot' "$T/log"
	boot
	daemon_up
	frames "other ff:ff:ff:ff:ff:ff"
	FAKE_OMCI=1 FAKE_SET_FAIL=10223 run 0 init
	checks
	has '^state=armed$' "$T/run/trial-guard"
	gedit 's/^armed=.*/armed=-1000/'
	wait_state rebooting
	has '^why=not healthy after 180 s: no unicast to br0 (link up, 1 other frame)$' "$T/run/trial-guard"
	frames "host $BR0"
fi

# -- odi init dies half-way (it never writes its status)
boot
daemon_up
FAKE_OMCI=1 FAKE_CRASH=1 run 139 init
absent "$T/run/init-done"
wait_state rebooting
has '^why=odi init died before finishing$' "$T/run/trial-guard"
has '^reboot' "$T/log"

# -- odi init ends in the middle of a check: it finished, it did not die
boot
daemon_up
mkdir -p "$R/fake"
FAKE_GUARD_LATE=1 FAKE_OMCI=1 run 0 init
absent "$R/fake/guard-late"
wait_state healthy
lacks '^reboot' "$T/log"

# -- not healthy in time (no odi daemon): rebooted at the deadline, not before
boot
FAKE_OMCI=1 run 0 init
checks
has '^state=armed$' "$T/run/trial-guard"
lacks '^reboot' "$T/log"
run 0 system firmware status
has '^guard       armed: reboots in 1[0-9][0-9] s unless healthy (timeout 180 s)$' "$T/out"
has '^  health    init ok, ssh ok, daemon missing, omci_app ok, host link ok, host unicast ok$' "$T/out"
gedit 's/^armed=.*/armed=-1000/'
wait_state rebooting
has '^why=not healthy after 180 s: odi daemon not running$' "$T/run/trial-guard"
has '^reboot' "$T/log"

# -- the host link (port 0 up and the SerDes status 0x111, as the
# daemon's SerDes search reads it) never comes up: rebooted at the
# deadline, saying what the read saw
boot
daemon_up
FAKE_HOST_DOWN=1 FAKE_OMCI=1 run 0 init
checks
has '^state=armed$' "$T/run/trial-guard"
FAKE_HOST_DOWN=1 run 0 system firmware status
has '^  health    init ok, ssh ok, daemon ok, omci_app ok, host link down (port down), host unicast ok$' "$T/out"
# the marker install wrote gets the reason, for the report after the reboot
printf 'bank=1\nfrom=0\nversion=v9\nwhy=\n' >"$T/cfg/odi.trial"
gedit 's/^armed=.*/armed=-1000/'
wait_state rebooting
has '^why=not healthy after 180 s: no host link (port down)$' "$T/run/trial-guard"
has '^why=not healthy after 180 s: no host link (port down)$' "$T/cfg/odi.trial"
has '^version=v9$' "$T/cfg/odi.trial"
rm -f "$T/cfg/odi.trial"
has '^reboot' "$T/log"
# the port says up but the SerDes does not; the port can't be read
boot
daemon_up
FAKE_SDS_SEQ=d FAKE_OMCI=1 run 0 init
checks
gedit 's/^armed=.*/armed=-1000/'
wait_state rebooting
has '^why=not healthy after 180 s: no host link (port up, SerDes status 0x00000000)$' "$T/run/trial-guard"
boot
daemon_up
FAKE_LINK_FAIL=1 FAKE_OMCI=1 run 0 init
checks
gedit 's/^armed=.*/armed=-1000/'
wait_state rebooting
has '^why=not healthy after 180 s: no host link (port unreadable)$' "$T/run/trial-guard"

# -- the host link comes up late, but in the window: armed while it is
# down, healthy once it is up
boot
daemon_up
: >"$R/fake/port-down"
FAKE_OMCI=1 run 0 init
checks
has '^state=armed$' "$T/run/trial-guard"
lacks '^reboot' "$T/log"
rm "$R/fake/port-down"
wait_state healthy
lacks '^reboot' "$T/log"

# -- the host link is up but no unicast frame to br0's own MAC arrives:
# br0 sees only broadcasts and multicasts (link up, the host sends, but
# nothing addressed to the stick reaches its IP stack). Rebooted at the
# deadline.
boot
daemon_up
frames "other ff:ff:ff:ff:ff:ff" "other 01:00:5e:00:00:01" "other ff:ff:ff:ff:ff:ff"
FAKE_OMCI=1 run 0 init
checks
has '^state=armed$' "$T/run/trial-guard"
has '^unicast=0$' "$T/run/trial-guard"
run 0 system firmware status
has '^  health    init ok, ssh ok, daemon ok, omci_app ok, host link ok, host unicast none yet$' "$T/out"
gedit 's/^armed=.*/armed=-1000/'
wait_state rebooting
has '^why=not healthy after 180 s: no unicast to br0 (link up, 3 other frames)$' "$T/run/trial-guard"
has '^reboot' "$T/log"
# unicast, but to another MAC (a bridge port's, as when the port and br0
# differ): it doesn't count either
boot
daemon_up
frames "host 02:00:00:00:00:99"
FAKE_OMCI=1 run 0 init
checks
has '^state=armed$' "$T/run/trial-guard"
gedit 's/^armed=.*/armed=-1000/'
wait_state rebooting
has '^why=not healthy after 180 s: no unicast to br0 (link up, 1 other frame)$' "$T/run/trial-guard"
# br0 can't be read at all; and both the link and the unicast missing
boot
daemon_up
FAKE_FRAME_FAIL=1 FAKE_OMCI=1 run 0 init
checks
gedit 's/^armed=.*/armed=-1000/'
wait_state rebooting
has '^why=not healthy after 180 s: no unicast to br0 (link up, br0 unreadable: No such device)$' "$T/run/trial-guard"
boot
daemon_up
frames
FAKE_HOST_DOWN=1 FAKE_OMCI=1 run 0 init
checks
gedit 's/^armed=.*/armed=-1000/'
wait_state rebooting
has '^why=not healthy after 180 s: no host link (port down), no unicast to br0 (link down, 0 other frames)$' "$T/run/trial-guard"

# -- unicast to br0's MAC in the window, after other traffic: armed until
# it arrives, healthy once it does
boot
daemon_up
frames "other ff:ff:ff:ff:ff:ff"
FAKE_OMCI=1 run 0 init
checks
has '^state=armed$' "$T/run/trial-guard"
printf 'host %s\n' "$BR0" >>"$R/fake/frames"
wait_state healthy
has '^unicast=1$' "$T/run/trial-guard"
lacks '^reboot' "$T/log"

# -- unicast to br0's MAC only after the window closed: too late, rolled back
boot
daemon_up
frames
FAKE_OMCI=1 run 0 init
checks
gedit 's/^armed=.*/armed=-1000/'
wait_state rebooting
printf 'host %s\n' "$BR0" >>"$R/fake/frames"
guard_ends
has '^state=rebooting$' "$T/run/trial-guard"
has '^unicast=0$' "$T/run/trial-guard"
has '^why=not healthy after 180 s: no unicast to br0 (link up, 0 other frames)$' "$T/run/trial-guard"
frames "host $BR0"

# -- omci_app required by default; system.trial_omci = false drops it
boot
daemon_up
FAKE_OMCI=0 run 0 init
checks
has '^state=armed$' "$T/run/trial-guard"
gedit 's/^armed=.*/armed=-1000/'
wait_state rebooting
has 'omci_app not running' "$T/run/trial-guard"
printf '[system]\ntrial_omci = false\ntrial_timeout = 600\n' >>"$T/cfg/odi.toml"
boot
daemon_up
FAKE_OMCI=0 run 0 init
has '^timeout=600$' "$T/run/trial-guard"
has '^omci=0$' "$T/run/trial-guard"
wait_state healthy
printf '[identity]\ngpon_sn = "ABCD12345678"\n' >"$T/cfg/odi.toml"

# -- nothing listening on ssh.port
boot
daemon_up
mv "$R/proc/net/tcp" "$T/tcp"
FAKE_OMCI=1 run 0 init
checks
gedit 's/^armed=.*/armed=-1000/'
wait_state rebooting
has 'nothing listening on the SSH port' "$T/run/trial-guard"
mv "$T/tcp" "$R/proc/net/tcp"

# -- --commit stops an armed guard
boot
FAKE_OMCI=1 run 0 init
checks
run 0 system firmware install --commit
has '^committed: bank 1 boots from now on$' "$T/out"
has '^trial guard stopped$' "$T/out"
has '^state=committed$' "$T/run/trial-guard"
gedit 's/^armed=.*/armed=-1000/'
guard_ends
has '^state=committed$' "$T/run/trial-guard"
lacks '^reboot' "$T/log"
has '^run /bin/nv.real setenv sw_commit 1$' "$T/log"
rm "$R/fake/sw_commit"

# -- the same when the guard sees the new sw_commit first and stops by
# itself, before --commit gets to it
boot
FAKE_OMCI=1 run 0 init
has '^state=armed$' "$T/run/trial-guard"
FAKE_NV_GUARD=1 run 0 system firmware install --commit
has '^committed: bank 1 boots from now on$' "$T/out"
has '^trial guard stopped$' "$T/out"
has '^state=committed$' "$T/run/trial-guard"
lacks '^reboot' "$T/log"
# no guard was armed, or it was stopped by an earlier commit: not said again
echo 0 >"$R/fake/sw_commit"
run 0 system firmware install --commit
has '^committed: bank 1 boots from now on$' "$T/out"
lacks 'guard' "$T/out"
rm "$R/fake/sw_commit" "$T/run/trial-guard"
run 0 system firmware install --commit
has '^committed: bank 1 boots from now on$' "$T/out"
lacks 'guard' "$T/out"
rm "$R/fake/sw_commit"

# -- installing commits the running bank: refused while the guard has not
# passed it, done once it has
mkdir -p "$R/dev"
for m in 4 6; do head -c 16384 /dev/zero >"$R/dev/mtd$m"; done
for m in 5 7; do head -c 65536 /dev/zero >"$R/dev/mtd$m"; done
head -c 65536 /dev/urandom >"$T/img"
cat >"$T/img.manifest" <<EOF
device = "${MODEL_DEVICE:?run by make}"
version = "v1"
commit = "0123456789abcdef0123456789abcdef01234567"
build_time = 1765000000
payload_sha256 = "$(printf '%064d' 0)"
image_size = 65536
image_sha256 = "$(sha256sum <"$T/img" | cut -d' ' -f1)"
partition_size = 65536
padded_md5 = "$(md5sum <"$T/img" | cut -d' ' -f1)"
EOF
boot
FAKE_OMCI=1 run 0 init
run 1 system firmware install --manifest "$T/img.manifest" "$T/img"
has 'bank 1 is on trial and its guard has not passed it yet' "$T/out"
has '^state=armed$' "$T/run/trial-guard"
lacks 'nv.real' "$T/log"
lacks '^erase ' "$T/log"
daemon_up
wait_state healthy
run 0 system firmware install --manifest "$T/img.manifest" "$T/img"
has '^sw_commit was not the running bank: set to 1$' "$T/out"
has '^state=committed$' "$T/run/trial-guard"
rm "$R/fake/sw_commit"

# -- sw_commit changed under the guard (the environment is re-read each check)
boot
FAKE_OMCI=1 run 0 init
checks
mkdir -p "$R/fake"
echo 1 >"$R/fake/sw_commit"
wait_state committed
gedit 's/^armed=.*/armed=-1000/'
guard_ends
lacks '^reboot' "$T/log"
rm "$R/fake/sw_commit"

# -- bank 1 committed (after the commit's reboot): no trial, no guard
boot
FAKE_COMMIT=1 FAKE_OMCI=1 run 0 init
lacks 'trial' "$T/out"
absent "$T/run/trial-guard"
FAKE_COMMIT=1 run 0 system firmware status
has '^trial       no (bank 1 is committed)$' "$T/out"

# -- the environment can't be read: said so, no guard
boot
mv "$R/proc/mtd" "$T/mtd"
FAKE_OMCI=1 run 1 init
has 'cannot tell whether this is a trial boot' "$T/out"
mv "$T/mtd" "$R/proc/mtd"

echo "guard: $n checks, $fails failed"
[ "$fails" = 0 ]
