#!/bin/sh
# Boot-path tests: odi init, odi daemon, the flash shim, odi import and
# odi system firmware, with odi-host (fake backend) on a fake root.
# usage: sh tests/boot.sh ./odi-host
set -u

ODI=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
T=$(mktemp -d "${TMPDIR:-.}/odi-boot.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
R=$T/root
export ODI_CONFIG_DIR="$T/cfg" ODI_RUN_DIR="$T/run" ODI_FAKE_LOG="$T/log" ODI_NO_TIMER=1
export ODI_BAKED_KEYS="$T/baked_keys" ODI_FAKE_ROOT="$R" ODI_DEVLOG="$T/devlog"
fails=0 n=0
# The model odi-host is built for (the Makefile sets them): RG or pf_rtk, and
# what its board does alone.
: "${MODEL_DEVICE:?run by make}"
rg() { [ "$MODEL_DATAPATH" = rg ]; }
# br0's port, the LAN port's device
LAN=${MODEL_LAN_DEV:?run by make}
is_2iy3() { [ "$MODEL_BOARD" = 2iy3 ]; }
if rg; then MODULE=/lib/modules/pf_rg.ko; else MODULE=/lib/modules/pf_rtk.ko; fi
# stock's laser tool; a test's copy of it is a script for sh
if is_2iy3; then
	LASER=/etc/scripts/rtkbosa.sh LASERARGS='' LASERRUN="/bin/sh /etc/scripts/rtkbosa.sh"
else
	LASERARGS="-c /var/config/rtl-3320-backup.bin"
	LASER=/bin/rtkbosa LASERRUN="/bin/rtkbosa $LASERARGS"
fi

ok() { n=$((n + 1)); }
bad() { n=$((n + 1)); fails=$((fails + 1)); echo "FAIL: $*" >&2; }
run() {
	want=$1; shift
	# each init here follows a boot that was healthy, unless a test counts
	# boots (safe mode): KEEP_BOOTS=1
	[ "$1" != init ] || [ -n "${KEEP_BOOTS:-}" ] || rm -f "$ODI_CONFIG_DIR/odi.boots"
	"$ODI" "$@" >"$T/out" 2>&1 </dev/null 9>&-
	rc=$?
	if [ "$rc" = "$want" ]; then ok; else bad "odi $* -> rc $rc, want $want"; cat "$T/out" >&2; fi
}
# has/lacks on a file that is not there fail: a missing file proves nothing
has() { if [ ! -e "$2" ]; then bad "no file $2 (has $1)"; elif grep -q -- "$1" "$2"; then ok; else bad "$2 lacks: $1"; cat "$2" >&2; fi; }
lacks() { if [ ! -e "$2" ]; then bad "no file $2 (lacks $1)"; elif grep -q -- "$1" "$2"; then bad "$2 has: $1"; cat "$2" >&2; else ok; fi; }
exists() { if [ -e "$1" ]; then ok; else bad "missing $1"; fi; }
absent() { if [ -e "$1" ]; then bad "should not exist: $1"; else ok; fi; }
# once_full <file>: its next write (util.c atomic_write) fails, the disk full
once_full() { ln -s /dev/full "$1.tmp"; }
same() { if cmp -s "$1" "$2"; then ok; else bad "$1 differs from $2"; fi; }
# reboot: RAM (the run directory) is gone, the log starts empty, the clock
# is back to where it starts (the host's, in these tests)
reboot() { rm -rf "${T:?}/run" "$R/fake/clock" "$R/proc/mounts"; : >"$T/log"; }

# The flash layout (sizes scaled down: 16 KiB kernels, 64 KiB rootfs).
mkdir -p "$R/proc" "$R/etc" "$R/dev" "$T/cfg"
# What stock's laser tools keep in the config partition: the calibration
# of this very stick, which nobody can make again. odi never writes or
# deletes any of it, whatever else it does there.
LASER_FILES="europa.data rtl8290b.data rtl-3320-backup.bin rtkbosa_k.bin rtkbosa_k_checksum rtkbosa_gpon_k.bin rtkbosa_epon_k.bin"
for f in $LASER_FILES; do
	head -c 600 /dev/urandom >"$T/cfg/$f"
	chmod 600 "$T/cfg/$f"
	touch -d '2025-06-20 12:00:00' "$T/cfg/$f"
done
# shellcheck disable=SC2086 # a list of names
laser_sum() { (cd "$T/cfg" && ls -li --time-style=full-iso $LASER_FILES && md5sum $LASER_FILES) 2>&1; }
laser_was=$(laser_sum)
laser_kept() { # <after what>
	if [ "$(laser_sum)" = "$laser_was" ]; then ok; else bad "the laser files changed: $1"; laser_sum >&2; fi
}
# the image's patched files (board.h): every model's, and the 2IY3's own
PATCHED="mib_Dot1RateLimiter.so libomci_mib.so omci_app mib_OnuRemoteDbg.so"
if is_2iy3; then PATCHED="$PATCHED mib_ExtVlanTagOperCfgData.so pf_rg.ko mib_hsq_default.so"; fi
mkdir -p "$R/lib/odi"
for f in $PATCHED; do echo patched >"$R/lib/odi/$f"; done
cat >"$R/proc/mtd" <<'EOF'
dev:    size   erasesize  name
mtd0: 00040000 00001000 "boot"
mtd1: 00000400 00001000 "env"
mtd3: 00100000 00001000 "config"
mtd4: 00004000 00001000 "k0"
mtd5: 00010000 00001000 "r0"
mtd6: 00004000 00001000 "k1"
mtd7: 00010000 00001000 "r1"
EOF
echo "console=ttyS0,57600 root=31:5 rootfstype=squashfs" >"$R/proc/cmdline"
echo "V2.0.0-odi" >"$R/etc/version"
printf 'mib v1\n' >"$R/etc/omci_mib.cfg"
printf 'opt v1\n' >"$R/etc/omci_custom_opt.conf"
head -c 16384 /dev/urandom >"$R/dev/mtd4"
head -c 16384 /dev/zero | tr '\0' '\377' >"$R/dev/mtd6"
head -c 65536 /dev/zero >"$R/dev/mtd5"
head -c 65536 /dev/zero >"$R/dev/mtd7"

# -- config partition does not mount: never formatted, defaults, SSH up
FAKE_MOUNT_FAIL=1 run 1 init
has 'mount /dev/mtdblock3 jffs2 on' "$T/log"
has 'NOT formatting it' "$T/out"
has 'no odi.toml: built-in defaults' "$T/out"
exists "$T/run/config-unmounted"
exists "$T/run/applied.toml"
has 'run /bin/dropbearkey -t ed25519 -f ' "$T/log"
has 'omci_app not started: identity.gpon_sn is not set' "$T/out"
has 'bridge br0 '"$LAN"' mac kernel' "$T/log"
has 'mgmt 192.168.1.1/24' "$T/log"
if rg; then
	has '^rg rtk_rg_lanInterface_add @0=00000002 @4=00e04c86 @8=70010000 @c=c0a80101 ' "$T/log"
else
	has 'switch ACL 2: LAN port, 00:e0:4c:86:70:01, to the CPU' "$T/out"
	has 'switch ACL 9: LAN port, ARP for 192.168.1.1, to the CPU' "$T/out"
fi
lacks 'flash_eraseall\|mkfs\|erase' "$T/log"
laser_kept 'a boot whose config partition does not mount'
run 0 set identity.gpon_sn ABCD12345678
run 1 config apply
has 'config partition is not mounted: reboot keys' "$T/out"
rm "$T/run/pending.toml"
run 1 config save
has 'config partition is not mounted' "$T/out"
absent "$T/cfg/odi.toml"

# -- the image's keys cannot be read (a directory: EISDIR): the boot fails and
# says so, and the config's keys still go in
reboot
mkdir "$T/baked_keys"
printf '[ssh]\nauthorized_keys = ["ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIConfigConfigConfig cfg"]\n' >"$T/cfg/odi.toml"
run 1 init
has 'CRIT: .*/baked_keys: Is a directory; keys of the image are missing' "$T/out"
has '1 authorized key written (0 baked, 1 from ssh.authorized_keys)' "$T/out"
has 'cfg$' "$T/run/authorized_keys"
rmdir "$T/baked_keys"
rm "$T/cfg/odi.toml"

# -- first boot after stock: the stock XML is imported into odi.toml
reboot
cat >"$T/cfg/lastgood_hs.xml" <<'EOF'
<Config_Information_File_8671>
<Dir Name="HW_MIB_TABLE">
	<Value Name="GPON_SN" Value="WXYZ00000001"/>
	<Value Name="ELAN_MAC_ADDR" Value="02aabbccdd01"/>
	<Value Name="MAC_KEY" Value="00112233445566778899aabbccddeeff"/>
	<Value Name="LAN_SDS_MODE" Value="1"/>
</Dir>
</Config_Information_File_8671>
EOF
cat >"$T/cfg/lastgood.xml" <<'EOF'
<Config_Information_File_8671>
<Dir Name="MIB_TABLE">
	<Value Name="GPON_PLOAM_PASSWD" Value="0a1b2c"/>
	<Value Name="LOID" Value="us&amp;r1"/>
	<Value Name="OMCI_OLT_MODE" Value="1"/>
	<Value Name="VLAN_CFG_TYPE" Value="1"/>
	<Value Name="VLAN_MANU_MODE" Value="1"/>
	<Value Name="VLAN_MANU_TAG_VID" Value="100"/>
	<Value Name="VLAN_MANU_TAG_PRI" Value="255"/>
</Dir>
</Config_Information_File_8671>
EOF
run 0 init
has 'imported 9 stock settings' "$T/out"
# 255 is stock's own "none", as runomci.sh passes it
has 'import: vlan.priority not imported (stock VLAN_MANU_TAG_PRI=255 is none)$' "$T/out"
has 'gpon_sn = "WXYZ00000001"' "$T/cfg/odi.toml"
has 'mac = "02:aa:bb:cc:dd:01"' "$T/cfg/odi.toml"
# stock omci_app reads GPON_PLOAM_PASSWD as hex: odi's 20 digits
has 'ploam_password = "0a1b2c00000000000000"' "$T/cfg/odi.toml"
has 'loid = "us&r1"' "$T/cfg/odi.toml"
has 'sds_mode = "auto"' "$T/cfg/odi.toml"
has 'olt_mode = "huawei"' "$T/cfg/odi.toml"
has 'mode = "pvid"' "$T/cfg/odi.toml"
absent "$T/run/config-unmounted"
# the host MAC as the first SerDes mode left it, for host.* auto (6:
# forced, 2500, link up; fake: full, pause on, nway on)
has '^1 5 1 0 1 1 1 1 0 0 0 0$' "$T/run/host-force"
# auto boots in 6, the short 2.5G try; the search goes on in odi daemon
has 'write /proc/lan_sds/lan_sds_cfg 6' "$T/log"
# the host name (system.hostname's default) right after the config, before
# the host SerDes and every later step (the debug image arms the watchdog
# earlier, before the config is read)
has '^write /proc/sys/kernel/hostname ymod$' "$T/log"
has '^  host name ymod$' "$T/out"
order=$(grep -n '^write /proc/sys/kernel/hostname \|^write /proc/lan_sds/lan_sds_cfg ' "$T/log" | cut -d' ' -f2 | tr '\n' ,)
if [ "$order" = "/proc/sys/kernel/hostname,/proc/lan_sds/lan_sds_cfg," ]; then ok; else bad "host name not before the SerDes: $order"; fi
# boa writes 0x021808 only with 1 (fiber mode)
lacks 'reg set 0xbb021808' "$T/log"
# the 2IY3 has sfp_app: 1 after the SerDes mode, and as stock's runlansds.sh after the
# laser tools and the kernel modules: the kernel's thread it starts is on
# the laser chip's bus too (the whole order is below)
order=$(grep 'write /proc/lan_sds/' "$T/log" | tr '\n' ,)
want="write /proc/lan_sds/lan_sds_cfg 6,"
if is_2iy3; then want="${want}write /proc/lan_sds/sfp_app 1,"; fi
if [ "$order" = "$want" ]; then ok; else bad "lan_sds writes: $order"; fi
if rg; then has 'write /proc/rg/proc_to_pipe 1' "$T/log"; else lacks '/proc/rg/' "$T/log"; fi
# the laser tools once, at this model's one point (the order is below)
if [ "$(grep -c '^run_tool ' "$T/log")" = 1 ] && [ "$(grep -c '^odi init: laser driver$' "$T/out")" = 1 ]; then ok; else bad "laser step not run once"; fi
# each a step of its own, so what hangs is logged under its own name
order=$(sed -n 's/^odi init: \(RG.*\|forwarding engine\|laser driver\|OMCI driver\|OMCI\|host EEPROM\|PON LED\)$/\1/p' "$T/out" | tr '\n' ,)
want="forwarding engine,OMCI driver,OMCI,laser driver,PON LED,"
if is_2iy3; then want="RG,laser driver,OMCI driver,host EEPROM,OMCI,PON LED,"; fi
if [ "$order" = "$want" ]; then ok; else bad "the steps around the laser driver: $order"; fi
has 'insmod /lib/modules/omcidrv.ko' "$T/log"
has "^insmod $MODULE\$" "$T/log"
has 'bridge br0 '"$LAN"' mac 02:aa:bb:cc:dd:01' "$T/log"
# the GPON driver starts its us-omci counts from what its memory held: cleared
# before omci_app sends
order=$(grep -E "^(insmod $MODULE\$|get opt 12545 12/|omci_restart )" "$T/log" | cut -d' ' -f1 | tr '\n' ,)
if [ "$order" = "insmod,get,omci_restart," ]; then ok; else bad "us-omci cleared: $order"; fi
cp "$T/out" "$T/init.out"
cp "$T/log" "$T/init.log"
run 0 show counters gpon us-omci
has '^us-omci     OMCI processed  *20$' "$T/out"
cp "$T/init.out" "$T/out"
cp "$T/init.log" "$T/log"
# br0's MAC on its port before it joins br0 (Linux 2.6.30's bridge receives
# unicast only for a port's own MAC)
has "$LAN's MAC 02:aa:bb:cc:dd:01 (br0's, so the bridge receives unicast to it)" "$T/out"
order=$(grep -E '^(setmac|bridge) ' "$T/log" | tr '\n' ,)
if [ "$order" = "setmac $LAN 02:aa:bb:cc:dd:01,bridge br0 $LAN mac 02:aa:bb:cc:dd:01," ]; then ok; else bad "port MAC order: $order"; fi
if rg; then
# RG, byte for byte as stock's Init_rg_api, Init_RG_ELan and
# RTK_RG_gatewayService_add build them (dp_rg.c), for the factory-default
# management address: word 0 0x70000000, VLANs 4001 4002 4000 4005 4012;
# a v4+v6 interface with br0's MAC, 192.168.1.1/24, ports 0x19 (port 0
# and the CPU port 3 untagged), VLAN 4009, priority -1, MTU 1500, index -1 in; DNS and NTP
rg_init='rg rtk_rg_initParam_set @0=70000000 @4=00000fa1 @8=00000fa2 @c=00000fa0 @10=00000fa5 @14=00000fac'
rg_lan='rg rtk_rg_lanInterface_add @0=00000002 @4=02aabbcc @8=dd010000 @c=c0a80101 @10=ffffff00 @28=00000019 @2c=00000009 @30=00000fa9 @38=ffffffff @3c=000005dc @48=ffffffff'
rg_dns='rg rtk_rg_gatewayServicePortRegister_add @0=00000001 @4=00350000 @8=00000001'
rg_ntp='rg rtk_rg_gatewayServicePortRegister_add @0=00000001 @4=007b0000 @8=00000001'
# Init_rg_api's control-packet ACLs that odi adds (dp_rg.c), each
# action QoS (3), weight 400: priority 7 (qos 0x80) or share meter 14
# (qos 0x20); ports 0x1 LAN, 0x4 PON, 0x8 CPU
a='rg rtk_rg_aclFilterAndQos_add'
q7='@154=00000003 @158=00000080 @160=00000007'
qm='@154=00000003 @158=00000020 @160=0e000000'
arp='@4=00000089 @c=00000190 @10=00000001 @34=00000806'
acl_me="$a $arp @68=000002aa @6c=bbccdd01 @118=0000ffff @11c=ffffffff @124=0000ffff $q7"
acl_bc="$a $arp @68=0000ffff @6c=ffffffff @118=0000ffff @11c=ffffffff @124=0000ffff $q7"
acl_dhcp="$a @0=00000040 @4=00008401 @c=00000190 @10=00000005 @c4=00430044 @10c=00010000 $q7"
d6='@0=00000080 @4=00018009 @c=00000190 @10=00000005 @34=000086dd'
acl_6c="@c0=02230223 @c4=02220222 @10c=00000001"
acl_6s="@c0=02220222 @c4=02230223 @10c=00000001"
acl_sn="$a @0=00000190 @4=00000001 @c=00000190 @10=00000004 @f4=0000ff02 @100=0001ff00 @10c=00000001 @140=ffffffff @144=ffffffff @148=ffffffff @14c=ff000000 $q7"
acl_all="$a @0=00000190 @4=00000001 @c=00000190 @10=00000004 @f4=0000ff02 @104=00010000 @10c=00000001 @140=ffffffff @144=ffffffff @148=ffffffff @14c=ffffffff $q7"
acl_pd="$a @4=00000009 @c=00000190 @10=00000005 @34=00008863 @124=0000ffff $q7"
acl_ps="$a @0=000000c0 @4=00000009 @c=00000190 @10=00000005 @34=00008864 @124=0000ffff $q7"
acl_cpu="$a @4=00000009 @c=00000190 @10=00000008 @34=00000806 @124=0000ffff $q7"
acls="$acl_me,$acl_bc,$acl_dhcp,set 13253 len 12,rg rtk_rg_shareMeter_set 14 80 1,$a $d6 $acl_6c $qm,$a $d6 $acl_6s $qm,$a $d6 $acl_6c $q7,$a $d6 $acl_6s $q7,$acl_sn,$acl_all,$acl_pd,$acl_ps,$acl_cpu"
# the management trap: LAN port (0x1) and br0's MAC (0x80) -> trap to
# the protocol stack (4), weight 500, after the gateway service ports
rg_trap="$a @4=00000081 @c=000001f4 @10=00000001 @68=000002aa @6c=bbccdd01 @118=0000ffff @11c=ffffffff @154=00000004"
has "^$rg_init\$" "$T/log"
has "^$rg_lan\$" "$T/log"
has "^$rg_trap\$" "$T/log"
has 'management trap: LAN port -> 02:aa:bb:cc:dd:01 to the CPU (action 4)' "$T/out"
has 'RG LAN interface 0: 192.168.1.1/24, vlan 4009, untagged on the host port' "$T/out"
# no RG ACL traps ARP from the LAN port (it would keep the router's ARP
# from the PON: RG hands ARP for br0's address to the stack itself), and
# nothing goes into the switch's L2 table (RG keeps br0's MAC)
lacks '@10=00000001 @34=00000806 .*@154=0000000[24]$' "$T/log"
lacks '^l2 add ' "$T/log"
lacks 'ARP copy\|management pin' "$T/out"
# stock's order: flood2CPU, initParam_set, port range, proc_to_pipe,
# storm control, the ACLs (the meter before the DHCPv6 ones), rtkbosa.sh,
# omcidrv, pf_rg, sfp_app; then br0, dev_port_mapping, the LAN interface, the gateway
# service ports, the management trap, the address
order=$(grep -E '^(write /proc/rg/|rg |set 1272[5-9] |set 12732 |set 13253 |insmod |run_tool |write /proc/lan_sds/sfp_app |bridge |write /proc/rtl8686gmac|mgmt )' "$T/log" |
	sed 's/^set 127[23][0-9] .*/storm/; s/^mgmt .*/mgmt/' | uniq | tr '\n' ,)
want="write /proc/rg/layer2LookupMissFlood2CPU 1,$rg_init,write /proc/rg/port_range_used_by_ps 10000 12000,write /proc/rg/proc_to_pipe 1,storm,$acls,run_tool /bin/sh /etc/scripts/rtkbosa.sh limit 60000 ms,insmod /lib/modules/omcidrv.ko,insmod /lib/modules/pf_rg.ko,write /proc/lan_sds/sfp_app 1,bridge br0 $LAN mac 02:aa:bb:cc:dd:01,write /proc/rtl8686gmac/dev_port_mapping 0 $LAN,$rg_lan,$rg_dns,$rg_ntp,$rg_trap,mgmt,"
if [ "$order" = "$want" ]; then ok; else bad "RG order: $order"; fi
else
	# the switch: a rule for br0's MAC (field 1) in template 0, and one for ARP
	# for the address (selectors 1, 2: its halves; 0: the ethertype) in 6,
	# which odi makes first, each from the LAN port (0x1) to the CPU (3),
	# there before the address is
	acls="acl field type 0x1 word 0x2aabbcc,acl add 2 template 0 ports 0x1 act 3"
	acls="$acls,acl selector 0 raw 12,acl selector 1 raw 40,acl selector 2 raw 38,acl selector 3 raw 16,acl selector 4 raw 44,acl selector 5 raw 42,acl template 6 set"
	acls="$acls,acl field type 0x3f word 0x101,acl field type 0x40 word 0xc0a8,acl field type 0x3e word 0x806,acl add 9 template 6 ports 0x1 act 3"
	has 'switch ACL 2: LAN port, 02:aa:bb:cc:dd:01, to the CPU' "$T/out"
	has 'switch ACL 9: LAN port, ARP for 192.168.1.1, to the CPU' "$T/out"
	# stock's order: storm control, omcidrv, pf_rtk, omci_app, rtkbosa. br0
	# comes after pf_rtk, which makes its own entries for it from the kernel's
	# network events, and nothing is mapped: eth0 has the LAN port
	order=$(grep -E '^(set 1272[5-9] |set 12732 |acl |insmod |run_tool |bridge |omci_restart |write /proc/rtl8686gmac|mgmt )' "$T/log" |
		sed 's/^set 127[23][0-9] .*/storm/; s/^mgmt .*/mgmt/; s/^omci_restart .*/omci/' | uniq | tr '\n' ,)
	want="storm,insmod /lib/modules/omcidrv.ko,insmod /lib/modules/pf_rtk.ko,bridge br0 $LAN mac 02:aa:bb:cc:dd:01,$acls,mgmt,omci,run_tool $LASERRUN limit 60000 ms,"
	if [ "$order" = "$want" ]; then ok; else bad "order: $order"; fi
	# nothing asks for RG, which is not there
	lacks 'rtk_rg\|^set 13[23][0-9][0-9] ' "$T/log"
fi
has 'omci_restart /bin/omci_app -s WXYZ00000001 .* -p 0a1b2c00000000000000 -l us&r1 .*-iot_vid 100 ' "$T/log"
has 'omci_app started' "$T/out"
has 'done, 0 failures' "$T/out"
# stock startup's laser pin writes: TX power (0), then TX disable (13),
# both cleared, after omci_app starts (board_2iy3.c)
order=$(grep -n 'omci_restart\|gpio pin' "$T/log" | cut -d: -f2- | sed 's/^omci_restart .*/omci/' | tr '\n' ,)
if [ "$order" = "omci,gpio pin 0 databit 0,gpio pin 13 databit 0," ]; then ok; else bad "laser pins: $order"; fi
# stock startup's PON LED spec (startPON): once, stock's value 0 in the
# 12-byte buffer (opt 13719), after omci_app and just before the pins
order=$(grep 'omci_restart\|set 13719\|pon led\|gpio pin 0' "$T/log" | sed 's/^omci_restart .*/omci/' | tr '\n' ,)
if [ "$order" = "omci,set 13719 len 12,pon led buf 00000000 00000000 00000000,gpio pin 0 databit 0," ]; then ok; else bad "PON LED: $order"; fi
# stock startup's unknown multicast flood, action forward (0), after the
# laser pins: with RG PON, then LAN, type ip-mcast (0); with pf_rtk PON
# alone, the layer 2 (3) and IPv6 (4) types too, and no IGMP or MLD trap
order=$(grep 'gpio pin\|lookup-miss' "$T/log" | tr '\n' ,)
want="gpio pin 0 databit 0,gpio pin 13 databit 0,lookup-miss port 2 type 0 action 0,"
if rg; then
	want="${want}lookup-miss port 0 type 0 action 0,"
else
	want="${want}lookup-miss port 2 type 3 action 0,lookup-miss port 2 type 4 action 0,"
	has '^igmp trap 0$' "$T/log"
	has '^mld trap 0$' "$T/log"
fi
if [ "$order" = "$want" ]; then ok; else bad "lookup-miss: $order"; fi
same "$R/etc/omci_mib.cfg" "$T/cfg/omci_mib.cfg"
has '^0 00000080 3$' "$T/cfg/omci_custom_opt.conf"
has '^3 00100000 c$' "$T/cfg/omci_custom_opt.conf"
has 'write /proc/watchdog/watchdog_flag 1' "$T/log"
# MAC table: with no learning limit odi makes no MAC table call
lacks 'set 13239 len 12\|set 1082[0-9] len 516' "$T/log"
laser_kept 'the first boot after stock, with its import'
# the next boot does not import again, and the host key is kept
cp "$T/cfg/odi.toml" "$T/before"
: >"$T/cfg/dropbear_ed25519_host_key"
reboot
run 0 set system.watchdog false
run 0 set switch.learning_limit 64
run 0 config apply --confirm 5m
run 0 config confirm
run 0 config save
reboot
run 0 init
lacks 'imported' "$T/out"
has 'learning limit 64 on lan, then drop' "$T/out"
lacks 'dropbearkey' "$T/log"
# system.watchdog off: 0 is written, as the last step, which turns off the
# watchdog U-Boot armed for a trial boot (nothing else feeds it); up to then
# it covers a hang. (A debug build writes 1 early on every boot, before the
# config is read: tests/debug.sh.)
has 'odi init: watchdog$' "$T/out"
wd=$(grep 'write /proc/watchdog/watchdog_flag ' "$T/log" | tr '\n' ,)
want="write /proc/watchdog/watchdog_flag 0,"
[ "${ODI_DEBUG_BUILD:-}" = 1 ] && want="write /proc/watchdog/watchdog_flag 1,$want"
if [ "$wd" = "$want" ]; then ok; else bad "system.watchdog off: $wd"; fi
if [ "$(grep '^write ' "$T/log" | tail -n 1)" = "write /proc/watchdog/watchdog_flag 0" ]; then ok; else
	bad "the watchdog goes off before the last step: $(grep '^write ' "$T/log" | tail -n 1)"
fi

laser_kept 'config apply, confirm and save'

# -- the laser driver's output is in the boot log and the kernel's, line by
# line, without colours; a line of it is no error, whatever words it has
mkdir -p "$R${LASER%/*}"
cat >"$R$LASER" <<'EOF'
printf 'args: %s\n' "$*"
printf '\033[1;33;46mrtkbosa: Version 2.12\033[m\n'
echo 'rtkbosa: write failed, do NOT set it' >&2
printf 'stdin: %s\n' "$(cat | wc -c)"
printf 'no newline'
EOF
reboot
run 0 init
has '^odi init: laser driver$' "$T/out"
has "^odi init:   | args: $LASERARGS\$" "$T/out"
has '^odi init:   | rtkbosa: Version 2.12$' "$T/out"
has '^odi init:   | rtkbosa: write failed, do NOT set it$' "$T/out"
has '^odi init:   | stdin: 0$' "$T/out"
has '^odi init:   | no newline$' "$T/out"
has '^<6>odi init:   | rtkbosa: write failed, do NOT set it$' "$T/run/dev-kmsg"
lacks "$LASER failed" "$T/out"
# a failure is logged and the boot goes on, as on stock: not counted. The
# exit status of the 2C3's rtkbosa says nothing (board_2c3.c)
echo 'exit 3' >"$R$LASER"
reboot
run 0 init
if is_2iy3; then
	has "^odi init:   $LASER failed: exit status 3\$" "$T/out"
	has "^<3>odi init:   $LASER failed: exit status 3\$" "$T/run/dev-kmsg"
else
	has '^odi init:   | exit status 3$' "$T/out"
	has '^<6>odi init:   | exit status 3$' "$T/run/dev-kmsg"
	lacks "$LASER failed" "$T/out"
fi
has 'done, 0 failures' "$T/out"
has 'omci_app started' "$T/out"
# a hang: stopped at the limit with all it started, and the boot goes on
cat >"$R$LASER" <<EOF
echo waiting
sleep 300 &
echo \$! >"$T/laser-pid"
wait
EOF
reboot
FAKE_TOOL_MS=700 run 0 init
has '^odi init:   | waiting$' "$T/out"
has "^odi init:   $LASER failed: no end after 60 s, killed\$" "$T/out"
has 'done, 0 failures' "$T/out"
has '^odi init: PON LED$' "$T/out"
has "^insmod $MODULE\$" "$T/log"
n_=0
while kill -0 "$(cat "$T/laser-pid")" 2>/dev/null && [ $n_ -lt 50 ]; do sleep 0.1; n_=$((n_ + 1)); done
if [ $n_ -lt 50 ]; then ok; else bad "the hung tool's own child still runs"; fi
rm "$R$LASER"

# -- omci files: a DEBUG_MODE copy is kept, others follow the image
printf 'mib v2\n' >"$R/etc/omci_mib.cfg"
printf 'opt v1\n# DEBUG_MODE=1\n' >"$T/cfg/omci_custom_opt.conf"
reboot
run 0 init
same "$R/etc/omci_mib.cfg" "$T/cfg/omci_mib.cfg"
has 'DEBUG_MODE=1' "$T/cfg/omci_custom_opt.conf"
has 'DEBUG_MODE set: kept' "$T/out"
# omci.feature_options and omci.mib_cfg: written at boot, not on apply
# (what omci_app reads before the reboot stays what this boot runs)
rm "$T/cfg/omci_custom_opt.conf"
run 0 set omci.feature_options 'rdp:00000020=2'
run 0 set omci.mib_cfg '! 277 65280 0x01' '277 65281 0x02'
run 0 config apply
has 'omci_app: takes effect at the next boot' "$T/out"
absent "$T/cfg/omci_custom_opt.conf"
has '^mib v2$' "$T/cfg/omci_mib.cfg"
lacks '277 6528' "$T/cfg/omci_mib.cfg"
run 0 config save
rm "$T/cfg/omci_mib.cfg"
reboot
run 0 init
has '^277 65281 0x02$' "$T/cfg/omci_mib.cfg"
has '^1 00000020 2$' "$T/cfg/omci_custom_opt.conf"
run 0 show omci
has 'features *rdp:00000020=2' "$T/out"
has 'mib cfg *2 lines added' "$T/out"

# -- the fake-hwclock: restored before anything starts, saved on reboots
reboot
rm -f "$T/cfg/odi.clock"
run 0 init
has 'no saved time' "$T/out"
lacks 'clock step' "$T/log"
has 'state=unsynced' "$T/run/time"
run 0 clock save
absent "$T/cfg/odi.clock"  # a 1970 clock is never saved
future=$(($(date +%s) + 86400))
echo "$future" >"$T/cfg/odi.clock"
reboot
run 0 init
has 'clock restored to' "$T/out"
has 'clock step ' "$T/log"
# after the config partition, before the config and omci_app
if awk '/odi init: config partition/{p=NR} /odi init: clock$/{c=NR} /odi init: config$/{k=NR}
	/omci_app started/{o=NR} END{exit !(p && p<c && c<k && k<o)}' "$T/out"; then ok; else
	bad "clock restore out of order"; cat "$T/out" >&2; fi
if awk '/clock step/{c=NR} /omci_restart/{o=NR} END{exit !(c && c<o)}' "$T/log"; then ok; else
	bad "clock step after omci_app"; fi
has 'state=restored' "$T/run/time"
run 0 show time
has 'restored, not synced' "$T/out"
# odi init's lines go to the kernel log too, for odi daemon
has '^<6>odi init: clock$' "$T/run/dev-kmsg"
has '^<6>odi init: done, 0 failures' "$T/run/dev-kmsg"
# the shutdown hook saves it (it moved on since the restore)
sleep 1
run 0 clock save
saved=$(cat "$T/cfg/odi.clock")
if [ "$saved" -gt "$future" ]; then ok; else bad "odi.clock $saved, not past $future"; fi
echo junk >"$T/cfg/odi.clock"
reboot
run 0 init
has 'no saved time' "$T/out"
echo "$future" >"$T/cfg/odi.clock"
reboot
FAKE_CLOCK_FAIL=1 run 1 init
has 'setting the clock to .* failed' "$T/out"
has '^<3>odi init:   setting the clock' "$T/run/dev-kmsg"
has 'state=unsynced' "$T/run/time"

# -- leftovers from the last boot are cleared
mkdir -p "$T/run"
echo 'OMCI_FAKE_OK=0' >"$T/run/flash-set"
run 0 set omci.tm_option 1
exists "$T/run/pending.toml"
reboot
mkdir -p "$T/run"
echo 'OMCI_FAKE_OK=0' >"$T/run/flash-set"
run 0 init
absent "$T/run/pending.toml"
absent "$T/run/flash-set"

# -- rst2dfl=1: odi.toml moved aside (not deleted), defaults, no re-import
cp "$T/cfg/odi.toml" "$T/saved"
echo "console=ttyS0,57600 root=31:5 rst2dfl=1" >"$R/proc/cmdline"
reboot
run 1 init
has 'rst2dfl=1: odi.toml moved' "$T/out"
same "$T/saved" "$T/cfg/odi.toml.rst2dfl"
absent "$T/cfg/odi.toml"
lacks 'imported' "$T/out"
has 'no odi.toml: built-in defaults' "$T/out"
laser_kept 'rst2dfl'
echo "console=ttyS0,57600 root=31:5" >"$R/proc/cmdline"
mv "$T/cfg/odi.toml.rst2dfl" "$T/cfg/odi.toml"

# -- a broken odi.toml: defaults, SSH up
cp "$T/cfg/odi.toml" "$T/saved"
echo 'this is = = not toml' >"$T/cfg/odi.toml"
reboot
run 1 init
has 'running on built-in defaults' "$T/out"
has 'mgmt 192.168.1.1/24' "$T/log"
cp "$T/saved" "$T/cfg/odi.toml"

# -- an unconfirmed --confirm across two boots: the previous startup returns
reboot
run 0 init
cp "$T/cfg/odi.toml" "$T/prev"
run 0 set host.sds_mode 1000base-x
run 0 config apply --confirm 5m
reboot
run 0 init
has 'trial boot' "$T/out"
has 'write /proc/lan_sds/lan_sds_cfg 1' "$T/log"
# a fixed 1000base-x makes boa's fiber mode writes, as auto's search
# does with 1: the mode, then register 0x021808 = 0x70e0
order=$(grep -o 'write /proc/lan_sds/lan_sds_cfg 1\|reg set 0xbb021808 0x000070e0' "$T/log" | tr '\n' ,)
if [ "$order" = "write /proc/lan_sds/lan_sds_cfg 1,reg set 0xbb021808 0x000070e0," ]; then ok; else bad "1000base-x writes: $order"; cat "$T/log" >&2; fi
# power-cycled without a confirm: restored before anything is applied
reboot
run 0 init
has 'startup config restored' "$T/out"
same "$T/cfg/odi.toml" "$T/prev"
lacks '^reboot' "$T/log"
has 'write /proc/lan_sds/lan_sds_cfg 6' "$T/log"
lacks 'lan_sds_cfg 1' "$T/log"
lacks 'reg set 0xbb021808' "$T/log"

# -- odi sshd
ODI_SSHD_DRYRUN=1 run 0 sshd
has "^/bin/dropbear -F -E -s -p 22 -r $T/cfg/dropbear_ed25519_host_key\$" "$T/out"

# -- the flash shim (omci_app's `flash get`)
ln -s "$ODI" "$T/flash"
fl() { "$T/flash" "$@" >"$T/out" 2>&1 9>&-; echo $? >"$T/rc"; }
fl get GPON_SN
has '^GPON_SN=WXYZ00000001$' "$T/out"
fl get PON_VENDOR_ID
has '^PON_VENDOR_ID=WXYZ$' "$T/out"
fl get ELAN_MAC_ADDR
has '^ELAN_MAC_ADDR=02aabbccdd01$' "$T/out"
fl get MAC_KEY
has '^MAC_KEY=00112233445566778899aabbccddeeff$' "$T/out"
fl get OMCC_VER
has '^OMCC_VER=134$' "$T/out"
fl get OMCI_SW_VER2
has '^OMCI_SW_VER2=V1R007C00S001$' "$T/out"
fl get NO_SUCH_KEY
has '^\[ERR\] entry(NO_SUCH_KEY) get failed$' "$T/out"
has '^0$' "$T/rc"
fl set OMCI_FAKE_OK 0
has '^OMCI_FAKE_OK=0$' "$T/out"
fl get OMCI_FAKE_OK
has '^OMCI_FAKE_OK=0$' "$T/out"
fl set OMCI_FAKE_OK 1
fl get OMCI_FAKE_OK
has '^OMCI_FAKE_OK=1$' "$T/out"
fl default cs
has '^1$' "$T/rc"
has 'refused' "$T/out"
# insert_europa.sh reads it for europa_drv.ko: GPON
fl get PON_MODE
has '^PON_MODE=1$' "$T/out"
fl all
if [ "$(wc -l <"$T/out")" = 17 ]; then ok; else bad "flash all: $(wc -l <"$T/out") lines"; fi
has '^PORT_REMAPPING=00,01,00,00$' "$T/out"
run 0 flash get HW_HWVER
has '^HW_HWVER=RTL960x$' "$T/out"
# generic mode: versions from the U-Boot env; the unset one is the
# stock version, not the image's /etc/version (V2.0.0-odi here)
# (reboot-class: the shim answers what this boot runs until the reboot)
run 0 set omci.olt_mode generic
run 0 config apply
fl get OMCI_SW_VER1
has '^OMCI_SW_VER1=V1R007C00S001$' "$T/out"
reboot
run 0 init
fl get OMCI_SW_VER1
has '^OMCI_SW_VER1=V1$' "$T/out"
fl get OMCI_SW_VER2
has "^OMCI_SW_VER2=$MODEL_STOCK_VERSION\$" "$T/out"
# the mib shim: rtkbosa.sh's one question, answered as stock's mib does,
# the value alone; there is no other MIB here
ln -s "$ODI" "$T/mib"
mib() { "$T/mib" "$@" >"$T/out" 2>"$T/err" 9>&-; echo $? >"$T/rc"; }
mib get PON_MODE
has '^0$' "$T/rc"
if [ "$(cat "$T/out")" = 1 ]; then ok; else bad "mib get PON_MODE: $(cat "$T/out")"; fi
for q in "" "get" "get GPON_SN" "set PON_MODE" "set PON_MODE 2" "get PON_MODE x" "commit"; do
	# shellcheck disable=SC2086 # split into words
	mib $q
	has '^2$' "$T/rc"
	if [ -s "$T/out" ]; then bad "mib $q printed: $(cat "$T/out")"; else ok; fi
	has '^usage: mib get PON_MODE ' "$T/err"
done
# bad usage is exit 2, as for odi
fl
has '^2$' "$T/rc"
has '^usage: flash ' "$T/out"
fl set OMCI_FAKE_OK
has '^2$' "$T/rc"
fl set bad-key 1
has '^2$' "$T/rc"

# -- odi import: into the pending config, for review
run 0 set identity.gpon_sn ABCD12345678
run 0 config apply
# (an omci key: written to odi.toml, the startup config, from here on)
sed -i '/VLAN_MANU_TAG_PRI/s/255/5/' "$T/cfg/lastgood.xml"
run 0 import
has 'priority = 5' "$T/run/pending.toml"
laser_kept 'odi import'
has 'imported into the pending config' "$T/out"
run 0 config diff
has 'identity.gpon_sn *"ABCD12345678" -> "WXYZ00000001"' "$T/out"
rm "$T/run/pending.toml"
mv "$T/cfg/lastgood.xml" "$T/cs.xml"
mv "$T/cfg/lastgood_hs.xml" "$T/hs.xml"
run 1 import
has 'no stock settings' "$T/out"
printf '\001\002garbage\n' >"$T/cfg/lastgood.xml"
run 1 import
has 'encrypted?' "$T/out"
rm "$T/cfg/lastgood.xml"

# -- odi daemon
reboot
run 0 init
: >"$T/log"
FAKE_SDS_MODE=6 FAKE_HOST_MODE=6 run 0 daemon --passes 10
has 'odi daemon: started' "$T/out"
has 'odi daemon: stopped' "$T/out"
lacks 'omci_restart\|set \|^rg ' "$T/log"
absent "$T/run/daemon.pid"
# the kernel's messages for user app 5 (stock sfpapp): the daemon takes
# them, so the kernel's send to user app (5) does not fail
run 0 show status
has '^sfp app     registered, nothing from the kernel yet$' "$T/out"
printf '3 3 1\n' >"$R/fake/sfp-app"
run 0 daemon --passes 3
run 0 show status
has '^sfp app     3 messages for stock sfpapp dropped (last command 1)$' "$T/out"
# a run file whose write fails once is written by a later pass
rm "$T/run/sfp-app" "$T/run/resolv.conf"
printf '3\n' >"$R/fake/sfp-app"
once_full "$T/run/sfp-app"
once_full "$T/run/resolv.conf"
run 0 daemon --passes 3
has '^1 3 0$' "$T/run/sfp-app"
exists "$T/run/resolv.conf"
echo err >"$R/fake/sfp-app"
run 0 daemon --passes 2
run 0 show status
has '^sfp app     not registered: ' "$T/out"
rm "$R/fake/sfp-app"
# the management trap gone (OMCI): added again with br0's MAC (RG: the fake
# kernel's; pf_rtk: odi init's); a table that never shows it: 3 tries, then
# quiet
: >"$T/log"
if rg; then
	FAKE_RG_ACL_GONE=1 run 0 daemon --passes 10
	has 'management trap is gone from RG' "$T/out"
	has "^$a @4=00000081 @c=000001f4 @10=00000001 @68=000000e0 @6c=4c867001 @118=0000ffff @11c=ffffffff @154=00000004\$" "$T/log"
	: >"$T/log"
	FAKE_RG_ACL_GONE=1 run 0 daemon --passes 60
	readds='^rg rtk_rg_aclFilterAndQos_add @4=00000081 '
else
	FAKE_ACL_GONE=1 run 0 daemon --passes 10
	has "^odi daemon: the management trap is gone from the switch's ACL (02:aa:bb:cc:dd:01); adding it again\$" "$T/out"
	has "^odi daemon: the management trap is gone from the switch's ACL (ARP for 192.168.1.1); adding it again\$" "$T/out"
	has '^odi daemon: switch ACL 2: LAN port, 02:aa:bb:cc:dd:01, to the CPU$' "$T/out"
	has '^odi daemon: switch ACL 9: LAN port, ARP for 192.168.1.1, to the CPU$' "$T/out"
	: >"$T/log"
	FAKE_ACL_GONE=1 run 0 daemon --passes 60
	readds='^acl add 2 '
fi
if [ "$(grep -c "$readds" "$T/log")" = 3 ]; then ok; else bad "want 3 trap re-adds"; fi
has 'management trap did not stay after 3 tries; no longer checked' "$T/out"
# -- no management pins (pin.h): odi init adds nothing to the switch's L2
# table; and with RG, which keeps br0's MAC and hands ARP for br0's address
# to the stack, no ARP rule, which would keep the router's ARP from the PON.
# show status has br0's port alone
reboot
run 0 init
if rg; then
	lacks '^acl ' "$T/log"
	lacks '@10=00000001 @34=00000806 .*@154=0000000[24]$' "$T/log"
fi
lacks '^l2 add ' "$T/log"
has 'done, 0 failures' "$T/out"
run 0 show status
has '^br0 port    '"$LAN"' ok$' "$T/out"
lacks '^mgmt pins' "$T/out"
run 0 probe
lacks '^pin l2 \|^pin arp' "$T/out"
# and the switch ACL entries in use: RG's alone (the fake's 0..3, 94, 95),
# or the kernel's (1, 3) and odi's two
if rg; then
	has '^acl 94 template=0 ports=0x4 ' "$T/out"
	lacks '^acl [0-9]* template=0 ports=0x1 ' "$T/out"
	has '^acl entries in use: 6 of 96 read$' "$T/out"
else
	has '^acl 2 template=0 ports=0x1 fwd=1 act=3 ' "$T/out"
	has '^acl 9 template=6 ports=0x1 fwd=1 act=3 ' "$T/out"
	has '^acl entries in use: 4 of 96 read$' "$T/out"
fi
# the daemon adds none either, also when OMCI moves the LAN port's PVID
mkdir -p "$R/fake" && echo 91 >"$R/fake/lan_pvid"
: >"$T/log"
run 0 daemon --passes 10
lacks '^l2 add\|^acl \|^rg \|^bridge ' "$T/log"
lacks 'management pin\|ARP copy\|PVID changed\|'"$LAN" "$T/out"
rm -f "$R/fake/lan_pvid"
reboot
run 0 init
# -- vlan.mode pvid (board.h): on the 2IY3 the patched ME 171 library is
# bind-mounted over the stock one before omci_app starts, in pvid mode
# only; any other mode unmounts it. vlan.* applies at the next boot:
# apply restarts nothing and mounts nothing
EV=/lib/omci/mib_ExtVlanTagOperCfgData.so EVP=/lib/odi/mib_ExtVlanTagOperCfgData.so
# ext_vlan <what>: the line of show status and of probe; the 2C3's vendor
# library needs no patch for pvid mode, so it has none
ext_vlan() {
	run 0 show status
	if is_2iy3; then has "^ext-vlan    attach: $1\$" "$T/out"; else lacks 'ext-vlan' "$T/out"; fi
	run 0 probe
	if is_2iy3; then has "^omci ext-vlan attach: $1\$" "$T/out"; else lacks 'ext-vlan' "$T/out"; fi
}
evorder() { grep "^bind $EVP \|^umount $EV\$\|^omci_restart " "$T/log" | cut -d' ' -f1 | tr '\n' ,; }
# the patched rate limiter, in every mode: before omci_app
RL=/lib/omci/mib_Dot1RateLimiter.so RLP=/lib/odi/mib_Dot1RateLimiter.so
rlorder() { grep "^bind $RLP \|^omci_restart " "$T/log" | cut -d' ' -f1 | tr '\n' ,; }
run 0 set vlan.mode auto
run 0 unset vlan.vid
run 0 config apply
reboot
run 0 show status
has '^rate-limit  CIR (stock; 0 kbps when the OLT sets only PIR)$' "$T/out"
run 0 init
lacks "^bind $EVP \|^umount " "$T/log"
if [ "$(rlorder)" = "bind,omci_restart," ]; then ok; else bad "auto boot, rate limiter: $(rlorder)"; fi
has "^bind $RLP on $RL\$" "$T/log"
has "^odi init:   omci rate limiter: $RLP mounted over $RL: the OLT.s rate limits use max(CIR,PIR)$" "$T/out"
has 'done, 0 failures' "$T/out"
run 0 show status
has '^rate-limit  max(CIR,PIR) (patched)$' "$T/out"
lacks '^reboot ' "$T/out"
ext_vlan 'on (stock)'
has '^omci rate-limiter: max(CIR,PIR) (patched)$' "$T/out"
# not in the image: said, and a failure; omci_app still starts
mv "$R$RLP" "$T/rlp"
reboot
run 1 init
has "^odi init:   omci rate limiter: $RLP is not in the image: the OLT.s rate limits use CIR alone (0 kbps when it sets only PIR)$" "$T/out"
has '^omci_restart ' "$T/log"
mv "$T/rlp" "$R$RLP"
# a mount that fails: said, and a failure
reboot
FAKE_BIND_FAIL=1 run 1 init
has "^odi init:   omci rate limiter: mounting $RLP over $RL: " "$T/out"
# the patched libomci_mib.so, in every mode: before omci_app
LM=/lib/libomci_mib.so LMP=/lib/odi/libomci_mib.so
# what each state means; the 2IY3's has the pvid fix too
LM1='UNI join sets CIR alone' LM2='rate limits max(CIR,PIR) on UNI join'
LM3="$LM2" LM4='a UNI joining the bridge sets the OLT.s rate limits from CIR alone'
if is_2iy3; then
	LM1="$LM1; pvid downstream keeps the tag" LM2="$LM2, pvid downstream untag"
	LM3="$LM3; pvid downstream untagged" LM4="$LM4; pvid downstream keeps the service tag"
fi
lmorder() { grep "^bind $LMP \|^omci_restart " "$T/log" | cut -d' ' -f1 | tr '\n' ,; }
reboot
run 0 show status
has "^libomci     stock ($LM1)\$" "$T/out"
run 0 init
if [ "$(lmorder)" = "bind,omci_restart," ]; then ok; else bad "auto boot, libomci_mib: $(lmorder)"; fi
has "^bind $LMP on $LM\$" "$T/log"
has "^odi init:   libomci_mib: $LMP mounted over $LM: $LM3\$" "$T/out"
has 'done, 0 failures' "$T/out"
run 0 show status
has "^libomci     patched ($LM2)\$" "$T/out"
run 0 probe
has "^libomci_mib: patched ($LM2)\$" "$T/out"
# not in the image: said, and a failure; omci_app still starts
mv "$R$LMP" "$T/lmp"
reboot
run 1 init
has "^odi init:   libomci_mib: $LMP is not in the image: $LM4\$" "$T/out"
has '^omci_restart ' "$T/log"
mv "$T/lmp" "$R$LMP"
# a mount that fails: said, and a failure
reboot
FAKE_BIND_FAIL=1 run 1 init
has "^odi init:   libomci_mib: mounting $LMP over $LM: " "$T/out"
# the patched omci_app, in every mode: before it starts
OA=/bin/omci_app OAP=/lib/odi/omci_app
oaorder() { grep "^bind $OAP \|^omci_restart " "$T/log" | cut -d' ' -f1 | tr '\n' ,; }
reboot
run 0 show status
has '^omci-time   stock (the OLT.s Synchronize time sets the clock, taken as UTC)$' "$T/out"
run 0 init
if [ "$(oaorder)" = "bind,omci_restart," ]; then ok; else bad "auto boot, omci_app: $(oaorder)"; fi
has "^bind $OAP on $OA\$" "$T/log"
has "^odi init:   omci_app: $OAP mounted over $OA: the OLT.s Synchronize time never sets the clock$" "$T/out"
has 'done, 0 failures' "$T/out"
run 0 show status
has '^omci-time   ignored (patched: the OLT.s Synchronize time never sets the clock)$' "$T/out"
run 0 probe
has '^omci time: ignored (patched: the OLT.s Synchronize time never sets the clock)$' "$T/out"
# not in the image: said, and a failure; omci_app still starts
mv "$R$OAP" "$T/oap"
reboot
run 1 init
has "^odi init:   omci_app: $OAP is not in the image: the OLT.s Synchronize time sets the clock, taken as UTC$" "$T/out"
has '^omci_restart ' "$T/log"
mv "$T/oap" "$R$OAP"
# a mount that fails: said, and a failure
reboot
FAKE_BIND_FAIL=1 run 1 init
has "^odi init:   omci_app: mounting $OAP over $OA: " "$T/out"
# the OLT-shell-hardening plugin mib_OnuRemoteDbg.so, in
# every mode: mounted over the stock plugin before omci_app starts
ORD=/lib/omci/mib_OnuRemoteDbg.so ORDP=/lib/odi/mib_OnuRemoteDbg.so
reboot
run 0 show status
has '^remote-dbg  stock (the OLT can run a shell command through the ONU Remote Debug ME)$' "$T/out"
run 0 init
has "^bind $ORDP on $ORD\$" "$T/log"
has "^odi init:   omci remote-dbg: $ORDP mounted over $ORD: the OLT.s ONU Remote Debug command runs nothing$" "$T/out"
has 'done, 0 failures' "$T/out"
run 0 show status
has '^remote-dbg  no shell (patched: the OLT.s ONU Remote Debug command runs nothing)$' "$T/out"
run 0 probe
has '^omci remote-dbg: no shell (patched: the OLT.s ONU Remote Debug command runs nothing)$' "$T/out"
# not in the image: said, and a failure
mv "$R$ORDP" "$T/ordp"
reboot
run 1 init
has "^odi init:   omci remote-dbg: $ORDP is not in the image: the OLT can run a shell command through the ONU Remote Debug ME$" "$T/out"
mv "$T/ordp" "$R$ORDP"
# a mount that fails: said, and a failure
reboot
FAKE_BIND_FAIL=1 run 1 init
has "^odi init:   omci remote-dbg: mounting $ORDP over $ORD: " "$T/out"
if is_2iy3; then
	# the OLT-shell-hardening plugin mib_hsq_default.so (board_2iy3.c), in
	# every mode: mounted over the stock plugin before omci_app starts
	HSQ=/lib/omci/mib_hsq_default.so HSQP=/lib/odi/mib_hsq_default.so
	reboot
	run 0 show status
	has '^hsq-default stock (the OLT can write flash through the HSQ Default ME)$' "$T/out"
	run 0 init
	has "^bind $HSQP on $HSQ\$" "$T/log"
	has "^odi init:   omci hsq-default: $HSQP mounted over $HSQ: the OLT cannot write flash through the HSQ Default ME$" "$T/out"
	has 'done, 0 failures' "$T/out"
	run 0 show status
	has '^hsq-default no flash write (patched: the OLT cannot write flash through the HSQ Default ME)$' "$T/out"
	run 0 probe
	has '^omci hsq-default: no flash write (patched: the OLT cannot write flash through the HSQ Default ME)$' "$T/out"
	# not in the image: said, and a failure
	mv "$R$HSQP" "$T/hsqp"
	reboot
	run 1 init
	has "^odi init:   omci hsq-default: $HSQP is not in the image: the OLT can write flash through the HSQ Default ME$" "$T/out"
	mv "$T/hsqp" "$R$HSQP"
	# a mount that fails: said, and a failure
	reboot
	FAKE_BIND_FAIL=1 run 1 init
	has "^odi init:   omci hsq-default: mounting $HSQP over $HSQ: " "$T/out"
	# the patched pf_rg.ko (board_2iy3.c), in every mode: mounted over the stock
	# module before its insmod, which then loads the patched copy
	RG=/lib/modules/pf_rg.ko RGP=/lib/odi/pf_rg.ko
	rgorder() { grep "^bind $RGP \|^insmod $RG\$" "$T/log" | cut -d' ' -f1 | tr '\n' ,; }
	reboot
	run 0 show status
	has '^pf_rg       stock (VLAN untag sets not written)$' "$T/out"
	run 0 init
	if [ "$(rgorder)" = "bind,insmod," ]; then ok; else bad "pf_rg order: $(rgorder)"; fi
	has "^bind $RGP on $RG\$" "$T/log"
	has "^odi init:   pf_rg: $RGP mounted over $RG: VLAN untag sets as the OLT.s rules ask$" "$T/out"
	has 'done, 0 failures' "$T/out"
	run 0 show status
	has '^pf_rg       untag-write patch loaded$' "$T/out"
	run 0 probe
	has '^pf_rg: untag-write patch loaded$' "$T/out"
	# not in the image: said, and a failure; the stock module still loads
	mv "$R$RGP" "$T/rgp"
	reboot
	run 1 init
	has "^odi init:   pf_rg: $RGP is not in the image: VLANs keep the untag set RG had " "$T/out"
	has "^insmod $RG\$" "$T/log"
	mv "$T/rgp" "$R$RGP"
	# a mount that fails: said, and a failure
	reboot
	FAKE_BIND_FAIL=1 run 1 init
	has "^odi init:   pf_rg: mounting $RGP over $RG: " "$T/out"
	has "^insmod $RG\$" "$T/log"
else
	# the 2C3 has no HSQ Default ME, and its pf_rtk.ko loads as it is
	reboot
	run 0 init
	if [ "$(grep -c '^bind /lib/odi/' "$T/log")" = 4 ]; then ok; else bad "binds: $(grep '^bind ' "$T/log")"; fi
	lacks "^bind .* $MODULE\$" "$T/log"
	run 0 show status
	lacks '^hsq-default\|^pf_rg' "$T/out"
	run 0 probe
	lacks 'hsq-default\|^pf_rg' "$T/out"
fi
reboot
run 0 init
# a switch with fewer than the RTL9602C's 16 shared meters: storm control
# is refused, said once, and counted as one failure; no meter is touched
reboot
: >"$T/log"
FAKE_METERS=8 run 1 init
has '^  storm control needs 16 shared meters, the switch reports 8$' "$T/out"
has 'done, 1 failure$' "$T/out"
lacks '^set 1272[5-9] \|^set 12732 ' "$T/log"
reboot
run 0 init
reboot
run 0 init
run 0 set vlan.mode pvid
run 0 set vlan.vid 91
: >"$T/log"
run 0 config apply
lacks '^bind \|^umount \|^omci_restart ' "$T/log"
lacks 'omci_app restarted' "$T/out"
has '^  omci_app: takes effect at the next boot$' "$T/out"
has '^startup config written; reboot to use it$' "$T/out"
has 'mode = "pvid"' "$T/cfg/odi.toml"
run 0 show status
has '^reboot      needed for: vlan.mode vlan.vid $' "$T/out"
has '^vlan        auto: ' "$T/out"
ext_vlan 'on (stock)'
run 0 config diff
has '^reboot      needed for: vlan.mode vlan.vid $' "$T/out"
# the boot mounts it before omci_app starts, with the new arguments
reboot
run 0 init
want="omci_restart,"
if is_2iy3; then want="bind,$want"; fi
if [ "$(evorder)" = "$want" ]; then ok; else bad "pvid boot: $(evorder)"; fi
if [ "$(rlorder)" = "bind,omci_restart," ]; then ok; else bad "pvid boot, rate limiter: $(rlorder)"; fi
if [ "$(lmorder)" = "bind,omci_restart," ]; then ok; else bad "pvid boot, libomci_mib: $(lmorder)"; fi
if is_2iy3; then
	has "^bind $EVP on $EV\$" "$T/log"
	has "odi init:   vlan.mode pvid: $EVP mounted over $EV" "$T/out"
fi
has '^omci_restart .* -iot_vid 91 ' "$T/log"
has 'done, 0 failures' "$T/out"
run 0 show status
lacks '^reboot ' "$T/out"
ext_vlan 'off (2C3 behaviour, pvid mode)'
# omci.debug too waits for the next boot: no live restart
: >"$T/log"
run 0 set omci.debug dbg
run 0 config apply
lacks '^omci_restart ' "$T/log"
lacks 'omci_app restarted' "$T/out"
run 0 show status
has '^reboot      needed for: omci.debug $' "$T/out"
reboot
run 0 init
has '^omci_restart .* -d dbg ' "$T/log"
run 0 unset omci.debug
run 0 config apply
# back to auto: the apply unmounts nothing; the boot has no mount
run 0 set vlan.mode auto
run 0 unset vlan.vid
: >"$T/log"
run 0 config apply
lacks '^bind \|^umount \|^omci_restart ' "$T/log"
reboot
run 0 init
if [ "$(evorder)" = "omci_restart," ]; then ok; else bad "auto boot: $(evorder)"; fi
if [ "$(rlorder)" = "bind,omci_restart," ]; then ok; else bad "auto boot, rate limiter: $(rlorder)"; fi
ext_vlan 'on (stock)'
# at boot: a failure; status says what pvid mode wants
run 0 set vlan.mode pvid
run 0 set vlan.vid 91
run 0 config apply
reboot
FAKE_BIND_FAIL=1 run 1 init
if is_2iy3; then
	has "odi init:   vlan.mode pvid: mounting $EVP over $EV: " "$T/out"
	run 0 show status
	has '^ext-vlan    attach: on (stock); vlan.mode pvid wants it off from omci_app.s next start$' "$T/out"
	# no patched copy in the image: init says so and counts a failure
	mv "$R$EVP" "$T/evp"
	reboot
	run 1 init
	has "odi init:   vlan.mode pvid: $EVP is not in the image: the OLT.s ME 171 stays attached and the manual PVID has no effect$" "$T/out"
	lacks "^bind $EVP " "$T/log"
	mv "$T/evp" "$R$EVP"
fi
run 0 set vlan.mode auto
run 0 unset vlan.vid
run 0 config apply
run 0 config save
reboot
run 0 init

# -- the OLT's VLAN rules (l2hint.h): in O5 the daemon reads
# /proc/omci/l2 (pf_rg prints it into the kernel log) at 15, 45 and
# 120 s, then every 600 s, keeps the upstream rules for the LAN port
# and says a change; show status and probe give one line. It changes
# nothing.
# omcidrv's line, then pf_rg's layout, as a stick printed it: a "=" line
# before and after "Index: N", a "#" line after a service's last rule,
# then "End."; $L2_FIRST is the first rule's index (128)
l2rules() { # <rule for the LAN port: "<cvid|-> <ponvid> [<Ctag VID action>]">...
	{
		sep='<4>==========================================\n'
		i=${L2_FIRST:-128}
		printf '<4>=======L2 Rule for UNI===========\n'
		printf '<4>======== OMCI L2 Service Rule ============\n'
		printf '<4>Application ID: 0, uniMask: 1, dsCf=129 usCf[0]=%d ' "$i"
		printf 'usCf[1]=4294967295 \n'
		for r in "$@"; do
			printf '%b<4>Index: %d\n%b' "$sep" "$i" "$sep"
			printf '<4>      direction: Upstream\n'
			cv=${r%% *} pv=${r#* } act=Assign
			case $pv in *' '*) act=${pv#* } pv=${pv%% *} ;; esac
			cbit=0
			if [ "$cv" != - ]; then
				printf '<4>         TagVID: %s\n' "$cv"
				cbit=1
			fi
			printf '<4>          S Bit: 0\n<4>          C Bit: %d\n' "$cbit"
			printf '<4>            UNI: 0\n<4>Upstream action: \n<4>Stag action: Transparent\n'
			printf '<4>Ctag action: Tagging\n<4>Ctag VID action: %s\n' "$act"
			printf '<4>Ctag VID: %s\n' "$pv"
			printf '<4>Ctag PRI action: Assign\n<4>Ctag PRI: 0\n<4>SID action: ASSIGN to SID\n'
			printf '<4>Assign ID: 0\n<4>Classf PRI action: Follow switch core\n<4>CF PRI: 0\n'
			printf '<4>DSCP remarking action: DISABLE\n<4>Drop action: DISABLE\n'
			printf '<4>logging action: DISABLE\n'
			i=$((i + 2))
		done
		# not the LAN port's upstream: a downstream rule, another UNI's
		# rule, and an internal-VID assign
		printf '%b<4>Index: 129\n%b' "$sep" "$sep"
		printf '<4>      direction: Downstream\n<4>         TagVID: 91\n<4>         TagPri: 0\n'
		printf '<4>          S Bit: 0\n<4>          C Bit: 1\n'
		printf '<4>Downstream action: \n<4>Stag action: Transparent\n<4>Ctag VID action: Assign\n'
		printf '<4>Ctag VID: 81\n<4>UNI action: Forward\n<4>UNI ports: 0,3\n'
		printf '<4>DSCP remarking action: DISABLE\n<4>###################################\n'
		printf '<4>Application ID: 1, uniMask: 8, dsCf=131 usCf[0]=200 \n'
		printf '%b<4>Index: 200\n%b' "$sep" "$sep"
		printf '<4>      direction: Upstream\n<4>         TagVID: 83\n'
		printf '<4>Upstream action: \n<4>Ctag VID action: Assign\n<4>Ctag VID: 99\n'
		printf '<4>###################################\n'
		printf '<4>Application ID: 2, uniMask: 1, dsCf=135 usCf[0]=202 \n'
		printf '%b<4>Index: 202\n%b' "$sep" "$sep"
		printf '<4>      direction: Downstream\n'
		printf '<4>Downstream action: \n<4>Ctag VID action: Assign from internal VID\n'
		printf '<4>Ctag VID: 98\n'
		printf '<4>###################################\n'
		printf '<4>=======================================End.\n'
	} >"$R/fake/omci-l2"
}
mkdir -p "$R/fake"
# the kernel log: what the fake /proc/omci/l2 prints reaches the daemon here
export ODI_PROCKMSG="$T/kmsg"
mkfifo "$T/kmsg"
exec 9<>"$T/kmsg" # held open for the daemon; odi itself runs without it
run 0 show status
has '^vlan        auto: OLT rules not read yet (odi daemon reads /proc/omci/l2 in O5)$' "$T/out"
# a single translation: C-VID 81 on the LAN -> 91 on the PON
l2rules '81 91'
rm -f "$T/cfg/odi.pvid"
: >"$T/log"
FAKE_PON=1 run 0 daemon --passes 20
lacks 'read /proc/omci/l2' "$T/log"
run 0 daemon --passes 20
if [ "$(grep -c '^read /proc/omci/l2$' "$T/log")" = 1 ]; then ok; else bad "want 1 read of /proc/omci/l2"; fi
has '^odi daemon: vlan auto: OLT expects C-VID 81 on LAN (rule 128 -> PON 91); untagged router possible: vlan.mode pvid (vid 91 from the OLT)$' "$T/out"
lacks '^omci_restart\|^bind \|^umount ' "$T/log"
# kept for a later switch to pvid with vlan.vid 0, once two scans found
# it; changes nothing now
absent "$T/cfg/odi.pvid"
: >"$T/log"
run 0 daemon --passes 50
has '^odi daemon: vlan auto: PON VID 91 kept for vlan.mode pvid$' "$T/out"
has '^91$' "$T/cfg/odi.pvid"
lacks '^iotvlancfg ' "$T/log"
run 0 show status
has '^vlan        auto: OLT expects C-VID 81 on LAN (rule 128 -> PON 91); untagged router possible: vlan.mode pvid (vid 91 from the OLT)$' "$T/out"
lacks '^pvid ' "$T/out"
run 0 probe
has '^vlan: OLT expects C-VID 81 on LAN (rule 128 -> PON 91); untagged router possible: vlan.mode pvid (vid 91 from the OLT)$' "$T/out"
# the dump the daemon asked for is not logged, only the change; the ring
# (odi log) holds everything else
kern() { # <want>: the kernel lines in the ring
	run 0 log
	k=$(grep -c ' kern\.' "$T/out")
	if [ "$k" = "$1" ]; then ok; else bad "want $1 kernel lines in the ring, got $k"; cat "$T/out" >&2; fi
}
l2lines=$(grep -c '' "$R/fake/omci-l2")
rm -f "$T/run/log" "$T/run/omci-l2-rules"
run 0 daemon --passes 50 # two scans
kern 0
if [ "$(grep -c 'vlan auto: OLT expects C-VID 81 on LAN' "$T/out")" = 1 ]; then ok; else bad "want the rules logged once"; fi
# other changed rules: said, once
l2rules '82 85'
run 0 daemon --passes 20
kern 0
if [ "$(grep -c 'vlan auto: OLT expects C-VID 82 on LAN (rule 128 -> PON 85)' "$T/out")" = 1 ]; then ok
else bad "want the change logged once"; fi
l2rules '81 91'
cp "$R/fake/omci-l2" "$T/l2"
# other kernel lines in mid-dump: one of its own, and one glued to the end
# or the start of a dump line
rm -f "$T/run/log"
sed -e '/Stag action/i <6>eth0: link up' -e 's/^<4>Ctag PRI: 0$/&usb 1-1: reset/' \
	-e 's/^<4>Assign ID/<4>br0: portAssign ID/' "$T/l2" >"$R/fake/omci-l2"
run 0 daemon --passes 20
run 0 log
has ' kern\.info .*eth0: link up$' "$T/out"
has 'Ctag PRI: 0usb 1-1: reset$' "$T/out"
has 'br0: portAssign ID: 0$' "$T/out"
kern $(($(grep -c 'eth0: link up' "$R/fake/omci-l2") + 2))
# someone else's dump in the scan's window: logged, the scan's own is not
rm -f "$T/run/log"
cat "$T/l2" "$T/l2" >"$R/fake/omci-l2"
run 0 daemon --passes 20
lacks 'odi daemon: vlan auto:' "$T/out" # its rules are not counted again
kern "$l2lines"
run 0 show status
has '^vlan        auto: OLT expects C-VID 81 on LAN (rule 128 -> PON 91)' "$T/out"
# and one with no scan running
rm -f "$T/run/log"
cat "$T/l2" >&9
run 0 daemon --passes 5
kern "$l2lines"
rm -f "$T/run/omci-l2-rules"

# a change of the OLT's rules: an event, once two scans in a row found the
# new ones. l2read <k> [<rule>...]: what the k-th read of a run gives
l2read() {
	l2k=$1
	shift
	mv "$R/fake/omci-l2" "$R/fake/omci-l2.keep"
	l2rules "$@"
	mv "$R/fake/omci-l2" "$R/fake/omci-l2.r$l2k"
	mv "$R/fake/omci-l2.keep" "$R/fake/omci-l2"
}
l2change() { # <want>: the change events in the last run
	k=$(grep -c 'vlanRules@' "$T/out")
	if [ "$k" = "$1" ]; then ok; else bad "want $1 rule change events, got $k"; cat "$T/out" >&2; fi
}
l2reads() { # <want>: the scans in the last run
	k=$(grep -c '^read /proc/omci/l2$' "$T/log")
	if [ "$k" = "$1" ]; then ok; else bad "want $1 scans, got $k"; fi
}
rm -f "$T/run/omci-l2-base" "$T/cfg/odi.pvid"
# the first rules of a boot, half of them there in the first scan: no change
l2rules '81 91' '82 85'
l2read 1 '81 91'
once_full "$T/run/omci-l2-base"
: >"$T/log"
run 0 daemon --passes 130
l2change 0
l2reads 4 # 15, 45, 60 s after that, and 120
exists "$T/run/omci-l2-base" # written after the scan at 120 s
rm -f "$R"/fake/omci-l2.r*
# the same rules under other indices, in another order: no change
L2_FIRST=200 l2rules '82 85' '81 91'
run 0 daemon --passes 50
l2change 0
# in steady O5: seen 600 s after the last scan, said 60 s later
l2read 4 '81 91' '82 89'
l2read 5 '81 91' '82 89'
: >"$T/log"
once_full "$T/run/old-vlans"
run 0 daemon --passes 790
if rg; then
	has '^0 85$' "$T/run/old-vlans" # written by a later pass
	has '^REBOOT ADVISED: the OLT moved the LAN port from VLAN 85; the LAN port stays a member of VLAN 85 until a reboot, which is all it is for \[rebootNeeded@1187710599 reason="oldVlan" need="advised"\]' "$T/out"
else # pf_rtk keeps the switch's VLAN function off: nothing for a reboot to do
	if [ -e "$T/run/old-vlans" ]; then bad "a VLAN left behind"; else ok; fi
	lacks 'REBOOT ADVISED' "$T/out"
	rm -f "$T/run/old-vlans.tmp"
fi
l2reads 5
l2change 1
has 'vlanRules@1187710599 old="C-VID 82 -> PON 85, C-VID 81 -> PON 91" new="C-VID 82 -> PON 89, C-VID 81 -> PON 91"\]' "$T/out"
has '^VLAN CHANGED by the OLT: its rules for the LAN port were: C-VID 82 -> PON 85, C-VID 81 -> PON 91; now: C-VID 82 -> PON 89, C-VID 81 -> PON 91 ' "$T/out"
rm -f "$R"/fake/omci-l2.r*
# one odd scan (the OLT provisions anew): nothing
l2rules '81 91' '82 89'
l2read 3
run 0 daemon --passes 200
l2change 0
# an O5 loss right after it, and a scan too early after O5: not two in a row
l2read 4
FAKE_PON_OUT='195 30' run 0 daemon --passes 230
has 'PON state .*O5.* -> .*O1' "$T/out"
l2change 0
rm -f "$R"/fake/omci-l2.r*
# rules gone altogether; a dump that was not read says nothing of the
# rules: three in a row are a fault of their own, a read one ends it
rm -f "$R/fake/omci-l2"
run 0 daemon --passes 70
l2change 0
lacks 'rulesUnread' "$T/out"
run 0 daemon --passes 160
l2change 0
has "^FAULT: the OLT's VLAN rules cannot be read: 3 scans in a row or more got no whole dump from /proc/omci/l2; .*reason=\"rulesUnread\"" "$T/out"
l2rules '81 91' '82 89'
mv "$R/fake/omci-l2" "$R/fake/omci-l2.r4"
run 0 daemon --passes 230
has 'problem@1187710599 reason="rulesUnread"' "$T/out"
has 'problemCleared@1187710599 reason="rulesUnread"' "$T/out"
l2change 0
rm -f "$R"/fake/omci-l2.r*
l2rules
run 0 daemon --passes 130
l2change 1
has 'old="C-VID 81 -> PON 91, C-VID 82 -> PON 89" new="no rule"' "$T/out"
# more rules than odi keeps: said, once
i=1
set --
while [ $i -le 34 ]; do
	set -- "$@" "$((100 + i)) $((200 + i))"
	i=$((i + 1))
done
l2rules "$@"
run 0 daemon --passes 130
if [ "$(grep -c 'the OLT gives the LAN port more than 32 different VLAN rules: ' "$T/out")" = 1 ]; then ok; else bad "want 1 vlanScan line"; cat "$T/out" >&2; fi
# another boot: the PON VID differs from the one kept
rm -f "$T/run/omci-l2-base"
echo 91 >"$T/cfg/odi.pvid"
l2rules '81 91'
run 0 daemon --passes 50
l2change 0
rm -f "$T/run/omci-l2-base"
l2rules '81 92'
run 0 daemon --passes 130
l2change 1
has 'old="PON 91 (in an earlier boot)" new="C-VID 81 -> PON 92"' "$T/out"
has '^92$' "$T/cfg/odi.pvid"
rm -f "$T/run/omci-l2-rules"

# several rules for the LAN port: listed, no suggestion
l2rules '81 91' '82 85'
run 0 daemon --passes 20
has '^odi daemon: vlan auto: OLT has 2 upstream rules for the LAN port: C-VID 81 -> PON 91 (rule 128), C-VID 82 -> PON 85 (rule 130)$' "$T/out"
run 0 show status
has '^vlan        auto: OLT has 2 upstream rules for the LAN port: C-VID 81 -> PON 91 (rule 128), C-VID 82 -> PON 85 (rule 130)$' "$T/out"
lacks 'untagged router possible' "$T/out"
# the VID of every action that sets one: the copies and the internal VID
# too; Transparent sends the frame's own
l2rules '81 91 Copy from 1st tag' '82 85 Copy from 2nd tag' '- 88 Assign from internal VID' \
	'83 0 Transparent'
run 0 daemon --passes 20
has '^odi daemon: vlan auto: OLT has 4 upstream rules for the LAN port: C-VID 81 -> PON 91 (rule 128), C-VID 82 -> PON 85 (rule 130), untagged -> PON 88 (rule 132), C-VID 83 -> PON as is (rule 134)$' "$T/out"
# untagged on the LAN already: no suggestion
l2rules '- 91'
run 0 daemon --passes 20
run 0 show status
has '^vlan        auto: OLT expects untagged on LAN (rule 128 -> PON 91)$' "$T/out"
lacks 'untagged router possible' "$T/out"
# no rule for the LAN port
l2rules
run 0 daemon --passes 20
has '^odi daemon: vlan auto: no upstream OLT rule for the LAN port$' "$T/out"
run 0 show status
has '^vlan        auto: no upstream OLT rule for the LAN port$' "$T/out"
# the same rules again, later: read again, not said again
: >"$T/log"
run 0 daemon --passes 50
if [ "$(grep -c '^read /proc/omci/l2$' "$T/log")" = 2 ]; then ok; else bad "want 2 reads in 50 s"; fi
lacks 'odi daemon: vlan auto:' "$T/out"
# vlan.mode pvid: the rule omci_app's manual rewrite leaves, as a stick
# printed it (untagged on UNI 0 -> VID 91, rule 255), and what is not it;
# vlan.* is the booted config's
run 0 set vlan.mode pvid
run 0 set vlan.vid 91
run 0 config apply
reboot
run 0 init
L2_FIRST=255 l2rules '- 91'
run 0 daemon --passes 20
has '^odi daemon: vlan pvid: upstream untagged UNI 0 -> VID 91 (rule 255)$' "$T/out"
run 0 show status
has '^vlan        pvid: upstream untagged UNI 0 -> VID 91 (rule 255)$' "$T/out"
run 0 probe
has '^vlan: upstream untagged UNI 0 -> VID 91 (rule 255)$' "$T/out"
L2_FIRST=255 l2rules '81 91'
run 0 daemon --passes 20
has '^odi daemon: vlan pvid: upstream C-VID 81 UNI 0 -> VID 91 (rule 255); not the manual PVID rule: want untagged -> VID 91$' "$T/out"
l2rules
run 0 daemon --passes 20
has '^odi daemon: vlan pvid: no upstream rule for the LAN port; want untagged -> VID 91$' "$T/out"
run 0 set vlan.mode auto
run 0 unset vlan.vid
run 0 config apply
reboot
run 0 init

# -- vlan.mode pvid, vlan.vid 0 (pvid.h): the VID is the OLT's own
# rule's. Synthetic rules for each manual PVID omci_app has
# (fake/iotvlan): off, the OLT's base rule from ME 84 (ME 171 detached:
# C-VID <vid>, as is, rule 128); on, the manual rule (untagged -> VID,
# rule 255) when the OLT's VID is that one, else no rule for the LAN
# port.
l2as() { # <iotvlan> [<rule>...]: the rules under that manual PVID
	l2n=$1
	shift
	l2rules "$@"
	mv "$R/fake/omci-l2" "$R/fake/omci-l2.$l2n"
}
pvsends() { grep '^iotvlancfg ' "$T/log" | tr '\n' ,; }
rm -f "$R/fake/omci-l2" "$T/run/omci-l2-rules" "$T/cfg/odi.pvid"
l2as off '91 0 Transparent'
L2_FIRST=255 l2as 91 '- 91'
run 0 set vlan.mode pvid
run 0 config apply
reboot
run 0 init
# nothing learned yet: omci_app starts with the manual PVID off
has '^omci_restart .* -iot_vt 0 -iot_vm 255 -iot_vid 65535 -iot_pri 255' "$T/log"
run 0 show status
has '^pvid        no vid yet: manual PVID off until the OLT.s rule is read$' "$T/out"
# omci_app refuses the message: nothing changes, nothing is kept
: >"$T/log"
FAKE_OMCI_SEND_FAIL=1 run 0 daemon --passes 25
has "^odi daemon: pvid: omci_app.s manual PVID not changed: $(printf '%s' 'Resource temporarily unavailable')$" "$T/out"
absent "$T/cfg/odi.pvid"
if [ -z "$(pvsends)" ]; then ok; else bad "pvid send failure: $(pvsends)"; fi
# the OLT's own rules, with no suggestion of the mode in use
has '^odi daemon: vlan pvid: manual PVID off, the OLT.s own rules: OLT expects C-VID 91 on LAN (rule 128 -> PON as is)$' "$T/out"
# learned from the first scan, set live, checked, kept for the next boot
run 0 daemon --passes 40
if [ "$(pvsends)" = "iotvlancfg type 1 mode 1 pri 0 vid 91," ]; then ok; else bad "pvid learn: $(pvsends)"; fi
has '^odi daemon: pvid: omci_app.s manual PVID set to VID 91$' "$T/out"
has '^odi daemon: vlan pvid: upstream untagged UNI 0 -> VID 91 (rule 255)$' "$T/out"
has 'the OLT.s rule for the LAN port gives VID 91 (rule 128): odi has set it' "$T/out"
lacks 'reason="inEffect"' "$T/out"
has 'vlanVid@1187710599 reason="learned" vid="91" olt="91" from="0" rule="128"' "$T/out"
has '^odi daemon: pvid: vid 91 (from the OLT, rule 128)$' "$T/out"
has '^91$' "$T/cfg/odi.pvid"
run 0 show status
has '^pvid        vid 91 (from the OLT, rule 128)$' "$T/out"
run 0 probe
has '^pvid: vid 91 (from the OLT, rule 128)$' "$T/out"
# the next boot starts with it: a rule that is there changes nothing
reboot
run 0 init
has '^omci_restart .* -iot_vt 1 -iot_vm 1 -iot_vid 91 -iot_pri 0' "$T/log"
run 0 show status
has '^pvid        vid 91 (from the OLT earlier; not read yet)$' "$T/out"
: >"$T/log"
run 0 daemon --passes 40
if [ -z "$(pvsends)" ]; then ok; else bad "pvid in place: $(pvsends)"; fi
run 0 show status
has '^pvid        vid 91 (from the OLT)$' "$T/out"
# the OLT moves to 92: omci_app's rule for 91 is gone. A firmware trial's
# guard holds the change, and status says so
l2as off '92 0 Transparent'
l2as 91
L2_FIRST=255 l2as 92 '- 92'
printf 'state=armed\n' >"$T/run/trial-guard"
: >"$T/log"
run 0 daemon --passes 90
if [ -z "$(pvsends)" ]; then ok; else bad "pvid under the trial guard: $(pvsends)"; fi
has 'vlanVid@1187710599 reason="waiting"' "$T/out"
run 0 show status
has '^pvid        vid 91: its rule is missing; a change waits for the trial guard$' "$T/out"
rm -f "$T/run/trial-guard"
# then: two scans without it, the manual PVID off, the OLT's rule read,
# 92 set, checked and kept
: >"$T/log"
run 0 daemon --passes 90
if [ "$(pvsends)" = "iotvlancfg type 0 mode 255 pri 255 vid 65535,iotvlancfg type 1 mode 1 pri 0 vid 92," ]; then ok
else bad "pvid change: $(pvsends)"; fi
has '^odi daemon: pvid: omci_app.s manual PVID off, to read the OLT.s rule$' "$T/out"
has 'VLAN CHANGED by the OLT: its rule for the LAN port now gives VID 92 (rule 128), not 91; odi has set VID 92 and checks it next' "$T/out"
has 'reason="inEffect" vid="92" olt="92" from="91" rule="128"\]' "$T/out"
has '^VLAN CHANGE in effect: the OLT moved the LAN port from VID 91 to 92, ' "$T/out"
has 'reason="learned" vid="92" olt="92" from="91" rule="128"' "$T/out"
has '^92$' "$T/cfg/odi.pvid"
run 0 show status
has '^pvid        vid 92 (from the OLT, rule 128)$' "$T/out"
# in steady O5: missing 600 s after the last scan, looked at again 60 s
# later, then the cycle
l2as off '93 0 Transparent'
L2_FIRST=255 l2as 93 '- 93'
l2rules
mv "$R/fake/omci-l2" "$R/fake/omci-l2.r4"
cp "$R/fake/omci-l2.r4" "$R/fake/omci-l2.r5"
run 0 daemon --passes 820
has 'reason="learned" vid="93" olt="93" from="92"' "$T/out"
has 'reason="inEffect" vid="93" olt="93" from="92"' "$T/out"
if rg; then
	has '^REBOOT ADVISED: the OLT moved the LAN port from VLAN 92 to 93; the LAN port stays a member of VLAN 92 until a reboot' "$T/out"
else
	lacks 'REBOOT ADVISED' "$T/out"
fi
rm -f "$R"/fake/omci-l2.r*
# back to 92 for the next one
l2as off '92 0 Transparent'
l2as 93
run 0 daemon --passes 90
has '^92$' "$T/cfg/odi.pvid"
# learned, but the write fails: made again after the next scan
rm "$T/cfg/odi.pvid"
reboot
run 0 init
once_full "$T/cfg/odi.pvid"
run 0 daemon --passes 60
has 'keeping VID 92 in .*/odi.pvid: No space left' "$T/out"
has '^92$' "$T/cfg/odi.pvid"
# a VID that does not take effect: said once, then no change this boot
l2as off '93 0 Transparent'
l2as 92
l2as 93
: >"$T/log"
run 0 daemon --passes 1300
if [ "$(pvsends)" = "iotvlancfg type 0 mode 255 pri 255 vid 65535,iotvlancfg type 1 mode 1 pri 0 vid 93," ]; then ok
else bad "pvid not applied: $(pvsends)"; fi
if [ "$(grep -c 'reason="notApplied"' "$T/out")" = 1 ]; then ok; else bad "want 1 notApplied event"; fi
has '^REBOOT REQUIRED: VID 93 (from the OLT) was set but the LAN port has no rule for it: no service on it; .*reason="vlan" need="required"' "$T/out"
has '^odi daemon: pvid: vid 93 (from the OLT, rule 128): did not take effect; used from the next boot$' "$T/out"
has '^93$' "$T/cfg/odi.pvid"
# pinned: kept; the OLT's other VID is said once, and read again at most
# every 600 s
run 0 set vlan.vid 91
run 0 config apply
reboot
run 0 init
has '^omci_restart .* -iot_vid 91 ' "$T/log"
l2as off '92 0 Transparent'
l2as 91
: >"$T/log"
run 0 daemon --passes 800
if [ "$(grep -c '^odi daemon: pvid: omci_app.s manual PVID off' "$T/out")" = 2 ]; then ok; else bad "pinned: want 2 learning cycles in 800 s: $(grep "pvid:" "$T/out")"; fi
if [ "$(grep -c 'reason="mismatch"' "$T/out")" = 1 ]; then ok; else bad "pinned: want 1 mismatch event"; fi
has 'VLAN FAULT: vlan.vid 91 is pinned, but the OLT.s rule for the LAN port gives VID 92 (rule 128): no service until vlan.vid is 92, or 0 to follow the OLT \[' "$T/out"
lacks 'vlanVidNormal' "$T/out"
lacks 'vid 92$' "$T/log"
has '^93$' "$T/cfg/odi.pvid"
run 0 show status
has '^pvid        vid 91 (pinned; OLT now says 92, rule 128)$' "$T/out"
L2_FIRST=255 l2as 91 '- 91'
run 0 daemon --passes 40
run 0 show status
has '^pvid        vid 91 (pinned; OLT agrees)$' "$T/out"
# the OLT moves back while the fault holds: cleared
l2as 91
L2_FIRST=255 l2rules '- 91'
mv "$R/fake/omci-l2" "$R/fake/omci-l2.r5"
run 0 daemon --passes 125
has 'reason="mismatch"' "$T/out"
has 'vlanVidNormal@1187710599 vid="91" olt="91" after="[0-9]*"\]' "$T/out"
has '^VLAN fault cleared after [0-9]*s: the LAN port has the rule for VID 91 again' "$T/out"
rm -f "$R"/fake/omci-l2.r*
# the OLT gives several VIDs: the one known stays, said once
run 0 unset vlan.vid
run 0 config apply
echo 91 >"$T/cfg/odi.pvid"
reboot
run 0 init
l2as off '91 0 Transparent' '85 0 Transparent'
l2as 91
: >"$T/log"
run 0 daemon --passes 90
if [ "$(pvsends)" = "iotvlancfg type 0 mode 255 pri 255 vid 65535,iotvlancfg type 1 mode 1 pri 0 vid 91," ]; then ok
else bad "pvid unresolved: $(pvsends)"; fi
if [ "$(grep -c 'reason="unresolved"' "$T/out")" = 1 ]; then ok; else bad "want 1 unresolved event"; fi
has 'VLAN FAULT: no single usable VID for the LAN port from the OLT: the OLT.s rules give 2 VIDs; odi keeps VID 91 \[' "$T/out"
run 0 show status
has '^pvid        vid 91 (kept: the OLT.s rules give 2 VIDs)$' "$T/out"
has '^91$' "$T/cfg/odi.pvid"
# ... and none known: the manual PVID stays off
rm -f "$T/cfg/odi.pvid"
reboot
run 0 init
: >"$T/log"
run 0 daemon --passes 60
if [ -z "$(pvsends)" ]; then ok; else bad "pvid unresolved, none known: $(pvsends)"; fi
run 0 show status
has '^pvid        no vid (the OLT.s rules give 2 VIDs; manual PVID off)$' "$T/out"
absent "$T/cfg/odi.pvid"
run 0 set vlan.mode auto
run 0 config apply
reboot
run 0 init
run 0 show status
lacks '^pvid ' "$T/out"
rm -f "$R/fake/omci-l2.off" "$R/fake/omci-l2.91" "$R/fake/omci-l2.92" "$R/fake/omci-l2.93"
rm -f "$R/fake/omci-l2" "$T/run/omci-l2-rules"

# -- br0's port (pin.h): omci_app's mib_EthUni runs `brctl delif br0
# eth0.2` when the OLT sets the PPTP UNI to bridged, which leaves br0
# with no port. The daemon checks every pass (1 s) and adds it back,
# with br0's MAC, and says when (uptime) and how often (show status).
reboot
run 0 init
run 0 show status
has '^br0 port    '"$LAN"' ok$' "$T/out"
absent "$T/run/br0-readds"
run 0 probe
has '^pin br0 port '"$LAN"': ok (brport=yes promisc=yes flags=0x1103, re-added 0 times)$' "$T/out"
if rg; then
	# what omci_app wrote to RG, when RG has the file: absent here, as on
	# the 2IY3; another error is unreadable
	has '^pin hybrid_pptp_portmask: absent$' "$T/out"
	mkdir -p "$R/proc/rg"
	ln -s hybrid_pptp_portmask "$R/proc/rg/hybrid_pptp_portmask" # ELOOP
	run 0 probe
	has '^pin hybrid_pptp_portmask: unreadable (' "$T/out"
	rm -f "$R/proc/rg/hybrid_pptp_portmask"
	mkdir -p "$R/proc/rg" "$R/fake"
	echo 5 >"$R/proc/rg/hybrid_pptp_portmask"
	run 0 probe
	has '^pin hybrid_pptp_portmask: 5$' "$T/out"
	rm -rf "$R/proc/rg"
else
	lacks 'hybrid_pptp_portmask' "$T/out"
fi
# gone before the daemon's first pass: added back at once
: >"$R/fake/brport-gone"
run 0 show status
has '^br0 port    '"$LAN"' missing$' "$T/out"
: >"$T/log"
run 0 daemon --passes 1
has '^bridge br0 '"$LAN"' mac 00:e0:4c:86:70:01$' "$T/log"
lacks '^setmac ' "$T/log"
has '^odi daemon: uptime [0-9]*\.[0-9][0-9] s: '"$LAN"' had left br0, so the stick.s address did not answer; added it back (time 1 since boot): '"$LAN"' brport=yes promisc=yes \[reassert@1187710599 what="br0Port" count="1"\]$' "$T/out"
absent "$R/fake/brport-gone"
has '^1$' "$T/run/br0-readds"
run 0 show status
has '^br0 port    '"$LAN"' ok (re-added 1 time)$' "$T/out"
# there: nothing done
: >"$T/log"
run 0 daemon --passes 5
lacks '^bridge \|^setmac ' "$T/log"
lacks "$LAN" "$T/out"
# The port's MAC is no longer br0's: set back before the add, or br0
# would stop receiving unicast (dp_rg.c)
mkdir -p "$R/sys/class/net/$LAN"
echo 02:00:00:00:00:99 >"$R/sys/class/net/$LAN/address"
: >"$R/fake/brport-gone"
: >"$T/log"
run 0 daemon --passes 1
has "^odi daemon: $LAN's MAC 02:00:00:00:00:99 is not br0's (00:e0:4c:86:70:01): set to br0's$" "$T/out"
has '^setmac '"$LAN"' 00:e0:4c:86:70:01$' "$T/log"
if grep -n '^setmac '"$LAN"'\|^bridge br0 '"$LAN" "$T/log" | head -1 | grep -q setmac; then ok; else bad "$LAN's MAC is set before the add"; cat "$T/log" >&2; fi
has '(time 2 since boot): '"$LAN"' brport=yes promisc=yes ' "$T/out"
rm -rf "${R:?}/sys"
# the add fails: said at the 1st, 2nd and 4th failure, show status says
# the port is missing
: >"$R/fake/brport-gone"
: >"$T/log"
FAKE_ADDIF_FAIL=1 run 0 daemon --passes 4
if [ "$(grep -c "^bridge br0 $LAN " "$T/log")" = 4 ]; then ok; else bad "want 4 tries"; cat "$T/log" >&2; fi
if [ "$(grep -c "$LAN is not a port of br0 and could not be added back: add the port: Invalid argument" "$T/out")" = 3 ]; then ok; else bad "want 3 failure lines"; cat "$T/out" >&2; fi
has '(4 failed tries)$' "$T/out"
run 0 show status
has '^br0 port    '"$LAN"' missing (re-added 2 times)$' "$T/out"
# back, but not promiscuous: said
: >"$T/log"
FAKE_NOPROMISC=1 run 0 daemon --passes 1
has '^odi daemon: '"$LAN"' is back in br0 but not promiscuous (flags 0x1003)$' "$T/out"
# omci_app's delif while the daemon runs (its first pass, over once
# run/attention is there, finds the port): added back within a pass
: >"$T/log"
rm -f "$T/run/attention"
ODI_DAEMON_TICK_MS=20 "$ODI" daemon --passes 2000 >"$T/out" 2>&1 </dev/null 9>&- &
dpid=$!
i=0
while [ ! -e "$T/run/attention" ] && [ $i -lt 200 ]; do
	sleep 0.1
	i=$((i + 1))
done
: >"$R/fake/brport-gone"
while ! grep -q 'added it back' "$T/out" && [ $i -lt 400 ]; do
	sleep 0.1
	i=$((i + 1))
done
sleep 0.3 # passes in which it must not be added again
kill $dpid
wait $dpid
has 'added it back (time 4 since boot): '"$LAN"' brport=yes promisc=yes ' "$T/out"
absent "$R/fake/brport-gone"
if [ "$(grep -c "^bridge br0 $LAN " "$T/log")" = 1 ]; then ok; else bad "want 1 re-add"; cat "$T/log" >&2; fi
# signal without sync: CDR reset every 2 s, logged once per episode
FAKE_NOSYNC=1 run 0 daemon --passes 4
has 'resetting the SerDes CDR' "$T/out"
if [ "$(grep -c 'set 11325 len' "$T/log")" = 2 ]; then ok; else bad "want 2 CDR resets"; cat "$T/log" >&2; fi
if [ "$(grep -c 'resetting' "$T/out")" = 1 ]; then ok; else bad "CDR reset logged more than once"; fi
run 0 set pon.cdr_reset false
run 0 config apply
: >"$T/log"
FAKE_NOSYNC=1 run 0 daemon --passes 4
lacks 'set ' "$T/log"
# omci_app gone: restarted after two checks (10 s)
: >"$T/log"
FAKE_OMCI=0 run 0 daemon --passes 9
lacks 'omci_restart' "$T/log"
FAKE_OMCI=0 run 0 daemon --passes 10
has 'omci_app is not running' "$T/out"
has 'omci_restart /bin/omci_app -s ABCD12345678 ' "$T/log"
if [ "$(grep -c omci_restart "$T/log")" = 1 ]; then ok; else bad "want one restart"; fi
# at most once a minute
: >"$T/log"
FAKE_OMCI=0 run 0 daemon --passes 40
if [ "$(grep -c omci_restart "$T/log")" = 1 ]; then ok; else bad "restarted more than once a minute"; fi
# a reboot-class apply waits for the reboot: a restart (supervision, PON
# stall recovery) runs omci_app as this boot started it (booted.toml),
# not from applied.toml; the flash shim and show answer the same
run 0 set identity.gpon_sn WXYZ00000009
run 0 set vlan.mode pvid
run 0 set vlan.vid 91
run 0 config apply
has 'gpon_sn = "WXYZ00000009"' "$T/run/applied.toml"
: >"$T/log"
FAKE_OMCI=0 run 0 daemon --passes 10
has 'omci_restart /bin/omci_app -s ABCD12345678 .*-iot_vt 0 ' "$T/log"
lacks 'WXYZ00000009' "$T/log"
lacks '^bind ' "$T/log"
fl get GPON_SN
has '^GPON_SN=ABCD12345678$' "$T/out"
run 0 show omci
has ' -s ABCD12345678 ' "$T/out"
run 0 show status
has '^reboot      needed for: identity.gpon_sn vlan.mode vlan.vid $' "$T/out"
# from the next boot on, the new values
reboot
run 0 init
has 'omci_restart /bin/omci_app -s WXYZ00000009 .*-iot_vid 91 ' "$T/log"
fl get GPON_SN
has '^GPON_SN=WXYZ00000009$' "$T/out"
run 0 show status
lacks '^reboot ' "$T/out"
run 0 set identity.gpon_sn ABCD12345678
run 0 set vlan.mode auto
run 0 unset vlan.vid
run 0 config apply
reboot
run 0 init
# storm control re-asserted when OMCI turned it off
: >"$T/log"
FAKE_STORM_OFF=1 run 0 daemon --passes 10
lacks 'storm-control' "$T/out"
run 0 set switch.enforce_storm_control true
run 0 config apply
: >"$T/log"
FAKE_STORM_OFF=1 run 0 daemon --passes 10
has 'storm control: 6 settings in the switch differed from switch.storm_control; written again (time 1 since' "$T/out"
has 'set 12729 len 64' "$T/log"
# ... and when OMCI moved a port's meter index or changed the meter's
# rate (Calix: 0 kbps), not only the enables (the fake also reads
# multicast on for lan and pon, which odi leaves off: 2 more)
: >"$T/log"
FAKE_STORM_IDX=5 run 0 daemon --passes 10
has 'storm control: 8 settings in the switch differed' "$T/out"
has 'set 12725 len 64' "$T/log"
: >"$T/log"
FAKE_METER_RATE=0 run 0 daemon --passes 10
has 'storm control: 3 settings in the switch differed' "$T/out"
has 'set 12729 len 64' "$T/log"
# the learning limit re-asserted when OMCI changed it (the fake's switch
# reads what was set, RG's none, or $FAKE_L2_LIMIT): through RG, or on the
# port itself, which has 1088 for none
if rg; then limit='^set 13239 len 12$' none=''; else limit='^learn limit 32$' none=1088; fi
run 0 set switch.learning_limit 32
run 0 config apply --confirm 5m
run 0 config confirm
: >"$T/log"
run 0 daemon --passes 10
lacks 'learning limit' "$T/out"
run 0 set switch.enforce_mac_table true
run 0 config apply
: >"$T/log"
if [ "$none" ]; then export FAKE_L2_LIMIT="$none"; fi
run 0 daemon --passes 10
unset FAKE_L2_LIMIT
has "MAC table: the learning limit on the LAN port differed from switch.learning_limit (32); written again" "$T/out"
has "$limit" "$T/log"
if rg; then lacks 'set 1082[0-9] len 516' "$T/log"; else lacks '^set 13' "$T/log"; fi
: >"$T/log"
FAKE_L2_LIMIT=32 run 0 daemon --passes 10
lacks 'learning limit' "$T/out"
lacks "$limit" "$T/log"
run 0 unset switch.enforce_mac_table
run 0 unset switch.learning_limit
run 0 config apply --confirm 5m
run 0 config confirm
# host.sds_mode = auto (the default): the host SerDes search (sds.h; its
# order, times and hosts are unit_sds.c's). The fake host links in
# $FAKE_HOST_MODE and only locks the SerDes in $FAKE_HOST_LOCK; the
# daemon's clock is 2 s every other pass.
mkdir -p "$T/auto"
printf '[host]\nsds_mode = "sgmii-mac"\n' >"$T/auto/odi.toml"
export ODI_CONFIG_DIR="$T/auto" ODI_RUN_DIR="$T/auto/run"
sds() { # a boot's daemon, without odi init's word
	rm -rf "${T:?}/auto/run"
	: >"$T/log"
	run 0 daemon --passes "$1"
}
steps() { grep -o 'lan_sds_cfg [0-9]' "$T/log" | cut -d' ' -f2 | tr -d '\n'; }
is_steps() { if [ "$(steps)" = "$1" ]; then ok; else bad "$2: $(steps), want $1"; cat "$T/out" >&2; fi; }
FAKE_HOST_MODE=7 sds 70
is_steps '' "a fixed mode stays"
lacks 'reg get 0xbb021a78' "$T/log"
absent "$T/auto/odi.sds"
: >"$T/auto/odi.toml"
# nothing kept, a 1G host without auto-negotiation: each mode is written
# once, 0 never, and 7 is kept after three minutes
FAKE_HOST_MODE=7 sds 80
is_steps 61347 "the first search"
has 'host SerDes: no link in 2500base-x (6) (port up, SerDes status 0x00000100, 0 frames): trying 1000base-x (1) for 21 s (the search)' "$T/out"
has 'host SerDes: no link in 1000base-x (1) (port down, 0 frames): trying sgmii-mac (3) for 21 s (the search)' "$T/out"
has 'host SerDes: link up in sgmii-force (7), from the search (port up, SerDes status 0x00000111, ' "$T/out"
absent "$T/auto/odi.sds"
# 1 and 3 undo what a forced mode before them left: the MAC force, 2.5G's
# line rate (bit 19 alone; not there after a 7), and boa's 0x021808
order=$(grep -o 'lan_sds_cfg [0-9]\|force state [01]\|reg set 0x[0-9a-f]* 0x[0-9a-f]*' "$T/log" | sed 's/.*lan_sds_cfg //; s/reg set 0xbb//' | tr '\n' ,)
if [ "$order" = "6,1,force state 0,02d8b8 0x00000005,021808 0x000070e0,3,force state 0,021808 0x000070e0,4,7," ]; then ok; else bad "register writes: $order"; fi
FAKE_HOST_MODE=7 sds 262
has 'host SerDes: sgmii-force (7) linked for 180 s: kept for the next boot' "$T/out"
has '^sgmii-force$' "$T/auto/odi.sds"
# the next boot: odi init writes 6, and the short try counts from there
rm -rf "${T:?}/auto/run"
: >"$T/log"
printf '[identity]\ngpon_sn = "WXYZ00000001"\n' >"$T/auto/odi.toml"
run 0 init
is_steps 6 "odi init's mode"
has 'odi init:   host SerDes: 2500base-x (6) for 5 s: the 2.5G try; kept from an earlier boot: sgmii-force' "$T/out"
run 0 show status
has '^host serdes 1000base-x (1), configured auto, searching; kept for the next boot: sgmii-force$' "$T/out"
: >"$T/log"
FAKE_HOST_MODE=7 run 0 daemon --passes 40
is_steps 7 "the kept mode after the try"
has 'trying sgmii-force (7) for 21 s (the mode an earlier boot kept)' "$T/out"
has 'link up in sgmii-force (7), from the mode an earlier boot kept' "$T/out"
run 0 show status
has '^host serdes .*, configured auto, linked; kept for the next boot: sgmii-force$' "$T/out"
# a daemon started again goes on with the mode that runs
: >"$T/log"
FAKE_SDS_MODE=7 FAKE_HOST_MODE=7 run 0 daemon --passes 4
has 'link up in sgmii-force (7), from the search' "$T/out"
is_steps '' "a restarted daemon writes no mode"
# time passed since odi init's write is part of the step
rm -rf "${T:?}/auto/run"
run 0 init
awk '{ $4 -= 30000; print }' "$T/auto/run/host-sds" >"$T/c" && mv "$T/c" "$T/auto/run/host-sds"
: >"$T/log"
FAKE_HOST_MODE=7 run 0 daemon --passes 2
is_steps 7 "a late daemon ends the try at once"
# the kept 2.5G mode comes first; no try with host.sds_try_2g5 = 0
echo hisgmii-phy >"$T/auto/odi.sds"
rm -rf "${T:?}/auto/run"
: >"$T/log"
run 0 init
is_steps 4 "a kept 2.5G mode"
echo sgmii-mac >"$T/auto/odi.sds"
printf '[identity]\ngpon_sn = "WXYZ00000001"\n[host]\nsds_try_2g5 = 0\n' >"$T/auto/odi.toml"
rm -rf "${T:?}/auto/run"
: >"$T/log"
run 0 init
is_steps 3 "no try"
# garbage in odi.sds: said, ignored, replaced when a mode has held
echo mode6 >"$T/auto/odi.sds"
: >"$T/auto/odi.toml"
printf '[identity]\ngpon_sn = "WXYZ00000001"\n' >"$T/auto/odi.toml"
rm -rf "${T:?}/auto/run"
run 0 init
has 'odi init:   .*/odi.sds holds no mode of the search: ignored' "$T/out"
has 'kept from an earlier boot: none' "$T/out"
run 0 show status
has 'kept for the next boot: unusable odi.sds' "$T/out"
FAKE_HOST_MODE=1 run 0 daemon --passes 220
has '^1000base-x$' "$T/auto/odi.sds"
# a write that fails is made again: the run file's 2 s later, odi.sds after
# as long a link again
rm -rf "$T/auto/odi.sds" "${T:?}/auto/run"
run 0 init
rm "$T/auto/run/host-sds"
once_full "$T/auto/run/host-sds"
FAKE_HOST_DOWN=1 run 0 daemon --passes 4
if [ "$(grep -c 'odi daemon: .*/host-sds: No space left' "$T/out")" = 1 ]; then ok; else bad "host-sds: want 1 line"; fi
exists "$T/auto/run/host-sds"
once_full "$T/auto/odi.sds"
FAKE_HOST_MODE=1 run 0 daemon --passes 420
has 'host SerDes: keeping 1000base-x in .*/odi.sds: No space left' "$T/out"
has '^1000base-x$' "$T/auto/odi.sds"
# without the config partition nothing is kept
rm -rf "$T/auto/odi.sds" "${T:?}/auto/run"
mkdir -p "$T/auto/run"
echo 1 >"$T/auto/run/config-unmounted"
FAKE_HOST_MODE=1 run 0 daemon --passes 220
has 'host SerDes: keeping 1000base-x in .*/odi.sds: ' "$T/out"
absent "$T/auto/odi.sds"
: >"$T/auto/odi.toml"
# 7 kept, and a host that waits for auto-negotiation: SerDes link without
# a frame is no link, and the search reaches 1
echo sgmii-force >"$T/auto/odi.sds"
FAKE_HOST_MODE=1 FAKE_HOST_LOCK=7 sds 70
is_steps 6761 "a host that negotiates"
has 'no link in sgmii-force (7) (port up, SerDes status 0x00000111, 0 frames)' "$T/out"
has 'link up in 1000base-x (1), from the search' "$T/out"
# a host that never sends: a round, then its mode is held
rm -f "$T/auto/odi.sds"
FAKE_HOST_MODE=7 FAKE_QUIET=1 sds 300
is_steps 61347 "a quiet host"
has 'staying in sgmii-force (7) for 300 s: SerDes link there, but no frames from the host' "$T/out"
run 0 show status
has 'configured auto, SerDes linked, no frames from the host; kept' "$T/out"
absent "$T/auto/odi.sds"
# failed reads are no link; said once, then every 30th in a row
FAKE_REG_FAIL=1 FAKE_HOST_MODE=1 sds 40
has 'the SerDes status register read failed (1 in a row)' "$T/out"
lacks 'failed (2 in a row)' "$T/out"
has 'no link in 2500base-x (6) (port up, SerDes status unreadable, 0 frames)' "$T/out"
has 'register 0xbb02d8b8 read failed: ' "$T/out"
lacks 'link up' "$T/out"
FAKE_LINK_FAIL=1 sds 70
has 'rtk_port_link_get failed (1 in a row)' "$T/out"
has 'no link in 2500base-x (6) (port unreadable, 0 frames)' "$T/out"
is_steps 6134 "steps on a failed read"
# a register write that fails: said, and the search goes on
FAKE_REGSET_FAIL=1 FAKE_HOST_DOWN=1 sds 40
has 'odi daemon: rtk_port_macForceAbilityState_set failed: .*; register 0xbb021808 = 0x70e0 failed: ' "$T/out"
is_steps 613 "steps on a failed write"
# linked in 1 with the port up over a SerDes without link: port 0 off and
# on, once in 61 s (two register reads a check)
printf '[host]\nsds_try_2g5 = 0\n' >"$T/auto/odi.toml"
FAKE_SDS_SEQ=uudd sds 64
has 'link up in 1000base-x (1)' "$T/out"
has 'SerDes status 0x00000000: port 0 off and on' "$T/out"
if [ "$(grep -c 'set 11439 len 260' "$T/log")" = 2 ]; then ok; else bad "one port flap"; cat "$T/log" >&2; fi
# a host.* key that forces the MAC is set again after each mode, and
# leaves a 2.5G mode its speed
printf '[host]\nspeed = "100"\n' >"$T/auto/odi.toml"
FAKE_HOST_MODE=7 sds 20
is_steps 61 "host.speed"
has 'host port forced: 2500 Mb/s' "$T/out"
has 'host port forced: 100 Mb/s' "$T/out"
# the key's force is the last word in 1; what auto goes back to is mode
# 1's own state, neither that force nor the 2.5G one of the mode before
FAKE_HOST_MODE=1 sds 40
is_steps 61 "host.speed, linked in 1"
order=$(grep -o 'lan_sds_cfg [0-9]\|force state [01]' "$T/log" | sed 's/.*lan_sds_cfg //' | tr '\n' ,)
if [ "$order" = "6,force state 1,1,force state 0,force state 1," ]; then ok; else bad "host.speed over the search: $order"; fi
has '^0 2 1 ' "$T/auto/run/host-force"
# pon.link_drop holds the port down: no step, no lost link
printf '[pon.link_drop]\nenable = true\ngrace = 1\nhold_down = 0\n[host]\nsds_try_2g5 = 0\n' >"$T/auto/odi.toml"
FAKE_HOST_MODE=1 FAKE_PON_OUT='10 200' ODI_DAEMON_TICK_MS=100 sds 50
has 'link up in 1000base-x (1)' "$T/out"
has 'set 11439 len 260' "$T/log"
lacks 'link lost' "$T/out"
is_steps 1 "the search while the port is held down"
# after it, a forced mode is written again and has to show frames again
echo sgmii-force >"$T/auto/odi.sds"
FAKE_HOST_MODE=7 FAKE_PON_OUT='10 20' ODI_DAEMON_TICK_MS=100 sds 130
is_steps 77 "a forced mode after the port was held down"
has 'the port was held down: sgmii-force (7) again for 21 s' "$T/out"
if [ "$(grep -c 'link up in sgmii-force (7)' "$T/out")" = 2 ]; then ok; else bad "no link after the hold"; cat "$T/out" >&2; fi
rm -f "$T/auto/odi.sds"
# a fixed mode has no search to write it again: the port turned on gets
# the MAC force odi init found, or the host.* key's, without the mode's write;
# the PON stays away, so the port goes on when the daemon stops, whatever the
# passes take (the rest of the drop, second by second: test_link_drop_pass)
port_on() { # <config lines> <force state> <what>
	printf '[identity]\ngpon_sn = "WXYZ00000001"\n[pon.link_drop]\nenable = true\ngrace = 1\nhold_down = 0\n[host]\n%b' "$1" >"$T/auto/odi.toml"
	rm -rf "${T:?}/auto/run"
	run 0 init
	: >"$T/log"
	FAKE_PON_OUT='10 100000' ODI_DAEMON_TICK_MS=100 run 0 daemon --passes 60
	order=$(grep -o 'set 11439\|lan_sds_cfg [0-9]\|force state [01]' "$T/log" | tr '\n' ,)
	if [ "$order" = "set 11439,set 11439,force state $2," ]; then ok; else bad "$3: $order"; cat "$T/out" >&2; fi
}
port_on 'sds_mode = "2500base-x"\n' 1 "a fixed 2.5G mode after the link drop"
port_on 'sds_mode = "sgmii-force"\n' 1 "a fixed sgmii-force after the link drop"
port_on 'sds_mode = "1000base-x"\nspeed = "100"\n' 1 "host.speed after the link drop"
port_on 'sds_mode = "1000base-x"\n' 0 "a mode without force after the link drop"
# a fixed 1000base-x whose register write fails: odi init says so and
# counts it as a failed step
printf '[identity]\ngpon_sn = "WXYZ00000001"\n[host]\nsds_mode = "1000base-x"\n' >"$T/auto/odi.toml"
rm -rf "${T:?}/auto/run"
: >"$T/log"
run 0 init
rm -rf "${T:?}/auto/run"
: >"$T/log"
FAKE_REGSET_FAIL=1 run 1 init
has 'odi init:   register 0xbb021808 = 0x70e0 failed: ' "$T/out"
has 'odi init: done, 1 failure' "$T/out"
has 'write /proc/lan_sds/lan_sds_cfg 1' "$T/log"
export ODI_CONFIG_DIR="$T/cfg" ODI_RUN_DIR="$T/run"
# a --confirm deadline is the daemon's job: it rolls back
run 0 set management.address 10.0.3.1/24
run 0 config apply --confirm 1m
sed 's/^deadline=.*/deadline=1/' "$T/run/confirm" >"$T/c" && mv "$T/c" "$T/run/confirm"
: >"$T/log"
run 0 daemon --passes 5
has 'rolling back' "$T/out"
has 'mgmt 192.168.1.1/24' "$T/log"
absent "$T/run/confirm"
# a MAC trial: omci_app's exit is the confirm's business, not a restart
run 0 set identity.mac 02:11:22:33:44:55
run 0 set identity.mac_key 0123456789abcdef
run 0 config apply --confirm 5m
reboot
run 0 init
has 'trial boot' "$T/out"
: >"$T/log"
FAKE_OMCI=0 run 0 daemon --passes 20
has 'mac_check fail' "$T/out"
sed '/mac_check fail/q' "$T/out" >"$T/before"
lacks 'omci_app is not running' "$T/before"
has '^reboot' "$T/log"
# events: coldStart and the fake's raised SD alarm, in the daemon's log
reboot
run 0 init
: >"$T/log"
run 0 daemon --passes 3
has '^odi daemon started: odi [^ ]*, bank 0, .* after the stick.s boot \[coldStart@1187710599 version="[^"]*" bank="0"\]' "$T/out"
has 'GPON alarm SD (signal degrade) raised, in O5 \[alarmRaised@1187710599 alarm="SD"\]' "$T/out"
if [ "$(grep -c 'alarmRaised' "$T/out")" = 1 ]; then ok; else bad "alarm reported more than once"; fi
# the driver's transmitter alarms, raised by a deactivation: no event; a burst counted: one
FAKE_TX_ALARMS=1 run 0 daemon --passes 3
if [ "$(grep -c 'alarmRaised' "$T/out")" = 1 ]; then ok; else bad "an alarm with no bad burst"; fi
FAKE_TX_ALARMS=1 FAKE_ROGUE='1 0' run 0 daemon --passes 3
has 'GPON alarm TxTooLong raised, in O5 \[alarmRaised@1187710599 alarm="TxTooLong"\]' "$T/out"
lacks 'alarm="TxMismatch"' "$T/out"
lacks 'SNMP agent' "$T/out"
# the agent: needs a community; opens its socket when enabled
run 0 set snmp.enable true
run 1 config apply
has 'snmp.enable needs snmp.community' "$T/out"
run 0 set snmp.community c0mm
run 0 set snmp.port 39161
run 0 config apply
run 0 daemon --passes 2
has 'SNMP agent on udp port 39161' "$T/out"
# link drop on, but O5 never seen since start: the host link stays up
run 0 set pon.link_drop.enable true
run 0 config apply
: >"$T/log"
FAKE_PON=1 run 0 daemon --passes 5
lacks 'set 11439' "$T/log"
lacks 'host link' "$T/out"
lacks 'gponDown' "$T/out"
# PON stall recovery: no action before pon.recovery.stall (60 s at
# least), the state for `odi show pon`, gone when the daemon stops
run 0 show pon
has '^recovery    (odi daemon not running)' "$T/out"
run 0 set pon.recovery.enable true
run 0 config apply
: >"$T/log"
FAKE_PON=3 run 0 daemon --passes 10
lacks 'set 1252[09]\|omci_restart\|omci_send' "$T/log"
lacks 'PON stuck' "$T/out"
absent "$T/run/pon-recovery"
# /metrics: off by default; opens its port when enabled
lacks '/metrics' "$T/out"
run 0 set metrics.enable true
run 0 set metrics.port 39191
run 0 config apply
run 0 daemon --passes 2
has '/metrics on tcp port 39191' "$T/out"

# one daemon at a time
reboot
mkdir -p "$T/run"
sleep 30 &
echo $! >"$T/run/daemon.pid"
run 1 daemon --passes 1
has 'already running' "$T/out"
kill $! 2>/dev/null
wait 2>/dev/null
rm -f "$T/run/daemon.pid"

# -- odi system firmware
run 0 system firmware status
has '^running     bank 0 (mtd4 kernel, mtd5 rootfs)$' "$T/out"
has '^banks       0: yMod.* (running, committed); 1: no valid image$' "$T/out"
head -c 40000 /dev/urandom >"$T/img"
md5=$( (cat "$T/img"; head -c 25536 /dev/zero | tr '\0' '\377') | md5sum | cut -d' ' -f1)
# the build's sidecar manifest (fw/scripts/assemble-rootfs.sh writes it)
manifest() { # <file> [<sed script>]
	sed "${2:-}" >"$1" <<EOF
# odi image manifest
device = "$MODEL_DEVICE"
version = "v1.2-3-gabcdef0"
commit = "0123456789abcdef0123456789abcdef01234567"
build_time = 1765000000
payload_sha256 = "$(printf '%064d' 0)"
image_size = 40000
image_sha256 = "$(sha256sum <"$T/img" | cut -d' ' -f1)"
partition_size = 65536
padded_md5 = "$md5"
EOF
}
manifest "$T/img.manifest"
run 1 system firmware install "$T/img"
has 'manifest' "$T/out"
run 1 system firmware install --manifest "$T/none.manifest" "$T/img"
has 'invalid manifest: .*none.manifest: No such file' "$T/out"
# malformed, incomplete, another device, another partition size: nothing written
cp "$R/dev/mtd7" "$T/mtd7.before"
manifest "$T/m1" 's/^commit = .*/commit = "xyz"/'
run 1 system firmware install --manifest "$T/m1" "$T/img"
has 'invalid manifest: .*malformed' "$T/out"
manifest "$T/m2" '/^padded_md5/d'
run 1 system firmware install --manifest "$T/m2" "$T/img"
has 'invalid manifest: .*no padded_md5' "$T/out"
OTHER=dfp-34x-2iy3
if is_2iy3; then OTHER=dfp-34x-2c3; fi
manifest "$T/m3" "s/^device = .*/device = \"$OTHER\"/"
run 1 system firmware install --manifest "$T/m3" "$T/img"
has "the image is for a $OTHER, this is a $MODEL_DEVICE; nothing written" "$T/out"
manifest "$T/m4" 's/^partition_size = .*/partition_size = 2572288/'
run 1 system firmware install --manifest "$T/m4" "$T/img"
has 'built for a 2572288-byte partition; mtd7 has 65536 bytes; nothing written' "$T/out"
same "$T/mtd7.before" "$R/dev/mtd7"
lacks 'nv.real' "$T/log"
# keys a newer build adds are ignored
manifest "$T/m5" 's/^# odi image manifest$/signature = "later"/'
FAKE_TRYACTIVE=1 run 1 system firmware install --manifest "$T/m5" "$T/img"
has 'already armed' "$T/out"
# a wrong md5: bank 1 written but not armed
manifest "$T/m6" 's/^padded_md5 = .*/padded_md5 = "00000000000000000000000000000000"/'
run 1 system firmware install --manifest "$T/m6" "$T/img"
has 'rootfs verify failed' "$T/out"
has 'boot settings untouched' "$T/out"
lacks 'nv.real' "$T/log"
# not the image the manifest describes
head -c 30000 "$T/img" >"$T/short"
run 1 system firmware install --manifest "$T/img.manifest" "$T/short"
has 'read 30000 bytes, the manifest says 40000' "$T/out"
has 'boot settings untouched' "$T/out"
# too large
head -c 70000 /dev/zero >"$T/big"
manifest "$T/m7" 's/^image_size = .*/image_size = 60000/'
run 1 system firmware install --manifest "$T/m7" "$T/big"
has 'larger than the partition' "$T/out"
# a trial already armed (by us, or by the OLT before odi): refused
FAKE_TRYACTIVE=1 run 1 system firmware install --manifest "$T/img.manifest" "$T/img"
has 'already armed' "$T/out"
# stdin, as in `ssh root@stick odi system firmware install --manifest M < img`
: >"$T/log"
if "$ODI" system firmware install --manifest "$T/img.manifest" <"$T/img" >"$T/out" 2>&1 9>&-; then ok
else bad "firmware install failed"; cat "$T/out" >&2; fi
has "^image v1.2-3-gabcdef0 (commit 0123456789ab), built 2025-12-06 05:46:40 UTC, for $MODEL_DEVICE\$" "$T/out"
has 'writing bank 1 (mtd6 kernel, mtd7 rootfs)' "$T/out"
has "md5 $md5 (want $md5)" "$T/out"
has 'armed: the next boot tries bank 1' "$T/out"
has '^run /bin/nv.real setenv sw_tryactive 1$' "$T/log"
laser_kept 'a firmware install'
same "$R/dev/mtd4" "$R/dev/mtd6"
if head -c 40000 "$R/dev/mtd7" | cmp -s - "$T/img"; then ok; else bad "rootfs not written"; fi
if [ "$(tail -c 25536 "$R/dev/mtd7" | tr -d '\377' | wc -c)" = 0 ]; then ok; else bad "tail not erased"; fi
# odi version: the image's own manifest
sed -n '1,6p' "$T/img.manifest" >"$T/etc-manifest"
ODI_MANIFEST="$T/etc-manifest" run 0 version
has '^image       v1.2-3-gabcdef0$' "$T/out"
has '^commit      0123456789abcdef0123456789abcdef01234567$' "$T/out"
has '^built       2025-12-06 05:46:40 UTC$' "$T/out"
has "^device      $MODEL_DEVICE\$" "$T/out"
ODI_MANIFEST="$T/none" run 1 version
has '^image       no valid manifest' "$T/out"
# commit: nothing to do on the committed bank; after the trial boot, commit it
run 0 system firmware install --commit
has 'already committed' "$T/out"
echo "root=31:7" >"$R/proc/cmdline"
: >"$T/log"
run 0 system firmware install --commit
has '^run /bin/nv.real setenv sw_commit 1$' "$T/log"
rm "$R/fake/sw_commit"
FAKE_RUN_RC=1 run 1 system firmware install --commit
has 'failed' "$T/out"
# install while the running bank (1 here) is not sw_commit (0): bank 0 is the
# one written, so sw_commit is made 1 first
: >"$T/log"
cp "$R/dev/mtd4" "$T/mtd4.before"
cp "$R/dev/mtd5" "$T/mtd5.before"
untouched() { same "$T/mtd4.before" "$R/dev/mtd4"; same "$T/mtd5.before" "$R/dev/mtd5"; lacks '^erase ' "$T/log"; }
# refused without writing: sw_commit is left alone too
run 1 system firmware install --manifest "$T/m4" "$T/img"
run 1 system firmware install --manifest "$T/img.manifest" /dev/null
has 'no image on the input' "$T/out"
has 'boot settings untouched' "$T/out"
FAKE_TRYACTIVE=0 run 1 system firmware install --manifest "$T/img.manifest" "$T/img"
has 'already armed' "$T/out"
lacks 'nv.real' "$T/log"
untouched
# it can't be set (nv fails), or does not stick (nv says it did)
FAKE_RUN_RC=5 run 1 system firmware install --manifest "$T/img.manifest" "$T/img"
has 'cannot set sw_commit to the running bank 1; nothing written' "$T/out"
untouched
FAKE_NV_LOST=1 run 1 system firmware install --manifest "$T/img.manifest" "$T/img"
has 'cannot set sw_commit to the running bank 1; nothing written' "$T/out"
untouched
# the environment can't be read: nothing to confirm it with
cp "$R/proc/mtd" "$T/proc-mtd"
sed '/"env"/d' "$T/proc-mtd" >"$R/proc/mtd"
run 1 system firmware install --manifest "$T/img.manifest" "$T/img"
has 'environment is not readable; nothing written' "$T/out"
cp "$T/proc-mtd" "$R/proc/mtd"
untouched
# set before the first erase; a failure after it says what changed
: >"$T/log"
run 1 system firmware install --manifest "$T/m6" "$T/img"
has '^sw_commit was not the running bank: set to 1$' "$T/out"
has 'bank 0 is not usable now; only sw_commit changed (bank 1 stays)' "$T/out"
case $(grep -E '^(erase|run) ' "$T/log" | head -n 1) in
'run /bin/nv.real setenv sw_commit 1') ok ;;
*) bad "sw_commit not set before the first erase" ;;
esac
# now it is right: left as it is, and not mentioned
: >"$T/log"
run 0 system firmware install --manifest "$T/img.manifest" "$T/img"
lacks 'sw_commit' "$T/out"
lacks 'setenv sw_commit' "$T/log"
has 'armed: the next boot tries bank 0 once; a power cycle after it returns to bank 1' "$T/out"
rm "$R/fake/sw_commit"
# the OLT's own bank changes go nowhere
ln -s "$ODI" "$T/nv"
"$T/nv" setenv sw_tryactive 0 >"$T/out" 2>&1 9>&-
if [ $? = 1 ]; then ok; else bad "nv setenv sw_tryactive not refused"; fi

