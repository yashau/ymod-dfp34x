#!/bin/sh
# CLI tests: odi built with the fake backend (odi-host), on temp dirs.
# usage: sh tests/cli.sh ./odi-host
set -u

ODI=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
T=$(mktemp -d "${TMPDIR:-.}/odi-cli.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
export ODI_CONFIG_DIR="$T/cfg" ODI_RUN_DIR="$T/run" ODI_FAKE_LOG="$T/log" ODI_NO_TIMER=1
export ODI_BAKED_KEYS="$T/baked_keys"
mkdir -p "$T/cfg"
fails=0 n=0

ok() { n=$((n + 1)); }
bad() { n=$((n + 1)); fails=$((fails + 1)); echo "FAIL: $*" >&2; }
# run <expected rc> <args...>: output in $T/out
run() {
	want=$1; shift
	"$ODI" "$@" >"$T/out" 2>&1 </dev/null
	rc=$?
	if [ "$rc" = "$want" ]; then ok; else bad "odi $* -> rc $rc, want $want"; cat "$T/out" >&2; fi
}
# has/lacks on a file that is not there fail: a missing file proves nothing
has() { if [ ! -e "$2" ]; then bad "no file $2 (has $1)"; elif grep -q -- "$1" "$2"; then ok; else bad "$2 lacks: $1"; cat "$2" >&2; fi; }
lacks() { if [ ! -e "$2" ]; then bad "no file $2 (lacks $1)"; elif grep -q -- "$1" "$2"; then bad "$2 has: $1"; cat "$2" >&2; else ok; fi; }
exists() { if [ -e "$1" ]; then ok; else bad "missing $1"; fi; }
absent() { if [ -e "$1" ]; then bad "should not exist: $1"; else ok; fi; }
# What odi init leaves for this boot: the reboot-class keys it booted
# with (odi.toml's, or the defaults when there is none), in booted.toml.
booted() { mkdir -p "$T/run"; if [ -f "$T/cfg/odi.toml" ]; then cp "$T/cfg/odi.toml" "$T/run/booted.toml"; else : >"$T/run/booted.toml"; fi; }
booted

# -- the usage text: every command, from main.c's command table
run 2
has '^  odi config keys \[--markdown\] ' "$T/out"
has '^  odi daemon \[--foreground\] \[--passes <n>\] ' "$T/out"
has '^  odi --version ' "$T/out"
has '^  odi flash get|set|all ' "$T/out"
has '^  odi clock save ' "$T/out"
run 2 no-such-command
has '^usage:$' "$T/out"

# -- config keys --markdown (docs/odi-reference.md): every key and command
run 0 config keys --markdown
cp "$T/out" "$T/ref.md"
"$ODI" config keys 2>&1 | awk '/^[^ ]/ { print $1 }' > "$T/keys"
while read -r k; do has "^| \`$k\` | " "$T/ref.md"; done < "$T/keys"
has '^odi version  ' "$T/ref.md"
has '^odi flash get|set|all ' "$T/ref.md"
has '^odi system firmware install --manifest ' "$T/ref.md"
# shellcheck disable=SC2016 # literal backticks: markdown code spans
has '| `ssh.port` | integer | 1 to 65535 | `22` | reboot + confirm | dropbear port |' "$T/ref.md"
# shellcheck disable=SC2016 # literal backticks
has '| `omci.sw_version` | list | 2 items of up to 14 bytes | ' "$T/ref.md"
has '(secret) |$' "$T/ref.md"
# the monitoring tables link docs/monitoring.md, right under their heading
for t in snmp:snmp metrics:prometheus-metrics log:syslog ntp:time; do
	if awk -v t="### [${t%%:*}]" -v a="(monitoring.md#${t#*:})." \
		'$0 == t { getline; getline; found = index($0, a) > 0 } END { exit !found }' "$T/ref.md"; then
		ok
	else
		bad "odi-reference: [${t%%:*}] does not link monitoring.md#${t#*:}"
	fi
done
run 2 config keys --html

# -- set / diff / apply: omci keys take effect at the next boot
run 0 set identity.gpon_sn ABCD12345678
has 'pending; reboot' "$T/out"
run 1 set identity.gpon_sn bad
run 1 set no.such.key 1
has 'unknown key' "$T/out"
# a value is taken literally, a leading - too; -- may come first
run 0 set snmp.rx_power_low -15
has 'snmp.rx_power_low = "-15"' "$T/out"
run 0 set snmp.rx_power_low -- -16
has 'snmp.rx_power_low = "-16"' "$T/out"
run 0 set -- snmp.rx_power_low -17
has 'snmp.rx_power_low = "-17"' "$T/out"
run 0 set snmp.trap_receivers -- 192.0.2.1 192.0.2.2
has 'snmp.trap_receivers = \["192.0.2.1", "192.0.2.2"\]' "$T/out"
run 0 unset -- snmp.rx_power_low
run 0 unset snmp.trap_receivers
run 0 config diff
has 'identity.gpon_sn *"" -> "ABCD12345678"' "$T/out"
: >"$T/log"
run 0 config apply
has 'takes effect at the next boot' "$T/out"
has 'startup config written; reboot to use it' "$T/out"
lacks 'omci_restart' "$T/log"
absent "$T/run/pending.toml"
has 'gpon_sn = "ABCD12345678"' "$T/run/applied.toml"
run 0 show status
has '^reboot      needed for: identity.gpon_sn $' "$T/out"
run 0 config apply
has 'nothing to apply' "$T/out"

# -- save writes the startup config once (that apply wrote it)
has 'gpon_sn = "ABCD12345678"' "$T/cfg/odi.toml"
run 0 config save
has 'already up to date' "$T/out"

# -- a reboot-class apply writes only its own keys to odi.toml: a live
# change applied but not saved stays unsaved
run 0 set pon.cdr_reset false
run 0 config apply
run 0 set omci.fake_ok 0
run 0 config apply
has 'fake_ok = 0' "$T/cfg/odi.toml"
lacks 'cdr_reset' "$T/cfg/odi.toml"
has 'cdr_reset = false' "$T/run/applied.toml"
run 0 config diff startup
has 'pon.cdr_reset *true -> false  \[live\]' "$T/out"
has '^reboot      needed for: identity.gpon_sn omci.fake_ok $' "$T/out"
# a reboot key put back to what runs leaves the reboot list
run 0 unset omci.fake_ok
run 0 config apply
lacks 'fake_ok' "$T/cfg/odi.toml"
run 0 show status
has '^reboot      needed for: identity.gpon_sn $' "$T/out"
run 0 unset pon.cdr_reset
run 0 config apply
run 0 config save
has 'already up to date' "$T/out"

# -- live keys: storm control and max frame, no confirm needed
: >"$T/log"
run 0 set switch.storm_control.broadcast 500
run 0 set switch.max_frame 2000
run 0 config apply
has 'storm control set (2 meters)' "$T/out"
has 'max frame 2000' "$T/out"
has 'set 12729 len 64' "$T/log"
has 'set 12127 len 656' "$T/log"
lacks 'omci_restart' "$T/log"
run 0 config save
has 'saved to' "$T/out"
has 'broadcast = 500' "$T/cfg/odi.toml"

# -- a plain apply with a failing step: the steps that worked are rolled
# back, as under --confirm; applied.toml and the hardware stay as they were
# and the pending config is kept (storm control fails: the switch refuses
# the new rate's meter; max frame, after it, worked)
cp "$T/run/applied.toml" "$T/applied.before"
run 0 set switch.storm_control.broadcast 600
run 0 set switch.storm_control.multicast 700
run 0 set switch.max_frame 1600
: >"$T/log"
FAKE_METER_FAIL=600 run 1 config apply
has 'rtk_rate_shareMeter_set' "$T/out"
has 'max frame 1600: the PON profile and the one lan, port 1 and cpu share' "$T/out"
has '1 step failed; rolling back' "$T/out"
has '^rolling back 3 keys$' "$T/out"
has 'max frame 2000: the PON profile and the one lan, port 1 and cpu share' "$T/out"
has 'storm control set (2 meters)' "$T/out"
lacks 'failed too' "$T/out"
has 'the pending config is kept' "$T/out"
if cmp -s "$T/run/applied.toml" "$T/applied.before"; then ok; else bad "applied.toml changed"; fi
exists "$T/run/pending.toml"
run 0 unset switch.storm_control.multicast
run 0 set switch.storm_control.broadcast 500
run 0 set switch.max_frame 2000
run 0 config apply
has 'no changes' "$T/out"

# -- MAC table: the learning limit is RG's (the 12-byte
# softwareSourceAddrLearningLimit_set: limit, drop, port 0) and needs
# --confirm; odi leaves the switch's own learning, ageing and flush to RG
: >"$T/log"
run 0 set switch.learning_limit 64
run 1 config apply
has 'switch.learning_limit' "$T/out"
: >"$T/log"
run 0 config apply --confirm 5m
has 'learning limit 64 on lan, then drop' "$T/out"
has 'set 13239 len 12' "$T/log"
lacks 'set 1082[0-9] len 516' "$T/log"
run 0 config confirm
run 0 unset switch.learning_limit
: >"$T/log"
run 0 config apply --confirm 5m
has 'learning limit off on lan' "$T/out"
has 'set 13239 len 12' "$T/log"
lacks 'set 1082[0-9] len 516' "$T/log"
run 0 config confirm
for k in switch.aging switch.learning_limit_action switch.flush_on_link_down; do
	run 1 set "$k" 1
done

# -- host port force: live, needs --confirm; back to auto puts back the
# force odi init found (P_HOSTFORCE), not "not forced"
run 0 show status
has 'host port   not forced$' "$T/out"
run 0 set host.speed 100
run 1 config apply
has 'apply them with --confirm' "$T/out"
: >"$T/log"
run 0 config apply --confirm 5m
has 'host port forced: 100 Mb/s full duplex' "$T/out"
has 'set 11445 len 260' "$T/log"
has 'set 11446 len 260' "$T/log"
run 0 config confirm
FAKE_FORCED=1 run 0 show status
has 'host port   forced 1000 Mb/s full duplex, pause tx on rx on, link down$' "$T/out"
run 0 unset host.speed
# what a 2IY3 running yMod read with host.* auto: forced, 1000 full, link up
echo '1 2 1 0 1 0 0 0 0 0 0 0' >"$T/run/host-force"
: >"$T/log"
run 0 config apply --confirm 5m
has 'host port auto: as the host SerDes mode sets it (forced)' "$T/out"
has 'set 11445 len 260' "$T/log"
has 'set 11446 len 260' "$T/log"
run 0 config confirm

# -- management needs --confirm; confirm keeps it
run 0 set management.address 10.0.2.1/24
run 1 config apply
has 'apply them with --confirm' "$T/out"
has 'management.address' "$T/out"
run 1 config apply --confirm 5
has 'between 30s and 24h' "$T/out"
: >"$T/log"
run 0 config apply --confirm 5m
has 'mgmt 10.0.2.1/24 vlan 0$' "$T/log"
has 'state=armed' "$T/run/confirm"
absent "$T/cfg/odi.confirm"
run 0 show status
has 'confirm     armed' "$T/out"
run 0 set management.vlan 5
run 1 config apply --confirm 5m
has 'waiting for confirmation' "$T/out"
run 1 config save
has 'confirm it first' "$T/out"
run 0 config confirm
absent "$T/run/confirm"
absent "$T/run/rollback.toml"
run 1 config confirm
run 0 unset management.vlan
# a reserved VLAN is refused before anything is applied
run 0 set management.vlan 4001
: >"$T/log"
run 1 config apply --confirm 5m
has "management.vlan 4001 is reserved (the CPU VLAN): no model takes 4000-4002, 4005, 4009 or 4012-4017$" "$T/out"
lacks 'mgmt ' "$T/log"
run 0 unset management.vlan

# -- rollback restores the previous applied config through the backends
run 0 set management.address 10.0.3.1/24
run 0 set switch.storm_control.broadcast 700
run 0 config apply --confirm 2m
: >"$T/log"
run 0 config rollback
has 'rolling back 2 keys' "$T/out"
has 'mgmt 10.0.2.1/24' "$T/log"
has 'set 12729 len 64' "$T/log"
has 'address = "10.0.2.1/24"' "$T/run/applied.toml"
has 'broadcast = 500' "$T/run/applied.toml"
absent "$T/run/confirm"
run 1 config rollback

# -- a failing backend under --confirm rolls back at once
FAKE_MGMT_FAIL=1 "$ODI" set management.address 10.0.4.1/24 >/dev/null
FAKE_MGMT_FAIL=1 run 1 config apply --confirm 5m
has 'rolling back' "$T/out"
has 'address = "10.0.2.1/24"' "$T/run/applied.toml"
absent "$T/run/confirm"
run 0 unset management.address
run 0 config apply --confirm 1m
run 0 config confirm

# -- a step failing after others worked: the rollback undoes those too
run 0 set management.address 10.0.4.1/24
run 0 unset identity.gpon_sn
: >"$T/log"
run 1 config apply --confirm 5m
has 'omci_app: identity.gpon_sn is not set' "$T/out"
has 'rolling back 2 keys' "$T/out"
has 'mgmt 10.0.4.1/24' "$T/log"
has 'mgmt 192.168.1.1/24' "$T/log"
lacks 'omci_restart' "$T/log"
has 'gpon_sn = "ABCD12345678"' "$T/run/applied.toml"
absent "$T/run/confirm"
run 0 unset management.address
run 0 set identity.gpon_sn ABCD12345678
run 0 config apply
has 'no changes' "$T/out"

# -- a next-boot change under --confirm: a rollback takes it off the
# reboot list and leaves what waited before
run 0 set vlan.mode pvid
run 0 set vlan.vid 66
run 0 config apply --confirm 5m
run 0 show status
has '^reboot      needed for: identity.gpon_sn vlan.mode vlan.vid $' "$T/out"
has 'mode = "pvid"' "$T/cfg/odi.toml"
run 0 config rollback
has 'startup config restored' "$T/out"
lacks 'mode = "pvid"' "$T/cfg/odi.toml"
run 0 show status
has '^reboot      needed for: identity.gpon_sn $' "$T/out"

# -- extra addresses: aliases br0:0..3, only under --confirm, rolled back
run 1 set management.extra_addresses 10.0.9.0/24
run 1 set management.extra_addresses 10.0.9.2/24 10.0.9.3/24 10.0.9.4/24 10.0.9.5/24 10.0.9.6/24
run 0 set management.extra_addresses 10.0.9.2/24 172.16.0.2/16
run 1 config apply
has 'management.extra_addresses' "$T/out"
: >"$T/log"
run 0 config apply --confirm 5m
has 'alias br0:0 10.0.9.2/24' "$T/log"
has 'alias br0:1 172.16.0.2/16' "$T/log"
has 'extra address 172.16.0.2/16 on br0:1' "$T/out"
run 0 config confirm
run 0 set management.extra_addresses 10.0.9.3/24
: >"$T/log"
run 0 config apply --confirm 5m
order=$(grep '^alias' "$T/log" | tr '\n' ,)
if [ "$order" = "alias br0:0 del,alias br0:1 del,alias br0:0 10.0.9.3/24," ]; then ok; else bad "extra addresses: $order"; fi
: >"$T/log"
run 0 config rollback
has 'alias br0:1 172.16.0.2/16' "$T/log"
FAKE_ALIAS_FAIL=1 "$ODI" set management.extra_addresses 10.0.9.7/24 >/dev/null
FAKE_ALIAS_FAIL=1 run 1 config apply --confirm 5m
has 'rolling back' "$T/out"
has '"10.0.9.2/24", "172.16.0.2/16"' "$T/run/applied.toml"
run 0 unset management.extra_addresses
run 0 config apply --confirm 1m
run 0 config confirm
lacks 'extra_addresses' "$T/run/applied.toml"

# -- MAC: both keys together, only under --confirm
cp "$T/cfg/odi.toml" "$T/startup.before"
run 0 set identity.mac 02:11:22:33:44:55
run 1 config apply --confirm 5m
has 'change together' "$T/out"
run 0 set identity.mac_key 0123456789abcdef
run 1 config apply
has 'apply them with --confirm' "$T/out"
has 'identity.mac$' "$T/out"
has 'identity.mac_key' "$T/out"
run 0 config apply --confirm 5m
has 'startup config written; reboot' "$T/out"
has 'mac = "02:11:22:33:44:55"' "$T/cfg/odi.toml"
has 'mac=1' "$T/cfg/odi.confirm"
exists "$T/cfg/odi.toml.prev"
run 0 show status
has 'reboot      needed for: identity.gpon_sn identity.mac identity.mac_key ' "$T/out"

# reboot: RAM is gone, the flash marker turns into a trial
rm -rf "${T:?}/run"
run 0 config boot
has 'trial boot' "$T/out"
has 'state=trial' "$T/cfg/odi.confirm"
# omci_app up: no action; then it stops (mac_check fail): rollback on the 3rd check
FAKE_OMCI=1 run 0 config tick
FAKE_OMCI=0 run 0 config tick
FAKE_OMCI=0 run 0 config tick
lacks 'rolling back' "$T/out"
: >"$T/log"
FAKE_OMCI=0 run 0 config tick
has 'mac_check fail' "$T/out"
has 'startup config restored' "$T/out"
has '^reboot' "$T/log"
if cmp -s "$T/cfg/odi.toml" "$T/startup.before"; then ok; else bad "startup not restored"; fi
absent "$T/cfg/odi.confirm"
absent "$T/cfg/odi.toml.prev"

# MAC change confirmed in the trial boot stays
rm -rf "${T:?}/run"
run 0 set identity.mac 02:11:22:33:44:55
run 0 set identity.mac_key 0123456789abcdef
run 0 config apply --confirm 5m
rm -rf "${T:?}/run"
run 0 config boot
run 0 config confirm
absent "$T/cfg/odi.confirm"
has 'mac = "02:11:22:33:44:55"' "$T/cfg/odi.toml"
# leaving host.sds_mode = auto (the default) can cut off the host link:
# only with --confirm <time>, so the old mode comes back unless confirmed
run 0 set host.sds_mode sgmii-mac
run 1 config apply
has 'apply them with --confirm' "$T/out"
has '^  host.sds_mode$' "$T/out"
# a trial nobody confirmed, power-cycled: old startup at the next boot
run 0 set host.sds_mode 1000base-x
run 0 config apply --confirm 5m
cp "$T/cfg/odi.toml.prev" "$T/prev"
rm -rf "${T:?}/run"; run 0 config boot
rm -rf "${T:?}/run"; run 0 config boot
has 'startup config restored' "$T/out"
if cmp -s "$T/cfg/odi.toml" "$T/prev"; then ok; else bad "startup not restored after 2nd boot"; fi
# the boot goes on with the restored file (no reboot); a restore that
# fails is exit 1 (odi.toml.prev a directory)
run 0 set host.sds_mode 1000base-x
run 0 config apply --confirm 5m
rm -rf "${T:?}/run"; run 0 config boot
rm "$T/cfg/odi.toml.prev" && mkdir "$T/cfg/odi.toml.prev"
: >"$T/log"
rm -rf "${T:?}/run"; run 1 config boot
has '^odi: restoring .*odi.toml: ' "$T/out"
lacks '^reboot' "$T/log"
rmdir "$T/cfg/odi.toml.prev"
cp "$T/prev" "$T/cfg/odi.toml"

# -- unknown keys survive
printf '\n[future]\nknob = "x"\n' >>"$T/cfg/odi.toml"
rm -rf "${T:?}/run"
run 0 set pon.cdr_reset false
run 0 config apply
run 0 config save
has '^knob = "x"' "$T/cfg/odi.toml"
run 0 config show
has '# future.knob = "x"' "$T/out"
printf 'bad = 1.5\n' >"$T/run/pending.toml"
run 1 config diff
has 'pending.toml:1: floats are not supported' "$T/out"
rm "$T/run/pending.toml"

# -- secrets are masked unless asked for
run 0 set identity.ploam_password s3cret
run 0 config show
has 'ploam_password = (set, hidden)' "$T/out"
run 0 config show --reveal
has 'ploam_password = "s3cret"' "$T/out"
run 0 config apply
run 0 show omci
has ' -p \*\*\* ' "$T/out"
lacks 's3cret' "$T/out"

# -- ssh keys: baked ones first, then the config's
printf '# baked\n\nssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIBakedBakedBakedBaked baked\n' >"$T/baked_keys"
run 0 set ssh.authorized_keys 'ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIConfigConfigConfig cfg'
run 0 config apply --confirm 1m
# the count has the baked keys too (a comment or blank line is no key)
has '2 authorized keys written (1 baked, 1 from ssh.authorized_keys)' "$T/out"
run 0 config confirm
has 'baked$' "$T/run/authorized_keys"
has 'cfg$' "$T/run/authorized_keys"
# every baked key, however many (60 are over 4 KiB), and whole; the last line
# may lack its newline
keyset() { # keyset <config key's comment>: the baked keys and that one, applied
	run 0 set ssh.authorized_keys "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIConfigConfigConfig $1"
	run 0 config apply --confirm 1m
	cp "$T/out" "$T/keys.out"
	run 0 config confirm
	{ cat "$T/want.baked"; echo "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIConfigConfigConfig $1"; } >"$T/want.keys"
	if cmp -s "$T/want.keys" "$T/run/authorized_keys"; then ok; else
		bad "authorized_keys ($1) are not the baked keys and the config's: $(wc -c <"$T/run/authorized_keys") bytes, want $(wc -c <"$T/want.keys")"
	fi
}
i=0
while [ $i -lt 60 ]; do
	i=$((i + 1))
	echo "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIBakedBakedBakedBakedBakedBakedBakedBaked user$i"
done >"$T/want.baked"
cp "$T/want.baked" "$T/baked_keys"
keyset many
has '61 authorized keys written (60 baked, 1 from ssh.authorized_keys)' "$T/keys.out"
printf %s "$(cat "$T/want.baked")" >"$T/baked_keys"
keyset nonewline
has '61 authorized keys written (60 baked, 1 from ssh.authorized_keys)' "$T/keys.out"
# baked keys that cannot be read (a directory: EISDIR) fail the apply, and the
# keys in use stay
cp "$T/run/authorized_keys" "$T/keys.before"
rm "$T/baked_keys"; mkdir "$T/baked_keys"
run 0 set ssh.authorized_keys 'ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIConfigConfigConfig unread'
run 1 config apply --confirm 1m
has 'baked_keys: Is a directory; the authorized keys stay as they were' "$T/out"
if cmp -s "$T/keys.before" "$T/run/authorized_keys"; then ok; else bad "authorized_keys changed though the baked keys cannot be read"; fi
rmdir "$T/baked_keys"
# no baked file: the config's keys alone
: >"$T/want.baked"
keyset nobaked
has '1 authorized key written (0 baked, 1 from ssh.authorized_keys)' "$T/keys.out"

# -- system.hostname: one DNS label, live
for h in -edge edge- 'ed ge' edge.lan ''; do
	run 1 set system.hostname "$h"
done
run 1 set system.hostname 1234567890123456789012345678901234567890123456789012345678901234
: >"$T/log"
run 0 set system.hostname Edge-1
run 0 config apply
has '^  host name Edge-1$' "$T/out"
has '^write /proc/sys/kernel/hostname Edge-1$' "$T/log"
run 0 unset system.hostname
run 0 config apply
has '^  host name ymod$' "$T/out"

# -- show and probe are read-only
: >"$T/log"
run 0 show
run 0 show pon
# verified calls (rtdrv.c) carry no tag
has '^pon         O5 operation$' "$T/out"
has '^alarms      SD$' "$T/out" # the fake raises SD
has '^pon link    signal yes, sync yes (pon mode 1)$' "$T/out"
run 0 show optics
has 'rx power      -20.00 dBm  (raw [0-9a-f]*)$' "$T/out"
has '^optics-part   DFP-34X-2C2$' "$T/out"
has '^part          (/proc/lan_sds/dump_eeprom not readable: ' "$T/out"
# vendor and part: the host's A0 page as /proc/lan_sds/dump_eeprom prints
# it (the layout a stick printed; the bytes made up); the optics' own (the
# driver's transceiver) apart
mkdir -p "$T/root/proc/lan_sds"
eeprom() { # <rows to drop, as offsets: 0x20 ...>
	python3 -I -c '
import os, sys
m = bytearray(512)
m[0:2] = b"\x03\x04"
m[20:36] = bytes.fromhex(os.environ["EE_VENDOR"]) if "EE_VENDOR" in os.environ else b"ODI".ljust(16)
m[40:56] = bytes.fromhex(os.environ["EE_PART"]) if "EE_PART" in os.environ else b"DFP-34X-2IY3".ljust(16)
m[68:84] = b"SN0123456789".ljust(16)
m[0x160:0x162] = b"\x12\x34"                 # A2h, as DDM would
assert len(m) == 512, "a field is not 16 bytes"
drop = [int(a, 0) for a in sys.argv[1:]]
print("EEPROM:")
print("      " + " ".join("%02x" % c for c in range(16)))
print()
for o in range(0, 512, 16):
    if o not in drop:
        print("%04x  %s " % (o, " ".join("%02x" % b for b in m[o:o + 16])))
' "$@" >"$T/root/proc/lan_sds/dump_eeprom"
}
export ODI_FAKE_ROOT="$T/root"
eeprom
run 0 show optics
has '^vendor        ODI$' "$T/out"
has '^part          DFP-34X-2IY3$' "$T/out"
has '^optics-vendor VENDOR NAME$' "$T/out"
has '^optics-part   DFP-34X-2C2$' "$T/out"
# a field padded with NULs (and a space after them), as a DFP-34X-2C2 pads
# its part number; each field judged on its own: a control or non-ASCII
# byte, or a character after a NUL, makes that field alone unreadable
# (made-up names: EXAMPLE CO, XP-100; hex of 16 bytes)
good_v=4558414d504c4520434f202020202020   # "EXAMPLE CO" + spaces
good_p=58502d3130300000000000000000  # "XP-100" + NULs ...
good_p=${good_p}0020                 # ... and a space
EE_VENDOR=$good_v EE_PART=$good_p eeprom
run 0 show optics
has '^vendor        EXAMPLE CO$' "$T/out"
has '^part          XP-100$' "$T/out"
for v in 4558414d504c4507434f202020202020 4558414d504c45ff434f202020202020; do
	EE_VENDOR=$v EE_PART=$good_p eeprom # a BEL, then a 0xff in the vendor
	run 0 show optics
	has '^vendor        (/proc/lan_sds/dump_eeprom: not ASCII text)$' "$T/out"
	has '^part          XP-100$' "$T/out"
done
EE_VENDOR=$good_v EE_PART=58502d00313030000000000000000020 eeprom # "XP-" NUL "100"
run 0 show optics
has '^vendor        EXAMPLE CO$' "$T/out"
has '^part          (/proc/lan_sds/dump_eeprom: not ASCII text)$' "$T/out"
FAKE_TRCV_BAD=1 "$ODI" show optics >"$T/out" 2>&1
has '^optics-vendor (not ASCII text)' "$T/out"
has '^optics-part   DFP-34X-2C2$' "$T/out"
# A2h's rows only: not the page; a row of the part number missing
eeprom 0x00 0x10 0x20 0x30 0x40 0x50 0x60 0x70 0x80 0x90 0xa0 0xb0 0xc0 0xd0 0xe0 0xf0
run 0 show optics
has '^part          (/proc/lan_sds/dump_eeprom: format not recognised)$' "$T/out"
eeprom 0x30
run 0 show optics
has '^vendor        (/proc/lan_sds/dump_eeprom: format not recognised)$' "$T/out"
# a word that is not a byte (three digits, a non-hex digit) ends its row:
# row 0010 from its first byte (not one of the fields) on missing
for w in 000 0g; do
	eeprom
	sed -i "s/^0010  00 /0010  $w /" "$T/root/proc/lan_sds/dump_eeprom"
	grep -q "^0010  $w 00 " "$T/root/proc/lan_sds/dump_eeprom" || bad "no $w in row 0010"
	run 0 show optics
	has '^vendor        (/proc/lan_sds/dump_eeprom: format not recognised)$' "$T/out"
done
printf 'garbage\n' >"$T/root/proc/lan_sds/dump_eeprom"
run 0 show optics
has '^part          (/proc/lan_sds/dump_eeprom: format not recognised)$' "$T/out"
: >"$T/root/proc/lan_sds/dump_eeprom"
run 0 show optics
has '^part          (/proc/lan_sds/dump_eeprom empty)$' "$T/out"
unset ODI_FAKE_ROOT
run 0 show identity
run 0 show status
has "mac table   RG learning limit on lan none$" "$T/out"
# this fake has no banks (tests/banks.sh has)
has '^banks       (/proc/mtd has no k0, r0, k1 and r1 partitions)$' "$T/out"
FAKE_L2_LIMIT=64 "$ODI" show status >"$T/out" 2>&1
has 'RG learning limit on lan 64, then drop' "$T/out"
run 0 show counters lan
# only counters the chip has (stock librtk's RTL9602C table)
lacks 'RT_ERR' "$T/out"
lacks 'unverified' "$T/out"
has '^etherStatsCRCAlignErrors ' "$T/out"
has '^etherStatsRxOversizePkts ' "$T/out"
run 0 show counters --all
lacks 'RT_ERR' "$T/out"
lacks '^dot3StatsFcsErrors' "$T/out"
# the GPON MAC: reading its counters clears them, so what something else
# counts from is read only with --clear
: >"$T/log"
run 0 show counters gpon
has '^GPON counters since the last read, which cleared them  \[unverified\]$' "$T/out"
has '^active      serial number requests *17$' "$T/out"
has '^active      ranging requests *18$' "$T/out"
has '^ds-phy      not read: the BER check and' "$T/out"
has '^ds-omci     OMCI bytes *22$' "$T/out"
has '^us-eth      none kept: per flow with --all$' "$T/out"
has '^us-omci     OMCI sent *1507352$' "$T/out"
lacks 'flow' "$T/log"
has 'get opt 12545 0/0' "$T/log"
has 'get opt 12545 12/0' "$T/log"
lacks 'get opt 12545 1/0' "$T/log"
lacks 'get opt 12549' "$T/log"
: >"$T/log"
run 0 show counters gpon ds-plm
has '^ds-plm      PLOAMs received *1114130$' "$T/out"
lacks '^ds-bw' "$T/out"
if [ "$(grep -c 'get opt 125' "$T/log")" = 1 ]; then ok; else bad "ds-plm read other counters"; fi
: >"$T/log"
run 1 show counters gpon ds-phy
has '^odi: ds-phy: reading clears these counts.*--clear reads them anyway$' "$T/out"
lacks 'get opt 125' "$T/log"
run 0 show counters gpon ds-phy --clear
has '^ds-phy      FEC corrected bits *1114130$' "$T/out"
has '^ds-phy      superframe LOS *0$' "$T/out"
has 'get opt 12545 1/0' "$T/log"
: >"$T/log"
run 0 show counters gpon --all
has '^us flow 1   frames *4001$' "$T/out"
has '^us flow 127 frames *4127$' "$T/out"
has '^t-cont 0    idle bytes *4294967298$' "$T/out"
has '^t-cont 8    idle bytes *4294967306$' "$T/out"
has '^ds flow 2   frames forwarded *4002$' "$T/out"
has '^GEM blocks and bytes per flow not read: ' "$T/out"
lacks 'get opt 12549 [0-9]*/[02]$' "$T/log"
lacks 'get opt 12545 1/0' "$T/log"
run 0 show counters gpon --all --clear
has '^us flow 1   GEM blocks *3001$' "$T/out"
has '^us flow 1   GEM bytes *8589934597$' "$T/out"
has '^ds flow 1   GEM bytes *2001$' "$T/out"
has '^ds-phy      BIP error bits ' "$T/out"
lacks 'not read' "$T/out"
FAKE_GPON_FAIL=12545 run 1 show counters gpon
has '^active      (RT_ERR 0x1003)$' "$T/out"
FAKE_GPON_FAIL=12549 run 1 show counters gpon us-eth --all
has '^us flow 1   frames: (RT_ERR 0x1003)$' "$T/out"
FAKE_GPON_FAIL=12547 run 1 show counters gpon us-eth --all
has '^t-cont 8    (RT_ERR 0x1003)$' "$T/out"
FAKE_GPON_FAIL=12524 run 1 show counters gpon us-eth --all
has '^us flows    (RT_ERR 0x1003)$' "$T/out"
FAKE_GPON_FAIL=12523 run 1 show counters gpon us-eth --all
has '^ds flows    (RT_ERR 0x1003)$' "$T/out"
run 2 show counters gpon ds-phy us-phy
run 2 show counters gpon lan
run 2 show counters lan gpon
: >"$T/log"
run 0 show pon
has '^ds fec      on  \[unverified\]$' "$T/out"
has '^us fec      off  ' "$T/out"
has '^rdi         not sent  ' "$T/out"
has '^eqd         156264 bits, 125.6 us  ' "$T/out"
has '^ber check   every 1000 ms  ' "$T/out"
has '^rogue sd    3 too long, 4 mismatch  ' "$T/out"
has '^us flow 1   gem port 1001 ETH, t-cont 8, queue 8/0 strict, cir 16 pir 1048568 kbit/s  \[unverified\]$' "$T/out"
has '^us flow 127 gem port 1127 OMCI, t-cont 0, queue (RT_ERR 0x1)  ' "$T/out"
has '^ds flow 1   gem port 1001 ETH, aes  ' "$T/out"
has '^ds flow 2   gem port 1002 ETH, multicast  ' "$T/out"
has '^recovery ' "$T/out"
lacks 'get opt 125' "$T/log"
FAKE_GPON_WFQ=1 run 0 show pon
has 'queue 8/1 wfq weight 7, cir 16' "$T/out"
FAKE_GPON_IDLE=1 run 0 show pon
has '^eqd         none (not ranged)  ' "$T/out"
lacks ' flow ' "$T/out"
for k in '12536 ds fec' '12557 us fec' '12531 rdi' '12556 ber check' '12559 rogue sd' '12524 us flows' '12523 ds flows'; do
	FAKE_GPON_FAIL=${k%% *} run 0 show pon
	has "^${k#* } *(RT_ERR 0x1003)\$" "$T/out"
done
FAKE_GPON_FAIL=11319 run 0 show pon
has 'queue 8/0 (RT_ERR 0x1003)  ' "$T/out"
FAKE_REG_FAIL=1 run 0 show pon
has '^eqd         (Input/output error)$' "$T/out"
run 0 show status
lacks '^eqd' "$T/out"
run 0 probe
has 'value state=5' "$T/out"
has 'pvid=1' "$T/out"
has 'shared meters=16 (@0xb4) learning max=2048 (@0x160)' "$T/out"
has 'value aging=3000 (@0x38, 0.1 s)' "$T/out"
has 'rtk_l2_portLimitLearningCnt_get(port 0)  get opt 10828 len 516: ok' "$T/out"
has 'diag l2-table get link-down-flush state' "$T/out"
has 'rtk_rg_softwareSourceAddrLearningLimit_get(port 0)  get opt 13275 len 12: ok' "$T/out"
has 'value limit=-1 (@0x0, -1 none) action=2 (@0x4, 2 drop)' "$T/out"
has 'single layout (crc), crc little-endian' "$T/out"
has 'rtk_rg_initParam_get()  get opt 13218 len 156: ok' "$T/out"
has 'rtk_rg_intfInfo_find(index 0 @0x188)  get opt 13235 len 396: ok' "$T/out"
# the diag commands that read the same on yMod
has '^    diag  diag rg get init$' "$T/out"
has '^    diag  diag rg get intf entry 0$' "$T/out"
has '^    diag  diag debug get version (the chip ID @0x0 only)$' "$T/out"
# the 2IY3's diag has no mac-force command: the registers the calls read
has '^    diag  diag register get 0x1b4 (state = word != 0; 2C3: diag port get mac-force port 0, Force)$' "$T/out"
has '^    diag  diag register get 0x180 (speed bits 1:0, duplex 2, fiber 3, link 4, rxfc 5, txfc 6, nway 7; 2C3: diag port get mac-force port 0)$' "$T/out"
has 'rtk_rg_portBasedCVlanId_get(port 3)  get opt 13301 len 8: ok' "$T/out"
has 'rtk_rg_aclFilterAndQos_find(index 0 @0x1a0)  get opt 13251 len 424: ok' "$T/out"
has '^bridge capture ' "$T/out"
has '^vlan 66 member=9 ' "$T/out"
has '^rg-storm 1 valid=1 port=3 type=3 meter=30$' "$T/out"
# each storm meter's bucket beside its rate and mode, as diag meter get
# entry prints it (fake: RG's init bucket 0x3fff)
has '^    value meter 13 bucket=16383 (@0x2c)$' "$T/out"
# the meter's unit (its mode) and bucket beside RG's rate (fake: packet
# mode, RG's init bucket 0x3fff)
has '^rg-meter 30 rate=2000 pps ifg=1 bucket=16383$' "$T/out"
FAKE_METER_BITS=1 "$ODI" probe >"$T/out" 2>&1
has '^rg-meter 30 rate=2000 kbps ifg=1 bucket=16383$' "$T/out"
FAKE_METER_MODE_FAIL=1 "$ODI" probe >"$T/out" 2>&1
has '^rg-meter 30 rate=2000 (unit ?) ifg=1 bucket=16383$' "$T/out"
run 0 probe
# RG decoded as odi init sets it (the fake answers stock's values)
has '^    value igmp_snooping=1 mac_based_tag=1 wan_gpon_mode=1 ivl_multicast=0 (@0x0)$' "$T/out"
has '^    value fwd_vlan cpu=4001 cpu_svlan=4002 proto_block=4000 bind_internet=4005 bind_other=4012 ' "$T/out"
has '^    value index=0 as a LAN interface (@0x24..): ip_version=2 mac=00:e0:4c:86:70:01 ip=192.168.1.1 mask=255.255.255.0$' "$T/out"
has '^    value ports=0x19 untagged=0x9 vlan=4009 pri_enable=0 pri=-1 mtu=1500 ivl=0$' "$T/out"
# the walk asks for index 1 next and stops at its error
has 'rtk_rg_intfInfo_find(index 1 @0x188)  get opt 13235 len 396: RT_ERR' "$T/out"
lacks 'index 2 @0x188' "$T/out"
run 0 probe -v
lacks '^set' "$T/log"
run 0 show counters pon --clear
has 'set 11821 len 376' "$T/log"
run 2 show nonsense
run 0 config keys
has 'identity.mac' "$T/out"

# -- no odi.toml (the boot ran on the defaults): a reboot-class apply
# writes one with only its keys, and a rollback takes it away again
mv "$T/cfg/odi.toml" "$T/odi.toml.kept"
run 0 set omci.fake_ok 0
run 0 config apply --confirm 1m
has 'fake_ok = 0' "$T/cfg/odi.toml"
lacks 'gpon_sn' "$T/cfg/odi.toml"
absent "$T/cfg/odi.toml.prev"
run 0 config rollback
has 'startup config restored' "$T/out"
absent "$T/cfg/odi.toml"
mv "$T/odi.toml.kept" "$T/cfg/odi.toml"

# -- nv: bank writes refused
ln -s "$ODI" "$T/nv"
"$T/nv" setenv sw_commit 1 >"$T/out" 2>&1
if [ $? = 1 ]; then ok; else bad "nv setenv sw_commit not refused"; fi
has 'managed by odi' "$T/out"
"$T/nv" setenv sw_tryactive 1 >/dev/null 2>&1
if [ $? = 1 ]; then ok; else bad "nv setenv sw_tryactive not refused"; fi

# a path that does not fit is refused, never cut short (it would name
# another file)
long=$T/$(printf '%0130d' 0)
ODI_RUN_DIR=$long run 2 show
has 'path too long' "$T/out"

# -- shorthand (src/cli.c, docs/odi-cli.md): an abbreviated command does
# exactly what the whole one does, same output and exit code, each run
# from the same state. tests/unit_cli.c covers every word and key; these
# run the real binary end to end. Both runs must print the same bytes,
# so time is held still: the wall clock by FAKE_CLOCK_FIXED, and no state
# that odi shows against the monotonic clock (seconds left, ago, next in)
# is there for them to print.
# same '<abbreviated words> = <whole words>' (words without spaces)
same() {
	abbr=${1% = *} whole=${1#* = }
	rm -rf "$T/snap" && mkdir "$T/snap" && cp -a "$T/cfg" "$T/snap/cfg"
	[ ! -d "$T/run" ] || cp -a "$T/run" "$T/snap/run"
	[ ! -f "$T/log" ] || cp "$T/log" "$T/snap/log"
	# shellcheck disable=SC2086 # word lists: split on purpose
	FAKE_CLOCK_FIXED=1797408000 "$ODI" $abbr >"$T/same.a" 2>&1 </dev/null
	ra=$?
	rm -rf "${T:?}/cfg" "${T:?}/run" "${T:?}/log"
	cp -a "$T/snap/cfg" "$T/cfg"
	[ ! -d "$T/snap/run" ] || cp -a "$T/snap/run" "$T/run"
	[ ! -f "$T/snap/log" ] || cp "$T/snap/log" "$T/log"
	# shellcheck disable=SC2086
	FAKE_CLOCK_FIXED=1797408000 "$ODI" $whole >"$T/same.w" 2>&1 </dev/null
	rw=$?
	if [ "$ra" = "$rw" ] && cmp -s "$T/same.a" "$T/same.w"; then
		ok
	else
		bad "odi $abbr (rc $ra) is not odi $whole (rc $rw)"
		diff "$T/same.a" "$T/same.w" | head -10 >&2
	fi
}
absent "$T/run/confirm"      # confirm: "N s left"
absent "$T/run/time"         # show time: last sync "ago", "next in"
absent "$T/run/pon-recovery" # show pon: "for N s", "next in"
while IFS= read -r pair; do
	case $pair in '' | '#'*) continue ;; esac
	same "$pair"
done <<'EOF'
sh = show
sh st = show status
sh sy = show system
sh i = show identity
sh p = show pon
sh op = show optics
sh om = show omci
sh ti = show time
sh dn = show dns
sh co = show counters
sh co l = show counters lan
sh co p --a = show counters pon --all
sh co --al lan = show counters --all lan
sh co g = show counters gpon
sh co g us-g --al = show counters gpon us-gem --all
l = log
l -n 5 = log -n 5
se vl.mo pv = set vlan.mode pvid
se vlan.m p = set vlan.mode pvid
se vl.vi 100 = set vlan.vid 100
se v.p 5 = set vlan.priority 5
se omci.olt h = set omci.olt_mode huawei
se o.olt_m z = set omci.olt_mode zte
se o.log b = set omci.log both
se o.log_m 255 = set omci.log_mask 255
se ho.sp 100 = set host.speed 100
se ho.sp 10 = set host.speed 10
se ho.du h = set host.duplex half
se host.f of = set host.flow_control off
se sn.en t = set snmp.enable true
se snmp.rx -15 = set snmp.rx_power_low -15
se -- snmp.rx -- -16 = set -- snmp.rx_power_low -- -16
se sys.safe 2 = set system.safe_mode.boots 2
se sw.st.unit k = set switch.storm_control.unit kbps
se sw.st.b 500 = set switch.storm_control.broadcast 500
se l.le w = set log.level warning
se me.e f = set metrics.enable false
se ntp.se 192.0.2.1 = set ntp.servers 192.0.2.1
se identity.gpon_sn ABCD12345678 = set identity.gpon_sn ABCD12345678
un vl.mo = unset vlan.mode
un sys.safe = unset system.safe_mode.boots
c d = config diff
c d st = config diff startup
c d a = config diff applied
c sh = config show
c sh p --r = config show pending --reveal
c sh ap --al = config show applied --all
c sh st = config show startup
c k = config keys
c a = config apply
c sa = config save
c co = config confirm
i = import
p = probe
p -v = probe -v
v = version
--v = --version
--vers = --version
sy f st = system firmware status
sy sa = system safe-mode
# errors: the same as the whole word gives
sh nosuch = show nosuch
se no.such 1 = set no.such 1
se vl.vid x = set vlan.vid x
se ho.sp 1000 = set host.speed 1000
# words left as typed: values, free-form words, the flash shim
se identity.loid a = set identity.loid a
flash get GPON_SN = flash get GPON_SN
EOF

# an ambiguous word, or one that must be typed in full: exit 2, nothing done
cp "$T/cfg/odi.toml" "$T/odi.toml.before" 2>/dev/null || : >"$T/odi.toml.before"
run 2 s
has '^odi: ambiguous "s": set, show, system$' "$T/out"
lacks 'usage:' "$T/out"
run 2 c s
has '^odi: ambiguous "s": save, show$' "$T/out"
run 2 c r
has '^odi: no abbreviation for rollback: type it in full, not "r"$' "$T/out"
run 2 con rollb
has 'no abbreviation for rollback' "$T/out"
run 2 sy f i --commit
has 'no abbreviation for install' "$T/out"
run 2 sy f install --com
has 'no abbreviation for --commit' "$T/out"
run 2 sy r f
has 'no abbreviation for restore' "$T/out"
run 2 sy sa o
has 'no abbreviation for off' "$T/out"
run 2 sh co --cl
has 'no abbreviation for --clear' "$T/out"
# the image's own commands are hidden: no prefix names them, so these
# are unknown commands (usage), and in full they are taken
run 2 da
has '^usage:' "$T/out"
lacks 'daemon:' "$T/out"
run 2 ss
has '^usage:' "$T/out"
run 2 fl get x
has '^usage:' "$T/out"
run 0 clock save
run 2 se host.speed 1
has '^odi: ambiguous "1": 10, 100, 1000$' "$T/out"
run 2 se s.p 1
has '^odi: ambiguous key "s.p": snmp.port, ssh.port$' "$T/out"
run 2 se m.e f
has '^odi: ambiguous key "m.e": management.extra_addresses, metrics.enable$' "$T/out"
run 2 se vlan 1
has '^odi: ambiguous key "vlan": vlan.mode, vlan.priority, vlan.vid$' "$T/out"
run 2 un s
has 'ambiguous key "s": ' "$T/out"
if cmp -s "$T/odi.toml.before" "$T/cfg/odi.toml" 2>/dev/null || [ ! -f "$T/cfg/odi.toml" ]; then ok; else bad "a refused abbreviation changed odi.toml"; fi

# -- odi __complete: the format, from the binary; it reads and writes
# nothing (no config or run directory is made)
if ODI_CONFIG_DIR="$T/none/cfg" ODI_RUN_DIR="$T/none/run" "$ODI" __complete sh co '' >"$T/out" 2>&1 </dev/null; then
	ok
else
	bad "__complete exit code"
fi
absent "$T/none"
printf 'gpon\tGPON MAC counters since the last read\nlan\tthe LAN port only\npon\tthe PON port only\n--all\tevery counter, zeros too\n--clear\tzero them after showing\n' >"$T/want"
if cmp -s "$T/out" "$T/want"; then ok; else bad "__complete sh co ''"; diff "$T/out" "$T/want" >&2; fi
"$ODI" __complete set vlan.m >"$T/out" 2>&1
has '^vlan\.mode	' "$T/out"
"$ODI" __complete set omci.cu >"$T/out" 2>&1
has '^omci\.custom\.	4 keys$' "$T/out"
"$ODI" __complete set vlan.mode '' >"$T/out" 2>&1
has '^auto	the default$' "$T/out"
has '^pvid$' "$T/out"
"$ODI" __complete >"$T/out" 2>&1
has '^show	' "$T/out"
has '^config	' "$T/out"
lacks '__complete' "$T/out"
# hidden: the commands only the image runs; descriptions are plain
for w in init daemon sshd clock flash; do lacks "^$w" "$T/out"; done
lacks '[()]' "$T/out"
"$ODI" __complete s >"$T/out" 2>&1
lacks sshd "$T/out"
"$ODI" __complete config '' >"$T/out" 2>&1
lacks '^boot' "$T/out"
lacks '^tick' "$T/out"
"$ODI" __complete s '' >"$T/out" 2>&1
if [ ! -s "$T/out" ]; then ok; else bad "__complete after an ambiguous word printed"; cat "$T/out" >&2; fi
# odd words are data, never run: quotes, $(), ;, a newline
"$ODI" __complete set "\$(touch $T/pwned)" "';touch $T/pwned" "$(printf 'a\nb')" >"$T/out" 2>&1
absent "$T/pwned"

echo "cli: $n checks, $fails failed"
[ "$fails" = 0 ]
