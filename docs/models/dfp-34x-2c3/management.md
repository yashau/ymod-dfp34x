# DFP-34X-2C3: management through the switch

The forwarding engine is `pf_rtk.ko`: OMCI programs the bare switch, and every
`rtk_rg_*` call answers EPERM. `fw/odi/src/dp_rtk.c` is its datapath. All of this is
read from the stock kernel (Linux 2.6.30.9 #141) and `pf_rtk.ko`. On a stick, with the
fibre out, the switch took odi's rules and kept them; what is still open is [at the
end](#not-proven).

## What the kernel leaves

`rtk_switch_system_init` (`8010bfd4`), which `pf_rtk` calls while it loads, is what
prepares the switch for `br0`. It ends at the first call that fails, and one of its
first turns on port 1's ACL. A chip without a port 1 (types 1, 3, 6 and 7 of the
chip's fuses) refuses that; only 1 and 3 are spared the call. `pf_rtk` ignores the
answer. So one stock image leaves one of two switches:

| | It ran whole | It ended there |
|---|---|---|
| CPU port | in no flood mask | in all three: broadcast, unknown unicast and unknown multicast reach the CPU |
| ACL templates 2, 3 | the DMAC and others; selectors 11..15 and the SMAC | the defaults, selectors 0..15 |
| ACL selectors 11..14 | an ARP frame's target address | the default, which is not |
| Rule 3, ARP for `br0`'s address | works | is accepted and compares the wrong bytes |
| Rule 4, `br0`'s MAC | there | refused: template 2 holds no DMAC |

A stick has shown the second. There, stock's management comes by the
flood and by `br0`'s static L2 entry on the CPU port (`omci_device_event`), both of
which the OLT's MAC filters can cut. odi counts on neither set: it reads what its
rules need, sets what is its own, and `odi probe` prints the templates, selectors and
flood ports. The debug image logs them, the rules, the L2 entry and the ports at each
boot, before odi's rules and after its last write.

**Multicast:** stock's `igmpd` takes the CPU port out of that mask, and `odi init`
does the same: `br0` reads no multicast, and every stream the OLT sends would cost it
CPU time. OMCI changes the masks for the LAN port only.

**The L2 entry** is kept by FID (SVL, FID 0). To read it on stock: `diag l2-table get
mac-ucast filter-id 0 mac-address <mac>`. With `vid 0` `diag` asks for a VLAN's entry
(IVL), another key.

## Rules to the CPU

Ingress ACL entries, of 96:

| Entry | Whose | Matches | Does |
|---|---|---|---|
| 1 | the kernel | | |
| 2 | odi | LAN, `br0`'s MAC, tagged or not | trap, priority 2 |
| 3, 4 | the kernel | LAN and port 1, as above | 3 trap, priority 0; 4 priority 2 only |
| 9 and up | odi | LAN, ARP for each management address, on `management.vlan` for the first | trap, priority 0 |
| 95 down | `pf_rtk` | the OLT's filters | |

A rule can only match fields its template holds, and is refused with EPERM
otherwise:

- `br0`'s MAC uses template 0, which has the DMAC on every chip. `pf_rtk`'s rules use
  it too, so odi reads it and never writes it.
- ARP uses template 6 and selectors 0..5, which nothing else in the kernel, `pf_rtk` or
  `omci_app` uses. odi sets them to the ethertype and the target address of an
  untagged frame (offsets 12, 40, 38) and of a tagged one (16, 44, 42), and reads
  them back. The rule for a VLAN wants a C-tag and no S-tag.

`odi probe` shows odi's rules by name (`trap acl 2 <br0's MAC>: there`, `there, but`
what keeps it from matching, `gone`, `another rule`; `trap acl - <rule>: refused`), and
every entry in use as the switch has it (`acl 2 ...`).

A rule the switch refuses is no `odi init` failure: management may work without it, by
what the kernel left, so a [trial boot](../../design/upgrade.md) is kept or not by the
host's traffic alone. `odi init` logs `NOT in the switch: ...`, and `odi daemon` tries
again every 10 s and reports `mgmtRule`
([What is not fine](../../monitoring.md#what-is-not-fine)) until the rule is in. **At risk
meanwhile:** a MAC filter of the OLT's can cut the stick's address off, at any time and
after a trial was found healthy. In a `config apply` a refused rule still fails the
apply, which goes back.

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
  is asked of any frame. It also writes the VLAN table anew when the OLT changes a
  connection (`omci_MaintainVlanTable`), so the LAN port keeps no old VLAN.

The OLT's *Bridged or IP ind* ([br0's port](../../design/management.md#br0s-port))
names `eth0.2` here too: `delif` finds nothing to take, and `addif` adds a port
that is down and so passes nothing.

## What the OLT can undo

`odi daemon` looks every 10 s and puts back:

| OMCI | `pf_rtk` | odi |
|---|---|---|
| UNI locked (Administrative State) | the LAN port's link is forced down | the port on again, unless `pon.link_drop` has it down |
| UNI unlocked | the link leaves the MAC's force, which `hisgmii-phy`, `hisgmii-mac`, `2500base-x`, `sgmii-force` and the `host.*` force keys set | the force as it was, with three tries in a row at most; the SerDes is not reset |
| nothing known | a rule, template 6 or a selector of odi's changed | set again |
| a MAC filter taken back | the port's ACL is off, all entries with it | the ACL on again |
| MIB reset, at each registration | share meters 0..14 at rate 0: a storm meter then drops all it meters | the storm meters again, also with `enforce_storm_control` off |

`pf_rg` on the 2IY3 ignores the UNI lock.

## Limits

The switch learns 1088 MACs and refuses a higher limit; a larger
`switch.learning_limit` is set as 1088, and the log says so. Unknown multicast from the
PON floods, IGMP and MLD included, as stock does with snooping off; odi sets it for
IPv6 too, a type of its own that stock's startup leaves alone.

## What odi takes as it finds it

Not set by odi, and shown by `odi probe` or `odi show`:

- the VLAN function off, PVID 0 and every frame type accepted on the ports: with the
  function on, a tagged frame would need its VLAN to have the CPU port;
- `br0`'s static L2 entry: without it rule 2 still brings its frames, but they are
  unknown unicast, which `switch.storm_control` limits;
- the learning limit, 1088 and then forward, with `switch.learning_limit` 0;
- the direction of the laser's pins 0 and 13, of which odi writes the level, as stock.

## Not proven

- which entry wins when two match: odi counts on the lowest index. If the
  actions of all that match are merged, a drop of the OLT's MAC filter still
  takes management frames;
- that odi's rules match a real frame: the flood and the L2 entry can carry management
  without them;
- that they do for ARP on a VLAN, and that a trapped frame keeps its tag
  up to `br0.<vlan>`;
- that the CPU's tagged replies leave the LAN port, tagged;
- that the classifier drops the CPU's frames for the PON port as its setting says.
