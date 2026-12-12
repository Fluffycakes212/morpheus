/* Backup / restore of phone partitions to files on the SD card: one folder per backup, MORPHEUS/BACKUP01..99
 * (a card from before, with the files right in MORPHEUS/, becomes MORPHEUS/BACKUP01 on the first write).
 * Backup: per partition, read -> SHA-256 -> file (split in 2 GiB pieces: FAT32 files stay under 4 GiB), then read the
 * pieces back from the card and compare the hash; the list BACKUP.TXT (sizes, hashes, phone serial) is written last,
 * so a backup without it is incomplete. Restore: 1. check every chosen piece against its hash and the partition size,
 * 2. write, 3. read the partition back and compare. Rules (which partitions, super + metadata + vbmeta, radio only on
 * the same phone) are enforced by the screens (storage.c) and checked again here. */
#include "ovl.h"
#ifdef MORPHEUS_MULTI
u32 rom_active(void);                   /* gpt.c */
#endif

const struct part parts[NPART] = {
	{ "boot_a", G_BOOT }, { "boot_b", G_BOOT }, { "init_boot_a", G_BOOT }, { "init_boot_b", G_BOOT },
	{ "vendor_boot_a", G_BOOT }, { "vendor_boot_b", G_BOOT }, { "dtbo_a", G_BOOT }, { "dtbo_b", G_BOOT },
	{ "vbmeta_a", G_BOOT }, { "vbmeta_b", G_BOOT }, { "vbmeta_system_a", G_BOOT }, { "vbmeta_system_b", G_BOOT },
	{ "vbmeta_vendor_a", G_BOOT }, { "vbmeta_vendor_b", G_BOOT }, { "logo_a", G_BOOT }, { "logo_b", G_BOOT },
	{ "super", G_SYS }, { "metadata", G_SYS },
	{ "nvram", G_RADIO }, { "nvdata", G_RADIO }, { "nvcfg", G_RADIO }, { "protect1", G_RADIO }, { "protect2", G_RADIO },
};

/* bytes per file (FAT32 files stay under 4 GiB). Tagged so test/test_backup.py can shrink it in the image. */
static const volatile struct { char tag[8]; u64 v; } piece = { "PIECESZ:", 2048ull << 20 };
#define PIECE (piece.v)
#define CHUNK (4u << 20)                /* bytes per read / write */
#define TOC "BACKUP  TXT"

u32 cur_ms(void);
const char *get_serial(void);           /* lk 0xd1a0 */
int get_vbat(void);                     /* lk 0x16cc0 */

const char *phone_serial(void)
{
	const char *s = get_serial();
	return s ? s : "";
}

u64 part_size(const char *name)
{
	void *d = bio_open_by_label(name);
	u64 n;
	if (!d)
		return 0;
	n = *(u64 *)((u8 *)d + 0x20);
	bio_close(d);
	return n;
}

static void n83(char *o, u32 i, u32 piece)
{
	snprintf(o, 12, "MB%02u_%03uBIN", i, piece);
}

static void lname(char *o, u32 i, u32 piece, u32 npiece)
{
	if (npiece > 1)
		snprintf(o, 40, "%s.img.%03u", parts[i].name, piece);
	else
		snprintf(o, 40, "%s.img", parts[i].name);
}

static void hex(char *o, const u8 *p, u32 n)
{
	static const char d[] = "0123456789abcdef";
	u32 i;
	for (i = 0; i < n; i++) {
		o[2 * i] = d[p[i] >> 4];
		o[2 * i + 1] = d[p[i] & 15];
	}
	o[2 * n] = 0;
}

static void tick(struct prog *pg, u64 n)
{
	pg->done += n;
	pg->pdone += n;
	wdt_kick();
	if (pg->cb)
		pg->cb(pg);
}

/* hash file pieces of partition i on the card (size bytes) into out; 0 ok */
static const char *hash_files(struct vol *v, u32 dir, u32 i, u64 size, u8 *buf, u8 *out, struct prog *pg)
{
	struct sha256 h;
	struct fcur fc;
	struct dent e;
	char nm[12];
	u32 p, np = (u32)((size + PIECE - 1) / PIECE), lba, n;
	u64 left, off = 0;
	sha256_init(&h);
	for (p = 0; p < np; p++) {
		n83(nm, i, p);
		if (dir_find(v, dir, nm, &e))
			return "file missing on the card";
		left = size - off < PIECE ? size - off : PIECE;
		if (e.size != left)
			return "file size differs";
		fc_start(v, &fc, e.clus);
		while (left) {
			n = fc_next(&fc, CHUNK, &lba);
			if (!n)
				return "file shorter than its size";
			if (n > left)
				n = (u32)((left + 511) & ~511ull);
			if (v_rd(v, lba, buf, n / 512))
				return "card read failed";
			n = n > left ? (u32)left : n;
			sha256_update(&h, buf, n);
			left -= n;
			off += n;
			tick(pg, n);
		}
	}
	sha256_final(&h, out);
	return 0;
}