# -- boot-loop safe mode: three boots in a row that were not healthy
echo "root=31:5" >"$R/proc/cmdline"
reboot
rm -f "$T/cfg/odi.boots" "$T/run/safe-mode"
printf '[identity]\ngpon_sn = "ABCD12345678"\n[management]\naddress = "10.9.9.9/24"\n[log]\ntargets = ["192.0.2.7"]\n[system]\nhostname = "edge-1"\n' >"$T/cfg/odi.toml"
for _ in 1 2 3; do
	reboot
	: >"$T/log"
	KEEP_BOOTS=1 run 0 init
	lacks 'SAFE MODE' "$T/out"
	has '^write /proc/sys/kernel/hostname edge-1$' "$T/log"
done
has '^3$' "$T/cfg/odi.boots"
reboot
: >"$T/log"
KEEP_BOOTS=1 run 0 init
has 'SAFE MODE: 3 boots in a row were not healthy' "$T/out"
has 'SAFE MODE: omci_app not started' "$T/out"
# SSH logins get ash: safe mode's passwd over the image's (yash)
has '^bind /etc/odi/passwd.safe on /etc/passwd$' "$T/log"
has 'SAFE MODE: /etc/odi/passwd.safe mounted over /etc/passwd: SSH logins get BusyBox ash' "$T/out"
# odi.toml is not used: the default host name
has '^write /proc/sys/kernel/hostname ymod$' "$T/log"
# safe mode loads the stock module, and mounts no patched file
lacks '^bind /lib/odi/' "$T/log"
has "^insmod $MODULE\$" "$T/log"
has 'taken from odi.toml' "$T/out"
lacks 'omci_restart' "$T/log"
# nor stock's laser tools, which a boot that keeps failing may hang on;
# the host's EEPROM is still served
lacks '^run_tool ' "$T/log"
has "SAFE MODE: the laser driver's setup is left out" "$T/out"
if is_2iy3; then has '^write /proc/lan_sds/sfp_app 1$' "$T/log"; else lacks 'sfp_app' "$T/log"; fi
laser_kept 'safe mode'
has '^4$' "$T/cfg/odi.boots"
has '3 boots in a row' "$T/run/safe-mode"
has '<2>odi init:   SAFE MODE: 3 boots' "$T/run/dev-kmsg"
lacks '10.9.9.9' "$T/run/applied.toml"
if rg; then
	has 'RG LAN interface 0: 192.168.1.1/24, vlan 4009, untagged' "$T/out"
	has '^rg rtk_rg_initParam_set @0=70000000 ' "$T/log"
