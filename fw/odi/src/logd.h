/* The daemon side of logging (log.h): the sources, the ring, and
 * forwarding to log.targets.
 *
 *   /dev/log        unix datagrams from syslog(3) and odi's commands
 *   /proc/kmsg      the kernel log, including what odi init, the trial
 *                   guard and the nv shim wrote to /dev/kmsg
 *   omci-out        a FIFO with omci_app's stdout and stderr
 *   odi_log()       the daemon's own events, straight into the ring
 *
 * Every line is stamped (wall clock, its quality, uptime) and stored.
 * Each target has its own read position in the ring: lines are sent
 * from there, so a target that resolves late still gets the boot, and
 * one that can't be reached loses only what the ring overwrites. */
#ifndef ODI_LOGD_H
#define ODI_LOGD_H

#include <poll.h>
#include <stdint.h>

#include "cfg.h"
#include "dns.h"
#include "hw.h"
#include "log.h"

/* odi init, before each of its lines and at its end: what nobody has read of
 * the kernel's log goes into P_BOOTKMSG (RAM). The kernel's ring holds 4 KiB
 * (log_buf_len, 80295940 on the 2C3, 80695940 on the 2IY3), and odi init with
 * the modules it loads can print more than that before odi daemon reads it.
 * Past BOOT_KMSG_MAX the rest stays in the kernel's ring. Nothing once the log
 * ring exists: /proc/kmsg is the daemon's then. */
#define BOOT_KMSG_MAX 16384
void logd_boot_save(void);

#define LOGD_TARGETS 4
#define LOGD_BURST 64 /* lines per target per call */

struct logd_target {
	char spec[81];   /* as configured */
	char host[81];
	unsigned port;
	uint32_t pos;    /* the next record to send */
	unsigned long addr;
	int ok;          /* resolved and last send worked */
	char err[64];
	long long bad_since; /* ms: it cannot be sent to since; 0 it can */
};

struct logd {
	const struct hw *h;
	struct ring ring;
	int fresh;       /* the ring was made by this daemon */
	unsigned ring_kb;
	int devlog, kmsg, omci, udp;
	char kbuf[LOG_MSG_MAX + 32];
	size_t kn;
	char obuf[LOG_MSG_MAX + 1];
	size_t on;
	int omci_pid;
	long long omci_pid_ms;
	int tq;          /* LT_* for new records */
	/* forwarding */
	struct logd_target t[LOGD_TARGETS];
	int nt, fmt, level;
	char host[64];
	unsigned long lines;
	/* omci_app's ANIG_LINE (logd.c) */
	int anig_kept;      /* omci.custom.me keeps ANI-G alarms from the OLT */
	unsigned anig_more; /* read since anig_ms and not logged */
	long long anig_ms;  /* the last one logged; 0 none */
};

/* Ring and sources; errors go to err (the daemon still runs). 0, or -1
 * without a ring. */
int logd_start(struct logd *l, const struct hw *h, const struct cfg *c, FILE *err);
/* log.* and the hostname; a new ring size re-makes the ring. */
void logd_config(struct logd *l, const struct cfg *c);
int logd_pollfds(const struct logd *l, struct pollfd *pf, int max);
/* fd is readable. 1 if it was one of logd's. */
int logd_input(struct logd *l, int fd);
/* Send what each target has not had yet. */
void logd_forward(struct logd *l, struct dnsc *d, long long now);
void logd_stop(struct logd *l);

/* A stdio stream whose lines become odi_log() events (info), echoed to
 * echo if it is not NULL: the daemon's output. */
FILE *logd_stream(FILE *echo);

#endif
