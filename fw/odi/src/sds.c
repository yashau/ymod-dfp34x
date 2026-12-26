/* The host SerDes search, its two files and the mode's writes; see sds.h. */
#include "sds.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "hw.h"
#include "reg.h"
#include "rtdrv.h"
#include "util.h"

/* 2.5G first: the common one, then stock boa's order */
const int sds_list[SDS_LIST_N] = { 6, 1, 3, 4, 7 };

const char *const sds_from[SF_N] = { "the 2.5G try", "the mode an earlier boot kept", "the search",
				     "the mode that was linked", "the best of the search" };

int sds_auto_mode(int mode)
{
	int k;

	for (k = 0; k < SDS_LIST_N; k++)
		if (sds_list[k] == mode)
			return 1;
	return 0;
}

int sds_forced(int mode)
{
	return mode >= 4 && mode <= 7;
}

/* The port link says nothing about the host. */
static int blind(const struct sds *s, const struct sds_in *in)
{
	return sds_forced(s->mode) || in->forced;
}

static void step_to(struct sds *s, int mode, int from, int now, int len)
{
	s->mode = mode;
	s->from = from;
	s->state = SS_SEARCH;
	s->at = now;
	s->len = len;
	s->bad = 0;
}

void sds_start(struct sds *s, int try_s, int kept)
{
	memset(s, 0, sizeof(*s));
	s->kept = kept;
	if (kept == 4 || kept == 6 || (kept && !try_s)) {
		step_to(s, kept, SF_KEPT, 0, SDS_STEP_S);
	} else if (try_s) {
		step_to(s, 6, SF_TRY, 0, try_s);
		s->next = kept;
		s->pos = kept ? 0 : 1; /* 6 has just been tried */
	} else {
		step_to(s, 1, SF_LIST, 0, SDS_STEP_S);
		s->pos = 2;
	}
}

void sds_resume(struct sds *s, int mode, int kept, uint64_t base)
{
	memset(s, 0, sizeof(*s));
	s->kept = kept;
	step_to(s, mode, SF_LIST, 0, SDS_STEP_S);
	s->base = base;
}

void sds_written(struct sds *s, uint64_t frames)
{
	s->base = frames;
}

void sds_pause(struct sds *s)
{
	s->paused = 1;
}

/* A count below the base: the counters were reset since. */
uint64_t sds_frames(const struct sds *s, const struct sds_in *in)
{
	if (!in->frames_ok)
		return 0;
	return in->frames >= s->base ? in->frames - s->base : in->frames;
}

/* The mode to hold after a round: the kept one, else 7 (1G hosts without
 * auto-negotiation), 6, 4. */
static int best(const struct sds *s)
{
	static const int order[] = { 7, 6, 4, 1, 3 };
	unsigned k;

	if (s->locked & (1 << s->kept))
		return s->kept;
	for (k = 0; k < sizeof(order) / sizeof(order[0]); k++)
		if (s->locked & (1 << order[k]))
			return order[k];
	return 0;
}

/* The next step: s->next, else the list's next entry, else (the round is
 * over) the hold or the list again. Never the running mode twice. */
static unsigned advance(struct sds *s, int now)
{
	int m = s->next;

	s->next = 0;
	if (m && m != s->mode) {
		step_to(s, m, SF_KEPT, now, SDS_STEP_S);
		return SA_SET;
	}
	if (s->pos < SDS_LIST_N && sds_list[s->pos] == s->mode)
		s->pos++;
	if (s->pos >= SDS_LIST_N) {
		s->pos = 0;
		if ((m = best(s))) {
			unsigned set = m != s->mode ? SA_SET : 0;

			step_to(s, m, SF_HOLD, now, SDS_HOLD_S);
			s->state = SS_HELD;
			s->locked = 0;
			return SA_HOLD | set;
		}
		if (sds_list[0] == s->mode)
			s->pos++;
	}
	step_to(s, sds_list[s->pos++], SF_LIST, now, SDS_STEP_S);
	return SA_SET;
}

/* A new round of the list, after whatever runs now. */
static void round_anew(struct sds *s)
{
	s->next = s->pos = s->locked = 0;
}

