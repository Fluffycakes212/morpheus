/* Multi-boot engine: every extra ROM has its own ten partitions, cut from the end of userdata. A ROM runs unmodified
 * because the partitions it uses always carry the normal names; switching only renames table entries:
 *   active ROM:  boot_a init_boot_a vendor_boot_a dtbo_a vbmeta_a vbmeta_system_a vbmeta_vendor_a metadata super userdata
 *   ROM n, not active:     rN_boot rN_init_boot ... rN_userdata
 *   Main while ROM n runs: mN_boot ... mN_userdata   (N tells which ROM has the normal names)
 * Order of every write: backup copy (entries, header), read back, then the main copy, read back. Each copy has its own
 * checksum, so after a power cut one of them is complete; gpt_repair (every start, before the menu) copies it over the
 * other one. lk reads the table once at start: every change ends with a restart. */
#include "gpt.h"

#define DATA_MIN (20 * GB / LBA)        /* smallest userdata of an extra ROM */
#define MAIN_MIN10 5                    /* Main keeps at least 50 GB */
#define WIPE_BLK ((64u << 20) / LBA)      /* cleared at the start of a big partition */

void platform_halt(int action, int reason);     /* lk 0x183d4 */

static const char *const base[NBASE] = { "boot", "init_boot", "vendor_boot", "dtbo", "vbmeta", "vbmeta_system",
	"vbmeta_vendor", "metadata", "super", "userdata" };

static u32 g32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static u64 g64(const u8 *p) { return g32(p) | (u64)g32(p + 4) << 32; }
static void s32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void s64(u8 *p, u64 v) { s32(p, (u32)v); s32(p + 4, (u32)(v >> 32)); }

static u32 crc32(u32 c, const u8 *p, u32 n)
{
	u32 k;
	for (c = ~c; n--; p++)
		for (c ^= *p, k = 0; k < 8; k++)
			c = c >> 1 ^ (0xedb88320u & -(c & 1));
	return ~c;
}

u64 ent_lba(const u8 *e, int last) { return g64(e + (last ? 40 : 32)); }

static void ent_name(const u8 *e, char *o)      /* 37 B */
{
	u32 i;
	for (i = 0; i < 36; i++) {
		o[i] = e[57 + 2 * i] ? '?' : (char)e[56 + 2 * i];
		if (!o[i])
			return;
	}
	o[36] = 0;
}

static void ent_rename(u8 *e, const char *s)
{
	u32 i;
	memset(e + 56, 0, 72);
	for (i = 0; s[i] && i < 35; i++)
		e[56 + 2 * i] = (u8)s[i];
}

/* name of partition b: kind 0 = in use (normal name), 'r' / 'm' = parked with number num */
static void mkname(char *o, int b, char kind, u32 num)
{
	if (kind)
		snprintf(o, 37, "%s%u_%s", kind == 'r' ? "r" : "m", num, base[b]);
	else
		snprintf(o, 37, "%s%s", base[b], b < 7 ? "_a" : "");
}

static int dev_rd(struct gpt *g, u64 lba, void *b, u32 blk)
{
	return bio_read(g->dev, b, lba * LBA, blk * LBA) != (long)(blk * LBA);
}

static int dev_wr(struct gpt *g, u64 lba, const void *b, u32 blk)
{
	return lba == 0 || lba + blk > g->nb || bio_write(g->dev, b, lba * LBA, blk * LBA) != (long)(blk * LBA);
}

/* read the copy whose header is at block at into t (TAB bytes) and check it completely; 1 = good */
static int tab_load(struct gpt *g, u64 at, u8 *t)
{
	u64 el;
	u32 n, c;
	memset(t, 0, TAB);
	if (dev_rd(g, at, t, 1) || neq(t, "EFI PART", 8) || g32(t + 12) != 92)
		return 0;
	c = g32(t + 16);
	s32(t + 16, 0);
	if (crc32(0, t, 92) != c)
		return 0;
	s32(t + 16, c);
	el = g64(t + 72);
	n = g32(t + 80);
	if (g64(t + 24) != at || g32(t + 84) != 128 || !n || n > NENT ||
	    (at == 1 ? el != 2 : el <= g64(t + 48) || el + ENT_BLK > at))
		return 0;
	if (g64(t + 48) >= g->nb || dev_rd(g, el, t + LBA, ENT_BLK))
		return 0;
	memset(t + LBA + n * 128, 0, (NENT - n) * 128);
	return crc32(0, t + LBA, n * 128) == g32(t + 88);
}

static int tab_same(const u8 *a, const u8 *b)
{
	return g32(a + 80) == g32(b + 80) && !neq(a + 40, b + 40, 32) && !neq(a + LBA, b + LBA, NENT * 128);
}

/* write g->cur as the main (main = 1) or backup copy: entries, then the header, then read it all back; 0 ok */
static int tab_write(struct gpt *g, int main)
{
	u8 *t = g->cur;
	u64 at = main ? 1 : g->nb - 1, el = main ? 2 : g64(t + 48) + 1;
	if (!main && el + ENT_BLK > g->nb - 1)
		return -1;
	s64(t + 24, at);
	s64(t + 32, main ? g->nb - 1 : 1);
	s64(t + 72, el);
	s32(t + 80, g->n);
	s32(t + 88, crc32(0, t + LBA, g->n * 128));
	s32(t + 16, 0);
	s32(t + 16, crc32(0, t, 92));
	if (dev_wr(g, el, t + LBA, ENT_BLK) || dev_wr(g, at, t, 1))
		return -1;
	return !tab_load(g, at, g->tmp) || neq(g->tmp, t, TAB);
}

/* ---------- ROM sets ---------- */
static int name_base(const char *s)
{
	int b;
	for (b = 0; b < NBASE; b++)
		if (streq(s, base[b]))
			return b;
	return -1;
}

struct rom *rom_get(struct gpt *g, u32 num)
{
	u32 i;
	for (i = 0; i < g->nrom; i++)
		if (g->rom[i].num == num)
			return &g->rom[i];
	return 0;
}

static u64 ent_blk(struct gpt *g, int i)
{
	return ent_lba(g->ent + 128 * i, 1) - ent_lba(g->ent + 128 * i, 0) + 1;
}

const char *rom_missing(struct rom *r)
{
	int b;
	for (b = 0; b < NBASE; b++)
		if (r->idx[b] < 0)
			return base[b];
	return 0;
}

/* is something installed? boot, vendor_boot and super must start with their magic (the install tool writes boot last) */
static int rom_filled(struct gpt *g, struct rom *r)
{
	static const struct { int b; u32 blk; const char *m; } want[3] = {
		{ 0, 0, "ANDROID!" }, { 2, 0, "VNDRBOOT" }, { B_SUPER, SUPER1, "gDla" } };
	int i;
	for (i = 0; i < 3; i++)
		if (dev_rd(g, ent_lba(g->ent + 128 * r->idx[want[i].b], 0) + want[i].blk, g->tmp, 1) ||
		    neq(g->tmp, want[i].m, i == 2 ? 4 : 8))
			return 0;
	return 1;
}

static int in_set(struct gpt *g, int e)
{
	u32 r, b;
	for (r = 0; r < g->nrom; r++)
		for (b = 0; b < NBASE; b++)
			if (g->rom[r].idx[b] == e)
				return 1;
	return 0;
}

static const char *bad_name(struct gpt *g, const char *what, const char *nm)
{
#ifdef MORPHEUS_DEV
	what = tr(what);
#endif
	snprintf(g->badbuf, sizeof(g->badbuf), "%s %s", nm, what);
	return g->bad = g->badbuf;
}

