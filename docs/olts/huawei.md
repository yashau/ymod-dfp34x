# Huawei OLT

yMod on a 2IY3 in place of a Huawei ONT, in use with `vlan.mode = "pvid"` on an
OLT that carries several VLANs. Such OLTs were seen to check the serial, vendor
ID and device serial, not the software and hardware version strings. The
[2C3](../models/dfp-34x-2c3/README.md#status) is untested here. On a stick
that already worked with stock, the first boot imports all of this.

## Identity and OLT mode

From the ONT's label or its web UI (*System Information*). The model and
hardware version here are an EchoLife EG8245W5-6T's; serials are placeholders.

```toml
[identity]
gpon_sn = "HWTCxxxxxxxx"
hw_serial = "48575443xxxxxxxx"    # "HWTC" in hex + the same 8 hex digits
ploam_password = ""               # the ONT's, if it has one
onu_model = "EG8245W5-6T"         # optional
hw_version = "1C9D.A"             # optional

[omci]
olt_mode = "huawei"               # software version V1R007C00S001, OMCC version 0x86

[vlan]
mode = "pvid"                     # router untagged
vid = 100                         # the service VLAN (example)
```

`identity.vendor_id` follows from the serial; leave `identity.mac` and
`mac_key` on `auto`. Some ONTs, an EG8245W5-6T for one, report OMCC version
0x80 instead: `omci.omcc_version = 128`, which works too.

## VLAN

- `vlan.mode = "pvid"`, first: the router's WAN client runs untagged. Set
  `vlan.vid` to the service VLAN. `vid = 0` (take the OLT's VID) works only
  when the OLT gives the port a single VLAN; with several (internet, IPTV,
  voice, ...) it leaves the manual PVID off, so pin it. Only that VLAN
  reaches the router. `vid` is the PON-side VID; `odi show status`'s `pvid`
  and `vlan` lines show which VID is used and what the OLT expects
  ([odi-toml.md](../odi-toml.md#vlan)).
- `vlan.mode = "auto"`, second, and the only way to carry more than one
  VLAN: the OLT's rules as given, the router tags each VLAN it uses. The
  switch may strip the tag downstream, so that a WAN client on a VLAN
  interface never sees the replies.

## Apply

Set each key with `odi set <key> <value>`, then `odi config apply`: all of them
are used from the next boot. Then reboot. Router side: [mikrotik.md](../routers/mikrotik.md).
