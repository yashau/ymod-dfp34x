# shellcheck shell=sh
# The part of boot.sh about management in RG (dp_rg.c), sourced by it.

# -- management.vlan: the interface on that VLAN, tagged on the host port;
# each extra address an untagged subnet on 4009. RG answers the second
# extra address with the first one's interface (the same MAC, ports and
# VLAN: lanInterface_add adds it as another subnet), so 1 is recorded once
reboot
printf '[identity]\ngpon_sn = "ABCD12345678"\nmac = "02:00:00:00:00:01"\nmac_key = "%064d"\n[management]\naddress = "10.1.1.1/24"\nvlan = 100\nextra_addresses = ["192.168.100.1/24", "172.16.0.1/12"]\n' 0 >"$T/cfg/odi.toml"
run 0 init
has 'mgmt 10.1.1.1/24 vlan 100' "$T/log"
order=$(grep '^rg rtk_rg_lanInterface_add' "$T/log" | tr '\n' ,)
want="rg rtk_rg_lanInterface_add @0=00000002 @4=02000000 @8=00010000 @c=0a010101 @10=ffffff00 @28=00000019 @30=00000064 @38=ffffffff @3c=000005dc @48=ffffffff,"
want="${want}rg rtk_rg_lanInterface_add @0=00000002 @4=02000000 @8=00010000 @c=c0a86401 @10=ffffff00 @28=00000019 @2c=00000009 @30=00000fa9 @38=ffffffff @3c=000005dc @48=ffffffff,"
want="${want}rg rtk_rg_lanInterface_add @0=00000002 @4=02000000 @8=00010000 @c=ac100001 @10=fff00000 @28=00000019 @2c=00000009 @30=00000fa9 @38=ffffffff @3c=000005dc @48=ffffffff,"
if [ "$order" = "$want" ]; then ok; else bad "RG LAN interfaces: $order"; fi
has 'RG LAN interface 0: 10.1.1.1/24, vlan 100, tagged on the host port' "$T/out"
has 'RG LAN interface 1: 192.168.100.1/24, vlan 4009, untagged' "$T/out"
has 'RG LAN interface 1: 172.16.0.1/12, vlan 4009, untagged on the host port, another subnet' "$T/out"

