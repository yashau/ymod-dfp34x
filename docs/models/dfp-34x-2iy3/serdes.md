# Host SerDes and SFP emulation (2IY3)

## SerDes modes (`LAN_SDS_MODE`)

Stock `boa` writes 1, 3, 4 and 7 to `/proc/lan_sds/lan_sds_cfg`. The table is
the kernel's (`V1.1.4-250620`): the name table at `0x806b50f0` and the setter
at `0x8018d7b8`. `librtk.so` has no enum for these values. They mean
the same on the 2C3 ([what differs](../../design/models.md#serdes-modes)).

| Value | odi name | Kernel name | SerDes mode field | MAC | `boa` |
|---|---|---|---|---|---|
| 0 | none | GE/FE PHY | 31: off, by Realtek's convention, so no SFP host links | not touched | stock's boot value |
| 1 | `1000base-x` | Fiber 1G | 4 | not touched | "change to fiber mode", then register `0x021808 = 0x70e0`, which the kernel doesn't write |
| 2 | `sgmii-phy` | SGMII PHY | 2, as the PHY side | not touched | never used |
| 3 | `sgmii-mac` | SGMII MAC | 2 | not touched | "change to sgmii mode"; the stock default |
| 4 | `hisgmii-phy` | HiSGMII PHY | 18, as the PHY side | forced 2500 full | status page **2500 Mbps**; web strings "2.5G(SFP interface force 2500Full)" |
| 5 | `hisgmii-mac` | HiSGMII MAC | 18 | forced 2500 full | never used |
| 6 | `2500base-x` | 2500BaseX | 22 | forced 2500 full | never used |
| 7 | `sgmii-force` | SGMII Force | 2 | forced 1000 full | "change to sgmii force mode"; status page "1000Mbps(10G->1G)", for SFP+ host ports |

4 to 7 also write `0x021808 = 0x71e0`. No mode undoes the MAC force, the 2.5G
line rate or `0x021808` of the one before it; only 7 (forced 1000) clears the
line rate. In a forced mode the port reads up without a host, so only the
SerDes status register `0x021a78` and received frames tell. 2.5G is untested
on real hardware: whether that register reads `0x111` there too, and whether
4 or 6 suits a given host, is unknown.

The kernel's 1 and 3 do not undo what 4, 6 and 7 set, so the search does
after writing them: port 0's MAC force (`rtk_port_macForceAbilityState_set` 0),
the 2.5G line rate (`0x2d8b8` bit 19) and `0x021808` (`0x70e0`, what `boa`
writes with 1; stock's 3 follows its 1, so it runs with that too).

Stock `boa` also **auto-detects** the host interface: every 21 s without a host
link it steps through 1, 3, 4 and 7 (writing register `0x021808 = 0x70e0` with
1), and flaps port 0 when the port says up but the SerDes does not. That is why
a stock stick set to another value drifts away from it when the host doesn't
link. Stock settles on 1 with a host that auto-negotiates and on 7 with one
that doesn't. The new firmware drops `boa`; `host.sds_mode = "auto"`, the
default, is `odi`'s own search ([daemon.md](../../design/daemon.md)), which
adds 2500BASE-X, remembers the mode and asks for frames in the forced modes.

A 2.5G host can send more than the ~1.24 Gbit/s GPON upstream, so shape its
upstream on the host. Stock changes neither port bandwidth nor flow control
when it changes mode, and keeps `OMCI_TM_OPT` (already `omci.tm_option`), so no
mode-specific key is proposed for them. The test procedure is in
[stick-tests.md](stick-tests.md#host-serdes-modes-serdes-trial).

## The host port force registers

The `librtk.so` carries its own copy of the RTL9602C DAL and register table
(`rtk_rtl9602c_reg_list`, e7ea0, 24 bytes a register; the field lists are named
symbols). `dal_rtl9602c_port_macForceAbility_get` (473bc) reads register 186 of
it, at offset 0x180 with ports 0–3 a word apart and fields
`FORCE_P_ABLTY_RTL9602C_FIELDS`; `macForceAbilityState_get` (483b8) reads
register 193, at 0x1b4, fields `ABLTY_FORCE_MODE_RTL9602C_FIELDS`, and reports
enabled when the word isn't 0 (the set writes 0xfff or 0). The 2C3's library
has the same two entries. `diag register get <offset>` reads the same word
(`ioal_mem32_read`) and prints `Register 0x180 : 0x00000016`.

| Bits of 0x180 + 4 × port | Field (`rtk_port_macAbility_t` word) |
|---|---|
| 1:0 | speed (0 = 10, 1 = 100, 2 = 1000) |
| 2 | duplex |
| 3 | fiber 1G |
| 4 | link |
| 5 | RX pause |
| 6 | TX pause |
| 7 | N-way |
| 8 | master |
| 9 | N-way fault |
| 10, 11 | LPI 100, LPI 1000 |

On port 0, a speed of 2 reads as 5 (2.5G) when bit 19 of register 0x2d8b8
(`LINE_RATE_2500M`) is set.

The state get reads the whole word, so any force bit makes it 1, also the one
`rtk_port_adminEnable_set` uses: disabling a port clears bit 4 (link) of 0x180
and sets bit 4 of 0x1b4, enabling clears that bit again
(`dal_rtl9602c_port_adminEnable_set`, librtk 46df4: fields 505 and 533). A
port odi daemon has taken down reads as forced. Off and on therefore turn a
forced port's `0x16`, `0xfff` into `0x06`, `0xfef`: no link, though the state
still reads as forced. Setting the ability and the state again restores both
registers, without a SerDes write.

Port 0's force comes from the host SerDes driver: the 2IY3 kernel's
`LAN_SDS_MODE` setter (`0x8018d7b8`) ends modes 4 to 6 with a forced 2500
full, 7 with a forced 1000 full, link up, and `0x1b4` = `0xfff`; 0 to 3 leave
both registers and `LINE_RATE_2500M` as they were. Nothing else in the kernel
forces port 0, so after 1 to 3 the state is 0, which `macForceAbilityState_set`
writes back. The DAL's own port init
(`dal_rtl9602c_port_init`, 49750) forces only the CPU port (0xfff) and clears
the link force on the others. So `host.*` `auto` means the state the running
mode set (`/var/run/odi/host-force`), not "not forced".

## SFP emulation

The kernel shows the host an SFP EEPROM of its own, with vendor and part number
(a 2IY3 calls itself `DFP-34X-2C2` there), and live diagnostics ([DOM to the
host](../../monitoring.md#dom-to-the-host)). `odi init` writes 1 to
`/proc/lan_sds/sfp_app`, as stock `runlansds.sh` does, after the laser chip's setup
and the kernel modules.

**Diagnostics.** The kernel keeps them fresh: the stock image runs no userland
program that writes them. `sfpapp` (4 KB) only registers a packet redirect for
the host's in-band LOID set, `flash default cs` and LOID auth status query (its
strings are the `flash set LOID`, `omcicli set loid`, `omcicli get loidauth`
and `flash default` commands and nothing about DDM); the only scripted access
to `/proc/lan_sds` is `runlansds.sh` writing `lan_sds_cfg` and `sfp_app`;
`europa_drv.ko`, the one module with "Update DDMI A2" code, is loaded for an
RTL8290B laser chip only. What is left is the `sfp_main` kernel thread (SFP DDM
emulation), which runs without any of them. So the daemon writes nothing for
the host. `odi init` still writes `sfp_app` 1, as stock does: it starts that
thread, and 0 stops it (kernel 8018d68c). The check is in
[stick-tests.md](../../design/stick-tests.md#snmp-traps-and-the-host-link-drop).

**User app 5.** The kernel then redirects host commands to user app 5, which is
`sfpapp` (libpr `ptk_redirect_userApp_reg(sock, 5, 1600)` on a NETLINK protocol
2 socket), and with no one registered says `send to user app (5) fail (-1)`
every 1.2 s. The command is the payload's first byte (libpr's receive strips
only the 16-byte netlink header): 1 sets the LOID and its password from the
next 24 and 12 bytes (`flash set LOID`, `flash set LOID_PASSWD`, `omcicli set
loid`); 2 runs `flash default cs`; 3 asks the LOID auth status, which `sfpapp`
answers with one byte to user app 7 (`ptk_redirect_userApp_sendPkt(sock, 7, 0,
1, &status)`): the first digit `omcicli get loidauth` prints, the ONT-G
credentials status the OLT set. `odi daemon` registers as app 5 the same way
and drops all three: the LOID is `identity.loid`, a reset is `odi`'s own, and
`odi` holds no LOID auth status, so a host that asks gets no answer. `odi show
status`'s `sfp app` line counts them and shows the last command byte.

## Open

| What | Read on a stick |
|---|---|
| What register `0x021808 = 0x70e0` does with 1000BASE-X | `diag register get 0x021808` in modes 1 and 3 on the stock bank |
