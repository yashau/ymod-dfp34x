/* The DFP-34X-2IY3 (board.h). Addresses are its stock V1.1.4-250620's. */
#include "board_2iy3.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "apply.h"
#include "board.h"
#include "boot.h"
#include "ctl.h"
#include "dbg.h"
#include "rtdrv.h"
#include "show.h"
#include "util.h"

#ifndef ODI_MODDIR
#define ODI_MODDIR "/lib/modules"
#endif

/* ---- the host side: SerDes and EEPROM ---- */

/* LAN_SDS_MODE, by the names of the 2IY3 kernel's own table (0x806b50f0:
 * GE/FE PHY, Fiber 1G, SGMII PHY, SGMII MAC, HiSGMII PHY, HiSGMII MAC,
 * 2500BaseX, SGMII Force). 0 turns the SerDes off, so it has no name
 * here. auto is no mode: the search picks one (sds.h). */
const char *const en_sds_mode[] = { "1000base-x",  "sgmii-phy",   "sgmii-mac",
				    "hisgmii-phy", "hisgmii-mac", "2500base-x",
				    "sgmii-force", "auto",        NULL };

int sds_forced(int mode)
{
	return mode >= 4 && mode <= 7;
}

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
 * after rtkbosa.sh and insdrv.sh. sfpapp, which stock starts next, only handles the host's in-band LOID set, factory
 * reset and LOID auth status query, and stays out; odi daemon takes
 * its user app 5 (pass_sfp_app). */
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

static int rg_sync(const struct hw *h, const char *pfx, FILE *o)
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

/* ---- RG ---- */

const char *rt_rg_vlan_use(long long vid)
{
	switch (vid) {
	case RT_RG_VLAN_PROTO_BLOCK: return "RG's protocol-block VLAN";
	case RT_RG_VLAN_CPU: return "RG's CPU VLAN";
	case RT_RG_VLAN_CPU_SVLAN: return "RG's CPU SVLAN";
	case RT_RG_VLAN_BIND_INTERNET: return "RG's bind-internet VLAN";
	case RT_RG_LAN_VLAN: return "the untagged LAN interface's VLAN";
	default: break;
	}
	if (vid >= RT_RG_VLAN_BIND_OTHER && vid <= RT_RG_VLAN_BIND_OTHER + RT_RG_BIND_LAN_OFFSET)
		return "in RG's bind range";
	return NULL;
}

/* RG (the Realtek "Rome Gateway" engine in this kernel) decides what
 * reaches the CPU: with no LAN interface it answers ARP for br0's
 * address and drops the IP traffic. These three steps are stock's
 * (docs/models/dfp-34x-2iy3/management.md, "RG init and the LAN interface"); every
 * value is stock's factory default (configd's key table, PON_MODE from
 * config_default_hs.xml), or comes from the config where stock takes
 * it from the MIB. */

/* Stock rc3 initRGapi -> libmib Init_rg_api (2IY3 3714c), with the MIB
 * defaults MP_MODE 4 (& 4: IGMP snooping 1), MAC_BASED_TAG_DECISION 1,
 * PON_MODE 1 (GPON; stock's startup skips its own second Init_rg_api
 * for it, 402408), FWD_CPU_VLAN_ID 4001, FWD_CPU_SVLAN_ID 4002,
 * FWD_PROTO_BLOCK_VLAN_ID 4000, FWD_BIND_INTERNET_VLAN_ID 4005 and
 * FWD_BIND_OTHER_VLAN_ID 4012. Word 0 is 0x70000000. */
static int step_rg_init(const struct hw *h, FILE *o)
{
	static const struct rt_rg_init p = { 1, 1, 1, 0, 4001, 4002, 4000, 4005, 4012 };
	uint8_t buf[RT_BUF_MAX];
	char e[48];
	int rc;

	rt_enc_rg_init(buf, &p);
	if (!(rc = rt_do_rg(&h->rt, RT_RG_INIT_SET, buf)))
		return 0;
	fprintf(o, "odi init:   rtk_rg_initParam_set failed: %s\n", rt_strerr(rc, e, sizeof(e)));
	return 1;
}

/* A device's MAC: the one odi set for br0, else the kernel's for dev
 * (/sys/class/net/<dev>/address). */
static int dev_mac(const struct hw *h, const unsigned char *set, const char *path,
		   unsigned char mac[6])
{
	char s[32];
	long n;

	if (set) {
		memcpy(mac, set, 6);
		return 0;
	}
	n = h->read_file(h->ctx, path, s, sizeof(s) - 1);
	if (n < 17)
		return -1;
	s[17] = 0;
	return parse_mac(s, mac);
}

