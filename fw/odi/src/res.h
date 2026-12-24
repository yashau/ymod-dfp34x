/* What the stick's resources are used for: memory, CPU, load, uptime,
 * space, processes, for SNMP (ymodResources) and /metrics. One reader,
 * res_get(), feeds both; the parsers are pure functions over the text of
 * this kernel's /proc files (2.6.30, HZ and USER_HZ 100). */
#ifndef ODI_RES_H
#define ODI_RES_H

#include "hw.h"

/* /proc/meminfo; there is no MemAvailable. */
enum { RM_TOTAL, RM_FREE, RM_BUFFERS, RM_CACHED, RM_SRECLAIM, RM_SUNRECLAIM, RM_N };
/* /proc/stat's first line, in its order; steal and guest follow and are
 * always 0 here. */
enum { RC_USER, RC_NICE, RC_SYSTEM, RC_IDLE, RC_IOWAIT, RC_IRQ, RC_SOFTIRQ, RC_N };
/* dropbear: the listener, not its sessions. */
enum { RP_ODI, RP_OMCI, RP_DROPBEAR, RP_N };

/* -1: not known. cs: hundredths of a second. */
struct res {
	long long mem[RM_N];                  /* kB */
	long long load[3];                    /* hundredths; 1, 5 and 15 min */
	long long cpu[RC_N];                  /* cs since boot */
	long long uptime;                     /* cs since boot */
	long long cfg_size, cfg_free;         /* config partition, bytes */
	long long procs;                      /* kernel threads included */
	long long fds;                        /* odi daemon's open descriptors */
	struct {
		long long rss, cpu; /* kB, cs */
	} proc[RP_N];
};

/* The values now, at most a second old: read when asked, never else. For
 * the daemon (odi's own values are the caller's). omci_pid: omci_app's as
 * last seen, or below 1. now: mono_ms(). */
const struct res *res_get(const struct hw *h, int omci_pid, long long now);

/* ---- the parsers ---- */

/* Each takes a whole file as text; what is missing, odd or cut off is -1. */
void res_meminfo(const char *t, long long mem[RM_N]);
void res_stat(const char *t, long long cpu[RC_N]);
void res_loadavg(const char *t, long long load[3]);
long long res_uptime(const char *t);

/* /proc/<pid>/stat of a process named comm; 0, or -1. */
struct res_pid {
	long long utime, stime; /* ticks: 32 bits in the kernel */
	long long start;        /* ticks after boot */
	long long rss;          /* pages */
};
int res_pidstat(const char *t, const char *comm, struct res_pid *p);

/* A process's CPU time, whole: its two counters wrap at 32 bits. */
struct res_cpu {
	int pid;
	long long start, last[2], high[2];
};
long long res_cputime(struct res_cpu *c, int pid, const struct res_pid *p);

#ifdef ODI_FAKE_HW
void res_reset(void); /* tests: the next res_get() reads, and knows no process */
#endif

#endif