else
	has 'switch ACL 2: LAN port, [0-9a-f:]*, to the CPU$' "$T/out"
	has 'switch ACL 9: LAN port, ARP for 192.168.1.1, to the CPU$' "$T/out"
fi
has '192.0.2.7' "$T/run/applied.toml"
lacks 'ABCD12345678' "$T/run/applied.toml"
has '10.9.9.9' "$T/cfg/odi.toml"
run 0 show system
has '^mode        SAFE MODE: 3 boots' "$T/out"
has "^model       $MODEL_NAME\$" "$T/out"
has '^stock base  V2.0.0-odi$' "$T/out"
lacks '^firmware ' "$T/out"
run 0 show status
has '^SAFE MODE   3 boots' "$T/out"
# the config commands edit odi.toml; apply is refused
run 0 set management.address 10.9.9.10/24
run 1 config apply
has 'SAFE MODE' "$T/out"
run 0 config save
has 'SAFE MODE: used once safe mode is off' "$T/out"
has 'address = "10.9.9.10/24"' "$T/cfg/odi.toml"
has 'gpon_sn = "ABCD12345678"' "$T/cfg/odi.toml"
absent "$T/run/pending.toml"
# the daemon: the trap's log line; a healthy boot in safe mode keeps the count
mkdir -p "$R/proc/net"
printf '  sl  local_address rem_address   st\n   0: 00000000:0016 00000000:0000 0A 0\n' >"$R/proc/net/tcp"
ODI_SAFE_HEALTHY_S=0 run 0 daemon --passes 6
has 'SAFE MODE: 3 boots in a row were not healthy.*\[safeMode@1187710599 boots="4"\]' "$T/out"
has '^4$' "$T/cfg/odi.boots"
# the OLT's VID is not kept for vlan.mode pvid from a safe-mode boot
rm -f "$T/cfg/odi.pvid"
l2rules '81 91'
: >"$T/log"
ODI_SAFE_HEALTHY_S=0 run 0 daemon --passes 25
has '^read /proc/omci/l2$' "$T/log"
absent "$T/cfg/odi.pvid"
lacks 'kept for vlan.mode pvid' "$T/out"
rm -f "$R/fake/omci-l2" "$T/run/omci-l2-rules"
# off: the next boot is a normal one
run 0 system safe-mode off
has 'next boot uses odi.toml' "$T/out"
has '^0$' "$T/cfg/odi.boots"
reboot
: >"$T/log"
KEEP_BOOTS=1 run 0 init
lacks 'SAFE MODE' "$T/out"
lacks 'passwd' "$T/log"
has 'omci_restart' "$T/log"
has 'address = "10.9.9.10/24"' "$T/run/applied.toml"
# a healthy boot clears the count, a minute later when the write fails
once_full "$T/cfg/odi.boots"
ODI_SAFE_HEALTHY_S=0 run 0 daemon --passes 64
lacks 'boot healthy' "$T/out"
has '^1$' "$T/cfg/odi.boots"
once_full "$T/cfg/odi.boots"
ODI_SAFE_HEALTHY_S=0 run 0 daemon --passes 65
has 'boot healthy: the boot-loop count is cleared' "$T/out"
has '^0$' "$T/cfg/odi.boots"
if ! rg; then
	# a management rule the switch refuses takes no part in the count
	echo 2 >"$T/cfg/odi.boots"
	reboot
	KEEP_BOOTS=1 FAKE_SET_FAIL=10223 run 0 init
	has '^3$' "$T/cfg/odi.boots"
	FAKE_SET_FAIL=10223 ODI_SAFE_HEALTHY_S=0 run 0 daemon --passes 6
	has '^0$' "$T/cfg/odi.boots"