/* Init_rg_api's control-packet ACLs (2IY3 libmib: 37474
 * assign_loopback_detect_to_high_queue, 37484 RTK_RG_Control_Packet_
 * Ingress_ACL_Rule_set 2f408, 37494 ..._Egress_ACL_Rule_set 2d0bc).
 * Every one is action QoS: it sets the internal priority (7) or a share
 * meter, and none traps, drops or permits. odi adds, byte for byte and
 * in stock's order, the ones whose packets exist on this bridge: ARP
 * to the stick (its MAC, broadcast) from the LAN port, DHCP, DHCPv6
 * (metered, then priority), the IPv6 solicited-node and all-nodes
 * multicast from the PON, PPPoE discovery and session from the LAN and
 * PON ports, and ARP the CPU sends. The rest match packets nothing here
 * sends or receives; docs/models/dfp-34x-2iy3/management.md ("Control-packet ACLs")
 * lists each with the reason. */
#define RG_ACL_LAN (1u << RT_PORT_LAN)
#define RG_ACL_PON (1u << RT_PORT_PON) /* RG_get_wan_phyPortMask */
#define RG_ACL_CPU 0x8u
#define RG_ACL_WEIGHT 400
/* the DHCPv6 rules' share meter: rtk_rg_shareMeter_set(14, 80, 1)
 * (apply.h, the meter map) */
#define RG_ACL_METER METER_ACL
#define RG_ACL_METER_RATE 80

static int acl_add(const struct hw *h, FILE *o, const char *what, const struct rt_rg_acl *a)
{
	uint8_t buf[RT_BUF_MAX];
	char e[48];
	int rc;

	rt_enc_rg_acl(buf, a);
	if (!(rc = rt_do_rg(&h->rt, RT_RG_ACL_ADD, buf)))
		return 0;
	fprintf(o, "odi init:   rtk_rg_aclFilterAndQos_add (%s) failed: %s\n", what,
		rt_strerr(rc, e, sizeof(e)));
	return 1;
}

/* The fields every stock rule shares: QoS, priority 7, weight 400. */
static void acl_prio(struct rt_rg_acl *a, uint32_t hi, uint32_t lo, uint32_t ports)
{
	memset(a, 0, sizeof(*a));
	a->fields_hi = hi;
	a->fields_lo = lo;
	a->weight = RG_ACL_WEIGHT;
	a->port_mask = ports;
	a->action = RT_ACL_QOS;
	a->qos_actions = RT_ACL_QOS_PRIORITY;
	a->priority = 7;
}

static void acl_eth(struct rt_rg_acl *a, uint32_t hi, uint32_t ports, uint32_t type)
{
	acl_prio(a, hi, RT_ACL_F_INGRESS_PORT | RT_ACL_F_ETHERTYPE, ports);
	a->ethertype = type;
	a->ethertype_mask = 0xffff;
}

/* DHCPv6 between ports sport and dport (546 client, 547 server); the
 * metered pair has the meter in place of the priority. */
static void acl_dhcp6(struct rt_rg_acl *a, uint16_t sport, uint16_t dport, int metered)
{
	acl_prio(a, RT_ACL_FH_IPV6_TAGIF,
		 RT_ACL_F_INGRESS_PORT | RT_ACL_F_ETHERTYPE | RT_ACL_F_SPORT | RT_ACL_F_DPORT,
		 RG_ACL_LAN | RG_ACL_PON);
	a->ethertype = 0x86dd;
	a->sport_lo = a->sport_hi = sport;
	a->dport_lo = a->dport_hi = dport;
	a->ipv6_tagif = 1;
	if (metered) {
		a->qos_actions = RT_ACL_QOS_SHARE_METER;
		a->share_meter = RG_ACL_METER;
		a->priority = 0;
	}
}

/* ICMPv6 to an IPv6 destination with its mask, from the PON: stock
 * libmib sets the destination and IPv6 bits (0x90, 2IY3 2ee5c), then
 * INGRESS_L4_ICMPV6 (0x100, 2ee7c), so only ICMPv6 (neighbour
 * discovery) to these groups is prioritised, not all IPv6 to them. */
static void acl_dip6(struct rt_rg_acl *a, const uint8_t dip[16], const uint8_t mask[16])
{
	acl_prio(a, RT_ACL_FH_DIP6 | RT_ACL_FH_IPV6_TAGIF | RT_ACL_FH_ICMPV6, RT_ACL_F_INGRESS_PORT,
		 RG_ACL_PON);
	memcpy(a->dip6, dip, 16);
	memcpy(a->dip6_mask, mask, 16);
	a->ipv6_tagif = 1;
}

