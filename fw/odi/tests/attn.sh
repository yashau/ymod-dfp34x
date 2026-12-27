#!/bin/sh
# The list of what is not simply fine (src/attn.h), end to end: a running
# `odi daemon` with odi-host (fake backend) on a fake root, its log lines,
# the run file, `odi show status` and the SSH login message (odi __motd).
# usage: sh tests/attn.sh ./odi-host
set -u

ODI=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
T=$(mktemp -d "${TMPDIR:-.}/odi-attn.XXXXXX") || exit 1
R=$T/root
# br0's port, the LAN port's device
LAN=${MODEL_LAN_DEV:?run by make}
dpid=
trap '[ -z "$dpid" ] || kill "$dpid" 2>/dev/null; rm -rf "$T"' EXIT
trap "exit 1" HUP INT PIPE TERM # dash runs no EXIT trap for a signal
export ODI_CONFIG_DIR="$T/cfg" ODI_RUN_DIR="$T/run" ODI_FAKE_LOG="$T/log" ODI_NO_TIMER=1
export ODI_BAKED_KEYS="$T/baked_keys" ODI_FAKE_ROOT="$R" ODI_DEVLOG="$T/devlog"
fails=0 n=0

ok() { n=$((n + 1)); }
bad() { n=$((n + 1)); fails=$((fails + 1)); echo "FAIL: $*" >&2; }
run() {
	want=$1; shift
	[ "$1" != init ] || rm -f "$ODI_CONFIG_DIR/odi.boots"
	"$ODI" "$@" >"$T/out" 2>&1 </dev/null
	rc=$?
	if [ "$rc" = "$want" ]; then ok; else bad "odi $* -> rc $rc, want $want"; cat "$T/out" >&2; fi
}
has() { if [ ! -e "$2" ]; then bad "no file $2 (has $1)"; elif grep -q -- "$1" "$2"; then ok; else bad "$2 lacks: $1"; cat "$2" >&2; fi; }
lacks() { if [ ! -e "$2" ]; then bad "no file $2 (lacks $1)"; elif grep -q -- "$1" "$2"; then bad "$2 has: $1"; cat "$2" >&2; else ok; fi; }
exists() { if [ -e "$1" ]; then ok; else bad "missing $1"; fi; }
absent() { if [ -e "$1" ]; then bad "should not exist: $1"; else ok; fi; }
# up [ms]: the daemon in the background, 20 ms a pass, once its first pass is
# done: it logs what it found, then writes the run file. down: stopped
up() {
	: >"$T/d"
	ODI_DAEMON_TICK_MS=${1:-20} "$ODI" daemon --foreground >"$T/d" 2>&1 </dev/null &
	dpid=$!
	within test -e "$T/run/attention"
	has 'odi daemon started: ' "$T/d"
}
down() {
	kill "$dpid"
	wait "$dpid" 2>/dev/null
	dpid=
}
# within <command>: until it succeeds, 20 s at most
within() {
	i=0
	while [ $i -lt 200 ] && ! "$@"; do
		sleep 0.1
		i=$((i + 1))
	done
}
# says <pattern>: the daemon logs it
says() {
	within grep -q -- "$1" "$T/d"
	has "$1" "$T/d"
}
# listed, unlisted <pattern>: the run file has it, or no longer. A pass writes
# that file after its log lines, so what reads it (odi show status, __motd)
# waits for this, not for says.
listed() {
	within grep -q -- "$1" "$T/run/attention"
	has "$1" "$T/run/attention"
}
gone() { ! grep -q -- "$1" "$T/run/attention"; }
unlisted() {
	within gone "$1"
	lacks "$1" "$T/run/attention"
}
reboot() { rm -rf "${T:?}/run" "$R/fake/clock" "$R/proc/mounts"; : >"$T/log"; }
bank() { echo "console=ttyS0,57600 root=31:$1 rootfstype=squashfs" >"$R/proc/cmdline"; }

