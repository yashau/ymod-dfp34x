/* The DFP-34X-2IY3 (board.h). Addresses are its stock V1.1.4-250620's. */
#include "board_2iy3.h"

#include <errno.h>
#include <string.h>

#include "board.h"
#include "boot.h"
#include "rtdrv.h"
#include "sds.h"
#include "show.h"
#include "util.h"

/* ---- the host side: SerDes and EEPROM ---- */

static int sds_reg_set(const struct hw *h, uint32_t reg, uint32_t val, char *err, size_t cap)
{
	uint8_t b[RT_BUF_MAX];
	size_t o = strlen(err);
	char e[48];
	int rc;

	rt_enc_reg_set(b, reg, val);
	if (!(rc = rt_do_set(&h->rt, RT_REG_SET, b)))
		return 0;
	snprintf(err + o, cap - o, "%sregister 0x%08x = 0x%x failed: %s", o ? "; " : "",
		 (unsigned)reg, (unsigned)val, rt_strerr(rc, e, sizeof(e)));
	return 1;
}

#define SDS_MODE_FIBER 1

/* /proc/lan_sds/lan_sds_cfg, and with 1 register 0x021808 = 0x70e0 after
 * it, as stock boa does (2IY3 boa 40c240..40c280, "change to fiber
 * mode"). The kernel's 1 and 3 keep the MAC force, the 2.5G line rate and
 * 0x021808 = 0x71e0 of a 4, 6 or 7 before them, so a search undoes those
 * here (stock boa reaches 1 only from 7, which has cleared the line
 * rate). */
int sds_mode_set(const struct hw *h, int mode, int search, char *err, size_t cap)
{
	uint8_t b[RT_BUF_MAX];
	char num[12], e[48];
	int rc, fails = 0, undo = search && !sds_forced(mode);
	size_t o;

	err[0] = 0;
	snprintf(num, sizeof(num), "%d", mode);
	if ((rc = h->write_proc(h->ctx, "/proc/lan_sds/lan_sds_cfg", num))) {
		snprintf(err, cap, "/proc/lan_sds/lan_sds_cfg %s failed: %s", num,
			 strerror(rc < 0 ? -rc : rc));
		fails++;
	}
	if (undo) {
		rt_enc_macforce_st_set(b, RT_PORT_LAN, 0);
		if ((rc = rt_do_set(&h->rt, RT_MACFORCE_ST_SET, b))) {
			o = strlen(err);
			snprintf(err + o, cap - o, "%srtk_port_macForceAbilityState_set failed: %s",
				 o ? "; " : "", rt_strerr(rc, e, sizeof(e)));
			fails++;
		}
		rt_enc_reg_get(b, RT_LINERATE_REG);
		if ((rc = rt_do_get(&h->rt.ro, RT_REG_GET, b))) {
			o = strlen(err);
			snprintf(err + o, cap - o, "%sregister 0x%08x read failed: %s",
				 o ? "; " : "", RT_LINERATE_REG, rt_strerr(rc, e, sizeof(e)));
			fails++;
		} else if (rt_dec_reg(b) & RT_LINERATE_2500M) {
			fails += sds_reg_set(h, RT_LINERATE_REG, rt_dec_reg(b) & ~RT_LINERATE_2500M,
					     err, cap);
		}
	}
	if (undo || mode == SDS_MODE_FIBER)
		fails += sds_reg_set(h, RT_SDS_FIBER_REG, RT_SDS_FIBER_VAL, err, cap);
	return fails;
}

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

/* Whether a file is bind-mounted over dir (/proc/mounts). */
static int lib_mounted(const struct hw_ro *h, const char *dir)
{
	size_t len = strlen(dir);
	char m[4096], *line, *next;
	const char *f;
	long n = h->read_file(h->ctx, "/proc/mounts", m, sizeof(m) - 1);

	if (n <= 0)
		return 0;
	m[n] = 0;
	/* "<device> <dir> <type> ...": the second field, whole */
	for (line = m; *line; line = next) {
		if ((next = strchr(line, '\n')))
			*next++ = 0;
		else
			next = line + strlen(line);
		if ((f = strchr(line, ' ')) && !strncmp(f + 1, dir, len) && f[1 + len] == ' ')
			return 1;
	}
	return 0;
}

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

/* Mount a patched copy over the stock file unless it is, logging it on o
 * after pfx as "<what>: ...". 0, or -1 when that failed. */
