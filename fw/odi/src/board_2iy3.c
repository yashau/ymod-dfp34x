/* The DFP-34X-2IY3 (board.h). Addresses are its stock V1.1.4-250620's. */
#include "board_2iy3.h"

#include <errno.h>
#include <string.h>

#include "board.h"
#include "board_patches.h"
#include "boot.h"
#include "rtdrv.h"
#include "show.h"
#include "util.h"

/* ---- the EEPROM the host reads ---- */

/* stock runlansds.sh's line after the mode's (the 2C3 has no such entry).
 * 1 copies the laser chip's EEPROM pages for the host once and starts the
 * kernel's SFP emulation thread, which goes on reading the chip and may
 * write to the page rtkbosa has selected; 0 stops it (8018cda0, 8018d68c).
 * So it comes after the laser driver, as on stock, whose runlansds.sh runs
 * after rtkbosa.sh and insdrv.sh. sfpapp, which stock starts next, only
 * handles the host's in-band LOID set, factory reset and LOID auth status
 * query, and stays out; odi daemon takes its user app 5 (pass_sfp_app). */
int board_sfp_start(const struct hw *h, FILE *o)
{
	init_step_start(o, "host EEPROM");
	return init_wproc(h, o, "/proc/lan_sds/sfp_app", "1");
}

