/* `odi system firmware`; see fw.h. */
#include "fw.h"

#include <ctype.h>
#include <stdarg.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "flash.h"
#include "guard.h"
#include "image.h"
#include "md5.h"
#include "show.h"
#include "util.h"

#define BLK_MAX 0x10000 /* largest erase block handled (SPI NOR: 4K or 64K) */

static uint8_t blk[BLK_MAX], blk2[BLK_MAX];

static int fail(FILE *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static int fail(FILE *o, const char *fmt, ...)
{
	va_list ap;

	fputs("odi: ", o);
	va_start(ap, fmt);
	vfprintf(o, fmt, ap);
	va_end(ap);
	fputc('\n', o);
	return 1;
}

int fw_banks(const struct hw_ro *h, struct banks *b, char *err, size_t cap)
{
	static const char *const names[4] = { "\"k0\"", "\"r0\"", "\"k1\"", "\"r1\"" };
	char mtd[2048], cmd[1024], *line, *p;
	long n;
	int k, root = -1;

	b->kmtd[0] = b->kmtd[1] = b->rmtd[0] = b->rmtd[1] = -1;
	b->rsize[0] = b->rsize[1] = 0;
	if ((n = h->read_file(h->ctx, "/proc/mtd", mtd, sizeof(mtd) - 1)) <= 0) {
		snprintf(err, cap, "/proc/mtd not readable");
		return -1;
	}
	mtd[n] = 0;
	for (line = mtd; line; line = (p = strchr(line, '\n')) ? p + 1 : NULL) {
		unsigned long size;
		const char *nm;
		int idx;

		if (mtd_line(line, &idx, &size, &nm))
			continue;
		for (k = 0; k < 4; k++)
			if (!strncmp(nm, names[k], strlen(names[k]))) {
				*(k & 1 ? &b->rmtd[k / 2] : &b->kmtd[k / 2]) = idx;
				if (k & 1)
					b->rsize[k / 2] = size;
			}
	}
	if (b->kmtd[0] < 0 || b->kmtd[1] < 0 || b->rmtd[0] < 0 || b->rmtd[1] < 0) {
		snprintf(err, cap, "/proc/mtd has no k0, r0, k1 and r1 partitions");
		return -1;
	}
	if ((n = h->read_file(h->ctx, "/proc/cmdline", cmd, sizeof(cmd) - 1)) <= 0) {
		snprintf(err, cap, "/proc/cmdline not readable");
		return -1;
	}
	cmd[n] = 0;
	if ((p = strstr(cmd, "root=31:")))
		root = (int)str_num(p + 8, -1, INT_MAX);
	if (root == b->rmtd[0])
		b->running = 0;
	else if (root == b->rmtd[1])
		b->running = 1;
	else {
		snprintf(err, cap, "cannot tell the running bank (root=31:%d)", root);
		return -1;
	}
	return 0;
}

static long read_full(int fd, uint8_t *buf, unsigned long n)
{
	unsigned long got = 0;

	while (got < n) {
		ssize_t r = read(fd, buf + got, n - got);

		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0)
			return -1;
		if (r == 0)
			break;
		got += (unsigned long)r;
	}
	return (long)got;
}

static int write_full(int fd, const uint8_t *buf, unsigned long n)
{
	unsigned long put = 0;

	while (put < n) {
		ssize_t r = write(fd, buf + put, n - put);

		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return -1;
		put += (unsigned long)r;
	}
	return 0;
}

/* MD5 of the first len bytes of an open MTD. */
static int md5_mtd(int fd, unsigned long len, unsigned long es, char hex[33])
{
	struct md5 m;
	unsigned long off;

	if (lseek(fd, 0, SEEK_SET) < 0)
		return -1;
	md5_init(&m);
	for (off = 0; off < len; off += es) {
		unsigned long want = len - off < es ? len - off : es;

		if (read_full(fd, blk2, want) != (long)want)
			return -1;
		md5_update(&m, blk2, want);
	}
	md5_hex(&m, hex);
	return 0;
}

static int valid_md5(const char *s)
{
	int k;

	for (k = 0; k < 32; k++)
		if (!isxdigit((unsigned char)s[k]))
			return 0;
	return s[32] == 0;
}

/* ---- manifests ---- */