fi
# not healthy yet (nothing on the SSH port): the count stays
reboot
KEEP_BOOTS=1 run 0 init
rm "$R/proc/net/tcp"
ODI_SAFE_HEALTHY_S=0 run 0 daemon --passes 6
has '^1$' "$T/cfg/odi.boots"

# -- system.safe_mode.boots = 0: counted, shown, never safe mode
printf '[identity]\ngpon_sn = "ABCD12345678"\n[system.safe_mode]\nboots = 0\n' >"$T/cfg/odi.toml"
rm -f "$T/cfg/odi.boots"
for _ in 1 2 3 4 5; do
	reboot
	KEEP_BOOTS=1 run 0 init
	lacks 'SAFE MODE' "$T/out"
done
has '^5$' "$T/cfg/odi.boots"
run 0 show system
has '^boots       5 in a row not healthy yet (safe mode off: system.safe_mode.boots = 0)$' "$T/out"
# a file that does not parse: the default 3, not 0
printf '[system.safe_mode]\nboots = 0\n[[[\n' >"$T/cfg/odi.toml"
reboot
# (and safe mode's passwd that does not mount: counted, yash stays)
FAKE_BIND_FAIL=1 KEEP_BOOTS=1 run 1 init
has 'arrays of tables are not supported' "$T/out"
has 'SAFE MODE: 5 boots in a row' "$T/out"
has "SAFE MODE: mounting /etc/odi/passwd.safe over /etc/passwd: Operation not permitted; root's shell is unchanged" "$T/out"
has 'odi init: done, 1 failure$' "$T/out"
run 0 show system
has '(safe mode after 3)$' "$T/out"
run 0 system safe-mode off
printf '[identity]\ngpon_sn = "ABCD12345678"\n' >"$T/cfg/odi.toml"

