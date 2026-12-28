#!/bin/sh
# Interop: net-snmp and libsmi (tests/snmp/Dockerfile, pinned) against
# odi-host's agent on the fake backend. smilint checks mib/YMOD-MIB.txt;
# snmpwalk and snmpbulkwalk read the whole MIB through YMOD-MIB; snmpget
# with a wrong community gets no answer; snmpset is refused; snmptrapd
# receives and decodes the daemon's traps. Needs Docker; host-side only.
# usage: sh tests/snmp-interop.sh ./odi-host
set -u
[ $# -eq 1 ] && [ -x "$1" ] || { echo "usage: $0 path/to/odi-host" >&2; exit 2; }

ODI=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
HERE=$(cd "$(dirname "$0")" && pwd)
# the model odi-host was built for: MODEL, or the default (fw/models/model.sh)
FW=$(cd "$HERE/../.." && pwd)
# shellcheck source=../../models/model.sh
. "$FW/models/model.sh"
MIB=$(cd "$HERE/../mib" && pwd)
IMAGE=odi-snmp-tools:$(sha256sum "$HERE/snmp/Dockerfile" | cut -c1-16)
PORT=${SNMP_PORT:-39161} TPORT=${SNMP_TRAP_PORT:-39162}
MPORT=${METRICS_PORT:-39163}
T=$(mktemp -d "${TMPDIR:-.}/odi-snmp.XXXXXX") || exit 1
fails=0 n=0 dpid='' trapd=''
cleanup() {
	[ -n "$dpid" ] && kill "$dpid" 2>/dev/null
	[ -n "$trapd" ] && docker rm -f "$trapd" >/dev/null 2>&1
	rm -rf "$T"
}
trap cleanup EXIT
trap "exit 1" HUP INT PIPE TERM # dash runs no EXIT trap for a signal

ok() { n=$((n + 1)); }
bad() { n=$((n + 1)); fails=$((fails + 1)); echo "FAIL: $*" >&2; }
has() { if grep -q -- "$1" "$2"; then ok; else bad "$2 lacks: $1"; cat "$2" >&2; fi; }
lacks() { if grep -q -- "$1" "$2"; then bad "$2 has: $1"; cat "$2" >&2; else ok; fi; }
tools() {
	docker run --rm --network host -u "$(id -u):$(id -g)" -v "$MIB:/mib:ro" -v "$T:/t" \
		"$IMAGE" "$@"
}

docker image inspect "$IMAGE" >/dev/null 2>&1 || docker build -q -t "$IMAGE" "$HERE/snmp" >/dev/null ||
	{ echo "snmp-interop: cannot build $IMAGE" >&2; exit 1; }

# The MIB: smilint at its strictest level prints nothing.
tools smilint -l 9 -s /mib/YMOD-MIB.txt >"$T/smilint" 2>&1
if [ -s "$T/smilint" ]; then bad "smilint"; cat "$T/smilint" >&2; else ok; fi
# the module is YMOD-MIB and every descriptor it defines starts with ymod
tools smidump -q -f identifiers /mib/YMOD-MIB.txt >"$T/ids" 2>&1
has '^YMOD-MIB ymodMIB  *node ' "$T/ids"
grep -v '^$\|^YMOD-MIB ymod[A-Z]' "$T/ids" >"$T/ids.other"
lacks . "$T/ids.other"

# snmptrapd first, so it sees the coldStart.
cat >"$T/snmptrapd.conf" <<'EOF'
disableAuthorization yes
EOF
trapd=$(docker run -d --network host -u "$(id -u):$(id -g)" -v "$MIB:/mib:ro" -v "$T:/t" "$IMAGE" \
	snmptrapd -f -C -c /t/snmptrapd.conf -Lf /t/traps -m +YMOD-MIB -M +/mib \
	"udp:127.0.0.1:$TPORT") || { echo "snmp-interop: snmptrapd" >&2; exit 1; }
for _ in 1 2 3 4 5 6 7 8 9 10; do
	grep -q 'NET-SNMP version' "$T/traps" 2>/dev/null && break
	sleep 1
done

mkdir -p "$T/cfg" "$T/run" "$T/root/etc" "$T/root/proc"
echo "$MODEL_STOCK_VERSION --  Fri Jun 20 04:58:34 PM CST 2025" >"$T/root/etc/version"
echo "console=ttyS0,57600 root=31:5 rootfstype=squashfs" >"$T/root/proc/cmdline"
cat >"$T/root/proc/mtd" <<'EOF'
dev:    size   erasesize  name
mtd1: 00000400 00001000 "env"
mtd4: 00004000 00001000 "k0"
mtd5: 00010000 00001000 "r0"
mtd6: 00004000 00001000 "k1"
mtd7: 00010000 00001000 "r1"
EOF
cat >"$T/cfg/odi.toml" <<EOF
[identity]
gpon_sn = "ABCD00000001"
[snmp]
enable = true
community = "c0mm"
port = $PORT
allowed_sources = ["127.0.0.0/8"]
sys_name = "stick"
trap_receivers = ["127.0.0.1:$TPORT"]
[metrics]
enable = true
port = $MPORT
EOF
# as odi init leaves them: nothing in it failed, and what it ran with
echo 0 >"$T/run/init-done"
cp "$T/cfg/odi.toml" "$T/run/booted.toml"
ODI_CONFIG_DIR="$T/cfg" ODI_RUN_DIR="$T/run" ODI_FAKE_ROOT="$T/root" ODI_DEVLOG="$T/devlog" \
	"$ODI" daemon --foreground >"$T/daemon" 2>&1 &
dpid=$!
for _ in 1 2 3 4 5 6 7 8 9 10; do
	grep -q 'SNMP agent on udp port' "$T/daemon" && break
	sleep 1
done
has "SNMP agent on udp port $PORT" "$T/daemon"
sleep 6 # the first omci_app check is at the 5th pass

S="-v2c -c c0mm -m +YMOD-MIB -M +/mib -r1 -t2 127.0.0.1:$PORT"
# shellcheck disable=SC2086
tools snmpwalk $S .1.3.6.1 >"$T/walk" 2>&1
# shellcheck disable=SC2086
tools snmpbulkwalk -Cr7 $S .1.3.6.1 >"$T/bulk" 2>&1
has "^SNMPv2-MIB::sysDescr.0 = STRING: $MODEL_NAME GPON ONU stick, yMod [^ ]*, stock base $MODEL_STOCK_VERSION\$" "$T/walk"
has '^SNMPv2-MIB::sysObjectID.0 = OID: YMOD-MIB::ymodMIB$' "$T/walk"
has '^SNMPv2-MIB::sysName.0 = STRING: stick$' "$T/walk"
has '^YMOD-MIB::ymodGponState.0 = INTEGER: o5Operation(5)$' "$T/walk"
has '^YMOD-MIB::ymodGponRecoveryState.0 = INTEGER: disabled(5)$' "$T/walk"
has '^YMOD-MIB::ymodGponAlarmSd.0 = INTEGER: true(1)$' "$T/walk"
has '^YMOD-MIB::ymodGponAlarmLos.0 = INTEGER: false(2)$' "$T/walk"
has '^YMOD-MIB::ymodGponInOctets.0 = Counter64: ' "$T/walk"
has '^YMOD-MIB::ymodOpticsRxPower.0 = INTEGER: -2000 0.01 dBm$' "$T/walk"
has '^YMOD-MIB::ymodOpticsTemperature.0 = INTEGER: 455 0.1 degrees Celsius$' "$T/walk"
has "^YMOD-MIB::ymodStockBase.0 = STRING: $MODEL_STOCK_VERSION\$" "$T/walk"
has '^YMOD-MIB::ymodHostLinkDropped.0 = INTEGER: false(2)$' "$T/walk"
has '^YMOD-MIB::ymodSafeModeActive.0 = INTEGER: false(2)$' "$T/walk"
has '^YMOD-MIB::ymodRebootState.0 = INTEGER: no(0)$' "$T/walk"
has '^YMOD-MIB::ymodRebootReasons.0 = STRING: $' "$T/walk"
# vlan.mode auto: no manual PVID, no OLT VID read for it
has '^YMOD-MIB::ymodGponPvid.0 = INTEGER: 0$' "$T/walk"
has '^YMOD-MIB::ymodGponOltVid.0 = INTEGER: 0$' "$T/walk"
lacks 'ymodGponVlanFault\|ymodGponVlanOltVid' "$T/walk" # nothing read yet
has '^YMOD-MIB::ymodGponVlanChanges.0 = Counter32: 0$' "$T/walk"
has '^YMOD-MIB::ymodGponSerial.0 = STRING: ABCD00000001$' "$T/walk"
has '^YMOD-MIB::ymodRunningBank.0 = INTEGER: 0$' "$T/walk"
has '^YMOD-MIB::ymodOmciAppRunning.0 = INTEGER: true(1)$' "$T/walk"
lacks 'Wrong Type\|Error\|Timeout\|OID not increasing' "$T/walk"
# the walk of the whole tree ends where the MIB view does
has '= No more variables left in this MIB View' "$T/walk"
lacks 'Wrong Type\|Error\|Timeout\|OID not increasing' "$T/bulk"
# resource use: units, and a value the same as in /metrics
has '^YMOD-MIB::ymodMemFree.0 = Gauge32: 7052 kB$' "$T/walk"
has '^YMOD-MIB::ymodLoad15.0 = Gauge32: 105 0.01$' "$T/walk"
has '^YMOD-MIB::ymodOmciAppCpu.0 = Counter64: 3345 centiseconds$' "$T/walk"
has '^YMOD-MIB::ymodKernelUptime.0 = Timeticks: (99646) ' "$T/walk"
curl -s "http://127.0.0.1:$MPORT/metrics" >"$T/scrape"
has "^ymod_memory_free_bytes $((7052 * 1024))\$" "$T/scrape"
# shellcheck disable=SC2086
tools snmpwalk $S YMOD-MIB::ymodResources >"$T/res" 2>&1
if [ "$(grep -c '\.0 = [CGT]' "$T/res")" = 27 ]; then ok; else bad "want 27 objects in ymodResources"; cat "$T/res" >&2; fi
# every object (the fake makes them all readable but the two VLAN ones that
# need the OLT's rules), the same in either walk
sed -n '/No more variables/!s/ = .*//p' "$T/walk" >"$T/walk.names"
sed -n '/No more variables/!s/ = .*//p' "$T/bulk" >"$T/bulk.names"
if [ "$(grep -c . "$T/walk.names")" = 75 ]; then ok; else bad "want 75 objects in the walk"; cat "$T/walk" >&2; fi
if cmp -s "$T/walk.names" "$T/bulk.names"; then ok; else bad "walk and bulkwalk differ"; diff "$T/walk.names" "$T/bulk.names" >&2; fi

# shellcheck disable=SC2086
tools snmpget $S sysUpTime.0 ymodGponSerial.0 ymodConfigState.0 >"$T/get" 2>&1
has '^YMOD-MIB::ymodConfigState.0 = INTEGER: idle(0)$' "$T/get"
tools snmpget -v2c -c c0mm -m +YMOD-MIB -M +/mib -r0 -t2 "127.0.0.1:$PORT" \
	ymodGponState.7 >"$T/inst" 2>&1
has 'No Such Instance' "$T/inst"
tools snmpget -v2c -c wrong -r0 -t2 "127.0.0.1:$PORT" 1.3.6.1.2.1.1.5.0 >"$T/wrong" 2>&1
has 'Timeout' "$T/wrong"
tools snmpset -v2c -c c0mm -r0 -t2 "127.0.0.1:$PORT" 1.3.6.1.2.1.1.5.0 s x >"$T/set" 2>&1
has 'noAccess' "$T/set"

# snmp.sys_name empty: sysName is system.hostname
for a in "unset snmp.sys_name" "set system.hostname edge-1" "config apply"; do
	# shellcheck disable=SC2086 # $a is the words of one odi command
	ODI_CONFIG_DIR="$T/cfg" ODI_RUN_DIR="$T/run" ODI_FAKE_ROOT="$T/root" \
		"$ODI" $a >"$T/cmd" 2>&1 || { bad "odi $a failed"; cat "$T/cmd" >&2; }
done
for _ in 1 2 3 4 5 6 7 8 9 10; do
	tools snmpget -v2c -c c0mm -r0 -t2 "127.0.0.1:$PORT" 1.3.6.1.2.1.1.5.0 >"$T/name" 2>&1
	grep -q 'edge-1' "$T/name" && break
	sleep 1
done
has 'STRING: "\{0,1\}edge-1"\{0,1\}$' "$T/name"

# traps: coldStart, then the fake's raised SD alarm
for _ in 1 2 3 4 5 6 7 8 9 10; do
	grep -q 'ymodAlarmRaised' "$T/traps" && break
	sleep 1
done
has 'SNMPv2-MIB::snmpTrapOID.0 = OID: SNMPv2-MIB::coldStart' "$T/traps"
has 'SNMPv2-MIB::snmpTrapOID.0 = OID: YMOD-MIB::ymodAlarmRaised' "$T/traps"
has 'YMOD-MIB::ymodEventAlarm.0 = INTEGER: sd(5)' "$T/traps"
has 'YMOD-MIB::ymodEventRepeat.0 = Gauge32: 0' "$T/traps"
lacks 'Wrong Type\|Bad\|bad' "$T/traps"

# a setting that waits for a reboot: the trap, the objects; then not
wait_trap() {
	for _ in 1 2 3 4 5 6 7 8 9 10; do
		grep -q "$1" "$T/traps" && break
		sleep 1
	done
	has "snmpTrapOID.0 = OID: YMOD-MIB::$1" "$T/traps"
}
reboot_key() {
	for a in "set vlan.mode $1" "config apply" "config save"; do
		# shellcheck disable=SC2086 # $a is the words of one odi command
		ODI_CONFIG_DIR="$T/cfg" ODI_RUN_DIR="$T/run" ODI_FAKE_ROOT="$T/root" \
			"$ODI" $a >"$T/cmd" 2>&1 || { bad "odi $a failed"; cat "$T/cmd" >&2; }
	done
}
reboot_key pvid
wait_trap ymodRebootNeeded
has 'YMOD-MIB::ymodEventReason.0 = INTEGER: config(1)' "$T/traps"
has 'YMOD-MIB::ymodRebootState.0 = INTEGER: yes(1)' "$T/traps"
has 'YMOD-MIB::ymodEventText.0 = STRING: changed settings: vlan.mode; a reboot puts them into use' "$T/traps"
# shellcheck disable=SC2086
tools snmpwalk $S YMOD-MIB::ymodSystem >"$T/sys" 2>&1
has '^YMOD-MIB::ymodRebootState.0 = INTEGER: yes(1)$' "$T/sys"
has '^YMOD-MIB::ymodRebootReasons.0 = STRING: config: changed settings: vlan.mode; ' "$T/sys"
reboot_key auto
wait_trap ymodRebootCleared
has 'YMOD-MIB::ymodEventAfter.0 = Gauge32: [0-9]* seconds' "$T/traps"
lacks 'Wrong Type\|Bad\|bad' "$T/traps"

# the VLAN traps and objects: the daemon again, at 50 ms a pass, with the
# rules a read of /proc/omci/l2 prints (tests/boot.sh, l2rules)
mkfifo "$T/kmsg"
exec 9<>"$T/kmsg"
mkdir -p "$T/root/fake"
vrule() { # <file> <C-VID> <PON VID>
	printf '<4>%s\n' '=======L2 Rule for UNI===========' 'Index: 128' \
		'      direction: Upstream' "         TagVID: $2" 'Ctag VID action: Assign' \
		"Ctag VID: $3" '=======================================End.' >"$T/root/fake/$1"
}
stop_daemon() {
	kill "$dpid"
	wait "$dpid" 2>/dev/null
}
vlan_daemon() { # <what to wait for in the traps>
	ODI_CONFIG_DIR="$T/cfg" ODI_RUN_DIR="$T/run" ODI_FAKE_ROOT="$T/root" ODI_DEVLOG="$T/devlog" \
		ODI_PROCKMSG="$T/kmsg" ODI_DAEMON_TICK_MS=50 \
		"$ODI" daemon --foreground >"$T/daemon" 2>&1 9>&- &
	dpid=$!
	for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do
		grep -q "$1" "$T/traps" && break
		sleep 1
	done
	# shellcheck disable=SC2086
	tools snmpwalk $S YMOD-MIB::ymodGpon >"$T/vlan" 2>&1
}
# auto: the PON VID is not the one an earlier boot kept
vrule omci-l2 81 92
echo 91 >"$T/cfg/odi.pvid"
stop_daemon
vlan_daemon ymodVlanRulesChanged
has 'snmpTrapOID.0 = OID: YMOD-MIB::ymodVlanRulesChanged' "$T/traps"
has 'YMOD-MIB::ymodEventRulesOld.0 = STRING: PON 91 (in an earlier boot)' "$T/traps"
has 'YMOD-MIB::ymodEventRulesNew.0 = STRING: C-VID 81 -> PON 92' "$T/traps"
has '^YMOD-MIB::ymodGponVlanOltVid.0 = INTEGER: 92$' "$T/vlan"
has '^YMOD-MIB::ymodGponVlanChanges.0 = Counter32: 1$' "$T/vlan"
lacks 'ymodGponVlanFault' "$T/vlan"
# pvid, pinned to 91: the OLT gives 92
for a in "set vlan.mode pvid" "set vlan.vid 91"; do
	# shellcheck disable=SC2086 # $a is the words of one odi command
	ODI_CONFIG_DIR="$T/cfg" ODI_RUN_DIR="$T/run" ODI_FAKE_ROOT="$T/root" \
		"$ODI" $a >"$T/cmd" 2>&1 || { bad "odi $a failed"; cat "$T/cmd" >&2; }
done
stop_daemon
cp "$T/run/pending.toml" "$T/cfg/odi.toml"
rm -rf "${T:?}/run"
mkdir "$T/run"
vlan_daemon ymodEventVidFrom
has 'snmpTrapOID.0 = OID: YMOD-MIB::ymodVlanVid' "$T/traps"
has 'YMOD-MIB::ymodEventVlan.0 = INTEGER: mismatch(2)' "$T/traps"
has 'YMOD-MIB::ymodEventVidFrom.0 = INTEGER: 0' "$T/traps"
has '^YMOD-MIB::ymodGponVlanFault.0 = INTEGER: mismatch(2)$' "$T/vlan"
has '^YMOD-MIB::ymodGponVlanOltVid.0 = INTEGER: 92$' "$T/vlan"
lacks 'Wrong Type\|Bad\|bad' "$T/traps"

if [ "$fails" != 0 ]; then
	echo "--- daemon" >&2
	cat "$T/daemon" >&2
fi
# SNMP_KEEP=<dir> keeps what the tools printed
[ -n "${SNMP_KEEP:-}" ] && cp "$T/walk" "$T/bulk" "$T/get" "$T/set" "$T/wrong" "$T/traps" "$SNMP_KEEP/"
echo "snmp-interop: $n checks, $fails failed"
[ "$fails" = 0 ]