static int step_rg_acls(const struct hw *h, FILE *o, const unsigned char *macp)
{
	static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	/* ff02::1:ff00:0/104 and ff02::1/128 (2IY3 libmib 44580, 44550) */
	static const uint8_t sn[16] = { 0xff, 0x02, [11] = 1, [12] = 0xff };
	static const uint8_t sn_mask[16] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
					     0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	static const uint8_t all[16] = { 0xff, 0x02, [15] = 1 };
	static const uint8_t all_mask[16] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
					      0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	struct rt_rg_acl a;
	uint8_t buf[RT_BUF_MAX];
	unsigned char mac[6];
	char e[48];
	int rc, fails = 0;

	/* ingress: ARP from the LAN port to the stick's MAC, then to
	 * broadcast (stock: ELAN_MAC_ADDR; odi: br0's, as it will be) */
	acl_eth(&a, 0, RG_ACL_LAN, 0x0806);
	a.fields_lo |= RT_ACL_F_DMAC;
	memcpy(a.dmac_mask, bcast, 6);
	if (dev_mac(h, macp, "/sys/class/net/eth0/address", mac)) {
		fprintf(o, "odi init:   eth0's MAC unknown: ARP to the stick not prioritised; "
			   "failed\n");
		fails++;
	} else {
		memcpy(a.dmac, mac, 6);
		fails += acl_add(h, o, "ARP to the stick", &a);
	}
	memcpy(a.dmac, bcast, 6);
	fails += acl_add(h, o, "ARP broadcast", &a);
	/* DHCP, IPv4 UDP: stock sets the source-port bit with 67..68 in the
	 * destination range (2f8c4..), so the rule matches source port 0;
	 * kept as stock has it */
	acl_prio(&a, RT_ACL_FH_IPV4_TAGIF, RT_ACL_F_INGRESS_PORT | RT_ACL_F_UDP | RT_ACL_F_SPORT,
		 RG_ACL_LAN | RG_ACL_PON);
	a.dport_lo = 67;
	a.dport_hi = 68;
	a.ipv4_tagif = 1;
	fails += acl_add(h, o, "DHCP", &a);
	/* DHCPv6 server to client and back: metered, then priority 7 */
	rt_enc_rg_meter(buf, RG_ACL_METER, RG_ACL_METER_RATE, 1);
	if ((rc = rt_do_set(&h->rt, RT_RG_METER_SET, buf))) {
		fprintf(o, "odi init:   rtk_rg_shareMeter_set %d failed: %s\n", RG_ACL_METER,
			rt_strerr(rc, e, sizeof(e)));
		fails++;
	}
	acl_dhcp6(&a, 547, 546, 1);
	fails += acl_add(h, o, "DHCPv6 to the client, metered", &a);
	acl_dhcp6(&a, 546, 547, 1);
	fails += acl_add(h, o, "DHCPv6 to the server, metered", &a);
	acl_dhcp6(&a, 547, 546, 0);
	fails += acl_add(h, o, "DHCPv6 to the client", &a);
	acl_dhcp6(&a, 546, 547, 0);
	fails += acl_add(h, o, "DHCPv6 to the server", &a);
	/* neighbour discovery from the PON: ICMPv6 to the solicited-node
	 * and all-nodes groups */
	acl_dip6(&a, sn, sn_mask);
	fails += acl_add(h, o, "ICMPv6 to solicited-node multicast", &a);
	acl_dip6(&a, all, all_mask);
	fails += acl_add(h, o, "ICMPv6 to all-nodes", &a);
	/* PPPoE discovery, then session (stock also sets the IPv4 and IPv6
	 * tagif bits with both values 0: not IP) */
	acl_eth(&a, 0, RG_ACL_LAN | RG_ACL_PON, 0x8863);
	fails += acl_add(h, o, "PPPoE discovery", &a);
	acl_eth(&a, RT_ACL_FH_IPV4_TAGIF | RT_ACL_FH_IPV6_TAGIF, RG_ACL_LAN | RG_ACL_PON, 0x8864);
	fails += acl_add(h, o, "PPPoE session", &a);
	/* egress: ARP the CPU sends */
	acl_eth(&a, 0, RG_ACL_CPU, 0x0806);
	fails += acl_add(h, o, "ARP from the stick", &a);
	return fails != 0;
}

/* Stock Init_RG_ELan's VLAN: it writes LAN_VLAN_ID1 = 4009 into the MIB
 * and into the interface on every boot (2IY3 367cc, 36aa0, 36ac0). The
 * host port is an untagged member. It is not private to RG: in bridge
 * mode pf_rg's omci_MaintainVlanTable adds the PON port to every VLAN
 * RG already has, 4009 too (it skips only 4002 and 4008). */
#define RG_LAN_VLAN RT_RG_LAN_VLAN
/* The LAN (host) port, plus 0x18 (CPU port 3 and port 4) as stock adds
 * them (36b20). Untagged: the LAN port and, as stock leaves it, the CPU
 * port. Startup calls Init_RG_ELan(0, 0) (402420), then on every normal
 * boot Init_RG_ELan(1, 1) (402d1c), which deletes the interfaces and
 * adds them again with the CPU port untagged too (36b30). On
 * management.vlan nothing is untagged: br0.<vid> needs the tag. */
#define RG_LAN_PORTS (1u << RT_PORT_LAN)
#define RG_EXTRA_PORTS 0x18u
#define RG_UNTAG_PORTS (RG_LAN_PORTS | RG_ACL_CPU)
/* management.address and up to 4 extra addresses */
#define RG_LAN_MAX 5

