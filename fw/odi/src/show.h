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
/* The SFF-8472 pages the stick shows the host, as the 2IY3's built-in
 * lan_sds driver prints them on a read of /proc/lan_sds/dump_eeprom (to
 * the reader, not the kernel log; no stock program reads the file, so
 * the format is from a stick: an "EEPROM:" line, a column header, a
 * blank line, then rows of a four-hex-digit offset, two blanks and 16
 * two-digit hex bytes; A0h at 0x000-0x0ff, A2h at 0x100-0x1ff). Each
 * row's bytes go to mem at its offset (below cap, at most
 * SFP_EEPROM_MAX); other lines are skipped. Returns how many bytes from
 * offset 0 on are known: a missing row ends them. */
#define SFP_EEPROM_MAX 512
size_t sfp_eeprom_parse(const char *s, size_t n, uint8_t *mem, size_t cap);
/* ports: bit 0 lan, bit 1 pon. */
int show_counters(const struct hw_ro *h, unsigned ports, int all, FILE *out);
int show_omci(const struct hw_ro *h, const struct cfg *c, FILE *out);

/* Every RTDRV get the design uses, raw bytes next to decoded values.
 * Never calls setsockopt: it only has a struct hw_ro. */
int probe_run(const struct hw_ro *h, int verbose, FILE *out);
/* The reads that decide what bridge mode does to management when the PON
 * comes up, one compact line each: PVIDs (switch and RG) of the LAN and
 * CPU ports, VLAN membership/untag/FID (switch and RG) of VIDs 4009,
 * 4001, 66 and the LAN PVID, the VLAN function, br0's MAC in the L2
 * table, RG storm control and its meters, the RG interfaces (as LAN
 * interfaces) and the RG ACLs, the management trap among them. */
void probe_bridge(const struct hw_ro *h, FILE *out);
/* The switch's own ACL entries in use (RG's: odi adds none), one line
 * each, then how many were in use of how many read: the gets answer up
 * to the table's last entry. */
void switch_acls(const struct rtio *rt, FILE *out);

#endif
