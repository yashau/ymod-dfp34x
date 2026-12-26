/* What the tests and fuzzers of the 2IY3 reach in board_2iy3.c besides
 * board.h. */
#ifndef ODI_BOARD_2IY3_H
#define ODI_BOARD_2IY3_H

#include <stddef.h>
#include <stdint.h>

/* The management trap's action: RT_ACL_TRAP for a file at path holding
 * "2", -1 for "off", otherwise (no path, no file, anything else)
 * RT_ACL_TRAP_TO_PS; only the debug build passes a path. */
int mgmt_trap_action(const char *path);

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