mkdir -p "$R/proc" "$R/etc" "$R/dev" "$R/lib/odi" "$R/fake" "$T/cfg"
# the patched files of every model (board.h)
for f in mib_ExtVlanTagOperCfgData.so mib_Dot1RateLimiter.so pf_rg.ko libomci_mib.so omci_app \
	mib_OnuRemoteDbg.so mib_hsq_default.so; do
	echo patched >"$R/lib/odi/$f"
done
cat >"$R/proc/mtd" <<'EOF'
dev:    size   erasesize  name
mtd1: 00000400 00001000 "env"
mtd3: 00100000 00001000 "config"
mtd4: 00004000 00001000 "k0"
mtd5: 00010000 00001000 "r0"
mtd6: 00004000 00001000 "k1"
mtd7: 00010000 00001000 "r1"
EOF
bank 5
echo "V2.0.0-odi" >"$R/etc/version"
printf 'mib v1\n' >"$R/etc/omci_mib.cfg"
printf 'opt v1\n' >"$R/etc/omci_custom_opt.conf"
head -c 16384 /dev/urandom >"$R/dev/mtd4"
head -c 65536 /dev/zero >"$R/dev/mtd5"
head -c 16384 /dev/zero >"$R/dev/mtd6"
head -c 65536 /dev/zero >"$R/dev/mtd7"
printf '[identity]\ngpon_sn = "ABCD12345678"\nploam_password = "S3CRETPLO"\n' >"$T/cfg/odi.toml"
: >"$T/cfg/dropbear_ed25519_host_key"

# -- the login message without a daemon
run 0 init
run 0 __motd
cat >"$T/logo" <<'EOF'
                  __  ___          __
    ----   __  __/  |/  /___  ____/ /
   -----  / / / / /|_/ / __ \/ __  /
  -----  / /_/ / /  / / /_/ / /_/ /
 ----    \__, /_/  /_/\____/\__,_/
        /____/
EOF
i=0
while IFS= read -r l; do
	i=$((i + 1))
	case $(sed -n "${i}p" "$T/out") in "$l"*) ok ;; *) bad "logo line $i"; cat "$T/out" >&2 ;; esac
done <"$T/logo"
has 'state unknown$' "$T/out"
has '^FAULT           odi daemon is not running: no monitoring, log or traps$' "$T/out"
run 0 show status
has '^fault       odi daemon is not running: ' "$T/out"

# -- settings that wait for a reboot: the keys, never the values
up
run 0 show status
lacks '^reboot \|not running: no mon' "$T/out"
run 0 set vlan.mode pvid
run 0 set identity.ploam_password N3WS3CRE
run 0 config apply
says 'rebootNeeded@1187710599 reason="config" need="pending"'
has '^REBOOT PENDING: changed settings: .*identity.ploam_password.*vlan.mode; a reboot puts them into use \[\|^REBOOT PENDING: changed settings: .*vlan.mode.*identity.ploam_password; a reboot puts them into use \[' "$T/d"
listed 'changed settings: '
for s in S3CRE 'pvid;'; do
	lacks "$s" "$T/run/attention"
	lacks "$s" "$T/d"
done
run 0 show status
has '^reboot      needed for: .*vlan.mode' "$T/out"
run 0 __motd
has '^REBOOT PENDING  changed settings: ' "$T/out"
has '    pon   O5 for ' "$T/out"
lacks 'not running' "$T/out"
run 0 set vlan.mode auto
run 0 set identity.ploam_password S3CRETPLO
run 0 config apply
says 'rebootCleared@1187710599 reason="config" after="[0-9]*"'
has '^REBOOT PENDING over after [0-9]*s; it was: changed settings: ' "$T/d"

# -- odi.toml that the next boot could not use
cp "$T/cfg/odi.toml" "$T/good.toml"
echo 'not toml' >"$T/cfg/odi.toml"
says 'problem@1187710599 reason="nextConfig"'
has '^FAULT: odi.toml cannot be used as it is: the next boot would run on built-in defaults' "$T/d"
listed 'odi.toml cannot be used as it is'
run 0 __motd
has '^FAULT           odi.toml cannot be used as it is' "$T/out"
cp "$T/good.toml" "$T/cfg/odi.toml"
says 'problemCleared@1187710599 reason="nextConfig"'

