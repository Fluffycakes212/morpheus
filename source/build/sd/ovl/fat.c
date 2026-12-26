/* FAT32 (and, in the developer build, exFAT: exfat.c) on the SD card: just enough to keep Morpheus backups as normal files in a folder MORPHEUS/ (readable on a PC
 * or by Android): find / make the folder, create files with long names, allocate cluster chains, read / write file
 * data in runs of consecutive clusters, delete files. One FAT sector is cached; both FAT copies are written. */
#include "ovl.h"

static u32 le32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static void st32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void st16(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; }

int v_rd(struct vol *v, u32 lba, void *buf, u32 nsec)
{
	return sd_io(v->dev, 0, buf, (u64)lba * 512, (u64)nsec * 512) == (long)nsec * 512 ? 0 : -1;
}

int v_wr(struct vol *v, u32 lba, const void *buf, u32 nsec)
{
	return sd_io(v->dev, 1, (void *)buf, (u64)lba * 512, (u64)nsec * 512) == (long)nsec * 512 ? 0 : -1;
}

u32 clus_lba(struct vol *v, u32 c) { return v->f.data + (c - 2) * v->f.spc; }

#define EOC 0x0fffffff
static int is_eoc(u32 x) { return x >= 0x0ffffff8 || x < 2; }
#ifdef MORPHEUS_DEV
#ifdef MORPHEUS_DEV
u32 fat_when(void);                             /* cfg.c (another file): now, local time, as FAT date << 16 | time; the fixed date when the clock is unknown */
#else
#define fat_when() (((46u << 9) | (12 << 5) | 11) << 16)
#endif
#include "exfat.c"
#endif

/* ---- FAT entries (one cached sector) ---- */
int fat_flush(struct vol *v)
{
	u32 i;
#ifdef MORPHEUS_DEV
	if (v->f.ex && ex_bflush(v))
		return -1;
#endif
	if (!v->dirty)
		return 0;
	for (i = 0; i < v->f.nfat; i++)
		if (v_wr(v, v->f.fat + i * v->f.fatsz + v->fsec, v->fs, 1))
			return -1;
	v->dirty = 0;
	return 0;
}

static int fat_load(struct vol *v, u32 c)
{
	u32 s = c / 128;
	if (s == v->fsec)
		return 0;
	if (fat_flush(v))
		return -1;
#ifdef MORPHEUS_DEV
	v->fsec = 0xffffffffu;                  /* a failed read leaves no half-valid sector behind */
#endif
	if (v_rd(v, v->f.fat + s, v->fs, 1))
		return -1;
	v->fsec = s;
	return 0;
}

u32 fat_get(struct vol *v, u32 c)
{
	if (c < 2 || c >= v->f.nclus + 2 || fat_load(v, c))
		return 0x0fffffff;
#ifdef MORPHEUS_DEV
	if (v->f.ex) {                          /* 32-bit entries; the volume has fewer than 2^28 clusters (card.c) */
		u32 x = le32(v->fs + 4 * (c % 128));
		return x < 0x0ffffff0 ? x : EOC;
	}
#endif
	return le32(v->fs + 4 * (c % 128)) & 0x0fffffff;
}

int fat_set(struct vol *v, u32 c, u32 val)
{
	u8 *p;
	if (c < 2 || c >= v->f.nclus + 2 || fat_load(v, c))
		return -1;
	p = v->fs + 4 * (c % 128);
#ifdef MORPHEUS_DEV
	if (v->f.ex) {
		if (ex_touch(v))
			return -1;
		st32(p, is_eoc(val) && val ? 0xffffffffu : val);
		v->dirty = 1;
		return 0;
	}
#endif
	st32(p, (le32(p) & 0xf0000000) | (val & 0x0fffffff));
	v->dirty = 1;
	return 0;
}