static unsigned linked(struct sds *s, const struct sds_in *in)
{
	int gone = in->port == 0;

	if (blind(s, in)) {
		s->bad = in->serdes == 0 ? s->bad + 1 : 0;
		if (s->bad)
			s->up_at = in->now;
		gone |= s->bad >= SDS_LOST_N;
	}
	if (gone) {
		/* A link that did not even last a step proves nothing: the
		 * search goes on from there, or a mode whose link comes and
		 * goes would never let it reach the right one. */
		if (in->now - s->link_at < SDS_STEP_S)
			return SA_LOST | advance(s, in->now);
		round_anew(s);
		step_to(s, s->mode, SF_LOST, in->now, SDS_STEP_S);
		return SA_LOST | SA_SET;
	}
	if (!blind(s, in) && in->port == 1 && in->now - s->flap_at >= SDS_FLAP_S) {
		s->flap_at = in->now;
		if (in->serdes != 1) {
			s->up_at = in->now;
			return SA_FLAP;
		}
	}
	if (in->now - s->up_at >= SDS_KEEP_S && s->kept != s->mode) {
		s->kept = s->mode;
		return SA_KEEP;
	}
	return 0;
}

unsigned sds_step(struct sds *s, const struct sds_in *in)
{
	if (s->paused) {
		s->paused = 0;
		s->up_at = in->now;
		/* In a forced mode another host may be there now, one that
		 * locks the SerDes and waits: its frames must show again.
		 * The mode is written again, for rtk_port_adminEnable_set 1
		 * takes the link out of its MAC force. */
		if (blind(s, in)) {
			if (s->state != SS_SEARCH) {
				round_anew(s);
				s->from = SF_LOST;
			}
			step_to(s, s->mode, s->from, in->now, SDS_STEP_S);
			return SA_SET;
		}
	}
	if (s->state == SS_LINKED)
		return linked(s, in);
	if (in->port == 1 && in->serdes == 1) {
		if (!blind(s, in) || sds_frames(s, in)) {
			s->state = SS_LINKED;
			s->link_at = s->up_at = s->flap_at = in->now;
			s->bad = 0;
			return SA_UP;
		}
		s->locked |= 1 << s->mode;
		s->bad = 0;
	} else if (s->state == SS_HELD && in->serdes != -1 && ++s->bad >= SDS_LOST_N) {
		round_anew(s); /* the quiet host is gone */
		return advance(s, in->now);
	}
	if (in->now - s->at < s->len)
		return 0;
	if (s->state == SS_HELD) /* its own bit in s->locked stays: the list skips it */
		s->next = s->pos = 0;
	return advance(s, in->now);
}

int sds_load(void)
{
	char b[24];
	FILE *f = fopen(odi_path(P_SDS), "r");
	size_t n;
	int m = -1;

	if (!f)
		return errno == ENOENT ? 0 : -1;
	n = fread(b, 1, sizeof(b) - 1, f);
	fclose(f);
	b[n] = 0;
	if (n && b[n - 1] == '\n' && strlen(b) == n) {
		b[n - 1] = 0;
		m = sds_mode_value(b);
	}
	return sds_auto_mode(m) ? m : -1;
}

int sds_save(int mode)
{
	char b[24];
	int n = snprintf(b, sizeof(b), "%s\n", sds_mode_name(mode));

	if (access(odi_path(P_CFGFAIL), F_OK) == 0) {
		errno = ENODEV;
		return -1;
	}
	return atomic_write(odi_path(P_SDS), b, (size_t)n) < 0 ? -1 : 0;
}

int sds_publish(const struct sds *s, long long written_ms)
{
	char b[96];
	int n = snprintf(b, sizeof(b), "%d %d %d %lld %llu\n", s->mode, s->state, s->from,
			 written_ms, (unsigned long long)s->base);

	return atomic_write(odi_path(P_SDSST), b, (size_t)n) < 0 ? -1 : 0;
}

int sds_read(struct sds *s, long long *written_ms)
{
	unsigned long long base;
	long long w;
	char b[96];
	FILE *f = fopen(odi_path(P_SDSST), "r");
	int k;

	memset(s, 0, sizeof(*s));
	if (!f)
		return -1;
	b[0] = 0;
	if (!fgets(b, sizeof(b), f))
		b[0] = 0;
	fclose(f);
	/* NOLINTNEXTLINE(cert-err34-c): odi's own file; every field is checked */
	k = sscanf(b, "%d %d %d %lld %llu", &s->mode, &s->state, &s->from, &w, &base);
	if (k != 5 || !sds_auto_mode(s->mode) || s->state < 0 || s->state >= SS_N || s->from < 0 ||
	    s->from >= SF_N)
		return -1;
	s->base = base;
	*written_ms = w;
	return 0;
}

/* ---- the mode's writes ---- */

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
 * rate). The 2C3 kernel's mode code is the same (docs/design/models.md). */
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