# -- a config rolled back by its deadline: said as that, not as an apply
run 0 set management.address 10.0.3.1/24
run 0 config apply --confirm 5m
says 'problem@1187710599 reason="unconfirmed"'
has '^TRIAL: a config apply is not confirmed: odi goes back to the config before it 300 s after the apply unless odi config confirm' "$T/d"
sed 's/^deadline=.*/deadline=1/' "$T/run/confirm" >"$T/c" && mv "$T/c" "$T/run/confirm"
says 'configRollback@1187710599 why="not confirmed in time"'
has '^config rolled back to the one before the last apply: not confirmed in time' "$T/d"
says 'problemCleared@1187710599 reason="unconfirmed"'
down
# gone with the daemon: no list that nobody keeps
absent "$T/run/attention"

# -- a rollback that needs the reboot is said after it
reboot
run 0 init
run 0 set vlan.mode pvid
run 0 config apply --confirm 5m
reboot
run 0 init # the trial boot
up
says 'reason="unconfirmed"'
has '^TRIAL: this boot tries a changed config: ' "$T/d"
down
reboot
run 0 init # not confirmed: the config before it
exists "$T/run/rolledback"
up
says 'configRollback@1187710599 why="the stick rebooted before the new config was confirmed"'
absent "$T/run/rolledback"
down

# the deadline in the trial boot: odi reboots, so the note is on flash
run 0 set vlan.mode pvid
run 0 config apply --confirm 5m
reboot
run 0 init
sed 's/^deadline=.*/deadline=1/' "$T/run/confirm" >"$T/c" && mv "$T/c" "$T/run/confirm"
: >"$T/log"
run 0 daemon --passes 5
has '^reboot' "$T/log"
exists "$T/cfg/odi.rolledback"
reboot
run 0 init
up
says 'configRollback@1187710599 why="not confirmed in time"'
absent "$T/cfg/odi.rolledback"
down

# -- an image: armed, on trial, gone back
head -c 40000 /dev/urandom >"$T/img"
cat >"$T/img.manifest" <<EOF
# odi image manifest
device = "${MODEL_DEVICE:?run by make}"
version = "v1.2-3-gabcdef0"
commit = "0123456789abcdef0123456789abcdef01234567"
build_time = 1765000000
payload_sha256 = "$(printf '%064d' 0)"
image_size = 40000
image_sha256 = "$(sha256sum <"$T/img" | cut -d' ' -f1)"
partition_size = 65536
padded_md5 = "$( (cat "$T/img"; head -c 25536 /dev/zero | tr '\0' '\377') | md5sum | cut -d' ' -f1)"
EOF
run 0 system firmware install --manifest "$T/img.manifest" "$T/img"
has '^version=v1.2-3-gabcdef0$' "$T/cfg/odi.trial"
has '^bank=1$' "$T/cfg/odi.trial"
has '^from=0$' "$T/cfg/odi.trial"
export FAKE_TRYACTIVE=1 # what U-Boot's environment now has
up
says 'rebootNeeded@1187710599 reason="image" need="pending"'
has '^REBOOT PENDING: v1.2-3-gabcdef0 in bank 1 is armed: the next boot tries it once; the boot after that goes back to bank 0 unless it is committed' "$T/d"
down
# the script that writes a bank leaves no marker
mv "$T/cfg/odi.trial" "$T/marker"
up
says '^REBOOT PENDING: an image (version not recorded) in bank 1 is armed'
down
mv "$T/marker" "$T/cfg/odi.trial"
unset FAKE_TRYACTIVE # U-Boot takes it as it boots the trial
reboot
bank 7
run 0 init
up
says 'problem@1187710599 reason="trial"'
has '^TRIAL: bank 1 runs on trial, not committed: a reboot goes back to bank 0; keep it: odi system firmware install --commit' "$T/d"
lacks 'reason="trialFailed"' "$T/d"
down
exists "$T/cfg/odi.trial"
reboot
bank 5
run 0 init
up
says 'problem@1187710599 reason="trialFailed"'
has '^TRIAL: v1.2-3-gabcdef0 in bank 1 was booted on trial and is not running: bank 0 is back; its trial guard recorded no failure, and it was not committed' "$T/d"
absent "$T/cfg/odi.trial"
down
# the daemon again in this boot: still said; after one more boot: not
up
says 'reason="trialFailed"'
down
reboot
run 0 init
up
lacks 'reason="trialFailed"' "$T/d"
down
# the reason the trial guard gave
printf 'bank=1\nfrom=0\nversion=v9\nwhy=no host link (port down)\n' >"$T/cfg/odi.trial"
reboot
run 0 init
up
says '^TRIAL: v9 in bank 1 was booted on trial and is not running: bank 0 is back; its trial guard rebooted: no host link (port down)'
down

