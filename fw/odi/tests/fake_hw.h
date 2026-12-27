#ifndef ODI_FAKE_HW_H
#define ODI_FAKE_HW_H

#include <stddef.h>

#include "../src/hw.h"

#define FAKE_MAXSETS 64
#define FAKE_MAXLOG 64
#define FAKE_MAXSTATE 128

struct fake {
	struct {
		int call;
		uint8_t buf[RT_BUF_MAX];
	} sets[FAKE_MAXSETS];
	int nsets, ngets;
	char log[FAKE_MAXLOG][512];
	int nlog;
	int nwrites;    /* every logged call, past the log's end too */
	int restarts, reboots;
	int omci_down;
	int set_rc;
	uint32_t meters;
	uint32_t learn_max; /* devinfo learning maximum; 0 = fake_dp_learn_max */
	int nosync, storm_off;
	int steps, slews;
	long long clock_off;
	long long slew_left; /* of the last slew; fake_clock_run() applies it */
	long rate;           /* the rate correction, ppb */
	int rate_sets;
	int pon;        /* ONU state served; 0 = 5 (or $FAKE_PON) */
	int port_down;  /* port 0 admin-disabled */
	uint32_t meter_rate; /* every shared meter's rate; 0 = 1000 (or $FAKE_METER_RATE) */
	int meter_bits; /* every shared meter reads bit mode (0), not packets (1) */
	int storm_idx; /* every port/type's meter index; 0 = 13 (or $FAKE_STORM_IDX) */
	/* the switch state the debug build's ladder (src/ladder.c) changes,
	 * served back by the gets once a set came (the *_set flags);
	 * fake_hw.c's frame_recv answers by it with $FAKE_MGMT */
	int pvid_set[4];
	uint32_t pvid[4];
	int vlan_off;
	int storm_set[4][4];
	uint32_t storm[4][4];
	int pon_reads; /* PON state reads, for $FAKE_PON_AFTER */
	int pon_now; /* the last PON state served */
	int drains5; /* frame reads-until-empty since O5, for $FAKE_MGMT_GRACE */
	/* the last value written to each hardware target (fake_hw.c) */
	struct {
		char key[48];
		uint32_t val;
	} state[FAKE_MAXSTATE];
	int nstate;
};

extern struct fake fake;

struct hw *fake_hw(void);
void fake_reset(void);
/* The call sets[].call names: an enum rt_call or one of the
 * engine's own. */
const struct rtcall *fake_call(int k);
/* s seconds go by for a clock that runs ppb fast on its own (without
 * ODI_FAKE_ROOT). */
void fake_clock_run(long long s, long ppb);
void fake_state_set(const char *key, const void *val, size_t len);
/* 1, with the target in key, if a target both know holds different values */
int fake_state_diff(const struct fake *a, const struct fake *b, char *key, size_t cap);

#endif