/* g->ent -> ROM list. Anything that doesn't add up sets g->bad. */
static const char *gpt_scan(struct gpt *g)
{
	int real[NBASE], park[NBASE], ext[10][NBASE], b, b2, *slot;
	u32 i, j, k, parked = 0, mnum = 0, used[10];
	u64 a, z, at;
	char nm[40];
	g->bad = 0;
	g->nrom = 0;
	g->active = 0;
	g->gap_len = 0;
	memset(used, 0, sizeof(used));
	for (b = 0; b < NBASE; b++) {
		real[b] = park[b] = -1;
		for (k = 0; k < 10; k++)
			ext[k][b] = -1;
	}
	for (i = 0; i < g->n; i++) {
		a = ent_lba(g->ent + 128 * i, 0);
		z = ent_lba(g->ent + 128 * i, 1);
		ent_name(g->ent + 128 * i, nm);
#ifdef MORPHEUS_DEV
		if (!g64(g->ent + 128 * i) && !g64(g->ent + 128 * i + 8))
			continue;               /* no type = an unused entry: allowed anywhere in the table (Linux skips it too) */
#endif
		if (!a || z < a || z > g64(g->cur + 48))
			return bad_name(g, "has a wrong range", nm);
		for (j = 0; j < i; j++)
			if (a <= ent_lba(g->ent + 128 * j, 1) && z >= ent_lba(g->ent + 128 * j, 0))
				return bad_name(g, "overlaps", nm);
		slot = 0;
		for (b = 0; b < NBASE; b++) {
			char t[40];
			mkname(t, b, 0, 0);
			if (streq(nm, t))
				slot = &real[b];
		}
		if ((nm[0] == 'r' || nm[0] == 'm') && nm[1] >= '2' && nm[1] <= '0' + ROM_MAX && nm[2] == '_' &&
		    (b2 = name_base(nm + 3)) >= 0) {
			k = (u32)(nm[1] - '0');
			if (nm[0] == 'r') {
				slot = &ext[k][b2];
				used[k] = 1;
			} else {
				slot = &park[b2];
				if (mnum && mnum != k)
					return bad_name(g, "does not fit", nm);
				mnum = k;
				parked++;
			}
		}
		if (slot) {
			if (*slot >= 0)
				return bad_name(g, "is there twice", nm);
			*slot = (int)i;
		}
	}
	for (b = 0; b < NBASE; b++)
		if (real[b] < 0) {
			mkname(nm, b, 0, 0);
			return bad_name(g, "is missing", nm);
		}
	if (parked && (parked != NBASE || used[mnum]))
		return g->bad = "names of two ROMs are mixed";
	g->active = parked ? mnum : 1;
	for (k = 1; k <= ROM_MAX; k++) {
		struct rom *r = &g->rom[g->nrom];
		int *src = k == 1 ? (parked ? park : real) : k == g->active ? real : used[k] ? ext[k] : 0;
		if (!src)
			continue;
		memset(r, 0, sizeof(*r));
		r->num = k;
		for (b = 0; b < NBASE; b++) {
			r->idx[b] = src[b];
			if (src[b] >= 0)
				r->total += ent_blk(g, src[b]) * LBA;
		}
		r->sys = src[B_SUPER] < 0 ? 0 : ent_blk(g, src[B_SUPER]) * LBA;
		r->data = src[B_DATA] < 0 ? 0 : ent_blk(g, src[B_DATA]) * LBA;
		r->state = rom_missing(r) ? R_BAD : k == g->active || rom_filled(g, r) ? R_READY : R_EMPTY;
		g->nrom++;
	}
	/* pool = Main's userdata .. the next partition that belongs to no ROM */
	g->data0 = ent_lba(g->ent + 128 * g->rom[0].idx[B_DATA], 0);
	g->pool_end = g64(g->cur + 48) + 1;
	for (i = 0; i < g->n; i++) {
		a = ent_lba(g->ent + 128 * i, 0);
		if (a > g->data0 && a < g->pool_end && !in_set(g, (int)i))
			g->pool_end = a;
	}
	for (at = g->data0; at < g->pool_end; at = z + 1) {     /* walk it: the biggest hole */
		int hit = -1;
		for (i = 0; i < g->n; i++) {
			u64 s = ent_lba(g->ent + 128 * i, 0);
			if (s >= at && s < g->pool_end && (hit < 0 || s < ent_lba(g->ent + 128 * hit, 0)))
				hit = (int)i;
		}
		a = hit < 0 ? g->pool_end : ent_lba(g->ent + 128 * hit, 0);
		z = hit < 0 ? a : ent_lba(g->ent + 128 * hit, 1);
		if (a - at > g->gap_len) {
			g->gap = at;
			g->gap_len = a - at;
		}
	}
	return 0;
}

/* ---------- open / repair / commit ---------- */
const char *gpt_open(struct gpt *g)
{
	memset(g, 0, sizeof(*g));
	g->bad = "can't read the storage";
	g->dev = bio_open("bootdevice");
	if (!g->dev)
		return g->bad;
	if (*(u32 *)((u8 *)g->dev + 0x28) != LBA)
		return g->bad = "unknown block size";
	g->nb = *(u64 *)((u8 *)g->dev + 0x20) / LBA;
	g->mem = malloc(2 * TAB);
	if (!g->mem || g->nb < 1000)
		return g->bad = "out of memory";
	g->cur = g->mem;
	g->tmp = g->mem + TAB;
	g->ent = g->cur + LBA;
	g->bak_ok = tab_load(g, g->nb - 1, g->tmp);
	g->pri_ok = tab_load(g, 1, g->cur);
	if (g->pri_ok && g->bak_ok)
		g->same = tab_same(g->cur, g->tmp);
	if (!g->pri_ok)
		memcpy(g->cur, g->tmp, TAB);
	if (!g->pri_ok && !g->bak_ok)
		return g->bad = "both partition tables are damaged";
	g->n = g32(g->cur + 80);
	while (g->n > 1 && !ent_lba(g->ent + 128 * (g->n - 1), 0))
		g->n--;                         /* unused entries at the end */
	return gpt_scan(g);
}

void gpt_close(struct gpt *g)
{
	if (g->zero)
		free(g->zero);
	if (g->mem)
		free(g->mem);
	if (g->dev)
		bio_close(g->dev);
	memset(g, 0, sizeof(*g));
}

int gpt_repair(struct gpt *g)
{
	if (!g->dev || !g->mem || (!g->pri_ok && !g->bak_ok) || (g->pri_ok && g->bak_ok && g->same))
		return 0;
	if (g->pri_ok)
		return tab_write(g, 0) ? -1 : 0;
	if (tab_load(g, 1, g->tmp))             /* a read error the first time: nothing is wrong */
		return 0;
	return tab_write(g, 1) ? -1 : 1;
}

#ifdef MORPHEUS_DEV
/* ---------- self-healing: the last good table is kept behind the Morpheus image in lk_a and lk_b ----------
 * (like the protection record at +0x3ff000: flashing an image leaves it alone). Before Morpheus changes the table, the NEW one goes into lk_b's
 * record, afterwards into lk_a's: a start finds the table equal to one of them, whatever a power cut left. A table that is equal to neither was
 * changed by something else (PC tool). heal_start: only the known shift of the table's end is put right by itself; anything else is reported. */
