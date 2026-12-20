# Huawei OLT

Configuration for replacing a Huawei ONT on a network with a Huawei OLT: Huawei
OLT mode, bridge device type, and the ONT's details on the Settings page. No
boot hook or watchdog. Example values are from an EchoLife EG8245W5-6T on a
DFP-34X-2C3; a DFP-34X-2IY3 has also replaced an EchoLife HG8245Q2 and an
OptiXstar HG8245B7N on the same OLT type (see [dfp-34x-2iy3.md](dfp-34x-2iy3.md)).

Huawei OLTs here checked the serial, vendor ID and device serial; the software
and hardware version strings were not needed.

## 1. OLT mode

Not in the web UI; set it from the shell (SSH on the 2C3, telnet on a stock
2IY3):

```sh
flash set OMCI_OLT_MODE 1    # 1 = Huawei (0 = generic, 2 = ZTE, 3 = custom)
flash set DEVICE_TYPE 0      # bridge (see stock-firmware.md); the 2IY3 ships with 1
mib commit
```

`OMCI_FAKE_OK` isn't needed.

## 2. Settings page

Web UI → **Settings**, filled in from the Huawei ONT (label, or its web UI
*System Information*). The version and model strings below are the ones for an
EG8245W5-6T; serials are placeholders.

| Field | Value |
|-------|-------|
| GPON SN | `HWTCxxxxxxxx` |
| PLOAM password | the ONT's, or all zeros |
| Vendor ID | `HWTC` |
| Software version 1 / 2 | `V1R007C00S001` |
| OMCC version | `0x80` |
| Product class | `EG8245W5-6T` |
| HW version | `1C9D.A` |
| OUI | `00259e` |
| Device serial number | `48575443xxxxxxxx` (`HWTC` in hex + the same 8 hex digits) |

Leave **MAC** and **MACKEY** as shipped (see
[stock-firmware.md](stock-firmware.md#2-clone-the-ont-identity)). Apply both
sections, then reboot.

## 3. VLAN

**DFP-34X-2IY3:** use Manual → **PVID** with the service VLAN and run the WAN
client untagged on the router. Its transparent mode tags upstream but strips the
tag downstream, so a WAN client on a VLAN interface never sees the replies:

```sh
flash set VLAN_CFG_TYPE 1
flash set VLAN_MANU_MODE 1
flash set VLAN_MANU_TAG_VID 100
flash set VLAN_MANU_TAG_PRI 0
mib commit
```

**DFP-34X-2C3:** leave VLAN Settings in **transparent** mode (Manual → Transparent), and tag the
service VLAN on the router: a VLAN interface on the port facing the stick, with
your WAN client (PPPoE, DHCP, ...) on top.

Example with service VLAN **100** on a MikroTik:

```
/interface vlan add name=wan-vlan interface=sfp1 vlan-id=100
/interface pppoe-client add name=pppoe-out1 interface=wan-vlan user=<user> password=<password> add-default-route=yes disabled=no
```

The stick passes the VLAN 100 tag through unchanged, so the router side is the
same as with the original ONT.

## SFP host interface

DFP-34X-2C3 in a MikroTik hEX S `sfp1` cage: `LAN_SDS_MODE` as shipped (1, 1000BASE-X),
`sfp1` set to `auto-negotiation=no speed=1G-baseT-full`. See [mikrotik.md](mikrotik.md).

## yMod (2IY3)

**Untested on yMod**: no yMod stick has run on a Huawei OLT yet. What the
code supports:

```toml
[omci]
olt_mode = "huawei"               # Huawei's software and OMCC versions

[vlan]
mode = "pvid"                     # router untagged
vid = 100                         # the service VLAN (example)
```

The identity goes in `[identity]` as in [odi-toml.md](odi-toml.md#identity).
yMod is always a bridge (no `DEVICE_TYPE`). A stick set up on stock as above
imports all of it on yMod's first boot, PVID mode included.

- `vlan.mode = "pvid"`, first: it is what works on stock (the 2IY3's
  transparent mode strips the tag downstream, above). Set `vlan.vid` to the
  service VLAN. `vid = 0` (take the OLT's VID) works only when the OLT gives
  the port a single VLAN; with several (internet, IPTV, voice, ...) it
  leaves the manual PVID off, so pin it. Only that VLAN reaches the router.
  `vid` is the PON-side VID; `odi show status`'s `pvid` and `vlan` lines
  show which VID is used and what the OLT expects
  ([odi-toml.md](odi-toml.md#vlan)).
- `vlan.mode = "auto"`, second, and the only way to carry more than one
  VLAN: the OLT's rules as given, the router tags each VLAN it uses.
  Untested; it may hit the same downstream stripping as stock's
  transparent mode.

```sh
odi set vlan.mode pvid
odi set vlan.vid 100
odi config apply                  # [vlan] is used from the next boot
```

Then reboot.
