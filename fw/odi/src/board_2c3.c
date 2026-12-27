/* The DFP-34X-2C3 (board.h). Addresses are its stock V1.0-220923's. */
#include <errno.h>
#include <string.h>

#include "board.h"
#include "board_patches.h"
#include "boot.h"
#include "rtdrv.h"
#include "tool.h"
#include "util.h"

/* ---- the EEPROM the host reads ---- */

/* Nothing to start: its kernel makes only lan_sds_cfg and lan_sds_debug in
 * /proc/lan_sds (80180808), so stock runlansds.sh's write to sfp_app fails,
 * and the image has no sfpapp. */
int board_sfp_start(const struct hw *h, FILE *o)
{
	(void)h;
	(void)o;
	return 0;
}

/* The kernel has no copy of its own to show: the optics-vendor and
 * optics-part lines are what the laser chip holds. */
void board_host_eeprom_lines(const struct hw_ro *h, int w, FILE *out)
{
	(void)h;
	(void)w;
	(void)out;
}

/* ---- the patched vendor files ----
 *
 * pf_rtk.ko loads as it is, without a board_module_patch
 * (docs/models/dfp-34x-2c3/patches.md, "What the 2C3 does not need"). */

/* Every vlan.mode: libomci_mib.so, which omci_app and its MIB modules link:
 * omci_update_dot1_rate_limiter_port_mask, the second writer of the OLT's
 * Dot1RateLimiter meters (when a UNI joins the bridge), passes max(CIR,PIR)
 * and max(CBS,PBS) as rate-limiter-pir.patch does. The 2IY3's pvid fix is
 * not needed: pf_rtk removes the tag without it. */
#define LM_STOCK "/lib/libomci_mib.so"
#define LM_PATCHED "/lib/odi/libomci_mib.so"

static int lm_sync(const struct hw *h, const char *pfx, FILE *o)
{
	return patch_sync(h, LM_STOCK, LM_PATCHED, "libomci_mib",
			  "a UNI joining the bridge sets the OLT's rate limits from CIR alone",
			  "rate limits max(CIR,PIR) on UNI join", pfx, o);
}

static void lm_state(const struct hw_ro *h, FILE *out)
{
	fprintf(out, "%s\n",
		lib_mounted(h, LM_STOCK) ? "patched (rate limits max(CIR,PIR) on UNI join)"
					 : "stock (UNI join sets CIR alone)");
}

int board_omci_patches(const struct cfg *c, const struct hw *h, const char *pfx, FILE *o)
{
	int fails = rl_sync(h, pfx, o) != 0;

	(void)c;
	fails += lm_sync(h, pfx, o) != 0;
	fails += oa_sync(h, pfx, o) != 0;
	fails += ord_sync(h, pfx, o) != 0;
	return fails;
}

void board_patch_lines(const struct hw_ro *h, const struct cfg *c, FILE *out)
{
	fprintf(out, "%s", c ? "rate-limit  " : "omci rate-limiter: ");
	rl_state(h, out);
	fprintf(out, "%s", c ? "libomci     " : "libomci_mib: ");
	lm_state(h, out);
	fprintf(out, "%s", c ? "omci-time   " : "omci time: ");
	oa_state(h, out);
	fprintf(out, "%s", c ? "remote-dbg  " : "omci remote-dbg: ");
	ord_state(h, out);
}

/* ---- the laser chip ---- */

/* rc32's line after startup, once rc3 has started omci_app: rtkbosa finds
 * the laser chip on I2C port 1. For an RTL8290B it runs insert_europa.sh,
 * which makes europa.data and rtl8290b.data in the config partition if they
 * are missing and loads europa_drv.ko; it leaves a GN25L95 as it is, and a
 * UX3320 that has its settings; one without gets a table of them, from the
 * file here if there is one, else rtkbosa's own. Stock waits for it without
 * a limit; no wait of rtkbosa's is without an end. Its exit status says
 * nothing: main (404b80..404c68) returns 1 for an RTL8290B whose script it
 * ran, and a local it never set for the others. */
#define LASER_TOOL "/bin/rtkbosa"
#define LASER_FILE "/var/config/rtl-3320-backup.bin"
#define LASER_LIMIT_MS 60000

int board_laser_at(enum laser_point at)
{
	return at == LASER_AFTER_OMCI;
}

void board_laser_driver(const struct hw *h, enum laser_point at, FILE *o)
{
	char *argv[] = { exec_arg(LASER_TOOL), exec_arg("-c"), exec_arg(LASER_FILE), NULL };
	int rc;

	if (!board_laser_at(at))
		return;
	init_step_start(o, "laser driver");
	rc = h->run_tool(h->ctx, argv, LASER_LIMIT_MS, o);
	if (rc == -ETIMEDOUT)
		fprintf(o, "odi init:   " LASER_TOOL " failed: no end after %d s, killed\n",
			LASER_LIMIT_MS / 1000);
	else if (rc < 0)
		fprintf(o, "odi init:   " LASER_TOOL " failed: %s\n", strerror(-rc));
	else
		fprintf(o, TOOL_PFX "exit status %d\n", rc);
}

/* ---- stock startup's writes after omci_app ---- */

#include "board_startup.h"
