# DFP-34X-2C3: management through the switch

The forwarding engine is `pf_rtk.ko`: OMCI programs the bare switch, and every
`rtk_rg_*` call answers EPERM. `fw/odi/src/dp_rtk.c` is its datapath, not yet
tested on a stick. All of this is read from the stock kernel (Linux 2.6.30.9 #141)
and `pf_rtk.ko`; what only a stick can show is [at the end](#not-proven).

## Rules to the CPU

The CPU port is in no flood mask. Ingress ACL entries, of 96:

| Entry | Whose | Matches | Does |
|---|---|---|---|
| 1, 5..8 | the kernel | | |
| 2 | odi | LAN, `br0`'s MAC, tagged or not | trap, priority 2 |
| 3 | the kernel | LAN and port 1, untagged ARP for the address `br0` was given last | trap, priority 0 |
| 4 | the kernel | LAN and port 1, `br0`'s MAC | priority 2 only |
| 9 and up | odi | LAN, ARP for each management address, on `management.vlan` for the first | trap, priority 0 |
| 95 down | `pf_rtk` | the OLT's filters | |

With entry 4 alone `br0`'s frames reach the CPU by a static L2 entry, after the
OLT's MAC filters have had them. The ARP rule for a VLAN needs a template
the kernel has not: odi sets template 6. Like the kernel's rule for tagged ARP
(entry 6), it wants a C-tag and no S-tag.

`odi probe` shows odi's rules by name (`trap acl 2 <br0's MAC>: there`, or `gone`,
`another rule`), and every entry in use as the switch has it (`acl 2 ...`).

Three writers reach odi's entries only in cases that do not come up: the kernel
writes 2 under a flag `pf_rtk` never passes, `switch_trap2cpu` in `/proc` writes
0, and with 9..95 full `omci_copyArpToCpu` and `omci_SetIgmpMldInternalPri`
search down to 0.

`pf_rtk` acts on `br0` and `pon0` only.

## br0's port

`br0` holds `eth0`, as on stock (libmib's `ELANVIF`), not the 2IY3's `eth0.2`.
odi writes nothing to `/proc/rtl8686gmac/dev_port_mapping`:

- **Receive:** the kernel's boot map gives `eth0` every port but the PON's, which
  `omci_app` gives to `pon0`.
- **Carrier:** `eth0` has one from the start and no link event takes it away. The
  driver's probe leaves port 0's link events on the device it registered last,
  `pon0`, so `Port0 => ifname:pon0.2 , dev:pon0` in that file is normal. Mapped to
  `eth0.2` after the link came up, the port never gets a carrier there, and
  without one the bridge passes nothing. The 2IY3's probe maps it itself.
- **Transmit:** a frame on `eth0` names no port. The switch looks unicast up;
  broadcast and multicast go to every port, the PON's too. There the classifier
  has the last word: `pf_rtk` sets "permit without PON" for what matches no
  upstream rule, and each rule names its port. So the OLT gets a frame of the
  stick's own only if it set up the CPU port as well (an IP host, ME 134, or a
  VEIP) and that rule takes the frame's VLAN, on stock as here. Don't put
  `management.vlan` on such a VLAN.
- **VLANs:** `pf_rtk` keeps the switch's VLAN function off, so no VLAN membership
  is asked of a tagged reply.

The OLT's *Bridged or IP ind* ([br0's port](../../design/management.md#br0s-port))
names `eth0.2` here too: `delif` finds nothing to take, and `addif` adds a port
that is down and so passes nothing.

## What the OLT can undo

`odi daemon` looks every 10 s and puts back:

| OMCI | `pf_rtk` | odi |
|---|---|---|
| UNI locked (Administrative State) | the LAN port's link is forced down | the port on again, unless `pon.link_drop` has it down |
| UNI unlocked | the link leaves the MAC's force, which `hisgmii-phy`, `hisgmii-mac`, `2500base-x`, `sgmii-force` and the `host.*` force keys set | the force as it was, with three tries in a row at most; the SerDes is not reset |
| a MAC filter taken back | the port's ACL is off, all entries with it | the ACL on again |
| MIB reset, at each registration | share meters 0..14 at rate 0: a storm meter then drops all it meters | the storm meters again, also with `enforce_storm_control` off |

`pf_rg` on the 2IY3 ignores the UNI lock.

## Limits

The switch learns 1088 MACs and refuses a higher limit; a larger
`switch.learning_limit` is set as 1088, and the log says so. Unknown multicast from the
PON floods, IGMP and MLD included, as stock does with snooping off; odi sets it for
IPv6 too, a type of its own that stock's startup leaves alone.

## Not proven

- which entry wins when two match: odi counts on the lowest index. If the
  actions of all that match are merged, a drop of the OLT's MAC filter still
  takes management frames;
- the tagged ARP rule on a real frame, and that a trapped frame keeps its tag
  up to `br0.<vlan>`;
- that the CPU's tagged replies leave the LAN port, tagged;
- that the classifier drops the CPU's frames for the PON port as its setting says.