/* Once the OLT has given it rules, pf_rg.ko has written nearly every VID
 * with rtk_rg_cvlan_add, 4009 too, and lanInterface_add refuses a VLAN so
 * written. An interface_del deletes its VLAN with it, so an address
 * changes live on the VLAN it is on; with no interface on 4009 (the first
 * extra address beside a management.vlan) pf_rg's 4009 is in the way.
 * free4009: no LAN interface is on 4009, so what pf_rg wrote there can go
 * first, as an interface_del there does. Never another VID: it may be the
 * service's, which is why management.vlan waits for a boot, where the
 * interface comes before pf_rg's rules. */
static int rg_lan_add(const struct hw *h, FILE *o, const char *pfx, const unsigned char mac[6],
		      const char *cidr, int vlan, int free4009, int32_t *idx, int *n)
{
	struct rt_rg_lan c;
	uint8_t buf[RT_BUF_MAX];
	unsigned long a;
	int32_t got;
	char e[48];
	int p, rc, i, dup = 0;

	if (parse_cidr(cidr, &a, &p)) {
		fprintf(o, "%sRG LAN interface for %s: not an address; failed\n", pfx, cidr);
		return 1;
	}
	memset(&c, 0, sizeof(c));
	/* LAN_IP_VERSION1 = 2 (v4 and v6) as stock; with no IPv6 address
	 * the v6 fields stay 0 */
	c.ip_version = 2;
	memcpy(c.gmac, mac, 6);
	c.ip = (uint32_t)a;
	c.mask = p ? (uint32_t)(0xffffffffu << (32 - p)) : 0;
	c.port_mask = RG_LAN_PORTS | RG_EXTRA_PORTS;
	c.untag_mask = vlan ? 0 : RG_UNTAG_PORTS;
	c.vlan = vlan ? (uint32_t)vlan : RG_LAN_VLAN;
	c.vlan_pri = -1;
	c.mtu = 1500;
	rt_enc_rg_lan(buf, &c, -1);
	rc = rt_do_rg(&h->rt, RT_RG_LAN_ADD, buf);
	if (rc == RT_RG_ERR_USED_BY_CVLAN && !vlan && free4009) {
		rt_enc_rg_cvlan_del(buf, RG_LAN_VLAN);
		if ((rc = rt_do_set(&h->rt, RT_RG_CVLAN_DEL, buf))) {
			fprintf(o, "%srtk_rg_cvlan_del %d failed: %s\n", pfx, RG_LAN_VLAN,
				rt_strerr(rc, e, sizeof(e)));
			return 1;
		}
		rt_enc_rg_lan(buf, &c, -1);
		rc = rt_do_rg(&h->rt, RT_RG_LAN_ADD, buf);
	}
	if (rc) {
		fprintf(o, "%srtk_rg_lanInterface_add %s vlan %u failed: %s\n", pfx, cidr, c.vlan,
			rt_strerr(rc, e, sizeof(e)));
		return 1;
	}
	/* RG answers an add that matches a live interface in everything but
	 * the address (IP version, MAC, ports, VLAN, priority, IVL) with
	 * that interface's index, the address added to it as another
	 * subnet; one interface_del of the index removes every subnet. So
	 * an index is recorded once. */
	got = rt_dec_rg_lan_idx(buf);
	for (i = 0; i < *n; i++)
		dup |= idx[i] == got;
	if (!dup)
		idx[(*n)++] = got;
	fprintf(o, "%sRG LAN interface %d: %s, vlan %u, %s%s\n", pfx, (int)got, cidr, c.vlan,
		vlan ? "tagged on the host port" : "untagged on the host port",
		dup ? ", another subnet" : "");
	return 0;
}

/* The indices in P_RGLAN, one per line (stock: /var/rg_lan_inf_idx). */
static int rg_lan_load(int32_t *idx, int cap)
{
	char line[32];
	FILE *f = fopen(odi_path(P_RGLAN), "r");
	int n = 0;

	if (!f)
		return 0;
	while (n < cap && fgets(line, sizeof(line), f))
		if (line[0] >= '0' && line[0] <= '9')
			idx[n++] = (int32_t)str_num(line, 0, INT32_MAX);
	fclose(f);
	return n;
}

static int rg_lan_save(const int32_t *idx, int n)
{
	char t[RG_LAN_MAX * 2 * 12];
	size_t o = 0;
	int i;

	if (!n)
		return unlink(odi_path(P_RGLAN)) < 0 && errno != ENOENT ? -1 : 0;
	for (i = 0; i < n; i++)
		o += (size_t)snprintf(t + o, sizeof(t) - o, "%d\n", (int)idx[i]);
	return atomic_write(odi_path(P_RGLAN), t, o) < 0 ? -1 : 0;
}

