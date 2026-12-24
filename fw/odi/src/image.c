/* The version a firmware bank holds; see image.h. */
#include "image.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define META 8192u          /* an unpacked metadata block */
#define DIR_MAX 0x40000u    /* the longest directory listing followed */
#define SB_LEN 96u          /* the superblock */
#define RAW_BLOCK 0x1000000u /* a data block's size word: stored as is */
#define NO_FRAG 0xffffffffu

/* ---- LZMA ---- */

#define LC_LP_MAX 4u /* as liblzma: bounds the literal coder */
#define STATES 12
#define POS_STATES 16
#define END_MARK 0xffffffffu

struct lencoder {
	uint16_t choice[2], low[POS_STATES][8], mid[POS_STATES][8], high[256];
};

/* Adaptive probabilities: nothing but uint16_t in here (lz_unpack). */
struct probs {
	uint16_t match[STATES][POS_STATES], rep[STATES], rep0[STATES], rep1[STATES], rep2[STATES],
	    rep0long[STATES][POS_STATES], slot[4][64], dist[128], align[16],
	    lit[0x300u << LC_LP_MAX];
	struct lencoder len, replen;
};

struct image {
	const struct hw_ro *h;
	int num;
	uint64_t size;      /* the partition; then what the image uses */
	enum img why;       /* what the first failure means */
	uint32_t bs, frags; /* from the superblock */
	uint64_t inodes, dirs, fragtab;
	/* the compressed bytes being read */
	uint8_t in[4096];
	size_t in_at, in_n;
	uint64_t in_pos, in_left;
	int in_over; /* asked for more than there was */
	uint32_t range, code;
	struct probs p;
	/* the metadata block in meta, and where the next one starts */
	uint64_t meta_pos, meta_next;
	size_t meta_n;
	uint8_t meta[META];
};

static int bad(struct image *g, enum img why)
{
	g->why = why;
	return -1;
}

/* n bytes at pos: all of them, inside the image, or -1. */
static int get(struct image *g, uint64_t pos, void *buf, size_t n)
{
	if (pos > g->size || n > g->size - pos)
		return bad(g, IMG_BAD);
	if (g->h->mtd_read(g->h->ctx, g->num, (unsigned long)pos, buf, n) != (long)n)
		return bad(g, IMG_UNREAD);
	return 0;
}

static uint8_t in_byte(struct image *g)
{
	if (g->in_at == g->in_n) {
		size_t n = g->in_left < sizeof(g->in) ? (size_t)g->in_left : sizeof(g->in);

		if (!n || get(g, g->in_pos, g->in, n)) {
			g->in_over = 1;
			return 0;
		}
		g->in_pos += n;
		g->in_left -= n;
		g->in_n = n;
		g->in_at = 0;
	}
	return g->in[g->in_at++];
}

static void normalise(struct image *g)
{
	if (g->range < 1u << 24) {
		g->range <<= 8;
		g->code = g->code << 8 | in_byte(g);
	}
}

static uint32_t bit(struct image *g, uint16_t *p)
{
	uint32_t bound;

	normalise(g);
	bound = (g->range >> 11) * *p;
	if (g->code < bound) {
		g->range = bound;
		*p = (uint16_t)(*p + ((2048u - *p) >> 5));
		return 0;
	}
	g->range -= bound;
	g->code -= bound;
	*p = (uint16_t)(*p - (*p >> 5));
	return 1;
}

static uint32_t tree(struct image *g, uint16_t *p, unsigned bits)
{
	uint32_t m = 1;
	unsigned k;

	for (k = 0; k < bits; k++)
		m = m << 1 | bit(g, &p[m]);
	return m - (1u << bits);
}

/* Lowest bit first. */
static uint32_t rtree(struct image *g, uint16_t *p, unsigned bits)
{
	uint32_t m = 1, v = 0, b;
	unsigned k;

	for (k = 0; k < bits; k++) {
		b = bit(g, &p[m]);
		m = m << 1 | b;
		v |= b << k;
	}
	return v;
}

