# shellcheck shell=sh
# The part of boot.sh about management through the switch's ACL (dp_rtk.c),
# sourced by it.

# -- management.vlan: ARP for the address on that VLAN, in template 6, which
# odi sets; each extra address has its own rule, untagged. The rule for br0's
# MAC is one, tagged or not
reboot
printf '[identity]\ngpon_sn = "ABCD12345678"\nmac = "02:00:00:00:00:01"\nmac_key = "%064d"\n[management]\naddress = "10.1.1.1/24"\nvlan = 100\nextra_addresses = ["192.168.100.1/24", "172.16.0.1/12"]\n' 0 >"$T/cfg/odi.toml"
run 0 init
has 'mgmt 10.1.1.1/24 vlan 100' "$T/log"
has 'switch ACL 9: LAN port, ARP for 10.1.1.1 on VLAN 100, to the CPU$' "$T/out"
has 'switch ACL 10: LAN port, ARP for 192.168.100.1, to the CPU$' "$T/out"
has 'switch ACL 11: LAN port, ARP for 172.16.0.1, to the CPU$' "$T/out"

# acl_seq: odi's rules in $T/log as "del <entry>" and "add <entry> <template>"
acl_seq() {
	sed -n -e 's/^acl \(del [0-9]*\)$/\1/p' \
		-e 's/^acl \(add [0-9]*\) template \([0-9]*\) ports 0x1 act 3$/\1 \2/p' "$T/log" | tr '\n' ,
}
acl_is() { if [ "$(acl_seq)" = "$1" ]; then ok; else bad "$2: $(acl_seq)"; fi; }
# arp_for: the addresses the switch hands ARP for, first to last added
arp_for() { sed -n 's/^.*switch ACL [0-9]*: LAN port, ARP for \([0-9.]*\).*/\1/p' "$T/out" | tr '\n' ,; }
arp_is() { if [ "$(arp_for)" = "$1" ]; then ok; else bad "$2: ARP for $(arp_for)"; fi; }
all='add 2 2,add 9 6,add 10 3,add 11 3,'
acl_is "$all" 'boot'

# -- a live management.* apply replaces the rules: it deletes the ones init
# recorded and adds the new set with br0's MAC; the confirm deadline and a
# rollback put the old set back
mkdir -p "$R/sys/class/net/br0"
echo 02:00:00:00:00:01 >"$R/sys/class/net/br0/address"
run 0 set management.address 10.1.2.1/24
run 0 set management.extra_addresses 192.168.100.1/24
: >"$T/log"
run 0 config apply --confirm 5m
gone='del 2,del 9,del 10,del 11,'
acl_is "${gone}add 2 2,add 9 6,add 10 3," 'live apply'
arp_is '10.1.2.1,192.168.100.1,' 'live apply'
has 'switch ACL 2: LAN port, 02:00:00:00:00:01, to the CPU$' "$T/out"
lacks 'failed' "$T/out"
: >"$T/log"
run 0 config rollback
acl_is "del 2,del 9,del 10,$all" 'rollback'
arp_is '10.1.1.1,192.168.100.1,172.16.0.1,' 'rollback'
# the deadline: the daemon's rollback goes the same way
run 0 set management.address 10.1.2.1/24
run 0 set management.extra_addresses 192.168.100.1/24
run 0 config apply --confirm 1m
sed 's/^deadline=.*/deadline=1/' "$T/run/confirm" >"$T/c" && mv "$T/c" "$T/run/confirm"
: >"$T/log"
run 0 daemon --passes 5
has 'rolling back' "$T/out"
acl_is "del 2,del 9,del 10,$all" 'deadline rollback'
# management.gateway alone leaves the switch alone
run 0 set management.gateway 10.1.1.254
: >"$T/log"
run 0 config apply
acl_is '' 'gateway only'
run 0 unset management.gateway
run 0 config apply
# adds that fail: the apply fails and rolls back at once. The rollback's
# fail too here, and the daemon, with the switch well again, adds them all
run 0 set management.address 10.1.3.1/24
: >"$T/log"
FAKE_SET_FAIL=10223 run 1 config apply --confirm 5m
has 'rtk_acl_igrRuleEntry_add 9 (ARP for 10.1.3.1 on VLAN 100) failed: RT_ERR' "$T/out"
has 'rtk_acl_igrRuleEntry_add 9 (ARP for 10.1.1.1 on VLAN 100) failed: RT_ERR' "$T/out"
has 'rolling back' "$T/out"
has 'address = "10.1.1.1/24"' "$T/run/applied.toml"
absent "$T/run/confirm"
: >"$T/log"
run 0 daemon --passes 10
acl_is "$all" 'the daemon after failed adds'
# deletes that fail: the old rules stay beside the new ones, which take the
# next free entries, and go with the next change
run 0 set management.address 10.1.3.1/24
: >"$T/log"
FAKE_SET_FAIL=10224 run 1 config apply --confirm 5m
has 'rtk_acl_igrRuleEntry_del 9 failed: RT_ERR' "$T/out"
has 'ARP for 10.1.1.1 on VLAN 100, to the CPU$' "$T/out"
: >"$T/log"
run 0 daemon --passes 10
acl_is '' 'nothing missing after failed deletes'

# management.vlan waits for a boot: nothing in the switch and nothing on br0
# now, and an address changed before the reboot stays on the VLAN this boot
# runs
reboot
run 0 init
run 0 set management.vlan 200
: >"$T/log"
run 0 config apply --confirm 5m
has 'takes effect at the next boot' "$T/out"
acl_is '' 'management.vlan'
lacks '^mgmt ' "$T/log"
has 'vlan = 200' "$T/cfg/odi.toml"
run 0 show status
has '10.1.1.1/24 on br0.100$' "$T/out"
has 'needed for: management.vlan' "$T/out"
run 0 config confirm
run 0 set management.address 10.1.3.1/24
: >"$T/log"
run 0 config apply --confirm 5m
has 'ARP for 10.1.3.1 on VLAN 100, to the CPU$' "$T/out"
has 'mgmt 10.1.3.1/24 vlan 100$' "$T/log"
run 0 config rollback
has 'mgmt 10.1.1.1/24 vlan 100$' "$T/log"