/* Stock startup -> Init_RG_ELan (402420), which first deletes the LAN
 * interfaces an earlier call added (RG_Del_All_LAN_Interfaces, libmib
 * 334f0: rtk_rg_interface_del for each index in /var/rg_lan_inf_idx),
 * then adds one, LAN_IP_ADDR, and records its index. odi does the same
 * with P_RGLAN, and adds one interface for every address that must
 * reach the CPU: management.address (tagged on management.vlan if that
 * is set, else untagged), then each of management.extra_addresses,
 * untagged. A second subnet on a VLAN goes in with replace_subnet 0,
 * which diag's help calls "add new subnet": RG adds it to the interface
 * already on that VLAN and answers that interface's index, and deleting
 * the index removes every subnet on it, so the list holds each index
 * once (a second delete of an index answers RT_ERR_RG_INVALID_PARAM).
 * An interface whose delete fails stays recorded, so the next call
 * tries it again. */
static int rg_lan_set(const struct hw *h, const struct cfg *c, int vlan, const unsigned char *macp,
		      const char *pfx, FILE *o)
{
	/* now[i] is written before it is read: n counts what is set */
	int32_t old[RG_LAN_MAX * 2], now[RG_LAN_MAX * 2] = { 0 };
	uint8_t buf[RT_BUF_MAX];
	unsigned char mac[6];
	char e[48];
	int k = K("management.extra_addresses"), nold = rg_lan_load(old, RG_LAN_MAX * 2), n = 0;
	int fails = 0, i, rc, free4009;
	unsigned x;

	for (i = 0; i < nold; i++) {
		rt_enc_rg_intf_del(buf, old[i]);
		if ((rc = rt_do_set(&h->rt, RT_RG_INTF_DEL, buf))) {
			fprintf(o, "%srtk_rg_interface_del %d failed: %s\n", pfx, (int)old[i],
				rt_strerr(rc, e, sizeof(e)));
			if (n < RG_LAN_MAX)
				now[n++] = old[i];
			fails++;
		} else {
			fprintf(o, "%sRG LAN interface %d deleted\n", pfx, (int)old[i]);
		}
	}
	free4009 = !fails;
	if (dev_mac(h, macp, "/sys/class/net/br0/address", mac)) {
		fprintf(o, "%sbr0's MAC unknown: RG LAN interface not added; failed\n", pfx);
		fails++;
	} else {
		fails += rg_lan_add(h, o, pfx, mac, cfg_str(c, K("management.address")), vlan,
				    free4009, now, &n);
		for (x = 0; x < cfg_list_n(c, k); x++)
			fails += rg_lan_add(h, o, pfx, mac, cfg_list_item(c, k, x), 0,
					    free4009 && vlan && !x, now, &n);
	}
	if (rg_lan_save(now, n)) {
		fprintf(o, "%s%s: %s\n", pfx, odi_path(P_RGLAN), strerror(errno));
		fails++;
	}
	return fails;
}

/* rg_lan_set, and what it takes from the host port put back.
 * What a LAN interface's delete and add take from the host port once
 * pf_rg.ko has the OLT's rules (2IY3 kernel; pf_rg writes neither back
 * before the rules change again):
 * - the PON port's membership of the interface's VLAN. The delete clears
 *   the VLAN's entry and the add makes it with RG_LAN_PORTS |
 *   RG_EXTRA_PORTS, without the PON port pf_rg had added. Untagged
 *   frames from the host are on that VLAN when an OLT rule takes them.
 * - the LAN port's PVID. RG sets it, and the CPU port's, to the
 *   interface's VLAN (802064d0). pf_rg starts from the CPU port's and
 *   moves it to an OLT rule's VID, so only one that differs from the CPU
 *   port's is put back: the other is RG's own choice.
 * Also after a failed add, so that a rollback, which comes through here
 * again, starts from the same PVID. */
int board_lan_apply(const struct hw *h, const struct cfg *c, int vlan, const char *pfx, FILE *o)
{
	const int vids[2] = { vlan ? vlan : RG_LAN_VLAN, RG_LAN_VLAN };
	int nv = vlan && cfg_list_n(c, K("management.extra_addresses")) ? 2 : 1;
	uint32_t lan, cpu;
	int fails, rc, i;
	char e[48];

#ifdef ODI_DEBUG
	/* skip-rg: odi init made no RG calls */
	if (dbg_skip_rg()) {
		fprintf(o, "%sdebug: skip-rg: the RG LAN interfaces left alone\n", pfx);
		return 0;
	}
#endif
	if ((rc = rt_pvid_get(&h->rt.ro, RT_PORT_LAN, &lan)) ||
	    (rc = rt_pvid_get(&h->rt.ro, RT_PORT_CPU, &cpu))) {
		fprintf(o, "%sPVID not read: %s; RG LAN interfaces left alone; failed\n", pfx,
			rt_strerr(rc, e, sizeof(e)));
		return 1;
	}
	fails = rg_lan_set(h, c, vlan, NULL, pfx, o);
	for (i = 0; i < nv; i++) {
		rc = rt_rg_cvlan_join(&h->rt, vids[i], 1u << RT_PORT_PON);
		/* no such VLAN: its add failed, and said so */
		if (!rc || rc == RT_RG_ERR_NO_VLAN)
			continue;
		fprintf(o, "%sPON port not added to VLAN %d: %s\n", pfx, vids[i],
			rt_strerr(rc, e, sizeof(e)));
		fails++;
	}
	if (lan != cpu && (rc = rt_pvid_set(&h->rt, RT_PORT_LAN, lan))) {
		fprintf(o, "%sLAN port's PVID %u not put back: %s\n", pfx, lan,
			rt_strerr(rc, e, sizeof(e)));
		fails++;
	}
	return fails;
}