#define TREC_OFF 0x3f0000u              /* the last good table */
#define TOLD_OFF 0x3f8000u              /* the table as it was before the last repair (undo) */
#define TREC_LEN ((1 + 1 + ENT_BLK) * LBA)
struct trec { char magic[8]; u32 ver, n, tries, tcrc; u64 nb; char serial[32]; u32 pad, crc; };
#define TREC_CRC __builtin_offsetof(struct trec, crc)
_Static_assert(OVL_OFF + OVL_MAX + 64 <= TREC_OFF && TREC_OFF + TREC_LEN <= TOLD_OFF && TOLD_OFF + TREC_LEN <= 0x3ff000u, "lk tail");

/* b: 2 * TREC_LEN; record + table at b. 0 = ok (reading: a good record of this phone) */
static int trec_io(struct gpt *g, char slot, u32 off, u8 *b, int write)
{
	struct trec *r = (struct trec *)b;
	char nm[] = "lk_a", ser[32];
	void *d;
	int e = -1;
	memset(ser, 0, sizeof(ser));
	snprintf(ser, sizeof(ser), "%s", phone_serial());
	nm[3] = slot;
	d = bio_open_by_label(nm);
	if (!d)
		return -1;
	if (*(u64 *)((u8 *)d + 0x20) < off + TREC_LEN)
		goto out;
	if (write) {
		memcpy(r->magic, "MORPHTAB", 8);
		r->ver = 1;
		r->nb = g->nb;
		r->pad = 0;
		memcpy(r->serial, ser, sizeof(ser));
		r->tcrc = crc32(0, b + LBA, TAB);
		r->crc = crc32(0, b, TREC_CRC);
		if (bio_write(d, b, off, TREC_LEN) == TREC_LEN && bio_read(d, b + TREC_LEN, off, TREC_LEN) == TREC_LEN)
			e = neq(b, b + TREC_LEN, TREC_LEN) ? -1 : 0;
	} else if (bio_read(d, b, off, TREC_LEN) == TREC_LEN && !neq(r->magic, "MORPHTAB", 8) && r->ver == 1 && r->crc == crc32(0, b, TREC_CRC) &&
		   r->nb == g->nb && r->n && r->n <= NENT && r->tcrc == crc32(0, b + LBA, TAB) && !neq(r->serial, ser, sizeof(ser)))
		e = 0;
out:
	bio_close(d);
	return e;
}

static int trec_put(struct gpt *g, char slot, u32 off, u32 tries)       /* g's table as it is in RAM */
{
	u8 *b = malloc(2 * TREC_LEN);
	int e;
	if (!b)
		return -1;
	memset(b, 0, LBA);
	((struct trec *)b)->n = g->n;
	((struct trec *)b)->tries = tries;
	memcpy(b + LBA, g->cur, TAB);
	e = trec_io(g, slot, off, b, 1);
	free(b);
	return e;
}

/* entries of the table t that are not at the same place in g's (or not there at all) */
static u32 tab_moved(struct gpt *g, const u8 *t, u32 n)
{
	u32 i, j, c = 0;
	for (i = 0; i < n; i++) {
		const u8 *e = t + LBA + 128 * i;
		if (!g64(e) && !g64(e + 8))
			continue;
		for (j = 0; j < g->n && (neq(e + 32, g->ent + 128 * j + 32, 16) || (!g64(g->ent + 128 * j) && !g64(g->ent + 128 * j + 8))); j++)
			;
		c += j == g->n;
	}
	return c;
}

/* g->rec: 0 no record, 1 the table is the recorded one, 2 other names only, 3 partitions moved (g->moved of them) */
void heal_look(struct gpt *g)
{
	u8 *b = malloc(4 * TREC_LEN), *c = b + 2 * TREC_LEN, *k;
	int a, z;
	g->rec = 0;
	g->moved = 0;
	g->recok = 0;
	if (!b)
		return;
	a = !trec_io(g, 'a', TREC_OFF, b, 0);
	z = !trec_io(g, 'b', TREC_OFF, c, 0);
	if (a && !neq(b + 2 * LBA, g->ent, NENT * 128))
		g->recok |= 1;
	if (z && !neq(c + 2 * LBA, g->ent, NENT * 128))
		g->recok |= 2;
	if (g->recok)
		g->rec = 1;
	else if (a || z) {
		k = a ? b : c;
		g->moved = tab_moved(g, k + LBA, ((struct trec *)k)->n);
		g->rec = g->moved ? 3 : 2;
	}
	free(b);
}

/* the recorded good table (undo: the one before the last repair / restore / keep); b: 2 * TREC_LEN, header at b + LBA. Its number of entries, 0 = none */
u32 heal_old(struct gpt *g, u8 *b, int undo)
{
	u32 off = undo ? TOLD_OFF : TREC_OFF;
	return !trec_io(g, 'a', off, b, 0) || !trec_io(g, 'b', off, b, 0) ? ((struct trec *)b)->n : 0;
}

/* how much of the running system stands where the entries at e say: 0 nothing, 1 a part, 2 all of it but its data does not fit there, 3 all of it (the
 * data can't be told: encrypted), 4 with its data. Reads only. */
int heal_marks(struct gpt *g, const u8 *e, u32 n)
{
	static const char *const nm[] = { "boot", "vendor_boot", "super", "userdata" };
	char w[24], x[40];
	u8 *b = g->tmp;
	u32 i, j, got = 0;
	int data = 3;
	for (j = 0; j < 4; j++) {
		snprintf(w, sizeof(w), "%s%s", nm[j], j < 2 ? slot_suffix() : "");
		for (i = 0; i < n; i++) {
			u64 a = g64(e + 128 * i + 32), z = g64(e + 128 * i + 40), len, fs = 0;
			ent_name(e + 128 * i, x);
			if (!streq(x, w))
				continue;
			if (!a || z <= a || z >= g->nb || bio_read(g->dev, b, (a + (j == 2 ? SUPER1 : 0)) * LBA, 4096) != 4096)
				break;
			len = (z - a + 1) * LBA;
			if (j == 0)
				got += !neq(b, "ANDROID!", 8);
			else if (j == 1)
				got += !neq(b, "VNDRBOOT", 8);
			else if (j == 2)
				got += !neq(b, "gDla", 4);
			else {
				if (*(u32 *)(b + 1024) == 0xf2f52010 && *(u32 *)(b + 1024 + 16) == 12)
					fs = g64(b + 1024 + 36) << 12;
				else if (*(u16 *)(b + 1024 + 56) == 0xef53 && *(u32 *)(b + 1024 + 24) <= 6)
					fs = ((*(u32 *)(b + 1024 + 96) & 0x80 ? (u64)*(u32 *)(b + 1024 + 336) << 32 : 0) | *(u32 *)(b + 1024 + 4)) << (10 + *(u32 *)(b + 1024 + 24));
				if (fs)
					data = fs <= len ? 4 : 2;
			}
			break;
		}
	}
	return got == 3 ? data : got ? 1 : 0;
}

static void heal_step(void *ctx, int step) { (void)ctx; (void)step; }

/* the recorded (undo: the kept) table on the phone again; the present one is kept in its place first. 0 = written: restart */
const char *heal_back(struct gpt *g, int undo)
{
	u8 *b = malloc(2 * TREC_LEN);
	const char *e = 0;
	u32 n;
	int i;
	if (!b)
		return "out of memory";
	n = heal_old(g, b, undo);
	if (!g->pri_ok || !g->bak_ok || !g->same)
		e = "table copies damaged or different: restart first";
	else if (!n)
		e = "no other table is kept";
	else if (trec_put(g, 'a', TOLD_OFF, 0) & trec_put(g, 'b', TOLD_OFF, 0))
		e = "the present table can't be kept: not changed";
	if (!e) {
		memcpy(g->cur, b + LBA, TAB);
		g->n = n;
		e = gpt_commit(g, heal_step, 0, 1);
		for (i = 0; i < 2 && !e; i++)
			if (!tab_load(g, i ? g->nb - 1 : 1, g->tmp) || neq(g->tmp + LBA, b + 2 * LBA, NENT * 128))
				e = "read back failed";
	}
	lk_printf("[Morpheus] table: put back: %s\n", e ? e : "ok");
	free(b);
	return e;
}

