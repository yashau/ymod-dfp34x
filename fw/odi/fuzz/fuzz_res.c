/* Fuzz the readers of /proc's resource files (res.c): the whole input is
 * each file's text in turn. Properties: a value is -1 (not known) or not
 * negative and small enough for its unit; a process's CPU time never goes
 * back. */
#include "fuzz.h"

#include "../src/res.h"

#define LIMIT ((1LL << 50) * 100 + 100)

static void known(const long long *v, int n)
{
	int k;

	for (k = 0; k < n; k++)
		FUZZ_ASSERT(v[k] >= -1 && v[k] <= LIMIT);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	long long mem[RM_N], cpu[RC_N], load[3], up;
	struct res_pid p;
	char *t = malloc(size + 1);

	FUZZ_ASSERT(t);
	if (size)
		memcpy(t, data, size);
	t[size] = 0;
	res_meminfo(t, mem);
	known(mem, RM_N);
	res_stat(t, cpu);
	known(cpu, RC_N);
	res_loadavg(t, load);
	known(load, 3);
	up = res_uptime(t);
	known(&up, 1);
	if (!res_pidstat(t, "odi", &p)) {
		struct res_cpu c;
		long long was;

		FUZZ_ASSERT(p.utime >= 0 && p.stime >= 0 && p.start >= 0 && p.rss >= 0);
		memset(&c, 0, sizeof(c));
		was = res_cputime(&c, 1, &p);
		FUZZ_ASSERT(was >= 0);
		p.utime ^= 0xffffffff;
		p.stime /= 2;
		FUZZ_ASSERT(res_cputime(&c, 1, &p) >= was);
	}
	free(t);
	return 0;
}
