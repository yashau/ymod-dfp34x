/* `odi init` and `odi daemon`: what the image's init runs.
 *
 * The image's /etc/init.d/rcS does the base system first (mount proc,
 * sysfs, ramfs on /var, tmpfs on /dev, mdev -s, devpts if the kernel
 * has it, the /var directories, lo up): one busybox command each,
 * nothing config-dependent.
 * Then it runs `odi init` once, and inittab respawns `odi daemon` and
 * `odi sshd`. See docs/design/boot.md, "odi init and odi daemon". */
#ifndef ODI_BOOT_H
#define ODI_BOOT_H

#include <stdio.h>

#include "hw.h"

struct cfg;
struct cstate;
struct gstate;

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

/* For the board's and the datapath's part of odi init. init_step_start: a step
 * starts, and the failures counted since the last one are that one's.
 * init_bad: "<what> failed: <rc's error>"; 1. init_wproc: one
 * /proc or /sys write; 0, or 1 when it failed, which is printed. */
void init_step_start(FILE *o, const char *name);
int init_bad(FILE *o, const char *what, int rc);
int init_wproc(const struct hw *h, FILE *o, const char *path, const char *val);
/* Right after the OMCI module's insmod: the GPON driver's count of sent OMCI
 * messages from 0. Never an init failure. */
void init_omci_ctr(const struct hw *h, FILE *o);

/* The resident loop. passes > 0 runs that many 1-second passes without
 * sleeping (tests); 0 runs until SIGTERM. */
int odi_daemon(const struct hw *h, int passes, FILE *echo);

/* PON stall recovery must keep its hands off: no GPON serial, a MAC
 * trial (config apply --confirm), or a trial guard window (g: the guard
 * state, NULL if none). */
int rec_blocked(const char *gpon_sn, const struct cstate *s, const struct gstate *g);
/* The recovery's PON reset: deActivate, OMCI MIB reset, activate O1. */
void rec_pon_reset(const struct hw *h, FILE *o);

/* exec dropbear with the configured port and host key; returns only on
 * failure. */
int odi_sshd(const struct hw *h);

#endif