int heal_keep(struct gpt *g)            /* the table as it is now = the good one; 0 = at least one record holds it */
{
	int e = 0;
	u8 *b;
	if (g->rec == 3 && (b = malloc(2 * TREC_LEN))) {        /* the recorded one stays for `oem rom heal undo` */
		if (heal_old(g, b, 0)) {
			((struct trec *)b)->tries = 0;
			trec_io(g, 'a', TOLD_OFF, b, 1);
			trec_io(g, 'b', TOLD_OFF, b, 1);
		}
		free(b);
	}
	if (!(g->recok & 2))
		e = trec_put(g, 'b', TREC_OFF, 0);
	if (!(g->recok & 1))
		e &= trec_put(g, 'a', TREC_OFF, 0);
	return e;
}

/* every start, after gpt_repair: 0 = nothing to say, 1 = repaired by g->moved blocks (msg; restart: lk read the old table), -1 = a repair failed (msg),
 * 2 = not the recorded table and not the known case: ask, 3 = the known shift, nothing written yet (ok 0 in the public release: the user is asked first) */
int heal_start(struct gpt *g, char *msg, int ok)
{
	struct trec *r;
	u8 *b;
	u32 i, past;
	int k;
	if (!g->pri_ok || !g->bak_ok || !g->same)
		return 0;
	if (g->bad && gpt_fix_end(g, 0, msg) != 1) {
		lk_printf("[Morpheus] table: %s, not a known case, left alone\n", g->bad ? g->bad : "?");
		heal_look(g);
		return g->rec == 3 ? 2 : 0;
	}
	b = malloc(2 * TREC_LEN);
	if (!b)
		return 0;
	r = (struct trec *)b;
	k = !trec_io(g, 'a', TOLD_OFF, b, 0) || !trec_io(g, 'b', TOLD_OFF, b, 0);
	if (g->bad) {
		if (k && r->tries && !neq(b + 2 * LBA, g->ent, NENT * 128)) {
			lk_printf("[Morpheus] table: the last repair did not hold, not tried again\n");
			k = 0;
		} else if (!ok) {
			free(b);
			return 3;
		} else if (trec_put(g, 'a', TOLD_OFF, 0) & trec_put(g, 'b', TOLD_OFF, 0)) {
			lk_printf("[Morpheus] table: the old one can't be kept, not repaired\n");
			k = 0;
		} else {
			/* marked as tried only when it is written: a power cut before that = the next start repairs again. No mark = no restart
			 * (a repair that does not hold could go on for ever) */
			k = !trec_io(g, 'a', TOLD_OFF, b, 0) || !trec_io(g, 'b', TOLD_OFF, b, 0) ? 1 : -1;
			for (past = 0, i = 0; i < g->n; i++)
				if (g64(g->ent + 128 * i + 40) > g64(g->cur + 48))
					past = (u32)(g64(g->ent + 128 * i + 40) - g64(g->cur + 48));
			g->moved = past;
			if (k == 1 && gpt_fix_end(g, 1, msg) != 1)
				k = -1;
			r->tries = 1;
			if (k == 1 && (trec_io(g, 'a', TOLD_OFF, b, 1) & trec_io(g, 'b', TOLD_OFF, b, 1)))
				k = -1;
		}
		lk_printf("[Morpheus] table end: %s%s\n", k ? msg : "not repaired", k < 0 ? " (no restart)" : "");
		free(b);
		return k;
	}
	if (k && r->tries) {                    /* a good start after a repair: the next one may be repaired again */
		r->tries = 0;
		trec_io(g, 'a', TOLD_OFF, b, 1);
		trec_io(g, 'b', TOLD_OFF, b, 1);
	}
	free(b);
	heal_look(g);
	if (g->rec == 3)
		lk_printf("[Morpheus] table: %u partitions moved since the last start, not by Morpheus\n", g->moved);
	else if (g->recok != 3)
		lk_printf("[Morpheus] table: recorded%s\n", heal_keep(g) ? " FAILED" : "");
	return g->rec == 3 ? 2 : 0;
}
#endif

/* g->ent / g->n changed in RAM -> check it, write both copies. Nothing is written if the new table is not sound. */
const char *gpt_commit(struct gpt *g, step_fn fn, void *ctx, int step)
{
	if (g->n > NENT)
		return "too many partitions";
	memset(g->ent + g->n * 128, 0, (NENT - g->n) * 128);
	if (gpt_scan(g))
		return g->bad;
	fn(ctx, step);
#ifdef MORPHEUS_DEV
	trec_put(g, 'b', TREC_OFF, 0);          /* our own change: announced first (no room there = no self-healing, nothing else) */
#endif
	if (tab_write(g, 0))
		return "write of the backup table failed";
	fn(ctx, step + 1);
	if (tab_write(g, 1))
		return "write of the main table failed";
#ifdef MORPHEUS_DEV
	trec_put(g, 'a', TREC_OFF, 0);
#endif
	return 0;
}

void rom_restart(void)
{
	wdt_kick();
	udelay(500000);
	platform_halt(1, 1);
}

static const char *usable(struct gpt *g)        /* may we change anything? */
{
	const char *s = slot_suffix();
	if (g->bad)
		return g->bad;
	if (!g->pri_ok || !g->bak_ok || !g->same)
		return "partition table not repaired: restart first";
	if (!streq(s, "_a"))
		return "only works from slot a";
	return 0;
}

/* ---------- select ---------- */
static void park(struct gpt *g, struct rom *r, char kind, u32 num)
{
	char nm[40];
	int b;
	for (b = 0; b < NBASE; b++) {
		mkname(nm, b, kind, num);
		ent_rename(g->ent + 128 * r->idx[b], nm);
	}
}

const char *rom_select(struct gpt *g, u32 num, step_fn fn, void *ctx)
{
	struct rom *to = rom_get(g, num), *from = rom_get(g, g->active), *mn = rom_get(g, 1);
	const char *e = usable(g);
	if (e)
		return e;
	if (!to)
		return "no such ROM";
	if (to->state != R_READY)
		return to->state == R_BAD ? "this ROM is incomplete" : "nothing is installed in this ROM";
	if (to == from)
		return "this ROM is already active";
	fn(ctx, 1);
	if (from != mn)
		park(g, from, 'r', from->num);
	if (to != mn)
		park(g, mn, 'm', num);
	park(g, to, 0, 0);
	return gpt_commit(g, fn, ctx, 2);
}

/* ---------- clear / delete / add / split ---------- */
static const char *clear(struct gpt *g, u64 lba, u64 blk)
{
	u32 n = 0;
	if (!g->zero) {
		g->zero = malloc(1u << 20);
		if (!g->zero)
			return "out of memory";
		memset(g->zero, 0, 1u << 20);
	}
	for (; blk; lba += n, blk -= n) {
		n = blk > 256 ? 256 : (u32)blk;
		wdt_kick();
		if (dev_wr(g, lba, g->zero, n))
			return "clearing failed";
	}
	return 0;
}