static int all_of(const char *s, size_t min, size_t max, const char *set)
{
	size_t n = strlen(s);

	return n >= min && n <= max && strspn(s, set) == n;
}

#define HEX "0123456789abcdef"
#define DIGITS "0123456789"
#define VERSION_CHARS "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz" DIGITS "._+-"

/* key = "string" or key = integer, one per line; '#' comments. Closes f. */
static int manifest_parse(FILE *f, const char *path, int sidecar, struct manifest *m, char *err,
			  size_t cap)
{
	static const char *const keys[] = {
		"device",     "version",      "commit",         "build_time", "payload_sha256",
		"image_size", "image_sha256", "partition_size", "padded_md5", NULL
	};
	char line[256], seen[9] = { 0 }, *v[9] = { 0 }, val[9][80];
	int ln = 0, k, need = sidecar ? 9 : 5;

	memset(m, 0, sizeof(*m));
	while (fgets(line, sizeof(line), f)) {
		char *key = line, *eq, *val_s, *end;

		ln++;
		line[strcspn(line, "\r\n")] = 0;
		if (!line[0] || line[0] == '#')
			continue;
		if (!(eq = strstr(line, " = "))) {
			snprintf(err, cap, "%s:%d: not key = value", path, ln);
			fclose(f);
			return -1;
		}
		*eq = 0;
		val_s = eq + 3;
		end = val_s + strlen(val_s);
		if (*val_s == '"') {
			if (end - val_s < 2 || end[-1] != '"') {
				snprintf(err, cap, "%s:%d: unterminated string", path, ln);
				fclose(f);
				return -1;
			}
			*--end = 0;
			val_s++;
		}
		for (k = 0; keys[k] && strcmp(keys[k], key); k++)
			;
		if (!keys[k])
			continue; /* a newer build's key: kept out of the checks */
		if (seen[k]++ || strlen(val_s) >= sizeof(val[k])) {
			snprintf(err, cap, "%s:%d: %s given twice or too long", path, ln, key);
			fclose(f);
			return -1;
		}
		snprintf(val[k], sizeof(val[k]), "%s", val_s); /* fits: checked above */
		v[k] = val[k];
	}
	fclose(f);
	for (k = 0; k < need; k++)
		if (!v[k]) {
			snprintf(err, cap, "%s: no %s", path, keys[k]);
			return -1;
		}
	if (!all_of(v[0], 1, sizeof(m->device) - 1, "abcdefghijklmnopqrstuvwxyz" DIGITS "-") ||
	    !all_of(v[1], 1, 64, VERSION_CHARS) || !all_of(v[2], 40, 40, HEX) ||
	    !all_of(v[3], 1, 12, DIGITS) || !all_of(v[4], 64, 64, HEX) ||
	    (sidecar && (!all_of(v[5], 1, 9, DIGITS) || !all_of(v[6], 64, 64, HEX) ||
			 !all_of(v[7], 1, 9, DIGITS) || !all_of(v[8], 32, 32, HEX)))) {
		snprintf(err, cap, "%s: a value is malformed", path);
		return -1;
	}
	/* the lengths were checked above: these never truncate */
	snprintf(m->device, sizeof(m->device), "%s", v[0]);
	snprintf(m->version, sizeof(m->version), "%s", v[1]);
	snprintf(m->commit, sizeof(m->commit), "%s", v[2]);
	m->build_time = strtoll(v[3], NULL, 10);
	snprintf(m->payload, sizeof(m->payload), "%s", v[4]);
	if (sidecar) {
		m->image_size = strtoul(v[5], NULL, 10);
		m->part_size = strtoul(v[7], NULL, 10);
		snprintf(m->md5, sizeof(m->md5), "%s", v[8]);
	}
	return 0;
}

int fw_manifest_read(const char *path, int sidecar, struct manifest *m, char *err, size_t cap)
{
	FILE *f = fopen(path, "r");

	if (!f) {
		snprintf(err, cap, "%s: %s", path, strerror(errno));
		return -1;
	}
	return manifest_parse(f, path, sidecar, m, err, cap);
}

static void when(long long t, char *buf, size_t cap)
{
	time_t tt = (time_t)t;
	struct tm tm;

	if (!gmtime_r(&tt, &tm) || !strftime(buf, cap, "%Y-%m-%d %H:%M:%S UTC", &tm))
		snprintf(buf, cap, "%lld", t);
}

