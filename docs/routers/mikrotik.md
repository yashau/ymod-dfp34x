# MikroTik (RouterOS 7)

A router for a yMod stick. Tested on a hEX S (RB760iGS) and a
CCR1036, RouterOS 7.
Examples use `sfp1` for the stick, `10.0.2.1` as its management address, and
PPPoE as the example WAN service; adjust to your setup.

## SFP port

Leave the port on auto-negotiation, RouterOS's default. The stick links at 1G,
within some 10 s of its boot once it has kept the port's mode. If the port was
set otherwise:

```
/interface ethernet set sfp1 auto-negotiation=yes
```

| Port | Mode the stick finds | First search |
|---|---|---|
| hEX S, auto-negotiation | `1000base-x` (1) | some 10 s |
| CCR1036, auto-negotiation | `sgmii-force` (7) | over a minute |
| hEX S, `auto-negotiation=no speed=1G-baseT-full` | `sgmii-force` (7) | over a minute |

On the CCR1036 the port says `auto-negotiation: failed` with the link up at 1G:
mode 7 doesn't negotiate. Its status can stay `link-ok` while the stick
reboots, so watch the stick with ping. If the port doesn't reach the stick
after a reboot, disable and enable it; that doesn't cut the stick's power.

The stick's `host.sds_mode = "auto"` searches for the mode the port links with
and keeps it for the next boot. On a 1G port, `host.sds_try_2g5 = 0` skips the 2.5G try at boot
([odi-toml.md](../odi-toml.md#host)).

**Cold boot with the stick inserted.** If the hEX S boots with `sfp1` empty,
the port can stay at `no-link` afterwards whatever the settings. Power the
router off, insert the stick, power on. After that, warm reboots are fine, and a
warm `/system reboot` doesn't power-cycle the SFP, so the stick stays registered.

`/interface ethernet monitor sfp1 once` shows `sfp-module-present`,
`sfp-rx-loss` (fibre light) and `status`. Module present with no rx-loss but
`no-link` means the host interface isn't agreeing (mode or port settings).

## Stick management

Give the router an address in the stick's subnet on the same port, and
masquerade so other LAN hosts can reach the stick (SSH, SNMP, `/metrics`):

```
/ip address add address=10.0.2.2/24 interface=sfp1
/ip firewall nat add chain=srcnat action=masquerade dst-address=10.0.2.0/24 out-interface=sfp1 comment=stick-mgmt place-before=0
```

The stick has no default route unless `management.gateway` is set
([odi-toml.md](../odi-toml.md#management)), so without the NAT rule only the
router itself can reach it.

The stick then sees every LAN host as the router's address, so
`snmp.allowed_sources` and `metrics.allowed_sources` can't tell them apart:
limit who reaches the stick in the router's firewall.

If the stick's port is in the `WAN` interface list, the default firewall drops
what the stick itself starts: DNS and NTP to the router, traps and syslog to a
LAN host. Accept it above the drop rules (the examples' addresses; `10.0.3.10`
is the monitoring host):

```
/ip firewall filter add chain=input action=accept protocol=udp dst-port=53,123 src-address=10.0.2.1 in-interface=sfp1 place-before=0
/ip firewall filter add chain=forward action=accept protocol=udp dst-port=162,514 src-address=10.0.2.1 dst-address=10.0.3.10 in-interface=sfp1 place-before=0
```

If the router balances or policy-routes LAN traffic with mangle rules, exclude
the stick's subnet from them (an address list your rules skip), or replies from
the stick can be routed out a WAN.

With two sticks, give each its own subnet on its own port. A stick on the
default `192.168.1.1` needs a temporary `192.168.1.2/24` on its port while you
change `management.address`:

```sh
odi set management.address 10.0.2.1/24
odi config apply --confirm 5m     # then log in on the new address:
odi config confirm
odi config save
```

## WAN

Run the WAN service your ISP uses on the port facing the stick: directly on
`sfp1` with `vlan.mode = "pvid"`, or on a VLAN interface with `vlan.mode =
"auto"`, where the router tags. `odi show status`'s `vlan` line names the VLAN
the OLT expects.

Example with PPPoE, untagged:

```
/interface pppoe-client add name=pppoe-out1 interface=sfp1 user=<user> password=<password> add-default-route=yes disabled=no
```

Example with PPPoE, tagged:

```
/interface vlan add name=wan-vlan interface=sfp1 vlan-id=<service-vlan>
/interface pppoe-client add name=pppoe-out1 interface=wan-vlan user=<user> password=<password> add-default-route=yes disabled=no
```

For DHCP, use `/ip dhcp-client add interface=<sfp1 or wan-vlan>` instead.
Masquerade out of the WAN interface as usual.

**Planned reboots.** Log PPPoE off first. Otherwise the ISP can hold the old
session until it times out, and hang up every new login for some 3 minutes:

```
/interface pppoe-client disable pppoe-out1
# reboot the stick, wait until it answers ping
/interface pppoe-client enable pppoe-out1
```

`/interface pppoe-client scan <interface>` lists the access concentrators that
answer on an interface, a quick check of which VLAN the service is on.
`/tool sniffer quick interface=sfp1` shows whether replies come back tagged or
untagged.

## Using a media converter instead

With the stick in a media converter connected to an Ethernet port, the router
port stays on auto-negotiation and the stick on `host.sds_mode = "auto"`. Move
the management address, NAT rule and WAN client to that port.

## Upgrading RouterOS without internet

On a 16 MB device the root folder is a RAM disk, so a package uploaded there is
installed on the next reboot:

```
# on a PC with internet
curl -O https://download.mikrotik.com/routeros/<version>/routeros-<version>-mmips.npk
scp routeros-<version>-mmips.npk admin@<router>:/
# on the router
/system reboot
/system routerboard upgrade
/system reboot
```
