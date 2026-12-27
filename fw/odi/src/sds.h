/* host.sds_mode = auto: the search for the LAN_SDS_MODE the host links
 * with. odi init writes the first mode (sds_start), odi daemon runs the
 * rest every 2 s (daemon.c, pass_sds). The search itself touches no
 * hardware: sds_step() gets a clock, the port link, the SerDes status and
 * the host's frame count, and says what to do. sds_mode_set() writes a
 * mode, the same way on every model.
 *
 * The order: 6 for a short try (host.sds_try_2g5), the mode an earlier
 * boot kept (odi.sds), then sds_list again and again, SDS_STEP_S each. A
 * kept 2.5G mode (4, 6) comes first, without the short try. A link that
 * is lost gets one step in its own mode, then the list.
 *
 * What a link is depends on the mode. 1 and 3: the port and the SerDes
 * status, as stock boa checks. 4, 6 and 7 force the MAC up, so the port
 * says nothing, and the SerDes locks to a host that still waits for
 * auto-negotiation and never sends: there the host's frames count too.
 * A round of the list that found only such a SerDes link ends in that
 * mode for SDS_HOLD_S: the host may just be quiet, and its first frame
 * makes it a link. A host.* key that forces the MAC does the same to 1
 * and 3. */
#ifndef ODI_SDS_H
#define ODI_SDS_H

#include <stddef.h>
#include <stdint.h>

#define SDS_STEP_S 21    /* one mode, as stock boa */
#define SDS_FLAP_S 61    /* 1 and 3: the port-flap check, as stock boa */
#define SDS_KEEP_S 180   /* a link this long: the mode is kept for the next boot */
#define SDS_HOLD_S 300   /* a mode with SerDes link but no frames */
#define SDS_LOST_N 2     /* 4, 6, 7: checks in a row without SerDes link */

struct hw;

enum { SDS_LIST_N = 5 };
extern const int sds_list[SDS_LIST_N]; /* 6, 1, 3, 4, 7 */

/* Where the running mode comes from. */
enum { SF_TRY, SF_KEPT, SF_LIST, SF_LOST, SF_HOLD, SF_N };
extern const char *const sds_from[SF_N];

enum { SS_INIT, SS_SEARCH, SS_LINKED, SS_HELD, SS_N };

struct sds {
	int mode;      /* the LAN_SDS_MODE written last */
	int state;     /* SS_* */
	int from;      /* SF_* */
	int at;        /* the clock when mode was written (or its step began) */
	int len;       /* s the step lasts */
	int next;      /* a mode to try before the list goes on; 0 none */
	int pos;       /* the list's next entry */
	int kept;      /* the mode in odi.sds; 0 none */
	int locked;    /* modes of this round with SerDes link, no frames (1 << mode) */
	int bad;       /* checks in a row without SerDes link */
	int link_at;   /* the clock when the link came up */
	int up_at;     /* ... or was last interrupted */
	int flap_at;   /* the last port-flap check */
	int paused;
	uint64_t base; /* the host's frame count when mode was written */
};

struct sds_in {
	int now;         /* s; stands still while the search is paused */
	int port;        /* the port link: 1 up, 0 down, -1 unreadable */
	int forced;      /* a host.* key forces the MAC, in any mode */
	int serdes;      /* the SerDes status: 1 linked, 0 not, -1 unreadable */
	int frames_ok;   /* frames was read */
	uint64_t frames; /* received from the host */
};

/* What sds_step wants done or said; several at once. */
#define SA_SET 0x01  /* write s->mode, then sds_written() */
#define SA_UP 0x02   /* the link is up */
#define SA_LOST 0x04 /* it was up and is gone */
#define SA_HOLD 0x08 /* s->mode is held for SDS_HOLD_S */
#define SA_KEEP 0x10 /* put s->mode (now s->kept) into odi.sds */
#define SA_FLAP 0x20 /* turn the port off and on */

int sds_auto_mode(int mode); /* one the search uses */
int sds_forced(int mode);    /* one that forces the MAC */

/* The first mode of a boot into s->mode, written at the clock's 0. try_s:
 * host.sds_try_2g5; kept: odi.sds, 0 none. */
void sds_start(struct sds *s, int try_s, int kept);
/* odi daemon started again in a boot: mode runs, base as in the run
 * file. It gets a whole step. */
void sds_resume(struct sds *s, int mode, int kept, uint64_t base);
unsigned sds_step(struct sds *s, const struct sds_in *in);
/* s->mode has been written; frames as read after that. */
void sds_written(struct sds *s, uint64_t frames);
/* odi took the host port down itself (pon.link_drop): the next step
 * looks at the host anew. */
void sds_pause(struct sds *s);
/* Frames received since the mode was written. */
uint64_t sds_frames(const struct sds *s, const struct sds_in *in);

/* Put the host SerDes in LAN_SDS_MODE mode, with all the mode needs
 * besides. search: host.sds_mode = auto, where any mode may follow any
 * other: also undo what the kernel leaves of the one before. Every write
 * is made even when one fails. Returns the number that failed and says
 * which into err (empty if none). */
int sds_mode_set(const struct hw *h, int mode, int search, char *err, size_t cap);

/* odi.sds on the config partition: the kept mode's host.sds_mode name.
 * sds_load: 0 when there is none, or -1 when it holds anything else.
 * sds_save: 0, or -1 with errno; the file is written only when it
 * changes, and not without the config partition (ENODEV). */
int sds_load(void);
int sds_save(int mode);

/* The run file, for odi daemon after odi init and for odi show status:
 * 0, or -1 (no file, or not one of ours). written_ms: mono_ms() at the
 * mode's write. */
int sds_publish(const struct sds *s, long long written_ms);
int sds_read(struct sds *s, long long *written_ms);

#endif
