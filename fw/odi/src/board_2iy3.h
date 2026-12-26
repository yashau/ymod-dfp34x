/* What dp_rg.c, the tests and the fuzzers reach in board_2iy3.c besides
 * board.h. */
#ifndef ODI_BOARD_2IY3_H
#define ODI_BOARD_2IY3_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "hw.h"

/* Before pf_rg.ko loads (not in safe mode): the patched copy mounted over
 * the stock module. Logged on o after pfx; 0, or -1 when that failed. */
int rg_sync(const struct hw *h, const char *pfx, FILE *o);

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

#endif