# -- odi system backup / restore
reboot
run 0 init
printf '<Config>\n<Value Name="ELAN_MAC_ADDR" Value="00e04c867001"/>\n</Config>\n' >"$T/cfg/lastgood_hs.xml"
FAKE_CLOCK_FIXED=1797408000 run 0 system backup "$T/bk"
has 'backup written to' "$T/out"
has '^created 2026-12-16T08:00:00Z odi ' "$T/bk"
has '^odi-backup 1$' "$T/bk"
has '^file odi.toml ' "$T/bk"
has '^file dropbear_ed25519_host_key ' "$T/bk"
has '^file lastgood_hs.xml ' "$T/bk"
has '^end [0-9a-f]\{32\}$' "$T/bk"
if [ "$(stat -c %a "$T/bk")" = 600 ]; then ok; else bad "backup not mode 600"; fi
# the same clock: the same bytes (the created line and the end checksum too)
if FAKE_CLOCK_FIXED=1797408000 "$ODI" system backup >"$T/bk2" 2>"$T/out" 9>&- &&
	cmp -s "$T/bk" "$T/bk2"; then ok
else bad "backup on stdout differs"; fi
# the same files: nothing to change
run 0 system restore --force "$T/bk"
has 'odi.toml *the same' "$T/out"
# a live change, undone by the restore (and saved)
run 0 set log.level err
run 0 config apply
run 0 config save
has 'level = "err"' "$T/cfg/odi.toml"
run 0 system restore --force "$T/bk"
has 'odi.toml *replaced' "$T/out"
has 'log.level' "$T/out"
lacks 'level = "err"' "$T/cfg/odi.toml"
lacks 'level = "err"' "$T/run/applied.toml"
absent "$T/run/restore"
# stdin needs --force; a damaged backup restores nothing
if "$ODI" system restore <"$T/bk" >"$T/out" 2>&1 9>&-; then bad "restore from stdin without --force"
else ok; fi
has 'add --force' "$T/out"
sed 's/ABCD12345678/ABCD12345679/' "$T/bk" >"$T/bad"
cp "$T/cfg/odi.toml" "$T/before.toml"
run 1 system restore --force "$T/bad"
has 'checksum' "$T/out"
has 'nothing restored' "$T/out"
same "$T/cfg/odi.toml" "$T/before.toml"
# a backup that moves management or the MAC goes through --confirm
printf '[identity]\ngpon_sn = "ABCD12345678"\nmac = "02:00:00:00:00:01"\nmac_key = "%064d"\n[management]\naddress = "10.1.1.1/24"\n' 0 >"$T/cfg/odi.toml"
run 0 system backup "$T/bk3"
cp "$T/before.toml" "$T/cfg/odi.toml"
run 1 system restore --force "$T/bk3"
has 'restore it with --confirm' "$T/out"
has 'identity.mac' "$T/out"
same "$T/cfg/odi.toml" "$T/before.toml"
run 0 system restore --force --confirm 5m "$T/bk3"
has 'odi config confirm' "$T/out"
has '10.1.1.1' "$T/run/applied.toml"
run 0 config rollback