/* n clusters, chained, first in *first. Scans from the last allocation (the card is filled from the front). */
int fat_alloc(struct vol *v, u32 n, clus_t *first)
{
	u32 c = v->next, prev = 0, got = 0, seen = 0;
#ifdef MORPHEUS_DEV
	if (v->f.ex)
		return ex_alloc(v, n, first);
#endif
	*first = 0;
	while (got < n) {
		if (c >= v->f.nclus + 2)
			c = 2;
		if (++seen > v->f.nclus) {
			if (*first)
				fat_free_chain(v, *first);
			*first = 0;
			return -1;              /* card full */
		}
		if (fat_get(v, c) == 0) {
			if (fat_set(v, c, EOC))
				return -1;
			if (prev && fat_set(v, prev, c))
				return -1;
			if (!prev)
				*first = c;
			prev = c;
			got++;
			if ((got & 0xfff) == 0)
				wdt_kick();
		}
		c++;
	}
	v->next = c;
	return fat_flush(v);
}

int fat_free_chain(struct vol *v, clus_t h)
{
	u32 n, c = (u32)h;
#ifdef MORPHEUS_DEV
	if (v->f.ex)
		return ex_free(v, h);
#endif
	while (!is_eoc(c)) {
		n = fat_get(v, c);
		if (fat_set(v, c, 0))
			return -1;
		if (c < v->next)
			v->next = c;
		c = n;
	}
	return fat_flush(v);
}

/* consecutive clusters from c: returns the run length, *after = the cluster after the run (or EOC) */
u32 fat_run(struct vol *v, u32 c, u32 max, u32 *after)
{
	u32 n = 1, x;
	while (n < max && (x = fat_get(v, c + n - 1)) == c + n)
		n++;
	*after = n < max ? fat_get(v, c + n - 1) : fat_get(v, c + n - 1);
	return n;
}

/* ---- volume ---- */
const char *vol_open(struct vol *v, u8 *sec)
{
	const char *e;
	memset(v, 0, sizeof(*v));
	v->dev = bio_open("sdmmc1");
	if (!v->dev)
		return "card not set up";
	e = fat_open(&v->f, v->dev, sec);
	if (e) {
		bio_close(v->dev);
		return e;
	}
#ifdef MORPHEUS_DEV
	v->fs = malloc(512 + 32768u * 2 + 1024);
#else
	v->fs = malloc(512 + 32768u * 2);
#endif
	if (!v->fs) {
		bio_close(v->dev);
		return "out of memory";
	}
	v->cb = v->fs + 512;                    /* one directory cluster (up to 64 sectors = 32 KB) */
	v->fsec = 0xffffffffu;
	v->next = 2;
	v->cbc = 0;
#ifdef MORPHEUS_DEV
	v->bs = v->cb + 65536;
	v->bsec = 0xffffffffu;
	if (v->f.ex) {
		vol_note(v);
		return 0;
	}
#endif
	if (v->f.spc > 64) {
		vol_close(v);
		return "clusters over 32 KB";
	}
#ifdef MORPHEUS_DEV
	vol_note(v);
#endif
	return 0;
}

void vol_close(struct vol *v)
{
	u8 *s;
	if (!v->dev)
		return;
#ifdef MORPHEUS_DEV
	vol_note(0);
#endif
	fat_flush(v);
#ifdef MORPHEUS_DEV
	if (v->f.ex) {
		ex_clean(v);
		goto out;
	}
#endif
	/* FSInfo: free count / next free unknown (Android and PCs recount) */
	s = v->cb;
	if (!v_rd(v, v->f.fsinfo, s, 1) && le32(s) == 0x41615252 && le32(s + 0x1e4) == 0x61417272) {
		st32(s + 0x1e8, 0xffffffffu);
		st32(s + 0x1ec, 0xffffffffu);
		v_wr(v, v->f.fsinfo, s, 1);
	}
#ifdef MORPHEUS_DEV
out:
#endif
	free(v->fs);
	bio_close(v->dev);
	v->dev = 0;
}