/* empty partition b at lba: Android formats userdata / metadata itself when their start is all zero */
static const char *clear_part(struct gpt *g, int b, u64 lba, u64 blk)
{
	u64 n = b >= 7 ? WIPE_BLK : 256;
	const char *e = clear(g, lba, n < blk ? n : blk);
	if (!e && (dev_rd(g, lba, g->tmp, 1) || neq(g->tmp, g->zero, LBA)))
		e = "clearing failed (read back)";
	return e;
}

static const char *clear_rom(struct gpt *g, struct rom *r)
{
	const char *e = 0;
	int b;
	for (b = 0; b < NBASE && !e; b++)
		if (r->idx[b] >= 0)
			e = clear_part(g, b, ent_lba(g->ent + 128 * r->idx[b], 0), ent_blk(g, r->idx[b]));
	return e;
}

#ifdef MORPHEUS_REL
const char *rom_usable(struct gpt *g) { return usable(g); }

/* one partition of a ROM: its name (37 B) now, size, and whether its start holds anything (super starts at block 1) */
int rom_part(struct gpt *g, struct rom *r, int b, char *name, u64 *bytes)
{
	u8 *e = g->ent + 128 * r->idx[b];
	u32 i;
	if (r->idx[b] < 0) {
		snprintf(name, 37, "%s", base[b]);
		return -1;
	}
	ent_name(e, name);
	*bytes = ent_blk(g, r->idx[b]) * LBA;
	if (dev_rd(g, ent_lba(e, 0) + (b == B_SUPER ? SUPER1 : 0), g->tmp, 1))
		return 0;
	for (i = 0; i < LBA && !g->tmp[i]; i++)
		;
	return i < LBA;
}

/* empty an extra ROM that isn't running, or only its data. The partition table doesn't change. boot goes first, so an
 * interrupted erase leaves an "empty" ROM */
const char *rom_clear(struct gpt *g, u32 num, int all)
{
	struct rom *r = rom_get(g, num);
	const char *e = usable(g);
	int b;
	if (e)
		return e;
	if (num == 1)
		return "Main can't be cleared here";
	if (!r)
		return "no such ROM";
	if (num == g->active)
		return "this ROM is active: switch to another one first";
	if (r->state == R_BAD)
		return "this ROM is incomplete: delete it on the phone";
	if (all)
		return clear_rom(g, r);
	for (b = 7; b < NBASE && !e; b++)
		if (b != B_SUPER)
			e = clear_part(g, b, ent_lba(g->ent + 128 * r->idx[b], 0), ent_blk(g, r->idx[b]));
	return e;
}
#endif

const char *rom_delete(struct gpt *g, u32 num, step_fn fn, void *ctx)
{
	struct rom *r = rom_get(g, num);
	const char *e = usable(g);
	u32 i, b, n = 0;
	if (e)
		return e;
	if (!r || num < 2)
		return "no such ROM";
	if (num == g->active)
		return "this ROM is active: switch to another one first";
	fn(ctx, 1);
	e = clear_rom(g, r);
	if (e)
		return e;
	for (i = 0; i < g->n; i++) {            /* close the gaps: the preloader stops at an empty entry */
		for (b = 0; b < NBASE && r->idx[b] != (int)i; b++)
			;
		if (b < NBASE)
			continue;
		if (n != i)
			memcpy(g->ent + 128 * n, g->ent + 128 * i, 128);
		n++;
	}
	g->n = n;
	return gpt_commit(g, fn, ctx, 2);
}

u32 rom_free_num(struct gpt *g)
{
	u32 k;
	for (k = 2; k <= ROM_MAX; k++)
		if (!rom_get(g, k))
			return g->n + NBASE <= NENT ? k : 0;
	return 0;
}

static u64 up(u64 x) { return (x + ALIGN_BLK - 1) / ALIGN_BLK * ALIGN_BLK; }

u64 rom_sys(struct gpt *g)
{
	u64 t = 0;
	int b;
	for (b = 0; b < B_DATA; b++)
		t += up(ent_blk(g, g->rom[0].idx[b]));
	return t;
}

u64 rom_need(struct gpt *g) { return rom_sys(g) + DATA_MIN; }

/* append ROM num in start .. start + len: same partition sizes as Main, the rest is its userdata (RAM only) */
static const char *add_set(struct gpt *g, u32 num, u64 start, u64 len)
{
	u64 at = up(start), end = start + len, blk;
	char nm[40];
	int b;
	if (g->n + NBASE > NENT || at + rom_need(g) > end)
		return "not enough space";
	for (b = 0; b < NBASE; b++) {
		u8 *src = g->ent + 128 * g->rom[0].idx[b], *d = g->ent + 128 * (g->n + (u32)b);
		blk = b == B_DATA ? end - at : ent_blk(g, g->rom[0].idx[b]);
		memcpy(d, src, 128);            /* type, attributes */
		d[16 + 15] ^= (u8)num;          /* a GUID of its own */
		d[16 + 14] ^= 0x4d;
		s64(d + 32, at);
		s64(d + 40, at + blk - 1);
		mkname(nm, b, 'r', num);
		ent_rename(d, nm);
		at = up(at + blk);
	}
	g->n += NBASE;
	return 0;
}

const char *rom_add(struct gpt *g, step_fn fn, void *ctx)
{
	u32 num = rom_free_num(g);
	const char *e = usable(g);
	if (e)
		return e;
	if (!num)
		return "no room for more ROMs in the table";
	if (up(g->gap) - g->gap + rom_need(g) > g->gap_len)
		return "not enough empty space";
	fn(ctx, 1);
	e = add_set(g, num, g->gap, g->gap_len);
	if (!e)
		e = gpt_scan(g);                /* the new table is checked before anything is written */
	if (!e)
		e = clear_rom(g, rom_get(g, num));
	return e ? e : gpt_commit(g, fn, ctx, 2);
}

/* ---- the split: Main's userdata | ROM 2 | ROM 3 ... | empty ---- */
u64 plan_empty(struct plan *p) { return p->empty10 * STEP_BLK; }

u64 plan_main(struct gpt *g, struct plan *p)
{
	u64 all = g->pool_end - g->data0;
	return p->nrom || p->empty10 ? up(g->data0 + p->main10 * STEP_BLK) - g->data0 : all;
}

static u64 share(struct gpt *g, struct plan *p)         /* blocks per extra ROM */
{
	u64 all = g->pool_end - g->data0, used = plan_main(g, p) + plan_empty(p);
	return used >= all || !p->nrom ? 0 : (all - used) / p->nrom / ALIGN_BLK * ALIGN_BLK;
}

u64 plan_rom(struct gpt *g, struct plan *p, u32 i)
{
	u64 s = share(g, p);
	if (i + 1 == p->nrom)                   /* the last one gets what rounding left over */
		return g->pool_end - g->data0 - plan_main(g, p) - plan_empty(p) - s * i;
	return s;
}

int plan_ok(struct gpt *g, struct plan *p)
{
	if (!p->nrom)
		return !p->empty10;
	return p->main10 >= MAIN_MIN10 && p->nrom < ROM_MAX && g->n + p->nrom * NBASE <= NENT && share(g, p) >= rom_need(g);
}

void plan_start(struct gpt *g, struct plan *p)
{
	p->empty10 = 0;
	for (p->nrom = 2; p->nrom; p->nrom--)
		for (p->main10 = 15; p->main10 >= MAIN_MIN10; p->main10--)
			if (plan_ok(g, p))
				return;
	p->main10 = 15;                         /* too small to split: everything stays Main's */
}