static uint32_t length(struct image *g, struct lencoder *l, unsigned ps)
{
	if (!bit(g, &l->choice[0]))
		return 2 + tree(g, l->low[ps], 3);
	if (!bit(g, &l->choice[1]))
		return 10 + tree(g, l->mid[ps], 3);
	return 18 + tree(g, l->high, 8);
}

static uint32_t distance(struct image *g, uint32_t len)
{
	uint32_t slot = tree(g, g->p.slot[len < 6 ? len - 2 : 3], 6), d, direct = 0;
	unsigned n, k;

	if (slot < 4)
		return slot;
	n = (slot >> 1) - 1;
	d = (2 | (slot & 1)) << n;
	if (slot < 14) /* the slots' trees overlap: each starts at place 1 */
		return d + rtree(g, g->p.dist + (d - slot), n);
	for (k = 0; k < n - 4; k++) {
		normalise(g);
		g->range >>= 1;
		direct <<= 1;
		if (g->code >= g->range) {
			g->code -= g->range;
			direct |= 1;
		}
	}
	return d + (direct << 4) + rtree(g, g->p.align, 4);
}

static uint8_t literal(struct image *g, uint16_t *p, unsigned after_match, unsigned mb)
{
	uint32_t m = 1;

	while (after_match && m < 0x100) {
		uint32_t want = mb >> 7 & 1, b;

		mb <<= 1;
		b = bit(g, &p[((1 + want) << 8) + m]);
		m = m << 1 | b;
		if (b != want)
			break;
	}
	while (m < 0x100)
		m = m << 1 | bit(g, &p[m]);
	return (uint8_t)m;
}

/* Every compressed byte used and the coder at rest: the end of a block. */
static int at_end(struct image *g)
{
	normalise(g);
	return !g->code && !g->in_over && !g->in_left && g->in_at == g->in_n;
}

static uint32_t le(const uint8_t *p, unsigned n)
{
	uint32_t v = 0;

	while (n--)
		v = v << 8 | p[n];
	return v;
}

static uint64_t le64(const uint8_t *p)
{
	return (uint64_t)le(p + 4, 4) << 32 | le(p, 4);
}

/* The start of a compressed block of clen bytes at pos: a .lzma header (its
 * size known) and the coder's first bytes. The unpacked size, or -1. */
static long lz_open(struct image *g, uint64_t pos, uint32_t clen, uint8_t *props, uint32_t *dict)
{
	uint8_t hd[13];
	uint64_t n;
	unsigned k;

	g->in_pos = pos;
	g->in_left = clen;
	g->in_at = g->in_n = 0;
	g->in_over = 0;
	for (k = 0; k < sizeof(hd); k++)
		hd[k] = in_byte(g);
	n = le64(hd + 5);
	*props = hd[0];
	*dict = le(hd + 1, 4);
	if (in_byte(g)) /* always 0 */
		return bad(g, IMG_BAD);
	g->range = 0xffffffffu;
	g->code = 0;
	for (k = 0; k < 4; k++)
		g->code = g->code << 8 | in_byte(g);
	if (g->in_over)
		return bad(g, g->why == IMG_UNREAD ? IMG_UNREAD : IMG_BAD);
	if (!n || n > (g->bs > META ? g->bs : META))
		return bad(g, IMG_BAD);
	return (long)n;
}

