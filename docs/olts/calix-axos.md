# Calix AXOS OLT

yMod on a 2IY3 in place of a Calix ONT (tested with a GigaHub 812Gv2) on a Calix AXOS
OLT, which names itself in the OMCI log as `OltVendorId=CALX` (`0x43414c58`),
`EquipId=AXOS`. The [2C3](../models/dfp-34x-2c3/README.md#status) is untested here; what
it does otherwise is named below. In the examples the PON-side VLAN is 91 and the
subscriber VLAN 81.

## Identity

Calix ONTs use the vendor ID `CXNK`. The FSAN on the label is the GPON serial.

```sh
odi set identity.gpon_sn CXNKxxxxxxxx
odi set identity.hw_serial 43584E4Bxxxxxxxx    # "CXNK" in hex + the same 8 hex digits
odi set identity.ploam_password 00000000000000000000
odi config apply                               # used from the next boot
```

An all-zero PLOAM password was accepted. `identity.vendor_id` follows from the
serial; leave `identity.mac` and `mac_key` on `auto`.

The OLT also creates a proprietary ME (class 65313) that `omci_app` doesn't
know. `omci.fake_ok = 1`, the default, acknowledges it.

## VLAN translation

The ISP's router tags its WAN traffic (VLAN 81 here), and the OLT tells the ONT
to translate that to the PON-side VLAN 91. Both modes carry PPPoE at the same
speed, with `switch.enforce_storm_control` off:

- `vlan.mode = "auto"` (default): the OLT's rules as given; the router tags
  VLAN 81.
- `vlan.mode = "pvid"`: untagged router. Leave `vlan.vid` at 0 and odi takes
  the VID from the OLT's rule (91 here) and follows it if the ISP changes it;
  `vlan.vid = 91` pins it. It is the PON-side VID, never 81: with any other
  VID `omci_app` builds no rule for the LAN port and nothing passes.

```sh
odi set vlan.mode pvid
odi config apply                  # used from the next boot
```

`odi show status`'s `vlan` line shows both VIDs of the OLT's rule. Keys:
[odi-toml.md](../odi-toml.md#vlan); design: [vlan.md](../design/vlan.md),
and the two patches pvid mode needs on the 2IY3 (the 2C3 needs none):
[patches.md](../models/dfp-34x-2iy3/patches.md#the-vlan-patches).

What the OLT sends, for these VLANs:

```
MacBriPortCfgData     Create(0x0101, TPType=0x01 (PPTP UNI), TPPointer=0x0101)
MacBriPortCfgData     Create(0x2401, TPType=0x03 (802.1p mapper), TPPointer=0x2401)
VlanTagFilterData     Create(0x2401, FilterTbl=0x005b..., FwdOp=0x10, NumOfEntries=1)
ExtVlanTagOperCfgData Create(0x0101, AssociationType=0x02 (PPTP UNI), AssociatedMePoint=0x0101)
ExtVlanTagOperCfgData Set(0x0101, InputTPID=0x8100, OutputTPID=0x8100, DsMode=0x00)
ExtVlanTagOperCfgData Set(0x0101, ReceivedFrameVlanTaggingOperTable=0xf800000080288000400f8006000802de)
```

`VlanTagFilterData` (ME 84) holds the PON-side VID: `0x005b` = 91. The extended
VLAN entry (ME 171) is four 32-bit words:

| Word | Hex | Fields | Meaning |
|------|-----|--------|---------|
| 1 | `f8000000` | filter outer prio 15, outer VID 4096 | no outer tag |
| 2 | `80288000` | filter inner prio 8, inner VID 81 | single-tagged VID 81, any priority |
| 3 | `400f8006` | remove 1 tag, treatment outer prio 15 | strip the tag, no outer tag added |
| 4 | `000802de` | treatment inner prio 8, VID 91, TPID 6 | add VID 91, copy priority |

## Storm control

The OLT provisions a `Dot1RateLimiter` for the LAN port:

```
TrafficDescriptor Create(0x3011, PIR=0x00000bb8)   # unknown unicast flood
TrafficDescriptor Create(0x3012, PIR=0x00000bb8)   # broadcast
TrafficDescriptor Create(0x3013, PIR=0x00000bb8)   # multicast
Dot1RateLimiter   Create(0x3010, ParentMePtr=0x0001, TpType=0x01,
                         UsUcFloodRatePtr=0x3011, UsBcRatePtr=0x3012,
                         UsMcPayloadRatePtr=0x3013)
```

The vendor's OMCI code reads each TrafficDescriptor's CIR alone; Calix sets
only PIR, so its meters come out at 0 kbps and every broadcast from the router
(PPPoE PADI, DHCP DISCOVER, ARP) is dropped at the LAN port. There are two
writers: `mib_Dot1RateLimiter.so`, and `libomci_mib.so`'s
`omci_update_dot1_rate_limiter_port_mask` when the UNI joins the bridge. yMod
mounts patched copies of both, in every mode, that use max(CIR, PIR) for the
rate and max(CBS, PBS) for the burst, or a bucket of 0x3fff when, as
on Calix, the OLT gives neither ([2IY3](../models/dfp-34x-2iy3/patches.md),
[2C3](../models/dfp-34x-2c3/patches.md#the-rate-writers)).

The rates are bytes/s. The OMCI platform module turns them into kbps as rate × 8 / 1024,
rounded down, and the switch holds them in steps of 8 kbps, rounded down. So PIR 3000
becomes 23 kbps, held as 16 kbps: `odi probe` on a 2IY3 shows `rg-meter 0 rate=16 kbps
ifg=0 bucket=16383` for each of the three meters.

A Calix line needs nothing more. To put your own limits in place of the OLT's,
set `switch.storm_control.*` and:

```sh
odi set switch.enforce_storm_control true
odi config apply
```

`odi daemon` then re-asserts them every 10 s when OMCI changes a port's enable,
its meter index or the meter's rate.

## Management

Two things on a Calix line would cut a 2IY3's management off, and yMod handles both:

- **OMCI takes eth0.2 out of br0.** When the OLT sets the PPTP UNI's *Bridged
  or IP ind* to bridged, `mib_EthUni.so` runs `brctl delif br0 eth0.2`, and the
  stick's replies go nowhere. `odi daemon` checks every second and adds it back
  ([br0's port](../design/management.md#br0s-port)).
- **The OLT's meters** ([above](#storm-control)). Besides the patches, the
  management trap, an RG ACL, sends frames from the LAN port to br0's MAC to
  the CPU, whatever the VLAN or the meter. `odi init` adds it, and
  `odi daemon` adds it again within 10 s if OMCI removes it
  ([management.md](../models/dfp-34x-2iy3/management.md#rg-init-and-the-lan-interface)).

A 2C3 isn't hit by the first, and has switch rules for its MAC and for ARP in place of
the trap ([management.md](../models/dfp-34x-2c3/management.md)).

The router needs no static ARP entry for the stick. Its ARP request is a
broadcast, which the trap doesn't take; the 16-kbps broadcast meter lets it
through. An entry matters only on a boot whose `odi init` log says the
`omci rate limiter` or `libomci_mib` patch is not mounted, which leaves the
meter at 0. On a MikroTik, with the stick's management address, br0's MAC (on
`odi init`'s `management trap:` line) and your interface:

```
/ip arp add address=192.168.1.1 mac-address=02:AA:BB:CC:DD:01 interface=sfp1
```

Safe mode starts no `omci_app`, so the OLT sets no meter there.

Still open on the 2IY3: whether the trap's action 4 (trap to the protocol stack, the
default) or 2 (trap) is what gets the frames to Linux
([Verify on a stick](../models/dfp-34x-2iy3/stick-tests.md#verify-on-a-stick)). No RG ACL can
trap ARP by its target address (it has no such field), and trapping all ARP
would keep the router's own ARP from the PON.

## Timing

After a stick power cycle, the WAN connection comes back in about 3 minutes:
boot, ranging, OMCI provisioning. A warm reboot of a MikroTik doesn't
power-cycle its SFP cage, so the connection returns as soon as the router is
up.
