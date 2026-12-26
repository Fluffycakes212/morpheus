/* Developer build: install a ROM zip into one ROM (its page: "Update from a ROM zip" / "Install from a ROM zip"), previews
 * design/update2_preview.py -> u2_*.png. Same rules as the PC
 * installer tools/morpheus_install.py:
 *   zips: payload.bin (full OTA: REPLACE, REPLACE_BZ, REPLACE_XZ, ZSTD, ZERO, DISCARD), super.img + boot images, recovery zips with
 *   system.img(.zst) ... (super is built here, like build_super()); sparse images expanded on the way.
 *   written: boot init_boot vendor_boot dtbo vbmeta vbmeta_system vbmeta_vendor (slot a) + super; never lk, preloader, firmware.
 *   a zip without dtbo / vbmeta: those come from the running ROM, vbmeta with verity + verification off (flags 3).
 * Steps: 1 check the whole zip (every checksum, every decoder; nothing written) 2 back up the ROM (boot set + super + metadata) to
 * the SD card 3 boot blanked first, data wiped if asked, super, boot set, boot last; every piece read back at once 4 read every
 * partition back and compare (payload: its SHA-256 per partition; others: the hash taken in step 1). Log MORPHEUS/LOGS/Unnnnnn.TXT.
 * Included by roms.c (uses its page engine). Decoders: dec.c (own unit). */

long dec_xz(const void *in, unsigned long n, void *out, unsigned long cap);
long dec_bz2(const void *in, unsigned long n, void *out, unsigned long cap);
long dec_zstd(const void *in, unsigned long n, void *out, unsigned long cap);
u32 dec_crc32(u32 crc, const void *p, unsigned long n);
void *ds_open(int kind, const void *head, unsigned long n);
int ds_run(void *s, const u8 **in, unsigned long *inlen, u8 **out, unsigned long *outlen);
void ds_close(void *s);

#define UCH (2u << 20)                  /* write + read back piece */
#define UMB (1u << 20)                  /* stream buffers */
#define UZ_MAX 160                      /* zip entries looked at */
#define UP_MAX 24                       /* partitions written */
#define REG_MAX 8192                    /* written pieces of one sparse image remembered for the read back */
#define HEADN (12288 + 65536)           /* start of an image kept in step 1 (super's metadata, file system magic) */
#define OP_MAX (64u << 20)              /* biggest payload operation */
enum { UK_NONE, UK_PAY, UK_SUPER, UK_REC };

struct zent { char name[80]; u64 lho, cs, us; u32 crc; u16 meth, flags; };
struct zrun { u64 off; u32 lba, len; };
struct reg { u64 off, len; };
struct upart {
	char name[24];                  /* in the zip / payload */
	int b;                          /* fm_base index (0..6 boot set, B_SUPER = super.img), -1 = goes into super */
	u64 size;                       /* bytes (step 1 knows it for every kind) */
	u8 sha[32];
	int hs;                         /* sha known: payload's, or taken in step 1 */
	const u8 *pm; u32 pml;          /* payload: its PartitionUpdate */
	struct zent *ze;                /* zip entry */
	char grp[24];
	u64 at;                         /* -1 parts: byte offset in super */
	struct reg *rg; u32 nrg; int norg;
	int borrowed;
};
struct upd {
	struct vol v;
	u8 *sec;
	struct fent f;
	clus_t dir;
	/* the zip file on the card */
	u64 zsize;
	struct zrun *run; u32 nrun;
	u8 *cache; u64 co; u32 cl;
	struct zent *e; u32 ne;
	/* what it is */
	int kind;
	const char *why;
	char rom[48], made[32], andr[40], patch[12];
	int mine;                       /* 1 this phone, 0 not said, -1 another */
	u64 unpacked;
	/* payload */
	u8 *man; u32 manl; u64 pbase; u32 bs;
	struct { char name[24]; u64 max; } grp[4]; u32 ng, ndyn;
	/* partitions */
	struct upart p[UP_MAX]; u32 np;
	char skip[200], wr[160], dyn[160];
	/* the job */
	struct gpt *g; u32 num, active;
	int again;                      /* this zip was tried already: Main is suggested */
	int keep, backup, wipe, tryin;  /* tryin: into an extra ROM first, Main later (try_*) */
	u64 sup_size;                   /* target super */
	char supn[40];
	u8 *wb, *cb, *zb, *ib, *ob, *head;
	u32 ibn, obn;
	struct sha256 h;
	/* progress */
	int step;                       /* 1..4 */
	const char *what;
	u64 sdone, stot, adone, atot;
	u32 t0, last;
	u32 bknum;
	char log[4096]; u32 logn;
	char err[96], logname[40];
};

/* a zip that was put into an extra ROM to try it before Main gets it (misc +0x3c00). state 0 = installed, 1 = that ROM was started since */
#define MISC_TRY 0x3c00
struct tryr { char magic[8]; u32 rom, state; char zip[56]; u32 pad, crc; };
static int try_get(struct tryr *t)
{
	return !misc_io(MISC_TRY, t, sizeof(*t), 0) && !neq(t->magic, "MORPHTRY", 8) && t->crc == crc32(t, sizeof(*t) - 4) && t->rom > 1 && t->rom <= ROM_MAX;
}
static void try_put(u32 rom, u32 state, const char *zip)        /* rom 0 = forget it */
{
	struct tryr t;
	memset(&t, 0, sizeof(t));
	memcpy(t.magic, "MORPHTRY", 8);
	t.rom = rom;
	t.state = state;
	snprintf(t.zip, sizeof(t.zip), "%s", zip);
	t.crc = crc32(&t, sizeof(t) - 4);
	misc_io(MISC_TRY, &t, sizeof(t), 1);
}

static void ulog(struct upd *u, const char *t)
{
	u32 n = slen(t);
	if (u->logn + n + 2 < sizeof(u->log)) {
		memcpy(u->log + u->logn, t, n);
		u->logn += n;
		u->log[u->logn++] = '\n';
	}
}