/* Stock startup -> RTK_RG_gatewayService_add (40243c; libmib 2dd2c):
 * ports 53, 123, 5060 and 67, type 1, so that RG hands their packets
 * to the kernel. odi registers the two its own clients use, DNS and
 * NTP; it runs no SIP and no DHCP. */
static int step_rg_gwsvc(const struct hw *h, FILE *o)
{
	static const unsigned ports[] = { 53, 123 };
	uint8_t buf[RT_BUF_MAX];
	char e[48];
	unsigned k;
	int rc, fails = 0;

	for (k = 0; k < sizeof(ports) / sizeof(ports[0]); k++) {
		rt_enc_rg_gwsvc(buf, ports[k], 1);
		if (!(rc = rt_do_rg(&h->rt, RT_RG_GWSVC_ADD, buf)))
			continue;
		fprintf(o, "odi init:   rtk_rg_gatewayServicePortRegister_add port %u failed: %s\n",
			ports[k], rt_strerr(rc, e, sizeof(e)));
		fails++;
	}
	return fails != 0;
}

/* The management trap: one RG ACL that sends frames from the LAN port
 * to br0's MAC to the protocol stack, whatever the VLAN pf_rg's
 * omci_MaintainVlanTable moves the port's untagged ingress to or the
 * meters the OLT's Dot1RateLimiter puts on it (0 kbps on a Calix line).
 * It matches only frames for the stick, so it takes nothing from the
 * PON. Its weight is above stock's control-packet rules (400). Action 4
 * (trap to the protocol stack) by default; 2 is the plain trap. Which
 * one reaches Linux only a stick can show, so the debug build reads it
 * from <config dir>/odi-debug/trap-action: "2", "4" or "off". ARP to
 * the stick is broadcast and does not match: RG hands ARP for a LAN
 * interface address to the stack itself (pin.h) once the LAN port's
 * broadcast meter lets it through. With the omci rate limiter and
 * libomci_mib patches mounted (rl_sync, lm_sync) that meter takes
 * max(CIR,PIR), not 0 kbps from a PIR-only limit, so the router needs
 * no static ARP entry. Only a boot whose odi init says one of those
 * patches is not mounted runs the stock limiter; on a Calix line that
 * leaves a 0-kbps broadcast meter that drops the router's ARP, and
 * only then does a static entry matter (docs/olts/calix-axos.md). */
#define MGMT_TRAP_WEIGHT 500

int mgmt_trap_action(const char *path)
{
	char s[16];
	size_t n;
	FILE *f;

	if (!path || !(f = fopen(path, "r")))
		return RT_ACL_TRAP_TO_PS;
	n = fread(s, 1, sizeof(s) - 1, f);
	fclose(f);
	s[n] = 0;
	s[strcspn(s, " \t\r\n")] = 0;
	if (!strcmp(s, "2"))
		return RT_ACL_TRAP;
	if (!strcmp(s, "off"))
		return -1;
	return RT_ACL_TRAP_TO_PS;
}

static int trap_action(void)
{
#ifdef ODI_DEBUG
	char p[512];

	snprintf(p, sizeof(p), "%s/odi-debug/trap-action", odi_path(P_CFGDIR));
	return mgmt_trap_action(p);
#else
	return mgmt_trap_action(NULL);
#endif
}

static void trap_rule(struct rt_rg_acl *a, const unsigned char mac[6], int action)
{
	memset(a, 0, sizeof(*a));
	a->fields_lo = RT_ACL_F_INGRESS_PORT | RT_ACL_F_DMAC;
	a->weight = MGMT_TRAP_WEIGHT;
	a->port_mask = RG_ACL_LAN;
	memcpy(a->dmac, mac, 6);
	memset(a->dmac_mask, 0xff, 6);
	a->action = (uint32_t)action;
}