# -- a live management.* apply replaces the RG LAN interfaces: it deletes
# the ones init recorded, adds the new set in init's order with br0's MAC,
# and records it; the confirm deadline and a rollback put the old set back
# rg_seq: the RG LAN calls in $T/log as "del <idx>" and "add <ip> <vlan>"
rg_seq() {
	sed -n -e 's/^rg rtk_rg_interface_del /del /p' \
		-e 's/^rg rtk_rg_lanInterface_add .*@c=\([0-9a-f]*\) .*@30=\([0-9a-f]*\) .*/add \1 \2/p' \
		"$T/log" | tr '\n' ,
}
rg_is() { if [ "$(rg_seq)" = "$1" ]; then ok; else bad "$2: $(rg_seq)"; fi; }
recorded() { if [ "$(tr '\n' , <"$T/run/rg-lan")" = "$1" ]; then ok; else bad "rg-lan: $(tr '\n' , <"$T/run/rg-lan")"; fi; }
old_set='add 0a010101 00000064,add c0a86401 00000fa9,add ac100001 00000fa9,'
recorded '0,1,'
mkdir -p "$R/sys/class/net/br0"
echo 02:00:00:00:00:01 >"$R/sys/class/net/br0/address"
run 0 set management.address 10.1.2.1/24
run 0 set management.extra_addresses 192.168.100.1/24
: >"$T/log"
run 0 config apply --confirm 5m
rg_is 'del 0,del 1,add 0a010201 00000064,add c0a86401 00000fa9,' 'live apply'
has '^rg rtk_rg_lanInterface_add @0=00000002 @4=02000000 @8=00010000 @c=0a010201 ' "$T/log"
has 'RG LAN interface 1 deleted' "$T/out"
has 'RG LAN interface 0: 10.1.2.1/24, vlan 100, tagged on the host port' "$T/out"
lacks 'Todo' "$T/out"
lacks 'rtk_rg_interface_del .* failed' "$T/out"
recorded '0,1,'
: >"$T/log"
run 0 config rollback
rg_is "del 0,del 1,$old_set" 'rollback'
recorded '0,1,'
# the deadline: the daemon's rollback goes the same way
run 0 set management.address 10.1.2.1/24
run 0 set management.extra_addresses 192.168.100.1/24
run 0 config apply --confirm 1m
sed 's/^deadline=.*/deadline=1/' "$T/run/confirm" >"$T/c" && mv "$T/c" "$T/run/confirm"
: >"$T/log"
run 0 daemon --passes 5
has 'rolling back' "$T/out"
rg_is "del 0,del 1,$old_set" 'deadline rollback'
recorded '0,1,'
# management.gateway alone leaves RG alone
run 0 set management.gateway 10.1.1.254
: >"$T/log"
run 0 config apply
rg_is '' 'gateway only'
run 0 unset management.gateway
run 0 config apply
# an add that fails mid-way: the rest are still added and recorded, the
# apply fails and rolls back at once, which deletes them and adds the
# old set again
run 0 set management.address 10.1.3.1/24
: >"$T/log"
FAKE_RG_FAIL=rtk_rg_lanInterface_add@2 run 1 config apply --confirm 5m
has 'rtk_rg_lanInterface_add 192.168.100.1/24 vlan 4009 failed: RT_ERR' "$T/out"
has 'rolling back' "$T/out"
rg_is "del 0,del 1,add 0a010301 00000064,add c0a86401 00000fa9,add ac100001 00000fa9,del 0,del 1,$old_set" 'failed add'
recorded '0,1,'
has 'address = "10.1.1.1/24"' "$T/run/applied.toml"
absent "$T/run/confirm"
# the management trap hangs on br0's MAC, not its address: the apply
# and its rollback leave RG's ACLs and the switch as they were
lacks '^l2 add \|^acl \|^rg rtk_rg_aclFilterAndQos_' "$T/log"
# a delete that fails: that interface stays recorded, to be deleted next
# time; the rollback deletes it and the ones added
: >"$T/log"
FAKE_RG_FAIL=rtk_rg_interface_del@1 run 1 config apply --confirm 5m
has 'rtk_rg_interface_del 0 failed: RT_ERR' "$T/out"
rg_is "del 0,del 1,add 0a010301 00000064,add c0a86401 00000fa9,add ac100001 00000fa9,del 0,del 1,$old_set" 'failed delete'
recorded '0,1,'