# -- odi commits or arms a bank with no marker there: the daemon sees it at
# its next pass. At 200 ms a pass its own reread (300 passes) is a minute off.
reboot
rm -f "$T/cfg/odi.trial"
bank 7
run 0 init
up 200
says 'problem@1187710599 reason="trial"'
absent "$T/cfg/odi.trial"
run 0 system firmware install --commit
has '^committed: bank 1 boots from now on$' "$T/out"
says 'problemCleared@1187710599 reason="trial"'
unlisted 'runs on trial'
run 0 show status
lacks 'runs on trial' "$T/out"
down
# -- the commands do not wait for the daemon's next pass: at 10 min a pass its
# list stays the old one
rm "$R/fake/sw_commit"
reboot
run 0 init
up 600000
listed 'runs on trial'
run 0 show status
has '^trial       bank 1 runs on trial' "$T/out"
run 0 __motd
has '^TRIAL           bank 1 runs on trial' "$T/out"
run 0 system firmware install --commit
has '^committed: bank 1 boots from now on$' "$T/out"
has 'runs on trial' "$T/run/attention"
run 0 show status
has '^banks .*1: .*(running, committed)' "$T/out"
lacks 'runs on trial' "$T/out"
run 0 __motd
has '    pon   O5 for ' "$T/out"
lacks 'TRIAL' "$T/out"
down
rm "$R/fake/sw_commit"
reboot
bank 5
echo 2 >"$R/fake/sw_tryactive" # none armed
mkdir -p "$T/cfg/odi.trial/x" # the marker cannot be written
run 0 init
up 200
lacks 'reason="image"' "$T/d"
run 0 system firmware install --manifest "$T/img.manifest" "$T/img"
has 'a failed trial will not be reported$' "$T/out"
says '^REBOOT PENDING: an image (version not recorded) in bank 1 is armed'
down
rmdir "$T/cfg/odi.trial/x" "$T/cfg/odi.trial"
rm "$R/fake/sw_tryactive"

# -- a step of odi init that failed: named, needs a reboot
reboot
mv "$R/lib/odi/omci_app" "$T/omci_app"
run 1 init
up
says 'rebootNeeded@1187710599 reason="init" need="required"'
has '^REBOOT REQUIRED: odi init failed at: [a-zA-Z]' "$T/d"
sed -n '2p' "$T/run/init-done" >"$T/steps"
has "^REBOOT REQUIRED: odi init failed at: $(cat "$T/steps");" "$T/d"
run 0 show status
has '^reboot      required: odi init failed at: ' "$T/out"
down
mv "$T/omci_app" "$R/lib/odi/omci_app"

# -- no serial: not a failure that a reboot mends
reboot
: >"$T/cfg/odi.toml"
run 1 init
up
says 'problem@1187710599 reason="noIdentity"'
has '^FAULT: identity.gpon_sn was not set at boot, so omci_app was not started: ' "$T/d"
lacks 'reason="init"' "$T/d"
down

