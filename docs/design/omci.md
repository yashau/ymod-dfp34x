# OMCI settings and hazards

## The vendor mib store: bypassed

`configd` + `libmib` is the only way into `lastgood*.xml`, and every `libmib`
user needs `configd` resident (`startup` exits with "configd not started"). The
new firmware keeps none of them, because the kept binaries don't need it:

- `omci_app`, `omcicli`, `librtk.so`, the OMCI plugins and kernel modules don't
  link `libmib`.
- `omci_app` gets identity, PLOAM, LOID, device type and VLAN on its command
  line.
- It reads the rest by running `flash get <KEY>` (found via init's `PATH`):
  `MAC_KEY`, `ELAN_MAC_ADDR`, `PORT_REMAPPING`, `OMCI_WAN_QOS_QUEUE_NUM`,
  `OMCI_FAKE_OK`, and at every MIB reset `HW_HWVER`, `PON_VENDOR_ID`,
  `OMCI_TM_OPT`, `OMCC_VER`, `GPON_ONU_MODEL`, `OMCI_VENDOR_PRODUCT_CODE`,
  `OMCI_SW_VER1`, `OMCI_SW_VER2`. The `mib_hsq_default.so` plugin also reads
  `GPON_SN`, `HW_SERIAL_NO` and `HW_CWMP_MANUFACTURER`, and can run
  `flash set` and `flash default cs|hs`. `omci_app` runs `flash set <KEY> <n>`.

So `/etc/scripts/flash` (and `/bin/flash`, since `omci_app` finds it through
`PATH`) becomes a link to `odi`. It answers `get` from the config this boot
runs (the applied config with the reboot keys `odi init` booted with) in
the exact `KEY=value` form the vendor script prints, answers a key it has no
value for with the vendor's failure line (`[ERR] entry(KEY) get failed`, exit
0, no `=`: `omci_app` takes the text after the first `=` up to the newline,
so no `=` reads as a failure), keeps `set` in RAM (`/var/run/odi/flash-set`,
logged to the kernel log; later `get`s return it until reboot), and refuses
`default`. Nothing writes to flash behind `odi`'s back, and nothing stays
resident for it.

| `flash get` key | Answer | Source |
|---|---|---|
| `GPON_SN` | `identity.gpon_sn` | fails while unset |
| `PON_VENDOR_ID` | `identity.vendor_id`, else the serial's first 4 characters; fails unless 4 characters | configd: `RTKG` |
| `HW_SERIAL_NO` | `identity.hw_serial` | |
| `GPON_ONU_MODEL` | `identity.onu_model` (default `IGD`) | configd default |
| `HW_HWVER` | `identity.hw_version` (default `RTL960x`) | configd default |
| `OMCI_VENDOR_PRODUCT_CODE` | `identity.vendor_product_code` (default 15) | configd default |
| `ELAN_MAC_ADDR` | `identity.mac` as 12 hex digits; `auto`: the stock XML's value when it has a `MAC_KEY` too, else `00e04c867001` | the SDK placeholder, which is also `omci_app`'s built-in default: `mac_check` accepts it without a key |
| `MAC_KEY` | `identity.mac_key`; `auto`: the stock XML's key when the XML has the MAC too, else empty | a MAC without its key makes `omci_app` exit |
| `OMCI_TM_OPT` | `omci.tm_option` (2) | `OMCI_TM_OPT_DEF` is 2 for every OLT mode |
| `OMCC_VER`, `OMCI_SW_VER1/2` | `omci.olt_mode` table below | libmib `checkOMCImib` |
| `PORT_REMAPPING` | `omci.port_remapping` (default `00,01,00,00`) | configd's 4-byte default; `omci_app` splits on `,` and `strtoul`s each |
| `OMCI_WAN_QOS_QUEUE_NUM`, `OMCI_FAKE_OK` | `omci.wan_qos_queues`, `omci.fake_ok` (default 1 each) | configd defaults |
| `HW_CWMP_MANUFACTURER` | `identity.manufacturer` (default `Realtek`) | configd default (hsq plugin only) |