static int toc_write(struct vol *v, u32 dir, struct bk *b, u32 mask, u8 *buf)
{
	char *t = (char *)buf, sh[65];
	u32 i, n, first;
	n = snprintf(t, 128, "MORPHEUS-BACKUP 1\nserial %s\n", phone_serial());
#ifdef MORPHEUS_MULTI
	n += snprintf(t + n, 16, "rom %u\n", rom_active());
#endif
	for (i = 0; i < NPART; i++) {
		if (!(mask >> i & 1))
			continue;
		hex(sh, b[i].sha, 32);
		n += snprintf(t + n, 160, "%s %llu %s %u\n", parts[i].name, (unsigned long long)b[i].size, sh, b[i].nfile);
	}
	n += snprintf(t + n, 8, "end\n");
	if (fat_alloc(v, (n + v->f.spc * 512 - 1) / (v->f.spc * 512), &first))
		return -1;
	memset(t + n, 0, v->f.spc * 512 - n % (v->f.spc * 512));
	if (v_wr(v, (v->f.data + (first - 2) * v->f.spc), t, (n + 511) / 512))
		return -1;
	return dir_add(v, dir, TOC, "BACKUP.TXT", first, n, 0x20);
}

static u64 sel_bytes(u32 mask, u64 *sz)
{
	u64 t = 0;
	u32 i;
	for (i = 0; i < NPART; i++)
		if (mask >> i & 1)
			t += sz[i];
	return t;
}

/* ---- backup folders ---- */
struct scan { char nm[99][11]; u32 cl[99]; };

static void set_n83(char *o, u32 num) { snprintf(o, 12, "BACKUP%02u   ", num); }

static u32 set_num(const char *n)       /* "BACKUP07   " -> 7, else 0 */
{
	if (neq(n, "BACKUP", 6) || n[6] < '0' || n[6] > '9' || n[7] < '0' || n[7] > '9' || neq(n + 8, "   ", 3))
		return 0;
	return (u32)(n[6] - '0') * 10 + (u32)(n[7] - '0');
}

/* old layout (BACKUP.TXT right in MORPHEUS/): that folder becomes MORPHEUS/BACKUP01. Order: the new MORPHEUS is
 * complete before the root entry is switched to it (one sector write). */
static int migrate(struct vol *v, u32 *mdir)
{
	struct dent e, r;
	u32 old = *mdir, nc;
	if (dir_find(v, old, TOC, &e))
		return 0;
	if (dir_find(v, v->f.root, "MORPHEUS   ", &r) || dir_new(v, v->f.root, &nc) ||
	    dir_add(v, nc, "BACKUP01   ", "BACKUP01", old, 0, 0x10) || dir_setclus(v, old, 1, nc) ||
	    dir_setclus(v, r.dc, r.idx, nc))
		return -1;
	*mdir = nc;
	return 0;
}

/* folders of the backups in mdir (old layout: mdir itself = 01) */
static u32 scan_sets(struct vol *v, u32 mdir, struct scan *sc)
{
	struct dent e;
	if (!dir_find(v, mdir, TOC, &e)) {
		memcpy(sc->nm[0], "BACKUP01   ", 11);
		sc->cl[0] = mdir;
		return 1;
	}
	return dir_subdirs(v, mdir, sc->nm, sc->cl, 99);
}

/* backup *num (0 = newest) -> its folder; *num = the number found */
static const char *set_find(struct vol *v, u32 *num, u32 *dir)
{
	struct scan *sc = malloc(sizeof(*sc));
	u32 mdir, i, n, k, found = 0;
	if (!sc)
		return "out of memory";
	if (dir_morpheus(v, &mdir, 0)) {
		free(sc);
		return "no backup on the card";
	}
	n = scan_sets(v, mdir, sc);
	for (i = 0; i < n; i++) {
		k = set_num(sc->nm[i]);
		if (k && (*num ? k == *num : k > found)) {
			found = k;
			*dir = sc->cl[i];
		}
	}
	free(sc);
	if (!found)
		return *num ? "backup not found" : "no backup on the card";
	*num = found;
	return 0;
}

