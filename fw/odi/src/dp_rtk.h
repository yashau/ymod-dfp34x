/* What dp_rtk.c has for dp_rtk_show.c. */
#ifndef ODI_DP_RTK_H
#define ODI_DP_RTK_H

#include <stdio.h>

#include "hw.h"

/* odi's rules to the CPU, a line each: "trap acl <entry> <br0's MAC, or ARP
 * for an address>: there" (", but" what keeps it from matching), "gone",
 * "another rule" (its entry has one), "?" (not read). */
void rtk_traps(const struct hw_ro *h, FILE *out);

#ifdef ODI_DEBUG
/* What brings a frame to the CPU, as the switch has it, into odi init's log. */
void rtk_dbg_switch(const struct hw *h, const char *when, FILE *o);
#endif

#endif
