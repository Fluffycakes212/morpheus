/* SD card file manager, Tools > Files (developer build). Browse any folder of the card (long names), pick a file:
 *   .img  -> Flash to... (the user picks ROM + slot, then the partition: nothing is chosen for them), Info + SHA-256, Delete
 *   .zip  -> Info + SHA-256, Delete (installing a ROM zip is round 2)
 *   other -> Info + SHA-256, Delete
 * "Tick several files" in a folder with images: tick them, pick ROM + slot, then a summary where every file gets its
 * partition (same-name partitions are suggested); Flash stays locked until each file has one, no partition twice.
 * Only the ROM's own partitions (+ logo) are offered: lk, preloader, proinfo, seccfg, efuse, sec1 never are.
 * Writing: size checked first (sparse images by their expanded size), then every 2 MB is written and read back.
 * Included by dev.c (one unit with rom.c / storage.c / ui2.c). */

#define FM_MAX 128                      /* entries per folder */
#define FM_ROWS 14                      /* rows on screen */
#define FROW 96
#define FDEPTH 8
#define FCH (2u << 20)                  /* bytes per write + read back */
enum { K_UP, K_DIR, K_IMG, K_ZIP, K_ZIPX, K_OTHER, K_TICK, K_FLASH, K_BACK };

struct fjob { struct fent *f; char part[40], show[24]; u64 room; int done; };
#define FJ_MAX 12
struct fm {
	struct vol v;
	char card[8], freet[16];
	clus_t dir, up[FDEPTH];
	int depth, tmode;
	char path[160];
	u32 plen[FDEPTH];
	struct fent e[FM_MAX];
	u32 n;
	u8 tk[FM_MAX];
	u8 *rb;                         /* FCH: file data */
	u8 *wb, *cb;                    /* FCH each: what goes to the phone, what came back */
	struct fjob job[FJ_MAX];
	u32 nj, rom;
	int slot_b, bf;                 /* bf: opened from Boot from */
	u32 pick;                       /* picking an image for this ROM (fm_open_for) */
	int asked;                      /* the ROM page's flash question was answered: fm_run doesn't ask again */
	struct fent *zout;              /* picking a ROM zip (zip_page): the chosen file goes here */
	u64 total, done;
};

/* the partitions of one ROM, as rom_part() names them (gpt.c keeps the same order) */
static const char *const fm_base[NBASE] = { "boot", "init_boot", "vendor_boot", "dtbo", "vbmeta", "vbmeta_system",
	"vbmeta_vendor", "metadata", "super", "userdata" };
#define FM_SLOTTED 7                    /* fm_base[0..6] have _a / _b */

/* sizes: KB under 1 MB, else the storage screens' MB / GB text */
static void fsz(char *o, u64 b)
{
	if (b < (1u << 20))
		snprintf(o, 16, "%u KB", (u32)((b + 1023) >> 10));
	else
		size_txt(o, b);
}

