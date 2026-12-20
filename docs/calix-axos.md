# Calix AXOS OLT

Notes for replacing a Calix ONT (tested with a GigaHub 812Gv2) on a network
with a Calix AXOS OLT. The OLT identifies itself in the OMCI log as
`OltVendorId=CALX` (`0x43414c58`), `EquipId=AXOS`.

On a 2C3's stock firmware two things need handling on top of the generic
guide: a 0 kbps storm-control limit derived from the OLT's rate limiter, and a
VLAN translation rule the stick doesn't apply. The 2IY3 and yMod are in
[their own section](#dfp-34x-2iy3). The PON-side VLAN in the examples is 66,
the subscriber VLAN 10.

## Identity

Calix ONTs use the vendor ID `CXNK`. The FSAN on the label is the GPON serial.

```sh
flash set GPON_SN CXNKxxxxxxxx
flash set PON_VENDOR_ID CXNK
flash set HW_SERIAL_NO 43584E4Bxxxxxxxx   # "CXNK" in hex + the same 8 hex digits
flash set GPON_PLOAM_PASSWD 00000000000000000000
mib commit
```

Set bridge mode as in [stock-firmware.md](stock-firmware.md#bridge-mode) (`flash set DEVICE_TYPE 0`); the OLT's
service only reaches the SFP side in bridge mode.

An all-zero PLOAM password was accepted. Calix's OUI is `F8:85:F9` if you want
to set `OUI` for consistency; leave `ELAN_MAC_ADDR` / `MAC_KEY` alone (see
[stock-firmware.md](stock-firmware.md#2-clone-the-ont-identity)).

The OLT also creates a proprietary ME (class 65313) that this firmware doesn't
know. `OMCI_FAKE_OK=1` makes the stick acknowledge it; that was left enabled.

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

This firmware turns it into switch storm control on port 0 (the LAN port) with
**0 kbps** meters:

```
# diag storm-control get broadcast port all
Port State   Meter
0    Enable  1
2    Disable 0
# diag meter get entry 1
Meter idx = 1 , meter rate = 0     Kbps, include IFG = Disable , burst size = 0
```

`multicast` (meter 2) and `unknown-unicast` (meter 0) are set the same way.
Every broadcast from the router is dropped at the LAN port. WAN setup starts
with a broadcast (PPPoE PADI, DHCP DISCOVER), so the connection never comes up,
while unicast to the stick's own IP keeps working. In the counters, `dot1dTpPortInDiscards` on port 0 rises one
for one with `ifInBroadcastPkts` (`diag mib dump counter port 0`).

Turning them off restores traffic immediately:

```sh
diag storm-control set broadcast port 0 state disable
diag storm-control set multicast port 0 state disable
diag storm-control set unknown-unicast port 0 state disable
```

The OLT re-applies the rate limiter on every boot and can re-provision at any
time, so this needs the boot hook from
[stock-firmware.md](stock-firmware.md#4-persistent-boot-script) and a script that keeps
checking: [examples/calix-axos-rc.local](../examples/calix-axos-rc.local)
checks every 10 seconds.

```sh
tools/stick-ssh.sh 'cat > /var/config/rc.local; chmod 755 /var/config/rc.local' < examples/calix-axos-rc.local
```

## VLAN translation

**Method:** stick VLAN Settings → Manual → **PVID 66** (the PON-side VLAN), and
the router sends **untagged**. Details below.

With the Calix ONT, the router sends its WAN traffic (PPPoE in this example)
tagged with the subscriber VLAN (10).
The OLT tells the ONT to translate it to the PON-side VLAN (66).

From the OMCI log:

```
MacBriPortCfgData     Create(0x0101, TPType=0x01 (PPTP UNI), TPPointer=0x0101)
MacBriPortCfgData     Create(0x2401, TPType=0x03 (802.1p mapper), TPPointer=0x2401)
VlanTagFilterData     Create(0x2401, FilterTbl=0x0042..., FwdOp=0x10, NumOfEntries=1)
ExtVlanTagOperCfgData Create(0x0101, AssociationType=0x02 (PPTP UNI), AssociatedMePoint=0x0101)
ExtVlanTagOperCfgData Set(0x0101, InputTPID=0x8100, OutputTPID=0x8100, DsMode=0x00)
ExtVlanTagOperCfgData Set(0x0101, ReceivedFrameVlanTaggingOperTable=0xf800000080050000400f800600080216)
```

`VlanTagFilterData` (ME 84) holds the PON-side VID: `0x0042` = 66. The extended
VLAN entry (ME 171) is four 32-bit words:

| Word | Hex | Fields | Meaning |
|------|-----|--------|---------|
| 1 | `f8000000` | filter outer prio 15, outer VID 4096 | no outer tag |
| 2 | `80050000` | filter inner prio 8, inner VID 10 | single-tagged VID 10, any priority |
| 3 | `400f8006` | remove 1 tag, treatment outer prio 15 | strip the tag, no outer tag added |
| 4 | `00080216` | treatment inner prio 8, VID 66, TPID 6 | add VID 66, copy priority |

```python
w = bytes.fromhex("f800000080050000400f800600080216")
w1, w2, w3, w4 = (int.from_bytes(w[i:i+4], "big") for i in range(0, 16, 4))
print("filter inner VID", (w2 >> 15) & 0x1FFF)    # 10
print("tags to remove", (w3 >> 30) & 0x3)          # 1
print("treatment inner VID", (w4 >> 3) & 0x1FFF)  # 66
```

The stick stores the rule (`omcicli mib get ExtVlanTagOperCfgData`) but the data
path doesn't use it, whatever `VLAN_CFG_TYPE`, `OMCI_OLT_MODE` or `OMCI_TM_OPT`
is set to:

```
# omcicli dump conn
UNI ExtVlan Ptr: 0x00
filter C-TAG Mode: FILTER VID
(PRI,TPID,VID): (0,...,66)
```

So set the PON-side VLAN on the stick and send untagged from the router:

```sh
flash set VLAN_CFG_TYPE 1
flash set VLAN_MANU_MODE 1
flash set VLAN_MANU_TAG_VID 66
mib commit
reboot
```

`omcicli dump conn` then shows `filter C-TAG Mode: NO TAG` with VID 66 added
upstream. On the router, run the WAN client (PPPoE, DHCP, ...) directly on the
interface facing the stick, with no VLAN interface.

### yMod (2IY3)

Both modes carry PPPoE on a stick on a Calix AXOS line, at the same speed,
with `switch.enforce_storm_control` off:

- `vlan.mode = "auto"`: the OLT's rules as given; the router tags VLAN 10.
- `vlan.mode = "pvid"`: untagged router, as on the 2C3. Leave `vlan.vid` at
  0 and odi takes the VID from the OLT's rule (66 here) and follows it if
  the ISP changes it; `vlan.vid = 66` pins it. `vid` is the PON-side VID
  (66), never 10: with any other VID `omci_app` builds no rule for the LAN
  port and nothing passes. On the 2IY3 pvid mode needs the ME 171
  attach patch, which turns off the OLT's VLAN translation for the port
  ([odi-toml.md](odi-toml.md#vlan); design in
  [custom-firmware.md](custom-firmware.md#the-lan-ports-vlan)). Downstream
  the tag comes off only with the `libomci-mib` patch: stock, the downstream
  rule keeps VID 66 (`/proc/omci/l2`: `Ctag action: Transparent`); patched,
  it reads `Ctag action: Delete` and the router gets the frames untagged.

## DFP-34X-2IY3

The stock 2IY3 on a Calix line:

- `DEVICE_TYPE 0` (bridge), as on any OLT.
- VLAN: stock manual PVID has no effect here: the 2IY3 attaches the OLT's
  ME 171, and its rules then ignore the manual setting. On stock the router
  tags VLAN 10; on yMod see [above](#ymod-2iy3).
- `OMCI_FAKE_OK=1` is already the 2IY3 default.

**Stock firmware loses management in bridge mode.** On a Calix line, stock
`V1.1.4-250620` with `DEVICE_TYPE 0` answered on its management address
with the fibre out. It went silent 3–8 s after the fibre went in, and sent no
frames at all on the host link, which stayed up. Router mode (`DEVICE_TYPE 1`)
on the same line stayed reachable, but passes no traffic. Keep the stock
fallback bank in router mode on this line.

The cause, from the stock binaries (static analysis, not yet proven on a stick):

- In bridge mode, when the OLT sets the PPTP UNI's *Bridged or IP ind* to
  bridged, stock `omci_app`'s `mib_EthUni.so` runs `brctl delif br0 eth0.2`.
  br0 is left with no port: the stick still receives, but its replies go
  nowhere.
- The OLT's `Dot1RateLimiter` becomes 0-kbps unknown-unicast and broadcast
  meters on the LAN port, as on the 2C3, which can drop the router's
  broadcasts, its ARP for the stick included.

Moving the LAN port's untagged frames to another VLAN (`pf_rg`'s
`omci_MaintainVlanTable`) is not a cause: RG keeps br0's MAC in the one
FID all its VLANs share
([custom-firmware.md](custom-firmware.md#rg-init-and-the-lan-interface)).

yMod does three things about it, and has a fourth as an option:

- **eth0.2 back in br0.** `odi daemon` checks every second and adds it back
  ([custom-firmware.md](custom-firmware.md#br0s-port)).

- **The OLT's rate limits as it asks.** The stock `mib_Dot1RateLimiter.so`
  reads each TrafficDescriptor's CIR alone; Calix sets only PIR, hence the
  0-kbps meters. A second writer sets the same meters when the UNI joins the
  bridge, again from CIR alone: `libomci_mib.so`'s
  `omci_update_dot1_rate_limiter_port_mask`. yMod mounts patched copies of
  both, in every mode, that use max(CIR, PIR) for the rate and max(CBS, PBS)
  for the burst, or RG's default bucket 0x3fff when, as on Calix, the OLT
  gives neither
  ([custom-firmware.md](custom-firmware.md#patched-stock-binaries)). The
  TrafficDescriptor's rates are bytes/s. pf_rg turns them into kbps as
  rate × 8 / 1024, rounded down, and puts the meter in bit mode. The switch
  holds a bit-mode rate in steps of 8 kbps, rounded down. So PIR 3000 becomes
  23 kbps, held as 16 kbps: `odi probe` shows
  `rg-meter 0 rate=16 kbps ifg=0 bucket=16383` for each of the three meters.

- **The management trap.** An RG ACL sends frames from the LAN port to br0's
  MAC to the CPU, whatever the VLAN or the meter. `odi init` adds it, and
  `odi daemon` adds it again within 10 s if OMCI removes it
  ([custom-firmware.md](custom-firmware.md#rg-init-and-the-lan-interface)).
- **`switch.enforce_storm_control = true`** (optional; default `false`). It
  re-asserts the configured storm control every 10 s when OMCI changes a
  port's enable, its meter index, or the meter's rate: the configured limits
  in place of the OLT's. It does the job of the
  [examples/calix-axos-2iy3-rc.local](../examples/calix-axos-2iy3-rc.local)
  loop. With the rate-limiter patch the OLT's meters are 16 kbps, not 0, so
  a Calix line doesn't need it: both VLAN modes ran with it off.

```sh
odi set switch.enforce_storm_control true
odi config apply
```

**No static ARP entry on the router.** The router's ARP request for the
stick is a broadcast, which the trap (it matches br0's MAC) doesn't take;
RG hands it to the stack once the LAN port's broadcast meter lets it
through. With the rate-limiter patch that meter is 16 kbps, and the stick
answered ARP with no static entry in auto and pvid mode; the LAN port's
`dot1dTpPortInDiscards` no longer tracked its broadcasts.

A static entry matters only where `omci_app` runs with the stock rate
limiter, so the broadcast meter is 0 kbps and drops the router's ARP: a
yMod boot whose `odi init` log says the `omci rate limiter` or
`libomci_mib` patch is not mounted. Safe mode starts no `omci_app`, so the
OLT sets no meter there. On a MikroTik, with the
stick's management address and br0's MAC (the identity MAC, on `odi init`'s
`management trap:` line):

```
/ip arp add address=192.168.1.1 mac-address=02:AA:BB:CC:DD:01 interface=sfp1
```

Use the stick's own address, its own MAC, and your router's interface.

Still open: whether the trap's action 4 (trap to the protocol stack, the
default) or 2 (trap) is what gets the frames to Linux
([custom-firmware.md, Verify on a stick](custom-firmware.md#verify-on-a-stick)).
No RG ACL can trap ARP by its target address (it has no such field), and
trapping all ARP would keep the router's own ARP from the PON.

## Timing

After a stick power cycle, the WAN connection comes back in about 3 minutes:
boot, ranging, OMCI provisioning, then the watchdog's next pass. A warm reboot
of a MikroTik doesn't power-cycle its SFP cage, so the connection returns as
soon as the router is up.