/* The running image's. */
static const char *own_manifest(void)
{
	const char *path = getenv("ODI_MANIFEST");

	return path ? path : "/etc/odi/manifest";
}

int fw_print_version(const char *odi_version, FILE *o)
{
	struct manifest m;
	char err[160], t[40];

	fprintf(o, "odi         %s\n", odi_version);
	if (fw_manifest_read(own_manifest(), 0, &m, err, sizeof(err))) {
		fprintf(o, "image       no valid manifest (%s)\n", err);
		return 1;
	}
	when(m.build_time, t, sizeof(t));
	fprintf(o, "image       %s\ncommit      %s\nbuilt       %s\ndevice      %s\npayload     sha256 %s\n",
		m.version, m.commit, t, m.device, m.payload);
	return 0;
}

/* The picked U-Boot environment copy, or NULL. */
static const struct envblob *env_now(const struct hw_ro *h)
{
	static struct envpair ep;

	if (env_load(h, &ep) || ep.pick < 0)
		return NULL;
	return &ep.e[ep.pick];
}

void fw_image_text(const struct hw_ro *h, int num, unsigned long size, char *out, size_t cap)
{
	char text[2048], ver[65], err[160];
	struct manifest m;
	FILE *f;

	switch (img_read(h, num, size, text, sizeof(text))) {
	case IMG_ODI:
		if (text[0] && (f = fmemopen(text, strlen(text), "r")) &&
		    !manifest_parse(f, "manifest", 0, &m, err, sizeof(err)))
			snprintf(out, cap, "yMod %s", m.version);
		else
			snprintf(out, cap, "yMod, version unknown");
		break;
	case IMG_STOCK:
		stock_base(text, ver, sizeof(ver));
		if (strcmp(ver, "unknown") && all_of(ver, 1, sizeof(ver) - 1, VERSION_CHARS))
			snprintf(out, cap, "stock %s", ver);
		else
			snprintf(out, cap, "stock, version unknown");
		break;
	case IMG_OTHER: snprintf(out, cap, "unknown firmware"); break;
	case IMG_FORMAT: snprintf(out, cap, "unknown (not a squashfs 4.0 LZMA image)"); break;
	case IMG_UNREAD: snprintf(out, cap, "unknown (mtd%d not readable)", num); break;
	case IMG_BAD:
	default: snprintf(out, cap, "no valid image"); break;
	}
}

static void own_text(char *out, size_t cap)
{
	struct manifest m;
	char err[160];

	if (fw_manifest_read(own_manifest(), 0, &m, err, sizeof(err)))
		snprintf(out, cap, "yMod, version unknown");
	else
		snprintf(out, cap, "yMod %s", m.version);
}

/* The bank a variable names, or -1. */
static int env_bank(const struct envblob *env, const char *name)
{
	const char *v = env ? env_get(env, name) : NULL;

	return v && (*v == '0' || *v == '1') && !v[1] ? *v - '0' : -1;
}

void fw_banks_lines(const struct hw_ro *h, FILE *o)
{
	const struct envblob *env = env_now(h);
	int commit = env_bank(env, "sw_commit"), armed = env_bank(env, "sw_tryactive"), k;
	char t[FW_TEXT], err[128];
	struct banks b;

	if (fw_banks(h, &b, err, sizeof(err))) {
		fprintf(o, "%-12s(%s)\n", "banks", err);
		return;
	}
	fprintf(o, "%-12s", "banks");
	for (k = 0; k < 2; k++) {
		const char *sep = " (";

		if (k == b.running)
			own_text(t, sizeof(t));
		else
			fw_image_text(h, b.rmtd[k], b.rsize[k], t, sizeof(t));
		fprintf(o, "%s%d: %s", k ? "; " : "", k, t);
		if (k == b.running) {
			fprintf(o, "%srunning", sep);
			sep = ", ";
		}
		if (k == commit) {
			fprintf(o, "%scommitted", sep);
			sep = ", ";
		}
		if (k == armed) {
			fprintf(o, "%strial at the next boot", sep);
			sep = ", ";
		}
		if (*sep == ',')
			fputc(')', o);
	}
	fprintf(o, "%s\n",
		!env         ? "; U-Boot environment not readable"
		: commit < 0 ? "; no bank committed"
			     : "");
	flash_sw_version(h, b.running, t, sizeof(t));
	fprintf(o, "%-12s%s\n", "olt version", t);
}