/* delete backup folder sn (8.3) in mdir: entry first, then its files and clusters */
static int set_del(struct vol *v, u32 mdir, const char *sn)
{
	struct dent e;
	if (dir_find(v, mdir, sn, &e) || !(e.attr & 0x10) || e.clus < 2)
		return -1;
	if (dir_del(v, &e) || dir_clear(v, e.clus) || fat_free_chain(v, e.clus) || fat_flush(v))
		return -1;
	v->cbc = 0;                     /* cached folder cluster is free now */
	return 0;
}

const char *backup_delete(u32 num, char *msg)
{
	struct vol v;
	u32 mdir;
	char sn[12];
	const char *r;
	u8 *sec = malloc(512);
	if (!sec)
		return "out of memory";
	r = vol_open(&v, sec);
	if (r) {
		free(sec);
		return r;
	}
	set_n83(sn, num);
	if (dir_morpheus(&v, &mdir, 0))
		r = "no backup on the card";
	else if (migrate(&v, &mdir))
		r = "card write failed (folder)";
	else if (set_del(&v, mdir, sn)) {
		snprintf(msg, 96, "backup %02u: not found or card write failed", num);
		r = msg;
	}
	vol_close(&v);
	free(sec);
	return r;
}

const char *backup_run(u32 mask, struct prog *pg, char *msg, u32 *num)
{
	struct vol v;
	struct bk *b;
	struct sha256 h;
	struct fcur fc;
	u64 sz[NPART], off, left;
	u32 i, p, np, first, lba, n, dir, clb, mdir, made = 0;
	char nm[12], ln[40], sn[12];
	u8 *buf, *sec, sha[32];
	void *dev = 0;
	const char *e;
	b = malloc(sizeof(*b) * NPART + CHUNK + 512);
	if (!b)
		return "out of memory";
	sec = (u8 *)(b + NPART);
	buf = sec + 512;
	memset(b, 0, sizeof(*b) * NPART);
	for (i = 0; i < NPART; i++) {
		sz[i] = mask >> i & 1 ? part_size(parts[i].name) : 0;
		if ((mask >> i & 1) && (!sz[i] || sz[i] % 512)) {
			snprintf(msg, 96, "partition %s not found", parts[i].name);
			free(b);
			return msg;
		}
	}
	e = vol_open(&v, sec);
	if (e) {
		free(b);
		return e;
	}
	clb = v.f.spc * 512;
	if (dir_morpheus(&v, &mdir, 1) || migrate(&v, &mdir)) {
		e = "card write failed (folder)";
		goto out;
	}
	{       /* next number */
		struct scan *sc = (struct scan *)buf;
		u32 k = dir_subdirs(&v, mdir, sc->nm, sc->cl, 99), hi = 0;
		for (i = 0; i < k; i++)
			if (set_num(sc->nm[i]) > hi)
				hi = set_num(sc->nm[i]);
		if (hi >= 99) {
			e = "99 backups on the card: delete one first";
			goto out;
		}
		*num = hi + 1;
	}
	{       /* room? */
		u32 fr = (fat_flush(&v), fat_count(&v.f, v.dev, buf, CHUNK)), need = 0;
		for (i = 0; i < NPART; i++)
			need += (u32)((sz[i] + clb - 1) / clb);
		if (fr != 0xffffffffu && fr < need + 4) {
			snprintf(msg, 96, "card too full: needs %u MB more", (u32)(((u64)(need + 4 - fr) * clb) >> 20));
			e = msg;
			goto out;
		}
	}
	set_n83(sn, *num);
	snprintf(ln, sizeof(ln), "BACKUP%02u", *num);
	if (dir_mkdir(&v, mdir, sn, ln, &dir)) {
		e = "card write failed (folder)";
		goto out;
	}
	made = 1;
	pg->total = sel_bytes(mask, sz) * 2;    /* write + read back */
	pg->done = 0;
	for (i = 0; i < NPART; i++) {
		if (!(mask >> i & 1))
			continue;
		pg->name = parts[i].name;
		pg->pdone = 0;
		pg->ptotal = sz[i] * 2;
		pg->step = "Copying";
		dev = bio_open_by_label(parts[i].name);
		if (!dev) {
			snprintf(msg, 96, "partition %s not found", parts[i].name);
			e = msg;
			goto out;
		}
		np = (u32)((sz[i] + PIECE - 1) / PIECE);
		sha256_init(&h);
		off = 0;
		for (p = 0; p < np; p++) {
			left = sz[i] - off < PIECE ? sz[i] - off : PIECE;
			n83(nm, i, p);
			lname(ln, i, p, np);
			if (fat_alloc(&v, (u32)((left + clb - 1) / clb), &first) ||
			    dir_add(&v, dir, nm, ln, first, (u32)left, 0x20)) {
				e = "card write failed (card full?)";
				goto out;
			}
			fc_start(&v, &fc, first);
			while (left) {
				n = fc_next(&fc, CHUNK, &lba);
				if (n > left) {
					memset(buf, 0, n);
					n = (u32)((left + 511) & ~511ull);
				}
				if (bio_read(dev, buf, off, n > left ? left : n) != (long)(n > left ? left : n)) {
					snprintf(msg, 96, "read of %s failed", parts[i].name);
					e = msg;
					goto out;
				}
				sha256_update(&h, buf, n > left ? left : n);
				if (v_wr(&v, lba, buf, n / 512)) {
					e = "card write failed";
					goto out;
				}
				n = n > left ? (u32)left : n;
				left -= n;
				off += n;
				tick(pg, n);
			}
		}
		bio_close(dev);
		dev = 0;
		sha256_final(&h, b[i].sha);
		b[i].size = sz[i];
		b[i].nfile = np;
		fat_flush(&v);
		pg->step = "Checking";
		e = hash_files(&v, dir, i, sz[i], buf, sha, pg);
		if (!e && neq(sha, b[i].sha, 32))
			e = "read back from the card differs";
		if (e) {
			snprintf(msg, 96, "%s: %s", parts[i].name, e);
			e = msg;
			goto out;
		}
		snprintf(pg->line, sizeof(pg->line), "%s: %llu MB, checked", parts[i].name, (unsigned long long)(sz[i] >> 20));
		pg->logline = 1;
		if (pg->cb)
			pg->cb(pg);
	}
	if (toc_write(&v, dir, b, mask, buf))
		e = "card write failed (BACKUP.TXT)";
out:
	if (dev)
		bio_close(dev);
	if (e && made)
		set_del(&v, mdir, sn);          /* no half backups left behind */
	vol_close(&v);
	free(b);
	return e;
}