static int step_mgmt_trap(const struct hw *h, FILE *o, const unsigned char *macp)
{
	struct rt_rg_acl a;
	unsigned char mac[6];
	int act = trap_action();

	if (act < 0) {
		fprintf(o, "odi init:   management trap: off (odi-debug/trap-action)\n");
		return 0;
	}
	if (dev_mac(h, macp, "/sys/class/net/br0/address", mac)) {
		fprintf(o, "odi init:   br0's MAC unknown: management trap not added; failed\n");
		return 1;
	}
	trap_rule(&a, mac, act);
	if (acl_add(h, o, "management trap", &a))
		return 1;
	fprintf(o,
		"odi init:   management trap: LAN port -> %02x:%02x:%02x:%02x:%02x:%02x to the "
		"CPU (action %d)\n",
		mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], act);
	return 0;
}

#define RG_ACL_WALK 1024 /* RG ACL entries a check looks through */

/* RG's ACL table, walked with rtk_rg_aclFilterAndQos_find from index 0
 * (it answers the rule at the index asked or the next one, an error
 * past the last): the index of the first rule with want's filter bits
 * (fields_lo, at least), port mask and action, and its ethertype and
 * DMAC when want filters on them; -1 none. */
static int32_t rg_acl_find(const struct rtio *rt, const struct rt_rg_acl *want)
{
	uint8_t buf[RT_BUF_MAX];
	struct rt_rg_acl a;
	int32_t idx = 0, got;
	int n;

	for (n = 0; n < RG_ACL_WALK; n++) {
		rt_enc_rg_acl_find(buf, idx);
		if (rt_do_get(rt, RT_RG_ACL_FIND, buf))
			return -1;
		if ((got = rt_dec_rg_acl_idx(buf)) < idx)
			return -1;
		rt_dec_rg_acl(buf, &a);
		if ((a.fields_lo & want->fields_lo) == want->fields_lo &&
		    a.port_mask == want->port_mask && a.action == want->action &&
		    (!(want->fields_lo & RT_ACL_F_ETHERTYPE) || a.ethertype == want->ethertype) &&
		    (!(want->fields_lo & RT_ACL_F_DMAC) || !memcmp(a.dmac, want->dmac, 6)))
			return got;
		if (!rt_walk_next(got, &idx))
			return -1;
	}
	return -1;
}

/* Whether RG's ACL table holds the rule. */
static int trap_present(const struct hw *h, const struct rt_rg_acl *want)
{
	return rg_acl_find(&h->rt.ro, want) >= 0;
}

#ifdef ODI_DEBUG
int mgmt_trap_present(const struct hw *h)
{
	struct rt_rg_acl a;
	unsigned char mac[6];
	int act = trap_action();

	if (act < 0 || dev_mac(h, NULL, "/sys/class/net/br0/address", mac))
		return -1;
	trap_rule(&a, mac, act);
	return trap_present(h, &a);
}
#endif

int mgmt_trap_check(const struct hw *h, FILE *o)
{
	struct rt_rg_acl a;
	unsigned char mac[6];
	int act = trap_action();

	if (act < 0)
		return 0;
	if (dev_mac(h, NULL, "/sys/class/net/br0/address", mac))
		return -1;
	trap_rule(&a, mac, act);
	if (trap_present(h, &a))
		return 0;
	fprintf(o, "odi daemon: the management trap is gone from RG; adding it again\n");
	return acl_add(h, o, "management trap", &a) ? -1 : 1;
}

/* RG, in stock's order: rc3's initRGapi (Init_rg_api: 371fc flood2CPU,
 * 37358 initParam_set, 373c4 port_range, 37428 proc_to_pipe, 37448 storm
 * control, 37474..37494 the control-packet ACLs). */
int board_rg(const struct hw *h, const struct cfg *c, const unsigned char *macp, FILE *o)
{
	int fails = 0;

	init_step_start(o, "RG");
#ifdef ODI_DEBUG
	/* Debug build: odi-debug/skip-rg boots without RG, to test it: no
	 * /proc/rg writes, no RG calls (initParam_set, the control-packet
	 * ACLs and their share meter here; the LAN interface, the gateway
	 * service ports and the management trap in board_mgmt; the learning
	 * limit; the daemon's trap check), no pf_rg.ko (board_drivers). Storm
	 * control is the switch's. */
	if (dbg_skip_rg()) {
		fprintf(
		    o,
		    "odi init:   debug: skip-rg: no /proc/rg writes, no RG calls, no pf_rg.ko\n");
		return apply_storm(c, &h->rt, o) != 0;
	}
#endif
	fails += init_wproc(h, o, "/proc/rg/layer2LookupMissFlood2CPU", "1");
	fails += step_rg_init(h, o);
	fails += init_wproc(h, o, "/proc/rg/port_range_used_by_ps", "10000 12000");
	fails += init_wproc(h, o, "/proc/rg/proc_to_pipe", "1");
	fails += apply_storm(c, &h->rt, o) != 0;
	fails += step_rg_acls(h, o, macp);
	return fails;
}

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