/* ---- directories (one cluster in v->cb at a time) ---- */
static int dc_load(struct vol *v, u32 c)
{
	if (v->cbc == c)
		return 0;
	if (v_rd(v, clus_lba(v, c), v->cb, v->f.spc))
		return -1;
	v->cbc = c;
	return 0;
}

static int dc_save(struct vol *v)
{
	return v_wr(v, clus_lba(v, v->cbc), v->cb, v->f.spc);
}

#ifdef MORPHEUS_TOUCH
/* like dir_find, but '?' in the pattern matches any character (touch research build only) */
int dir_match(struct vol *v, clus_t dir, const char *pat, struct dent *e)
{
	u32 c = (u32)dir, i, k, per = v->f.spc * 16;
#ifdef MORPHEUS_DEV
	if (v->f.ex)
		return ex_match(v, dir, pat, e);
#endif
	while (!is_eoc(c)) {
		if (dc_load(v, c))
			return -1;
		for (i = 0; i < per; i++) {
			u8 *d = v->cb + 32 * i;
			if (d[0] == 0)
				return 1;
			if (d[0] == 0xe5 || d[11] == 0x0f || (d[11] & 0x18))
				continue;
			for (k = 0; k < 11 && (pat[k] == '?' || pat[k] == d[k]); k++)
				;
			if (k == 11) {
				e->clus = (u32)(d[20] | d[21] << 8) << 16 | d[26] | d[27] << 8;
				e->size = le32(d + 28);
				e->attr = d[11];
				e->dc = c;
				e->idx = i;
				return 0;
			}
		}
		c = fat_get(v, c);
	}
	return 1;
}
#endif

/* 8.3 name ("MORPHEUS   ", "MB000001BIN") in directory dir -> entry (copied to *e), 0 found */
int dir_find(struct vol *v, clus_t dir, const char *n83, struct dent *e)
{
	u32 c = (u32)dir, i, per = v->f.spc * 16;
#ifdef MORPHEUS_DEV
	if (v->f.ex) {
		char nm[16];
		ex_long(nm, n83);
		return ex_find(v, dir, nm, e);
	}
#endif
	while (!is_eoc(c)) {
		if (dc_load(v, c))
			return -1;
		for (i = 0; i < per; i++) {
			u8 *d = v->cb + 32 * i;
			if (d[0] == 0)
				return 1;
			if (d[0] == 0xe5 || d[11] == 0x0f)
				continue;
			if (!neq(d, n83, 11)) {
				e->clus = (u32)(d[20] | d[21] << 8) << 16 | d[26] | d[27] << 8;
				e->size = le32(d + 28);
				e->attr = d[11];
				e->dc = c;
				e->idx = i;
				return 0;
			}
		}
		c = fat_get(v, c);
	}
	return 1;
}

static u8 lfn_sum(const char *n83)
{
	u8 s = 0;
	int i;
	for (i = 0; i < 11; i++)
		s = ((s & 1) << 7) + (s >> 1) + (u8)n83[i];
	return s;
}

