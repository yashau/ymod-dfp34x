/* The patched vendor files the models have in common, for board_<model>.c
 * and nothing else: a board includes it for the ones it mounts. */
#ifndef ODI_BOARD_PATCHES_H
#define ODI_BOARD_PATCHES_H

#include <stdio.h>
#include <string.h>

#include "hw.h"

/* The image carries patched copies (the model's patches/) under /lib/odi;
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
 * or PBS; pf_rg and pf_rtk make CIR * 8 / 1024 kbps share meters of them and bind
 * the LAN port's unknown-unicast, broadcast and multicast storm control
 * to them. An OLT that sets only PIR (Calix: PIR 3000 bytes/s) gets
 * 0 kbps meters that drop every broadcast from the router (PPPoE PADI,
 * DHCP, ARP). G.988 takes a PIR below the CIR as the CIR, so the limit
 * the OLT asks for is max(CIR, PIR). The image carries a copy patched to
 * pass max(CIR,PIR) and max(CBS,PBS), or the bucket 0x3fff, RG's default,
 * when the OLT gives no burst (fw/models/<model>/patches/rate-limiter-pir.patch);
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

/* Every vlan.mode: omci_app without its clock write
 * (fw/models/<model>/patches/omci-no-settime.patch). Its handler of G.988's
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
 * (fw/models/<model>/patches/olt-no-remote-cmd.patch). Stock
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

#endif
