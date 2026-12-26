# Stick tests (2IY3)

Besides [what any model needs](../../design/stick-tests.md), whose rules hold here too.

## Verify on a stick

| Assumption | Command |
|---|---|
| `odi init`'s RG init and LAN interfaces match stock's ([RG init](management.md#rg-init-and-the-lan-interface)) | the `rtk_rg_initParam_get` and `rtk_rg_intfInfo_find` blocks of `odi probe` on yMod against the stock values in [the RG blocks](#the-rg-blocks-of-odi-probe) |
| Which trap action delivers the frames to Linux (4, trap to the protocol stack, or 2) ([RG init](management.md#rg-init-and-the-lan-interface)). The stick staying reachable in bridge mode on a Calix line is verified (action 4); which action is what delivers them has not been observed directly | a debug image with `odi-debug/trap-action` at `4`, then `2`, then `off`. Each time, start with the fibre out, ping the stick through the PON coming up, and `odi log \| grep 'management trap'` afterwards |
| RG keeps br0's MAC as a static SVL entry in the FID every VLAN shares, and hands ARP for the stick to the stack ([What RG does for management](management.md#rg-init-and-the-lan-interface)) | `odi probe`'s `l2 br0 vid <v> fid <f>: port=3 flags=0x4` lines for 4009 and the LAN PVID after O5 (one FID, the entry on the CPU port, static). LAN management with no static ARP entry on the router, in auto and pvid mode: verified (Calix line). Still open: with `management.vlan`, and in an IPoE setup the router's ARP for its gateway answered over the PON |
| Optics: `/proc/lan_sds/dump_mirror` carries live DDM (A2h), so no RTDRV call is needed | `cat /proc/lan_sds/dump_mirror` twice, a minute apart, next to `odi show optics` |
| `odi daemon` holding user app 5 stops the kernel's `send to user app (5) fail (-1)` lines | `odi show status`'s `sfp app` line counting up; no such line in `odi log` |
| The laser chip's setup runs as on stock, and which chip the stick has ([The laser chip](stock-boot.md#the-laser-chip)): not tried on a stick with any chip | `odi log \| grep '\| rtkbosa'` after a boot names the chip; no `rtkbosa.sh failed` line. For an RTL8290B, `europa_drv` in `/proc/modules`. Then a start after a power cut: O5 and the same `odi show optics` as on stock |
| `sfpapp` isn't needed for the host to read DDM (the kernel's `sfp_main` keeps A2h fresh: [DOM to the host](../../monitoring.md#dom-to-the-host)) | the host's optical readings with `sfpapp` stopped; on the new image, [Testing on a stick](../../design/stick-tests.md#snmp-traps-and-the-host-link-drop) |

## The RG blocks of `odi probe`

As in [Testing on a stick](../../design/stick-tests.md#testing-on-a-stick):

| Probe block | Run | Matches when |
|---|---|---|
| `rg_softwareSourceAddrLearningLimit_get` (port 0) | `diag rg get softwareSourceAddrLearningLimit port_idx 0` | same limit (-1 none) and action (2 drop) |
| `rg_initParam_get` | `diag rg get init` | the four flags and the three callback pointers (`raw` @0x5c, @0x60, @0x64) are `diag`'s. Stock's values, which `odi init` sets: `igmp_snooping=1 mac_based_tag=1 wan_gpon_mode=1 ivl_multicast=0`, `fwd_vlan cpu=4001 cpu_svlan=4002 proto_block=4000 bind_internet=4005 bind_other=4012` (`diag` doesn't print these), and no nonzero word in `raw` but those and the pointers |
| `rg_intfInfo_find` | `diag rg get intf entry 0` (and `1`, …) | the fields match `diag`'s; past the last interface both give RG error `0x10012`. On stock, index 0 is `ip_version=2`, the `ELAN_MAC_ADDR`, `LAN_IP_ADDR`/`LAN_SUBNET`, `ports=0x19 untagged=0x9 vlan=4009 pri=-1 mtu=1500`; on `odi` with the same address the same, except the IPv6 words at @0x38..@0x48 of `raw` (0 on `odi`). With `management.vlan` or `extra_addresses`, one block per address as in [RG init](management.md#rg-init-and-the-lan-interface). A WAN interface (`is_wan` @0x20 set; stock with a WAN connection) shows as `is a WAN interface` with its type and MAC, not as a LAN one |

## MAC table

RG learns, ages and flushes the LAN port's MACs in software, so `odi`
only sets RG's limit. What only a stick shows:

1. **The RG calls**: `odi probe`'s `rg_softwareSourceAddrLearningLimit_get`
   against `diag rg get softwareSourceAddrLearningLimit port_idx 0`, before
   and after `odi set switch.learning_limit 4; odi config apply --confirm 5m`.
   Then from a fifth host MAC no frames pass.
2. **What the live OLT sends**: after the OLT provisions the MAC bridge, read
   the `mac table` line of `odi show status`; with
   `switch.enforce_mac_table = true` and a limit set, check that `odi daemon`
   logs the re-assert within 10 s when the OLT's depth replaces it.

## Host SerDes modes (SerDes trial)

This one **changes** the stick: it tries `LAN_SDS_MODE` values with an
automatic return to the working mode. The values are in
[serdes.md](serdes.md#serdes-modes-lan_sds_mode). Ask the owner first: a mode
the host can't link with cuts off management until the revert.

2.5G has never been run on real hardware: do 4, 5 and 6 only with a 2.5G host
cage, and shape the host's upstream to GPON's ~1.24 Gbit/s for the throughput
part.

**You need** a 1G host SFP cage, the stick running the custom firmware, and
SSH working on the current mode (note it: `odi config show | grep sds_mode`,
`cat /proc/lan_sds/lan_sds_cfg`).

**Which values, in order:**

- `auto` (the default) from a cold boot. Report every `host SerDes` line
  (`odi log`; in the debug image `boot-<n>.log` too) and the `host serdes`
  line of `odi show status`. Times count from `odi init`'s write; the link
  itself takes a few seconds more:

  | Host | Nothing kept (`rm /var/config/odi.sds`) | Next boot |
  |---|---|---|
  | 1G, auto-negotiation off | 7, after 68 to 72 s | 7, after 5 to 7 s |
  | 1G, auto-negotiation on | 1, after 5 to 7 s | the same |
  | 2.5G | 6 at once, else 4 after 47 to 50 s | that mode at once |

  Leave each linked for 3 minutes: `linked for 180 s: kept for the next boot`.
- Swap the host's setting without a reboot, both ways: auto-negotiation off to
  on (kept 7), and on to off (kept 1). The search has to leave the kept mode
  by itself. After off to on, 7 may log SerDes status `0x00000111` with 0
  frames; note it.
- A host that sends nothing (port up, no address, no LLDP): the log says
  `staying in ... for 300 s`, and the first frame makes the link.
- A 2.5G host: also note the SerDes status and the frame count in the log. A
  status other than `0x00000111` with frames counted means the search needs
  another link check for 2.5G.
- After a search that passed 4 or 6 and linked in 1 or 3: `odi show status`
  says `host port   not forced`, and throughput is full 1G.
- `sgmii-phy` at the host's 1G settings, auto-negotiation on and off;
  `hisgmii-phy`, `hisgmii-mac` and `2500base-x` with a 2.5G host.

**Each try:**

1. Arm the trial with a deadline long enough to reboot and retry the host
   (here for 2):
   ```sh
   odi set host.sds_mode sgmii-phy
   odi config apply --confirm 15m
   reboot
   ```
   Reboot before the deadline: an armed reboot-class trial that expires
   before the reboot just restores the startup config.
2. Set the host port as listed above. The trial boot gets the full 15
   minutes again.
3. Within them, check from the host: link up, at what speed, SSH works; then
   on the stick `cat /proc/lan_sds/lan_sds_cfg`, `odi show status`, and any
   kernel message logged after the mode write (`odi log`). Write down the value, the host
   settings (auto-negotiation on or off) and the messages.
4. Then either `odi config confirm` to keep it, or let it lapse. With no link,
   do nothing: at the deadline `odi` restores the old `odi.toml` and reboots.
   A power cycle during the trial reverts at once. Set the host port back to
   its old settings to get management back.

What to report per value: link yes/no and speed at each host
setting, any kernel message naming the mode, and whether traffic flows
(`odi show counters lan` moving).
