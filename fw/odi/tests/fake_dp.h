/* What fake_hw.c leaves to the forwarding engine's fake, fake_rg.c or
 * fake_rtk.c (the Makefile picks it by MODEL_DATAPATH), and what those use
 * of fake_hw.c. */
#ifndef ODI_FAKE_DP_H
#define ODI_FAKE_DP_H

#include <stddef.h>
#include <stdint.h>

#include "../src/rtdrv.h"

/* The engine's own calls are numbered RT_NCALLS..fake_dp_ncalls-1. */
extern const int fake_dp_ncalls;
const struct rtcall *fake_dp_call(int k);
/* A call that reads or goes both ways: 1 with its result in *rc, or 0 when
 * fake_hw.c answers it. */
int fake_dp_get(int k, uint8_t *b, int *rc);
/* A set, logged and recorded: 0, or the error that ends it. */
int fake_dp_set(int k, const uint8_t *b);
/* A set that worked, for the state it leaves. */
void fake_dp_done(int k, const uint8_t *b);
/* As rt_target() (fake_hw.c), for the engine's own sets. */
int fake_dp_target(int k, const uint8_t *b, char *key, size_t cap);
void fake_dp_insmod(const char *path);
void fake_dp_reset(void);
/* A port's PVID when nothing set it, and the most the switch learns. */
uint32_t fake_dp_pvid(void);
extern const uint32_t fake_dp_learn_max;
/* Whether what restores management for $FAKE_MGMT=m is in place, for an m of
 * the engine's; storm_off: storm control is off on the LAN port. */
int fake_dp_mgmt(const char *m, int storm_off);

/* A line in fake.log and $ODI_FAKE_LOG. */
void fake_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