int trial_load(int which, struct trial *t)
{
	char line[400];
	FILE *f = fopen(odi_path(which), "r");

	memset(t, 0, sizeof(*t));
	t->bank = t->from = -1;
	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\n")] = 0;
		if (!strncmp(line, "bank=", 5))
			t->bank = (int)str_num(line + 5, -1, 1);
		else if (!strncmp(line, "from=", 5))
			t->from = (int)str_num(line + 5, -1, 1);
		else if (!strncmp(line, "version=", 8))
			snprintf(t->version, sizeof(t->version), "%.64s", line + 8);
		else if (!strncmp(line, "why=", 4))
			snprintf(t->why, sizeof(t->why), "%.319s", line + 4);
	}
	fclose(f);
	return t->bank < 0 || t->from < 0 ? -1 : 0;
}

int trial_save(int which, const struct trial *t)
{
	char b[480];
	int n = snprintf(b, sizeof(b), "bank=%d\nfrom=%d\nversion=%s\nwhy=%s\n", t->bank, t->from,
			 t->version, t->why);

	return atomic_write(odi_path(which), b, (size_t)n) < 0 ? -1 : 0;
}

void trial_why(int bank, const char *why)
{
	struct trial t;

	/* no marker: armed by the script, or no config partition */
	if (trial_load(P_TRIALMARK, &t) || t.bank != bank)
		return;
	snprintf(t.why, sizeof(t.why), "%.319s", why);
	(void)trial_save(P_TRIALMARK, &t);
}

/* Every write odi makes to the bank variables. P_BANKSET is new after
 * each: odi daemon then reads the environment again (attnd.c). */
static int nv_set(const struct hw *h, const char *name, int bank, FILE *o)
{
	char v[4], s[64];
	char *argv[] = { exec_arg(ODI_NV_REAL), exec_arg("setenv"), exec_arg(name), v, NULL };
	int rc, n;

	snprintf(v, sizeof(v), "%d", bank);
	rc = h->run(h->ctx, argv);
	/* a failed one too: what it left is not known here */
	n = snprintf(s, sizeof(s), "%s=%d %lld\n", name, bank, mono_ms());
	if (atomic_write(odi_path(P_BANKSET), s, (size_t)n) < 0)
		fprintf(o, "odi: %s: %s; odi daemon sees the change later\n", odi_path(P_BANKSET),
			strerror(errno));
	if (rc != 0) {
		fprintf(o, "odi: %s setenv %s %d failed (%d)\n", ODI_NV_REAL, name, bank, rc);
		return -1;
	}
	return 0;
}

/* sw_commit is the running bank b, as the environment on flash has it. */
static int committed(const struct hw_ro *h, int b)
{
	const struct envblob *env = env_now(h);
	const char *c = env ? env_get(env, "sw_commit") : NULL;

	return c && c[0] == '0' + b && !c[1];
}

