# What differs between models

Sticks sold under similar names differ in hardware and firmware, so every fact
in a model's directory (`fw/models/<model>/`) and page (`docs/models/<model>/`)
is read from that stick's own dump. Two headers in `fw/odi/src` are the line
between what is shared and what a model brings: `datapath.h`, the forwarding
engine (`dp_rg*.c`: the 2IY3's `pf_rg`; `dp_rtk*.c`: the 2C3's `pf_rtk`), and
`board.h`, the rest of the hardware. `model.conf` names the file behind each:

| Shared | Per model |
|---|---|
| [the boot sequence](boot.md) | the forwarding engine's init, the laser chip's setup, the kernel modules |
| [the config](../odi-toml.md): keys, ranges, defaults, what is refused | how a setting is carried out |
| [the SerDes search](daemon.md), the modes, their names and writes | the EEPROM the host reads |
| [management on `br0`](management.md) | what lets it reach the CPU through the switch |
| [the VLAN modes](vlan.md) | the patched vendor binaries they need |
| [the image](image.md) | the files kept from stock, sizes, RAM |
| [the RTDRV calls](rtdrv.md) every kernel has | the engine's own calls, the proof that this kernel takes them all |

**One `odi.toml` is valid on every model.** The board and the datapath
decide how a setting is carried out, never whether it is valid, so a file
moves from one stick to another as it is. What one model's engine can't take
is refused on all of them: `management.vlan` on 4000..4002, 4005, 4009 and
4012..4017 is, for the 2IY3's RG. The code that checks values includes neither header;
`tools/test-models.sh` fails if it does.

The supported model is the [DFP-34X-2IY3](../models/dfp-34x-2iy3/README.md).

## The 2C3 against the 2IY3

What two sticks of one family can differ in, from the DFP-34X-2C3's stock
rootfs (`V1.0-220923`) and kernel (Linux 2.6.30.9 #141). The 2C3 is not
supported: `MODEL=dfp-34x-2c3` builds an image for it, untested on hardware.

The 2C3's `librtk.so` is the 2IY3's minus the 177 `rtk_rg_*` calls (no RG
engine on the 2C3, `pf_rtk.ko` instead of `pf_rg.ko`); the 1,005 common calls
have the same option numbers and buffer lengths, so `odi`'s RTDRV layer works
on both. `omci_app`'s options and both `omci_*.conf` files are identical. The
2C3's `configd` lacks most router keys and the loop-detection keys, and adds
`SNOOPING_ENABLED` and `RTK_IGMP_*` for its `igmpd`.

What differs:

1. The laser chip's setup. Both run `rtkbosa` at boot, which does what the chip
   it finds needs ([the 2IY3's](../models/dfp-34x-2iy3/stock-boot.md#the-laser-chip)).
   The 2C3's is older: it knows the RTL8290B, the GN25L95 and the UX3320, runs
   as `rtkbosa -c /var/config/rtl-3320-backup.bin` in rc32, after `omci_app`
   has started, and has no `rtkbosa.sh`. An image keeps stock's tools and runs
   them where that model's stock does (`board_laser_at`). The calibration
   files in `/var/config` are per stick: `odi` never writes or deletes them.
2. `pf_rtk.ko` instead of `pf_rg.ko`, no `/proc/rg` writes, no RG init,
   LAN interface or gateway service ports, and storm control without the
   `Init_rg_api` defaults
   ([its rules to the CPU](../models/dfp-34x-2c3/management.md)).
3. An `igmpd`, which yMod has no use for (IGMP snooping is dropped with IPTV,
   see [Decisions](coverage.md#decisions)).
4. Its feature plugin set differs (`bdp_00000100.so`, `rdp_00000004.so` added,
   `me_00001000.so` absent); two OMCI ME plugins (`mib_FHOnu.so`,
   `mib_OMCI_ME_ONU_PRI_KEY_INFO.so`) exist only on the 2IY3.
5. `/proc/lan_sds` has only `lan_sds_cfg` and `lan_sds_debug`: no EEPROM or
   `sfp_app` entries, so `odi show optics`' `vendor` and `part` lines and the
   `sfp_app` write are 2IY3-only until the 2C3's EEPROM path is known.
6. `startup`'s GPIO writes are the same two laser pins
   ([decision 17](decisions.md)).
7. About 4 MB more RAM (27.5 MB against 23.3 MB).
8. Its `diag` has `port get mac-force port 0`, whose Force, Speed, Duplex, Link,
   TX_FC, RX_FC and NWAY columns match the words of `odi probe`'s `macForce`
   blocks.
9. Four of the 2IY3's seven byte patches have a 2C3 counterpart. The faults the
   other three fix, and the pvid half of `libomci-mib`, are not in its files
   ([its patches](../models/dfp-34x-2c3/patches.md)).
10. Stock's `br0` has `eth0`, the 2IY3's `eth0.2`. yMod uses `eth0.2` on both
    ([why](../models/dfp-34x-2c3/management.md#br0s-port)).

### SerDes modes

Both sticks' `boa` write 1, 3, 4 and 7 to `/proc/lan_sds/lan_sds_cfg` and step
through them every 21 s without a host link. The values mean the same on both:
the 2C3 kernel's `LAN_SDS_MODE` code (0x8018089c) is
[the 2IY3's](../models/dfp-34x-2iy3/serdes.md#serdes-modes-lan_sds_mode)
(0x8018d7b8) instruction for instruction, linked addresses aside, and so is its
table of names (0x802b4f30).

| Value | odi name | What the 2C3 rootfs says of it |
|---|---|---|
| 0 | none | `configd` default (the hs override normally replaces it); turns the SerDes off |
| 1 | `1000base-x` | `boa`: "change to fiber mode", with the same register write |
| 2 | `sgmii-phy` | nothing |
| 3 | `sgmii-mac` | `boa`: "change to sgmii mode" |
| 4 | `hisgmii-phy` | `boa` cycles to it, printing "change to sgmii force mode" first, and shows no 2500 speed |
| 5 | `hisgmii-mac` | nothing |
| 6 | `2500base-x` | nothing |
| 7 | `sgmii-force` | `boa`: "change to sgmii force mode"; a 2C3 set to 1 was seen running 7 |

As on the 2IY3, 4, 5 and 6 are the 2.5G modes. No host link at 2.5G has been
tested on a 2C3.