/* ---- restore ---- */
static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

static const char *word(const char *s, char *o, u32 max)
{
	u32 n = 0;
	while (*s == ' ')
		s++;
	while (*s && *s != ' ' && *s != '\n') {
		if (n + 1 < max)
			o[n++] = *s;
		s++;
	}
	o[n] = 0;
	return s;
}

static u64 num(const char *s)
{
	u64 n = 0;
	while (*s >= '0' && *s <= '9')
		n = n * 10 + (u64)(*s++ - '0');
	return n;
}

/* reads BACKUP.TXT: b[] filled (present = in the backup), serial = the backup's phone serial (64 B). 0 ok */
static const char *toc_parse(struct vol *v, u32 dir, struct bk *b, char *serial, u8 *buf)
{
	struct dent e;
	u32 i, k, lba;
	struct fcur fc;
	char w[80], *t;
	const char *s, *r = 0;
	memset(b, 0, sizeof(*b) * NPART);
#ifdef MORPHEUS_MULTI
	for (i = 0; i < NPART; i++)
		b[i].rom = 1;                   /* backups from before multi-boot are Main's */
#endif
	serial[0] = 0;
	if (dir_find(v, dir, TOC, &e)) {
		r = "backup incomplete (no BACKUP.TXT)";
		goto out;
	}
	if (e.size > (60 << 10)) {
		r = "BACKUP.TXT too big";
		goto out;
	}
	fc_start(v, &fc, e.clus);
	for (k = 0; k < e.size;) {
		u32 n = fc_next(&fc, (64 << 10) - k > v->f.spc * 512 ? v->f.spc * 512 : 0, &lba);
		if (!n || v_rd(v, lba, buf + k, n / 512)) {
			r = "BACKUP.TXT unreadable";
			goto out;
		}
		k += n;
	}
	t = (char *)buf;
	t[e.size] = 0;
	s = word(t, w, sizeof(w));
	if (!streq(w, "MORPHEUS-BACKUP")) {
		r = "BACKUP.TXT not a Morpheus backup";
		goto out;
	}
	while (*s && *s != '\n')
		s++;
	while (*s) {
		s++;
		s = word(s, w, sizeof(w));
		if (streq(w, "end") || !w[0])
			break;
		if (streq(w, "serial")) {
			s = word(s, serial, 64);
			continue;
		}
#ifdef MORPHEUS_MULTI
		if (streq(w, "rom")) {
			s = word(s, w, sizeof(w));
			for (i = 0; i < NPART; i++)
				b[i].rom = (u32)num(w);
			continue;
		}
#endif
		for (i = 0; i < NPART && !streq(w, parts[i].name); i++)
			;
		if (i == NPART) {
			while (*s && *s != '\n')
				s++;
			continue;
		}
		s = word(s, w, sizeof(w));
		b[i].size = num(w);
		s = word(s, w, sizeof(w));
		for (k = 0; k < 32; k++)
			b[i].sha[k] = (u8)(hexval(w[2 * k]) << 4 | hexval(w[2 * k + 1]));
		s = word(s, w, sizeof(w));
		b[i].nfile = (u32)num(w);
		b[i].present = b[i].size && b[i].nfile;
	}
out:
	return r;
}

