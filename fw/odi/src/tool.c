/* The stock firmware's programs; see tool.h. */
#include "tool.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "util.h"

#define REAP_MS 1000 /* a killed tool still there after this is left behind */

struct lines {
	FILE *o;
	char buf[160]; /* a longer line is cut */
	size_t n;
	enum { TEXT, ESC, CSI } st; /* in an escape sequence: ESC, or ESC [ */
	unsigned count;
};

static void line_end(struct lines *l)
{
	if (l->n && l->count++ < TOOL_LINES)
		fprintf(l->o, TOOL_PFX "%.*s\n", (int)l->n, l->buf);
	l->n = 0;
}

static void feed(struct lines *l, const char *b, size_t len)
{
	size_t k;

	for (k = 0; k < len; k++) {
		unsigned char c = (unsigned char)b[k];

		if (c == '\n') {
			l->st = TEXT;
			line_end(l);
		} else if (c == 0x1b) {
			l->st = ESC;
		} else if (l->st == ESC) {
			l->st = c == '[' ? CSI : TEXT;
		} else if (l->st == CSI) {
			if (c >= 0x40 && c <= 0x7e)
				l->st = TEXT;
		} else if ((c >= ' ' || c == '\t') && c != 0x7f && l->n < sizeof(l->buf)) {
			l->buf[l->n] = b[k];
			if (c == '\t')
				l->buf[l->n] = ' ';
			else if (c > 0x7e)
				l->buf[l->n] = '?';
			l->n++;
		}
	}
}

/* What the pipe holds now, at most a few times its size (something the
 * tool left behind may write on). 0 at its end, else 1. */
static int drain(int fd, struct lines *l)
{
	char b[1024];
	ssize_t r;
	int k;

	for (k = 0; k < 256; k++) {
		r = read(fd, b, sizeof(b));
		if (r == 0)
			return 0;
		if (r < 0 && errno != EINTR)
			return errno == EAGAIN;
		if (r > 0)
			feed(l, b, (size_t)r);
	}
	return 1;
}

static void child(char *const argv[], const int p[2])
{
	int in = open("/dev/null", O_RDONLY);

	setpgid(0, 0);
	dup2(p[1], 1);
	dup2(p[1], 2);
	close(p[0]);
	close(p[1]);
	if (in >= 0) {
		dup2(in, 0);
		if (in > 2)
			close(in);
		execv(argv[0], argv);
	}
	/* not run: leave nothing open, as Valgrind counts what dup2 made */
	close(0);
	close(1);
	close(2);
	_exit(127);
}

int tool_run(char *const argv[], int limit_ms, FILE *o)
{
	struct lines l = { .o = o };
	long long end;
	int p[2], st = 0, rc = 0, open_ = 1, killed = 0;
	pid_t c, w;

	fflush(NULL);
	if (pipe(p))
		return -errno;
	if (fcntl(p[0], F_SETFL, O_NONBLOCK) < 0 || (c = fork()) < 0) {
		rc = -errno;
		close(p[0]);
		close(p[1]);
		return rc;
	}
	if (c == 0)
		child(argv, p);
	setpgid(c, c); /* here too: the kill below may come before the child's own */
	close(p[1]);
	end = mono_ms() + limit_ms;
	for (;;) {
		struct pollfd f = { p[0], POLLIN, 0 };

		w = waitpid(c, &st, WNOHANG);
		if (w < 0 && errno != EINTR)
			rc = -errno;
		/* after the wait: what an exited tool wrote is all there */
		if (open_)
			open_ = drain(p[0], &l);
		if (w == c || rc)
			break;
		if (mono_ms() >= end) {
			if (killed)
				break;
			killed = 1;
			kill(-c, SIGKILL);
			end = mono_ms() + REAP_MS;
		}
		/* the pipe wakes it, or, once that is closed, the clock */
		poll(&f, open_ ? 1 : 0, open_ ? 100 : 10);
	}
	close(p[0]);
	line_end(&l);
	if (l.count > TOOL_LINES)
		fprintf(o, TOOL_PFX "(%u more lines)\n", l.count - TOOL_LINES);
	if (killed)
		return -ETIMEDOUT;
	if (rc)
		return rc;
	return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}