const char *rom_split(struct gpt *g, struct plan *p, step_fn fn, void *ctx)
{
	const char *e = usable(g);
	struct rom *mn;
	u8 *ud;
	u64 at, len;
	u32 i;
	if (e)
		return e;
	if (g->nrom != 1 || g->active != 1)
		return "delete the extra ROMs first";
	if (!plan_ok(g, p))
		return "these sizes do not fit";
	fn(ctx, 1);
	at = g->data0 + plan_main(g, p);
	ud = g->ent + 128 * g->rom[0].idx[B_DATA];
	s64(ud + 40, at - 1);
	for (i = 0; i < p->nrom && !e; i++) {
		len = plan_rom(g, p, i);
		e = add_set(g, i + 2, at, len);
		at += len;
	}
	if (!e)
		e = gpt_scan(g);                /* the new table is checked before anything is written */
	if (e)
		return e;
	fn(ctx, 2);
	/* Main's data goes before the table: a power cut in between leaves the old table and an empty Main */
	mn = &g->rom[0];
	e = clear_part(g, 7, ent_lba(g->ent + 128 * mn->idx[7], 0), ent_blk(g, mn->idx[7]));
	if (!e)
		e = clear_part(g, B_DATA, g->data0, ent_blk(g, mn->idx[B_DATA]));
	for (i = 1; i < g->nrom && !e; i++)
		e = clear_rom(g, &g->rom[i]);
	return e ? e : gpt_commit(g, fn, ctx, 3);
}

#ifdef MORPHEUS_DEV
/* ROMs page (roms.c): wipe one ROM's apps and data (any ROM, also the one in use; the table stays), give every extra ROM's space
 * back to Main, make Main smaller for one more ROM while the others stay. Main's data space only changes together with a wipe
 * of it (encrypted: it can't be moved), and always before the table is written: a power cut in between leaves the old table. */
const char *rom_wipe(struct gpt *g, u32 num, step_fn fn, void *ctx)
{
	struct rom *r = rom_get(g, num);
	const char *e = usable(g);
	if (e)
		return e;
	if (!r || r->idx[7] < 0 || r->idx[B_DATA] < 0)
		return "no such ROM";
	fn(ctx, 1);
	e = clear_part(g, 7, ent_lba(g->ent + 128 * r->idx[7], 0), ent_blk(g, r->idx[7]));
	if (!e)
		e = clear_part(g, B_DATA, ent_lba(g->ent + 128 * r->idx[B_DATA], 0), ent_blk(g, r->idx[B_DATA]));
	return e;
}

static const char *main_clear(struct gpt *g)
{
	struct rom *mn = &g->rom[0];
	const char *e = clear_part(g, 7, ent_lba(g->ent + 128 * mn->idx[7], 0), ent_blk(g, mn->idx[7]));
	return e ? e : clear_part(g, B_DATA, g->data0, ent_blk(g, mn->idx[B_DATA]));
}

const char *rom_merge(struct gpt *g, step_fn fn, void *ctx)
{
	const char *e = usable(g);
	u32 i, k, n = 0;
	int b, ud = -1, keep;
	if (e)
		return e;
	if (g->active != 1)
		return "start Main first";
	if (g->nrom < 2 && g->gap_len < ALIGN_BLK)
		return "Main has all the space already";
	fn(ctx, 1);
	for (i = 0; i < g->n; i++) {            /* the extra ROMs' entries go, the rest closes up */
		keep = 1;
		for (k = 1; k < g->nrom; k++)
			for (b = 0; b < NBASE; b++)
				if (g->rom[k].idx[b] == (int)i)
					keep = 0;
		if (!keep)
			continue;
		if ((int)i == g->rom[0].idx[B_DATA])
			ud = (int)n;
		if (n != i)
			memcpy(g->ent + 128 * n, g->ent + 128 * i, 128);
		n++;
	}
	if (ud < 0)
		return "Main's data partition is missing";
	memset(g->ent + 128 * n, 0, 128 * (g->n - n));
	g->n = n;
	s64(g->ent + 128 * ud + 40, g->pool_end - 1);
	e = gpt_scan(g);                        /* the new table is checked before anything is written */
	if (e)
		return e;
	fn(ctx, 2);
	e = main_clear(g);
	return e ? e : gpt_commit(g, fn, ctx, 3);
}

/* blocks of Main's data space after taking len for a new ROM; 0 = not possible */
u64 shrink_main(struct gpt *g, u64 len)
{
	u64 now = ent_blk(g, g->rom[0].idx[B_DATA]);
	if (g->active != 1 || !rom_free_num(g) || len < rom_need(g) + ALIGN_BLK || len + (u64)MAIN_MIN10 * STEP_BLK > now)
		return 0;
	return now - len;
}

const char *rom_shrink(struct gpt *g, u64 len, step_fn fn, void *ctx)
{
	const char *e = usable(g);
	u64 keep = shrink_main(g, len), end;
	u32 num = rom_free_num(g);
	u8 *ud;
	if (e)
		return e;
	if (!keep)
		return "these sizes do not fit";
	fn(ctx, 1);
	ud = g->ent + 128 * g->rom[0].idx[B_DATA];
	end = ent_lba(ud, 1) + 1;
	s64(ud + 40, g->data0 + keep - 1);
	e = add_set(g, num, g->data0 + keep, end - g->data0 - keep);
	if (!e)
		e = gpt_scan(g);
	if (e)
		return e;
	fn(ctx, 2);
	e = main_clear(g);
	if (!e)
		e = rom_get(g, num) ? clear_rom(g, rom_get(g, num)) : "the new ROM is missing";
	return e ? e : gpt_commit(g, fn, ctx, 3);
}
#endif

