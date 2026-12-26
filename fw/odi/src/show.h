/* `odi show` and `odi probe`: read-only views of the stick. */
#ifndef ODI_SHOW_H
#define ODI_SHOW_H

#include <stdio.h>

#include "cfg.h"
#include "hw.h"
#include "ubootenv.h"

struct envpair {
	struct envblob e[2];
	int found[2];
	int pick;     /* -1 if neither copy is valid */
	unsigned char buf[2][16384];
};

/* Read the env/env2 MTD partitions (found by name in /proc/mtd). */
int env_load(const struct hw_ro *h, struct envpair *ep);

/* "reboot      needed for: <keys>" if keys wait for a reboot
 * (reboot_pending). */
void show_reboot_line(FILE *out);
/* applied: the running config (load_running). */
int show_status(const struct hw_ro *h, const struct cfg *applied, FILE *out);
int show_identity(const struct hw_ro *h, const struct cfg *c, FILE *out);
int show_pon(const struct hw_ro *h, FILE *out);
int show_optics(const struct hw_ro *h, FILE *out);
/* An SFF-8472 ASCII field (vendor name, part number): 16 bytes of
 * printable ASCII. The standard pads it with spaces; a DFP-34X-2C2 pads
 * its part number with NULs and then a space. So the text ends at the
 * first NUL, and only NULs and spaces may follow it; trailing spaces are
 * trimmed. out gets the text; 0, or -1 if the field is not such text
 * (a control or non-ASCII byte, or a character after a NUL). */
#define SFF_ASCII_LEN 16
int sff_ascii(const uint8_t *p, char out[SFF_ASCII_LEN + 1]);
/* ports: bit 0 lan, bit 1 pon. */
int show_counters(const struct hw_ro *h, unsigned ports, int all, FILE *out);
/* The GPON MAC's counters: group (rt_gpon_groups), or -1 for all; flows:
 * each GEM flow and T-CONT in use too. Reading clears them; shared: also
 * those the driver's BER check and the OLT's history count from. Returns
 * 0, or 1 if a read failed. */
int show_gpon_counters(const struct hw_ro *h, int group, int flows, int shared, FILE *out);
int show_omci(const struct hw_ro *h, const struct cfg *c, FILE *out);

/* Every RTDRV get the design uses, raw bytes next to decoded values.
 * Never calls setsockopt: it only has a struct hw_ro. */
int probe_run(const struct hw_ro *h, int verbose, FILE *out);
/* The reads that decide what bridge mode does to management when the PON
 * comes up, one compact line each: the datapath's (dp_state), the OLT's
 * VLAN hint, pvid mode and which vendor files run patched. */
void probe_bridge(const struct hw_ro *h, FILE *out);
/* The switch's own ACL entries in use (the engine's: odi adds none), one line
 * each, then how many were in use of how many read: the gets answer up
 * to the table's last entry. */
void switch_acls(const struct rtio *rt, FILE *out);

/* ---- for the datapath's part of the above (dp_probe, dp_state) ---- */

/* One get: the call, the diag command to compare with, the nonzero words,
 * and with verbose the whole buffer. 0, or the error it printed. */
int probe_call(const struct hw_ro *h, const struct rtcall *c, uint8_t *b, const char *args,
	       const char *diag, int verbose, FILE *out);
/* A get with one word set first; 0 or the error. */
int probe_get(const struct rtio *rt, enum rt_call c, uint8_t *b, unsigned off, uint32_t v);
/* "<v>", or "?" after a get that failed with rc. */
const char *probe_num(int rc, uint32_t v, char *s, size_t cap);
/* Each port's VLAN ingress (accepted frame types, ingress filtering)
 * and whether its switch ACLs apply. */
void probe_ingress(const struct hw_ro *h, FILE *out);

#endif