/* add entry n83 (+ long name `lfn` when given) to dir; size/clus/attr as given. Extends the folder when full. */
int dir_add(struct vol *v, clus_t dir, const char *n83, const char *lfn, clus_t clus, fsize_t size, u8 attr)
{
	u32 c = (u32)dir, last = (u32)dir, i, run = 0, per = v->f.spc * 16, need, nl = 0, k, j, ch;
	u8 *d;
#ifdef MORPHEUS_DEV
	if (v->f.ex)
		return ex_add(v, dir, n83, lfn, clus, size, attr);
#endif
	if (lfn)
		while (lfn[nl])
			nl++;
	need = 1 + (lfn ? (nl + 12) / 13 : 0);
	for (;;) {
		if (is_eoc(c)) {                /* full: one more cluster */
			clus_t nc;
			if (fat_alloc(v, 1, &nc) || fat_set(v, last, (u32)nc) || fat_flush(v))
				return -1;
			memset(v->cb, 0, per * 32);
			v->cbc = (u32)nc;
			if (dc_save(v))
				return -1;
			c = (u32)nc;
		}
		if (dc_load(v, c))
			return -1;
		run = 0;
		for (i = 0; i < per; i++) {
			d = v->cb + 32 * i;
			if (d[0] == 0 || d[0] == 0xe5) {
				if (++run == need)
					goto found;
			} else
				run = 0;
		}
		last = c;
		c = fat_get(v, c);
		if (is_eoc(c)) {                /* growing: a 0x00 entry ends the directory, so the unused */
			int ch = 0;             /* tail of this last cluster becomes "deleted" (0xe5) */
			for (i = 0; i < per; i++)
				if (v->cb[32 * i] == 0) {
					v->cb[32 * i] = 0xe5;
					ch = 1;
				}
			if (ch && dc_save(v))
				return -1;
		}
	}
found:
	i = i + 1 - need;                       /* first slot */
	for (k = 0; k + 1 < need; k++) {        /* long-name pieces, last piece first */
		u32 piece = need - 1 - k;       /* 1-based piece number */
		static const u8 off[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
		d = v->cb + 32 * (i + k);
		memset(d, 0, 32);
		d[0] = piece | (k == 0 ? 0x40 : 0);
		d[11] = 0x0f;
		d[13] = lfn_sum(n83);
		for (j = 0; j < 13; j++) {
			u32 at = (piece - 1) * 13 + j;
			ch = at < nl ? (u8)lfn[at] : at == nl ? 0 : 0xffff;
			st16(d + off[j], ch);
		}
	}
	d = v->cb + 32 * (i + need - 1);
	memset(d, 0, 32);
	memcpy(d, n83, 11);
	d[11] = attr;
	st16(d + 14, fat_when() & 0xffff);      /* time, date: now (local), or 2026-12-11 00:00 when the clock is unknown */
	st16(d + 16, fat_when() >> 16);
	st16(d + 18, fat_when() >> 16);
	st16(d + 22, fat_when() & 0xffff);
	st16(d + 24, fat_when() >> 16);
	st16(d + 20, (u32)clus >> 16);
	st16(d + 26, clus & 0xffff);
	st32(d + 28, (u32)size);
	return dc_save(v);
}

/* a new empty folder cluster ("." and ".."), not yet linked anywhere. *dir = its cluster */
int dir_new(struct vol *v, clus_t parent, clus_t *dir)
{
	clus_t nc;
	u8 *d;
	if (fat_alloc(v, 1, &nc) || fat_flush(v))
		return -1;
#ifdef MORPHEUS_DEV
	if (v->f.ex) {                          /* no "." / ".." there */
		*dir = nc;
		return ex_zero(v, (u32)nc);
	}
#endif
	memset(v->cb, 0, v->f.spc * 512);
	d = v->cb;
	memcpy(d, ".          ", 11); d[11] = 0x10; st16(d + 20, (u32)nc >> 16); st16(d + 26, nc & 0xffff);
	memcpy(d + 32, "..         ", 11); d[43] = 0x10;
	if (parent != v->f.root) {
		st16(d + 32 + 20, (u32)parent >> 16);
		st16(d + 32 + 26, parent & 0xffff);
	}
	v->cbc = (u32)nc;
	if (dc_save(v))
		return -1;
	*dir = nc;
	return 0;
}

int dir_mkdir(struct vol *v, clus_t parent, const char *n83, const char *lfn, clus_t *dir)
{
	if (dir_new(v, parent, dir))
		return -1;
	return dir_add(v, parent, n83, lfn, *dir, 0, 0x10);
}

/* folder MORPHEUS in the root: found or made. *dir = its first cluster */
int dir_morpheus(struct vol *v, clus_t *dir, int make)
{
	struct dent e;
#ifdef MORPHEUS_DEV
	if (v->f.ex) {
		int r = ex_find(v, v->f.root, "MORPHEUS", &e);
		*dir = e.clus;
		if (r <= 0)                     /* there, or not readable, or a file of that name */
			return r || !(e.attr & 0x10) ? -1 : 0;
	} else
#endif
	if (!dir_find(v, v->f.root, "MORPHEUS   ", &e) && (e.attr & 0x10)) {
		*dir = e.clus;
		return 0;
	}
	if (!make)
		return 1;
	return dir_mkdir(v, v->f.root, "MORPHEUS   ", "MORPHEUS", dir);
}

/* subfolders of dir (not "." / ".."): 8.3 names + first clusters; returns how many (up to max) */
u32 dir_subdirs(struct vol *v, clus_t dir, char (*n83)[11], clus_t *clus, u32 max)
{
	u32 c = (u32)dir, i, per = v->f.spc * 16, n = 0;
#ifdef MORPHEUS_DEV
	if (v->f.ex)
		return ex_subdirs(v, dir, n83, clus, max);
#endif
	while (!is_eoc(c) && n < max) {
		if (dc_load(v, c))
			return n;
		for (i = 0; i < per && n < max; i++) {
			u8 *d = v->cb + 32 * i;
			if (d[0] == 0)
				return n;
			if (d[0] == 0xe5 || d[0] == '.' || d[11] == 0x0f || !(d[11] & 0x10))
				continue;
			memcpy(n83[n], d, 11);
			clus[n++] = (u32)(d[20] | d[21] << 8) << 16 | d[26] | d[27] << 8;
		}
		c = fat_get(v, c);
	}
	return n;
}

/* mark entry e (from dir_find) and its long-name entries deleted */
int dir_del(struct vol *v, struct dent *e)
{
	int i;
#ifdef MORPHEUS_DEV
	if (v->f.ex)
		return ex_del(v, e);
#endif
	if (dc_load(v, (u32)e->dc))
		return -1;
	v->cb[32 * e->idx] = 0xe5;
	for (i = (int)e->idx - 1; i >= 0 && v->cb[32 * i + 11] == 0x0f && v->cb[32 * i] != 0xe5; i--)
		v->cb[32 * i] = 0xe5;
	return dc_save(v);
}

/* point entry idx of directory cluster dc at cluster clus */
int dir_setclus(struct vol *v, clus_t dc, u32 idx, clus_t clus)
{
	u8 *d;
#ifdef MORPHEUS_DEV
	if (v->f.ex)
		return -1;
#endif
	if (dc_load(v, (u32)dc))
		return -1;
	d = v->cb + 32 * idx;
	st16(d + 20, (u32)clus >> 16);
	st16(d + 26, clus & 0xffff);
	return dc_save(v);
}

/* delete every file in dir (not ".", ".."), long-name entries included; frees their clusters */
int dir_clear(struct vol *v, clus_t dir)
{
	u32 c = (u32)dir, i, per = v->f.spc * 16, cl;
#ifdef MORPHEUS_DEV
	if (v->f.ex)
		return ex_clear(v, dir);
#endif
	while (!is_eoc(c)) {
		if (dc_load(v, c))
			return -1;
		for (i = 0; i < per; i++) {
			u8 *d = v->cb + 32 * i;
			if (d[0] == 0)
				break;
			if (d[0] == 0xe5 || d[0] == '.')
				continue;
			if (d[11] != 0x0f && !(d[11] & 0x18)) {
				cl = (u32)(d[20] | d[21] << 8) << 16 | d[26] | d[27] << 8;
				if (cl) {
					u32 keep = v->cbc;
					if (fat_free_chain(v, cl))
						return -1;
					v->cbc = keep;  /* fat ops do not touch cb */
				}
			}
			d[0] = 0xe5;
		}
		if (dc_save(v))
			return -1;
		c = fat_get(v, c);
	}
	return 0;
}

/* file data, sequential: a cursor over the cluster chain */
void fc_start(struct vol *v, struct fcur *fc, clus_t first)
{
	fc->c = (u32)first;
	fc->left = 0;                           /* clusters left in the current run */
	fc->v = v;
#ifdef MORPHEUS_DEV
	fc->left = (u32)(first >> 32);          /* a file in one piece */
	fc->after = EOC;
	fc->off = 0;
#endif
}

/* next run: up to max_bytes (whole clusters) at *lba; returns bytes (0 = end of chain) */
u32 fc_next(struct fcur *fc, u32 max_bytes, u32 *lba)
{
	struct vol *v = fc->v;
	u32 cb = v->f.spc * 512, maxc = max_bytes / cb, n, after;
#ifdef MORPHEUS_DEV
	if (v->f.ex)
		return ex_fcnext(fc, max_bytes, lba);
#endif
	if (!fc->left) {
		if (is_eoc(fc->c))
			return 0;
		fc->left = fat_run(v, fc->c, 0x7fffffff, &after);
		fc->after = after;
	}
	n = fc->left < maxc ? fc->left : maxc;
	*lba = clus_lba(v, fc->c);
	fc->left -= n;
	fc->c = fc->left ? fc->c + n : fc->after;
	return n * cb;
}

#ifdef MORPHEUS_DEV
/* every entry of a folder for the file manager: long name (ASCII; others '?'), else the 8.3 name; no volume label,
 * no "." / "..", no system files. Returns how many (up to max). */
u32 dir_list(struct vol *v, clus_t dir, struct fent *o, u32 max)
{
	static const u8 at[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
	u32 c = (u32)dir, i, k, per = v->f.spc * 16, n = 0, nl = 0;
	char lfn[48];
	u8 sum = 0;
	int have = 0;
	if (v->f.ex)
		return ex_list(v, dir, o, max);
	while (!is_eoc(c) && n < max) {
		if (dc_load(v, c))
			return n;
		for (i = 0; i < per && n < max; i++) {
			u8 *d = v->cb + 32 * i;
			if (d[0] == 0)
				return n;
			if (d[0] == 0xe5) {
				have = 0;
				continue;
			}
			if (d[11] == 0x0f) {            /* long-name piece: 13 UCS-2 characters, last piece first */
				u32 ord = (d[0] & 0x3f) - 1;
				if (d[0] & 0x40) {
					memset(lfn, 0, sizeof(lfn));
					sum = d[13];
					have = 1;
					nl = 0;
				}
				if (!have || d[13] != sum)
					continue;
				for (k = 0; k < 13; k++) {
					u32 p = ord * 13 + k, ch = d[at[k]] | d[at[k] + 1] << 8;
					if (ch == 0 || ch == 0xffff || p >= sizeof(lfn) - 1)
						continue;
					lfn[p] = ch < 0x80 ? (char)ch : '?';
					if (p + 1 > nl)
						nl = p + 1;
				}
				continue;
			}
			if (d[0] == '.' || (d[11] & 0x0c)) {
				have = 0;
				continue;
			}
			{
				struct fent *e = &o[n++];
				memset(e, 0, sizeof(*e));
				if (have && lfn_sum((const char *)d) == sum && nl) {
					memcpy(e->name, lfn, sizeof(lfn) - 1);
				} else {                /* 8.3: NT lower-case flags 0x08 name, 0x10 extension */
					u32 j = 0;
					for (k = 0; k < 8 && d[k] != ' '; k++)
						e->name[j++] = (d[12] & 8) && d[k] >= 'A' && d[k] <= 'Z' ? d[k] + 32 : d[k];
					if (d[8] != ' ')
						e->name[j++] = '.';
					for (k = 8; k < 11 && d[k] != ' '; k++)
						e->name[j++] = (d[12] & 16) && d[k] >= 'A' && d[k] <= 'Z' ? d[k] + 32 : d[k];
				}
				e->clus = (u32)(d[20] | d[21] << 8) << 16 | d[26] | d[27] << 8;
				e->size = le32(d + 28);
				e->attr = d[11];
				e->dc = c;
				e->idx = i;
			}
			have = 0;
		}
		c = fat_get(v, c);
	}
	return n;
}
#endif