void board_laser_driver(const struct hw *h, FILE *o)
{
	char *argv[] = { exec_arg("/bin/sh"), exec_arg(LASER_SH), NULL };
	int rc;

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

/* rc3's insdrv.sh: omcidrv.ko, pf_rg.ko. */
int board_drivers(const struct hw *h, int safe, FILE *o)
{
	int r, fails = 0;

	init_step_start(o, "OMCI driver");
	if ((r = h->insmod(h->ctx, ODI_MODDIR "/omcidrv.ko")))
		fails += init_bad(o, "insmod omcidrv.ko", r);
#ifdef ODI_DEBUG
	if (dbg_skip_rg())
		return fails;
#endif
	/* the patched copy, but the stock module in safe mode */
	if (!safe)
		fails += rg_sync(h, "odi init:   ", o) != 0;
	if ((r = h->insmod(h->ctx, ODI_MODDIR "/pf_rg.ko")))
		fails += init_bad(o, "insmod pf_rg.ko", r);
	return fails;
}

/* Stock startup: the RG LAN interface (402420), the gateway service ports
 * (40243c); then odi's management trap. */
int board_mgmt(const struct hw *h, const struct cfg *c, int vlan, const unsigned char *macp, FILE *o)
{
	int fails;

#ifdef ODI_DEBUG
	if (dbg_skip_rg())
		return 0;
#endif
	fails = rg_lan_set(h, c, vlan, macp, "odi init:   ", o);
	fails += step_rg_gwsvc(h, o);
	fails += step_mgmt_trap(h, o, macp);
	return fails;
}

/* switch.learning_limit. RG learns the LAN port's MACs in software
 * (rtdrv.h, rt_enc_rg_salimit_set), so the limit is RG's: beyond it RG
 * drops frames from new MACs, the only action it takes. Setting it
 * clears the MACs RG learnt on the port. 0 leaves RG's default, none,
 * at boot, and puts it back when a limit is taken off. */
int apply_l2(const struct cfg *from, const struct cfg *to, const struct rtio_rw *rt, FILE *out)
{
	long long lim = cfg_int(to, K("switch.learning_limit"));
	uint8_t buf[RT_BUF_MAX];
	char e[48];
	int rc;

	if ((from && cfg_key_equal(from, to, K("switch.learning_limit"))) || (!from && !lim))
		return 0;
	rt_enc_rg_salimit_set(buf, RT_PORT_LAN, lim ? (int32_t)lim : RT_RG_SA_UNLIMITED);
	if ((rc = rt_do_set(rt, RT_RG_SALIMIT_SET, buf))) {
		fprintf(out, "  rtk_rg_softwareSourceAddrLearningLimit_set failed: %s\n",
			rt_strerr(rc, e, sizeof(e)));
		return -1;
	}
	if (lim)
		fprintf(out, "  learning limit %lld on lan, then drop\n", lim);
	else
		fprintf(out, "  learning limit off on lan\n");
	return 0;
}

int l2_drift(const struct cfg *c, const struct rtio *ro)
{
	long long lim = cfg_int(c, K("switch.learning_limit"));
	uint8_t buf[RT_BUF_MAX];
	uint32_t act;
	int32_t got;

	if (!lim)
		return 0;
	rt_enc_rg_salimit_get(buf, RT_PORT_LAN);
	if (rt_do_get(ro, RT_RG_SALIMIT_GET, buf))
		return -1;
	rt_dec_rg_salimit(buf, &got, &act);
	return got != (int32_t)lim || act != RT_RG_SA_DROP;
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

/* Stock 2IY3 startup's last switch writes, after the laser pins and
 * /proc/power_flag: system("/bin/diag l2-table set lookup-miss port 2
 * ip-mcast action flood-in-vlan"), then port 0 (402f34, 402f48;
 * strings at 0x3b08, 0x3b50). Its diag handler (4ed9b8) maps ip-mcast
 * to lookup-miss type 0 and flood-in-vlan to action 0 (forward, which
 * floods in the VLAN), and calls rtk_l2_portLookupMissAction_set(port,
 * 0, 0). It keeps unknown IPv4 multicast flowing through the bridge: RG's
 * init sets it to drop (kernel 8020a0cc). The 2C3's startup does something
 * else (port 2 only, tied to its igmpd snooping setting), so this is
 * the 2IY3's. */
int board_switch_last(const struct hw *h, FILE *o)
{
	static const int ports[] = { RT_PORT_PON, RT_PORT_LAN };
	uint8_t buf[RT_BUF_MAX];
	char e[48];
	unsigned k;
	int rc, fails = 0;

	for (k = 0; k < sizeof(ports) / sizeof(ports[0]); k++) {
		rt_enc_l2_lmiss_set(buf, ports[k], RT_LMISS_IPMC, RT_ACTION_FORWARD);
		if (!(rc = rt_do_set(&h->rt, RT_L2_LMISS_SET, buf)))
			continue;
		fprintf(o,
			"odi init:   rtk_l2_portLookupMissAction_set port %d ip-mcast failed: %s\n",
			ports[k], rt_strerr(rc, e, sizeof(e)));
		fails++;
	}
	return fails != 0;
}