static int lc(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int ends(const char *s, const char *x)
{
	u32 a = slen(s), b = slen(x), i;
	if (a < b)
		return 0;
	for (i = 0; i < b; i++)
		if (lc(s[a - b + i]) != x[i])
			return 0;
	return 1;
}
static int has(const char *s, const char *x)     /* case-blind */
{
	u32 i, k;
	for (i = 0; s[i]; i++) {
		for (k = 0; x[k] && lc(s[i + k]) == lc(x[k]); k++)
			;
		if (!x[k])
			return 1;
	}
	return 0;
}
static int fm_cmp(const struct fent *a, const struct fent *b)
{
	u32 i;
	int da = !!(a->attr & 0x10), db = !!(b->attr & 0x10);
	if (da != db)
		return db - da;
	for (i = 0; a->name[i] && lc(a->name[i]) == lc(b->name[i]); i++)
		;
	return lc(a->name[i]) - lc(b->name[i]);
}

static void fit(char *o, const char *s, u32 max)
{
	u32 n = slen(s);
	if (n <= max) {
		snprintf(o, max + 1, "%s", s);
		return;
	}
	memcpy(o, s, max - 3);
	memcpy(o + max - 3, "...", 4);
}

static void fm_kinds(struct fm *m)
{
	static const char *const other[] = {
#ifdef TOUCH_PORT
		"X6833B",
#endif
		"X678B", "T1101", "LH7N", "V781" };      /* other phones' zips: grey */
	u32 i, k;
	for (i = 0; i < m->n; i++) {
		struct fent *e = &m->e[i];
		e->kind = (e->attr & 0x10) ? K_DIR : ends(e->name, ".img") ? K_IMG : ends(e->name, ".zip") ? K_ZIP : K_OTHER;
		if (e->kind == K_ZIP)
#ifdef TOUCH_PORT                       /* a port: this device is in the list too (V781 = the POVA 5's firmware number) */
			if (!has(e->name, MODEL_CHIP) && !(!neq(MODEL_CHIP, "LH7N", 4) && has(e->name, "V781")))
#endif
			for (k = 0; k < sizeof(other) / sizeof(other[0]); k++)
				if (has(e->name, other[k]))
					e->kind = K_ZIPX;
	}
}

static int fm_load(struct fm *m)
{
	u32 i, j;
	struct fent t;
	m->n = dir_list(&m->v, m->dir, m->e, FM_MAX);
	for (i = 1; i < m->n; i++)              /* folders first, then by name */
		for (j = i; j > 0 && fm_cmp(&m->e[j - 1], &m->e[j]) > 0; j--) {
			t = m->e[j];
			m->e[j] = m->e[j - 1];
			m->e[j - 1] = t;
		}
	fm_kinds(m);
	memset(m->tk, 0, sizeof(m->tk));
	return 0;
}

/* ---------- drawing ---------- */
static void fm_icon(int x, int y, int kind)
{
	const char *lab = "---";
	int c = C_SOON;
	if (kind == K_DIR) {
		m_fill(x, y + 4, 16, 6, C_WARN);
		m_fill(x, y + 9, 36, 22, C_WARN);
		return;
	}
	if (kind == K_IMG)
		lab = "IMG", c = C_READ;
	else if (kind == K_ZIP)
		lab = "ZIP", c = C_RED;
	else if (kind == K_ZIPX)
		lab = "ZIP";
	m_fill(x - 4, y, 44, 32, c);
	m_text(x - 2 + (40 - slen(lab) * CW) / 2, y + 8, lab, 1, C_WHITE, 0);
}

/* visible rows of the folder screen: ".." + entries (+ tick / flash / back rows) */
struct frow { int kind; struct fent *f; u32 i; };
static u32 fm_rows(struct fm *m, struct frow *r, u32 max)
{
	u32 n = 0, i, imgs = 0, tk = 0;
	r[n++] = (struct frow){ K_UP, 0, 0 };
	for (i = 0; i < m->n && n < max - 2; i++) {
		r[n++] = (struct frow){ m->e[i].kind, &m->e[i], i };
		imgs += m->e[i].kind == K_IMG;
		tk += m->tk[i];
	}
	if (m->tmode) {
		r[n++] = (struct frow){ K_FLASH, 0, tk };
		r[n++] = (struct frow){ K_BACK, 0, 0 };
	} else if (imgs >= 2)
		r[n++] = (struct frow){ K_TICK, 0, 0 };
	return n;
}

static int fm_y0(void) { return 322 + 86; }

static void fm_row(struct fm *m, struct frow *r, int y, int on)
{
	char t[48], sz[16];
	int x = XL + 8, grey = r->kind == K_OTHER || r->kind == K_ZIPX;
	zrow(y - 30, FROW - 4, on, C_BLUE, r->kind == (m->tmode ? K_BACK : K_UP));
	if (r->kind == K_UP) {
		m_text(x, y, m->depth ? "..  (up a folder)" : "..  (back)", 2, on ? C_WHITE : C_LABEL, 0);
		return;
	}
	if (r->kind == K_TICK || r->kind == K_FLASH || r->kind == K_BACK) {
		if (r->kind == K_FLASH)
			snprintf(t, sizeof(t), "Flash %u ticked", r->i);
		m_text(x, y, r->kind == K_TICK ? "Tick several files" : r->kind == K_BACK ? "< Back" : t, 2,
		       on ? C_WHITE : r->kind == K_FLASH && !r->i ? C_SOON : C_ITEM, 0);
		return;
	}
	if (m->tmode) {
		if (r->kind == K_IMG) {
			m_box(x, y - 2, 36, 36, on ? C_WHITE : C_FRAME);
			if (m->tk[r->i])
				m_fill(x + 8, y + 6, 20, 20, on ? C_WHITE : C_OK);
		}
		x += 52;
	}
	fm_icon(x + 4, y - 2, r->kind);
	fit(t, r->f->name, m->tmode ? 30 : 34);
	m_text(x + 60, y, t, 2, on ? C_WHITE : grey ? C_SOON : C_ITEM, 0);
	if (r->kind != K_DIR) {
		fsz(sz, r->f->size);
		rtext(y, sz, on ? C_WHITE : grey ? C_SOON : C_LABEL);
	}
}

static void fm_help(struct fm *m, struct frow *r)
{
	char a[64], sz[16];
	const char *b = 0;
	int y = fm_y0() + FM_ROWS * FROW;
	m_fill(60, y + 10, W - 120, 3, C_FRAME);
	m_fill(60, y + 30, W - 120, 92, C_BG);
	a[0] = 0;
	if (r->f)
		fsz(sz, r->f->size);
	switch (r->kind) {
	case K_UP: snprintf(a, sizeof(a), m->depth ? "Up one folder." : "Back to the menu."); break;
	case K_DIR: snprintf(a, sizeof(a), "Open the folder."); break;
	case K_IMG:
		snprintf(a, sizeof(a), m->tmode ? "POWER ticks or unticks it." : "Disk image, %s. POWER: what to do with it.", sz);
		break;
	case K_ZIP: snprintf(a, sizeof(a), "Zip, %s. Info and Delete.", sz); break;
	case K_ZIPX: snprintf(a, sizeof(a), "Zip for another phone: shown grey."); b = "Info and Delete only."; break;
	case K_OTHER: snprintf(a, sizeof(a), "Not a file Morpheus can flash."); b = "Info and Delete only."; break;
	case K_TICK: snprintf(a, sizeof(a), "Pick several images to flash in one go."); break;
	case K_FLASH: snprintf(a, sizeof(a), "Choose the ROM, then a partition for each file."); break;
	default: snprintf(a, sizeof(a), "Leave ticking. Asks first if files are ticked."); break;
	}
	if (m->tmode && r->kind != K_FLASH)
		b = "Flash ticked lets you set each target.";
	m_text(XL, y + 40, a, 2, C_ITEM, 0);
	if (b)
		m_text(XL, y + 84, b, 2, C_LABEL, 0);
}

struct fml { struct fm *m; struct frow *r; };
static void fm_rowz(void *ctx, int i, int y, int on)           /* for the moving list: y = top of the row's area */
{
	struct fml *l = ctx;
	fm_row(l->m, &l->r[i], y + 30, on);
}

/* leaving a folder or ticking mode drops the ticks: ask first. 1 = go on */
static int fm_drop(struct fm *m)
{
	char t[40];
	const char *l[1] = { t };
	u32 i, n = 0;
	for (i = 0; m->tmode && i < m->n; i++)
		n += m->tk[i];
	if (!n)
		return 1;
	snprintf(t, sizeof(t), n == 1 ? "%u file is ticked." : "%u files are ticked.", n);
	return ui_ask("Clear the ticks?", l, 1, "Clear", 0) == 1;
}

static void fm_screen(struct fm *m, struct frow *r, u32 n, u32 top, u32 sel, struct fml *fl)
{
	int y = ui_top(m->zout ? "ROM ZIP  >  PICK A FILE" : m->pick ? "FLASH AN IMAGE  >  PICK A FILE" : "TOOLS  >  FILES"), i;
	char t[64];
	ui_foot(m->tmode ? "VOL: move   POWER: tick / select" : "VOL: move   POWER: open / select");
	snprintf(t, sizeof(t), "%s:/%s", m->card, m->path);
	if (slen(t) > 30)
		snprintf(t, sizeof(t), "%s:/...%s", m->card, m->path + slen(m->path) - 24);
	m_text(XL, y, t, 2, C_SUB, 0);
	snprintf(t, sizeof(t), "%s free", m->freet);
	rtext(y, t, C_LABEL);
	m_fill(60, y + 46, W - 120, 3, C_FRAME);
	for (i = 0; i < FM_ROWS && top + i < n; i++)
		fm_row(m, &r[top + i], fm_y0() + i * FROW, top + i == sel);
	if (TU()) {
		TU()->scroll = top || top + FM_ROWS < n;
		TU()->sl = (struct scl){ fm_rowz, fl, fm_y0() - 30, FROW, FM_ROWS, (int)n, (int)top, (int)sel };
	}
	if (top)
		m_text(XR - CW * 8, fm_y0() + FM_ROWS * FROW - 34, "^", 2, C_LABEL, 0);
	if (top + FM_ROWS < n)
		m_text(XR - CW * 2, fm_y0() + FM_ROWS * FROW - 34, "v", 2, C_LABEL, 0);
	fm_help(m, &r[sel]);
	m_flush();
}

/* ---------- file facts ---------- */
static const char *fm_type(struct fm *m, struct fent *f, char *o)
{
	const u8 *h = m->rb;
	u32 lba;
	struct fcur fc;
	o[0] = 0;
	if (f->size < 64 || !f->clus)
		return o;
	fc_start(&m->v, &fc, f->clus);
	if (!fc_next(&fc, m->v.f.spc * 512, &lba) || v_rd(&m->v, lba, m->rb, 1))
		return o;
	if (!neq(h, "ANDROID!", 8))
		snprintf(o, 40, "Android boot image v%u", h[40]);
	else if (!neq(h, "VNDRBOOT", 8))
		snprintf(o, 40, "vendor_boot image v%u", h[8]);
	else if (!neq(h, "AVB0", 4))
		snprintf(o, 40, "vbmeta image");
	else if (h[0] == 0x3a && h[1] == 0xff && h[2] == 0x26 && h[3] == 0xed)
		snprintf(o, 40, "sparse image");
	else if (!neq(h, "PK", 2))
		snprintf(o, 40, "zip");
	return o;
}

/* expanded size of a sparse image (0 = not sparse), from its first sector in m->rb */
static u64 fm_sparse_size(struct fm *m, struct fent *f)
{
	u32 lba;
	struct fcur fc;
	const u8 *h = m->rb;
	if (f->size < 28 || !f->clus)
		return 0;
	fc_start(&m->v, &fc, f->clus);
	if (!fc_next(&fc, m->v.f.spc * 512, &lba) || v_rd(&m->v, lba, m->rb, 1))
		return 0;
	if (!(h[0] == 0x3a && h[1] == 0xff && h[2] == 0x26 && h[3] == 0xed))
		return 0;
	return (u64)(h[12] | h[13] << 8 | h[14] << 16 | (u32)h[15] << 24) * (h[16] | h[17] << 8 | h[18] << 16 | (u32)h[19] << 24);
}

static u64 fm_need(struct fm *m, struct fent *f)
{
	u64 s = fm_sparse_size(m, f);
	return s ? s : f->size;
}

/* sequential file reader */
struct frd { struct fm *m; struct fcur fc; u64 left; u32 have, pos; };
static void frd_start(struct frd *r, struct fm *m, struct fent *f)
{
	r->m = m;
	fc_start(&m->v, &r->fc, f->clus);
	r->left = f->size;
	r->have = r->pos = 0;
}
static int frd_get(struct frd *r, u8 *dst, u32 n)
{
	while (n) {
		u32 k;
		if (r->pos == r->have) {
			u32 lba, b;
			if (!r->left)
				return -1;
			b = fc_next(&r->fc, FCH, &lba);
			if (!b || v_rd(&r->m->v, lba, r->m->rb, b / 512))
				return -1;
			r->have = b < r->left ? b : (u32)r->left;
			r->left -= r->have;
			r->pos = 0;
		}
		k = r->have - r->pos < n ? r->have - r->pos : n;
		if (dst) {
			memcpy(dst, r->m->rb + r->pos, k);
			dst += k;
		}
		r->pos += k;
		n -= k;
	}
	return 0;
}

static void fm_hex(char *o, const u8 *p, u32 n)
{
	static const char hx[] = "0123456789abcdef";
	u32 i;
	for (i = 0; i < n; i++) {
		o[2 * i] = hx[p[i] >> 4];
		o[2 * i + 1] = hx[p[i] & 15];
	}
	o[2 * n] = 0;
}

static void fm_bar(int y, const char *l, const char *rt, u64 a, u64 b, int c)
{
	m_fill(60, y - 4, W - 120, 96, C_BG);
	m_text(XL, y, l, 2, C_ITEM, 0);
	m_text(XR - tw(rt), y, rt, 2, C_ITEM, 0);
	m_box(XL, y + 48, W - 2 * XL, 36, C_FRAME);
	m_fill(XL + 6, y + 54, b ? (int)((u64)(W - 2 * XL - 12) * (a > b ? b : a) / b) : 0, 24, c);
}

static void fm_info(struct fm *m, struct fent *f)
{
	struct sha256 h;
	struct frd r;
	u8 sum[32];
	char hx[68], t[64], ty[40], sz[16];
	u64 left = f->size;
	u32 n, last = 0;
	int y = ui_top("TOOLS  >  FILES  >  INFO"), ok = 1;
	ui_foot("Keys are off while reading");
	fit(t, f->name, 40);
	m_text(XL, y, t, 2, C_WHITE, 0);
	fsz(sz, f->size);
	snprintf(t, sizeof(t), "Size  %s  (%llu bytes)", sz, f->size);
	m_text(XL, y + 50, t, 2, C_ITEM, 0);
	fm_type(m, f, ty);
	snprintf(t, sizeof(t), "Type  %s", ty[0] ? ty : "-");
	m_text(XL, y + 94, t, 2, C_ITEM, 0);
	sha256_init(&h);
	frd_start(&r, m, f);
	while (left) {
		n = left < FCH ? (u32)left : FCH;
		if (frd_get(&r, m->wb, n)) {
			ok = 0;
			break;
		}
		sha256_update(&h, m->wb, n);
		left -= n;
		wdt_kick();
		if (cur_ms() - last > 300 || !left) {
			last = cur_ms();
			snprintf(t, sizeof(t), "%u%%", (u32)((f->size - left) * 100 / (f->size ? f->size : 1)));
			fm_bar(y + 160, "SHA-256", t, f->size - left, f->size, C_READ);
			m_flush();
		}
	}
	m_fill(60, y + 150, W - 120, 110, C_BG);
	if (ok) {
		sha256_final(&h, sum);
		fm_hex(hx, sum, 32);
		m_text(XL, y + 160, "SHA-256", 2, C_LABEL, 0);
		memcpy(t, hx, 32);
		t[32] = 0;
		m_text(XL, y + 204, t, 2, C_OK, 0);
		m_text(XL, y + 248, hx + 32, 2, C_OK, 0);
	} else
		m_text(XL, y + 160, "Card read failed.", 2, C_FAIL, 0);
	m_fill(0, FOOT_Y - 8, 700, 40, C_BG);
	foot_help("POWER: back");
	wait_end("< Back");
}

static int fm_delete(struct fm *m, struct fent *f)
{
	char t[40];
	const char *l[2];
	struct dent d;
	fit(t, f->name, 36);
	l[0] = t;
	l[1] = "It cannot be brought back.";
	if (ui_ask("Delete this file?", l, 2, "Delete", 1) != 1)
		return 0;
	d.clus = f->clus;
	d.size = f->size;
	d.dc = f->dc;
	d.idx = f->idx;
	d.attr = f->attr;
	if (dir_del(&m->v, &d) || (f->clus && fat_free_chain(&m->v, f->clus)) || fat_flush(&m->v)) {
		static const char *const e[] = { "The card did not take the change." };
		ui_ask("Delete failed", e, 1, 0, 1);
	}
	return 1;
}

/* ---------- targets ---------- */
struct ftgt { char part[40], show[24]; u64 bytes; };
#define FT_MAX (NBASE + 1)

static u32 fm_targets(struct fm *m, struct gpt *g, struct ftgt *t)
{
	struct rom *r = rom_get(g, m->rom);
	u32 n = 0, b;
	int act = r && r->num == g->active;
	char s = m->slot_b && act ? 'b' : 'a';
	if (!r)
		return 0;
	for (b = 0; b < NBASE; b++) {
		u64 by = 0;
		if (b == B_DATA)
			continue;
		if (rom_part(g, r, b, t[n].part, &by) < 0)
			continue;
		if (b < FM_SLOTTED) {
			snprintf(t[n].show, sizeof(t[n].show), "%s_%s", fm_base[b], s == 'b' ? "b" : "a");
			if (s == 'b') {                 /* the b slot is not renamed by multi-boot */
				snprintf(t[n].part, sizeof(t[n].part), "%s_b", fm_base[b]);
				by = part_size(t[n].part);
			}
		} else
			snprintf(t[n].show, sizeof(t[n].show), "%s", fm_base[b]);
		t[n].bytes = by;
		if (by)
			n++;
	}
	if (act) {
		snprintf(t[n].part, sizeof(t[n].part), "logo_%s", s == 'b' ? "b" : "a");
		snprintf(t[n].show, sizeof(t[n].show), "%s", t[n].part);
		t[n].bytes = part_size(t[n].part);
		if (t[n].bytes)
			n++;
	}
	return n;
}

/* "boot.img", "boot_a.img" -> suggests boot_<slot> */
static int fm_same(const char *file, const char *show)
{
	u32 n = slen(file) - 4, k = slen(show);
	if (n > 2 && file[n - 2] == '_' && (file[n - 1] == 'a' || file[n - 1] == 'b'))
		n -= 2;
	if (k > 2 && show[k - 2] == '_')
		k -= 2;
	return n == k && !neq(file, show, n);
}

/* step 1: ROM + slot; returns 0 back */
static int fm_pick_rom(struct fm *m, struct gpt *g, const char *crumb)
{
	char nm[24], d[32], t[48];
	u32 n = g->nrom, i, sel = 0, rows;
	int y0, k;
	for (i = 0; i < n; i++)
		if (g->rom[i].num == g->active)
			sel = i;
	m->slot_b = 0;
	rows = n + 2;                           /* ROMs, Slot line, Back */
	for (;;) {
		int y = ui_top(crumb), act;
		ui_foot("VOL: move   POWER: select");
		m_text(XL, y, m->nj > 1 ? "STEP 1:  WHICH ROM AND SLOT" : "STEP 1 OF 2:  WHICH ROM AND SLOT", 2, C_LABEL, 0);
		m_fill(60, y + 46, W - 120, 3, C_FRAME);
		y0 = y + 86;
		for (;;) {
			struct rom *r;
			for (i = 0; i < n; i++) {
				int on = i == sel, yy = y0 + i * ROW3, grey;
				r = &g->rom[i];
				grey = r->state == R_BAD;
				rom_name(nm, r->num);
				if (r->num == g->active)
					snprintf(d, sizeof(d), "running, slot %s", slot_suffix() + 1);
				else
					snprintf(d, sizeof(d), r->state == R_EMPTY ? "empty" : grey ? "incomplete" : "slot a");
				zrow(yy - 22, 92, on, C_BLUE, 0);
				m_text(XL + 8, yy, nm, 3, on ? C_WHITE : grey ? C_SOON : C_ITEM, 0);
				m_text(XR - tw(d), yy + 12, d, 2, on ? C_WHITE : C_LABEL, 0);
			}
			k = y0 + n * ROW3;
			m_fill(60, k, W - 120, 3, C_FRAME);
			act = 1;
			{
				int yy = k + 46, on = sel == n;
				zrow(yy - 30, 92, on, C_BLUE, 0);
				m_text(XL, yy, "Slot", 2, on ? C_WHITE : C_LABEL, 0);
				for (i = 0; i < 2; i++) {
					int x = 360 + i * 200, s = (int)i == m->slot_b;
					m_box(x, yy - 10, 140, 52, s ? C_WHITE : C_FRAME);
					m_fill(x + 4, yy - 6, 132, 44, s ? C_FRAME : on ? C_BLUE : C_BG);
					m_text(x + (140 - CW * 2) / 2, yy, i ? "b" : "a", 2, s ? C_WHITE : C_LABEL, 0);
				}
				yy += 96;
				zrow(yy - 30, 92, sel == n + 1, C_BLUE, 1);
				m_text(XL, yy, "< Back", 2, sel == n + 1 ? C_WHITE : C_ITEM, 0);
				k = yy + 74;
			}
			m_fill(60, k, W - 120, 3, C_FRAME);
			m_fill(60, k + 20, W - 120, 100, C_BG);
			if (sel < n && g->rom[sel].num == g->active)
				snprintf(t, sizeof(t), "The running ROM: a confirm comes first.");
			else if (sel < n)
				snprintf(t, sizeof(t), "This ROM has slot a only.");
			else if (sel == n)
				snprintf(t, sizeof(t), "POWER switches a / b (running ROM).");
			else
				snprintf(t, sizeof(t), "Back to the file.");
			m_text(XL, k + 40, t, 2, C_ITEM, 0);
			m_flush();
			(void)act;
			k = get_key();
			if (k != 2) {
				sel = (sel + (k ? 1 : rows - 1)) % rows;
				continue;
			}
			if (sel == n + 1)
				return 0;
			if (sel == n) {
				m->slot_b = !m->slot_b;
				continue;
			}
			if (g->rom[sel].state == R_BAD)
				continue;
			m->rom = g->rom[sel].num;
			if (m->rom != g->active)
				m->slot_b = 0;
			return 1;
		}
	}
}

/* step 2: partition for one file; returns 0 back */
static int fm_pick_part(struct fm *m, struct gpt *g, struct fjob *j, const char *crumb)
{
	struct ftgt t[FT_MAX];
	u32 nt = fm_targets(m, g, t), i, n = 0, sel = 0, hid = 0;
	u8 ok[FT_MAX];
	u64 need = fm_need(m, j->f);
	char nm[24], l[80], sz[16], hidden[64];
	int k;
	rom_name(nm, m->rom);
	hidden[0] = 0;
	for (i = 0; i < nt; i++) {
		ok[i] = t[i].bytes >= need;
		if (ok[i]) {
			if (fm_same(j->f->name, t[i].show))
				sel = n;
			n++;
		} else if (hid++ < 3)
			snprintf(hidden + slen(hidden), sizeof(hidden) - slen(hidden), "%s%s", hid > 1 ? ", " : "", t[i].show);
	}
	for (;;) {
		int y = ui_top(crumb), yy;
		u32 r = 0;
		ui_foot("VOL: move   POWER: choose");
		snprintf(l, sizeof(l), "%sWHICH PARTITION  (%s, slot %s)", m->nj > 1 ? "" : tr("STEP 2:  "), nm, m->slot_b ? "b" : "a");
		m_text(XL, y, l, 2, C_LABEL, 0);
		m_fill(60, y + 46, W - 120, 3, C_FRAME);
		yy = y + 86;
		for (i = 0; i < nt; i++) {
			int on;
			if (!ok[i])
				continue;
			on = r == sel;
			zrow(yy - 30, FROW - 4, on, C_BLUE, 0);
			m_text(XL + 8, yy, t[i].show, 2, on ? C_WHITE : C_ITEM, 0);
			fsz(sz, t[i].bytes);
			m_text(500, yy, sz, 2, on ? C_WHITE : C_LABEL, 0);
			if (fm_same(j->f->name, t[i].show))
				m_text(680, yy, "same name", 2, on ? C_WHITE : C_BATT, 0);
			yy += FROW;
			r++;
		}
		zrow(yy - 30, FROW - 4, sel == n, C_BLUE, 1);
		m_text(XL + 8, yy, "< Back", 2, sel == n ? C_WHITE : C_ITEM, 0);
		yy += FROW - 20;
		m_fill(60, yy, W - 120, 3, C_FRAME);
		fsz(sz, need);
		snprintf(l, sizeof(l), "%s needs %s: only partitions it fits in.", j->f->name, sz);
		if (slen(l) > 52)
			snprintf(l, sizeof(l), "The file needs %s: only partitions it fits in.", sz);
		m_text(XL, yy + 30, l, 2, C_ITEM, 0);
		m_text(XL, yy + 74, "Never listed: lk, preloader, proinfo, seccfg, efuse.", 2, C_LABEL, 0);
		if (hid) {
			snprintf(l, sizeof(l), "Too small: %s%s", hidden, hid > 3 ? " ..." : "");
			m_text(XL, yy + 118, l, 2, C_LABEL, 0);
		}
		m_flush();
		k = get_key();
		if (k != 2) {
			sel = (sel + (k ? 1 : n)) % (n + 1);
			continue;
		}
		if (sel == n)
			return 0;
		for (i = 0, r = 0; i < nt; i++)
			if (ok[i] && r++ == sel) {
				snprintf(j->part, sizeof(j->part), "%s", t[i].part);
				snprintf(j->show, sizeof(j->show), "%s", t[i].show);
				j->room = t[i].bytes;
				return 1;
			}
		return 0;
	}
}

/* ---------- writing ---------- */
static void fm_prog(struct fm *m, u32 cur, u64 pdone, u64 ptot, const char *err)
{
	int y = ui_top(m->bf ? "BOOT FROM  >  FLASHING" : "TOOLS  >  FILES  >  FLASHING"), i;
	char a[64], b[40], c[16], d[16];
	if (!err && cur < m->nj)
		shot_busy();
	ui_foot(err || cur >= m->nj ? "POWER: back" : "Keys are off while writing");
	for (i = 0; i < (int)m->nj; i++) {
		struct fjob *j = &m->job[i];
		int tag = j->done ? 0 : i == (int)cur ? (err ? 2 : 4) : 3;
		static const char *const tg[] = { "[ OK ]", "", "[FAIL]", "[INFO]", "[ .. ]" };
		static const int tc[] = { C_OK, 0, C_FAIL, C_INFO, C_WHITE };
		fit(b, j->f->name, 20);
		snprintf(a, sizeof(a), "%s -> %s", b, j->show);
		m_text(XL, y, tg[tag], 2, tc[tag], 0);
		m_text(XL + 120, y, a, 2, C_ITEM, 0);
		y += 40;
		m_text(XL + 120, y, j->done ? "read back OK" : tag == 2 ? err : tag == 4 ? "writing" : "waiting", 2,
		       tag == 2 ? C_FAIL : C_LABEL, 0);
		y += 56;
	}
	m_fill(60, y, W - 120, 3, C_FRAME);
	y += 40;
	if (cur < m->nj && !err) {
		fsz(c, pdone);
		fsz(d, ptot);
		snprintf(a, sizeof(a), "%u%%   %s / %s", (u32)(ptot ? pdone * 100 / ptot : 0), c, d);
		fm_bar(y, m->job[cur].show, a, pdone, ptot, C_READ);
	}
	y += 120;
	fsz(c, m->done);
	fsz(d, m->total);
	snprintf(a, sizeof(a), "%u of %u   %s / %s", cur < m->nj ? cur : m->nj, m->nj, c, d);
	fm_bar(y, "All files", a, m->done, m->total, C_BATT);
	y += 120;
	if (err)
		m_text(XL, y, "Stopped. Files before it are written.", 2, C_WARN, 0);
	else if (cur >= m->nj)
		m_text(XL, y, "Done: every file written and read back.", 2, C_OK, 0);
	else {
		m_text(XL, y, "Do not turn the phone off.", 2, C_WARN, 0);
		m_text(XL, y + 44, "Each file: check size, write, read back.", 2, C_LABEL, 0);
	}
	m_flush();
}

/* write n bytes of m->wb at off, read back, compare */
static const char *fm_put(void *dev, struct fm *m, u64 off, u32 n)
{
	if (bio_write(dev, m->wb, off, n) != (long)n)
		return "write failed";
	if (bio_read(dev, m->cb, off, n) != (long)n)
		return "read back failed";
	if (neq(m->wb, m->cb, n))
		return "READ BACK DIFFERS";
	return 0;
}

static u32 g32le(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

static const char *fm_write(struct fm *m, u32 cur)
{
	struct fjob *j = &m->job[cur];
	struct frd r;
	void *dev;
	const char *e = 0;
	u64 off = 0, ptot = fm_need(m, j->f), pdone = 0;
	u32 last = 0, n;
	u8 h[28];
	if (ptot > j->room)
		return "does not fit";
	dev = bio_open_by_label(j->part);
	if (!dev)
		return "partition not found";
	if (*(u64 *)((u8 *)dev + 0x20) < ptot) {
		bio_close(dev);
		return "does not fit";
	}
	frd_start(&r, m, j->f);
#define PROG(x) do { pdone += (x); m->done += (x); wdt_kick(); \
		if (cur_ms() - last > 250) { last = cur_ms(); fm_prog(m, cur, pdone, ptot, 0); } } while (0)
	if (!fm_sparse_size(m, j->f)) {
		u64 left = j->f->size;
		while (left && !e) {
			n = left < FCH ? (u32)left : FCH;
			if (frd_get(&r, m->wb, n))
				e = "card read failed";
			else
				e = fm_put(dev, m, off, n);
			off += n;
			left -= n;
			PROG(n);
		}
	} else {                                /* Android sparse image: raw / fill / don't care / crc chunks */
		u32 hs, cs, bs, nc, i;
		if (frd_get(&r, h, 28))
			e = "card read failed";
		hs = h[8] | h[9] << 8;
		cs = h[10] | h[11] << 8;
		bs = g32le(h + 12);
		nc = g32le(h + 20);
		if (!e && (hs < 28 || cs < 12 || !bs || bs % 4 || bs > FCH || frd_get(&r, 0, hs - 28)))
			e = "bad sparse header";
		for (i = 0; i < nc && !e; i++) {
			u32 t, blocks;
			u64 bytes;
			if (frd_get(&r, h, 12) || frd_get(&r, 0, cs - 12)) {
				e = "card read failed";
				break;
			}
			t = h[0] | h[1] << 8;
			blocks = g32le(h + 4);
			bytes = (u64)blocks * bs;
			if (off + bytes > ptot) {
				e = "bad sparse chunk";
				break;
			}
			if (t == 0xcac1) {              /* raw */
				while (bytes && !e) {
					n = bytes < FCH ? (u32)bytes : FCH;
					e = frd_get(&r, m->wb, n) ? "card read failed" : fm_put(dev, m, off, n);
					off += n;
					bytes -= n;
					PROG(n);
				}
			} else if (t == 0xcac2) {       /* fill: one 32-bit value */
				u32 v, q;
				if (frd_get(&r, (u8 *)&v, 4)) {
					e = "card read failed";
					break;
				}
				for (q = 0; q < FCH / 4; q++)
					((u32 *)m->wb)[q] = v;
				while (bytes && !e) {
					n = bytes < FCH ? (u32)bytes : FCH;
					e = fm_put(dev, m, off, n);
					off += n;
					bytes -= n;
					PROG(n);
				}
			} else if (t == 0xcac3) {       /* don't care: skipped */
				off += bytes;
				PROG(bytes);
			} else if (t == 0xcac4) {
				if (frd_get(&r, 0, 4))
					e = "card read failed";
			} else
				e = "bad sparse chunk";
		}
	}
#undef PROG
	bio_close(dev);
	return e;
}

static int fm_low_batt(void)
{
	return !batt_go("this ROM may not start.", 0);
}

static void fm_run(struct fm *m, struct gpt *g)
{
	char nm[24], a[64], b[40], sz[16];
	const char *l[3], *e = 0;
	u32 i;
	rom_name(nm, m->rom);
	m->total = m->done = 0;
	for (i = 0; i < m->nj; i++) {
		m->total += fm_need(m, m->job[i].f);
		m->job[i].done = 0;
	}
	fsz(sz, m->total);
	snprintf(a, sizeof(a), "Into %s, slot %s. %s.", nm, m->slot_b ? "b" : "a", sz);
	l[0] = a;
	l[1] = m->rom == g->active ? "This is the running ROM." : "Old contents are overwritten.";
	l[2] = "Old contents are overwritten.";
	snprintf(b, sizeof(b), m->nj > 1 ? "Flash %u files?" : "Flash this file?", m->nj);
	if (!m->asked && ui_ask(b, l, m->rom == g->active ? 3 : 2, "Yes", 1) != 1)
		return;
	if (fm_low_batt())
		return;
	for (i = 0; i < m->nj && !e; i++) {
		fm_prog(m, i, 0, fm_need(m, m->job[i].f), 0);
		e = fm_write(m, i);
		if (!e)
			m->job[i].done = 1;
	}
	if (e)
		i--;
	fm_prog(m, e ? i : m->nj, 0, 0, e);
	wait_end("< Back");
}

/* several files: summary with a partition per file */
static void fm_summary(struct fm *m, struct gpt *g)
{
	struct ftgt t[FT_MAX];
	u32 nt, i, k, sel = 0, open, rows, pt = m->nj > 8 ? 72 : FROW;
	char nm[24], a[80], sz[16], cr[48];
	u64 tot = 0;
	snprintf(cr, sizeof(cr), "TOOLS  >  FILES  >  FLASH %u FILES", m->nj);
	if (!fm_pick_rom(m, g, cr))
		return;
	nt = fm_targets(m, g, t);
	for (i = 0; i < m->nj; i++) {           /* suggest the same-name partition when it fits */
		struct fjob *j = &m->job[i];
		u64 need = fm_need(m, j->f);
		j->part[0] = j->show[0] = 0;
		tot += need;
		for (k = 0; k < nt; k++)
			if (fm_same(j->f->name, t[k].show) && t[k].bytes >= need) {
				snprintf(j->part, sizeof(j->part), "%s", t[k].part);
				snprintf(j->show, sizeof(j->show), "%s", t[k].show);
				j->room = t[k].bytes;
			}
	}
	rom_name(nm, m->rom);
	rows = m->nj + 2;
	for (;;) {
		int y = ui_top(cr), yy, dup = 0;
		ui_foot("VOL: move   POWER: select");
		m_text(XL, y, "FILE", 2, C_LABEL, 0);
		m_text(480, y, "ROM", 2, C_LABEL, 0);
		m_text(700, y, "PARTITION", 2, C_LABEL, 0);
		m_fill(60, y + 46, W - 120, 3, C_FRAME);
		yy = y + 86;
		open = 0;
		for (i = 0; i < m->nj; i++) {
			struct fjob *j = &m->job[i];
			int on = i == sel, d = 0;
			for (k = 0; k < i; k++)
				d |= j->part[0] && streq(j->part, m->job[k].part);
			dup |= d;
			open += !j->part[0];
			zrow(yy - (int)(pt - 4 - 32) / 2, (int)pt - 4, on, C_BLUE, 0);
			fit(a, j->f->name, 24);
			m_text(XL + 8, yy, a, 2, on ? C_WHITE : C_ITEM, 0);
			fit(a, nm, 13);
			m_text(480, yy, a, 2, on ? C_WHITE : C_ITEM, 0);
			m_text(700, yy, j->part[0] ? j->show : "choose", 2, on ? C_WHITE : !j->part[0] || d ? C_WARN : C_ITEM, 0);
			yy += (int)pt;
		}
		fsz(sz, tot);
		if (dup)
			snprintf(a, sizeof(a), "Total %s.  Two files go to one partition.", sz);
		else if (open)
			snprintf(a, sizeof(a), "Total %s.  %u file%s still need%s a partition.", sz, open, plural(open), CR() && CR()->lang ? "" : open > 1 ? "" : "s");
		else
			snprintf(a, sizeof(a), "Total %s.  Every file has a partition.", sz);
		m_text(XL, yy + 10, a, 2, open || dup ? C_WARN : C_BATT, 0);
		yy += 70;
		m_fill(60, yy, W - 120, 3, C_FRAME);
		yy += 40;
		for (i = 0; i < 2; i++) {
			int on = sel == m->nj + i, grey = !i && (open || dup);
			zrow(yy - 22, 92, on, C_BLUE, i);
			m_text(XL + 8, yy, i ? "< Back" : "Flash", 3, on ? C_WHITE : grey ? C_SOON : C_ITEM, 0);
			yy += ROW3;
		}
		m_fill(60, yy + 10, W - 120, 3, C_FRAME);
		m_text(XL, yy + 40, "POWER on a row: change its partition.", 2, C_ITEM, 0);
		m_text(XL, yy + 84, "Flash stays locked until every file has one.", 2, C_LABEL, 0);
		m_flush();
		k = get_key();
		if (k != 2) {
			sel = (sel + (k ? 1 : rows - 1)) % rows;
			continue;
		}
		if (sel == m->nj + 1)
			return;
		if (sel == m->nj) {
			if (open || dup)
				continue;
			fm_run(m, g);
			return;
		}
		fm_pick_part(m, g, &m->job[sel], cr);
	}
}

static void fm_flash_one(struct fm *m, struct fent *f)
{
	struct gpt *g = malloc(sizeof(*g));
	char cr[48], t[24];
	if (!g)
		return;
	if (gpt_open(g)) {
		gpt_msg("Cannot flash", g);
		goto out;
	}
	m->nj = 1;
	m->job[0].f = f;
	fit(t, f->name, 18);
	snprintf(cr, sizeof(cr), "FILES  >  %s  >  FLASH TO", t);
	while (fm_pick_rom(m, g, cr))
		if (fm_pick_part(m, g, &m->job[0], cr)) {
			fm_run(m, g);
			break;
		}
out:
	gpt_close(g);
	free(g);
}

static void fm_flash_ticked(struct fm *m)
{
	struct gpt *g;
	u32 i;
	m->nj = 0;
	m->job[0].done = 0;
	for (i = 0; i < m->n && m->nj < FJ_MAX; i++)
		if (m->tk[i])
			m->job[m->nj++].f = &m->e[i];
	if (!m->nj)
		return;
	g = malloc(sizeof(*g));
	if (!g)
		return;
	if (gpt_open(g))
		gpt_msg("Cannot flash", g);
	else
		fm_summary(m, g);
	gpt_close(g);
	free(g);
}

/* the menu of one file */
static int img_open(struct fm *m, struct fent *f);       /* bootfrom.c */
static int img_is(struct fm *m, struct fent *f);
static int fm_file(struct fm *m, struct fent *f)        /* 1 = the folder changed, >= 0x100 = start the phone */
{
	struct ent img[] = {
		{ "Boot from it...", "Boot once from memory, or flash it for this ROM.", 1, 4 },
		{ "Flash to...", "Pick a ROM, slot and partition, then confirm.", 1, 1 },
		{ "Info + SHA-256", "Size, type and checksum of the file.", 1, 2 },
		{ "Delete", "Removes the file from the card.", 0, 3 },
		{ "< Back", "Back to the folder.", 0, 0 },
	};
	int skip = f->kind != K_IMG ? 2 : !img_is(m, f), n = 5 - skip, sel = 0, k;
	struct ent *e = img + skip;
	char t[48], ty[40], sz[16];
	struct lst l = { 0, e, n, 0, 0 };
	nav_set(1);
	for (;;) {
		int y = ui_top("TOOLS  >  FILES"), sc;
		ui_foot("VOL: move   POWER: select");
		fm_icon(XL + 4, y + 6, f->kind);
		fit(t, f->name, 34);
		sc = slen(t) <= 22 ? 3 : 2;
		m_text(XL + 64, y + (sc == 3 ? 4 : 10), t, sc, C_WHITE, 0);
		y += 70;
		fsz(sz, f->size);
		fm_type(m, f, ty);
		snprintf(t, sizeof(t), ty[0] ? "%s  (%s)" : "%s", sz, ty);
		m_text(XL, y, "Size", 2, C_LABEL, 0);
		m_text(300, y, t, 2, C_ITEM, 0);
		m_text(XL, y + 44, "Folder", 2, C_LABEL, 0);
		snprintf(t, sizeof(t), "%s:/%s", m->card, m->path);
		fit(ty, t, 36);
		m_text(300, y + 44, ty, 2, C_ITEM, 0);
		m_fill(60, y + 100, W - 120, 3, C_FRAME);
		l.y0 = y + 140;
		ui_list_draw(&l, sel);
		m_flush();
		for (;;) {
			k = get_key();
			if (k != 2) {
				ui_move(&l, &sel, k);
				continue;
			}
			break;
		}
		switch (e[sel].id) {
		case 0: return 0;
		case 1: fm_flash_one(m, f); break;
		case 2: fm_info(m, f); break;
		case 4:
			k = img_open(m, f);
			if (k)
				return k;
			break;
		case 3:
			if (fm_delete(m, f))
				return 1;               /* the folder changed */
			break;
		}
	}
}

/* the card: buffers, power, file system. Every fm_start() needs an fm_stop(), also after an error */
static const char *fm_start(struct fm *m)
{
	char msg[96];
	u32 mb;
	memset(m, 0, sizeof(*m));
	m->rb = malloc(FCH * 3);
	if (!m->rb)
		return "Out of memory.";
	m->wb = m->rb + FCH;
	m->cb = m->wb + FCH;
	if (!sd_present())
		return "No SD card in the phone.";
	if (sd_start(&mb, msg))
		return "The card does not answer.";
	if (vol_open(&m->v, m->rb))
		return "The card is not FAT32 or exFAT.";
	if (card_name(m->card))
		memcpy(m->card, "SD", 3);
	return 0;
}

static void fm_stop(struct fm *m)
{
	if (m->v.dev)
		vol_close(&m->v);
	m->v.dev = 0;
	sd_hw_off();
	if (m->rb)
		free(m->rb);
	m->rb = 0;
}

static void fm_flash_rom(struct fm *m, struct fent *f, u32 num);        /* roms.c */
/* num: picking an image to flash into that ROM (ROMs > ROM > Flash an image), else the file manager */
static int fm_open_any(u8 *st, u32 num, struct fent *zout);
static int fm_open_for(u8 *st, u32 num) { return fm_open_any(st, num, 0); }
static int fm_open_any(u8 *st, u32 num, struct fent *zout)     /* 0, or 0x100 | boot mode; zout: 1 = a zip was picked */
{
	struct fm *m = malloc(sizeof(*m));
	struct frow *r = malloc(sizeof(*r) * (FM_MAX + 4));
	const char *err;
	u32 n, sel = 0, top = 0;
	int k, act = 0, up = 0;
	struct fml fl = { m, r };
	(void)st;
	if (!m || !r)
		goto out;
	ui_top(zout ? "ROM ZIP  >  PICK A FILE" : num ? "FLASH AN IMAGE  >  PICK A FILE" : "TOOLS  >  FILES");
	ui_foot("");
	m_text(XL, 322, "Reading the SD card ...", 2, C_LABEL, 0);
	m_flush();
	err = fm_start(m);
	up = 1;
	if (err) {
		ui_msg("Files", err, 0, 0);
		goto out;
	}
	{
		u32 fr = fat_count(&m->v.f, m->v.dev, m->rb, FCH);
		if (fr == 0xffffffffu)
			snprintf(m->freet, sizeof(m->freet), "?");
		else
			size_txt(m->freet, (u64)fr * m->v.f.spc * 512);
	}
	m->pick = num;
	m->zout = zout;
	m->dir = m->v.f.root;
	fm_load(m);
	for (;;) {
		n = fm_rows(m, r, FM_MAX + 4);
		if (sel >= n)
			sel = n - 1;
		if (sel < top)
			top = sel;
		if (sel >= top + FM_ROWS)
			top = sel - FM_ROWS + 1;
		fm_screen(m, r, n, top, sel, &fl);
		for (;;) {                              /* moves inside the window: two rows + help only */
			u32 old = sel;
			k = get_key();
			if (k == TK_BACK) {             /* back swipe: ".." or, while ticking, the Back row */
				sel = m->tmode ? n - 1 : 0;
				k = 2;
			}
			if (k == 2)
				break;
			if (k == TK_SCROLL) {           /* keep the bar on a row that is in view */
				top = (u32)TU()->sl.top;
				if (sel < top)
					sel = top;
				if (sel >= top + FM_ROWS)
					sel = top + FM_ROWS - 1;
				break;
			}
			sel = (sel + (k ? 1 : n - 1)) % n;
			if (sel < top || sel >= top + FM_ROWS)
				break;
			fm_row(m, &r[old], fm_y0() + (int)(old - top) * FROW, 0);
			fm_row(m, &r[sel], fm_y0() + (int)(sel - top) * FROW, 1);
			fm_help(m, &r[sel]);
			if (TU())
				TU()->sl.sel = (int)sel;
			m_flush();
		}
		if (k != 2)
			continue;
		switch (r[sel].kind) {
		case K_UP:
			if (!fm_drop(m))
				break;
			if (!m->depth)
				goto out;
			nav_set(-1);
			m->depth--;
			m->dir = m->up[m->depth];
			m->path[m->plen[m->depth]] = 0;
			m->tmode = 0;
			fm_load(m);
			sel = top = 0;
			break;
		case K_DIR:
			if (m->depth >= FDEPTH || slen(m->path) + slen(r[sel].f->name) + 2 >= sizeof(m->path))
				break;
			if (!fm_drop(m))
				break;
			nav_set(1);
			m->up[m->depth] = m->dir;
			m->plen[m->depth++] = slen(m->path);
			snprintf(m->path + slen(m->path), sizeof(m->path) - slen(m->path), "%s/", r[sel].f->name);
			m->dir = r[sel].f->clus ? r[sel].f->clus : m->v.f.root;
			m->tmode = 0;
			fm_load(m);
			sel = top = 0;
			break;
		case K_TICK:
			m->tmode = 1;
			memset(m->tk, 0, sizeof(m->tk));
			sel = 1;
			top = 0;
			break;
		case K_BACK:
			if (!fm_drop(m))
				break;
			m->tmode = 0;
			memset(m->tk, 0, sizeof(m->tk));
			break;
		case K_FLASH:
			if (r[sel].i) {
				fm_flash_ticked(m);
				if (!m->nj || !m->job[0].done)
					break;          /* nothing written: the ticks stay */
				m->tmode = 0;
				memset(m->tk, 0, sizeof(m->tk));
			}
			break;
		default:
			if (m->tmode) {
				if (r[sel].kind == K_IMG)
					m->tk[r[sel].i] ^= 1;
				break;
			}
			if (m->zout) {                  /* the caller checks the file */
				*m->zout = *r[sel].f;
				act = 1;
				goto out;
			}
			if (num) {
				if (r[sel].kind == K_IMG) {
					fm_flash_rom(m, r[sel].f, num);
					if (m->nj && m->job[0].done)
						goto out;
				} else
					ui_msg("Not an image", "Pick a .img file to flash.", 0, 0);
				break;
			}
			k = fm_file(m, r[sel].f);
			if (k >= 0x100) {
				act = k;
				goto out;
			}
			nav_set(-1);
			if (k) {
				fm_load(m);
				if (sel >= m->n + 1)
					sel = m->n;
			}
			break;
		}
	}
out:
	if (up)
		fm_stop(m);
	if (m)
		free(m);
	if (r)
		free(r);
	return act;
}

static int fm_open(u8 *st) { return fm_open_for(st, 0); }