/* ---------- copy of the table on the SD card ---------- */
#define SAVE_PRI 34                     /* blocks 0..33, then the last 9 (entries + header of the backup copy) */
#define SAVE_BAK (LBA == 512 ? 33 : 9)
#ifdef MORPHEUS_DEV
/* behind the blocks of TABLE.BIN: whose table it is, so it can be put back safely (Tools > Card > Partition table) */
struct ttail { char magic[8]; u32 ver, when; u64 nb; char serial[32]; u32 dcrc, crc; };
#define TTAIL_CRC __builtin_offsetof(struct ttail, crc)
u32 fat_when(void);
static const char *save_sd(struct gpt *g, char *name, char *msg, int sw)
#else
const char *gpt_save_sd(struct gpt *g, char *name, char *msg)
#endif
{
	u32 n = (SAVE_PRI + SAVE_BAK) * LBA, clb, i, k, lba;
	clus_t dir, first;
#ifdef MORPHEUS_DEV
	if (sw == 2)
		n += LBA;
#endif
	u8 *buf = malloc(2 * (n + (64u << 10))), *chk = buf + n + (64u << 10);
	struct vol v;
	struct fcur fc;
	struct dent d;
	char n83[12];
	const char *e;
	(void)msg;
	if (!buf)
		return "out of memory";
	memset(buf, 0, n + (64u << 10));
	e = vol_open(&v, chk);
	if (e) {
		free(buf);
		return e;
	}
	clb = v.f.spc * 512;
	if (dev_rd(g, 0, buf, SAVE_PRI) || dev_rd(g, g->nb - SAVE_BAK, buf + SAVE_PRI * LBA, SAVE_BAK)) {
		e = "read of the partition table failed";
		goto out;
	}
	e = "card write failed";
#ifdef MORPHEUS_DEV
	if (sw == 2) {
		struct ttail *z = (struct ttail *)(buf + n - LBA);
		memcpy(z->magic, "MORPHTBL", 8);
		z->ver = 1;
		z->when = fat_when();
		z->nb = g->nb;
		snprintf(z->serial, sizeof(z->serial), "%s", phone_serial());
		z->dcrc = crc32(0, buf, n - LBA);
		z->crc = crc32(0, (u8 *)z, TTAIL_CRC);
	}
#endif
	if (dir_morpheus(&v, &dir, 1))
		goto out;
#ifdef MORPHEUS_DEV
	if (sw) {                               /* one file, replaced: SWITCH.BIN at every switch, TABLE.BIN when the table changed */
		memcpy(n83, sw == 2 ? "TABLE   BIN" : "SWITCH  BIN", 12);
		memcpy(name, sw == 2 ? "TABLE.BIN" : "SWITCH.BIN", sw == 2 ? 10 : 11);
		if (!dir_find(&v, dir, n83, &d) && (dir_del(&v, &d) || (d.clus && fat_free_chain(&v, d.clus))))
			goto out;
	} else {
#endif
	for (i = 1; i < 100; i++) {
		snprintf(n83, sizeof(n83), "GPT%02u   BIN", i);
		if (dir_find(&v, dir, n83, &d))
			break;
	}
	if (i == 100) {
		e = "99 saved tables on the card: delete some";
		goto out;
	}
	snprintf(name, 16, "GPT%02u.BIN", i);
#ifdef MORPHEUS_DEV
	}
#endif
	if (fat_alloc(&v, (n + clb - 1) / clb, &first))
		goto out;
	fc_start(&v, &fc, first);
	for (k = 0; k < n; k += i) {
		i = fc_next(&fc, n + clb, &lba);
		if (!i || v_wr(&v, lba, buf + k, (i < n - k ? i : (n - k + 511)) / 512))
			goto out;
	}
	if (dir_add(&v, dir, n83, name, first, n, 0x20) || fat_flush(&v))
		goto out;
	fc_start(&v, &fc, first);
	for (k = 0; k < n; k += i) {
		i = fc_next(&fc, n + clb, &lba);
		if (!i || v_rd(&v, lba, chk + k, (i < n - k ? i : (n - k + 511)) / 512))
			goto out;
	}
	e = neq(buf, chk, n) ? "read back from the card differs" : 0;
out:
	vol_close(&v);
	free(buf);
	return e;
}
#ifdef MORPHEUS_DEV
const char *gpt_save_sd(struct gpt *g, char *name, char *msg) { return save_sd(g, name, msg, 0); }
const char *gpt_save_switch(struct gpt *g, char *name, char *msg) { return save_sd(g, name, msg, 1); }
const char *gpt_save_table(struct gpt *g, char *name, char *msg) { return save_sd(g, name, msg, 2); }

/* the main copy inside the file, checked like tab_load does it: 0 = good */
static int tab_file(struct gpt *g, const u8 *raw, u8 *t)
{
	u32 c, n;
	memset(t, 0, TAB);
	memcpy(t, raw + LBA, LBA);
	if (neq(t, "EFI PART", 8) || g32(t + 12) != 92)
		return -1;
	c = g32(t + 16);
	s32(t + 16, 0);
	if (crc32(0, t, 92) != c)
		return -1;
	s32(t + 16, c);
	n = g32(t + 80);
	if (g64(t + 24) != 1 || g64(t + 72) != 2 || g32(t + 84) != 128 || !n || n > NENT || g64(t + 32) != g->nb - 1 || g64(t + 48) + 1 + ENT_BLK > g->nb - 1)
		return -1;
	memcpy(t + LBA, raw + 2 * LBA, n * 128);
	return crc32(0, t + LBA, n * 128) != g32(t + 88);
}

const char *table_load(struct gpt *g, struct tcopy *c)
{
	u32 n = (SAVE_PRI + SAVE_BAK + 1) * LBA, k, i, lba;
	u8 *b = malloc(n + (64u << 10) + 4096), *sec = b + n + (64u << 10);
	struct ttail *z = (struct ttail *)(b + n - LBA);
	struct vol v;
	struct dent d;
	struct fcur fc;
	clus_t dir;
	const char *e;
	c->t = 0;
	if (!b)
		return "out of memory";
	memset(b, 0, n);
	e = vol_open(&v, sec);
	if (e) {
		free(b);
		return e;
	}
	e = "there is no saved copy on this card";
	if (dir_morpheus(&v, &dir, 0) || dir_find(&v, dir, "TABLE   BIN", &d))
		goto out;
	e = "the copy is damaged";
	if (d.size != n || !d.clus)
		goto out;
	fc_start(&v, &fc, d.clus);
	for (k = 0; k < n; k += i) {
		i = fc_next(&fc, n - k, &lba);
		if (!i || v_rd(&v, lba, b + k, (i < n - k ? i : (n - k + 511)) / 512))
			goto out;
	}
	if (neq(z->magic, "MORPHTBL", 8) || z->ver != 1 || z->crc != crc32(0, (u8 *)z, TTAIL_CRC) || z->dcrc != crc32(0, b, n - LBA))
		goto out;
	z->serial[sizeof(z->serial) - 1] = 0;
	{
		char ser[32];
		snprintf(ser, sizeof(ser), "%s", phone_serial());
		if (!streq(ser, z->serial)) {
			e = "it is from another phone";
			goto out;
		}
	}
	if (z->nb != g->nb) {
		e = "it is for another storage size";
		goto out;
	}
	c->t = malloc(TAB);
	if (!c->t) {
		e = "out of memory";
		goto out;
	}
	if (tab_file(g, b, c->t)) {
		free(c->t);
		c->t = 0;
		goto out;
	}
	c->n = g32(c->t + 80);
	while (c->n > 1 && !ent_lba(c->t + LBA + 128 * (c->n - 1), 0))
		c->n--;
	c->when = z->when;
	e = 0;
out:
	vol_close(&v);
	free(b);
	return e;
}

/* the copy becomes the table. The caller has saved the present one on the card; it also goes where `oem rom heal undo` finds it */
const char *table_put(struct gpt *g, struct tcopy *c)
{
	struct gpt *h = malloc(sizeof(*h));
	const char *e = "out of memory";
	if (!h)
		return e;
	memset(h, 0, sizeof(*h));
	h->dev = g->dev;
	h->nb = g->nb;
	h->mem = malloc(2 * TAB);
	if (!h->mem)
		goto out;
	h->cur = h->mem;
	h->tmp = h->mem + TAB;
	h->ent = h->cur + LBA;
	h->n = c->n;
	h->pri_ok = h->bak_ok = h->same = 1;
	memcpy(h->cur, c->t, TAB);
	e = !streq(slot_suffix(), "_a") ? "only works from slot a" : gpt_scan(h);
	if (!e) {
		if (g->mem && (g->pri_ok || g->bak_ok))
			trec_put(g, 'a', TOLD_OFF, 0), trec_put(g, 'b', TOLD_OFF, 0);
		e = gpt_commit(h, heal_step, 0, 0);
	}
	lk_printf("[Morpheus] table: put back from the card: %s\n", e ? e : "ok");
out:
	if (h->zero)
		free(h->zero);
	if (h->mem)
		free(h->mem);
	free(h);
	return e;
}
#endif

#ifdef MORPHEUS_DEV
/* a table gpt_scan() does not accept, but it can be read and holds no rN_ / mN_ partition: there is only Main */
static int gpt_plain(struct gpt *g)
{
	char nm[40];
	u32 i;
	if (!g->mem || (!g->pri_ok && !g->bak_ok))
		return 0;
	for (i = 0; i < g->n; i++) {
		ent_name(g->ent + 128 * i, nm);
		if ((nm[0] == 'r' || nm[0] == 'm') && nm[1] >= '0' && nm[1] <= '9' && nm[2] == '_')
			return 0;
	}
	return 1;
}
#endif

