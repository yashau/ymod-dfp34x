# Management: br0

The stick's own addresses are on `br0`, whose one port is the LAN port as the
CPU sees it ([boot step 9](boot.md#new-boot-sequence)), the device stock has
there: `eth0.2` on the 2IY3 and below, [`eth0`](../models/dfp-34x-2c3/management.md#br0s-port)
on the 2C3 (`MODEL_LAN_DEV` in `model.conf`), where the `delif` below finds nothing to
take. How frames for them get from
the switch to the CPU is the model's
([2IY3](../models/dfp-34x-2iy3/management.md),
[2C3](../models/dfp-34x-2c3/management.md)).

## br0's port

On the 2IY3 OMCI can take br0's one port away in bridge mode; `odi daemon` puts it back
(not in stock). Nothing else is needed for management there: on the 2IY3 RG
keeps br0's MAC known and hands ARP for the stick to the stack ([What RG does
for
management](../models/dfp-34x-2iy3/management.md#rg-init-and-the-lan-interface)).

**eth0.2 in br0.** br0's one port, which OMCI takes away. Stock
`omci_app`'s PPTP Ethernet UNI handler (`lib/omci/mib_EthUni.so`,
`EthUniDrvCfg` 3ac4 and `pptp_eth_uni_set_briIpInd` 3540) acts on the
UNI's *Bridged or IP ind* attribute. The ONU creates the ME with 2
("depends on the parent", which the handler ignores). When the OLT
*sets* it to a new value, the handler runs:
- **0 (bridged):** `brctl delif br0 eth0.<n+2>`, n being the ME's
  physical port ID, so `eth0.2` here;
- **1 (IP router):** `brctl addif br0 eth0.<n+2>`;
- **either way:** `echo <mask> > /proc/rg/hybrid_pptp_portmask`. The
  mask starts as 1 << the PON port (2). A bridged UNI's switch port is
  set in it and an IP-router one cleared, so a bridged LAN port 0 gives
  5.

It does nothing when the UNI-G says the UNI is not OMCI-managed.

An OLT that sets the UNI to bridged a few seconds after O5 leaves br0
with no port. The stack still receives on eth0.2, but its replies go
out of br0 and are lost, and nothing in stock puts the port back.

**`odi daemon` checks every pass (1 s)** that
`/sys/class/net/br0/brif/eth0.2` exists. When it doesn't:
- it puts br0's MAC back on eth0.2 if it differs (see [RG init and the
  LAN interface](../models/dfp-34x-2iy3/management.md#rg-init-and-the-lan-interface): br0 gets unicast only
  to its ports' MACs);
- it adds eth0.2 back with `SIOCBRADDIF` (the same call as `odi init`,
  with br0's MAC again);
- it checks that eth0.2 is promiscuous again, as `br_add_if` makes it.

**What it logs:**
- each re-add: `odi daemon: uptime 160.42 s: eth0.2 had left br0 (OMCI
  set the UNI to bridged?); added it back (1 since boot): eth0.2
  brport=yes promisc=yes`, counted in `/var/run/odi/br0-readds`. The
  fields after the colon are the ones the debug image's 1 s lines use
  (`br0 ports=1 eth0.2 brport=yes promisc=yes`), read again after the
  add;
- a failed add: at the 1st, 2nd, 4th... failure in a row.

**The cost:** management is cut from the `delif` to the next pass, at
most about a second. Forward delay is 0 and STP is off, so the port
forwards again at once. br0's forwarding database relearns the router's
MAC from its next frame, and ARP entries are not touched.

**Why odi leaves the hybrid mask alone.** On the 2IY3 there is no
`/proc/rg/hybrid_pptp_portmask`: the shell's `echo` fails, and
`mib_EthUni.so` ignores `system()`'s result (0x36e8), so stock's write
goes nowhere. `odi probe` says so (`pin hybrid_pptp_portmask: absent`;
`unreadable (...)` for any other error, the value where a kernel has
the entry). No other name for it exists: `pf_rg.ko` creates no `/proc` entry, and the
kernel's 132 `/proc/rg` entries (tables at 806b6080 and 806b9590) hold
nothing like it. Nor would the mask matter to br0: br0 has no other
port, so the software bridge cannot forward anything from eth0.2 to the
PON; the service path is the switch's and OMCI's, not br0's.

**Why not stop the `delif` at its source.** `omci_app` calls `system()`
on `brctl`, so a shim on its `PATH` could refuse `delif br0 eth0.2`, as
the `nv` shim refuses bank writes ([OMCI hazards](omci.md#omci-hazards)). That
would avoid the second's gap, but:
- it only covers this one caller, while the daemon's check catches
  eth0.2 leaving br0 for any reason;
- the gap happens once per provisioning (a set that changes the value),
  not repeatedly.

So the daemon's re-add is the fix, and a shim waits for a stick showing
the gap matters.

**`odi show status`** has a line for it (`br0 port    eth0.2 ok`, with
`(re-added <n> times)` once the daemon has put it back, `missing` while
it is out), and the end of `odi probe` reads it back (`pin br0 port
eth0.2: ok (brport=yes promisc=yes flags=0x1103, re-added 0 times)` and
`pin hybrid_pptp_portmask: absent`, which the debug image's state dumps
leave to its 1 s `br0 ports=N eth0.2 brport=... promisc=...` lines),
with each port's VLAN ingress and ACL state (`port lan accept=0
igr-filter=1 acl=1`) and the switch ACL entries in use, all RG's (`acl 94
template=0 ports=0x4 ...`, `acl entries in use: 6 of 96 read`): the last
line says how big the table is.