# -- an odi.toml from an older odi: keys it no longer has are ignored and
# kept, and a reserved management.vlan runs untagged this boot; the rest
# of the file (the address) still runs, and init leaves the file alone
reboot
printf '[identity]\ngpon_sn = "ABCD12345678"\nmac = "02:00:00:00:00:01"\nmac_key = "%064d"\n[management]\naddress = "10.1.1.1/24"\nvlan = 4001\n[switch]\naging = 600\nlearning_limit = 64\nlearning_limit_action = "drop"\nflush_on_link_down = "off"\n' 0 >"$T/cfg/odi.toml"
cp "$T/cfg/odi.toml" "$T/stale"
run 0 init
has 'odi.toml: unknown key switch.aging, ignored (kept in the file)' "$T/out"
has 'odi.toml: unknown key switch.learning_limit_action, ignored' "$T/out"
has 'odi.toml: unknown key switch.flush_on_link_down, ignored' "$T/out"
has 'odi.toml: management.vlan 4001 is reserved (the CPU VLAN); management runs untagged this boot' "$T/out"
lacks 'running on built-in defaults' "$T/out"
has 'mgmt 10.1.1.1/24 vlan 0$' "$T/log"
if rg; then
	has 'RG LAN interface 0: 10.1.1.1/24, vlan 4009, untagged' "$T/out"