static int patch_sync(const struct hw *h, const char *stock, const char *patched, const char *what,
		      const char *stock_effect, const char *effect, const char *pfx, FILE *o)
{
	struct hw_ro r = hw_readonly(h);
	char b[4];
	int rc;

	if (lib_mounted(&r, stock))
		return 0;
	if (h->read_file(h->ctx, patched, b, sizeof(b)) <= 0) {
		fprintf(o, "%s%s: %s is not in the image: %s\n", pfx, what, patched, stock_effect);
		return -1;
	}
	if ((rc = h->bind_mount(h->ctx, patched, stock))) {
		fprintf(o, "%s%s: mounting %s over %s: %s\n", pfx, what, patched, stock,
			strerror(-rc));
		return -1;
	}
	fprintf(o, "%s%s: %s mounted over %s: %s\n", pfx, what, patched, stock, effect);
	return 0;
}

/* Every vlan.mode: the OLT's Dot1RateLimiter (ME 298) as the OLT asks.
 *
 * Stock mib_Dot1RateLimiter.so passes each Traffic Descriptor's (ME 280)
 * CIR as the meter rate and its CBS as the bucket, and never reads PIR
 * or PBS; pf_rg makes CIR * 8 / 1024 kbps share meters of them and binds
 * the LAN port's unknown-unicast, broadcast and multicast storm control
 * to them. An OLT that sets only PIR (Calix: PIR 3000 bytes/s) gets
 * 0 kbps meters that drop every broadcast from the router (PPPoE PADI,
 * DHCP, ARP). G.988 takes a PIR below the CIR as the CIR, so the limit
 * the OLT asks for is max(CIR, PIR). The image carries a copy patched to
 * pass max(CIR,PIR) and max(CBS,PBS), or RG's default bucket 0x3fff
 * when the OLT gives no burst (fw/models/dfp-34x-2iy3/patches/rate-limiter-pir.patch);
 * odi bind-mounts it over the stock library before omci_app starts. */
#define RL_STOCK "/lib/omci/mib_Dot1RateLimiter.so"
#define RL_PATCHED "/lib/odi/mib_Dot1RateLimiter.so"

static int rl_sync(const struct hw *h, const char *pfx, FILE *o)
{
	return patch_sync(h, RL_STOCK, RL_PATCHED, "omci rate limiter",
			  "the OLT's rate limits use CIR alone (0 kbps when it sets only PIR)",
			  "the OLT's rate limits use max(CIR,PIR)", pfx, o);
}

