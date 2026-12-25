# Management path: RG and br0

## RG init and the LAN interface

RG, the Realtek gateway engine in this kernel, decides what reaches the CPU.
With no LAN interface it answers ARP for `br0`'s address itself and drops the
IP traffic to it, so the stick shows a link and nothing more. `odi init`
makes the three calls stock makes, with stock's values. Every `rtk_rg_*`
call in `librtk` is a `getsockopt` that carries the whole struct in and
copies it back (option, length and the copy are the same in all three
wrappers); `odi` does the same.

**`rtk_rg_initParam_set`** (get 13219, 156 bytes), as `libmib`
`Init_rg_api` builds it from stock's factory values; the 33 callback
pointers after the VLANs stay 0:

| Offset | Value | From |
|---|---|---|
| @0 | `0x70000000`: bits 31:30 IGMP snooping 1, bit 29 MAC-based tag decision 1, bit 28 GPON WAN 1, bit 27 IVL multicast 0 | `MP_MODE` 4 (& 4), `MAC_BASED_TAG_DECISION` 1, `PON_MODE` 1 |
| @0x4..@0x14 | 4001, 4002, 4000, 4005, 4012 | `FWD_CPU_VLAN_ID`, `FWD_CPU_SVLAN_ID`, `FWD_PROTO_BLOCK_VLAN_ID`, `FWD_BIND_INTERNET_VLAN_ID`, `FWD_BIND_OTHER_VLAN_ID` |

It runs where `Init_rg_api` runs it: after `layer2LookupMissFlood2CPU`,
before the port range, `proc_to_pipe`, storm control, the control-packet
ACLs (below) and the two `insmod`s.