else
	has 'switch ACL 9: LAN port, ARP for 10.1.1.1, to the CPU$' "$T/out"
fi
has 'learning limit 64 on lan, then drop' "$T/out"
same "$T/stale" "$T/cfg/odi.toml"
run 0 config show
has '# switch.aging = 600' "$T/out"
# what runs is untagged: an apply and save from it drops the VLAN from
# odi.toml and keeps the unknown keys
run 0 set pon.cdr_reset false
run 0 config apply
run 0 config save
lacks 'vlan = 4001' "$T/cfg/odi.toml"
has '^aging = 600' "$T/cfg/odi.toml"
has '^address = "10.1.1.1/24"' "$T/cfg/odi.toml"
run 0 set management.vlan 4001
run 1 config apply --confirm 5m
has 'management.vlan 4001 is reserved (the CPU VLAN)' "$T/out"
run 0 unset management.vlan

# -- management.vlan and management.extra_addresses in the forwarding
# engine: at boot, on a live apply, a rollback and a deadline, and when its
# calls fail. It leaves odi.toml with management.vlan 200
# shellcheck source=/dev/null # each is checked by itself
. "${0%/*}/boot_mgmt_$MODEL_DATAPATH.sh"
# the boot runs the new VLAN; not confirmed in the trial boot, the old one
# comes back
run 0 set management.vlan 300
run 0 config apply --confirm 5m
reboot
run 0 init
has 'mgmt 10.1.1.1/24 vlan 300$' "$T/log"
sed 's/^deadline=.*/deadline=1/' "$T/run/confirm" >"$T/c" && mv "$T/c" "$T/run/confirm"
run 0 daemon --passes 5
has 'startup config restored' "$T/out"
has 'vlan = 200' "$T/cfg/odi.toml"
reboot
run 0 init
has 'mgmt 10.1.1.1/24 vlan 200$' "$T/log"
rm -rf "${R:?}/sys"