`omci.olt_mode`, from libmib `checkOMCImib()` (`OMCI_SW_VER_DEF`,
`OMCC_VER_DEF`; the mode names are the web UI's: Default, Huawei OLT,
ZTE OLT, Customized). This is all the mode changes, in stock and in `odi`
([What the OLT mode changes](#what-omciolt_mode-changes)):

| Mode | `OMCI_SW_VER1`, `OMCI_SW_VER2` | `OMCC_VER` |
|---|---|---|
| `generic` (0) | U-Boot `sw_version0`, `sw_version1`; a `0` or unset one is the model's stock version (`V1.1.4-250620` on the 2IY3, `V1.0-220923` on the 2C3: what `chk_swver.sh` fills in), never `0` and never odi's version ([decision 30](decisions.md)) | 0x80 |
| `huawei` (1) | `V1R007C00S001` both | 0x86 |
| `zte` (2) | `V1.7.1` both | 0xa0 |
| `custom` (3) | `V1.7.1` both (stock's web UI edits them, but every boot rewrites them) | 0x80 |

A non-empty `omci.sw_version` item or a non-zero `omci.omcc_version` overrides
the table in any mode.

`odi import` reads `lastgood_hs.xml` and `lastgood.xml` and maps what a stick
moving from stock needs to keep. `odi init` does it once on the first boot with
no `odi.toml` (straight into `odi.toml`); by hand it goes to the pending config,
for review with `odi config diff`. The XML files stay where they are, so the
stock bank still boots with its own settings.

| Stock value | Config key | Rule |
|---|---|---|
| `GPON_SN`, `PON_VENDOR_ID`, `HW_SERIAL_NO`, `GPON_ONU_MODEL`, `HW_HWVER` | `identity.*` | as is |
| `GPON_PLOAM_PASSWD` | `identity.ploam_password` | hex in both of boa's formats (ASCII is stored `%02x` × 10); imported as the 10 bytes `omci_app` makes of it, in 20 hex digits (a shorter value zero-padded). A value `omci_app` would misread (not hex, more than 23 characters) is reported and not imported |
| `LOID`, `LOID_PASSWD`, `LOID_OLD`, `LOID_PASSWD_OLD` | `identity.loid`, `loid_password` | `runomci.sh`: the `_OLD` pair wins when it differs |
| `ELAN_MAC_ADDR`, `MAC_KEY` | `identity.mac`, `mac_key` | only as a pair (a MAC without its key stays `auto`) |
| `OMCI_OLT_MODE` | `omci.olt_mode` | 0–3; `OMCC_VER` in every mode, as stock's boot keeps it; `OMCI_SW_VER1/2` in none, as stock's boot rewrites them from the mode (`omci.sw_version` stays `""`, from `olt_mode`) |
| `OMCI_VENDOR_PRODUCT_CODE`, `OMCI_TM_OPT`, `OMCI_CUSTOM_*`, `OMCI_VEIP_SLOT_ID` | `identity.vendor_product_code`, `omci.*` | as is |
| `OMCI_LOGFILE`, `OMCI_LOGFILE_MASK`, `OMCI_DBGLVL` | `omci.log`, `log_mask`, `debug` | `runomci.sh`'s names |
| `VLAN_CFG_TYPE` 1 with `VLAN_MANU_MODE` 1 | `vlan.mode` `pvid` + `vid`, `priority` | other manual modes are reported and stay `auto` |
| `LAN_SDS_MODE` | `host.sds_mode` | `auto` for 0..7 (stock `boa` searches whatever it holds; the 2IY3 holds 0); another value is reported |
| `LAN_IP_ADDR`, `LAN_SUBNET` | `management.address` | CIDR; a non-contiguous mask is reported |

Only values directly in `MIB_TABLE` and `HW_MIB_TABLE` count (chain tables
reuse names); entities are decoded; a file that isn't the plain XML (an
encrypted `lastgood`) is refused. Anything that doesn't map is reported with
secrets masked and left at the default.

What bypassing loses, and how it's covered:

| Stock behaviour lost | Covered by |
|---|---|
| `checkomci`'s `OMCI_OLT_MODE` → `OMCI_SW_VER1/2` table | `odi` renders the same table (`omci.olt_mode`), overridable per key ([What the OLT mode changes](#what-omciolt_mode-changes)) |
| `Init_rg_api`: RG init params (2IY3) | `odi init` sets stock's factory values ([RG init](../models/dfp-34x-2iy3/management.md#rg-init-and-the-lan-interface)) |
| `Init_rg_api`: storm control (last shared meter at 1000 pps, packet mode, unknown unicast, unknown multicast and broadcast on ports 0–2) | `switch.storm_control` |
| `Init_RG_ELan`: RG LAN interface (2IY3) | `odi init`, one interface per management address ([RG init](../models/dfp-34x-2iy3/management.md#rg-init-and-the-lan-interface)) |
| `startup`'s gateway service ports (53, 123, 5060, 67; 2IY3) | `odi init`: 53 and 123, the two `odi` uses |
| `startup`'s bridge, port mapping, `/proc` writes | `odi init` ([boot.md](boot.md#new-boot-sequence)) |
| `pondetect`'s CDR reset | `odi` daemon |
| Fiber Reset (replug 5–6 times → factory defaults) | gone, deliberately |

### What `omci.olt_mode` changes

Only the software versions and the OMCC version the ONU reports. Stock
never gives the mode to the OMCI stack; `odi` does what stock does with it.
Addresses are in the stock 2IY3 `V1.1.4-250620` files: `libmib.so`'s
as loaded at 0, `boa`'s at its link address, `omci_app`'s and `bin/mib`'s
as file offsets.

- **Nothing in the OMCI stack reads it** (verified). `runomci.sh` gives
  `omci_app` no mode argument (its command line is [in
  stock-boot.md](../models/dfp-34x-2iy3/stock-boot.md#how-the-stock-firmware-boots)).
  No file of `omci_app`, `libomci_{gos,fal,mib,api}.so`, `libpr.so`, `lib/omci/`, `lib/features/`
  or `lib/modules/` holds the string `OMCI_OLT_MODE` (none links
  `libmib`). A scan of every stock ELF for its MIB id as `mib_get`'s or
  `mib_set`'s first argument (`li a0, 286`; id 286 from the key table in
  `bin/mib`, 0xcae8) finds it in `libmib.so` and `boa`, and otherwise only
  in files that don't link `libmib` (`librtk.so`, `radvd`,
  `europa_drv.ko`). `omci_app` takes its settings through
  `flash get %s` (0x1bf0f); the version keys it names are `OMCC_VER`,
  `OMCI_SW_VER1` and `OMCI_SW_VER2` (0x1d07c, 0x1d0b4, 0x1d0c4).
- **`checkOMCImib(mode)`** (`libmib` 0x3ce70) is the one reader that
  acts on it. It writes MIB ids 287..290, `OMCI_SW_VER1`, `OMCI_SW_VER2`,
  `OMCC_VER` and `OMCI_TM_OPT`, from `OMCI_SW_VER_DEF` (0x5aa60:
  `V1.7.1`, `V1R007C00S001`, `V1.7.1`, `V1.7.1`), `OMCC_VER_DEF`
  (0x47260: 0x80, 0x86, 0xa0, 0x80) and `OMCI_TM_OPT_DEF` (0x47264: 2 in
  all four), indexed by the mode; mode 0 takes the two versions from
  `nv getenv sw_version0/1` (0x47100, 0x47154) instead (verified, the
  tables through the GOT entries the function loads).
- **At boot only the versions are rewritten** (verified). `checkomci`
  calls `checkOMCI_startup` (0x3d214), which calls `checkOMCImib(-1)`:
  the stored mode, and a return right after the two version writes
  (0x3d090 for mode 0, 0x3d15c for 1–3). `OMCC_VER` and `OMCI_TM_OPT`
  are written only when `boa`'s GPON form changes the mode
  (`formgponConf` calls `checkOMCImib(new)` at 0x41c4ec and stores the
  mode with `mib_set(286)` at 0x41c504 when it changed). Their defaults
  are the table's mode-0 values, `128` and `2` (`bin/mib` key table).
- **The rest only shows it**: `boa`'s `fmOmciInfo_checkWrite` (0x419fd8;
  the page makes the version fields read-only in mode 0) and `showOMCI_OLT_mode`
  (0x41a1b4); `configd`, `xmlconfig`, `mib` and `led` carry it in their
  copies of the key table.

`odi` answers `flash get OMCI_SW_VER1/2` and `OMCC_VER` from the same
tables (`fw/odi/src/omci.c` `omci_versions`), with `OMCI_TM_OPT` from
`omci.tm_option` (2, what every mode writes), and builds `omci_app`'s
arguments the same way in every mode. So no stock behaviour is lost. Stock
keeps a stored `OMCC_VER` in every mode (the boot path above), so `odi
import` takes it in every mode into `omci.omcc_version`: a hand-set value
(`flash set`; the web UI field is read-only in mode 0) carries over. The
versions are the other way round: stock's boot rewrites `OMCI_SW_VER1/2`
in every mode (U-Boot's in mode 0, the mode's table in 1–3), so a stored
value never reaches the wire, and `odi import` takes neither:
`omci.sw_version` stays `""` and `odi` reports what stock would. What an
OLT does differently with each version is on the OLT's side: only a trial
of each version against it shows that.

## OMCI hazards

`omci_app` can change things outside its own process when the OLT asks:

- **Software download**: it writes the image to `/tmp/img.tar` and runs
  `/etc/scripts/fwu_starter.sh`, which runs the `fwu.sh` inside it. The new
  image ships a `fwu_starter.sh` that logs and fails, so the OLT always sees a
  failed download. There is no setting to allow it ([decision 1](decisions.md)).
- **Activate / commit image**: it runs `/bin/nv setenv` on `sw_active`,
  `sw_commit`, `sw_tryactive` and reboots. An OLT commit would make the stock
  bank permanent. The real `nv` moves to `/bin/nv.real`; `/bin/nv` is `odi`,
  which passes everything else through and always refuses those writes (the
  OLT's activate and commit fail). Only `odi system firmware install` changes
  banks, and it calls `nv.real` itself.
- **MIB reset to defaults**: the 2IY3's hsq plugin runs `flash default cs|hs`; the shim
  refuses it.
- **UNI set to bridged**: the PPTP UNI handler runs `brctl delif br0
  eth0.2`, which cuts management on the 2IY3; `odi daemon` adds the port back
  within a second ([br0's port](management.md#br0s-port)). On the 2C3 that port isn't
  in `br0`.
- **UNI locked**: on the 2C3 the LAN port's link goes down, and with it management;
  `odi daemon` puts the port on again within 10 s
  ([what the OLT can undo](../models/dfp-34x-2c3/management.md#what-the-olt-can-undo)). The
  2IY3's `pf_rg` ignores the lock.
- **Reboot**: `omci_app` reboots on the OLT's request and writes
  `/proc/load_reboot`. That's legitimate and stays.
- **Synchronize time**: stock sets the system clock from the OLT's time,
  read as UTC; the image's copy never does ([2IY3](../models/dfp-34x-2iy3/patches.md),
  [2C3](../models/dfp-34x-2c3/patches.md#the-olts-time)).
- **Remote command (ONU Remote Debug, ME 158)**: stock `mib_OnuRemoteDbg.so`
  ran the command the OLT sets as root through a shell. The image's copy makes
  that a no-op: the ME stays present and answers the OLT, but runs nothing
  ([2IY3](../models/dfp-34x-2iy3/patches.md#olt-shell-hardening),
  [2C3](../models/dfp-34x-2c3/patches.md#olt-shell-hardening)).
- **Flash write (HSQ Default ME, 2IY3)**: stock `mib_hsq_default.so` ran `flash set`
  as root with OLT-supplied identity strings, letting the OLT write the stick's
  flash. The image's copy drops those shell-outs and keeps the plugin's
  `flash get` identity reads
  ([OLT shell hardening](../models/dfp-34x-2iy3/patches.md#olt-shell-hardening)).