static int lcase(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int ihas(const char *s, const char *x)           /* case-blind substring */
{
	u32 i, j;
	for (i = 0; s[i]; i++) {
		for (j = 0; x[j] && lcase(s[i + j]) == lcase(x[j]); j++)
			;
		if (!x[j])
			return 1;
	}
	return 0;
}
static const char *bname(const char *s)
{
	const char *b = s;
	for (; *s; s++)
		if (*s == '/')
			b = s + 1;
	return b;
}
static int ieq(const char *a, const char *b)
{
	for (; *a && lcase(*a) == lcase(*b); a++, b++)
		;
	return !*a && !*b;
}
static u16 le16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 le32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static u64 le64(const u8 *p) { return le32(p) | (u64)le32(p + 4) << 32; }
static u64 be64(const u8 *p) { u64 v = 0; int i; for (i = 0; i < 8; i++) v = v << 8 | p[i]; return v; }
static void w16(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; }
static void w32(u8 *p, u32 v) { w16(p, v); w16(p + 2, v >> 16); }
static void w64(u8 *p, u64 v) { w32(p, (u32)v); w32(p + 4, (u32)(v >> 32)); }

/* ---------- the zip on the card: random access through its runs of sectors ---------- */
#define ZC (256u << 10)
static const char *zf_open(struct upd *u)
{
	struct fcur fc;
	u64 off = 0;
	u32 cap = 256, lba, b;
	u->zsize = u->f.size;
	u->run = malloc(sizeof(*u->run) * cap);
	u->cache = malloc(ZC);
	if (!u->run || !u->cache)
		return "Out of memory.";
	u->cl = 0;
	fc_start(&u->v, &fc, u->f.clus);
	while (off < u->zsize) {
		b = fc_next(&fc, 1u << 30, &lba);
		if (!b)
			return "The file is damaged on the card.";
		if (u->nrun == cap) {
			struct zrun *n = malloc(sizeof(*n) * cap * 2);
			if (!n)
				return "Out of memory.";
			memcpy(n, u->run, sizeof(*n) * cap);
			free(u->run);
			u->run = n;
			cap *= 2;
		}
		u->run[u->nrun++] = (struct zrun){ off, lba, b };
		off += b;
	}
	return 0;
}

static int zf_fill(struct upd *u, u64 at)               /* cache <- ZC bytes from at (a multiple of ZC) */
{
	u32 lo = 0, hi = u->nrun, got = 0, want;
	u64 pos = at;
	want = u->zsize - at < ZC ? (u32)(u->zsize - at) : ZC;
	while (hi - lo > 1) {
		u32 mid = (lo + hi) / 2;
		if (u->run[mid].off <= pos)
			lo = mid;
		else
			hi = mid;
	}
	while (got < want && lo < u->nrun) {
		struct zrun *r = &u->run[lo];
		u32 in = (u32)(pos - r->off), k = r->len - in;
		if (k > want - got)
			k = want - got;
		if (v_rd(&u->v, r->lba + in / 512, u->cache + got, (k + 511) / 512))
			return -1;
		got += k;
		pos += k;
		lo++;
	}
	u->co = at;
	u->cl = got;
	return got < want ? -1 : 0;
}

static int zf_read(struct upd *u, u64 off, void *dst, u32 n)
{
	u8 *d = dst;
	if (off + n > u->zsize)
		return -1;
	while (n) {
		u32 k;
		if (!u->cl || off < u->co || off >= u->co + u->cl) {
			if (zf_fill(u, off & ~(u64)(ZC - 1)))
				return -1;
		}
		k = (u32)(u->co + u->cl - off);
		if (k > n)
			k = n;
		memcpy(d, u->cache + (off - u->co), k);
		d += k;
		off += k;
		n -= k;
	}
	return 0;
}

/* ---------- the zip's directory ---------- */
static const char *zip_dir(struct upd *u)
{
	u8 *t = u->wb, *p;
	u32 n = u->zsize < 66000 ? (u32)u->zsize : 66000, i, cnt;
	u64 cdo, cds, at;
	int k;
	if (n < 22 || zf_read(u, u->zsize - n, t, n))
		return "not a zip file";
	for (k = (int)n - 22; k >= 0 && le32(t + k) != 0x06054b50; k--)
		;
	if (k < 0)
		return "not a zip file (or it is cut short)";
	p = t + k;
	cnt = le16(p + 10);
	cds = le32(p + 12);
	cdo = le32(p + 16);
	if (cnt == 0xffff || cds == 0xffffffffu || cdo == 0xffffffffu) {     /* zip64 */
		u8 b[56];
		if (k < 20 || le32(p - 20) != 0x07064b50 || zf_read(u, le64(p - 12), b, 56) || le32(b) != 0x06064b50)
			return "damaged zip directory";
		cnt = (u32)le64(b + 32);
		cds = le64(b + 40);
		cdo = le64(b + 48);
	}
	if (cdo + cds > u->zsize || cds > (8u << 20))
		return "damaged zip directory";
	u->e = malloc(sizeof(*u->e) * UZ_MAX);
	p = malloc((u32)cds + 4);
	if (!u->e || !p) {
		if (p)
			free(p);
		return "Out of memory.";
	}
	if (zf_read(u, cdo, p, (u32)cds)) {
		free(p);
		return "card read failed";
	}
	for (i = 0, at = 0; i < cnt && at + 46 <= cds; i++) {
		u8 *c = p + at;
		u32 nl = le16(c + 28), xl = le16(c + 30), cl = le16(c + 32), x;
		struct zent *e;
		if (le32(c) != 0x02014b50 || at + 46 + nl + xl + cl > cds)
			break;
		if (u->ne < UZ_MAX && nl) {
			e = &u->e[u->ne++];
			memset(e, 0, sizeof(*e));
			memcpy(e->name, c + 46, nl < sizeof(e->name) - 1 ? nl : sizeof(e->name) - 1);
			e->flags = le16(c + 8);
			e->meth = le16(c + 10);
			e->crc = le32(c + 16);
			e->cs = le32(c + 20);
			e->us = le32(c + 24);
			e->lho = le32(c + 42);
			for (x = 0; x + 4 <= xl; x += 4 + le16(c + 46 + nl + x + 2)) {    /* zip64 sizes */
				u8 *q = c + 46 + nl + x;
				u32 o = 4;
				if (le16(q) != 1)
					continue;
				if (e->us == 0xffffffffu && o + 8 <= 4u + le16(q + 2)) { e->us = le64(q + o); o += 8; }
				if (e->cs == 0xffffffffu && o + 8 <= 4u + le16(q + 2)) { e->cs = le64(q + o); o += 8; }
				if (e->lho == 0xffffffffu && o + 8 <= 4u + le16(q + 2)) e->lho = le64(q + o);
			}
		}
		at += 46 + nl + xl + cl;
	}
	free(p);
	if (!u->ne)
		return "empty zip";
	return 0;
}

static u64 ze_data(struct upd *u, struct zent *e)       /* where its bytes start; 0 = bad */
{
	u8 h[30];
	if (zf_read(u, e->lho, h, 30) || le32(h) != 0x04034b50)
		return 0;
	return e->lho + 30 + le16(h + 26) + le16(h + 28);
}

static struct zent *ze_find(struct upd *u, const char *base)
{
	u32 i;
	for (i = 0; i < u->ne; i++)
		if (ieq(bname(u->e[i].name), base))
			return &u->e[i];
	return 0;
}

/* ---------- one entry as a stream: zip method (stored / deflate), then .zst ---------- */
struct es {
	struct upd *u;
	struct zent *e;
	u64 cpos, cleft, raw;
	u32 crc;
	void *inf, *zs;
	u8 *ib, *mb;
	u32 in, ip, mn, mp;
	int rend, zst, zdone, bad;
};

static const char *es_open(struct es *s, struct upd *u, struct zent *e)
{
	u32 nl = slen(e->name);
	memset(s, 0, sizeof(*s));
	s->u = u;
	s->e = e;
	s->cpos = ze_data(u, e);
	s->cleft = e->cs;
	if (!s->cpos || s->cpos + e->cs > u->zsize)
		return "damaged zip";
	if (e->flags & 1)
		return "encrypted zip";
	if (e->meth != 0 && e->meth != 8)
		return "unknown zip packing";
	s->ib = malloc(UMB);
	s->mb = malloc(UMB);
	if (!s->ib || !s->mb)
		return "Out of memory.";
	if (e->meth == 8 && !(s->inf = ds_open(1, 0, 0)))
		return "Out of memory.";
	s->zst = nl > 4 && ieq(e->name + nl - 4, ".zst");
	return 0;
}

static void es_close(struct es *s)
{
	if (s->inf)
		ds_close(s->inf);
	if (s->zs)
		ds_close(s->zs);
	if (s->ib)
		free(s->ib);
	if (s->mb)
		free(s->mb);
	s->inf = s->zs = 0;
	s->ib = s->mb = 0;
}

/* up to n zip-unpacked bytes: > 0 count, 0 = end (CRC and size checked), < 0 damaged */
static long es_raw(struct es *s, u8 *dst, u32 n)
{
	long got = 0;
	if (s->rend)
		return 0;
	if (!s->inf) {
		u32 k = s->cleft < n ? (u32)s->cleft : n;
		if (k && zf_read(s->u, s->cpos, dst, k))
			return -1;
		s->cpos += k;
		s->cleft -= k;
		got = k;
		if (!s->cleft)
			s->rend = 1;
	} else {
		while (!got && !s->rend) {
			const u8 *ip;
			u8 *op = dst;
			unsigned long il, ol = n;
			int r;
			if (s->ip == s->in && s->cleft) {
				u32 k = s->cleft < UMB ? (u32)s->cleft : UMB;
				if (zf_read(s->u, s->cpos, s->ib, k))
					return -1;
				s->cpos += k;
				s->cleft -= k;
				s->in = k;
				s->ip = 0;
			}
			ip = s->ib + s->ip;
			il = s->in - s->ip;
			r = ds_run(s->inf, &ip, &il, &op, &ol);
			s->ip = s->in - (u32)il;
			got = (long)(n - ol);
			if (r < 0 || (r == 0 && !got && il == (unsigned long)(s->in - s->ip) && !s->cleft && s->ip == s->in))
				return -1;
			if (r == 1)
				s->rend = 1;
		}
	}
	s->crc = dec_crc32(s->crc, dst, (unsigned long)got);
	s->raw += (u64)got;
	if (s->rend && (s->crc != s->e->crc || s->raw != s->e->us))
		return -1;
	return got;
}

/* up to n bytes of the entry's content (after .zst): > 0, 0 = end, < 0 damaged */
static long es_read(struct es *s, u8 *dst, u32 n)
{
	long r;
	if (!s->zst)
		return es_raw(s, dst, n);
	for (;;) {
		const u8 *ip;
		u8 *op = dst;
		unsigned long il, ol = n;
		int z;
		if (s->mp == s->mn) {
			r = es_raw(s, s->mb, UMB);
			if (r < 0)
				return -1;
			s->mn = (u32)r;
			s->mp = 0;
			if (!r)
				return s->zdone ? 0 : -1;       /* the input ended inside a frame */
		}
		if (!s->zs && !(s->zs = ds_open(2, s->mb + s->mp, s->mn - s->mp)))
			return -1;
		ip = s->mb + s->mp;
		il = s->mn - s->mp;
		z = ds_run(s->zs, &ip, &il, &op, &ol);
		s->mp = s->mn - (u32)il;
		if (z < 0)
			return -1;
		s->zdone = z == 1;
		if (n - ol)
			return (long)(n - ol);
	}
}

static int es_get(struct es *s, u8 *dst, u32 n)         /* exactly n bytes; dst 0: skipped */
{
	u8 x[64];
	while (n) {
		long r = es_read(s, dst ? dst : x, dst || n < sizeof(x) ? n : sizeof(x));
		if (r <= 0)
			return -1;
		if (dst)
			dst += r;
		n -= (u32)r;
	}
	return 0;
}

static int es_finish(struct es *s)                      /* the rest must be empty; checks the zip CRC */
{
	u8 x[64];
	long r;
	while ((r = es_read(s, x, sizeof(x))) > 0)
		s->bad = 1;
	return r < 0 || s->bad ? -1 : 0;
}

/* a small entry (metadata, script) into t: bytes, -1 = damaged / missing */
static long ze_small(struct upd *u, struct zent *e, char *t, u32 max)
{
	struct es s;
	long n = 0, r;
	memset(&s, 0, sizeof(s));
	if (!e || es_open(&s, u, e)) {
		es_close(&s);
		return -1;
	}
	while (n < (long)max - 1 && (r = es_read(&s, (u8 *)t + n, max - 1 - (u32)n)) > 0)
		n += r;
	es_close(&s);
	t[n < 0 ? 0 : n] = 0;
	return n;
}

/* ---------- protobuf (payload manifest) ---------- */
struct pbf { u32 f, t; u64 v; const u8 *d; u32 n; };
static int pb_var(const u8 **p, const u8 *e, u64 *v)
{
	u32 s = 0;
	*v = 0;
	while (*p < e && s < 64) {
		u8 c = *(*p)++;
		*v |= (u64)(c & 127) << s;
		if (c < 128)
			return 0;
		s += 7;
	}
	return -1;
}
static int pb_next(const u8 **p, const u8 *e, struct pbf *x)  /* 1 = a field, 0 = end, -1 = damaged */
{
	u64 k;
	if (*p >= e)
		return 0;
	if (pb_var(p, e, &k))
		return -1;
	x->f = (u32)(k >> 3);
	x->t = k & 7;
	x->d = 0;
	x->n = 0;
	switch (x->t) {
	case 0:
		return pb_var(p, e, &x->v) ? -1 : 1;
	case 1:
		if (e - *p < 8)
			return -1;
		x->v = le64(*p);
		*p += 8;
		return 1;
	case 5:
		if (e - *p < 4)
			return -1;
		x->v = le32(*p);
		*p += 4;
		return 1;
	case 2:
		if (pb_var(p, e, &x->v) || x->v > (u64)(e - *p))
			return -1;
		x->d = *p;
		x->n = (u32)x->v;
		*p += x->n;
		return 1;
	}
	return -1;
}
static void pb_str(char *o, u32 max, const struct pbf *x)
{
	u32 n = x->n < max - 1 ? x->n : max - 1;
	memcpy(o, x->d, n);
	o[n] = 0;
}

/* ---------- what the zip holds ---------- */
static const char *const u_dyn[] = { "system", "system_ext", "product", "vendor", "vendor_dlkm", "odm", "odm_dlkm" };
static const char *const u_magic[7] = { "ANDROID!", "ANDROID!", "VNDRBOOT", "\xd7\xb7\xab\x1e", "AVB0", "AVB0", "AVB0" };
static int u_bootidx(const char *n)
{
	int b;
	for (b = 0; b < FM_SLOTTED; b++)
		if (streq(n, fm_base[b]))
			return b;
	return -1;
}
static void u_addl(char *l, u32 max, const char *n)
{
	u32 k = slen(l);
	if (k + slen(n) + 3 < max)
		snprintf(l + k, max - k, k ? ", %s" : "%s", n);
	else if (k + 5 < max && !(k >= 3 && l[k - 1] == '.'))
		snprintf(l + k, max - k, ", ...");
}
static struct upart *u_new(struct upd *u, const char *n, int b)
{
	struct upart *p;
	if (u->np >= UP_MAX)
		return 0;
	p = &u->p[u->np++];
	memset(p, 0, sizeof(*p));
	snprintf(p->name, sizeof(p->name), "%s", n);
	p->b = b;
	return p;
}

static void u_madefor(struct upd *u, const char *dev)  /* dev: a device list from the zip */
{
	char t[32];
	u32 i = 0;
	while (*dev == ' ' || *dev == 0x22)
		dev++;
	for (; dev[i] && dev[i] != '\n' && dev[i] != 0x22 && dev[i] != ',' && i < sizeof(t) - 1; i++)
		t[i] = dev[i];
	t[i] = 0;
	if (ihas(dev, MODEL_CHIP)) {
		u->mine = 1;
		snprintf(u->made, sizeof(u->made), "%s: this phone", MODEL_CHIP);
	} else if (t[0]) {
		u->mine = -1;
		snprintf(u->made, sizeof(u->made), "%s", t);
	}
}

static void u_meta(struct upd *u)                       /* META-INF/com/android/metadata, else the updater script */
{
	char *t = malloc(16384), *l, *x;
	if (!t)
		return;
	if (ze_small(u, ze_find(u, "metadata"), t, 16384) > 0) {
		for (l = t; *l; l = x) {
			for (x = l; *x && *x != '\n'; x++)
				;
			if (*x)
				*x++ = 0;
			if (!neq(l, "pre-device=", 11))
				u_madefor(u, l + 11);
			else if (!neq(l, "post-build=", 11)) {
				char *c = l + 11;
				u32 i = 0;
				while (*c && *c != ':')
					c++;
				if (*c)
					c++;
				while (c[i] && c[i] != '/' && i < 8) {
					u->andr[i] = c[i];
					i++;
				}
				u->andr[i] = 0;
			} else if (!neq(l, "post-security-patch-level=", 26))
			{
				u32 k;
				for (k = 0; k < 7 && l[26 + k]; k++)
					u->patch[k] = l[26 + k];
				u->patch[k] = 0;
			}
		}
	} else if (ze_small(u, ze_find(u, "updater-script"), t, 16384) > 0) {
		for (l = t; *l; l++)
			if ((!neq(l, "ro.product.device", 17) || !neq(l, "ro.build.product", 16))) {
				for (x = l; *x && *x != '\n' && neq(x, "== \"", 4) && neq(x, "==\"", 3); x++)
					;
				if (*x == '=') {
					x += x[2] == ' ' ? 4 : 3;
					u_madefor(u, x);
					if (u->mine == 1)
						break;
				}
			}
	}
	free(t);
}

/* is n in a group of the payload's dynamic partition metadata */
static int pay_isdyn(struct upd *u, const char *n)
{
	const u8 *p = u->man, *end = u->man + u->manl, *q, *qe, *s, *se;
	struct pbf x, y, z;
	char t[24];
	while (pb_next(&p, end, &x) > 0) {
		if (x.f != 15 || x.t != 2)
			continue;
		for (q = x.d, qe = x.d + x.n; pb_next(&q, qe, &y) > 0;)
			if (y.f == 1 && y.t == 2)
				for (s = y.d, se = y.d + y.n; pb_next(&s, se, &z) > 0;)
					if (z.f == 3 && z.t == 2) {
						pb_str(t, sizeof(t), &z);
						if (streq(t, n))
							return 1;
					}
	}
	return 0;
}

static const char *pay_scan(struct upd *u, struct zent *e)
{
	u8 h[24];
	const u8 *p, *end;
	struct pbf x, y, z;
	u64 ml;
	u32 sl, i;
	int r, inc = 0;
	const u8 *pms[48];
	u32 pml[48], npm = 0;
	if (e->meth != 0)
		return "payload.bin is packed in the zip: unpack it on a PC";
	u->pbase = ze_data(u, e);
	if (!u->pbase || zf_read(u, u->pbase, h, 24) || neq(h, "CrAU", 4) || be64(h + 4) != 2)
		return "payload.bin: not a version 2 payload";
	ml = be64(h + 12);
	sl = (u32)h[20] << 24 | h[21] << 16 | h[22] << 8 | h[23];
	if (ml > (16u << 20) || !(u->man = malloc((u32)ml)) || zf_read(u, u->pbase + 24, u->man, (u32)ml))
		return "payload.bin: damaged";
	u->manl = (u32)ml;
	u->pbase += 24 + ml + sl;
	u->bs = 4096;
	p = u->man;
	end = p + u->manl;
	while ((r = pb_next(&p, end, &x)) > 0) {
		if (x.f == 3 && !x.t)
			u->bs = (u32)x.v;
		else if (x.f == 12 && !x.t && x.v)
			inc = 1;
		else if (x.f == 13 && x.t == 2 && npm < 48) {
			pms[npm] = x.d;
			pml[npm++] = x.n;
		} else if (x.f == 15 && x.t == 2) {
			const u8 *q = x.d, *qe = x.d + x.n;
			while (pb_next(&q, qe, &y) > 0)
				if (y.f == 1 && y.t == 2 && u->ng < 4) {
					const u8 *s = y.d, *se = y.d + y.n;
					u->grp[u->ng].name[0] = 0;
					u->grp[u->ng].max = 0;
					while (pb_next(&s, se, &z) > 0) {
						if (z.f == 1 && z.t == 2)
							pb_str(u->grp[u->ng].name, sizeof(u->grp[0].name), &z);
						else if (z.f == 2 && !z.t)
							u->grp[u->ng].max = z.v;
						else if (z.f == 3 && z.t == 2)
							u->ndyn++;
					}
					u->ng++;
				}
		}
	}
	if (r < 0 || u->bs != 4096)
		return "payload.bin: damaged";
	if (inc)
		return "Only changes to one build (incremental): not supported";
	if (!u->ng || !u->ndyn)
		return "payload.bin names no dynamic partitions";
	for (i = 0; i < npm; i++) {
		char n[24] = "";
		u64 size = 0;
		const u8 *sh = 0;
		int old = 0, bad = 0, b;
		struct upart *up;
		p = pms[i];
		end = p + pml[i];
		while (pb_next(&p, end, &x) > 0) {
			if (x.f == 1 && x.t == 2)
				pb_str(n, sizeof(n), &x);
			else if (x.f == 6)
				old = 1;
			else if (x.f == 7 && x.t == 2) {
				const u8 *q = x.d, *qe = x.d + x.n;
				while (pb_next(&q, qe, &y) > 0) {
					if (y.f == 1 && !y.t)
						size = y.v;
					else if (y.f == 2 && y.t == 2 && y.n == 32)
						sh = y.d;
				}
			} else if (x.f == 8 && x.t == 2) {
				const u8 *q = x.d, *qe = x.d + x.n;
				while (pb_next(&q, qe, &y) > 0)
					if ((y.f == 1 && !(y.v == 0 || y.v == 1 || y.v == 6 || y.v == 7 || y.v == 8 || y.v == 14)) || y.f == 4)
						bad = 1;
			}
		}
		if (old || bad)
			return "Only changes to one build (incremental): not supported";
		b = u_bootidx(n);
		if (b < 0 && !pay_isdyn(u, n)) {
			u_addl(u->skip, sizeof(u->skip), n);
			continue;
		}
		if (!(up = u_new(u, n, b)))
			return "too many partitions";
		up->size = size;
		up->pm = pms[i];
		up->pml = pml[i];
		if (sh) {
			memcpy(up->sha, sh, 32);
			up->hs = 1;
		}
		u->unpacked += size;
	}
	return 0;
}

/* the group of a payload partition: the dynamic metadata lists its names */
static void pay_groups(struct upd *u)
{
	const u8 *p = u->man, *end = u->man + u->manl, *q, *qe, *s, *se;
	struct pbf x, y, z;
	u32 i;
	while (pb_next(&p, end, &x) > 0) {
		if (x.f != 15 || x.t != 2)
			continue;
		q = x.d;
		qe = x.d + x.n;
		while (pb_next(&q, qe, &y) > 0) {
			char g[24] = "", n[24];
			if (y.f != 1 || y.t != 2)
				continue;
			s = y.d;
			se = y.d + y.n;
			while (pb_next(&s, se, &z) > 0)
				if (z.f == 1 && z.t == 2)
					pb_str(g, sizeof(g), &z);
			s = y.d;
			while (pb_next(&s, se, &z) > 0)
				if (z.f == 3 && z.t == 2) {
					pb_str(n, sizeof(n), &z);
					for (i = 0; i < u->np; i++)
						if (u->p[i].b < 0 && streq(u->p[i].name, n))
							snprintf(u->p[i].grp, sizeof(u->p[i].grp), "%s", g);
				}
		}
	}
}

static int u_isimg(const char *n, char *base)           /* <base>.img / .bin / .img.zst / .bin.zst */
{
	u32 k = slen(n), m;
	if (k > 4 && ieq(n + k - 4, ".zst"))
		k -= 4;
	if (k < 5 || (neq(n + k - 4, ".img", 4) && neq(n + k - 4, ".bin", 4) && neq(n + k - 4, ".IMG", 4)))
		return 0;
	m = k - 4 < 23 ? k - 4 : 23;
	memcpy(base, n, m);
	base[m] = 0;
	return m > 0;
}

static const char *u_scan(struct upd *u)
{
	struct zent *e;
	char b[24];
	u32 i, j;
	const char *err;
	u_meta(u);
	if ((e = ze_find(u, "payload.bin"))) {
		u->kind = UK_PAY;
		if ((err = pay_scan(u, e)))
			return err;
		pay_groups(u);
	} else if (ze_find(u, "super.img") || ze_find(u, "super.img.zst")) {
		u->kind = UK_SUPER;
		for (i = 0; i < u->ne; i++) {
			int bi;
			struct upart *p;
			if (!u_isimg(bname(u->e[i].name), b))
				continue;
			if (slen(b) > 2 && b[slen(b) - 2] == '_' && (b[slen(b) - 1] == 'a'))
				b[slen(b) - 2] = 0;
			else if (slen(b) > 2 && b[slen(b) - 2] == '_' && b[slen(b) - 1] == 'b')
				continue;
			bi = streq(b, "super") ? B_SUPER : u_bootidx(b);
			if (bi < 0) {
				u_addl(u->skip, sizeof(u->skip), b);
				continue;
			}
			for (j = 0; j < u->np && u->p[j].b != bi; j++)
				;
			if (j < u->np || !(p = u_new(u, b, bi)))
				continue;
			p->ze = &u->e[i];
			u->unpacked += u->e[i].us;
		}
	} else {
		int sys = 0;
		for (i = 0; i < u->ne; i++)
			if (ihas(bname(u->e[i].name), ".new.dat"))
				return "Old zip kind (system.new.dat): not supported";
		for (i = 0; i < u->ne; i++) {
			int bi, d = 0;
			struct upart *p;
			if (!u_isimg(bname(u->e[i].name), b))
				continue;
			bi = u_bootidx(b);
			for (j = 0; j < sizeof(u_dyn) / sizeof(u_dyn[0]); j++)
				d |= streq(b, u_dyn[j]);
			if (bi < 0 && !d && streq(b, "recovery"))
				bi = -2;                /* recovery lives in vendor_boot here: checked in step 1 */
			if (bi < 0 && bi != -2 && !d) {
				u_addl(u->skip, sizeof(u->skip), b);
				continue;
			}
			for (j = 0; j < u->np && !streq(u->p[j].name, b); j++)
				;
			if (j < u->np || !(p = u_new(u, b, bi == -2 ? 2 : bi)))
				continue;
			if (bi == -2)
				p->borrowed = 2;        /* only if it really is a vendor_boot (step 1) */
			p->ze = &u->e[i];
			sys |= streq(b, "system");
			if (d) {
				p->b = -1;
				snprintf(p->grp, sizeof(p->grp), "main");
			}
			u->unpacked += u->e[i].us;
		}
		if (!sys)
			return u->np ? "No system image in this zip" : "No ROM in this zip";
		u->kind = UK_REC;
		u->ng = 1;
		snprintf(u->grp[0].name, sizeof(u->grp[0].name), "main");
	}
	/* a recovery.img next to a vendor_boot.img is not needed */
	for (i = 0; i < u->np; i++)
		if (u->p[i].borrowed == 2)
			for (j = 0; j < u->np; j++)
				if (j != i && u->p[j].b == 2 && !u->p[j].borrowed) {
					u->p[i] = u->p[--u->np];
					break;
				}
	for (i = 0; i < u->np; i++)
		if (u->p[i].b >= 0 && u->p[i].b != B_SUPER)
			u_addl(u->wr, sizeof(u->wr), fm_base[u->p[i].b]);
		else if (u->p[i].b < 0)
			u_addl(u->dyn, sizeof(u->dyn), u->p[i].name);
	{
		int boot = 0, vb = 0;
		for (i = 0; i < u->np; i++) {
			boot |= u->p[i].b == 0;
			vb |= u->p[i].b == 2;
		}
		if (!boot)
			return "No boot image in this zip";
		if (!vb)
			return "No vendor_boot image in this zip";
	}
	if (u->mine < 0)
		return "Made for another phone";
	return 0;
}

/* ---------- step 1: check every byte ---------- */
static void u_prog(struct upd *u, int force);

static const char *pay_op(struct upd *u, struct upart *p, const struct pbf *op, void *dev, u64 base, u64 room, int write)
{
	const u8 *q = op->d, *qe = op->d + op->n, *sh = 0;
	struct pbf x, y;
	u32 type = 0;
	u64 doff = 0, dlen = 0, blocks = 0, o;
	long got;
	while (pb_next(&q, qe, &x) > 0) {
		if (x.f == 1 && !x.t)
			type = (u32)x.v;
		else if (x.f == 2 && !x.t)
			doff = x.v;
		else if (x.f == 3 && !x.t)
			dlen = x.v;
		else if (x.f == 8 && x.t == 2 && x.n == 32)
			sh = x.d;
		else if (x.f == 6 && x.t == 2) {
			const u8 *s = x.d, *se = x.d + x.n;
			u64 st = 0, nb = 0;
			while (pb_next(&s, se, &y) > 0) {
				if (y.f == 1 && !y.t)
					st = y.v;
				else if (y.f == 2 && !y.t)
					nb = y.v;
			}
			if ((st + nb) * u->bs > ((room + u->bs - 1) / u->bs) * u->bs || nb > (1u << 30))
				return "damaged (operation outside its partition)";
			blocks += nb;
		}
	}
	if (type == 6 || type == 7) {           /* zero / discard: zeros are written */
		got = 0;
	} else {
		if (dlen > OP_MAX || blocks * u->bs > OP_MAX)
			return "an operation is too big";
		if (dlen > u->ibn || blocks * u->bs > u->obn)
			return "Out of memory.";
		wdt_kick();                     /* one operation can be 64 MB */
		if (zf_read(u, u->pbase + doff, u->ib, (u32)dlen))
			return "card read failed";
		wdt_kick();
		if (sh) {
			u8 d[32];
			sha256_init(&u->h);
			sha256_update(&u->h, u->ib, dlen);
			sha256_final(&u->h, d);
			if (neq(d, sh, 32))
				return "data damaged (checksum)";
		}
		switch (type) {
		case 0:
			if (dlen > blocks * u->bs)
				return "damaged operation";
			memcpy(u->ob, u->ib, (u32)dlen);
			got = (long)dlen;
			break;
		case 1: got = dec_bz2(u->ib, dlen, u->ob, blocks * u->bs); break;
		case 8: got = dec_xz(u->ib, dlen, u->ob, blocks * u->bs); break;
		default: got = dec_zstd(u->ib, dlen, u->ob, blocks * u->bs); break;
		}
		if (got < 0)
			return got == -2 ? "Out of memory." : "data damaged (unpacking)";
		if ((u64)got < blocks * u->bs)
			memset(u->ob + got, 0, (u32)(blocks * u->bs - (u64)got));
	}
	u->sdone += write ? blocks * u->bs : dlen;
	u->adone += write ? blocks * u->bs : dlen;
	if (!write)
		return 0;
	/* the extents in order: pieces of the output (or zeros) */
	q = op->d;
	o = 0;
	while (pb_next(&q, qe, &x) > 0) {
		const u8 *s, *se;
		u64 st = 0, nb = 0, at, left;
		if (x.f != 6 || x.t != 2)
			continue;
		s = x.d;
		se = x.d + x.n;
		while (pb_next(&s, se, &y) > 0) {
			if (y.f == 1 && !y.t)
				st = y.v;
			else if (y.f == 2 && !y.t)
				nb = y.v;
		}
		at = base + st * u->bs;
		left = nb * u->bs;
		while (left) {
			u32 n = left < UCH ? (u32)left : UCH;
			const u8 *src = type == 6 || type == 7 ? u->zb : u->ob + o;
			if (bio_write(dev, src, at, n) != (long)n)
				return "write failed";
			if (bio_read(dev, u->cb, at, n) != (long)n)
				return "read back failed";
			if (neq(src, u->cb, n))
				return "READ BACK DIFFERS";
			at += n;
			left -= n;
			if (!(type == 6 || type == 7))
				o += n;
			wdt_kick();
		}
	}
	u_prog(u, 0);
	(void)p;
	return 0;
}

static const char *pay_part(struct upd *u, struct upart *p, void *dev, u64 base, u64 room, int write)
{
	const u8 *q = p->pm, *qe = p->pm + p->pml;
	struct pbf x;
	const char *e;
	while (pb_next(&q, qe, &x) > 0)
		if (x.f == 8 && x.t == 2) {
			if ((e = pay_op(u, p, &x, dev, base, room, write)))
				return e;
			u_prog(u, 0);
		}
	return 0;
}

/* sinks for one image: step 1 (hash + head + pieces), step 3 (write + read back) */
struct isink { struct upd *u; struct upart *p; void *dev; u64 base, room; int write; };
static const char *sink(struct isink *k, u64 off, const u8 *buf, u32 n)
{
	struct upd *u = k->u;
	struct upart *p = k->p;
	if (!k->write) {
		if (!buf)
			return 0;
		if (off < HEADN)
			memcpy(u->head + off, buf, (u32)(HEADN - off < n ? HEADN - off : n));
		sha256_update(&u->h, buf, n);
		if (!p->norg) {
			if (p->nrg && p->rg[p->nrg - 1].off + p->rg[p->nrg - 1].len == off)
				p->rg[p->nrg - 1].len += n;
			else if (p->nrg < REG_MAX)
				p->rg[p->nrg++] = (struct reg){ off, n };
			else
				p->norg = 1;
		}
		return 0;
	}
	if (!buf)
		return 0;
	if (off + n > k->room)
		return "does not fit";
	if (bio_write(k->dev, buf, k->base + off, n) != (long)n)
		return "write failed";
	if (bio_read(k->dev, u->cb, k->base + off, n) != (long)n)
		return "read back failed";
	if (neq(buf, u->cb, n))
		return "READ BACK DIFFERS";
	return 0;
}

static const char *img_run(struct isink *k)
{
	struct upd *u = k->u;
	struct upart *p = k->p;
	struct es s;
	const char *e = 0;
	u8 h[28];
	u64 off = 0;
	long r;
	u64 c0 = 0;
	if ((e = es_open(&s, u, p->ze)))
		goto out;
#define ADV(x) do { u->sdone += (x); u->adone += (x); u_prog(u, 0); wdt_kick(); } while (0)
	if (es_get(&s, h, 28)) {
		e = "data damaged";
		goto out;
	}
	if (le32(h) == 0xed26ff3a) {            /* Android sparse image */
		u32 hs = le16(h + 8), cs = le16(h + 10), bsz = le32(h + 12), nc = le32(h + 20), i, total = le32(h + 16);
		u8 c[12];
		if (hs < 28 || cs < 12 || !bsz || bsz % 4 || bsz > UCH || es_get(&s, 0, hs - 28)) {
			e = "bad sparse image";
			goto out;
		}
		for (i = 0; i < nc && !e; i++) {
			u32 t, nb;
			u64 by;
			if (es_get(&s, c, 12) || (cs > 12 && es_get(&s, 0, cs - 12))) {
				e = "data damaged";
				break;
			}
			t = le16(c);
			nb = le32(c + 4);
			by = (u64)nb * bsz;
			if (off + by > (u64)total * bsz) {
				e = "bad sparse image";
				break;
			}
			if (t == 0xcac1) {
				while (by && !e) {
					u32 n = by < UCH ? (u32)by : UCH;
					if (es_get(&s, u->wb, n))
						e = "data damaged";
					else
						e = sink(k, off, u->wb, n);
					off += n;
					by -= n;
					ADV(k->write ? n : n);
				}
			} else if (t == 0xcac2) {
				u32 v, q;
				if (es_get(&s, (u8 *)&v, 4)) {
					e = "data damaged";
					break;
				}
				for (q = 0; q < UCH / 4; q++)
					((u32 *)u->wb)[q] = v;
				while (by && !e) {
					u32 n = by < UCH ? (u32)by : UCH;
					e = sink(k, off, u->wb, n);
					off += n;
					by -= n;
					ADV(n);
				}
			} else if (t == 0xcac3) {
				e = sink(k, off, 0, (u32)0);
				off += by;
			} else if (t == 0xcac4) {
				if (es_get(&s, 0, 4))
					e = "data damaged";
			} else
				e = "bad sparse image";
		}
		if (!e && off != (u64)total * bsz)
			e = "bad sparse image";
	} else {
		memcpy(u->wb, h, 28);
		c0 = 28;
		for (;;) {
			r = es_read(&s, u->wb + c0, UCH - (u32)c0);
			if (r < 0) {
				e = "data damaged";
				break;
			}
			if (!r && !c0)
				break;
			c0 += (u64)r;
			if (c0 == UCH || !r) {
				if ((e = sink(k, off, u->wb, (u32)c0)))
					break;
				off += c0;
				ADV(c0);
				c0 = 0;
				if (!r)
					break;
			}
		}
	}
	if (!e && es_finish(&s))
		e = "data damaged (zip checksum)";
#undef ADV
out:
	es_close(&s);
	if (!e && !k->write)
		p->size = off;
	return e;
}

/* LP metadata (super): same as morpheus_install.py lp_meta / build_super, virtual A/B */
struct lpp { const char *name, *grp; u64 sec, cnt; };
static void lp_name(u8 *d, const char *s) { u32 n = slen(s); memset(d, 0, 36); memcpy(d, s, n < 36 ? n : 36); }
static u32 lp_build(struct upd *u, u8 *out)             /* geometry (4096) + metadata (65536) -> out; 0 = too big */
{
	u8 *geo = out, *m = out + 4096, *t, d[32];
	u32 np = 0, ne = 0, ng, i, j, pt, et, gt, bt, tl;
	char nm[40];
	memset(out, 0, 4096 + 65536);
	t = m + 256;
	/* partitions: name_a (with its extent), name_b (none) */
	pt = 0;
	for (i = 0; i < u->np; i++) {
		struct upart *p = &u->p[i];
		u32 gi = 1;
		if (p->b != -1)
			continue;
		for (j = 0; j < u->ng; j++)
			if (streq(u->grp[j].name, p->grp))
				gi = 1 + 2 * j;
		snprintf(nm, sizeof(nm), "%s_a", p->name);
		lp_name(t + pt, nm);
		w32(t + pt + 36, 1);
		w32(t + pt + 40, ne);
		w32(t + pt + 44, p->size ? 1 : 0);
		w32(t + pt + 48, gi);
		ne += p->size ? 1 : 0;
		pt += 52;
		snprintf(nm, sizeof(nm), "%s_b", p->name);
		lp_name(t + pt, nm);
		w32(t + pt + 36, 1);
		w32(t + pt + 40, ne);
		w32(t + pt + 44, 0);
		w32(t + pt + 48, gi + 1);
		pt += 52;
		np += 2;
	}
	et = pt;
	for (i = 0; i < u->np; i++) {
		struct upart *p = &u->p[i];
		if (p->b != -1 || !p->size)
			continue;
		w64(t + et, (p->size + 4095) / 4096 * 8);
		w32(t + et + 8, 0);
		w64(t + et + 12, p->at / 512);
		w32(t + et + 20, 0);
		et += 24;
	}
	gt = et;
	lp_name(t + gt, "default");
	gt += 48;
	for (j = 0; j < u->ng; j++) {
		snprintf(nm, sizeof(nm), "%s_a", u->grp[j].name);
		lp_name(t + gt, nm);
		w64(t + gt + 40, u->grp[j].max);
		gt += 48;
		snprintf(nm, sizeof(nm), "%s_b", u->grp[j].name);
		lp_name(t + gt, nm);
		w64(t + gt + 40, u->grp[j].max);
		gt += 48;
	}
	ng = 1 + 2 * u->ng;
	bt = gt;
	w64(t + bt, 2048);
	w32(t + bt + 8, 512 << 10);
	w32(t + bt + 12, 0);
	w64(t + bt + 16, u->sup_size);
	lp_name(t + bt + 24, "super");
	w32(t + bt + 60, 0);
	tl = bt + 64;
	if (256 + tl > 65536)
		return 0;
	w32(m, 0x414C5030);
	w16(m + 4, 10);
	w16(m + 6, 2);
	w32(m + 8, 256);
	w32(m + 44, tl);
	sha256_init(&u->h);
	sha256_update(&u->h, t, tl);
	sha256_final(&u->h, m + 48);
	w32(m + 80, 0); w32(m + 84, np); w32(m + 88, 52);
	w32(m + 92, pt); w32(m + 96, ne); w32(m + 100, 24);
	w32(m + 104, et); w32(m + 108, ng); w32(m + 112, 48);
	w32(m + 116, gt); w32(m + 120, 1); w32(m + 124, 64);
	w32(m + 128, 1);                        /* virtual A/B */
	sha256_init(&u->h);
	sha256_update(&u->h, m, 256);
	sha256_final(&u->h, d);
	memcpy(m + 12, d, 32);
	w32(geo, 0x616C4467);
	w32(geo + 4, 52);
	w32(geo + 40, 65536);
	w32(geo + 44, 3);
	w32(geo + 48, 4096);
	sha256_init(&u->h);
	sha256_update(&u->h, geo, 52);
	sha256_final(&u->h, d);
	memcpy(geo + 8, d, 32);
	return 4096 + 65536;
}

/* super's layout: partitions one after the other from 1 MB, each on 1 MB */
static const char *lp_layout(struct upd *u)
{
	u64 pos = 1u << 20;
	u32 i, j;
	for (j = 0; j < u->ng; j++) {
		u64 used = 0;
		for (i = 0; i < u->np; i++) {
			struct upart *p = &u->p[i];
			if (p->b != -1 || !streq(p->grp, u->grp[j].name))
				continue;
			p->at = pos;
			pos += ((p->size + 4095) / 4096 * 4096 + (1u << 20) - 1) & ~(u64)((1u << 20) - 1);
			used += p->size;
		}
		if (u->grp[j].max && used > u->grp[j].max)
			return "the ROM is bigger than its group allows";
	}
	for (i = 0; i < u->np; i++)
		if (u->p[i].b == -1 && !u->p[i].at && u->p[i].size)
			return "a partition has no group";
	if (pos > u->sup_size)
		return "the ROM is too big for this phone's super";
	return 0;
}

/* super.img from the zip: its own metadata must fit this phone and hold a system for slot a */
static const char *lp_check(struct upd *u)
{
	const u8 *g = u->head + 4096, *m = u->head + 12288, *t;
	u32 hs, ts, i, n, o;
	int sys = 0;
	if (le32(g) != 0x616C4467 || le32(m) != 0x414C5030)
		return "super.img: no metadata";
	hs = le32(m + 8);
	ts = le32(m + 44);
	if (hs > 256 || hs + ts > 65536)
		return "super.img: damaged metadata";
	t = m + hs;
	if (le64(t + le32(m + 116) + 16) > u->sup_size)
		return "super.img is too big for this phone";
	n = le32(m + 84);
	o = le32(m + 80);
	for (i = 0; i < n && o + 52 * (i + 1) <= ts; i++)
		if (!neq(t + o + 52 * i, "system_a", 9) && le32(t + o + 52 * i + 44))
			sys = 1;
	return sys ? 0 : "super.img has no system for slot a";
}

static const char *u_check(struct upd *u)
{
	u32 i;
	const char *e;
	for (i = 0; i < u->np; i++) {
		struct upart *p = &u->p[i];
		u->what = p->name;
		u_prog(u, 1);
		if (u->kind == UK_PAY) {
			if ((e = pay_part(u, p, 0, 0, p->size, 0)))
				return e;
			continue;
		}
		{
			struct isink k = { u, p, 0, 0, ~0ull, 0 };
			if (!p->rg && !(p->rg = malloc(sizeof(*p->rg) * REG_MAX)))
				return "Out of memory.";
			p->nrg = 0;
			p->norg = 0;
			memset(u->head, 0, HEADN);
			sha256_init(&u->h);
			if ((e = img_run(&k)))
				return e;
			sha256_final(&u->h, p->sha);
			p->hs = 1;
		}
		if (p->borrowed == 2) {                 /* recovery.img: only as vendor_boot */
			if (neq(u->head, "VNDRBOOT", 8)) {
				p->b = -3;
				u_addl(u->skip, sizeof(u->skip), p->name);
				continue;
			}
			p->borrowed = 0;
		}
		if (p->b >= 0 && p->b < FM_SLOTTED) {
			int blank = p->b == 1;
			u32 j;
			for (j = 0; blank && j < 64; j++)
				blank = !u->head[j];
			if (!blank && neq(u->head, u_magic[p->b], slen(u_magic[p->b]) < 8 ? slen(u_magic[p->b]) : 8)) {
				snprintf(u->err, sizeof(u->err), "%s.img is not a %s image", p->name, fm_base[p->b]);
				return u->err;
			}
		} else if (p->b == B_SUPER) {
			if ((e = lp_check(u)))
				return e;
		} else if (p->b == -1) {
			if (le32(u->head + 1024) != 0xe0f5e1e2 && le16(u->head + 1024 + 56) != 0xef53) {
				snprintf(u->err, sizeof(u->err), "%s.img is neither erofs nor ext4", p->name);
				return u->err;
			}
		}
	}
	for (i = 0; i < u->np; i++)                     /* a recovery.img that was no vendor_boot */
		if (u->p[i].b == -3)
			u->p[i--] = u->p[--u->np];
	return 0;
}

/* ---------- the job ---------- */
static void u_nostep(void *ctx, int step) { (void)ctx; (void)step; }

static void u_prog(struct upd *u, int force)            /* prog.c: one bar per step */
{
	static const char *const n[4] = { "Checking the zip", "Backing up %s", "Writing to the phone", "Reading back (check)" };
	struct pstep p[4];
	char t[RT(96)], bk[RT(48)], note[2][RT(32)], nm[RN(8)], cr[RT(48)];
	u32 now = cur_ms(), i, k = 0;
	int y;
	wdt_kick();                             /* called for every piece of every step: checking a payload.bin had no other place for it (reset at 62 MB, 2026-12-26) */
	shot_busy();
	if (!force && now - u->last < 300)
		return;
	u->last = now;
	rom_name(nm, u->num);
	memset(p, 0, sizeof(p));
	snprintf(bk, sizeof(bk), n[1], nm);
	snprintf(note[0], sizeof(note[0]), "done, %u parts", u->np);
	snprintf(note[1], sizeof(note[1]), "done, BACKUP%02u", u->bknum);
	for (i = 1; i <= 4; i++) {
		if (i == 2 && !u->backup)
			continue;               /* not asked for: no bar */
		p[k].name = i == 2 ? bk : n[i - 1];
		p[k].wr = i == 2 || i == 3;
		p[k].state = (int)i < u->step ? 2 : (int)i == u->step;
		p[k].note = i <= 2 ? note[i - 1] : 0;
		p[k].done = u->sdone;
		p[k++].total = u->stot;
	}
	snprintf(t, sizeof(t), "Installing into %s", nm);
	snprintf(cr, sizeof(cr), "%s  >  UPDATE", nm);
	y = ps_top(cr, t, C_ITEM, u->what ? u->what : "", "Zip", u->f.name, p, k);
	y = ps_left(y, u->adone, u->atot, u->t0, 0);
	m_text(XL, y, "Keep the phone on. Don't take out the SD card.", 2, C_WARN, 0);
	if (u->step < 3)
		m_text(XL, y + 50, "Nothing is written yet.", 2, C_LABEL, 0);
	else if (u->bknum) {
		snprintf(t, sizeof(t), "If it stops: restore BACKUP%02u on", u->bknum);
		m_text(XL, y + 50, t, 2, C_LABEL, 0);
		m_text(XL, y + 94, "the ROM's page (Backups).", 2, C_LABEL, 0);
	}
	m_flush();
}

static void u_step(struct upd *u, int s, u64 tot)
{
	u->step = s;
	u->sdone = 0;
	u->stot = tot;
	u->what = 0;
	u_prog(u, 1);
}

struct ubk { struct prog pg; struct upd *u; u64 base, bk; };
static void ubk_cb(struct prog *pg)
{
	struct ubk *k = (struct ubk *)pg;
	k->u->stot = pg->stot;                  /* what is really saved (super: its used part), counted once */
	k->u->sdone = pg->done / 2;
	k->u->adone = k->base + (pg->total ? pg->done * (k->bk >> 20) / pg->total << 20 : 0);
	k->u->what = pg->name;
	u_prog(k->u, 0);
}

static void *u_dev(struct upd *u, int b, u64 *size, char *nm)       /* the target ROM's partition b */
{
	struct rom *r = rom_get(u->g, u->num);
	u64 by = 0;
	void *d;
	if (!r || rom_part(u->g, r, b, nm, &by) < 0)
		return 0;
	d = bio_open_by_label(nm);
	if (d)
		*size = *(u64 *)((u8 *)d + 0x20);
	return d;
}

static const char *u_zero(struct upd *u, int b, u64 n)        /* the first n bytes of partition b */
{
	char nm[40];
	u64 sz, at = 0;
	void *d = u_dev(u, b, &sz, nm);
	const char *e = 0;
	if (!d)
		return "partition missing";
	if (n > sz)
		n = sz;
	while (at < n && !e) {
		u32 k = n - at < UMB ? (u32)(n - at) : UMB;
		if (bio_write(d, u->zb, at, k) != (long)k)
			e = "write failed";
		at += k;
	}
	bio_close(d);
	return e;
}

static const char *const u_borrow[] = { "dtbo", "vbmeta", "vbmeta_system", "vbmeta_vendor" };
static const char *u_lend(struct upd *u)                /* what the zip lacks: from the running ROM; vbmeta flags 3 */
{
	u32 i, j;
	for (i = 0; i < 4; i++) {
		int b = u_bootidx(u_borrow[i]), have = 0;
		char nm[40], src[40];
		u64 sz, ssz, at;
		void *d, *s;
		for (j = 0; j < u->np; j++)
			have |= u->p[j].b == b;
		if (have)
			continue;
		if (!(d = u_dev(u, b, &sz, nm)))
			return "partition missing";
		if (u->num != u->active) {
			snprintf(src, sizeof(src), "%s_a", u_borrow[i]);
			s = bio_open_by_label(src);
			if (!s) {
				bio_close(d);
				return "partition missing";
			}
			ssz = *(u64 *)((u8 *)s + 0x20);
			for (at = 0; at < ssz && at < sz;) {
				u32 k = ssz - at < UCH ? (u32)(ssz - at) : UCH;
				if (bio_read(s, u->wb, at, k) != (long)k || bio_write(d, u->wb, at, k) != (long)k ||
				    bio_read(d, u->cb, at, k) != (long)k || neq(u->wb, u->cb, k)) {
					bio_close(s);
					bio_close(d);
					return "copy from the running ROM failed";
				}
				at += k;
				wdt_kick();
			}
			bio_close(s);
			snprintf(u->err, sizeof(u->err), "copied from the running ROM: %s", u_borrow[i]);
			ulog(u, u->err);
			u->err[0] = 0;
		}
		if (b == 4 && bio_read(d, u->wb, 0, 4096) == 4096 && !neq(u->wb, "AVB0", 4) && (u->wb[123] & 3) != 3) {
			u->wb[123] |= 3;                /* flags (big endian u32 at 120): verity + verification off */
			if (bio_write(d, u->wb, 0, 4096) != 4096 || bio_read(d, u->cb, 0, 4096) != 4096 || neq(u->wb, u->cb, 4096)) {
				bio_close(d);
				return "vbmeta write failed";
			}
			ulog(u, "vbmeta: verity and verification off");
		}
		bio_close(d);
	}
	return 0;
}

static const char *u_part(struct upd *u, struct upart *p, int write)    /* step 3 (write) or 4 (read back) of one partition */
{
	char nm[40];
	u64 sz = 0, base = 0, room;
	void *d;
	const char *e = 0;
	u->what = p->name;
	u_prog(u, 1);
	d = p->b == -1 ? (bio_open_by_label(u->supn)) : u_dev(u, p->b, &sz, nm);
	if (!d)
		return "partition missing";
	if (p->b == -1) {
		sz = *(u64 *)((u8 *)d + 0x20);
		base = p->at;
		room = (p->size + 4095) / 4096 * 4096;
	} else
		room = sz;
	if (p->size > room || base + room > sz) {
		bio_close(d);
		snprintf(u->err, sizeof(u->err), "%s does not fit", p->name);
		return u->err;
	}
	if (write) {
		if (u->kind == UK_PAY)
			e = pay_part(u, p, d, base, room, 1);
		else {
			struct isink k = { u, p, d, base, room, 1 };
			e = img_run(&k);
		}
	} else if (p->hs) {                     /* read back: the hash of what was written */
		u8 h[32];
		u32 i;
		struct reg one = { 0, p->size };
		struct reg *rg = u->kind == UK_PAY || !p->rg ? &one : p->rg;
		u32 n = u->kind == UK_PAY || !p->rg ? 1 : p->nrg;
		if (u->kind != UK_PAY && p->norg)
			n = 0;                  /* too many pieces: they were read back while writing */
		sha256_init(&u->h);
		for (i = 0; i < n && !e; i++) {
			u64 at = rg[i].off, left = rg[i].len;
			while (left && !e) {
				u32 k = left < UCH ? (u32)left : UCH;
				if (bio_read(d, u->cb, base + at, k) != (long)k)
					e = "read back failed";
				else
					sha256_update(&u->h, u->cb, k);
				at += k;
				left -= k;
				u->sdone += k;
				u->adone += k;
				u_prog(u, 0);
				wdt_kick();
			}
		}
		sha256_final(&u->h, h);
		if (!e && n && neq(h, p->sha, 32)) {
			snprintf(u->err, sizeof(u->err), "%s: READ BACK DIFFERS", p->name);
			e = u->err;
		}
	}
	bio_close(d);
	return e;
}

static const char *u_super_meta(struct upd *u)          /* geometry x2 + metadata x6 */
{
	void *d = bio_open_by_label(u->supn);
	u8 *m = u->wb;
	u32 i, n;
	const char *e = 0;
	if (!d)
		return "super missing";
	if (!lp_build(u, u->cb))                /* cb: geometry (4096) + metadata (65536) */
		e = "super metadata too big";
	if (!e) {                               /* m: 0 zero, 4096 geometry, 8192 its copy, 12288 metadata x6 */
		memset(m, 0, 4096);
		memcpy(m + 4096, u->cb, 4096);
		memcpy(m + 8192, u->cb, 4096);
		for (i = 0; i < 6; i++)
			memcpy(m + 12288 + 65536 * i, u->cb + 4096, 65536);
		n = 12288 + 6 * 65536;
		if (bio_write(d, m, 0, n) != (long)n || bio_read(d, u->cb, 0, n) != (long)n || neq(m, u->cb, n))
			e = "super metadata: write failed";
	}
	bio_close(d);
	return e;
}

static void u_logfile(struct upd *u)
{
	clus_t dir;
	char n83[12], name[24], t[200];
	struct dent de;
	u32 i;
	if (!u->v.dev || kl_dir(&u->v, &dir))
		return;
	for (i = 1; i < 1000000; i++) {
		kl_n83(n83, name, i, "U");
		if (dir_find(&u->v, dir, n83, &de))
			break;
	}
	snprintf(t, sizeof(t), "Morpheus %s: %s into ROM %u", MORPHEUS_REL, u->f.name, u->num);
	{
		u32 n = slen(t);
		if (u->logn + n + 2 < sizeof(u->log)) {
			u32 q;
			for (q = u->logn; q--;)
				u->log[q + n + 1] = u->log[q];
			memcpy(u->log, t, n);
			u->log[n] = '\n';
			u->logn += n + 1;
		}
	}
	{                                       /* the file is UTF-8 (Russian, Turkish) */
		char *o = malloc(2 * u->logn + 1);
		if (!kl_file(&u->v, dir, n83, name, o ? o : u->log, o ? txt_utf8(o, u->log, u->logn) : u->logn))
			snprintf(u->logname, sizeof(u->logname), "MORPHEUS/LOGS/%s", name);
		if (o)
			free(o);
	}
}

/* the whole install; 0 = done. u->step = where it stopped */
static const char *u_run(struct upd *u)
{
	const char *e;
	u32 i;
	u64 bk = 0;
	char t[96], nm[40];
	struct rbn *rn = 0;
	u32 mask = 0;
	u->wb = malloc(UCH);
	u->cb = malloc(12288 + 6 * 65536 > UCH ? 12288 + 6 * 65536 : UCH);
	u->zb = malloc(UMB);
	u->head = malloc(HEADN);
	if (!u->wb || !u->cb || !u->zb || !u->head)
		return "Out of memory.";
	memset(u->zb, 0, UMB);
	{                                       /* the target's super: its size bounds the layout */
		struct rom *r = rom_get(u->g, u->num);
		u64 by;
		void *d;
		if (!r || rom_part(u->g, r, B_SUPER, u->supn, &by) < 0 || !(d = bio_open_by_label(u->supn)))
			return "super missing";
		u->sup_size = *(u64 *)((u8 *)d + 0x20);
		bio_close(d);
		if (u->sup_size < (8u << 20))
			return "super missing";
		if (u->kind == UK_REC)
			u->grp[0].max = u->sup_size - (2u << 20);
	}
	if (u->kind == UK_PAY) {                /* buffers for the biggest operation */
		u->ibn = u->obn = 8u << 20;
		u->ib = malloc(u->ibn);
		u->ob = malloc(u->obn);
		if (!u->ib || !u->ob)
			return "Out of memory.";
	}
	if (u->backup && (rn = malloc(sizeof(*rn)))) {
		rb_names(u->g, u->num, rn);
		mask = rn->avail;
		for (i = 0; i < NPART; i++)
			if (mask >> i & 1)
				bk += rn->size[i];
	}
	u->atot = u->zsize + bk + 2 * u->unpacked;
	u->t0 = cur_ms();
	/* 1 */
	u_step(u, 1, u->zsize);
	if ((e = u_check(u)))
		return e;
	u->unpacked = 0;
	for (i = 0; i < u->np; i++)
		u->unpacked += u->p[i].size;
	u->atot = u->adone + bk + 2 * u->unpacked;
	if (u->kind != UK_SUPER && (e = lp_layout(u)))
		return e;
	for (i = 0; i < u->np; i++) {
		struct upart *p = &u->p[i];
		u64 sz;
		void *d;
		if (p->b < 0 || p->b == B_SUPER)
			continue;
		if (!(d = u_dev(u, p->b, &sz, nm)))
			return "partition missing";
		bio_close(d);
		if (p->size > sz) {
			snprintf(u->err, sizeof(u->err), "%s.img is too big", p->name);
			return u->err;
		}
	}
	snprintf(t, sizeof(t), "1. zip checked: %u parts, all complete", u->np);
	ulog(u, t);
	/* 2 */
	if (u->backup && rn) {
		struct ubk k;
		u32 mb;
		char msg[96];
		u_step(u, 2, bk);
		memset(&k, 0, sizeof(k));
		k.pg.cb = ubk_cb;
		k.pg.t0 = cur_ms();
		k.pg.names = rn->names;
		k.pg.rom = u->num;
		k.u = u;
		k.base = u->adone;
		k.bk = bk;
		vol_close(&u->v);
		u->v.dev = 0;
		e = backup_run(mask, &k.pg, msg, &u->bknum);
		if (e || sd_start(&mb, msg) || vol_open(&u->v, u->sec)) {
			u->v.dev = 0;
			free(rn);
			return e ? e : "The card does not answer any more.";
		}
		u->cl = 0;
		u->adone = k.base + bk;
		snprintf(t, sizeof(t), "2. backed up to MORPHEUS/BACKUP%02u", u->bknum);
		ulog(u, t);
	}
	if (rn)
		free(rn);
	/* 3: boot blank first, so a half written ROM can't start */
	u_step(u, 3, u->unpacked);
	if ((e = u_zero(u, 0, UMB)))
		return e;
	if (u->wipe) {
		u->what = "apps and data";
		u_prog(u, 1);
		if ((e = rom_wipe(u->g, u->num, u_nostep, 0)))
			return e;
		ulog(u, "apps and data wiped");
		for (i = 0; i < u->np && u->p[i].b != 1; i++)
			;
		if (i == u->np && (e = u_zero(u, 1, 8u << 20)))      /* no init_boot in the zip: nothing old stays behind */
			return e;
	}
	if (u->kind != UK_SUPER) {
		u->what = "super";
		u_prog(u, 1);
		if ((e = u_super_meta(u)))
			return e;
	}
	for (i = 0; i < u->np; i++)             /* super first, boot last */
		if ((u->p[i].b == -1 || u->p[i].b == B_SUPER) && (e = u_part(u, &u->p[i], 1)))
			return e;
	if ((e = u_lend(u)))
		return e;
	for (i = 0; i < u->np; i++)
		if (u->p[i].b > 0 && u->p[i].b < FM_SLOTTED && (e = u_part(u, &u->p[i], 1)))
			return e;
	for (i = 0; i < u->np; i++)
		if (!u->p[i].b && (e = u_part(u, &u->p[i], 1)))
			return e;
	snprintf(t, sizeof(t), "3. written: %u parts, each piece read back", u->np);
	ulog(u, t);
	/* 4 */
	u_step(u, 4, u->unpacked);
	for (i = 0; i < u->np; i++)
		if ((e = u_part(u, &u->p[i], 0)))
			return e;
	ulog(u, "4. every part read back and compared: right");
	u->step = 5;
	return 0;
}

/* ---------- screens ---------- */
static void u_free(struct upd *u)
{
	u32 i;
	for (i = 0; i < u->np; i++)
		if (u->p[i].rg)
			free(u->p[i].rg);
	if (u->e) free(u->e);
	if (u->run) free(u->run);
	if (u->cache) free(u->cache);
	if (u->man) free(u->man);
	if (u->wb) free(u->wb);
	if (u->cb) free(u->cb);
	if (u->zb) free(u->zb);
	if (u->ib) free(u->ib);
	if (u->ob) free(u->ob);
	if (u->head) free(u->head);
}

static void u_reset(struct upd *u)                      /* keep the card open, forget the zip */
{
	struct vol v = u->v;
	u8 *sec = u->sec;
	clus_t dir = u->dir;
	u_free(u);
	memset(u, 0, sizeof(*u));
	u->v = v;
	u->sec = sec;
	u->dir = dir;
}

static const char *u_card(struct upd *u)                /* card on, file system open, MORPHEUS/UPDATES found (0 = none) */
{
	char msg[96];
	u32 mb;
	clus_t m;
	struct dent d;
	if (!sd_present())
		return "No SD card in the phone.";
	if (sd_start(&mb, msg))
		return "The card does not answer.";
	if (vol_open(&u->v, u->sec)) {
		u->v.dev = 0;
		return "The card is not FAT32 or exFAT.";
	}
	u->dir = 0;
	if (!dir_morpheus(&u->v, &m, 0) && !dir_find(&u->v, m, "UPDATES    ", &d) && (d.attr & 0x10))
		u->dir = d.clus;
	return 0;
}

static void u_card_off(struct upd *u)
{
	if (u->v.dev)
		vol_close(&u->v);
	u->v.dev = 0;
	sd_hw_off();
}

static const char *u_open(struct upd *u)                /* u->f chosen: directory + what it is */
{
	const char *e = zf_open(u);
	u->wb = malloc(UCH);
	if (!e && !u->wb)
		e = "Out of memory.";
	if (!e)
		e = zip_dir(u);
	if (!e)
		e = u_scan(u);
	free(u->wb);
	u->wb = 0;
	{
		u32 k = slen(u->f.name);
		snprintf(u->rom, sizeof(u->rom), "%s", u->f.name);
		if (k > 4 && ieq(u->rom + k - 4, ".zip"))
			u->rom[k - 4] = 0;
	}
	return e;
}

static const char *u_kind_txt(struct upd *u)
{
	return u->kind == UK_PAY ? "full update (payload.bin)" : u->kind == UK_SUPER ? "images + super.img" :
	       u->kind == UK_REC ? "recovery zip (system.img ...)" : "not known";
}

static u32 u_minutes(struct upd *u, u64 bk)             /* rough: card reads 10 MB/s, backup 4 MB/s, write + read back 15 MB/s */
{
	u64 s = u->zsize / (10u << 20) + bk / (4u << 20) + u->unpacked / (15u << 20) + 30;
	return (u32)(s + 59) / 60;
}

/* ---------- the result ---------- */
static int u_done(u8 *st, struct upd *u, const char *e)        /* 0 = menu, else 0x100 | boot mode */
{
	struct pgs *p;
	char nm[RN(8)], t[96], a[16];
	int id;
	u32 el = (cur_ms() - u->t0) / 1000;
	rom_name(nm, u->num);
	u_logfile(u);
	if (!e) {
		struct tryr tr;
		if (u->tryin)
			try_put(u->num, 0, u->f.name);
		else if (try_get(&tr) && (u->num == 1 || u->num == tr.rom))
			try_put(0, 0, "");              /* it is in Main now, or the tried ROM was replaced */
	}
	while ((p = pg_new())) {
		if (!e) {
			snprintf(t, sizeof(t), "%s is installed", nm);
			ptitle(p, pcpy(p, t), C_OK);
			snprintf(t, sizeof(t), "%s%s%s.", u->rom, u->andr[0] ? ", Android " : "", u->andr);
			ptext(p, pcpy(p, t), C_ITEM);
			ptext(p, "Every part was read back and is right.", C_BATT);
			if (u->tryin)
				ptext(p, "Open Morpheus after the try to put it in Main.", C_ITEM);
			prule(p);
			snprintf(t, sizeof(t), "Start %s", nm);
			prow(p, pcpy(p, t), "The first start takes longer", 0, 1)->sub = TWO;
			prow(p, "Open the menu", 0, 0, 0);
			prule(p);
			snprintf(t, sizeof(t), el < 60 ? "%u s" : "%u min", el < 60 ? el : (el + 30) / 60);
			pkv(p, "Took", pcpy(p, t), C_ITEM);
			if (u->bknum) {
				snprintf(t, sizeof(t), "BACKUP%02u", u->bknum);
				pkv(p, "Backup", pcpy(p, t), C_ITEM);
			}
			if (u->logname[0])
				pkv(p, "Log", u->logname, C_ITEM);
			id = pg_run("UPDATE  >  DONE", p, 1);
		} else {
			int early = u->step <= 2;
			ptitle(p, early ? "This zip can't be installed" : "The install stopped", early ? C_WARN : C_FAIL);
			pkv(p, "File", u->f.name, C_ITEM);
			pkv(p, "Problem", e, C_WARN);
			if (u->step) {
				snprintf(t, sizeof(t), "step %d, %u %% of it", u->step, u->stot ? (u32)(u->sdone * 100 / u->stot) : 0);
				pkv(p, "Found at", pcpy(p, t), C_ITEM);
			}
			prule(p);
			if (early) {
				snprintf(t, sizeof(t), "Nothing was written. %s is as it was.", nm);
				ptext(p, pcpy(p, t), C_BATT);
				ptext(p, "Copy the zip to the card again, or download", C_ITEM);
				ptext(p, "it again: the file may not be complete.", C_ITEM);
			} else {
				snprintf(t, sizeof(t), "%s may not start now.", nm);
				ptext(p, pcpy(p, t), C_WARN);
				if (u->bknum) {
					snprintf(t, sizeof(t), "Restore BACKUP%02u on its page, or", u->bknum);
					ptext(p, pcpy(p, t), C_ITEM);
				}
				ptext(p, "install the zip again.", C_ITEM);
			}
			if (u->logname[0]) {
				snprintf(t, sizeof(t), "Log: %s", u->logname);
				ptext(p, pcpy(p, t), C_LABEL);
			}
			prow(p, "OK", 0, 0, 0);
			id = pg_run("UPDATE  >  CHECK FAILED", p, 0);
		}
		free(p);
		(void)a;
		if (id != 1)
			return 0;
		if (u->num == u->active)
			return ACT_NORMAL;
		u_card_off(u);                  /* the switch saves the table to the card itself */
		{
			struct gpt *g = malloc(sizeof(*g));
			if (g && !gpt_open(g))
				do_switch(g, u->num);   /* restarts when it switched */
			if (g) {
				gpt_close(g);
				free(g);
			}
		}
	}
	(void)st;
	return 0;
}

/* 4  Ready: the last look before anything is written */
static int u_ready(u8 *st, struct upd *u, u64 bk)
{
	struct pgs *p;
	char nm[RN(8)], t[96], a[16];
	int id = 0;
	rom_name(nm, u->num);
	while ((p = pg_new())) {
		snprintf(t, sizeof(t), "Install into %s?", nm);
		ptitle(p, pcpy(p, t), C_WHITE);
		pkv(p, "File", u->f.name, C_ITEM);
		snprintf(t, sizeof(t), "%s, slot a", nm);
		pkv(p, "Into", pcpy(p, t), C_ITEM);
		pkv(p, "Apps and data", u->wipe ? (u->keep < 0 ? "start empty" : "wiped") : "kept", u->wipe ? C_WARN : C_ITEM);
		if (u->backup) {
			fsz(a, bk);
			snprintf(t, sizeof(t), "first, to the SD card (%s)", a);
			pkv(p, "Backup", pcpy(p, t), C_ITEM);
		} else
			pkv(p, "Backup", "none", u->keep >= 0 ? C_WARN : C_ITEM);
		snprintf(t, sizeof(t), "about %u min", u_minutes(u, u->backup ? bk : 0));
		pkv(p, "Takes", pcpy(p, t), C_ITEM);
		if (batt_level() < 0)
			snprintf(t, sizeof(t), charging() ? "charging" : "not known");
		else
			snprintf(t, sizeof(t), charging() ? "%d %%: charging" : batt_low() ? "%d %%: low" : "%d %%: enough", batt_level());
		pkv(p, "Battery", pcpy(p, t), batt_low() ? C_WARN : C_BATT);
		prule(p);
		phead(p, "WHAT HAPPENS");
		ptext(p, "1. Checks the whole zip. Nothing written yet", C_ITEM);
		snprintf(t, sizeof(t), u->backup ? "2. Backs up %s" : "2. No backup", nm);
		ptext(p, pcpy(p, t), u->backup ? C_ITEM : C_SOON);
		ptext(p, "3. Writes the boot files and super", C_ITEM);
		ptext(p, "4. Reads everything back and compares", C_ITEM);
		prule(p);
		snprintf(t, sizeof(t), "A bad zip stops at step 1: %s is safe.", nm);
		ptext(p, pcpy(p, t), C_BATT);
		ptext(p, "Keep the phone on until it says done.", C_WARN);
		prow(p, "Cancel", 0, 0, 0);
		prow(p, "Install", 0, ">", 1)->c = C_WARN;
		p->kvx = 360;
		id = pg_run("UPDATE  >  READY", p, id);
		free(p);
		if (id != 1)
			return 0;
		if (!sd_present()) {
			ui_msg("No SD card", "Put the card with the zip back in.", 0, 0);
			continue;
		}
		if (batt_low()) {
			if (!batt_go("this ROM may not start.", 0))
				continue;
		} else {
			const char *l[2];
			snprintf(t, sizeof(t), "%s is written now.", nm);
			l[0] = t;
			l[1] = "Keep the phone on until it says done.";
			if (ui_ask("Install now?", l, 2, "Install", 2) != 1)
				continue;
		}
		return u_done(st, u, u_run(u));
	}
	return 0;
}

/* 3  how: keep / wipe the data, back up first */
static int u_how(u8 *st, struct upd *u)
{
	struct pgs *p;
	struct rom *r = rom_get(u->g, u->num);
	struct rbn *rn = malloc(sizeof(*rn));
	char nm[RN(8)], t[96], a[16];
	int id = 1, filled = r && (r->state == R_READY || u->num == u->active), act;
	u64 bk = 0, fr;
	u32 i, c;
	if (!rn)
		return 0;
	rb_names(u->g, u->num, rn);
	for (i = 0; i < NPART; i++)
		if (rn->avail >> i & 1)
			bk += rn->size[i];
	free(rn);
	c = fat_count(&u->v.f, u->v.dev, u->sec, 4096);
	fr = c == 0xffffffffu ? 0 : (u64)c * u->v.f.spc * 512;
	u->keep = filled ? (u->num == u->active && ota_open() ? 0 : 1) : -1;     /* an Android update still merging: data can't be kept */
	if (u->tryin && u->keep > 0)
		u->keep = 0;                    /* another ROM's data does not fit this one */
	u->wipe = u->keep <= 0;
	u->backup = filled && fr > bk + (64u << 20);
	rom_name(nm, u->num);
	while ((p = pg_new())) {
		int ota = u->num == u->active && ota_open();
		prow(p, "< Back", 0, 0, 0);
		snprintf(t, sizeof(t), "INSTALL INTO %s", nm);
		phead(p, pcpy(p, t));
		if (filled) {
			snprintf(t, sizeof(t), "APPS AND DATA OF %s", nm);
			phead(p, pcpy(p, t));
			prow(p, "Keep", ota ? "Android update not finished: start it once" : "For a newer build of the same ROM", u->keep > 0 ? "ON" : "", 2)->grey = ota;
			prow(p, "Wipe", "For a different ROM: starts like new", u->wipe ? "ON" : "", 3)->c = u->wipe ? C_WARN : 0;
			prule(p);
			fsz(a, bk);
			snprintf(t, sizeof(t), fr > bk + (64u << 20) ? "Boot files + super to the SD card, %s" : "Not enough room on the card (%s)", a);
			snprintf(t + 60, 36, "Back up %s first", nm);
			prow(p, pcpy(p, t + 60), pcpy(p, t), u->backup ? "ON" : "OFF", 4)->grey = fr <= bk + (64u << 20);
			prule(p);
			ptext(p, "Keeping data with a different ROM can stop", C_WARN);
			ptext(p, "it from starting: then wipe, or restore the backup.", C_WARN);
		} else {
			snprintf(t, sizeof(t), "%s is empty: its data starts empty.", nm);
			ptext(p, pcpy(p, t), C_ITEM);
			ptext(p, "Main and the other ROMs are not touched.", C_BATT);
		}
		prule(p);
		prow(p, "Next", "Check what happens, then install", ">", 9);
		id = pg_run("UPDATE  >  INSTALL INTO", p, id);
		free(p);
		act = 0;
		switch (id) {
		case 0: return 0;
		case 2: u->keep = 1; u->wipe = 0; break;
		case 3: u->keep = 0; u->wipe = 1; break;
		case 4: u->backup = !u->backup; break;
		case 9:
			act = u_ready(st, u, bk);
			if (act || u->step)
				return act ? act : -1;  /* -1: something ran: back to the ROM page */
			break;
		}
	}
	return 0;
}

/* 2b  try it in another ROM first: where (design/suggested/last-two/A2.png) */
static int u_try(u8 *st, struct upd *u)
{
	struct gpt *g = u->g;
	struct pgs *p;
	char nm[RN(0)], t[RT(48)], gb[16];
	int id = -1, r, first = 100;
	u32 i, os;
	while ((p = pg_new())) {
		prow(p, "< Back", 0, 0, 0);
		phead(p, "TRY IT IN");
		for (i = 0; i < g->nrom; i++) {
			struct rom *m = &g->rom[i];
			struct pe *e;
			if (m->num == 1)
				continue;
			rom_name(nm, m->num);
			gb_txt(gb, m->data);
			os = m->state == R_READY ? rom_andr(g, m) : 0;
			if (m->num == g->active)
				snprintf(t, sizeof(t), "In use now: start Main first");
			else if (m->state == R_EMPTY)
				snprintf(t, sizeof(t), "Empty, %s", gb);
			else if (os)
				snprintf(t, sizeof(t), "Android %u: will be erased", os);
			else
				snprintf(t, sizeof(t), "Will be erased");
			e = prow(p, pcpy(p, nm), pcpy(p, t), ">", (int)m->num);
			e->grey = m->num == g->active;
			if (m->state != R_EMPTY)
				e->c = C_WARN;
			if (!e->grey && (first == 100 || (m->state == R_EMPTY && rom_get(g, (u32)first)->state != R_EMPTY)))
				first = (int)m->num;    /* an empty one is suggested */
		}
		{
			struct pe *e = prow(p, "Add a ROM", can_add(g) ? "Main is not touched" : "Erases Main's apps and data", ">", 100);
			if (!can_add(g))
				e->c = C_WARN;
		}
		prule(p);
		ptext(p, "Main stays as it is when you pick another ROM.", C_LABEL);
		ptext(p, "What is in the picked ROM is erased.", C_LABEL);
		id = pg_run("UPDATE  >  TRY FIRST", p, id < 0 ? first : id);
		free(p);
		if (!id)
			return 0;
		if (id == 100) {
			u_card_off(u);                  /* that page uses the card itself, and restarts when it changed something */
			add_page(st, g);
			u->step = 1;                    /* the zip list starts again */
			return -1;
		}
		u->num = (u32)id;
		u->tryin = 1;
		r = u_how(st, u);
		if (r || u->step)
			return r ? r : -1;
		u->num = 1;
		u->tryin = 0;
	}
	return 0;
}

/* 2  what is in the zip */
static int u_info(u8 *st, struct upd *u)
{
	struct pgs *p;
	const char *why;
	char t[96], a[16], b[16], nm[RN(8)];
	int id, r, how = u->num == 1 && (u->active == 1 || (rom_get(u->g, 1) && rom_get(u->g, 1)->state == R_READY));
	id = how && !u->again ? 2 : 1;
	ui_top("UPDATE  >  READING THE ZIP");
	ui_foot("");
	m_text(XL, 382, "Reading the zip ...", 2, C_LABEL, 0);
	m_flush();
	why = u_open(u);
	rom_name(nm, u->num);
	while ((p = pg_new())) {
		snprintf(t, sizeof(t), "UPDATE  >  %s", u->f.name);
		prow(p, "< Back", 0, 0, 0);
		pkv(p, "ROM", u->rom, C_ITEM);
		if (u->andr[0]) {
			snprintf(t + 48, 48, u->patch[0] ? "%s, patch level %s" : "%s", u->andr, u->patch);
			pkv(p, "Android", pcpy(p, t + 48), C_ITEM);
		}
		if (!u->mine)
			snprintf(t + 48, 48, "not said: check it is for %s", MODEL_CHIP);
		pkv(p, "Made for", u->mine ? u->made : pcpy(p, t + 48), u->mine > 0 ? C_BATT : u->mine < 0 ? C_FAIL : C_WARN);
		pkv(p, "Kind", u_kind_txt(u), C_ITEM);
		fsz(a, u->zsize);
		fsz(b, u->unpacked);
		snprintf(t + 48, 48, u->unpacked ? "%s, %s unpacked" : "%s", a, b);
		pkv(p, "Size", pcpy(p, t + 48), C_ITEM);
		prule(p);
		if (!why) {
			phead(p, "WRITTEN");
			ptext(p, u->wr[0] ? u->wr : "-", C_ITEM);
			snprintf(t + 48, 48, "super: %s", u->kind == UK_SUPER ? "super.img" : u->dyn);
			ptext(p, pcpy(p, t + 48), C_ITEM);
			prule(p);
			phead(p, "NEVER WRITTEN FROM A ZIP");
			ptext(p, u->skip[0] ? u->skip : "lk, preloader", C_LABEL);
			ptext(p, "Firmware stays as it is on the phone.", C_LABEL);
			prule(p);
			if (how) {                      /* Main has a system: try it elsewhere first, or not (design/suggested/last-two/A1.png) */
				phead(p, "HOW");
				prow(p, "Try in another ROM first", "Main is not touched. Starts without your apps", ">", 2);
				snprintf(t + 48, 48, "Update %s now", nm);
				prow(p, pcpy(p, t + 48), "Keeps apps and data. Backup first", ">", 1);
				ptext(p, "Trying shows if the ROM works on this phone.", C_LABEL);
				ptext(p, "It does not show if your own data survives.", C_LABEL);
			} else {
				snprintf(t + 48, 48, "Into %s, then how", nm);
				prow(p, "Install", pcpy(p, t + 48), ">", 1);
			}
		} else {
			ptitle(p, "Can't be installed", C_WARN);
			ptext(p, why, C_WARN);
			prow(p, "Install", why, ">", 1)->grey = 1;
		}
		id = pg_run(t, p, id);
		free(p);
		if (id != 1 && id != 2)
			return 0;
		r = id == 2 ? u_try(st, u) : u_how(st, u);
		if (r)
			return r;
	}
	return 0;
}

/* 1  the zips in MORPHEUS/UPDATES + Find another file */
#define ZL_MAX 12
static int zip_page_(u8 *st, struct gpt *g, u32 num, const char *want)   /* want: this zip at once (after a try) */
{
	struct upd *u = malloc(sizeof(*u));
	struct fent *fl = malloc(sizeof(*fl) * FM_MAX);
	struct pgs *p;
	char t[96], a[16], nm[RN(8)], hz[ZL_MAX][48];
	const char *e;
	u32 n = 0, i, k;
	int id = -1, act = 0, ok[ZL_MAX];
	struct fent z[ZL_MAX];
	if (!u || !fl)
		goto out;
	memset(u, 0, sizeof(*u));
	u->sec = malloc(4096);
	if (!u->sec)
		goto out;
	ui_top("UPDATE");
	ui_foot("");
	m_text(XL, 382, "Reading the SD card ...", 2, C_LABEL, 0);
	m_flush();
	if ((e = u_card(u))) {
		ui_msg("Update", e, 0, 0);
		goto out;
	}
	if (u->dir)
		n = dir_list(&u->v, u->dir, fl, FM_MAX);
	for (i = k = 0; i < n && k < ZL_MAX; i++)
		if (!(fl[i].attr & 0x10) && slen(fl[i].name) > 4 && ieq(fl[i].name + slen(fl[i].name) - 4, ".zip"))
			z[k++] = fl[i];
	n = k;
	for (i = 0; i < n; i++) {               /* a quick look: phone + kind */
		u->f = z[i];
		u->g = g;
		ok[i] = 1;
		if (zf_open(u) || !(u->wb = malloc(UCH)) || zip_dir(u)) {
			snprintf(hz[i], sizeof(hz[i]), "Not a zip, or damaged");
			ok[i] = 0;
		} else {
			u_meta(u);
			fsz(a, z[i].size);
			if (u->mine < 0) {
				snprintf(hz[i], sizeof(hz[i]), "Made for %s: can't be used here", u->made);
				ok[i] = 0;
			} else
				snprintf(hz[i], sizeof(hz[i]), u->mine > 0 ? "For this phone, %s" : "%s", a);
		}
		u_reset(u);
	}
	rom_name(nm, num);
	while (!act && (p = pg_new())) {
		prow(p, "< Back", 0, 0, 0);
		phead(p, "ROM ZIPS ON THE SD CARD");
		for (i = 0; i < n; i++)
			prow(p, z[i].name, hz[i], ">", 10 + (int)i)->grey = !ok[i];
		if (!n)
			ptext(p, "No zips in MORPHEUS/UPDATES.", C_LABEL);
		prule(p);
		prow(p, "Find another file", "Any folder on the card", ">", 1);
		ptext(p, "Put files in MORPHEUS/UPDATES.", C_LABEL);
		snprintf(t, sizeof(t), "%s  >  UPDATE", nm);
		k = 0;
		if (want) {
			for (i = 0; i < n && !(ok[i] && streq(z[i].name, want)); i++)
				;
			if (i < n)
				k = 10 + i;
			else
				ui_msg("The zip is not there", want, "Pick it from the list.", 1);
			want = 0;
		}
		id = k ? (int)k : pg_run(t, p, id);
		free(p);
		if (!id)
			break;
		u_reset(u);
		u->g = g;
		u->num = num;
		u->active = g->active;
		if (id == 1) {
			struct fent f;
			u_card_off(u);
			if (fm_open_any(st, 0, &f) == 1)
				u->f = f;
			if ((e = u_card(u))) {
				ui_msg("Update", e, 0, 0);
				break;
			}
			if (!u->f.clus)
				continue;
		} else
			u->f = z[id - 10];
		u->again = k != 0;
		act = u_info(st, u);
		if (act == -1)
			act = 0;
		if (u->step)                    /* something was written or tried: the table may be different now */
			break;
	}
out:
	if (u) {
		if (u->sec)
			u_card_off(u);
		u_free(u);
		if (u->sec)
			free(u->sec);
		free(u);
	}
	if (fl)
		free(fl);
	return act;
}
static int zip_page(u8 *st, struct gpt *g, u32 num) { return zip_page_(st, g, num, 0); }
#define HAVE_ZIP 1

/* ---------- Tools > Update Morpheus: a Morpheus .bin from the card into lk_b, then lk_a (preview u2_morpheus.png) ---------- */
#define LK_ROOM 0x3ff000u               /* the protection record (MORPHGRD) at +0x3ff000 is never written */
struct mup { u8 *img; u32 n; char ver[32]; const char *bad; int guard; };

static void mup_check(struct mup *m)
{
	const u8 *b = m->img;
	u32 lks, i, sz, sum = 0x811c9dc5u;
	u8 h[32];
	struct sha256 c;
	m->bad = 0;
	m->ver[0] = 0;
	if (m->n < OVL_OFF + 64 || le32(b) != 0x58881688) {
		m->bad = "not an lk image";
		return;
	}
	lks = le32(b + 4);
	if (lks < 0x80000 || 0x200 + lks > m->n || OVL_OFF < 0x200 + lks) {
		m->bad = "not an lk image";
		return;
	}
	sha256_init(&c);                        /* cert2 holds sha256 of the lk body padded to 16 B */
	sha256_update(&c, b + 0x200, lks);
	if (lks & 15) {
		static const u8 z[16];
		sha256_update(&c, z, 16 - (lks & 15));
	}
	sha256_final(&c, h);
	for (i = 0x200 + lks; i + 32 <= 0x200 + lks + 0x1000 && i + 32 <= m->n && neq(b + i, h, 32); i++)
		;
	if (i + 32 > 0x200 + lks + 0x1000 || i + 32 > m->n) {
		m->bad = "lk checksum wrong: damaged file";
		return;
	}
	if (neq(b + OVL_OFF, "MORPHOVL", 8)) {
		m->bad = "no Morpheus in it";
		return;
	}
	sz = le32(b + OVL_OFF + 8);
	if (OVL_OFF + 64 + sz > m->n || sz > OVL_MAX) {
		m->bad = "damaged file (cut short)";
		return;
	}
	for (i = 0; i < sz; i++)
		sum = (sum ^ b[OVL_OFF + 64 + i]) * 0x01000193u;
	if (sum != le32(b + OVL_OFF + 24)) {
		m->bad = "damaged file (checksum)";
		return;
	}
	m->guard = le32(b + NOBLOW_FILE) == 0xd503201f;
	for (i = 0; i + 12 < m->n; i++)         /* "Morpheus 2.x..." */
		if (b[i] == 'M' && !neq(b + i, "Morpheus ", 9) && b[i + 9] >= '0' && b[i + 9] <= '9') {
			u32 k;
			for (k = 0; k < sizeof(m->ver) - 1 && b[i + 9 + k] > ' ' && b[i + 9 + k] < 127; k++)
				m->ver[k] = b[i + 9 + k];
			m->ver[k] = 0;
			if (!b[i + 9 + k])
				break;
		}
	if (!m->guard)
		m->bad = "eFuse guard missing: never written";
}

static const char *mup_load(struct upd *u, struct mup *m)
{
	struct fcur fc;
	u32 got = 0, b, lba;
	if (u->f.size > LK_ROOM || u->f.size < OVL_OFF + 64)
		return "not a Morpheus image (size)";
	m->n = (u32)u->f.size;
	m->img = malloc(m->n + 512);
	if (!m->img)
		return "Out of memory.";
	fc_start(&u->v, &fc, u->f.clus);
	while (got < m->n) {
		b = fc_next(&fc, 1u << 20, &lba);
		if (!b || v_rd(&u->v, lba, m->img + got, (b < m->n - got ? b : ((m->n - got + 511) & ~511u)) / 512))
			return "card read failed";
		got += b;
	}
	mup_check(m);
	return 0;
}

static const char *mup_save(struct upd *u, const char *part, u32 n, const char *nm8, const char *lfn)
{
	void *d = bio_open_by_label(part);
	u8 *t = malloc(n);
	clus_t m;
	const char *e = 0;
	if (!d || !t)
		e = "Out of memory.";
	else if (bio_read(d, t, 0, n) != (long)n)
		e = "lk read failed";
	else if (dir_morpheus(&u->v, &m, 1))
		e = "card write failed";
	else
		e = kl_file(&u->v, m, nm8, lfn, (const char *)t, n);
	if (d)
		bio_close(d);
	if (t)
		free(t);
	return e;
}

static const char *mup_write(struct mup *m, const char *part)
{
	void *d = bio_open_by_label(part);
	u8 *c = malloc(m->n);
	const char *e = 0;
	if (!d || !c)
		e = "Out of memory.";
	else if (*(u64 *)((u8 *)d + 0x20) < LK_ROOM)
		e = "lk partition too small";
	else if (bio_write(d, m->img, 0, m->n) != (long)m->n)
		e = "write failed";
	else if (bio_read(d, c, 0, m->n) != (long)m->n || neq(c, m->img, m->n))
		e = "READ BACK DIFFERS";
	if (d)
		bio_close(d);
	if (c)
		free(c);
	return e;
}

static void mup_page(u8 *st, struct upd *u)
{
	struct mup m;
	struct pgs *p;
	const char *e;
	char t[96];
	int id = 0;
	memset(&m, 0, sizeof(m));
	ui_top("UPDATE MORPHEUS");
	ui_foot("");
	m_text(XL, 382, "Reading the file ...", 2, C_LABEL, 0);
	m_flush();
	if ((e = mup_load(u, &m)))
		m.bad = e;
	while ((p = pg_new())) {
		snprintf(t, sizeof(t), "UPDATE  >  %s", u->f.name);
		prow(p, "< Back", 0, 0, 0);
		snprintf(t + 48, 48, "Morpheus %s, lk_a and lk_b", MORPHEUS_REL);
		pkv(p, "Now", pcpy(p, t + 48), C_ITEM);
		snprintf(t + 48, 48, "Morpheus %s", m.ver[0] ? m.ver : "?");
		pkv(p, "New", m.bad ? "-" : pcpy(p, t + 48), C_ITEM);
		snprintf(t + 48, 48, "%s: this phone", MODEL_CHIP);
		pkv(p, "Made for", pcpy(p, t + 48), C_BATT);
		pkv(p, "File check", m.bad ? m.bad : "complete", m.bad ? C_FAIL : C_BATT);
		pkv(p, "eFuse guard", m.guard ? "in place" : "MISSING", m.guard ? C_BATT : C_FAIL);
		prule(p);
		phead(p, "WHAT HAPPENS");
		ptext(p, "1. Saves lk_a and lk_b to the SD card", C_ITEM);
		ptext(p, "2. Writes lk_b and reads it back", C_ITEM);
		ptext(p, "3. Writes lk_a and reads it back", C_ITEM);
		ptext(p, "4. Restarts into the new Morpheus", C_ITEM);
		prule(p);
		ptext(p, "Takes under a minute. Keep the phone on.", C_WARN);
		ptext(p, "Settings, ROM names and protection stay.", C_LABEL);
		ptext(p, "An older version is allowed too.", C_LABEL);
		prow(p, "Cancel", 0, 0, 0);
		prow(p, "Update", m.bad ? m.bad : 0, m.bad ? 0 : ">", 1)->grey = !!m.bad;
		if (!m.bad)
			p->e[p->n - 1].c = C_WARN;
		p->kvx = 330;
		id = pg_run(t, p, id);
		free(p);
		if (id != 1)
			break;
		if (batt_low()) {
			if (!batt_go("the phone may not start any more.", 15))
				continue;
		} else {
			static const char *const l[2] = { "lk_a and lk_b are written now.", "Keep the phone on. It restarts by itself." };
			if (ui_ask("Update Morpheus now?", l, 2, "Update", 2) != 1)
				continue;
		}
		page("UPDATING MORPHEUS", "Do not turn the phone off");
		m_text(XL, 382, "1. Saving lk_a and lk_b to the SD card ...", 2, C_ITEM, 0);
		m_flush();
		e = mup_save(u, "lk_a", LK_ROOM, "LKA_OLD IMG", "lk_a_before_update.img");
		if (!e)
			e = mup_save(u, "lk_b", LK_ROOM, "LKB_OLD IMG", "lk_b_before_update.img");
		if (e) {
			ui_msg("Not updated", e, "Nothing was written.", 1);
			continue;
		}
		m_text(XL, 442, "2. Writing lk_b ...", 2, C_ITEM, 0);
		m_flush();
		if ((e = mup_write(&m, "lk_b"))) {
			ui_msg("Not updated", e, "lk_a is as it was: the phone starts.", 1);
			continue;
		}
		m_text(XL, 502, "3. Writing lk_a ...", 2, C_ITEM, 0);
		m_flush();
		if ((e = mup_write(&m, "lk_a"))) {
			ui_msg("lk_a write failed", e, "lk_b has the new one. Don't restart: retry.", 1);
			continue;
		}
		m_text(XL, 562, "4. Done: restarting ...", 2, C_OK, 0);
		m_flush();
		u_card_off(u);
		udelay(800000);
		lk_printf("[Morpheus] updated to %s: restart\n", m.ver);
		platform_halt(1, 1);
	}
	if (m.img)
		free(m.img);
}

static void morph_page(u8 *st)
{
	struct upd *u = malloc(sizeof(*u));
	struct fent *fl = malloc(sizeof(*fl) * FM_MAX);
	struct fent z[ZL_MAX];
	struct pgs *p;
	char hz[ZL_MAX][40], a[16];
	const char *e;
	u32 n = 0, i, k;
	int id = -1;
	if (!u || !fl)
		goto out;
	memset(u, 0, sizeof(*u));
	if (!(u->sec = malloc(4096)))
		goto out;
	if ((e = u_card(u))) {
		ui_msg("Update Morpheus", e, 0, 0);
		goto out;
	}
	if (u->dir)
		n = dir_list(&u->v, u->dir, fl, FM_MAX);
	for (i = k = 0; i < n && k < ZL_MAX; i++)
		if (!(fl[i].attr & 0x10) && slen(fl[i].name) > 4 && ieq(fl[i].name + slen(fl[i].name) - 4, ".bin")) {
			z[k] = fl[i];
			fsz(a, fl[i].size);
			snprintf(hz[k], sizeof(hz[k]), "%s", a);
			k++;
		}
	n = k;
	while ((p = pg_new())) {
		prow(p, "< Back", 0, 0, 0);
		phead(p, "MORPHEUS FILES ON THE SD CARD");
		for (i = 0; i < n; i++)
			prow(p, z[i].name, hz[i], ">", 10 + (int)i);
		if (!n)
			ptext(p, "No .bin files in MORPHEUS/UPDATES.", C_LABEL);
		prule(p);
		prow(p, "Find another file", "Any folder on the card", ">", 1);
		ptext(p, "Put files in MORPHEUS/UPDATES.", C_LABEL);
		id = pg_run("TOOLS  >  UPDATE MORPHEUS", p, id);
		free(p);
		if (!id)
			break;
		if (id == 1) {
			struct fent f;
			memset(&f, 0, sizeof(f));
			u_card_off(u);
			fm_open_any(st, 0, &f);
			if ((e = u_card(u))) {
				ui_msg("Update Morpheus", e, 0, 0);
				break;
			}
			if (!f.clus)
				continue;
			u->f = f;
		} else
			u->f = z[id - 10];
		mup_page(st, u);
	}
out:
	if (u) {
		if (u->sec) {
			u_card_off(u);
			free(u->sec);
		}
		free(u);
	}
	if (fl)
		free(fl);
}