**Control-packet ACLs.** After storm control, `Init_rg_api` calls
`assign_loopback_detect_to_high_queue`, then
`RTK_RG_Control_Packet_Ingress_ACL_Rule_set` and
`RTK_RG_Control_Packet_Egress_ACL_Rule_set` (2IY3 `libmib` 30398, 2f408,
2d0bc), and `RG_add_vxd_wlanDevMask`, which is an empty function. Each
rule is one `rtk_rg_aclFilterAndQos_add` (get 13250, 424 bytes: the
416-byte rule and the index @0x1a0, 0 in). None depends on a MIB setting
except the WAN-interface ARP rule (one per enabled WAN entry) and the web
rule (`LAN_IP_ADDR`); all are added on every boot, and a failure is only
printed. **Every rule's action is QoS** (action type 3: 0 drop, 1
permit, 2 trap, 3 QoS, 4 trap to the protocol stack, from `diag`'s `rg
show acl-filter`): it sets the internal priority to 7, or for two of
them a share meter. None traps, drops or permits, so none decides what
reaches the CPU; they decide which queue a control packet waits in. The
field offsets and filter bits are the ones `diag`'s `rg set acl-filter`
handlers write (`fw/odi/src/rtdrv.h`).

Ports are bit masks: LAN = `RG_get_lan_phyPortMask` = 0x1, PON =
`RG_get_wan_phyPortMask` = 1 << the PON's physical port = 0x4, CPU = 0x8.
Weight 400 unless noted.

| # | From | Matches | Does | `odi` |
|---|---|---|---|---|
| L | LAN, CPU | ethertype 0xfffa (Realtek loop detection) | priority 7 | no: loop detection is dropped (owner), `rldp_drv.ko` isn't in the image and nothing on the stick sends or answers 0xfffa |
| I1 | LAN | ARP (0x0806) to the stick's MAC (`ELAN_MAC_ADDR`) | priority 7 | yes, `br0`'s MAC |
| I2 | LAN | ARP to ff:ff:ff:ff:ff:ff | priority 7 | yes |
| I3 | PON | ARP to each enabled WAN interface's MAC (`ATM_VC_TBL`) | priority 7 | no: `odi` creates no WAN interface, so there is no such MAC |
| I4 | LAN, PON | IPv4 UDP with the source-port bit set and 67–68 in the destination range (so source port 0..0) | priority 7 | yes, as stock has it |
| I5, I6 | LAN, PON | IPv6 (0x86dd, no ethertype mask, weight 400) UDP 547→546, 546→547 (DHCPv6) | share meter 14, after `rtk_rg_shareMeter_set(14, 80, 1)` | yes, with the meter |
| I7, I8 | LAN, PON | the same | priority 7 | yes |
| I9 | PON | ICMPv6 to ff02::1:ff00:0/104 (solicited-node) | priority 7 | yes |
| I10 | PON | ICMPv6 to ff02::1 | priority 7 | yes |
| I11 | LAN, PON | PPPoE discovery (0x8863) | priority 7 | yes |
| I12 | LAN, PON | PPPoE session (0x8864), not IPv4, not IPv6 | priority 7 | yes |
| I13 | LAN | IPv4 TCP to `LAN_IP_ADDR` port 80 (the web UI) | priority 7 | no: `odi` runs no web server |
| E1 | CPU | ARP | priority 7 | yes |
| E2 | CPU | IPv4 UDP source port 67–68 (DHCP server) | priority 7 | no: `odi` sends no DHCP |
| E3, E4 | CPU | DHCPv6 546↔547 (weight 0) | priority 7 | no: `odi` sends no DHCPv6 |
| E5 | CPU | ethertype 0x886x (PPPoE) | priority 7 | no: `odi` sends no PPPoE |
| E6 | CPU | IPv4 TCP from `LAN_IP_ADDR` port 80 | priority 7 | no: no web server |
| E7 | CPU | IGMP (protocol 2) to 01:00:5e/24 | priority 7 | no: `odi` sends no IGMP (no IPTV, owner) |

The ingress function ends with `echo 7 > /proc/rg/assign_igmp_priority`,
which the 2IY3's kernel does not have, so it goes nowhere; `odi` leaves it
out. The rules the CPU sends (E2–E7) only match packets
that leave the CPU port: the host's own traffic is bridged by the switch
and never does (`br0` holds only `eth0.2`).

**`rtk_rg_lanInterface_add`** (get 13220: the 72-byte `conf` and the index
@0x48, -1 in, the new index out), as stock leaves it. `startup` calls
`Init_RG_ELan(0, 0)` (402420), and on every normal boot (`INIT_SCRIPT` is
1 by default) `Init_RG_ELan(1, 1)` (402d1c) later, which deletes the LAN
interfaces and adds them again; its first argument also untags the CPU
port (36b30), its second takes the WAN ports out of the LAN mask (none
are in it):

| Offset | Field | Stock (`Init_RG_ELan`) | `odi` |
|---|---|---|---|
| @0 | IP version | `LAN_IP_VERSION1` 2 (v4 and v6) | 2 |
| @0x4 | MAC (6 bytes) | `ELAN_MAC_ADDR` | `br0`'s MAC |
| @0xc, @0x10 | IPv4 address, mask | `LAN_IP_ADDR`, `LAN_SUBNET` | the address and its prefix |
| @0x14, @0x24 | IPv6 address, prefix | `br0`'s, from `getifip6` | 0 (`odi` manages over IPv4 only) |
| @0x28 | port mask | LAN port (port 0) \| 0x18 = 0x19 | 0x19 |
| @0x2c | untagged ports | LAN port \| CPU port = 0x09 | 0x09; 0 on `management.vlan`, where `br0.<vid>` needs the tag |
| @0x30 | VLAN | `LAN_VLAN_ID1`, forced to 4009 | 4009; `management.vlan` if set |
| @0x34, @0x38 | priority enable, priority | 0, -1 | 0, -1 |
| @0x3c | MTU | 1500 | 1500 |
| @0x40, @0x44 | IVL, replace subnet | 0, 0 | 0, 0 |

VLAN 4009 is not private to RG: in bridge mode `pf_rg`'s
`omci_MaintainVlanTable` walks VIDs 0..4094 and adds the PON port to every
VLAN, 4009 included. It skips 4002 and 4008, and RG refuses the add on the
VIDs it reserves (4001, 4005, 4012-4017).

Stock adds one interface, for `LAN_IP_ADDR`. `odi` adds one for
`management.address` (tagged with `management.vlan` on the host port if
that is set, else untagged on 4009), then one for each of
`management.extra_addresses`, untagged on 4009. It runs where stock's
`startup` runs it: after `br0` gets `eth0.2`, its MAC and
`dev_port_mapping`, before the address goes on `br0`.

RG answers an add whose IP version, MAC, port masks, VLAN, priority and
IVL match an existing LAN interface with that interface's index, and adds
the address as another subnet of it (replace subnet is 0). So the extra
addresses, all untagged on 4009 with `br0`'s MAC, share one index with an
untagged `management.address`; `odi` records each index once.

`management.vlan` must not be one RG keeps: with the MAC-based tag
decision `odi init` turns on, `rtk_rg_lanInterface_add` refuses
4000 (protocol block), 4001 (CPU), 4002 (CPU SVLAN), 4005 (bind internet)
and 4012-4017 (bind other, 4012 plus the 5 LAN bindings of a build
without WLAN0; `pf_rg.ko`'s 28-byte VLAN entry shows ours is one).
`odi config` refuses those and 4009, the untagged interface's.

**`rtk_rg_interface_del`** (set 13219, 4 bytes: the index; the get side's
13219 is `initParam_set`). `Init_RG_ELan` starts with libmib's
`RG_Del_All_LAN_Interfaces` (2IY3 334f0), which deletes every index an
earlier call wrote to `/var/rg_lan_inf_idx`, and writes the index of the
interface it adds there. `odi` keeps the same list in
`/var/run/odi/rg-lan`. `odi config apply` of `management.address` or
`management.extra_addresses` deletes the interfaces
in that list and adds the new set, in `odi init`'s order, with `br0`'s
MAC, before it changes `br0`. These keys need `--confirm`, so a set that
cuts off management is rolled back when the confirm runs out, and
`odi config rollback` puts the old set back the same way. An add that
fails does not stop the others; the apply then fails and rolls back at
once, which deletes what was added and adds the old set again. An
interface whose delete fails stays in the list, so the next change
deletes it. A delete takes the interface with all of its subnets. `management.gateway` alone leaves RG alone. `br0`'s MAC
(`identity.mac`) changes only at a boot, so the management trap stays as
`odi init` added it.

**`management.vlan` changes only at a boot.** `rtk_rg_lanInterface_add`
refuses a VLAN that `rtk_rg_cvlan_add` has written (`RT_ERR 0x1005e`, used
by a customer VLAN; 2IY3 kernel 80208c5c), and once the OLT has given it
rules, `pf_rg.ko` has written nearly every VID. At boot the interface comes
first. Deleting the customer VLAN to make room would take the user's
traffic with it if the VID carries any, so `odi` doesn't. Until the reboot,
an address change stays on the VLAN the boot runs: `rtk_rg_interface_del`
deletes the VLAN of the last interface on it, so the add there is accepted
again.

VLAN 4009 is the exception. With `management.vlan` set and no extra
address, it has no interface, and `pf_rg`'s 4009 is in the way of the first
one. `odi` then deletes it with `rtk_rg_cvlan_del` (set 13222, 4 bytes: the
VID) and adds the interface again, but not while an interface that failed
to go may still be on it.

**What the delete and add take from the host port.** Both set the PVID of
the LAN and CPU ports to the VLAN of the untagged interface, else of the
first tagged one, else 4001 (2IY3 kernel 802064d0). The delete also clears
the VLAN's entry, and the add makes it again without the PON port. `pf_rg.ko`
writes both only when the OLT's rules change, so `odi config apply` puts them
back, also when an add failed and in the rollback:

- the PON port into the VLAN of each interface (`rtk_rg_cvlan_get`, then
  `rtk_rg_cvlan_add`, get 13238, the same 28 bytes), as `pf_rg.ko` had it.
  In `vlan.mode = "pvid"`, or with an OLT rule for untagged frames, the
  host's upstream traffic is on VLAN 4009 inside the switch: `pf_rg.ko`
  gives the LAN port the CPU port's PVID, and RG refuses the 4096 it then
  asks for (1..4094 only);
- the LAN port's PVID (`rtk_vlan_portPvid_set`), if it differed from the CPU
  port's: then `pf_rg.ko` had set it to an OLT rule's VID.

**`rtk_rg_gatewayServicePortRegister_add`** (get 13308: valid 1 @0, the
port as a 16-bit number @4, type 1 @8, the index out @0xc), right after
the LAN interface, as `startup`'s `RTK_RG_gatewayService_add`. Stock
registers 53, 123, 5060 and 67; `odi` registers 53 (DNS) and 123 (NTP), the
two its clients use: it runs no SIP and no DHCP.

**What RG does for management.** RG itself keeps the stick reachable
from the host in every VLAN; `odi` adds nothing to the switch's L2 table
and no ARP rule. From the RG source of this SDK generation (the
`romeDriver` with the 28-byte `rtk_rg_cvlan_info_t` our `pf_rg.ko` uses)
and the stock binaries:

- **br0's MAC is known in every VLAN.** On the RTL9602C, `LAN_FID` and
  `WAN_FID` are both 1. `rtk_rg_lanInterface_add` makes its VLAN (4009, or
  `management.vlan`) SVL in `LAN_FID`, and `rtk_rg_cvlan_add` does the same
  for every VLAN it writes; it refuses IVL while the MAC-based tag decision
  `odi init` turns on is set. `pf_rg.ko` builds its VLANs only through
  `rtk_rg_cvlan_add` (no raw `rtk_vlan_*` writes). The LAN interface add
  puts br0's MAC in the L2 table as a static SVL entry on the CPU port, in
  that FID. So when `omci_MaintainVlanTable` moves the LAN port's untagged
  ingress to another VLAN (in bridge mode, on every bridge connection
  change), frames to br0's MAC are still a known address there, not
  unknown unicast.
- **ARP for the stick goes to the stack.** RG's forwarding engine hands an
  ARP whose target address is a LAN interface's address to the protocol
  stack, and forwards every other ARP as any other frame. An RG ACL can't
  do better: it has no ARP target field, an IPv4 address range also
  requires an IPv4 frame in hardware, so it never matches ARP, and its
  actions are drop, permit, trap, QoS, trap to the protocol stack and
  policy route, with no copy. A rule that traps ARP from the LAN port to
  the stack keeps the router's ARP for its own IPoE or DHCP gateway from
  the PON, so `odi` adds none.

What does cut management in bridge mode is OMCI taking `eth0.2` out of
br0; `odi daemon` puts it back ([br0's port](#br0s-port)).

**The management trap** (not in stock). `odi init` adds one ACL right
after the gateway service ports, so frames to the stick reach the stack
whatever the VLAN and whatever meters the OLT's `Dot1RateLimiter` puts on
the LAN port (`pf_rtl96xx_SetDot1RateLimiter`; the stock plugin turns a
Calix TrafficDescriptor into a 0-kbps meter, see [calix-axos.md](calix-axos.md#dfp-34x-2iy3)).
It matches only frames to br0's MAC, which nothing on the PON side is
waiting for:

- `rtk_rg_aclFilterAndQos_add`, filter: ingress port mask 0x1 (the LAN
  port) and the destination MAC = br0's MAC (mask ff:ff:ff:ff:ff:ff).
- Weight 500, above the control-packet rules' 400.
- Action 4, trap to the protocol stack.

That sends frames to the stick to the CPU whatever the VLAN or the meter.
`odi daemon` walks RG's ACL table every 10 s with
`rtk_rg_aclFilterAndQos_find` (get 13251, 424 bytes, the index in and out
@0x1a0; it answers the rule at that index or the next one). If the rule is
missing, for example after an OMCI connection change, the daemon adds it
again. After three checks in a row that don't find it, it stops checking
and says so, so a table that can't hold the rule doesn't get a new copy
every 10 s.

Action 4 (`TRAP_TO_PS`) is the one RG's forwarding engine hands to the
protocol stack (it returns `RG_FWDENGINE_RET_TO_PS`); the plain trap 2 only
sends the frame to the CPU, where RG's forwarding engine handles it, so it
is not a guaranteed hand-off to Linux. The debug build reads the action from `/var/config/odi-debug/trap-action`, which
holds `2`, `4` or `off` (no rule, no check). Without that file, and in
every normal build, the action is 4.

ARP stays out of the trap. The router's ARP request for the stick is a
broadcast, and RG hands it to the stack once the broadcast meter lets it
through. With the rate-limiter and `libomci_mib` patches Calix's meter is
16 kbps, so the router needs no static ARP entry for the stick. Safe mode
starts no `omci_app`, so the OLT sets no meter there either. One would only
matter on a boot where `odi init` reports that one of those two patches
failed to mount, leaving the stock 0-kbps meter
([calix-axos.md](calix-axos.md#dfp-34x-2iy3)).

A call that fails is reported on the console with the SDK's code, the rest
of `odi init` still runs, and it exits non-zero; if management is then
unreachable, the boot is not healthy and counts towards [safe
mode](odi-cli.md#system-safe-mode). `odi config apply` of `management.address` or
`management.extra_addresses` replaces the RG LAN interfaces and changes
`br0` at once (`rtk_rg_interface_del` above).

**What `startup` does to RG after the LAN interface.** Up to `boa`,
every other call that reaches RG, and why `odi` makes
none of them (offsets in `/bin/startup` and 2IY3 `libmib`; WAN entry
fields from `configd`'s `ATM_VC_TBL` layout: `ChannelMode` @20,
`BridgeType` @21, `vprio` @214, `IpProtocol` @265, `RGWANIndex` @356):

| Call | What it adds | `odi` |
|---|---|---|
| `RG_check_Droute`, `RG_reset_static_route` | default and static routes | no: routing; `odi` is a bridge |
| `RTK_RG_FLUSH_Route_V6_RA_NS_ACL_FILE`, `RTK_RG_Set_ACL_Route_V6_RA_NS_Filter` (2ecd4) | RA/NS ACLs, only for a WAN entry with `ChannelMode` ≠ 0 (routed) and the IPv6 bit of `IpProtocol` | no: the stock default entry is a bridge (`ChannelMode` 0, `IpProtocol` 1), so stock adds none either |
| `RG_del_All_Acl_Rules`, `RG_add_default_Acl_Qos` (2c9c4) | per WAN entry with `vprio` ≠ 0: egress interface = its `RGWANIndex`, action QoS, 802.1p remark `vprio` - 1. It deletes only the indexes in `RG_ACL_DEFAULT_RULES_FILE`; the control-packet ACLs above are in their own files and stay | no: the rule matches only frames leaving through an RG WAN interface, and `odi` adds none (`rtk_rg_wanInterface_add` is class d) |
| `RG_del_PPPoE_Acl`, `RG_add_PPPoE_RB_passthrough_Acl` (32d20) | only for a WAN entry with `ChannelMode` 2 (PPPoE) and `BridgeType` 1 | no: the stock default entry is a bridge, so stock adds none either |
| `check_port_based_vlan_of_binding_bridge_inet_wan` | `rtk_rg_portBasedCVlanId_set` | no: `omci_app` and `pf_rg` program it from the OLT (class d) |

`odi probe` reads both back (`rtk_rg_initParam_get`, and
`rtk_rg_intfInfo_find` from index 0 on) and decodes them, next to `diag rg get
init` and `diag rg get intf entry N`, which run on yMod too
([Testing on a stick](ymod-stick-tests.md#testing-on-a-stick)).

## br0's port

OMCI can take br0's one port away in bridge mode; `odi daemon` puts it
back (not in stock). Nothing else is needed for management there: RG
keeps br0's MAC known and hands ARP for the stick to the stack ([What RG
does for management](#rg-init-and-the-lan-interface)).

**eth0.2 in br0.** br0's one port, which OMCI takes away. Stock
`omci_app`'s PPTP Ethernet UNI handler (`lib/omci/mib_EthUni.so`,
`EthUniDrvCfg` 3ac4 and `pptp_eth_uni_set_briIpInd` 3540) acts on the
UNI's *Bridged or IP ind* attribute. The ONU creates the ME with 2
("depends on the parent", which the handler ignores). When the OLT
*sets* it to a new value, the handler runs:
- **0 (bridged):** `brctl delif br0 eth0.<n+2>`, n being the ME's
  physical port ID, so `eth0.2` here;
- **1 (IP router):** `brctl addif br0 eth0.<n+2>`;
- **either way:** `echo <mask> > /proc/rg/hybrid_pptp_portmask`. The
  mask starts as 1 << the PON port (2). A bridged UNI's switch port is
  set in it and an IP-router one cleared, so a bridged LAN port 0 gives
  5.

It does nothing when the UNI-G says the UNI is not OMCI-managed.

An OLT that sets the UNI to bridged a few seconds after O5 leaves br0
with no port. The stack still receives on eth0.2, but its replies go
out of br0 and are lost, and nothing in stock puts the port back.

**`odi daemon` checks every pass (1 s)** that
`/sys/class/net/br0/brif/eth0.2` exists. When it doesn't:
- it puts br0's MAC back on eth0.2 if it differs (see [RG init and the
  LAN interface](#rg-init-and-the-lan-interface): br0 gets unicast only
  to its ports' MACs);
- it adds eth0.2 back with `SIOCBRADDIF` (the same call as `odi init`,
  with br0's MAC again);
- it checks that eth0.2 is promiscuous again, as `br_add_if` makes it.

**What it logs:**
- each re-add: `odi daemon: uptime 160.42 s: eth0.2 had left br0 (OMCI
  set the UNI to bridged?); added it back (1 since boot): eth0.2
  brport=yes promisc=yes`, counted in `/var/run/odi/br0-readds`. The
  fields after the colon are the ones the debug image's 1 s lines use
  (`br0 ports=1 eth0.2 brport=yes promisc=yes`), read again after the
  add;
- a failed add: at the 1st, 2nd, 4th... failure in a row.

**The cost:** management is cut from the `delif` to the next pass, at
most about a second. Forward delay is 0 and STP is off, so the port
forwards again at once. br0's forwarding database relearns the router's
MAC from its next frame, and ARP entries are not touched.

**Why odi leaves the hybrid mask alone.** On the 2IY3 there is no
`/proc/rg/hybrid_pptp_portmask`: the shell's `echo` fails, and
`mib_EthUni.so` ignores `system()`'s result (0x36e8), so stock's write
goes nowhere. `odi probe` says so (`pin hybrid_pptp_portmask: absent`;
`unreadable (...)` for any other error, the value where a kernel has
the entry). No other name for it exists: `pf_rg.ko` creates no `/proc` entry, and the
kernel's 132 `/proc/rg` entries (tables at 806b6080 and 806b9590) hold
nothing like it. Nor would the mask matter to br0: br0 has no other
port, so the software bridge cannot forward anything from eth0.2 to the
PON; the service path is the switch's and OMCI's, not br0's.

**Why not stop the `delif` at its source.** `omci_app` calls `system()`
on `brctl`, so a shim on its `PATH` could refuse `delif br0 eth0.2`, as
the `nv` shim refuses bank writes ([OMCI hazards](ymod-omci.md#omci-hazards)). That
would avoid the second's gap, but:
- it only covers this one caller, while the daemon's check catches
  eth0.2 leaving br0 for any reason;
- the gap happens once per provisioning (a set that changes the value),
  not repeatedly.

So the daemon's re-add is the fix, and a shim waits for a stick showing
the gap matters.

**`odi show status`** has a line for it (`br0 port    eth0.2 ok`, with
`(re-added <n> times)` once the daemon has put it back, `missing` while
it is out), and the end of `odi probe` reads it back (`pin br0 port
eth0.2: ok (brport=yes promisc=yes flags=0x1103, re-added 0 times)` and
`pin hybrid_pptp_portmask: absent`, which the debug image's state dumps
leave to its 1 s `br0 ports=N eth0.2 brport=... promisc=...` lines),
with each port's VLAN ingress and ACL state (`port lan accept=0
igr-filter=1 acl=1`) and the switch ACL entries in use, all RG's (`acl 94
template=0 ports=0x4 ...`, `acl entries in use: 6 of 96 read`): the last
line says how big the table is.