static int hexval(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* a blank between the words of a dump line */
static int blank(char c)
{
	return c == ' ' || c == '\t' || c == '\r';
}

size_t sfp_eeprom_parse(const char *s, size_t n, uint8_t *mem, size_t cap)
{
	uint8_t seen[SFP_EEPROM_MAX] = { 0 };
	size_t i, got;

	if (cap > sizeof(seen))
		cap = sizeof(seen);
	for (i = 0; i < n; i++) {
		size_t e = i, off = 0, k;

		while (e < n && s[e] != '\n')
			e++;
		/* a row: four hex digits (its offset), then a blank */
		for (k = 0; k < 4 && i + k < e && hexval(s[i + k]) >= 0; k++)
			off = off << 4 | (size_t)hexval(s[i + k]);
		if (k == 4 && i + 4 < e && blank(s[i + 4])) {
			for (k = i + 4;; off++) {
				size_t t;

				while (k < e && blank(s[k]))
					k++;
				for (t = k; t < e && !blank(s[t]); t++)
					;
				/* a byte: a word of exactly two hex digits */
				if (t != k + 2 || hexval(s[k]) < 0 || hexval(s[k + 1]) < 0)
					break;
				if (off < cap) {
					mem[off] = (uint8_t)(hexval(s[k]) << 4 | hexval(s[k + 1]));
					seen[off] = 1;
				}
				k = t;
			}
		}
		i = e;
	}
	for (got = 0; got < cap && seen[got]; got++)
		;
	return got;
}

/* The vendor name (A0 bytes 20..35) and part number (40..55) the host
 * reads from the stick, from /proc/lan_sds/dump_eeprom. */
void board_host_eeprom_lines(const struct hw_ro *h, int w, FILE *out)
{
	static const char path[] = "/proc/lan_sds/dump_eeprom";
	static char buf[8192];
	static const struct {
		const char *label;
		int off;
	} f[] = { { "vendor", 20 }, { "part", 40 } };
	uint8_t mem[SFP_EEPROM_MAX];
	char why[96], v[SFF_ASCII_LEN + 1];
	long n = h->read_file(h->ctx, path, buf, sizeof(buf));
	int k, got = 0;

	if (n < 0)
		snprintf(why, sizeof(why), "(%s not readable: %s)", path, strerror((int)-n));
	else if (n == 0)
		snprintf(why, sizeof(why), "(%s empty)", path);
	else
		snprintf(why, sizeof(why), "(%s: format not recognised)", path);
	if (n > 0)
		got = sfp_eeprom_parse(buf, (size_t)n, mem, sizeof(mem)) >= 56;
	/* each field on its own: a bad one does not hide the other */
	for (k = 0; k < 2; k++) {
		if (!got)
			fprintf(out, "%-*s%s\n", w, f[k].label, why);
		else if (sff_ascii(mem + f[k].off, v))
			fprintf(out, "%-*s(%s: not ASCII text)\n", w, f[k].label, path);
		else
			fprintf(out, "%-*s%s\n", w, f[k].label, v);
	}
}

/* ---- the patched vendor files ----
 *
 * The image carries patched copies (the model's patches/) under /lib/odi;
 * odi bind-mounts each over its stock file. /proc/mounts says which are. */

/* vlan.mode = pvid: the 2C3's handling of the OLT's Extended VLAN tagging
 * ME (171) on the 2IY3.
 *
 * The 2IY3's mib_ExtVlanTagOperCfgData.so attaches ME 171 to each bridge
 * connection (ExtVlanTagOperCfgDataConnCheck). With it attached,
 * libomci_mib.so builds the connection's rules from ME 171 alone and never
 * applies omci_app's manual PVID (-iot_vt 1 -iot_vm 1 -iot_vid), so
 * untagged LAN frames never reach the service VLAN. The 2C3's function is
 * a stub that attaches nothing, and its manual PVID works. The image carries
 * a copy patched the same way (fw/models/dfp-34x-2iy3/patches/ext-vlan-off.patch); in
 * pvid mode odi bind-mounts it over the stock library before omci_app
 * starts, and in other modes it removes that mount. */
#define EV_STOCK "/lib/omci/mib_ExtVlanTagOperCfgData.so"
#define EV_PATCHED "/lib/odi/mib_ExtVlanTagOperCfgData.so"

/* Whether c's vlan.mode wants the patched library. */
static int ev_want(const struct cfg *c)
{
	return !strcmp(cfg_str(c, K("vlan.mode")), "pvid");
}

/* Whether it is mounted over the stock one. */
static int ev_mounted(const struct hw_ro *h)
{
	return lib_mounted(h, EV_STOCK);
}

/* Mount or unmount as c's vlan.mode wants, logging any change on o after
 * pfx. 0, or -1 when that failed. */
static int ev_sync(const struct cfg *c, const struct hw *h, const char *pfx, FILE *o)
{
	struct hw_ro r = hw_readonly(h);
	const char *mode = cfg_str(c, K("vlan.mode"));
	int want = ev_want(c), rc;
	char b[4];

	if (want == ev_mounted(&r))
		return 0;
	if (!want) {
		if ((rc = h->umount(h->ctx, EV_STOCK))) {
			fprintf(o, "%svlan.mode %s: unmounting %s: %s\n", pfx, mode, EV_STOCK,
				strerror(-rc));
			return -1;
		}
		fprintf(o, "%svlan.mode %s: %s unmounted: omci ext-vlan attach on (stock)\n", pfx,
			mode, EV_STOCK);
		return 0;
	}
	if (h->read_file(h->ctx, EV_PATCHED, b, sizeof(b)) <= 0) {
		fprintf(o,
			"%svlan.mode pvid: %s is not in the image: the OLT's ME 171 stays "
			"attached and the manual PVID has no effect\n",
			pfx, EV_PATCHED);
		return -1;
	}
	if ((rc = h->bind_mount(h->ctx, EV_PATCHED, EV_STOCK))) {
		fprintf(o, "%svlan.mode pvid: mounting %s over %s: %s\n", pfx, EV_PATCHED, EV_STOCK,
			strerror(-rc));
		return -1;
	}
	fprintf(o,
		"%svlan.mode pvid: %s mounted over %s: omci ext-vlan attach off (2C3 "
		"behaviour), so omci_app's manual PVID applies\n",
		pfx, EV_PATCHED, EV_STOCK);
	return 0;
}

/* "on (stock)" or "off (2C3 behaviour, pvid mode)", and a note when c's
 * vlan.mode wants the other (c NULL: no note). */
static void ev_state(const struct hw_ro *h, const struct cfg *c, FILE *out)
{
	int on = ev_mounted(h);

	fprintf(out, "%s", on ? "off (2C3 behaviour, pvid mode)" : "on (stock)");
	if (c && on != ev_want(c))
		fprintf(out, "; vlan.mode %s wants it %s from omci_app's next start",
			cfg_str(c, K("vlan.mode")), on ? "on" : "off");
	fprintf(out, "\n");
}

/* Every vlan.mode: VLAN untag sets as the OLT's rules ask.
 *
 * pf_rg's omci_MaintainVlanTable works out, per VID, the ports that are
 * members and the ports that leave it untagged (a UNI whose rule adds
 * that VID to untagged frames), then writes each VLAN with
 * rtk_rg_cvlan_add: the members only. The untag set stays what RG had
 * (the CPU port), so with vlan.mode pvid the service VLAN reaches the LAN
 * port tagged and an untagged router never sees it. The 2C3's pf_rtk
 * writes both. The image carries a copy of pf_rg.ko patched to write the
 * LAN port's untag bit as the rules give it
 * (fw/models/dfp-34x-2iy3/patches/pf-rg-untag.patch); odi init bind-mounts it over the
 * stock module before it loads pf_rg.ko (not in safe mode, which loads the
 * stock one). */
#define RG_STOCK "/lib/modules/pf_rg.ko"
#define RG_PATCHED "/lib/odi/pf_rg.ko"

int board_module_patch(const struct hw *h, const char *pfx, FILE *o)
{
	return patch_sync(h, RG_STOCK, RG_PATCHED, "pf_rg",
			  "VLANs keep the untag set RG had (a VLAN the OLT adds to "
			  "untagged frames reaches the LAN port tagged)",
			  "VLAN untag sets as the OLT's rules ask", pfx, o);
}

static void rg_state(const struct hw_ro *h, FILE *out)
{
	fprintf(out, "%s\n",
		lib_mounted(h, RG_STOCK) ? "untag-write patch loaded"
					 : "stock (VLAN untag sets not written)");
}

/* Every vlan.mode: libomci_mib.so, which omci_app and its MIB modules
 * link, with two fixes (fw/models/dfp-34x-2iy3/patches/libomci-mib.patch):
 * - omci_update_dot1_rate_limiter_port_mask, the second writer of the
 *   OLT's Dot1RateLimiter meters (when a UNI joins the bridge), passes
 *   max(CIR,PIR) and max(CBS,PBS) as rate-limiter-pir.patch does; stock
 *   it passes CIR, so the meters are 0 kbps again once the UNI joins;
 * - omci_UpdateTrafficRuleByManual (vlan.mode pvid) marks its upstream
 *   rule's filter C priority "ignore" (8), so pf_rg's upstream-to-
 *   downstream inversion removes the service tag downstream instead of
 *   taking the rule for "no change" and keeping it.
 * odi bind-mounts it over the stock library before omci_app starts (not
 * in safe mode, which starts no omci_app). */
#define LM_STOCK "/lib/libomci_mib.so"
#define LM_PATCHED "/lib/odi/libomci_mib.so"

static int lm_sync(const struct hw *h, const char *pfx, FILE *o)
{
	return patch_sync(h, LM_STOCK, LM_PATCHED, "libomci_mib",
			  "a UNI joining the bridge sets the OLT's rate limits from CIR alone; "
			  "pvid downstream keeps the service tag",
			  "rate limits max(CIR,PIR) on UNI join; pvid downstream untagged", pfx, o);
}

static void lm_state(const struct hw_ro *h, FILE *out)
{
	fprintf(out, "%s\n",
		lib_mounted(h, LM_STOCK)
		    ? "patched (rate limits max(CIR,PIR) on UNI join, pvid downstream untag)"
		    : "stock (UNI join sets CIR alone; pvid downstream keeps the tag)");
}

/* Every vlan.mode: the OLT cannot write flash through the HSQ Default ME's
 * shell-out (fw/models/dfp-34x-2iy3/patches/olt-no-hsq-flashset.patch).
 * Stock mib_hsq_default.so builds "flash set <key> <value>" from the OLT's
 * vendor id, GPON serial, ONU model and serial and runs each with system
 * as root. The copy drops those flash-set shell-outs and keeps the
 * "flash get" identity reads odi relies on (GPON_SN, HW_SERIAL_NO). odi
 * bind-mounts it over the stock plugin before omci_app starts (not in safe
 * mode, which starts no omci_app). */
#define HSQ_STOCK "/lib/omci/mib_hsq_default.so"
#define HSQ_PATCHED "/lib/odi/mib_hsq_default.so"

static int hsq_sync(const struct hw *h, const char *pfx, FILE *o)
{
	return patch_sync(h, HSQ_STOCK, HSQ_PATCHED, "omci hsq-default",
			  "the OLT can write flash through the HSQ Default ME",
			  "the OLT cannot write flash through the HSQ Default ME", pfx, o);
}

static void hsq_state(const struct hw_ro *h, FILE *out)
{
	fprintf(
	    out, "%s\n",
	    lib_mounted(h, HSQ_STOCK)
		? "no flash write (patched: the OLT cannot write flash through the HSQ Default ME)"
		: "stock (the OLT can write flash through the HSQ Default ME)");
}

int board_omci_patches(const struct cfg *c, const struct hw *h, const char *pfx, FILE *o)
{
	int fails = ev_sync(c, h, pfx, o) != 0;

	fails += rl_sync(h, pfx, o) != 0;
	fails += lm_sync(h, pfx, o) != 0;
	fails += oa_sync(h, pfx, o) != 0;
	fails += ord_sync(h, pfx, o) != 0;
	fails += hsq_sync(h, pfx, o) != 0;
	return fails;
}

void board_patch_lines(const struct hw_ro *h, const struct cfg *c, FILE *out)
{
	fprintf(out, "%s", c ? "ext-vlan    attach: " : "omci ext-vlan attach: ");
	ev_state(h, c, out);
	fprintf(out, "%s", c ? "rate-limit  " : "omci rate-limiter: ");
	rl_state(h, out);
	fprintf(out, "%s", c ? "libomci     " : "libomci_mib: ");
	lm_state(h, out);
	fprintf(out, "%s", c ? "omci-time   " : "omci time: ");
	oa_state(h, out);
	fprintf(out, "%s", c ? "remote-dbg  " : "omci remote-dbg: ");
	ord_state(h, out);
	fprintf(out, "%s", c ? "hsq-default " : "omci hsq-default: ");
	hsq_state(h, out);
	fprintf(out, "%s", c ? "pf_rg       " : "pf_rg: ");
	rg_state(h, out);
}

/* ---- the laser chip ---- */

/* rc3's next line, between initRGapi and insdrv.sh: rtkbosa finds the
 * laser chip on I2C port 1 and sets it up, from the stick's own files in
 * the config partition if it has them; for an RTL8290B it runs
 * insert_europa.sh, which makes europa.data and rtl8290b.data there if
 * they are missing and loads europa_drv.ko. Stock waits for it without a
 * limit. A chip without settings gets a whole table of them, written a
 * byte at a time: up to 23 s, by rtkbosa's own waits (UX3361). And it has
 * one wait without an end, for a GN28L96 or GN28L97 whose DDMI_READY bit
 * never comes (402e78..402e98). The limit is well past the first and ends
 * the second. */
#define LASER_SH "/etc/scripts/rtkbosa.sh"
#define LASER_LIMIT_MS 60000

int board_laser_at(enum laser_point at)
{
	return at == LASER_BEFORE_MODULES;
}

void board_laser_driver(const struct hw *h, enum laser_point at, FILE *o)
{
	char *argv[] = { exec_arg("/bin/sh"), exec_arg(LASER_SH), NULL };
	int rc;

	if (!board_laser_at(at))
		return;
	init_step_start(o, "laser driver");
	rc = h->run_tool(h->ctx, argv, LASER_LIMIT_MS, o);
	if (rc == -ETIMEDOUT)
		fprintf(o, "odi init:   " LASER_SH " failed: no end after %d s, killed\n",
			LASER_LIMIT_MS / 1000);
	else if (rc < 0)
		fprintf(o, "odi init:   " LASER_SH " failed: %s\n", strerror(-rc));
	else if (rc)
		fprintf(o, "odi init:   " LASER_SH " failed: exit status %d\n", rc);
}

/* ---- stock startup's writes after omci_app ---- */

#include "board_startup.h"