/* Unpack what lz_open() started: exactly size bytes. */
static int lz_unpack(struct image *g, uint8_t props, uint32_t dict, uint8_t *out, size_t size)
{
	uint32_t rep[4] = { 0, 0, 0, 0 }, len, d;
	unsigned lc = props % 9u, lp = props / 9u % 5u, pb = props / 45u, st = 0, ps;
	uint16_t *all = (uint16_t *)&g->p;
	size_t at = 0, k;

	if (pb > 4 || lc + lp > LC_LP_MAX)
		return bad(g, IMG_BAD);
	for (k = 0; k < sizeof(g->p) / sizeof(*all); k++)
		all[k] = 1024;
	for (;;) {
		if (g->in_over)
			return bad(g, g->why == IMG_UNREAD ? IMG_UNREAD : IMG_BAD);
		if (at == size && at_end(g))
			return 0;
		ps = (unsigned)at & ((1u << pb) - 1);
		if (!bit(g, &g->p.match[st][ps])) {
			unsigned prev = at ? out[at - 1] : 0;
			unsigned ctx = (((unsigned)at & ((1u << lp) - 1)) << lc) + (prev >> (8 - lc));

			if (at == size)
				return bad(g, IMG_BAD);
			/* after a match, rep[0] < at: checked there */
			out[at] = literal(g, g->p.lit + (size_t)0x300 * ctx, st >= 7,
					  st >= 7 ? out[at - rep[0] - 1] : 0);
			at++;
			st = st < 4 ? 0 : st < 10 ? st - 3 : st - 6;
			continue;
		}
		if (!bit(g, &g->p.rep[st])) {
			len = length(g, &g->p.len, ps);
			d = distance(g, len);
			if (d == END_MARK) /* mksquashfs with liblzma writes one */
				return at == size && at_end(g) ? 0 : bad(g, IMG_BAD);
			rep[3] = rep[2];
			rep[2] = rep[1];
			rep[1] = rep[0];
			rep[0] = d;
			st = st < 7 ? 7 : 10;
		} else {
			if (!bit(g, &g->p.rep0[st])) {
				if (!bit(g, &g->p.rep0long[st][ps])) {
					len = 1;
					st = st < 7 ? 9 : 11;
					goto copy;
				}
			} else {
				if (!bit(g, &g->p.rep1[st])) {
					d = rep[1];
				} else {
					if (!bit(g, &g->p.rep2[st])) {
						d = rep[2];
					} else {
						d = rep[3];
						rep[3] = rep[2];
					}
					rep[2] = rep[1];
				}
				rep[1] = rep[0];
				rep[0] = d;
			}
			len = length(g, &g->p.replen, ps);
			st = st < 7 ? 8 : 11;
		}
copy:
		if (rep[0] >= at || rep[0] >= dict || len > size - at)
			return bad(g, IMG_BAD);
		for (; len; len--, at++)
			out[at] = out[at - rep[0] - 1];
	}
}

/* ---- squashfs ---- */

static int meta_load(struct image *g, uint64_t pos)
{
	uint8_t hd[2], props;
	uint32_t n, dict;
	long len;

	if (!pos) /* the superblock is there; meta_pos 0 is none loaded */
		return bad(g, IMG_BAD);
	if (pos == g->meta_pos)
		return 0;
	g->meta_pos = 0;
	if (get(g, pos, hd, 2))
		return -1;
	n = le(hd, 2) & 0x7fff;
	if (!n)
		n = 0x8000;
	if (hd[1] & 0x80) {
		if (n > META)
			return bad(g, IMG_BAD);
		if (get(g, pos + 2, g->meta, n))
			return -1;
		g->meta_n = n;
	} else {
		if ((len = lz_open(g, pos + 2, n, &props, &dict)) < 0)
			return -1;
		if ((size_t)len > META)
			return bad(g, IMG_BAD);
		if (lz_unpack(g, props, dict, g->meta, (size_t)len))
			return -1;
		g->meta_n = (size_t)len;
	}
	g->meta_next = pos + 2 + n;
	g->meta_pos = pos;
	return 0;
}

/* A place in a table of metadata blocks: the block, and the byte in it. */
struct cursor {
	uint64_t block;
	uint32_t off;
};

static int meta_get(struct image *g, struct cursor *c, void *buf, size_t n)
{
	uint8_t *p = buf;

	while (n) {
		size_t k;

		if (meta_load(g, c->block))
			return -1;
		if (c->off > g->meta_n)
			return bad(g, IMG_BAD);
		if (c->off == g->meta_n) { /* a full block goes on in the next */
			if (g->meta_n != META)
				return bad(g, IMG_BAD);
			c->block = g->meta_next;
			c->off = 0;
			continue;
		}
		k = g->meta_n - c->off < n ? g->meta_n - c->off : n;
		memcpy(p, g->meta + c->off, k);
		p += k;
		n -= k;
		c->off += (uint32_t)k;
	}
	return 0;
}

struct node {
	int dir;             /* or a regular file */
	uint32_t size;       /* a directory's: of its listing */
	struct cursor list;  /* a directory's listing */
	uint64_t start;      /* a file's: its first block */
	uint32_t frag, foff; /* its fragment and where in it */
	uint32_t block;      /* its first block's size word, when it has no fragment */
};

