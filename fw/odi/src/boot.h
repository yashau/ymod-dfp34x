/* `odi init` and `odi daemon`: what the image's init runs.
 *
 * The image's /etc/init.d/rcS does the base system first (mount proc,
 * sysfs, ramfs on /var, tmpfs on /dev, mdev -s, devpts if the kernel
 * has it, the /var directories, lo up): one busybox command each,
 * nothing config-dependent.
 * Then it runs `odi init` once, and inittab respawns `odi daemon` and
 * `odi sshd`. See docs/ymod-boot.md, "odi init and odi daemon". */
#ifndef ODI_BOOT_H
#define ODI_BOOT_H

#include <stdio.h>

#include "hw.h"

struct cfg;
struct cstate;
struct gstate;

#ifndef ODI_MODDIR
#define ODI_MODDIR "/lib/modules"
#endif
#ifndef ODI_DROPBEAR
#define ODI_DROPBEAR "/bin/dropbear"
#endif
#ifndef ODI_DROPBEARKEY
#define ODI_DROPBEARKEY "/bin/dropbearkey"
#endif
/* root's passwd (login shell yash), and safe mode's (BusyBox ash), which
 * odi init mounts over it in safe mode */
#define ODI_PASSWD "/etc/passwd"
#define ODI_PASSWD_SAFE "/etc/odi/passwd.safe"

/* Every boot step in order; returns the number of steps that failed
 * (each failure is printed and the rest still run). */
int odi_init(const struct hw *h, FILE *out);

/* The resident loop. passes > 0 runs that many 1-second passes without
 * sleeping (tests); 0 runs until SIGTERM. */
int odi_daemon(const struct hw *h, int passes, FILE *echo);

/* PON stall recovery must keep its hands off: no GPON serial, a MAC
 * trial (config apply --confirm), or a trial guard window (g: the guard
 * state, NULL if none). */
int rec_blocked(const char *gpon_sn, const struct cstate *s, const struct gstate *g);
/* The recovery's PON reset: deActivate, OMCI MIB reset, activate O1. */
void rec_pon_reset(const struct hw *h, FILE *o);

/* The management trap (boot.c): an RG ACL that sends frames from the
 * LAN port to br0's MAC to the CPU. mgmt_trap_action() is its action:
 * RT_ACL_TRAP for a file at path holding "2", -1 for "off", otherwise
 * (no path, no file, anything else) RT_ACL_TRAP_TO_PS; only the debug
 * build passes a path. mgmt_trap_check() re-adds the rule when RG's
 * table lacks it: 0 it is there (or off), 1 added again, -1 br0's MAC
 * unknown or the add failed. mgmt_trap_present() (the debug build's
 * ladder) only looks: 1 there, 0 not, -1 off or br0's MAC unknown. */
int mgmt_trap_action(const char *path);
int mgmt_trap_check(const struct hw *h, FILE *o);
#ifdef ODI_DEBUG
int mgmt_trap_present(const struct hw *h);
#endif

/* The RG LAN interfaces, for odi config apply (and a rollback) of
 * management.address or management.extra_addresses: delete the ones
 * recorded in the run directory, add c's (management.address on vlan,
 * the management.vlan this boot runs) with br0's MAC, record them, and
 * put back what that takes from the host port (boot.c). Lines start with
 * pfx; returns the number of steps that failed. */
int rg_lan_apply(const struct hw *h, const struct cfg *c, int vlan, const char *pfx, FILE *o);

/* Put the host SerDes in LAN_SDS_MODE mode: /proc/lan_sds/lan_sds_cfg,
 * and with 1 register 0x021808 = 0x70e0 after it, as stock boa does
 * (2IY3 boa 40c240..40c280, "change to fiber mode").
 * search: host.sds_mode = auto, where any mode may follow any other. The
 * kernel's 1 and 3 keep the MAC force, the 2.5G line rate and 0x021808 =
 * 0x71e0 of a 4, 6 or 7 before them, so those are undone here (stock boa
 * reaches 1 only from 7, which has cleared the line rate). Every write is
 * made even when one fails. Returns the number that failed and says
 * which into err (empty if none). */
#define SDS_MODE_FIBER 1
int sds_mode_set(const struct hw *h, int mode, int search, char *err, size_t cap);

/* exec dropbear with the configured port and host key; returns only on
 * failure. */
int odi_sshd(const struct hw *h);

#endif