static void rl_state(const struct hw_ro *h, FILE *out)
{
	fprintf(out, "%s\n",
		lib_mounted(h, RL_STOCK) ? "max(CIR,PIR) (patched)"
					 : "CIR (stock; 0 kbps when the OLT sets only PIR)");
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

int rg_sync(const struct hw *h, const char *pfx, FILE *o)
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

/* Every vlan.mode: omci_app without its clock write
 * (fw/models/dfp-34x-2iy3/patches/omci-no-settime.patch). Its handler of G.988's
 * Synchronize time (message type 24, OMCI_OnSync) takes the OLT's year,
 * month, day, hour, minute and second, which carry no time zone, as UTC
 * (mktime with no TZ) and sets the system clock with them: an OLT that
 * sends its local time moves the clock by its UTC offset. The copy skips
 * the clock_settime call and still answers as stock does after a set (PM
 * interval sync, "synchronized" flag); the clock stays odi's (odi.clock,
 * NTP). odi bind-mounts it over the stock binary before omci_app starts
 * (not in safe mode, which starts no omci_app). */
#define OA_STOCK "/bin/omci_app"
#define OA_PATCHED "/lib/odi/omci_app"

static int oa_sync(const struct hw *h, const char *pfx, FILE *o)
{
	return patch_sync(h, OA_STOCK, OA_PATCHED, "omci_app",
			  "the OLT's Synchronize time sets the clock, taken as UTC",
			  "the OLT's Synchronize time never sets the clock", pfx, o);
}

static void oa_state(const struct hw_ro *h, FILE *out)
{
	fprintf(out, "%s\n",
		lib_mounted(h, OA_STOCK)
		    ? "ignored (patched: the OLT's Synchronize time never sets the clock)"
		    : "stock (the OLT's Synchronize time sets the clock, taken as UTC)");
}

/* Every vlan.mode: the OLT cannot run a shell command as root through the
 * ONU Remote Debug ME, class 158
 * (fw/models/dfp-34x-2iy3/patches/olt-no-remote-cmd.patch). Stock
 * mib_OnuRemoteDbg.so hands the Command attribute the OLT sets straight to
 * popen and runs it as root. The copy turns that Set into a no-op that
 * answers the OLT (success) without running anything; the ME stays in the
 * MIB, so an OLT MIB audit still finds class 158. odi bind-mounts it over
 * the stock plugin before omci_app starts (not in safe mode, which starts
 * no omci_app). */
#define ORD_STOCK "/lib/omci/mib_OnuRemoteDbg.so"
#define ORD_PATCHED "/lib/odi/mib_OnuRemoteDbg.so"

static int ord_sync(const struct hw *h, const char *pfx, FILE *o)
{
	return patch_sync(h, ORD_STOCK, ORD_PATCHED, "omci remote-dbg",
			  "the OLT can run a shell command through the ONU Remote Debug ME",
			  "the OLT's ONU Remote Debug command runs nothing", pfx, o);
}

static void ord_state(const struct hw_ro *h, FILE *out)
{
	fprintf(out, "%s\n",
		lib_mounted(h, ORD_STOCK)
		    ? "no shell (patched: the OLT's ONU Remote Debug command runs nothing)"
		    : "stock (the OLT can run a shell command through the ONU Remote Debug ME)");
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

/* Stock startup's PON LED spec, the step just before the laser pins on
 * both sticks: main calls startPON (2IY3 402c98, 2C3 402f70) right
 * after startDaemon, and startPON (2IY3 4019bc, 2C3 402b00) does
 * mib_get(PON_LED_SPEC) and rtk_pon_led_SpecType_set(value) (2IY3
 * 401a44, 2C3 402bc0). PON_LED_SPEC (MIB id 806) defaults to 0 in both
 * sticks' configd key table, and neither image's default XML overrides
 * it, so 0 is stock's value; odi offers no key for it. The chip's PON
 * LED outputs may be wired to SFP pins (LOS), so the write is made as
 * stock makes it. Stock prints a failure and carries on; odi logs it
 * and counts it for the trial guard, as for any step. */
#define PON_LED_SPEC_STOCK 0

int board_pon_led(const struct hw *h, FILE *o)
{
	uint8_t buf[RT_BUF_MAX];
	char e[48];
	int rc;

	init_step_start(o, "PON LED");
	rt_enc_pon_led_set(buf, PON_LED_SPEC_STOCK);
	if (!(rc = rt_do_set(&h->rt, RT_PON_LED_SET, buf)))
		return 0;
	fprintf(o, "odi init:   rtk_pon_led_SpecType_set %d failed: %s\n", PON_LED_SPEC_STOCK,
		rt_strerr(rc, e, sizeof(e)));
	return 1;
}

/* Stock startup's two laser pin writes, made the same way, at the same
 * point, on both sticks (docs/design/decisions.md, decision 17). After
 * startELan succeeds, /bin/startup (run from rc32, once omci_app is up)
 * does system("diag debug gpio set pin %d databit 0") for pin 0, then
 * pin 13: 2IY3 402cb8 (a2 = 0) and 402cdc (a2 = 13), 2C3 402fa0 and
 * 402fe8, format string at 0x3a54 / 0x3cb8. That diag command (2C3
 * handler 539d9c) checks pin < 72 and value < 2 and makes one call,
 * rtk_gpio_databit_set(pin, value). Pins 13 and 0 are the laser's TX
 * disable and TX power (insert_europa.sh: TXDIS_PIN=13 TXPWR_PIN=0).
 * The 2IY3's kernel drives pin 13 to 0 itself when pf_rg.ko loads
 * (8018a9a8..8018a9d0) but never touches pin 0, so a failed write may
 * leave the laser off and the PON short of O5: loud on the console,
 * the kernel log at KERN_CRIT, and a failure for the trial guard. */
int board_laser_pins(const struct hw *h, FILE *o)
{
	static const int pins[] = { 0, 13 };
	uint8_t buf[RT_BUF_MAX];
	char e[48], line[160], kmsg[176];
	unsigned k;
	int rc, fails = 0;

	init_step_start(o, "laser pins");
	for (k = 0; k < sizeof(pins) / sizeof(pins[0]); k++) {
		rt_enc_gpio_data_set(buf, pins[k], 0);
		if (!(rc = rt_do_set(&h->rt, RT_GPIO_DATA_SET, buf)))
			continue;
		snprintf(line, sizeof(line),
			 "rtk_gpio_databit_set pin %d databit 0 failed: %s; the laser may stay "
			 "off and the PON short of O5",
			 pins[k], rt_strerr(rc, e, sizeof(e)));
		fprintf(o, "odi init:   CRIT: %s\n", line);
		snprintf(kmsg, sizeof(kmsg), "<2>odi: %s\n", line);
		(void)h->write_proc(h->ctx, "/dev/kmsg", kmsg);
		fails++;
	}
	return fails != 0;
}