const char *backup_read(u32 num, struct bk *b, char *serial, char *msg)
{
	struct vol v;
	u32 dir;
	const char *r;
	u8 *buf = malloc(64 << 10);
	(void)msg;
	memset(b, 0, sizeof(*b) * NPART);
	serial[0] = 0;
	if (!buf)
		return "out of memory";
	r = vol_open(&v, buf);
	if (r) {
		free(buf);
		return r;
	}
	r = set_find(&v, &num, &dir);
	if (!r)
		r = toc_parse(&v, dir, b, serial, buf);
	vol_close(&v);
	free(buf);
	return r;
}

/* every backup on the card, newest first (up to MAXSET) */
const char *backup_sets(struct bset *out, u32 *n, char *msg)
{
	struct vol v;
	struct scan *sc;
	struct bk *b;
	struct bset t;
	char ser[64];
	u32 mdir, i, j, k;
	const char *r;
	u8 *buf = malloc((64 << 10) + sizeof(*sc) + sizeof(*b) * NPART);
	(void)msg;
	*n = 0;
	if (!buf)
		return "out of memory";
	sc = (struct scan *)(buf + (64 << 10));
	b = (struct bk *)(sc + 1);
	r = vol_open(&v, buf);
	if (r) {
		free(buf);
		return r;
	}
	if (dir_morpheus(&v, &mdir, 0))
		goto out;
	k = scan_sets(&v, mdir, sc);
	for (i = 0; i < k; i++) {
		memset(&t, 0, sizeof(t));
		t.num = set_num(sc->nm[i]);
		t.dir = sc->cl[i];
		if (!t.num)
			continue;
		if (!toc_parse(&v, t.dir, b, ser, buf)) {
			t.ok = 1;
			t.mine = streq(ser, phone_serial());
#ifdef MORPHEUS_MULTI
			t.rom = b[0].rom;
#endif
			for (j = 0; j < NPART; j++)
				if (b[j].present) {
					t.nparts++;
					t.bytes += b[j].size;
				}
		}
		for (j = *n; j > 0 && out[j - 1].num < t.num; j--)     /* newest first */
			if (j < MAXSET)
				out[j] = out[j - 1];
		if (j < MAXSET) {
			out[j] = t;
			if (*n < MAXSET)
				(*n)++;
		}
	}
out:
	vol_close(&v);
	free(buf);
	return 0;
}