# -- a failing call for management is reported, the rest still runs, init
# exits 1; a rule that pf_rtk's switch refuses is said and is no failure
if rg; then
	for call in rtk_rg_initParam_set rtk_rg_aclFilterAndQos_add rtk_rg_shareMeter_set rtk_rg_lanInterface_add rtk_rg_gatewayServicePortRegister_add; do
		reboot
		FAKE_RG_FAIL=$call run 1 init
		has "$call.* failed: RT_ERR" "$T/out"
		has 'insmod /lib/modules/pf_rg.ko' "$T/log"
		has 'mgmt 10.1.1.1/24' "$T/log"
		has 'omci_app started' "$T/out"
	done
else
	# <option> <what odi init says>: a template, a selector, a field, an entry
	while read -r opt what; do
		reboot
		FAKE_SET_FAIL=$opt run 0 init
		has "$what: RT_ERR" "$T/out"
		has '^odi init:   NOT in the switch: [0-9] of 4 rules that take management frames to the CPU: ' "$T/out"
		has '^<3>odi init:   NOT in the switch: ' "$T/run/dev-kmsg"
		has '^0$' "$T/run/init-done"
		has "^insmod $MODULE\$" "$T/log"
		has 'mgmt 10.1.1.1/24' "$T/log"
		has 'omci_app started' "$T/out"
	done <<-EOF
		10220 ARP for 10.1.1.1 .*to the CPU: rtk_acl_template_set 6
		10221 ARP for 10.1.1.1 .*to the CPU: rtk_acl_fieldSelect_set 0
		10222 rtk_acl_igrRuleEntry_add 2 .* failed
		10223 rtk_acl_igrRuleEntry_add 9 .* failed
	EOF
fi
rm -f "$T/cfg/odi.toml"

# -- a laser pin write that fails is critical: console, kernel log, exit 1
reboot
FAKE_GPIO_FAIL=1 run 1 init
has 'CRIT: rtk_gpio_databit_set pin 0' "$T/out"
has 'CRIT: rtk_gpio_databit_set pin 13' "$T/out"
has 'write /dev/kmsg <2>odi: rtk_gpio_databit_set pin 13' "$T/log"

# -- a PON LED spec write that fails is logged and counted; the laser
# pins still follow, as in stock (with a serial, so omci_app starts and
# the LED write is the only failure)
reboot
printf '[identity]\ngpon_sn = "ABCD12345678"\n' >"$T/cfg/odi.toml"
FAKE_LED_FAIL=1 run 1 init
has 'omci_app started' "$T/out"
has 'rtk_pon_led_SpecType_set 0 failed: RT_ERR 0x3' "$T/out"
has 'done, 1 failure$' "$T/out"
has 'gpio pin 13 databit 0' "$T/log"
rm -f "$T/cfg/odi.toml"

# -- br0's port's MAC: identity.mac "auto" takes the stock XML's ELAN_MAC_ADDR
# for it as for br0; none known, neither is set; a refused set is
# counted and the bridge still made
reboot
printf '[identity]\ngpon_sn = "ABCD12345678"\n' >"$T/cfg/odi.toml"
printf '<Config_Information_File_8671>\n<Dir Name="HW_MIB_TABLE">\n\t<Value Name="ELAN_MAC_ADDR" Value="02AABBCCDD07"/>\n</Dir>\n</Config_Information_File_8671>\n' >"$T/cfg/lastgood_hs.xml"
run 0 init
order=$(grep -E '^(setmac|bridge) ' "$T/log" | tr '\n' ,)
if [ "$order" = "setmac $LAN 02:aa:bb:cc:dd:07,bridge br0 $LAN mac 02:aa:bb:cc:dd:07," ]; then ok; else bad "port MAC with auto: $order"; fi
reboot
FAKE_SETMAC_FAIL=1 run 1 init
has "$LAN's MAC: set the MAC: Device or resource busy; failed" "$T/out"
has 'bridge br0 '"$LAN"' mac 02:aa:bb:cc:dd:07' "$T/log"
has 'mgmt 192.168.1.1/24' "$T/log"
has 'done, 1 failure$' "$T/out"
reboot
rm -f "$T/cfg/lastgood_hs.xml"
run 0 init
lacks '^setmac ' "$T/log"
has 'bridge br0 '"$LAN"' mac kernel' "$T/log"
rm -f "$T/cfg/odi.toml"

# -- the kernel's ring is 4 KiB: what odi init and its modules print is in the
# daemon's log although the ring has moved on before the daemon starts
exec 9>&-
rm "$T/kmsg"
reboot
mkfifo "$T/kmsg"
exec 9<>"$T/kmsg"
printf '[identity]\ngpon_sn = "ABCD12345678"\n' >"$T/cfg/odi.toml"
overwritten() { dd if="$T/kmsg" of=/dev/null bs=65536 count=1 iflag=nonblock 2>/dev/null; }
printf '<4>module: before odi init\n' >&9
ODI_DEVKMSG="$T/kmsg" run 0 init
grep '^odi init: ' "$T/out" >"$T/init.out"
if [ "$(wc -l <"$T/init.out")" -gt 10 ]; then ok; else bad "odi init said too little"; fi
overwritten
printf '<4>module: after odi init\n' >&9
run 0 daemon --passes 3
run 0 log
sed -n 's/^.* kern.warning kernel: \(module: .*\)$/\1/p; s/^.* daemon\.[a-z]* odi: \(odi init: .*\)$/\1/p' "$T/out" >"$T/kept"
{ echo 'module: before odi init'; cat "$T/init.out"; echo 'module: after odi init'; } >"$T/want"
if cmp -s "$T/want" "$T/kept"; then ok; else bad "odi log lacks lines from before the daemon"; diff "$T/want" "$T/kept" >&2; fi
absent "$T/run/boot-kmsg"
# with the daemon's log there, /proc/kmsg is the daemon's
printf '<4>module: for the daemon\n' >&9
run 0 init
absent "$T/run/boot-kmsg"
run 0 daemon --passes 3
run 0 log
has 'kernel: module: for the daemon$' "$T/out"
# a kernel that floods: what is kept has a limit, the rest is still there
reboot
i=0
while [ $i -lt 600 ]; do printf '<4>flood %026d\n' $i; i=$((i + 1)); done >&9
run 0 init
size=$(wc -c <"$T/run/boot-kmsg")
if [ "$size" = 16384 ]; then ok; else bad "boot-kmsg has $size bytes"; fi
run 0 daemon --passes 3
run 0 log
has 'flood 0*599$' "$T/out"
rm -f "$T/cfg/odi.toml"

echo "boot: $n checks, $fails failed"
[ "$fails" = 0 ]