/* An inode by its reference (block << 16 | offset). A type other than a
 * directory or a file is IMG_BAD: nothing looked up here is one. */
static int inode(struct image *g, uint64_t ref, struct node *n)
{
	struct cursor c = { g->inodes + (ref >> 16), (uint32_t)(ref & 0xffff) };
	uint8_t b[56];
	uint32_t type;

	memset(n, 0, sizeof(*n));
	if (meta_get(g, &c, b, 16))
		return -1;
	type = le(b, 2);
	n->dir = type == 1 || type == 8;
	switch (type) {
	case 1:
		if (meta_get(g, &c, b, 16))
			return -1;
		n->list.block = g->dirs + le(b, 4);
		n->size = le(b + 8, 2);
		n->list.off = le(b + 10, 2);
		break;
	case 8:
		if (meta_get(g, &c, b, 24))
			return -1;
		n->size = le(b + 4, 4);
		n->list.block = g->dirs + le(b + 8, 4);
		n->list.off = le(b + 18, 2);
		break;
	case 2:
		if (meta_get(g, &c, b, 16))
			return -1;
		n->start = le(b, 4);
		n->frag = le(b + 4, 4);
		n->foff = le(b + 8, 4);
		n->size = le(b + 12, 4);
		break;
	case 9:
		if (meta_get(g, &c, b, 40))
			return -1;
		n->start = le64(b);
		if (le(b + 12, 4)) /* 4 GB or more */
			return bad(g, IMG_BAD);
		n->size = le(b + 8, 4);
		n->frag = le(b + 28, 4);
		n->foff = le(b + 32, 4);
		break;
	default: return bad(g, IMG_BAD);
	}
	if (!n->dir && n->frag == NO_FRAG && n->size) {
		if (meta_get(g, &c, b, 4))
			return -1;
		n->block = le(b, 4);
	}
	return 0;
}

/* name in directory d: 1 with its inode in *n, 0 not there, or -1. */
static int lookup(struct image *g, const struct node *d, const char *name, struct node *n)
{
	struct cursor c = d->list;
	size_t want = strlen(name);
	uint32_t left;

	if (!d->dir || d->size > DIR_MAX)
		return bad(g, IMG_BAD);
	/* the size counts 3 bytes more than the listing has ("." and "..") */
	for (left = d->size > 3 ? d->size - 3 : 0; left;) {
		uint8_t b[12];
		char nm[256];
		uint32_t count, block;

		if (left < sizeof(b))
			return bad(g, IMG_BAD);
		if (meta_get(g, &c, b, sizeof(b)))
			return -1;
		left -= (uint32_t)sizeof(b);
		block = le(b + 4, 4);
		if ((count = le(b, 4)) > 255)
			return bad(g, IMG_BAD);
		for (count++; count; count--) {
			uint32_t len;

			if (left < 8)
				return bad(g, IMG_BAD);
			if (meta_get(g, &c, b, 8))
				return -1;
			len = le(b + 6, 2) + 1;
			if (len > sizeof(nm) || len > left - 8)
				return bad(g, IMG_BAD);
			if (meta_get(g, &c, nm, len))
				return -1;
			left -= 8 + len;
			if (len == want && !memcmp(nm, name, len))
				return inode(g, (uint64_t)block << 16 | le(b, 2), n) ? -1 : 1;
		}
	}
	return 0;
}

/* n bytes from off on of the data block at pos, whose size word is word. */
static int block_get(struct image *g, uint64_t pos, uint32_t word, uint32_t off, char *buf, size_t n)
{
	uint32_t clen = word & (RAW_BLOCK - 1), dict;
	uint8_t props, *out;
	long len;
	int rc;

	if (!clen || clen > g->bs || word >= RAW_BLOCK << 1)
		return bad(g, IMG_BAD);
	if (word & RAW_BLOCK) {
		if (off > clen || n > clen - off)
			return bad(g, IMG_BAD);
		return get(g, pos + off, buf, n);
	}
	if ((len = lz_open(g, pos, clen, &props, &dict)) < 0)
		return -1;
	if ((size_t)len > g->bs || off > (size_t)len || n > (size_t)len - off)
		return bad(g, IMG_BAD);
	if (!(out = malloc((size_t)len)))
		return bad(g, IMG_UNREAD);
	if (!(rc = lz_unpack(g, props, dict, out, (size_t)len)))
		memcpy(buf, out + off, n);
	free(out);
	return rc;
}