# -- odi.toml not usable at boot, and the config partition not mounted
reboot
echo 'not toml' >"$T/cfg/odi.toml"
run 1 init
up
says 'problem@1187710599 reason="configFile"'
has '^FAULT: odi.toml could not be used at boot: this boot runs on built-in defaults' "$T/d"
lacks 'reason="init"\|reason="noIdentity"' "$T/d"
down
cp "$T/good.toml" "$T/cfg/odi.toml"
reboot
FAKE_MOUNT_FAIL=1 run 1 init
up
says 'problem@1187710599 reason="configPartition"'
has '^FAULT: the config partition did not mount at boot: ' "$T/d"
lacks 'reason="init"' "$T/d"
down

# -- what the daemon cannot put back
reboot
run 0 init
export FAKE_RG_ACL_GONE=1 FAKE_ACL_GONE=1 # RG's, pf_rtk's
up
unset FAKE_RG_ACL_GONE FAKE_ACL_GONE
says 'rebootNeeded@1187710599 reason="mgmtTrap" need="required"'
down
# -- a management rule the switch refuses (pf_rtk's): on the list, and in the
# log once, until a later check has it in
if [ "$MODEL_DATAPATH" = rtk ]; then
	reboot
	export FAKE_SET_FAIL=10223
	run 0 init
	up
	says 'problem@1187710599 reason="mgmtRule"'
	has "^FAULT: the switch refuses a rule that takes frames for the stick's address to the CPU " "$T/d"
	listed 'the switch refuses a rule'
	run 0 show status
	has '^fault       the switch refuses a rule' "$T/out"
	run 0 __motd
	has '^FAULT           the switch refuses a rule' "$T/out"
	run 0 probe
	has '^trap acl - .*: refused$' "$T/out"
	sleep 1 # more checks
	n_said=$(grep -c "the management trap is not in the switch's ACL" "$T/d")
	if [ "$n_said" = 2 ]; then ok; else bad "2 refused rules logged $n_said times"; fi
	lacks 'reason="mgmtTrap"' "$T/d"
	down
	unset FAKE_SET_FAIL
	FAKE_ACL_ADD_FAILS=4 up
	says 'problemCleared@1187710599 reason="mgmtRule"'
	unlisted 'the switch refuses a rule'
	run 0 probe
	has '^trap acl 2 .*: there$' "$T/out"
	down
fi
reboot
run 0 init
: >"$R/fake/brport-gone"
FAKE_ADDIF_FAIL=1 up
says 'problem@1187710599 reason="br0Port"'
has '^FAULT: '"$LAN"' is not a port of br0 and cannot be added back: ' "$T/d"
down
rm -f "$R/fake/brport-gone"

# -- a write that fails once (the disk full) is made by a later pass
reboot
run 0 init
printf 'bank=1\nfrom=0\nversion=v9\nwhy=\n' >"$T/cfg/odi.trial"
ln -s /dev/full "$T/run/trial-failed.tmp"
ln -s /dev/full "$T/run/pon-recovery.tmp"
up
says 'problem@1187710599 reason="trialFailed"'
absent "$T/cfg/odi.trial"
i=0
while [ $i -lt 200 ] && [ ! -e "$T/run/pon-recovery" ]; do
	sleep 0.1
	i=$((i + 1))
done
has '^state=' "$T/run/pon-recovery"
down

# -- RX and TX power, each with a value or none of its own
power() { # <FAKE_RX> <FAKE_TX> <want>
	reboot
	run 0 init
	export FAKE_RX="$1" FAKE_TX="$2"
	[ -n "$1" ] || unset FAKE_RX
	[ -n "$2" ] || unset FAKE_TX
	up
	run 0 __motd
	has " rx/tx $3\$" "$T/out"
	down
	unset FAKE_RX FAKE_TX
}
power '' '' '-20.0 / 3.0 dBm'
power off '' 'no light / 3.0 dBm'
power fail '' 'not read / 3.0 dBm'
power '' off '-20.0 dBm / no light'
power '' fail '-20.0 dBm / not read'
power off off 'no light'

echo "attn: $n checks, $fails failed"
[ "$fails" = 0 ]
