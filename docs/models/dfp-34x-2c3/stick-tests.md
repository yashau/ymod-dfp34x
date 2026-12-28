# Stick tests (2C3)

Besides [what any model needs](../../design/stick-tests.md), whose rules hold here too.
Its fibre tests are all open on this model. The host SerDes trial is [the
2IY3's](../dfp-34x-2iy3/stick-tests.md#host-serdes-modes-serdes-trial): the modes are the
same.

## Verify on a stick

| Assumption | Command |
|---|---|
| The switch holds odi's rules, before and after the PON comes up | `odi probe \| grep 'trap acl'`: each `there`. No `mgmtRule` fault in `odi show status` |
| The rules match real frames ([Not proven](management.md#not-proven)) | the flood and the L2 entry hide a rule that matches nothing, so management that works proves nothing. An OLT whose MAC filters drop the host's frames does, or `management.vlan` with ARP for its address |
| UNI lock, MAC filters and a MIB reset from the OLT are undone ([What the OLT can undo](management.md#what-the-olt-can-undo)) | `odi log` after O5 for what `odi daemon` put back; the ping through it |
| The CPU's frames stay off the PON | nothing from the stick's management address or MAC at the OLT side |
| The laser step runs as on stock, and which chip the stick has ([The laser step](README.md#the-laser-step)) | `odi log \| grep '\| rtkbosa'`. Seen for a GN25L95, without light. Then O5, and the same `odi show optics` as on stock |
| What a host reads as DDM ([DOM to the host](../../monitoring.md#dom-to-the-host)) | the router's optical readings, twice, next to `odi show optics` |
| VLAN `auto` and `pvid`, downstream untagged in `pvid` ([why no patch](patches.md#what-the-2c3-does-not-need)) | a PPPoE or DHCP session in each mode |
| Safe mode, and the trial guard going back | [Safe mode](../../design/stick-tests.md#safe-mode-and-backup), [Trial guard](../../design/stick-tests.md#trial-guard-and-watchdog) |

## `odi probe`

As in [Testing on a stick](../../design/stick-tests.md#testing-on-a-stick); there are no
`rg_*` blocks. To compare the L2 entry on stock: `diag l2-table get mac-ucast filter-id 0
mac-address <mac>`; asked with `vid 0` it is not found.

On yMod, once `odi init` is done:

| Line | Expected |
|---|---|
| `trap acl 2 <br0's MAC>`, `trap acl 9 ARP for <address>` | `there` |
| `acl template 0` | starts `0x2 0x3 0x4`, the DMAC. Otherwise rule 2 can match nothing |
| `acl template 6` | `0xa 0x3e 0x3f 0x40 0x41 0x42 0x43 0x9`, odi's |
| `acl selectors` | `0=raw12 1=raw40 2=raw38 3=raw16 4=raw44 5=raw42`, odi's |
| `flood ports` | `multicast=0x5`, without the CPU (bit 3). In `unicast` and `broadcast`, `0xd` has the CPU: [the switch's init ended early](management.md#what-the-kernel-leaves) |
| `l2 br0` | `port=3 flags=0x4`: the CPU, static |
| `lan port enabled` | 1 |