/* A small file's text; one that does not fit buf is cut. */
static int file_get(struct image *g, const struct node *f, char *buf, size_t cap)
{
	size_t n = f->size < cap - 1 ? f->size : cap - 1;
	struct cursor c = { 0, 0 };
	uint8_t b[16];

	buf[0] = 0;
	if (f->dir || f->size >= g->bs)
		return bad(g, IMG_BAD);
	if (!n)
		return 0;
	if (f->frag == NO_FRAG) {
		if (block_get(g, f->start, f->block, 0, buf, n))
			return -1;
	} else {
		if (f->frag >= g->frags)
			return bad(g, IMG_BAD);
		if (get(g, g->fragtab + 8ull * (f->frag / 512), b, 8))
			return -1;
		c.block = le64(b);
		c.off = f->frag % 512 * 16;
		if (meta_get(g, &c, b, sizeof(b)) ||
		    block_get(g, le64(b), le(b + 8, 4), f->foff, buf, n))
			return -1;
	}
	buf[n] = 0;
	return 0;
}

/* The superblock, and the end of the image; its inode reference of / in *root. */
static int super(struct image *g, uint64_t *root)
{
	uint8_t s[SB_LEN], b[8];
	uint64_t used;
	uint32_t lg;

	if (get(g, 0, s, sizeof(s)))
		return -1;
	if (memcmp(s, "hsqs", 4))
		return bad(g, IMG_BAD);
	if (le(s + 28, 2) != 4 || le(s + 30, 2) != 0 || le(s + 20, 2) != 2)
		return bad(g, IMG_FORMAT);
	g->bs = le(s + 12, 4);
	lg = le(s + 22, 2);
	g->frags = le(s + 16, 4);
	*root = le64(s + 32);
	used = le64(s + 40);
	g->inodes = le64(s + 64);
	g->dirs = le64(s + 72);
	g->fragtab = le64(s + 80);
	if (lg < 12 || lg > 20 || g->bs != 1u << lg || used < SB_LEN || used > g->size ||
	    g->inodes >= used || g->dirs >= used || (g->frags && g->fragtab >= used))
		return bad(g, IMG_BAD);
	g->size = used;
	/* The id table is an image's last: without it the kernel would not
	 * mount this, and a write that stopped short leaves it out. */
	if (get(g, le64(s + 48), b, sizeof(b)))
		return -1;
	return meta_load(g, le64(b));
}

static enum img find(struct image *g, char *buf, size_t cap)
{
	struct node etc, odi, f, root;
	uint64_t ref;
	int r;

	if (super(g, &ref) || inode(g, ref, &root) || (r = lookup(g, &root, "etc", &etc)) < 0)
		return g->why;
	if (!r)
		return IMG_OTHER;
	if ((r = lookup(g, &etc, "odi", &odi)) < 0)
		return g->why;
	if (r) {
		if ((r = lookup(g, &odi, "manifest", &f)) < 0 || (r && file_get(g, &f, buf, cap)))
			return g->why;
		return IMG_ODI;
	}
	if ((r = lookup(g, &etc, "version", &f)) < 0 || (r && file_get(g, &f, buf, cap)))
		return g->why;
	return r ? IMG_STOCK : IMG_OTHER;
}

enum img img_read(const struct hw_ro *h, int num, unsigned long size, char *buf, size_t cap)
{
	struct image *g = calloc(1, sizeof(*g));
	enum img r;

	buf[0] = 0;
	if (!g)
		return IMG_UNREAD;
	g->h = h;
	g->num = num;
	g->size = size;
	g->why = IMG_BAD;
	r = find(g, buf, cap);
	if (r != IMG_ODI && r != IMG_STOCK)
		buf[0] = 0;
	free(g);
	return r;
}