/* write the chosen partitions back (mask) from the backup b (from backup_read) */
const char *restore_run(u32 num, u32 mask, struct bk *b, struct prog *pg, char *msg)
{
	struct vol v;
	struct fcur fc;
	struct dent e;
	struct sha256 h;
	u32 i, p, dir, lba, n;
	u64 off, left, tot = 0;
	char nm[12];
	u8 *buf, *sec, sha[32];
	void *dev = 0;
	const char *r;
	buf = malloc(CHUNK + 512);
	if (!buf)
		return "out of memory";
#ifdef MORPHEUS_MULTI
	for (i = 0; i < NPART; i++)             /* boot_a, super ... are the running ROM's: never another ROM's backup */
		if ((mask >> i & 1) && parts[i].group != G_RADIO && b[0].rom != rom_active()) {
			free(buf);
			snprintf(msg, 96, b[0].rom == 1 ? "backup of Main: select Main first" :
				 "backup of ROM %u: select that ROM first", b[0].rom);
			return msg;
		}
#endif
	sec = buf + CHUNK;
	r = vol_open(&v, sec);
	if (r) {
		free(buf);
		return r;
	}
	r = set_find(&v, &num, &dir);
	if (r)
		goto out;
	for (i = 0; i < NPART; i++)
		if (mask >> i & 1) {
			if (!b[i].present) {
				r = "partition not in the backup";
				goto out;
			}
			if (part_size(parts[i].name) != b[i].size) {
				snprintf(msg, 96, "%s: size differs from the backup", parts[i].name);
				r = msg;
				goto out;
			}
			tot += b[i].size;
		}
	pg->total = tot * 3;
	pg->done = 0;
	/* 1. check the whole backup first: nothing is written if any piece is wrong */
	pg->step = "1/3 Checking the backup";
	for (i = 0; i < NPART; i++) {
		if (!(mask >> i & 1))
			continue;
		pg->name = parts[i].name;
		pg->pdone = 0;
		pg->ptotal = b[i].size;
		r = hash_files(&v, dir, i, b[i].size, buf, sha, pg);
		if (!r && neq(sha, b[i].sha, 32))
			r = "checksum differs: backup damaged";
		if (r) {
			snprintf(msg, 96, "%s: %s (nothing written)", parts[i].name, r);
			r = msg;
			goto out;
		}
	}
	snprintf(pg->line, sizeof(pg->line), "1. Checked the backup: checksums OK");
	pg->logline = 1;
	if (pg->cb)
		pg->cb(pg);
	/* 2. write */
	pg->step = "2/3 Writing";
	for (i = 0; i < NPART; i++) {
		if (!(mask >> i & 1))
			continue;
		pg->name = parts[i].name;
		pg->pdone = 0;
		pg->ptotal = b[i].size;
		dev = bio_open_by_label(parts[i].name);
		if (!dev) {
			r = "partition not found";
			goto out;
		}
		off = 0;
		for (p = 0; p < b[i].nfile; p++) {
			n83(nm, i, p);
			if (dir_find(&v, dir, nm, &e)) {
				r = "file missing on the card";
				goto out;
			}
			left = e.size;
			fc_start(&v, &fc, e.clus);
			while (left) {
				n = fc_next(&fc, CHUNK, &lba);
				if (!n || v_rd(&v, lba, buf, (n > left ? (u32)((left + 511) & ~511ull) : n) / 512)) {
					r = "card read failed";
					goto out;
				}
				n = n > left ? (u32)left : n;
				if (bio_write(dev, buf, off, n) != (long)n) {
					snprintf(msg, 96, "WRITE OF %s FAILED at %llu MB", parts[i].name,
						 (unsigned long long)(off >> 20));
					r = msg;
					goto out;
				}
				left -= n;
				off += n;
				tick(pg, n);
			}
		}
		bio_close(dev);
		dev = 0;
		snprintf(pg->line, sizeof(pg->line), "%s written", parts[i].name);
		pg->logline = 1;
		if (pg->cb)
			pg->cb(pg);
	}
	/* 3. read back */
	pg->step = "3/3 Reading back";
	for (i = 0; i < NPART; i++) {
		if (!(mask >> i & 1))
			continue;
		pg->name = parts[i].name;
		pg->pdone = 0;
		pg->ptotal = b[i].size;
		dev = bio_open_by_label(parts[i].name);
		if (!dev) {
			r = "partition not found";
			goto out;
		}
		sha256_init(&h);
		for (off = 0; off < b[i].size; off += n) {
			n = b[i].size - off < CHUNK ? (u32)(b[i].size - off) : CHUNK;
			if (bio_read(dev, buf, off, n) != (long)n) {
				r = "read back failed";
				goto out;
			}
			sha256_update(&h, buf, n);
			tick(pg, n);
		}
		bio_close(dev);
		dev = 0;
		sha256_final(&h, sha);
		if (neq(sha, b[i].sha, 32)) {
			snprintf(msg, 96, "%s: READ BACK DIFFERS from the backup", parts[i].name);
			r = msg;
			goto out;
		}
	}
	snprintf(pg->line, sizeof(pg->line), "3. Read back: all match the backup");
	pg->logline = 1;
	if (pg->cb)
		pg->cb(pg);
out:
	if (dev)
		bio_close(dev);
	vol_close(&v);
	free(buf);
	return r;
}