/* number of the running ROM (the backups note it) */
u32 rom_active(void)
{
	struct gpt *g = malloc(sizeof(*g));
	u32 n;
	if (!g)
		return 0;
	gpt_open(g);
	n = g->bad ? 0 : g->active;
#ifdef MORPHEUS_DEV
	if (g->bad && gpt_plain(g))
		n = 1;
#endif
	gpt_close(g);
	free(g);
	return n;
}

#ifdef MORPHEUS_DEV
/* fastboot oem morpheus gpt: both table headers, the partitions nearest the end and the scan result.
 * Read only (tester Itsuka 2026-12-19: "flashinfo has a wrong range"). Lines <= 59 letters. */
static void gi_hdr(struct gpt *g, const char *nm, u64 at, int ok, u8 *h, char *msg)
{
	if (dev_rd(g, at, h, 1) || neq(h, "EFI PART", 8)) {
		snprintf(msg, 96, "%s @%llu: no header", nm, (unsigned long long)at);
		fastboot_info(msg);
		return;
	}
	snprintf(msg, 96, "%s @%llu %s alt %llu n %u", nm, (unsigned long long)g64(h + 24), ok ? "ok" : "BAD",
		 (unsigned long long)g64(h + 32), g32(h + 80));
	fastboot_info(msg);
	snprintf(msg, 96, " use %llu..%llu ent @%llu", (unsigned long long)g64(h + 40), (unsigned long long)g64(h + 48),
		 (unsigned long long)g64(h + 72));
	fastboot_info(msg);
}

int gpt_info(char *msg)
{
	struct gpt *g = malloc(sizeof(*g));
	u8 *h = malloc(LBA);
	const char *e;
	char nm[40];
	u32 i, j, k, top[3] = { ~0u, ~0u, ~0u };
	u64 last;
	if (!g || !h) {
		free(g);
		free(h);
		snprintf(msg, 96, "out of memory");
		return 1;
	}
	e = gpt_open(g);
	if (!g->dev || !g->mem) {
		snprintf(msg, 96, "%s", e);
		goto out;
	}
	snprintf(msg, 96, "disk %llu blocks of %u", (unsigned long long)g->nb, LBA);
	fastboot_info(msg);
	gi_hdr(g, "main", 1, g->pri_ok, h, msg);
	gi_hdr(g, "backup", g->nb - 1, g->bak_ok, h, msg);
	if (g->pri_ok && g->bak_ok) {
		snprintf(msg, 96, "copies %s", g->same ? "same" : "DIFFERENT");
		fastboot_info(msg);
	}
	if (g->pri_ok || g->bak_ok) {
		last = g64(g->cur + 48);
		for (i = 0; i < g->n; i++) {          /* the three entries that end last */
			u64 z = ent_lba(g->ent + 128 * i, 1);
			for (k = 0; k < 3; k++)
				if (top[k] == ~0u || z > ent_lba(g->ent + 128 * top[k], 1)) {
					for (j = 2; j > k; j--)       /* the rest moves down one place */
						top[j] = top[j - 1];
					top[k] = i;
					break;
				}
		}
		for (k = 0; k < 3 && top[k] != ~0u; k++) {
			u64 a = ent_lba(g->ent + 128 * top[k], 0), z = ent_lba(g->ent + 128 * top[k], 1);
			ent_name(g->ent + 128 * top[k], nm);
			nm[16] = 0;
			if (z > last)
				snprintf(msg, 96, "%s %llu..%llu PAST +%llu", nm, (unsigned long long)a, (unsigned long long)z,
					 (unsigned long long)(z - last));
			else
				snprintf(msg, 96, "%s %llu..%llu", nm, (unsigned long long)a, (unsigned long long)z);
			fastboot_info(msg);
		}
	}
	snprintf(msg, 96, "check: %s", e ? e : "ok");
	fastboot_info(msg);
	e = 0;
out:
	gpt_close(g);
	free(g);
	free(h);
	return e != 0;
}
#endif

#ifdef MORPHEUS_DEV
/* oem rom repair: flashinfo, the last partition, ends a few blocks past the table's last usable block (tester Itsuka
 * 2026-12-19: 62576634 > 62576631; a PC tool laid out the end with standard GPT numbers, the header kept MediaTek's).
 * Those blocks hold the backup copy's entries, so nothing of flashinfo can be there: its end is set to the last usable
 * block, nothing moves. Only this exact case is touched. 1 = can be / was repaired (msg = what), 0 = nothing to do,
 * -1 = refused (msg = why). Writes only with write = 1: backup copy, read back, main copy, read back (gpt_commit). */
#define FIX_MAX ((1u << 20) / LBA)                    /* blocks past the end (1 MB): more is not this case */
static void fix_step(void *ctx, int step) { (void)ctx; (void)step; }

int gpt_fix_end(struct gpt *g, int write, char *msg)
{
	u64 last, a, z, nz;
	u32 i, k = ~0u, n = 0;
	char nm[40];
	if (!g->dev || !g->mem) {
		snprintf(msg, 96, "can't read the partition table");
		return -1;
	}
	if (!g->pri_ok || !g->bak_ok || !g->same) {
		snprintf(msg, 96, "table copies damaged or different: restart first");
		return -1;
	}
	last = g64(g->cur + 48);
	if (g64(g->cur + 32) != g->nb - 1 || last + 1 + ENT_BLK > g->nb - 1) {
		snprintf(msg, 96, "the table does not fit this disk: not repaired");
		return -1;
	}
	for (i = 0; i < g->n; i++) {
		if (!g64(g->ent + 128 * i) && !g64(g->ent + 128 * i + 8))
			continue;               /* unused entry */
		if (ent_lba(g->ent + 128 * i, 1) > last) {
			k = i;
			n++;
		}
	}
	if (!n) {
		snprintf(msg, 96, "the table end is fine: nothing to repair");
		return 0;
	}
	ent_name(g->ent + 128 * k, nm);
	a = ent_lba(g->ent + 128 * k, 0);
	z = ent_lba(g->ent + 128 * k, 1);
	nm[16] = 0;
	if (n > 1 || !streq(nm, "flashinfo") || a >= last || z - last > FIX_MAX || z >= g->nb - 1) {
		snprintf(msg, 96, "%s ends past the table: not the known case", n > 1 ? "more than one partition" : nm);
		return -1;
	}
	nz = last;
	s64(g->ent + 128 * k + 40, nz);
	if (gpt_scan(g)) {                      /* something else is wrong too: leave it all as it is */
		snprintf(msg, 96, "after the repair: %s", g->bad);
		s64(g->ent + 128 * k + 40, z);
		gpt_scan(g);
		return -1;
	}
	if (!write) {
		snprintf(msg, 96, "flashinfo end %llu -> %llu (-%llu)", (unsigned long long)z, (unsigned long long)nz,
			 (unsigned long long)(z - nz));
		s64(g->ent + 128 * k + 40, z);
		gpt_scan(g);
		return 1;
	}
	if (gpt_commit(g, fix_step, 0, 1)) {
		snprintf(msg, 96, "write failed: restart, then oem morpheus gpt");
		return -1;
	}
	for (i = 0; i < 2; i++)                 /* both copies from the disk again: same entries as written */
		if (!tab_load(g, i ? g->nb - 1 : 1, g->tmp) || neq(g->tmp + LBA, g->cur + LBA, NENT * 128))
			break;
	if (i < 2) {
		snprintf(msg, 96, "read back failed: restart, then oem morpheus gpt");
		return -1;
	}
	snprintf(msg, 96, "flashinfo now ends at %llu", (unsigned long long)nz);
	return 1;
}
#endif
