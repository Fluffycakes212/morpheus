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
#define WIPE_BLK (64u << 20 >> 12)      /* cleared at the start of a big partition */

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
		{ 0, 0, "ANDROID!" }, { 2, 0, "VNDRBOOT" }, { B_SUPER, 1, "gDla" } };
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

/* g->ent / g->n changed in RAM -> check it, write both copies. Nothing is written if the new table is not sound. */
const char *gpt_commit(struct gpt *g, step_fn fn, void *ctx, int step)
{
	if (g->n > NENT)
		return "too many partitions";
	memset(g->ent + g->n * 128, 0, (NENT - g->n) * 128);
	if (gpt_scan(g))
		return g->bad;
	fn(ctx, step);
	if (tab_write(g, 0))
		return "write of the backup table failed";
	fn(ctx, step + 1);
	if (tab_write(g, 1))
		return "write of the main table failed";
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
	if (dev_rd(g, ent_lba(e, 0) + (b == B_SUPER), g->tmp, 1))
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

/* ---------- copy of the table on the SD card ---------- */
#define SAVE_PRI 34                     /* blocks 0..33, then the last 9 (entries + header of the backup copy) */
#define SAVE_BAK 9
const char *gpt_save_sd(struct gpt *g, char *name, char *msg)
{
	u32 n = (SAVE_PRI + SAVE_BAK) * LBA, clb, dir, first, i, k, lba;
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
	if (dir_morpheus(&v, &dir, 1))
		goto out;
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

/* number of the running ROM (the backups note it) */
u32 rom_active(void)
{
	struct gpt *g = malloc(sizeof(*g));
	u32 n;
	if (!g)
		return 0;
	gpt_open(g);
	n = g->bad ? 0 : g->active;
	gpt_close(g);
	free(g);
	return n;
}
