/* exFAT on the SD card (developer build), behind the same functions as FAT32 (fat.c includes this file; ex_* = the
 * exFAT side of each). Differences that matter here:
 *   - which clusters are in use is a bitmap; the FAT only links files that are not in one piece ("NoFatChain")
 *     -> a clus_t carries the number of clusters of such a file in its upper half (0 = follow the FAT);
 *   - a file is a set of 32-byte entries (0x85 file, 0xC0 stream, 0xC1 name) with a checksum; only long names;
 *     -> dent.dc = the folder, dent.idx = number of the 0x85 entry counted from the start of the folder;
 *   - a folder's length is stored in its own entry, so growing one changes its parent (v->fo remembers where).
 * New files are always linked through the FAT. One sector of a folder is cached in v->cb (v->cbc = its LBA). */

static u32 le16(const u8 *p) { return p[0] | p[1] << 8; }
static u64 le64(const u8 *p) { return le32(p) | (u64)le32(p + 4) << 32; }
static void st64(u8 *p, u64 v) { st32(p, (u32)v); st32(p + 4, (u32)(v >> 32)); }
static int up(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

/* first change: the volume is marked "in use" (a power cut then makes Android / Windows check it) */
static int ex_touch(struct vol *v)
{
	u8 *s = v->bs + 512;
	if (v->wrote)
		return 0;
	if (v_rd(v, v->f.lba, s, 1) || neq(s + 3, "EXFAT   ", 8))
		return -1;
	v->vf = s[106];
	s[106] |= 2;
	s[112] = 0xff;                          /* percent in use: not known */
	if (v_wr(v, v->f.lba, s, 1))
		return -1;
	v->wrote = 1;
	return 0;
}

static void ex_clean(struct vol *v)
{
	u8 *s = v->bs + 512;
	if (!v->wrote || (v->vf & 2) || v_rd(v, v->f.lba, s, 1) || neq(s + 3, "EXFAT   ", 8))
		return;
	s[106] &= ~2;
	v_wr(v, v->f.lba, s, 1);
}

/* ---- bitmap (one cached sector) ---- */
static int ex_bflush(struct vol *v)
{
	if (v->bdirty && v_wr(v, v->f.bmp + v->bsec, v->bs, 1))
		return -1;
	v->bdirty = 0;
	return 0;
}

/* cluster c: to = -1 look, 0 free, 1 in use. Returns what it was, -1 = error */
static int ex_bit(struct vol *v, u32 c, int to)
{
	u32 b = c - 2, s = b / 4096;
	u8 *p = v->bs + b % 4096 / 8, m = (u8)(1 << (b & 7));
	int was;
	if (c < 2 || b >= v->f.nclus)
		return -1;
	if (s != v->bsec) {
		if (ex_bflush(v))
			return -1;
		v->bsec = 0xffffffffu;
		if (v_rd(v, v->f.bmp + s, v->bs, 1))
			return -1;
		v->bsec = s;
	}
	was = !!(*p & m);
	if (to >= 0 && to != was) {
		if (ex_touch(v))
			return -1;
		*p ^= m;
		v->bdirty = 1;
	}
	return was;
}

static int ex_alloc(struct vol *v, u32 n, clus_t *first)
{
	u32 c = v->next, prev = 0, got = 0, seen = 0;
	int b;
	*first = 0;
	while (got < n) {
		if (c >= v->f.nclus + 2)
			c = 2;
		if (++seen > v->f.nclus)
			goto bad;                       /* card full */
		b = ex_bit(v, c, -1);
		if (b < 0)
			goto bad;
		if (!b) {
			if (ex_bit(v, c, 1) < 0 || fat_set(v, c, EOC) || (prev && fat_set(v, prev, c)))
				goto bad;
			if (!prev)
				*first = c;
			prev = c;
			if ((++got & 0xfff) == 0)
				wdt_kick();
		}
		c++;
	}
	v->next = c;
	if (!fat_flush(v))
		return 0;
bad:
	if (*first)
		fat_free_chain(v, *first);
	*first = 0;
	return -1;
}

static int ex_free(struct vol *v, clus_t h)
{
	u32 c = (u32)h, n = (u32)(h >> 32), x;
	int one = n != 0;
	v->wd = 0;
	while (!is_eoc(c)) {
		x = !one ? fat_get(v, c) : --n ? c + 1 : EOC;
		if (ex_bit(v, c, 0) != 1) {             /* already free: a damaged (looping) chain */
			fat_flush(v);
			return -1;
		}
		if (c < v->next)
			v->next = c;
		c = x;
	}
	return fat_flush(v);
}

u32 ex_count(struct fat *f, void *dev, u8 *buf, u32 bufsz)
{
	u32 n = 0, b = 0, k, i;
	u64 off = (u64)f->bmp * 512;
	while (b < f->nclus) {
		k = (f->nclus - b + 7) / 8;
		k = (k < bufsz ? k + 511 : bufsz) & ~511u;
		if (sd_io(dev, 0, buf, off, k) != (long)k)
			return 0xffffffffu;
		for (i = 0; i < k * 8 && b < f->nclus; i++, b++)
			n += !(buf[i / 8] >> (i & 7) & 1);
		off += k;
	}
	return n;
}

/* ---- folders ---- */
static int ex_save(struct vol *v) { return ex_touch(v) || v_wr(v, v->cbc, v->cb, 1) ? -1 : 0; }

/* entry number idx of a folder, in the cache; 0 = past its end or not readable (v->rerr) */
static u8 *ex_ent(struct vol *v, clus_t dir, u32 idx)
{
	u32 k = idx / 16 / v->f.spc, c = (u32)dir, i = 0, n = (u32)(dir >> 32), lba;
	if (n) {
		if (k >= n)
			return 0;
		c += k;
	} else {
		if (v->wd == dir && v->wk <= k) {       /* go on from the last place */
			i = v->wk;
			c = v->wc;
		}
		for (; i < k && !is_eoc(c); i++)
			c = fat_get(v, c);
		if (is_eoc(c) || c >= v->f.nclus + 2 || k >= 8192)
			return 0;
		v->wd = dir;
		v->wk = k;
		v->wc = c;
	}
	lba = clus_lba(v, c) + idx / 16 % v->f.spc;
	if (v->cbc != lba) {
		v->cbc = 0;
		if (v_rd(v, lba, v->cb, 1)) {
			v->rerr = 1;
			return 0;
		}
		v->cbc = lba;
	}
	return v->cb + idx % 16 * 32;
}

static u32 ex_sum(u32 s, const u8 *e, int first)        /* entry set checksum; first: without its own field */
{
	u32 i;
	for (i = 0; i < 32; i++)
		if (!first || (i != 2 && i != 3))
			s = (((s & 1) << 15) + (s >> 1) + e[i]) & 0xffff;
	return s;
}

struct exs { char name[48]; u32 nl, idx, cnt, attr; clus_t clus; u64 size, valid; };

/* the file whose 0x85 entry is number idx; 0 ok */
static int ex_set(struct vol *v, clus_t dir, u32 idx, struct exs *s)
{
	u8 *e = ex_ent(v, dir, idx);
	u32 sum, want, i, k, ch, c, flags = 0;
	u64 n;
	if (!e || e[0] != 0x85 || e[1] < 2 || e[1] > 18)
		return -1;
	memset(s, 0, sizeof(*s));
	s->idx = idx;
	s->cnt = e[1];
	want = le16(e + 2);
	s->attr = le16(e + 4);
	sum = ex_sum(0, e, 1);
	for (i = 1; i <= s->cnt; i++) {
		e = ex_ent(v, dir, idx + i);
		if (!e || e[0] != (i == 1 ? 0xc0 : e[0] | 0xc0))        /* 1: stream; then names / other additions */
			return -1;
		sum = ex_sum(sum, e, 0);
		if (i == 1) {
			flags = e[1];
			s->nl = e[3];
			s->valid = le64(e + 8);
			s->clus = le32(e + 20);
			s->size = le64(e + 24);
		} else if (e[0] == 0xc1)
			for (k = 0; k < 15; k++) {
				u32 at = (i - 2) * 15 + k;
				ch = le16(e + 2 + 2 * k);
				if (at < s->nl && at < sizeof(s->name) - 1)
					s->name[at] = ch >= 32 && ch < 0x7f ? (char)ch : '?';
			}
	}
	if (sum != want || !s->nl)
		return -1;
	c = (u32)s->clus;
	n = (s->size + v->f.spc * 512ull - 1) / (v->f.spc * 512ull);
	if (!s->size || c < 2)
		s->clus = 0;
	else if (c >= v->f.nclus + 2 || n > v->f.nclus || ((flags & 2) && c + n > (u64)v->f.nclus + 2))
		return -1;
	else if (flags & 2)
		s->clus |= n << 32;
	return 0;
}

/* next file / folder at or after *idx; 1 = found, *idx moves behind it */
static int ex_next(struct vol *v, clus_t dir, u32 *idx, struct exs *s)
{
	u8 *e;
	for (; (e = ex_ent(v, dir, *idx)) && e[0]; (*idx)++)
		if (e[0] == 0x85 && !ex_set(v, dir, *idx, s)) {
			*idx += s->cnt + 1;
			return 1;
		}
	return 0;
}

/* a folder that grew has a new clus_t: callers may still hold the old one */
static struct exfo *ex_fo(struct vol *v, clus_t dir)
{
	u32 i;
	for (i = 0; i < NEXFO; i++)
		if (v->fo[i].cur && (u32)v->fo[i].cur == (u32)dir)
			return &v->fo[i];
	return 0;
}
static clus_t ex_dir(struct vol *v, clus_t dir)
{
	struct exfo *f = ex_fo(v, dir);
	return f ? f->cur : dir;
}
static void ex_note(struct vol *v, clus_t dir, clus_t in, u32 idx)
{
	struct exfo *f = ex_fo(v, dir);
	if (!f)
		f = &v->fo[v->nfo++ % NEXFO];
	f->cur = dir;
	f->in = in;
	f->idx = idx;
}

/* what the callers see. A file whose end was never written ("valid" shorter than the size) gets no clusters: its
 * unwritten part would read as old data. */
static clus_t ex_pub(const struct exs *s)
{
	if (s->attr & 0x10)
		return s->clus ? s->clus : 1;           /* 1: an empty folder, not the root */
	return s->valid < s->size ? 0 : s->clus;
}

static int ex_same(const char *a, const char *b)
{
	for (; *a && up(*a) == up(*b); a++, b++)
		;
	return !*a && !*b;
}

/* "BACKUP  TXT" -> "BACKUP.TXT" */
static void ex_long(char *o, const char *n83)
{
	u32 i, n = 0;
	for (i = 0; i < 8 && n83[i] != ' '; i++)
		o[n++] = n83[i];
	if (n83[8] != ' ')
		o[n++] = '.';
	for (i = 8; i < 11 && n83[i] != ' '; i++)
		o[n++] = n83[i];
	o[n] = 0;
}

static void ex_dent(struct vol *v, clus_t dir, const struct exs *s, struct dent *e)
{
	e->clus = ex_pub(s);
	e->size = s->size;
	e->dc = dir;
	e->idx = s->idx;
	e->attr = (u8)s->attr;
	if ((s->attr & 0x10) && s->clus)
		ex_note(v, s->clus, dir, s->idx);
}

/* by its long name (upper / lower case is the same): 0 found, 1 not there, -1 read error */
int ex_find(struct vol *v, clus_t dir, const char *name, struct dent *e)
{
	struct exs s;
	u32 i = 0;
	dir = ex_dir(v, dir);
	v->rerr = 0;
	while (ex_next(v, dir, &i, &s))
		if (s.nl < sizeof(s.name) && ex_same(s.name, name)) {
			ex_dent(v, dir, &s, e);
			return 0;
		}
	return v->rerr ? -1 : 1;
}

/* "ILITEK??BIN": the name starts with the letters before the '?' and has that extension */
static int ex_match(struct vol *v, clus_t dir, const char *pat, struct dent *e)
{
	struct exs s;
	u32 i = 0, k;
	dir = ex_dir(v, dir);
	while (ex_next(v, dir, &i, &s)) {
		if ((s.attr & 0x18) || s.nl < 5 || s.nl >= sizeof(s.name) || s.name[s.nl - 4] != '.')
			continue;
		for (k = 0; pat[k] != '?' && up(s.name[k]) == pat[k]; k++)
			;
		if (pat[k] != '?' || up(s.name[s.nl - 3]) != pat[8] || up(s.name[s.nl - 2]) != pat[9] || up(s.name[s.nl - 1]) != pat[10])
			continue;
		ex_dent(v, dir, &s, e);
		return 0;
	}
	return 1;
}

static int ex_zero(struct vol *v, u32 c)                 /* an empty folder cluster */
{
	u32 at, n, lba = clus_lba(v, c);
	v->cbc = 0;
	memset(v->cb, 0, 65536);
	for (at = 0; at < v->f.spc; at += n) {
		n = v->f.spc - at < 128 ? v->f.spc - at : 128;
		if (v_wr(v, lba + at, v->cb, n))
			return -1;
		wdt_kick();
	}
	return 0;
}

/* one more cluster for a folder; *dir = its new clus_t */
static int ex_grow(struct vol *v, clus_t *dir)
{
	struct exfo *f = ex_fo(v, *dir);
	u32 c = (u32)*dir, n = (u32)(*dir >> 32), i, sum, cnt;
	clus_t nc, in = 0;
	u8 *e;
	if (c != v->f.root && !f)
		return -1;
	for (i = 0; n && i < n; i++)                    /* was in one piece: link it now */
		if (fat_set(v, c + i, i + 1 < n ? c + i + 1 : EOC))
			return -1;
	if (n)
		c += n - 1;
	else
		while (!is_eoc(i = fat_get(v, c)))
			c = i;
	if (fat_alloc(v, 1, &nc))
		return -1;
	if (ex_zero(v, (u32)nc) || fat_set(v, c, (u32)nc) || fat_flush(v))
		return -1;
	v->wd = 0;
	*dir = (u32)*dir;
	if (*dir == v->f.root)
		return 0;
	f->cur = *dir;
	in = ex_dir(v, f->in);
	e = ex_ent(v, in, f->idx);                      /* its own entry: longer, linked through the FAT */
	if (!e || e[0] != 0x85)
		return -1;
	cnt = e[1];
	e = ex_ent(v, in, f->idx + 1);
	if (!e || e[0] != 0xc0)
		return -1;
	e[1] = 1;
	st64(e + 24, le64(e + 24) + v->f.spc * 512ull);
	st64(e + 8, le64(e + 24));
	if (ex_save(v))
		return -1;
	for (i = 0, sum = 0; i <= cnt; i++) {
		e = ex_ent(v, in, f->idx + i);
		if (!e)
			return -1;
		sum = ex_sum(sum, e, !i);
	}
	e = ex_ent(v, in, f->idx);
	if (!e)
		return -1;
	st16(e + 2, sum);
	return ex_save(v);
}

static int ex_add(struct vol *v, clus_t dir, const char *n83, const char *lfn, clus_t clus, u64 size, u8 attr)
{
	char nm[16];
	u8 set[32 * 6], *e, *d;
	u32 nl, need, run = 0, i, k, h = 0, sum = 0, when = fat_when();    /* as in dir_add */
	if (!lfn) {
		ex_long(nm, n83);
		lfn = nm;
	}
	for (nl = 0; lfn[nl]; nl++)
		;
	need = 2 + (nl + 14) / 15;
	if (!nl || need > 6)
		return -1;
	dir = ex_dir(v, dir);
	v->rerr = 0;
	for (i = 0; run < need; i++) {
		e = ex_ent(v, dir, i);
		if (!e) {
			if (v->rerr || ex_grow(v, &dir) || !(e = ex_ent(v, dir, i)))
				return -1;
		}
		run = e[0] & 0x80 ? 0 : run + 1;
	}
	i -= need;
	if (attr & 0x10)
		size = v->f.spc * 512ull;
	memset(set, 0, sizeof(set));
	set[0] = 0x85;
	set[1] = (u8)(need - 1);
	st16(set + 4, attr);
	st32(set + 8, when);
	st32(set + 12, when);
	st32(set + 16, when);
	d = set + 32;
	d[0] = 0xc0;
	d[1] = clus >> 32 ? 3 : 1;
	d[3] = (u8)nl;
	for (k = 0; k < nl; k++) {                      /* name hash: upper case, two bytes per letter */
		h = (((h & 1) << 15) + (h >> 1) + (u8)up(lfn[k])) & 0xffff;
		h = ((h & 1) << 15) + (h >> 1);
		set[64 + 32 * (k / 15) + 2 + 2 * (k % 15)] = (u8)lfn[k];
	}
	st16(d + 4, h);
	st64(d + 8, size);
	st32(d + 20, (u32)clus);
	st64(d + 24, size);
	for (k = 2; k < need; k++)
		set[32 * k] = 0xc1;
	for (k = 0; k < need; k++)
		sum = ex_sum(sum, set + 32 * k, !k);
	st16(set + 2, sum);
	for (k = need; k-- > 0;) {                      /* the 0x85 entry last: only then the file is there */
		e = ex_ent(v, dir, i + k);
		if (!e)
			return -1;
		memcpy(e, set + 32 * k, 32);
		if (ex_save(v))
			return -1;
	}
	if (attr & 0x10)
		ex_note(v, clus, dir, i);
	return 0;
}

static int ex_drop(struct vol *v, clus_t dir, u32 idx, u32 cnt)         /* entries idx .. idx + cnt are free again */
{
	u32 k;
	u8 *e;
	for (k = 0; k <= cnt; k++) {
		e = ex_ent(v, dir, idx + k);
		if (!e)
			return -1;
		e[0] &= 0x7f;
		if (ex_save(v))
			return -1;
	}
	return 0;
}

static int ex_del(struct vol *v, struct dent *e)
{
	struct exs s;
	struct exfo *f;
	clus_t dir = ex_dir(v, e->dc);
	if (ex_set(v, dir, e->idx, &s) || ex_drop(v, dir, s.idx, s.cnt))
		return -1;
	f = s.clus ? ex_fo(v, s.clus) : 0;
	if (f)
		f->cur = 0;
	return s.clus && !e->clus ? ex_free(v, s.clus) : 0;     /* ex_pub() kept its clusters from the caller */
}

static int ex_clear(struct vol *v, clus_t dir)
{
	struct exs s;
	u32 i = 0;
	dir = ex_dir(v, dir);
	v->rerr = 0;
	while (ex_next(v, dir, &i, &s))
		if (ex_drop(v, dir, s.idx, s.cnt) || (s.clus && !(s.attr & 0x10) && ex_free(v, s.clus)))
			return -1;
	return v->rerr ? -1 : 0;
}

static u32 ex_subdirs(struct vol *v, clus_t dir, char (*n83)[11], clus_t *clus, u32 max)
{
	struct exs s;
	u32 i = 0, k, n = 0;
	dir = ex_dir(v, dir);
	while (n < max && ex_next(v, dir, &i, &s)) {
		if (!(s.attr & 0x10) || s.nl > 8)
			continue;
		for (k = 0; k < s.nl && s.name[k] != '.'; k++)
			;
		if (k < s.nl)
			continue;
		for (k = 0; k < 11; k++)
			n83[n][k] = k < s.nl ? (char)up(s.name[k]) : ' ';
		clus[n++] = ex_pub(&s);
	}
	return n;
}

static u32 ex_list(struct vol *v, clus_t dir, struct fent *o, u32 max)
{
	struct exs s;
	u32 i = 0, n = 0;
	dir = ex_dir(v, dir);
	while (n < max && ex_next(v, dir, &i, &s)) {
		struct fent *e = &o[n];
		if (s.attr & 0x0c)
			continue;
		memset(e, 0, sizeof(*e));
		memcpy(e->name, s.name, sizeof(s.name));
		e->clus = ex_pub(&s);
		e->size = s.size;
		e->dc = dir;
		e->idx = s.idx;
		e->attr = (u8)s.attr;
		n++;
	}
	return n;
}

/* file data in pieces of any number of sectors (clusters can be bigger than the caller's buffer) */
static u32 ex_fcnext(struct fcur *fc, u32 max_bytes, u32 *lba)
{
	struct vol *v = fc->v;
	u64 n;
	u32 max = max_bytes / 512;
	if (!fc->left) {
		if (is_eoc(fc->c) || fc->c >= v->f.nclus + 2)
			return 0;
		fc->left = fat_run(v, fc->c, 0x7fffffff, &fc->after);
	}
	n = (u64)fc->left * v->f.spc - fc->off;
	if (n > max)
		n = max;
	*lba = clus_lba(v, fc->c) + fc->off;
	fc->off += (u32)n;
	fc->c += fc->off / v->f.spc;
	fc->left -= fc->off / v->f.spc;
	fc->off %= v->f.spc;
	if (!fc->left)
		fc->c = fc->after;
	return (u32)n * 512;
}
