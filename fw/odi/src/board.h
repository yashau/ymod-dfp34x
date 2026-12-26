/* The board: what differs between stick models in odi's hardware work,
 * but for the forwarding engine (datapath.h). Shared code reaches the
 * board only through this header; board_<MODEL_BOARD>.c (fw/models/<model>/
 * model.conf) implements all of it.
 *
 * A board decides how a setting is carried out, never whether it is valid:
 * one odi.toml is good on every model, so the config code (cfg.c, reg.c and
 * what else checks values) does not include this header
 * (tools/test-models.sh).
 *
 * The functions print what failed on their FILE * and carry on; those
 * odi init calls return the number of failures it counts. */
#ifndef ODI_BOARD_H
#define ODI_BOARD_H

#include <stdio.h>

#include "cfg.h"
#include "hw.h"

/* ---- the host SerDes and EEPROM ---- */

/* Put the host SerDes in LAN_SDS_MODE mode, with all the mode needs
 * besides. search: host.sds_mode = auto, where any mode may follow any
 * other: also undo what the kernel leaves of the one before. Every write
 * is made even when one fails. Returns the number that failed and says
 * which into err (empty if none). */
int sds_mode_set(const struct hw *h, int mode, int search, char *err, size_t cap);
/* odi init, a step of its own once the laser driver and the kernel
 * modules are up: the EEPROM and DDM the host reads. */
int board_sfp_start(const struct hw *h, FILE *o);
/* odi show optics: the vendor and part lines, as the host reads them,
 * labels w wide. */
void board_host_eeprom_lines(const struct hw_ro *h, int w, FILE *out);

/* ---- odi init: the laser chip ---- */

/* The laser chip's setup, a step of its own, done as the model's stock
 * firmware does it and at the same point: odi init comes by each of these,
 * and the board acts at one. board_laser_at: whether that is at. What goes
 * wrong is logged, not counted: stock goes on too. */
enum laser_point {
	LASER_BEFORE_MODULES, /* dp_engine_start is done, dp_modules_start is not */
	LASER_AFTER_OMCI      /* omci_app has started; before the laser pins */
};
int board_laser_at(enum laser_point at);
void board_laser_driver(const struct hw *h, enum laser_point at, FILE *o);

/* ---- odi init, once omci_app runs ---- */

/* Stock startup's writes, each a step of its own; without the laser pins
 * the PON may stay short of O5. */
int board_pon_led(const struct hw *h, FILE *o);
int board_laser_pins(const struct hw *h, FILE *o);

/* ---- the patched vendor files (docs/models/dfp-34x-2iy3/patches.md) ---- */

/* Before omci_app starts (not in safe mode): the patched copies of its
 * files that c wants mounted, and no others. Changes are logged on o
 * after pfx. The number that failed. */
int board_omci_patches(const struct cfg *c, const struct hw *h, const char *pfx, FILE *o);
/* Which run patched and which stock, a line each: odi show status with
 * its running config c, odi probe with c NULL. */
void board_patch_lines(const struct hw_ro *h, const struct cfg *c, FILE *out);

#endif