int fw_install(const struct hw *h, int in_fd, const struct manifest *m, FILE *o)
{
	struct hw_ro ro = hw_readonly(h);
	const struct envblob *env;
	const char *ta;
	struct trial tr = { 0 };
	struct gstate g;
	struct banks b;
	unsigned long size, es, ksize, kes, dsize, des, off, img = 0;
	char err[128], got[33], want[33], t_s[40];
	int t, rfd = -1, ksrc = -1, kdst = -1, rc = 1, fixed = 0;

	/* The build's sidecar says what the image is and for which stick;
	 * its padded MD5 then binds it to the bytes written. */
	if (strcmp(m->device, ODI_DEVICE)) {
		fprintf(o, "odi: the image is for a %s, this is a %s; nothing written\n", m->device,
			ODI_DEVICE);
		return 1;
	}
	if (!valid_md5(m->md5))
		return fail(o, "%s", "the manifest has no padded_md5");
	memcpy(want, m->md5, sizeof(want));
	when(m->build_time, t_s, sizeof(t_s));
	fprintf(o, "image %s (commit %.12s), built %s, for %s\n", m->version, m->commit, t_s,
		m->device);
	if (fw_banks(&ro, &b, err, sizeof(err)))
		return fail(o, "%s", err);
	if (!(env = env_now(&ro)))
		return fail(o, "%s", "the U-Boot environment is not readable; nothing written");
	if ((ta = env_get(env, "sw_tryactive")) && (!strcmp(ta, "0") || !strcmp(ta, "1")))
		return fail(o, "a trial boot of bank %s is already armed; reboot into it first", ta);
	/* Writing the other bank commits this one (below), which an unproven
	 * trial must not get in passing: that would call off its guard. */
	if (!committed(&ro, b.running) && guard_load(&g) == 0 && (g.st == G_ARMED || g.st == G_REBOOT))
		return fail(o,
			    "bank %d is on trial and its guard has not passed it yet: wait, or "
			    "odi system firmware install --commit; nothing written",
			    b.running);
	t = 1 - b.running;
	fprintf(o, "running bank %d; writing bank %d (mtd%d kernel, mtd%d rootfs)\n", b.running, t,
		b.kmtd[t], b.rmtd[t]);

	if ((rfd = h->mtd_open(h->ctx, b.rmtd[t], 1)) < 0) {
		fprintf(o, "odi: mtd%d: %s\n", b.rmtd[t], strerror(-rfd));
		return 1;
	}
	if (h->mtd_info(h->ctx, rfd, &size, &es) || !es || es > BLK_MAX || size % es) {
		fprintf(o, "odi: mtd%d: unusable erase geometry\n", b.rmtd[t]);
		goto out;
	}
	if (m->part_size != size || m->image_size > size || !m->image_size) {
		fprintf(o,
			"odi: the image (%lu bytes) was built for a %lu-byte partition; mtd%d has "
			"%lu bytes; nothing written\n",
			m->image_size, m->part_size, b.rmtd[t], size);
		goto out;
	}
	/* Stream: one erase block in, erase, write. */
	for (off = 0;; off += es) {
		long n = read_full(in_fd, blk, es);

		if (n < 0) {
			fprintf(o, "odi: reading the image: %s\n", strerror(errno));
			goto bad_bank;
		}
		if (n == 0)
			break;
		if (off + es > size) {
			fprintf(o, "odi: the image is larger than the partition (%lu bytes)\n", size);
			goto bad_bank;
		}
		/* From the first erase on, sw_commit must not name bank t: a
		 * power cut would leave the stick booting a partial image. */
		if (off == 0 && !committed(&ro, b.running)) {
			if (nv_set(h, "sw_commit", b.running, o) || !committed(&ro, b.running)) {
				fprintf(o,
					"odi: cannot set sw_commit to the running bank %d; "
					"nothing written\n",
					b.running);
				goto out;
			}
			fixed = 1;
			guard_stop();
			fprintf(o, "sw_commit was not the running bank: set to %d\n", b.running);
		}
		if (off == 0) {
			/* what an earlier trial left: bank t is another image now */
			unlink(odi_path(P_TRIALMARK));
			unlink(odi_path(P_TRIALLOST));
		}
		memset(blk + n, 0xff, es - (unsigned long)n);
		if (h->mtd_erase(h->ctx, rfd, off, es) || lseek(rfd, (off_t)off, SEEK_SET) < 0 ||
		    write_full(rfd, blk, es)) {
			fprintf(o, "odi: writing mtd%d at 0x%lx failed\n", b.rmtd[t], off);
			goto bad_bank;
		}
		img += (unsigned long)n;
		if ((unsigned long)n < es) {
			off += es;
			break;
		}
	}
	if (!img) {
		fprintf(o, "odi: no image on the input\n");
		goto bad_bank;
	}
	if (img != m->image_size) {
		fprintf(o, "odi: read %lu bytes, the manifest says %lu\n", img, m->image_size);
		goto bad_bank;
	}
	for (; off < size; off += es)
		if (h->mtd_erase(h->ctx, rfd, off, es)) {
			fprintf(o, "odi: erasing mtd%d at 0x%lx failed\n", b.rmtd[t], off);
			goto bad_bank;
		}
	if (md5_mtd(rfd, size, es, got)) {
		fprintf(o, "odi: reading back mtd%d failed\n", b.rmtd[t]);
		goto bad_bank;
	}
	fprintf(o, "rootfs: %lu bytes written, md5 %s (want %s)\n", img, got, want);
	if (strcmp(got, want)) {
		fprintf(o, "odi: rootfs verify failed\n");
		goto bad_bank;
	}

	/* The kernel must match the rootfs's modules: copy the running one. */
	if ((ksrc = h->mtd_open(h->ctx, b.kmtd[b.running], 0)) < 0 ||
	    (kdst = h->mtd_open(h->ctx, b.kmtd[t], 1)) < 0 ||
	    h->mtd_info(h->ctx, ksrc, &ksize, &kes) || h->mtd_info(h->ctx, kdst, &dsize, &des) ||
	    !des || des > BLK_MAX || dsize < ksize || ksize % des) {
		fprintf(o, "odi: kernel partitions mtd%d/mtd%d unusable\n", b.kmtd[b.running],
			b.kmtd[t]);
		goto bad_bank;
	}
	for (off = 0; off < ksize; off += des) {
		if (lseek(ksrc, (off_t)off, SEEK_SET) < 0 ||
		    read_full(ksrc, blk, des) != (long)des || h->mtd_erase(h->ctx, kdst, off, des) ||
		    lseek(kdst, (off_t)off, SEEK_SET) < 0 || write_full(kdst, blk, des)) {
			fprintf(o, "odi: copying the kernel failed at 0x%lx\n", off);
			goto bad_bank;
		}
	}
	if (md5_mtd(ksrc, ksize, des, want) || md5_mtd(kdst, ksize, des, got) || strcmp(got, want)) {
		fprintf(o, "odi: kernel verify failed\n");
		goto bad_bank;
	}
	fprintf(o, "kernel: copied from mtd%d, md5 %s\n", b.kmtd[b.running], got);

	if (nv_set(h, "sw_tryactive", t, o))
		goto bad_bank;
	/* after it: a marker without it would report a trial that never was */
	tr.bank = t;
	tr.from = b.running;
	snprintf(tr.version, sizeof(tr.version), "%s", m->version);
	if (trial_save(P_TRIALMARK, &tr))
		fprintf(o, "odi: %s: %s; a failed trial will not be reported\n",
			odi_path(P_TRIALMARK), strerror(errno));
	fprintf(o,
		"armed: the next boot tries bank %d once; a power cycle after it returns to "
		"bank %d.\nOnce it works: odi system firmware install --commit\n",
		t, b.running);
	rc = 0;
	goto out;
bad_bank:
	fprintf(o, "odi: bank %d is not usable now; %s (bank %d stays)\n", t,
		fixed ? "only sw_commit changed" : "boot settings untouched", b.running);
out:
	if (rfd >= 0)
		close(rfd);
	if (ksrc >= 0)
		close(ksrc);
	if (kdst >= 0)
		close(kdst);
	return rc;
}