# -- the OLT has provisioned the stick: pf_rg has written every VID, and RG
# refuses a LAN interface on a VLAN so written ($FAKE_PROVISIONED). An
# address still changes live: the delete takes its VLAN along
export FAKE_PROVISIONED=1
: >"$T/log"
run 0 config apply --confirm 5m
rg_is 'del 0,del 1,add 0a010301 00000064,add c0a86401 00000fa9,add ac100001 00000fa9,' 'provisioned: address'
lacks 'failed' "$T/out"
run 0 config rollback
lacks 'failed' "$T/out"
# RG's delete and add move the LAN port's PVID to 4009 and leave the PON
# port out of the interfaces' VLANs. Both are put back: here the PVID is
# the OLT rule's VID 81. Last in the log is what the switch is left with
pvid_is() { if [ "$(sed -n 's/^switch pvid port 0 //p' "$T/log" | tail -n 1)" = "$1" ]; then ok; else bad "$2: PVID $(sed -n 's/^switch pvid port 0 //p' "$T/log" | tr '\n' ,)"; fi; }
# pon_in <vid, 8 hex digits> <members> <what>: no RG interface call after
# the VLAN's last cvlan_add, and that one has the PON port
pon_in() {
	if sed -n '/^rg rtk_rg_\(interface_del\|lanInterface_add\)/h;/^rg rtk_rg_cvlan_add/H;${x;p;}' "$T/log" |
		grep -q "^rg rtk_rg_cvlan_add @0=$1 @8=$2"; then ok; else bad "$3: PON port not in VLAN $1"; fi
}
export FAKE_LAN_PVID=81
run 0 set management.address 10.1.4.1/24
: >"$T/log"
run 0 config apply --confirm 5m
pvid_is 81 'address change'
pon_in 00000064 0000001d 'address change'
pon_in 00000fa9 0000001d 'address change'
: >"$T/log"
run 0 config rollback
pvid_is 81 'rollback'
pon_in 00000064 0000001d 'rollback'
pon_in 00000fa9 0000001d 'rollback'
# an add that fails, then the rollback at once
run 0 set management.address 10.1.4.1/24
: >"$T/log"
FAKE_RG_FAIL=rtk_rg_lanInterface_add@1 run 1 config apply --confirm 5m
pvid_is 81 'failed add'
pon_in 00000064 0000001d 'failed add'
pon_in 00000fa9 0000001d 'failed add'
lacks 'PON port\|PVID' "$T/out"
# a VLAN write that fails is said, and rolled back
run 0 set management.address 10.1.4.1/24
FAKE_RG_FAIL=rtk_rg_cvlan_add@1 run 1 config apply --confirm 5m
has '^  PON port not added to VLAN 100: RT_ERR' "$T/out"
has 'rolling back' "$T/out"
unset FAKE_LAN_PVID
# with no such rule the PVID is RG's own choice: left to RG
run 0 set management.address 10.1.4.1/24
: >"$T/log"
run 0 config apply --confirm 5m
pvid_is 4009 'no OLT PVID'
pon_in 00000fa9 0000001d 'no OLT PVID'
run 0 config rollback
# management.vlan waits for a boot, where the interface comes before
# pf_rg's rules: no RG call and nothing on br0 now, and an address changed
# with it, or before the reboot, stays on the VLAN this boot runs
run 0 set management.vlan 200
: >"$T/log"
run 0 config apply --confirm 5m
has 'takes effect at the next boot' "$T/out"
rg_is '' 'provisioned: management.vlan'
lacks '^mgmt ' "$T/log"
has 'vlan = 200' "$T/cfg/odi.toml"
run 0 show status
has '10.1.1.1/24 on br0.100$' "$T/out"
has 'needed for: management.vlan' "$T/out"
run 0 config confirm
run 0 set management.address 10.1.3.1/24
: >"$T/log"
run 0 config apply --confirm 5m
rg_is 'del 0,del 1,add 0a010301 00000064,add c0a86401 00000fa9,add ac100001 00000fa9,' 'address before the reboot'
has 'mgmt 10.1.3.1/24 vlan 100$' "$T/log"
run 0 config rollback
has 'mgmt 10.1.1.1/24 vlan 100$' "$T/log"
# the first extra address beside a VLAN: 4009 has no interface, so pf_rg's
# goes first; also when a rollback puts the addresses back. A later one is
# another subnet, with nothing to delete
run 0 unset management.extra_addresses
run 0 config apply --confirm 5m
: >"$T/log"
run 0 config rollback
has '^rg rtk_rg_cvlan_del 4009$' "$T/log"
lacks 'failed' "$T/out"
pvid_is 4009 'first untagged interface'
pon_in 00000fa9 0000001d 'first untagged interface'
recorded '0,1,'
if [ "$(grep -c rtk_rg_cvlan_del "$T/log")" = 1 ]; then ok; else bad 'one cvlan_del'; fi
run 0 unset management.extra_addresses
run 0 config apply --confirm 5m
run 0 config confirm
run 0 set management.extra_addresses 192.168.100.1/24
FAKE_RG_FAIL=rtk_rg_cvlan_del run 1 config apply --confirm 5m
has 'rtk_rg_cvlan_del 4009 failed: RT_ERR' "$T/out"
# a LAN interface that would not go may be on 4009: its VLAN stays
run 0 set management.extra_addresses 192.168.100.1/24
: >"$T/log"
FAKE_RG_FAIL=rtk_rg_interface_del@1 run 1 config apply --confirm 5m
has 'rtk_rg_lanInterface_add 192.168.100.1/24 vlan 4009 failed: RT_ERR 0x1005e' "$T/out"
lacks 'rtk_rg_cvlan_del' "$T/log"
# every add fails, the rollback's too: there is no VLAN to put the PON
# port in, and the OLT rule's PVID is still put back
export FAKE_LAN_PVID=81
run 0 set management.address 10.1.4.1/24
: >"$T/log"
FAKE_RG_FAIL=rtk_rg_lanInterface_add run 1 config apply --confirm 5m
pvid_is 81 'every add failed'
lacks 'PON port\|PVID' "$T/out"
unset FAKE_LAN_PVID
unset FAKE_PROVISIONED
