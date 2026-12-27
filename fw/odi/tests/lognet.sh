#!/bin/sh
# odi daemon's logging, DNS and NTP against fake servers on 127.0.0.1
# (tests/fakenet.py), with odi-host on a fake root whose clock starts in
# 1970, as the stick's does.
# usage: sh tests/lognet.sh ./odi-host
set -u

ODI=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d "${TMPDIR:-.}/odi-lognet.XXXXXX") || exit 1
R=$T/root
export ODI_CONFIG_DIR="$T/cfg" ODI_RUN_DIR="$T/run" ODI_FAKE_LOG="$T/log" ODI_NO_TIMER=1
export ODI_FAKE_ROOT="$R" ODI_DAEMON_TICK_MS=100
fails=0 n=0 dpid='' npid=''

cleanup() {
	[ -n "$dpid" ] && kill "$dpid" 2>/dev/null
	[ -n "$npid" ] && kill "$npid" 2>/dev/null
	wait 2>/dev/null
	rm -rf "$T"
}
trap cleanup EXIT
trap "exit 1" HUP INT PIPE TERM # dash runs no EXIT trap for a signal

ok() { n=$((n + 1)); }
bad() { n=$((n + 1)); fails=$((fails + 1)); echo "FAIL: $*" >&2; }
run() {
	want=$1; shift
	timeout 30 "$ODI" "$@" >"$T/out" 2>&1 </dev/null
	rc=$?
	if [ "$rc" = "$want" ]; then ok; else bad "odi $* -> rc $rc, want $want"; cat "$T/out" >&2; fi
}
# has/lacks on a file that is not there fail: a missing file proves nothing
has() { if [ ! -e "$2" ]; then bad "no file $2 (has $1)"; elif grep -q -- "$1" "$2"; then ok; else bad "$2 lacks: $1"; cat "$2" >&2; fi; }
hasE() { if grep -Eq -- "$1" "$2"; then ok; else bad "$2 lacks /$1/"; cat "$2" >&2; fi; }
lacks() { if [ ! -e "$2" ]; then bad "no file $2 (lacks $1)"; elif grep -q -- "$1" "$2"; then bad "$2 has: $1"; cat "$2" >&2; else ok; fi; }
count() { # <n> <pattern> <file>
	c=$(grep -c -- "$2" "$3")
	if [ "$c" = "$1" ]; then ok; else bad "$3: $c lines with $2, want $1"; fi
}
# wait_for <pattern> <file>: up to 15 s
wait_for() {
	i=0
	while ! grep -q -- "$1" "$2" 2>/dev/null; do
		i=$((i + 1))
		if [ $i -gt 150 ]; then bad "timed out waiting for $1 in $2"; return 1; fi
		sleep 0.1
	done
	ok
}
# send a datagram to the daemon's /dev/log
devlog() {
	python3 -I -c 'import socket,sys; s=socket.socket(socket.AF_UNIX,socket.SOCK_DGRAM); s.sendto(sys.argv[2].encode(),sys.argv[1])' "$T/run/dev-log" "$1"
}
# wait_n <n> <pattern> <file>: n lines with it, up to 15 s
wait_n() {
	i=0
	while [ "$(grep -c -- "$2" "$3")" -lt "$1" ]; do
		i=$((i + 1))
		if [ $i -gt 150 ]; then bad "timed out waiting for $1 lines with $2 in $3"; return 1; fi
		sleep 0.1
	done
	ok
}
# apply: config apply, and the daemon has read it (it then writes
# resolv.conf, changed or not)
apply() {
	rm -f "$T/run/resolv.conf"
	run 0 config apply
	i=0
	while [ ! -e "$T/run/resolv.conf" ]; do
		i=$((i + 1))
		if [ $i -gt 150 ]; then bad "the daemon did not read the applied config"; return 1; fi
		sleep 0.1
	done
	ok
}
start_daemon() {
	"$ODI" daemon --foreground >"$T/dout" 2>&1 </dev/null &
	dpid=$!
	wait_for 'odi daemon: started' "$T/dout"
}
stop_daemon() {
	kill "$dpid"
	wait "$dpid" 2>/dev/null
	dpid=''
}
# late <read> <send>: from now on fakenet reads an NTP request and sends the
# reply so many seconds late
late() { echo "$1 $2" >"$T/net/late.tmp" && mv "$T/net/late.tmp" "$T/net/ntp-late"; }
uptime_s() { cut -d. -f1 /proc/uptime; }
# ahead <us>: the stick's clock is that far ahead, its last sync is 30 min
# ago, and what the next daemon logs starts at $mark
ahead() {
	up=$(uptime_s)
	sed -i "s/^span_mono=.*/span_mono=$((up - 1800))/; s/^span_us=.*/span_us=0/" "$T/run/time"
	echo "$1" >"$R/fake/clock"
	: >"$T/log"
	mark=$(wc -l <"$S")
}
# synced <us>: the first sync after ahead <us>. Its offset and delay go to
# $off and $delay, in us. A packet held up on one way moves the offset by
# half of that time and is all in the delay: so the offset is the true one
# within delay/2, however late odi or fakenet run. 3 us: the timestamps are
# cut to whole us.
synced() {
	i=0 line=
	while :; do
		line=$(tail -n +$((mark + 1)) "$S" | grep -m 1 'offset="[-+][0-9.]*" delay="[0-9.]*"') && break
		i=$((i + 1))
		# a reply over 2 s late is no reply: odi asks again after 16 s
		if [ $i -gt 400 ]; then bad "no sync logged with the clock $1 us ahead"; off=0 delay=0; return 1; fi
		sleep 0.1
	done
	# seconds with 6 decimals: without the point, us
	off=$(echo "$line" | sed 's/.* offset="+*\(-*\)\([0-9]*\)\.\([0-9]*\)".*/\1 \2\3/' | awk '{ print $1 == "-" ? -$2 : $1 + 0 }')
	delay=$(echo "$line" | sed 's/.* delay="\([0-9]*\)\.\([0-9]*\)".*/\1\2/' | awk '{ print $1 + 0 }')
	err=$((off + $1))
	if [ ${err#-} -le $((delay / 2 + 3)) ]; then ok
	else bad "clock $1 us ahead: offset $off us is $err us wrong, with a delay of $delay us"; fi
}
# span_ok <s>: 30 min, and what has passed since ahead
span_ok() {
	if [ "$1" -ge 1799 ] && [ "$1" -le $(($(uptime_s) - up + 1801)) ]; then ok; else bad "a span of $1 s"; fi
}
# the stick's clock at boot: 1970 plus 100 s of uptime
boot_clock() { echo $((100000000 - $(date +%s) * 1000000)) >"$R/fake/clock"; }

command -v python3 >/dev/null || { echo "lognet: python3 is needed" >&2; exit 1; }
mkdir -p "$R/fake" "$T/cfg" "$T/run"
python3 -I "$HERE/fakenet.py" --dir "$T/net" --name time.test=127.0.0.1 \
	--name logs.test=127.0.0.1 --name traps.test=127.0.0.1 >"$T/net.out" 2>&1 &
npid=$!
i=0
while [ ! -s "$T/net/ports" ] && [ $i -lt 200 ]; do i=$((i + 1)); sleep 0.1; done
port() { sed -n "s/^$1=//p" "$T/net/ports"; }
# LOGNET_LATE="<read> <send>": the whole run with late NTP replies
# shellcheck disable=SC2086 # two arguments
[ -z "${LOGNET_LATE:-}" ] || late $LOGNET_LATE
P_ntp=$(port ntp) P_kod=$(port kod) P_silent=$(port silent) P_dns=$(port dns)
P_syslog=$(port syslog) P_trap=$(port trap) P_free=$(port free)
: "${P_ntp:?fakenet did not start}"

# -- the first boot: kernel lines from before the daemon, a KoD server
boot_clock
printf '<3>[    1.500000] eth0: link down\n<6>odi init: done, 0 failures\n' >"$T/run/proc-kmsg"
cat >"$T/cfg/odi.toml" <<EOF
[identity]
gpon_sn = "ABCD12345678"

[management]
dns = ["127.0.0.1:$P_dns", "192.0.2.53"]

[ntp]
servers = ["127.0.0.1:$P_kod", "time.test:$P_ntp"]

[log]
targets = ["logs.test:$P_syslog"]
hostname = "stick1"
EOF
run 0 show time
has 'not synced: no RTC and no saved time' "$T/out"
began=$(date +%s)
start_daemon
wait_for 'first sync' "$T/net/syslog.log"
S=$T/net/syslog.log
# what came before the sync: nil timestamp, uptime, the kernel's level
has '<3>1 - stick1 kernel - - \[timeQuality tzKnown="1" isSynced="0"\]\[meta sysUpTime="150"\] eth0: link down' "$S"
has '<30>1 - stick1 odi - - \[timeQuality tzKnown="1" isSynced="0"\]\[meta sysUpTime="[0-9]*"\] odi init: done' "$S"
has "<30>1 - stick1 odi $dpid - \\[timeQuality.*odi daemon: started" "$S"
# the sync itself, stamped
hasE "^<29>1 20[0-9]{2}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}\\.[0-9]{6}Z stick1 odi $dpid ntp \\[ntp@1187710599 server=\"time.test:$P_ntp\" addr=\"127.0.0.1\" offset=\"\\+[0-9.]+\" delay=\"[0-9.]+\" stratum=\"2\" action=\"step\" rate=\"0.0\"( delayIs=\"upperBound\")?\\] first sync: clock stepped by" "$S"
has 'clock step 17' "$T/log"
has "kod " "$T/net/ntp.log"
run 0 show time
has 'state       synced' "$T/out"
has "server      time.test:$P_ntp (127.0.0.1)" "$T/out"
hasE 'offset      \+[0-9]+\.[0-9]{6} s, stepped' "$T/out"
has 'last sync   20' "$T/out"
has 'rate        0.0 ppm' "$T/out"
has 'next        in ' "$T/out"
# the clock is real now: odi.clock was saved (once a day at most)
now=$(date +%s) # and the synced clock is less than 1 s off
saved=$(cat "$T/cfg/odi.clock" 2>/dev/null || echo 0)
if [ "$saved" -ge $((began - 1)) ] && [ "$saved" -le $((now + 1)) ]; then ok; else bad "odi.clock $saved, not in $began to $now"; fi
# local syslog and omci_app, after the sync: real timestamps
devlog '<30>Dec 16 10:00:00 dropbear[42]: Exit (root)'
wait_for 'dropbear 42' "$S"
hasE '^<30>1 20[0-9-]{8}T[0-9:]{8}\.[0-9]{6}Z stick1 dropbear 42 - - Exit \(root\)$' "$S"
printf 'omci says hi\n' >"$T/run/omci-out"
wait_for 'omci says hi' "$S"
hasE '^<30>1 20[^ ]+Z stick1 omci_app 1234 - - omci says hi$' "$S"
# its line for an ANI-G threshold crossed: the first in odi's words, with
# the readings; the others counted, at the latest when the daemon stops
L='Send alarm notify fail: Anig, 0x8001'
printf '%s\n' "$L" "$L" "$L" 'omci says bye' >"$T/run/omci-out"
wait_for 'omci says bye' "$S"
hasE '^<30>1 20[^ ]+Z stick1 omci_app 1234 - - Rx power, Tx power or laser bias crossed an ANI-G threshold; not sent to the OLT .*; odi last read Rx -[0-9.]+ dBm, Tx [0-9.]+ dBm, bias [0-9.]+ mA$' "$S"
count 1 'ANI-G threshold' "$S"
count 0 'Send alarm notify fail' "$S"
# a PON state change: an event with structured data
echo 2 >"$R/fake/pon_state"
wait_for 'O5 operation -> O2 standby' "$S"
hasE "^<29>1 20[^ ]+Z stick1 odi $dpid gpon \[gpon@1187710599 state=\"O2\" prev=\"O5\"\] PON state O5 operation -> O2 standby\$" "$S"
echo 5 >"$R/fake/pon_state"
wait_for 'O2 standby -> O5 operation' "$S"
# DNS: random IDs and source ports; resolv.conf has the port-53 resolver
has 'time.test ' "$T/net/dns.log"
has 'logs.test ' "$T/net/dns.log"
ids=$(awk '{print $2}' "$T/net/dns.log" | sort -u | wc -l)
qs=$(wc -l <"$T/net/dns.log")
ports=$(awk '{print $3}' "$T/net/dns.log" | sort -u | wc -l)
if [ "$ids" = "$qs" ] && [ "$ports" = "$qs" ] && [ "$qs" -ge 2 ]; then ok; else
	bad "DNS queries $qs, distinct IDs $ids, distinct ports $ports"; cat "$T/net/dns.log" >&2; fi
has 'nameserver 192.0.2.53' "$T/run/resolv.conf"
lacks '127.0.0.1' "$T/run/resolv.conf"
# the ring: odi log
run 0 log
has '\[    1.500\] kern.err kernel: eth0: link down' "$T/out"
hasE '^20[0-9-]{8} [0-9:]{8} daemon.info dropbear\[42\]: Exit \(root\)$' "$T/out"
has "daemon.debug odi\\[$dpid\\]: 127.0.0.1:$P_kod: kiss-o'-death RATE" "$T/out"
has 'daemon.info omci_app\[1234\]: omci says hi' "$T/out"
lacks "kiss-o'-death" "$S"  # debug is below log.level
run 0 log -n 1
count 1 '' "$T/out"
run 2 log -n
run 0 show dns time.test
has "resolvers   127.0.0.1:$P_dns" "$T/out"
has 'time.test   127.0.0.1' "$T/out"
run 1 show dns nx.test
has 'nx.test: no such name' "$T/out"

# -- live changes: format, level, ring size
run 0 set log.format rfc3164
apply
has 'odi daemon picks up the change' "$T/out"
devlog '<30>dropbear[43]: second'
wait_for 'dropbear\[43\]: second' "$S"
hasE '^<30>[A-Z][a-z]{2} [ 0-9][0-9] [0-9:]{8} stick1 dropbear\[43\]: second$' "$S"
run 0 set log.level err
apply
devlog '<30>x[1]: info-line'
devlog '<27>x[2]: err-line'
wait_for 'err-line' "$S"
lacks 'info-line' "$S"
run 0 set log.ring_kb 4
apply
if [ "$(wc -c <"$T/run/log")" = 4128 ]; then ok; else bad "ring not resized"; fi
run 0 log
has 'x\[2\]: err-line' "$T/out"
has 'log ring is now 4 KiB' "$T/out"
run 0 set log.ring_kb 5
run 1 config apply
has 'power of two' "$T/out"
run 1 set log.targets 'bad host'
run 0 unset log.ring_kb
run 0 unset log.level
run 0 unset log.format
# log.hostname empty: system.hostname (default "ymod"), never the GPON
# serial
run 0 unset log.hostname
apply
devlog '<30>x[3]: default-host'
wait_for 'default-host' "$S"
hasE '^<30>1 20[^ ]+Z ymod x 3 - - default-host$' "$S"
lacks 'ABCD12345678' "$S"
run 0 set system.hostname edge-1
apply
devlog '<30>x[3]: named-host'
wait_for 'named-host' "$S"
hasE '^<30>1 20[^ ]+Z edge-1 x 3 - - named-host$' "$S"
run 0 unset system.hostname
apply
# a target added by config apply gets only new lines, not the ring
run 0 set log.targets "logs.test:$P_syslog" "127.0.0.1:$P_syslog"
apply
devlog '<30>x[4]: two-targets'
wait_n 2 'two-targets' "$S"
count 2 'two-targets' "$S"
count 1 'eth0: link down' "$S"
count 1 'default-host' "$S"
run 0 set log.targets "logs.test:$P_syslog"
apply
stop_daemon
has 'odi daemon: stopped' "$T/dout"
run 0 log
hasE 'omci_app\[1234\]: ANI-G threshold crossings: 2 more read from omci_app in the last [0-9]+s; they may be older$' "$T/out"
if [ -e "$T/run/dev-log" ]; then bad "dev-log left behind"; else ok; fi
# LOGNET_SAVE=<file>: keep what the syslog server got (to run a real
# RFC 5424 parser over it)
[ -z "${LOGNET_SAVE:-}" ] || cp "$S" "$LOGNET_SAVE"

# -- a restarted daemon: the ring is kept, nothing is sent twice, and the
# clock (synced) is slewed from now on
before=$(wc -l <"$S")
: >"$T/log"
rm "$T/run/proc-kmsg" # read; /proc/kmsg hands out each line once
start_daemon
wait_for 'clock slew' "$T/log"
lacks 'clock step' "$T/log"
wait_n 2 'odi daemon: started' "$S" # after what was in the ring before it
count 1 'eth0: link down' "$S"
run 0 log
has 'odi daemon: started' "$T/out"
count 2 'odi daemon: started' "$T/out"
stop_daemon
# the rate: 0.36 s ahead 30 min after the last sync is 200 ppm, and the
# span measured outlives the daemon
ahead 360000
start_daemon
synced 360000
run 0 show time
stop_daemon
span=$(sed -n 's/^rate_s=//p' "$T/run/time")
span_ok "$span"
# the rate is that offset over that span, in ppb; the log and `show time`
# have it in ppm
rate=$((off * 1000 / span))
has "clock rate $rate\$" "$T/log"
ppm=$(sed -n 's/^rate        \(.*\) ppm.*/\1/p' "$T/out")
if awk "BEGIN { d = $rate / 1000 - (${ppm:-9999}); exit !(d <= 0.0501 && d >= -0.0501) }"; then ok
else bad "show time: rate $ppm ppm, set to $rate ppb"; fi
case $line in *" rate=\"$ppm\""*) ok ;; *) bad "logged rate is not $ppm: $line" ;; esac
# 5 s in 30 min is no clock's drift: refused, and the log says so
ahead 5000000
start_daemon
synced 5000000
wait_for "time.test:$P_ntp: $(echo "$line" | sed 's/.* offset="\([^"]*\)".*/\1/') s off after [0-9]* s is no clock's drift: rate kept" "$S"
span_ok "$(sed -n "s/.* s off after \([0-9]*\) s is no clock's drift.*/\1/p" "$S" | tail -n 1)"
lacks 'clock rate' "$T/log"
stop_daemon
# started again: nothing applied twice
: >"$T/log"
start_daemon
wait_for 'clock s' "$T/log"
sleep 0.5
lacks 'clock rate' "$T/log"
stop_daemon
if [ "$(wc -l <"$S")" -gt "$before" ]; then ok; else bad "nothing sent after the restart"; fi
# with the default ntp.step_ms, a clock 0.3 s ahead is slewed, not stepped
# back: the log's times stay in order. Also with the request read late, and
# with the reply sent late.
for how in "0 0" "0.2 0" "0 0.2"; do
	# shellcheck disable=SC2086 # two arguments
	[ "$how" = "0 0" ] || late $how
	ahead 300000
	start_daemon
	synced 300000
	has "clock slew $off\$" "$T/log"
	lacks 'clock step' "$T/log"
	stop_daemon
	[ "$how" = "0 0" ] || if [ "$delay" -ge 200000 ]; then ok; else bad "late $how: delay $delay us"; fi
done

# -- SNMP traps to a receiver named by host name: resolved, then sent; a
# name that does not resolve is logged once and gets nothing
rm -rf "${T:?}/run" && mkdir -p "$T/run"
cat >"$T/cfg/odi.toml" <<EOF
[management]
dns = ["127.0.0.1:$P_dns"]

[snmp]
enable = true
community = "c0mm"
listen = "127.0.0.1"
port = $P_free
trap_receivers = ["traps.test:$P_trap"]
EOF
start_daemon
# coldStart (snmpTrapOID 1.3.6.1.6.3.1.1.5.1), held until traps.test resolves
wait_for '06092b0601060301010501' "$T/net/trap.log"
count 1 '63306d6d' "$T/net/trap.log" # community c0mm, sent once
has 'traps.test ' "$T/net/dns.log"
# traps: <n> lines in trap.log, up to 15 s
traps() {
	i=0
	while [ "$(cat "$T/net/trap.log" 2>/dev/null | grep -c 63306d6d)" -lt "$1" ]; do
		i=$((i + 1))
		if [ $i -gt 150 ]; then bad "timed out waiting for $1 traps"; return 1; fi
		sleep 0.1
	done
	ok
}
# logged <n> <pattern>: n lines in odi log, up to 15 s; the agent logs an
# event in the same pass that sends its trap, before it does
logged() {
	i=0
	while timeout 30 "$ODI" log >"$T/out" 2>&1 </dev/null; [ "$(grep -c -- "$2" "$T/out")" -lt "$1" ]; do
		i=$((i + 1))
		if [ $i -gt 150 ]; then bad "timed out waiting for $1 log lines with $2"; return 1; fi
		sleep 0.1
	done
	ok
}
echo 2 >"$R/fake/pon_state" # gponDown
traps 2
run 0 log
lacks 'trapReceiver\|does not resolve' "$T/out"
echo 5 >"$R/fake/pon_state" # gponUp
traps 3
run 0 set snmp.trap_receivers "nx.test:$P_trap"
run 0 config apply
logged 1 'trap receiver nx.test does not resolve (no such name)'
rm -f "$T/net/trap.log"
echo 2 >"$R/fake/pon_state"
logged 2 'GPON down'
echo 5 >"$R/fake/pon_state"
logged 2 'GPON up'
sleep 0.5 # a datagram sent would be in by now
if [ -e "$T/net/trap.log" ]; then bad "a trap went to nx.test"; else ok; fi
run 0 log
count 1 'trap receiver nx.test does not resolve (no such name)' "$T/out"
stop_daemon

# -- a server that never answers; no resolver for a name
rm -rf "${T:?}/run" && mkdir -p "$T/run"
boot_clock
cat >"$T/cfg/odi.toml" <<EOF
[ntp]
servers = ["127.0.0.1:$P_silent"]
EOF
start_daemon
wait_for 'err=no reply' "$T/run/time"
run 0 show time
has 'not synced' "$T/out"
has 'error       no reply (1 failed round)' "$T/out"
hasE 'next        in (1[0-6]|[0-9]) s' "$T/out" # 16 s from the failure
stop_daemon
rm -rf "${T:?}/run" && mkdir -p "$T/run"
cat >"$T/cfg/odi.toml" <<EOF
[ntp]
servers = ["time.test:$P_ntp"]
EOF
start_daemon
wait_for 'err=cannot resolve' "$T/run/time"
run 0 show time
has 'cannot resolve: no DNS resolver' "$T/out"
stop_daemon
rm -f "$T/cfg/odi.toml"
run 0 show time
has 'ntp         off (ntp.servers is empty)' "$T/out"

echo "lognet: $n checks, $fails failed"
[ "$fails" = 0 ]