int fw_commit(const struct hw *h, FILE *o)
{
	struct hw_ro ro = hw_readonly(h);
	const struct envblob *env;
	const char *c;
	struct banks b;
	char err[128];
	int guard;

	if (fw_banks(&ro, &b, err, sizeof(err)))
		return fail(o, "%s", err);
	if (!(env = env_now(&ro)) || !(c = env_get(env, "sw_commit")))
		return fail(o, "%s", "the U-Boot environment has no sw_commit");
	if (str_num(c, -1, 1) == b.running) {
		fprintf(o, "bank %d is already committed\n", b.running);
		return 0;
	}
	guard = guard_active(); /* before sw_commit changes: the guard acts on it */
	if (nv_set(h, "sw_commit", b.running, o))
		return 1;
	unlink(odi_path(P_TRIALMARK));
	unlink(odi_path(P_TRIALLOST));
	fprintf(o, "committed: bank %d boots from now on\n", b.running);
	if (guard_stop() && guard)
		fprintf(o, "trial guard stopped\n");
	return 0;
}

int fw_status(const struct hw_ro *h, FILE *o)
{
	const struct envblob *env;
	struct banks b;
	char err[128];

	if (fw_banks(h, &b, err, sizeof(err)))
		return fail(o, "%s", err);
	fprintf(o, "running     bank %d (mtd%d kernel, mtd%d rootfs)\n", b.running,
		b.kmtd[b.running], b.rmtd[b.running]);
	fw_banks_lines(h, o);
	if (!(env = env_now(h)))
		return fail(o, "%s", "the U-Boot environment is not readable");
	if (env_get(env, "sw_commit"))
		guard_status(h, b.running, (int)str_num(env_get(env, "sw_commit"), -1, 1), o);
	return 0;
}
