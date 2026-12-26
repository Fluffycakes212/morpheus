/* Boot from (developer build): one list with the ROMs, slot b of the ROM in use, recovery and the images in
 * MORPHEUS/BOOT. An image opens "Boot once | Flash":
 *   Boot once  the image goes to RAM and takes the way of `fastboot boot` / `oem vendor_boot` (build/add_fastboot_boot.py,
 *              add_vendorboot.py: their hooks in lk's loader use it instead of the flashed one). Nothing is written.
 *   Flash      fm.c's writer: boot / vendor_boot of the ROM in use, this slot; asks, writes, reads back.
 * Slot rule: with extra ROMs slot b is only for one boot, and starting on it shows a choice first;
 * without extra ROMs slot b can also be used for good. Only misc is written, never lk's set_active_slot.
 * Screens return 0 (stay in the menu) or 0x100 | lk boot mode. Included by dev.c after fm.c. */

#define LKG(a) (*(volatile u32 *)(0xffff000050f00000UL + (a)))
#define LKG64(a) (*(volatile u64 *)(0xffff000050f00000UL + (a)))
#define RB_BUF 0x4000000u                       /* lk's download buffer size: the hooks look for the trailer at its end */
#define RB_PEND 0x7B00B007u                     /* fastboot boot: "an image waits in the download buffer" */
#define RB_VB 0x3142564850524f4dUL              /* "MORPHVB1" */
#define ACT_NORMAL 0x100
#define ACT_RECOVERY 0x102

/* ---------- images ---------- */
enum { IM_NONE, IM_BOOT, IM_VB, IM_BAD };
struct img { int kind; u32 ver, os, need; const char *why; };
static u32 al(u32 n, u32 pg) { return (n + pg - 1) & ~(pg - 1); }

static int img_look(struct fm *m, struct fent *f, struct img *o)
{
	struct frd r;
	const u8 *h = m->wb;
	u64 n;
	memset(o, 0, sizeof(*o));
	if ((f->attr & 0x10) || f->size < 0x1000 || !f->clus)
		return IM_NONE;
	frd_start(&r, m, f);
	if (frd_get(&r, m->wb, 0x1000))
		return IM_NONE;
	if (!neq(h, "ANDROID!", 8)) {
		o->ver = g32le(h + 40);
		if (o->ver < 3 || o->ver > 4) {
			o->why = "old image layout (v0-v2)";
			return o->kind = IM_BAD;
		}
		o->os = g32le(h + 16);
		n = 0x1000 + (u64)al(g32le(h + 8), 0x1000) + al(g32le(h + 12), 0x1000) + (o->ver == 4 ? al(g32le(h + 1580), 0x1000) : 0);
		o->kind = IM_BOOT;
	} else if (!neq(h, "VNDRBOOT", 8)) {
		u32 pg = g32le(h + 12);
		o->ver = g32le(h + 8);
		if (o->ver < 3 || o->ver > 4 || pg < 0x800 || pg > 0x10000 || (pg & (pg - 1))) {
			o->why = "unknown vendor_boot layout";
			return o->kind = IM_BAD;
		}
		n = (u64)al(g32le(h + 0x830), pg) + al(g32le(h + 0x18), pg) + al(g32le(h + 0x834), pg);
		if (o->ver == 4)
			n += (u64)al(g32le(h + 0x840), pg) + al(g32le(h + 0x84c), pg);
		o->kind = IM_VB;
	} else
		return IM_NONE;
	if (n > RB_BUF)
		o->why = "bigger than 64 MB", o->kind = IM_BAD;
	else if (n > f->size)
		o->why = "the file is cut short", o->kind = IM_BAD;
	o->need = (u32)n;
	return o->kind;
}

/* put the image where lk's loader hooks look for it; y: progress bar */
static const char *ram_load(struct fm *m, struct fent *f, struct img *im, int y)
{
	u8 *base = malloc(RB_BUF), *to = base;
	struct frd r;
	u32 done = 0, n, last = 0;
	char t[40], a[16], b[16];
	if (im->kind == IM_VB && base)
		to = malloc(im->need + 8);              /* lk frees the vendor_boot buffer itself: its own block */
	if (!base || !to) {
		if (base)
			free(base);
		return "not enough memory";
	}
	fsz(b, im->need);
	frd_start(&r, m, f);
	while (done < im->need) {
		n = im->need - done < FCH ? im->need - done : FCH;
		if (frd_get(&r, to + done, n)) {
			if (to != base)
				free(to);
			free(base);
			return "card read failed";
		}
		done += n;
		wdt_kick();
		if (cur_ms() - last > 200 || done == im->need) {
			last = cur_ms();
			fsz(a, done);
			snprintf(t, sizeof(t), "%s / %s", a, b);
			fm_bar(y, "Loading into memory", t, done, im->need, C_READ);
			m_flush();
		}
	}
	if (im->kind == IM_VB) {
		u64 *tr = (u64 *)(base + RB_BUF - 0x40), sum = 0;
		u32 i;
		memset(to + im->need, 0, 8);
		for (i = 0; i < (im->need + 7) / 8; i++)
			sum += ((u64 *)to)[i];
		tr[0] = RB_VB;
		tr[1] = im->need;
		tr[2] = (u64)to;
		tr[3] = sum;
		LKG(DL_MAX) = 0;
		LKG(DL_SIZE) = 0;
	} else {
		if (im->need <= RB_BUF - 0x40)
			memset(base + RB_BUF - 0x40, 0, 0x40);  /* no old vendor_boot trailer */
		LKG(DL_MAX) = RB_PEND;
		LKG(DL_SIZE) = im->need;
	}
	LKG64(DL_BASE) = (u64)base;
	__asm__ volatile("dsb ish");
	if (TU())
		TU()->rb = 1;
	lk_printf("[Morpheus] boot once: %s, %u bytes at %p\n", f->name, im->need, to);
	return 0;
}

/* the choice was taken back: the next start uses the flashed images */
static void ram_drop(void)
{
	struct tui *u = TU();
	if (!u || !u->rb)
		return;
	u->rb = 0;
	memset((u8 *)LKG64(DL_BASE) + RB_BUF - 0x40, 0, 0x40);
	LKG(DL_MAX) = 0;
	LKG(DL_SIZE) = 0;
	__asm__ volatile("dsb ish");
}

/* is this ROM's partition in a backup on the card? (the card is started) */
static int bk_find(u32 rom, const char *part)
{
	struct bset *s = malloc(sizeof(*s) * MAXSET);
	struct bk *b = malloc(sizeof(*b) * NPART);
	char msg[96], ser[64];
	u32 n = 0, i, k;
	int r = 0;
	for (k = 0; k < NPART && !streq(parts[k].name, part); k++)
		;
	if (s && b && k < NPART && !backup_sets(s, &n, msg))
		for (i = 0; i < n && !r; i++)
			if (s[i].ok && s[i].mine && s[i].rom == rom && !backup_read(s[i].num, b, ser, msg) && b[k].present)
				r = (int)s[i].num;
	if (s)
		free(s);
	if (b)
		free(b);
	return r;
}

/* ---------- Boot once | Flash ---------- */
static int img_screen(struct fm *m, struct gpt *g, struct fent *f, struct img *im)
{
	char cr[56], t[64], part[16], rn[24], sz[16], bk[64];
	const char *e;
	int sel = 0, k, i, j, y, py, n, vb = im->kind == IM_VB;
	snprintf(part, sizeof(part), "%s%s", vb ? "vendor_boot" : "boot", slot_suffix());
	rom_name(rn, g->active);
	fit(t, f->name, 30);
	snprintf(cr, sizeof(cr), "BOOT FROM  >  %s", t);
	n = bk_find(g->active, part);
	if (n)
		snprintf(bk, sizeof(bk), "%s is in backup %02d on the card.", part, n);
	else
		snprintf(bk, sizeof(bk), "No backup of %s on the card: make one first.", part);
	for (;;) {
		const char *const once[] = { "Loads it into memory.", "Writes nothing.", "", "Next restart:",
					     vb ? "your own recovery." : "your normal kernel.", "", "If it fails:", "just restart." };
		char w1[32], w2[32];
		const char *const flash[] = { w1, w2, "", "Next restart:", vb ? "this image stays." : "this kernel stays.", "",
					      "If it fails:", n ? "restore the backup." : "boot another image." };
		snprintf(w1, sizeof(w1), vb ? "Writes it to" : "Writes it to %s.", part);
		snprintf(w2, sizeof(w2), vb ? "%s." : "The old one is lost.", part);
		y = ui_top(cr) + 6;
		ui_foot("VOL: next choice   POWER: select");
		fit(t, f->name, 34);
		y = kv(y, "Image", t, C_ITEM);
		fsz(sz, f->size);
		if (im->os >> 25)
			snprintf(t, sizeof(t), "%s image, %s, Android %u", vb ? "recovery" : "boot", sz, im->os >> 25);
		else
			snprintf(t, sizeof(t), "%s image, %s", vb ? "recovery" : "boot", sz);
		y = kv(y, "Type", t, C_ITEM);
		snprintf(t, sizeof(t), "%s, slot %s", rn, slot_suffix() + 1);
		y = kv(y, "For", t, C_ITEM);
		m_fill(60, y + 14, W - 120, 3, C_FRAME);
		py = y + 50;
		for (;;) {
			int pw = (W - 120 - 32) / 2, ph = 560;
			for (i = 0; i < 2; i++) {
				int x = 60 + i * (pw + 32), on = sel == i;
				const char *nm = i ? "Flash" : "Boot once";
				m_fill(x, py, pw, ph, C_BG);
				m_box(x, py, pw, ph, on ? C_WHITE : C_FRAME);
				if (on) {
					m_box(x + 4, py + 4, pw - 8, ph - 8, C_WHITE);
					m_fill(x + 8, py + 8, pw - 16, 84, i ? C_RED : C_BLUE);
				}
				m_text(x + (pw - tw3(nm)) / 2, py + 26, nm, 3, on ? C_WHITE : C_ITEM, 0);
				for (j = 0; j < 8; j++) {
					const char *l = i ? flash[j] : once[j];
					int q = slen(l);
					m_text(x + 28, py + 130 + j * 48, l, 2, q && l[q - 1] == ':' ? C_LABEL : on ? C_ITEM : C_SUB, 0);
				}
				zadd(x, py, pw, ph, on, 0, 0);
				if (!i)
					ztwo(1);
			}
			y = py + ph + 30;
			zrow(y, 100, sel == 2, C_BLUE, 1);
			m_text(XL + 20, y + 26, "< Back", 3, sel == 2 ? C_WHITE : C_ITEM, 0);
			y += 120;
			m_fill(60, y, W - 120, 3, C_FRAME);
			m_fill(60, y + 10, W - 120, 110, C_BG);
			if (sel == 1) {
				m_text(XL, y + 30, "Asks once more, then writes and reads it back.", 2, C_ITEM, 0);
				m_text(XL, y + 74, bk, 2, n ? C_LABEL : C_WARN, 0);
			} else if (!sel) {
				snprintf(t, sizeof(t), vb ? "Starts this recovery one time." : "Starts %s with this image one time.", rn);
				m_text(XL, y + 30, t, 2, C_ITEM, 0);
				m_text(XL, y + 74, "The image must be made for this ROM.", 2, C_LABEL, 0);
			}
			m_flush();
			k = get_key();
			if (k == 2)
				break;
			sel = (sel + (k ? 1 : 2)) % 3;
		}
		if (sel == 2)
			return 0;
		if (sel == 0) {
			m_fill(60, y + 10, W - 120, 110, C_BG);
			e = ram_load(m, f, im, y + 34);
			if (!e)
				return vb ? ACT_RECOVERY : ACT_NORMAL;
			ui_msg("Could not load it", e, "Nothing was changed.", 0);
			continue;
		}
		m->nj = 1;
		m->rom = g->active;
		m->slot_b = on_b();
		m->job[0].f = f;
		snprintf(m->job[0].part, sizeof(m->job[0].part), "%s", part);
		snprintf(m->job[0].show, sizeof(m->job[0].show), "%s", part);
		m->job[0].room = part_size(part);
		if (m->job[0].room < f->size)
			ui_msg("Does not fit", "The file is bigger than", part, 0);
		else
			fm_run(m, g);
	}
}

/* ---------- slot b ---------- */
/* does the running ROM's super hold a system for this slot? (liblp metadata: geometry at 4096, one metadata copy per
 * slot from 12288 on; a partition without extents is empty) */
static int lp_has(int slot)
{
	void *d = bio_open_by_label("super");
	u8 *b = malloc(0x40000);
	u32 max, hs, off, num, es, i, hit = 0;
	char want[2][12] = { "system_", "vendor_" };
	want[0][7] = want[1][7] = slot ? 'b' : 'a';
	if (!d || !b)
		goto out;
	if (bio_read(d, b, 4096, 4096) != 4096 || g32le(b) != 0x616c4467u)
		goto out;
	max = g32le(b + 40);
	if (max < 256 || max > 0x40000 || g32le(b + 44) <= (u32)slot)
		goto out;
	if (bio_read(d, b, 12288 + (u64)max * slot, max) != (long)max || g32le(b) != 0x414c5030u)
		goto out;
	hs = g32le(b + 8);
	off = g32le(b + 80);
	num = g32le(b + 84);
	es = g32le(b + 88);
	if (hs > max || off > max || num > 1024 || es < 52 || es > 256 || (u64)hs + off + (u64)num * es > max)
		goto out;
	for (i = 0; i < num; i++) {
		const u8 *p = b + hs + off + i * es;
		int k;
		for (k = 0; k < 2; k++)
			if (!neq(p, want[k], 9) && g32le(p + 44))
				hit |= 1u << k;
	}
out:
	if (b)
		free(b);
	if (d)
		bio_close(d);
	return hit == 3;
}

static const char *slotb_bad(void)              /* why slot b can't start; 0 = it can */
{
	struct bctl c;
	if (!has_boot("boot_b"))
		return "no boot image";
	if (!has_magic("vendor_boot_b", "VNDRBOOT"))
		return "no vendor_boot";
	if (!lp_has(1))
		return "no system";
	if (lk_same("lk_b") != 1)
		return "other lk build";                /* it could not bring the phone back to slot a */
	if (bc_read(&c))
		return "misc unreadable";
	return 0;
}

static int is_once(void)                        /* this boot is the "Boot slot b once" one */
{
	struct mrec m;
	return !rec_read(&m) && m.state == 2;
}

static void slot_restart(const char *why)
{
	lk_printf("[Morpheus] slot: %s, restart\n", why);
	udelay(300000);
	platform_halt(1, 1);
}

static u16 slot_top(u16 v)                      /* this slot starts next: highest priority, and it may be tried */
{
	return (u16)((v & ~0xf) | 15 | (v & 0xf0 ? 0 : 0x70));
}

/* use slot a / b from now on; returns only on an error */
static void slot_always(int b)
{
	struct bctl c;
	const char *e = 0;
	if (bc_read(&c))
		e = "Slot control in misc not readable.";
	else {
		c.slot[b] = b ? 0x7f : slot_top(c.slot[b]);
		c.slot[!b] = (u16)((c.slot[!b] & ~0xf) | (c.slot[!b] & 0xf ? 14 : 0));
		if (rec_write(0) || bc_write(&c))
			e = "Could not write the slot control.";
	}
	if (e)
		ui_msg("Slot not switched", e, 0, 1);
	else
		slot_restart(b ? "b from now on" : "a from now on");
}

/* on slot b: go on with this boot, the next restart goes to slot a (dev_early, state 2) */
static int slotb_stay_once(void)
{
	struct bctl c;
	struct mrec m;
	const char *e = 0;
	if (is_once())
		return ACT_NORMAL;
	if (bc_read(&c))
		e = "Slot control in misc not readable.";
	else {
		memset(&m, 0, sizeof(m));
		memcpy(m.magic, "MORPHSLT", 8);
		m.state = 2;
		m.a = slot_top(c.slot[0]);
		m.b = (u16)((c.slot[1] & ~0xf) | 14);
		if (rec_write(&m) || rec_read(&m))
			e = "Could not write the record to misc.";
	}
	if (!e)
		return ACT_NORMAL;
	ui_msg("Slot b not started", e, 0, 1);
	return 0;
}

/* one screen for slot b, opened from the list or shown at the start when the phone came up on slot b */
static int slot_screen(struct gpt *g, int landed)
{
	struct ent e[4];
	char rn[24], cr[56];
	int n, y, k, sel, multi = g->nrom > 1 || g->active != 1, b = on_b();
	struct lst l = { cr, e, 0, 0, 0 };
	rom_name(rn, g->active);
	snprintf(cr, sizeof(cr), landed ? "YOU ARE ON SLOT B" : "BOOT FROM  >  %s, SLOT %s", rn, b ? "A" : "B");
	for (;;) {
		n = sel = 0;
		if (b) {
			e[n++] = (struct ent){ "Switch to slot a", "Slot a starts from now on. Slot b stays as it is.", TWO_R, 1 };
			e[n++] = (struct ent){ "Boot slot b once", "The next restart goes back to slot a.", TWO, 2 };
		} else {
			e[n++] = (struct ent){ "Boot slot b once", "The next restart goes back to slot a.", 0, 3 };
			if (!multi)
				e[n++] = (struct ent){ "Always use slot b", "Slot b starts from now on.", 0, 4 };
		}
		e[n++] = landed ? (struct ent){ "Open the menu", "Backups, files, recovery, fastboot.", 1, 0 } :
				  (struct ent){ "< Back", 0, 0, 0 };
		l.n = n;
		y = ui_top(cr) + 10;
		ui_foot("VOL: move   POWER: select");
		if (b) {
			m_text(XL, y, landed ? "The phone started on slot b." : "Slot b is running.", 2, C_WARN, 0);
			m_text(XL, y + 46, multi ? "Your ROMs are on slot a." : "Both slots use the same apps and data.", 2, C_ITEM, 0);
		} else {
			m_text(XL, y, "Slot b: boot image OK, system OK", 2, C_BATT, 0);
			m_text(XL, y + 46, "Same apps and data as slot a.", 2, C_LABEL, 0);
		}
		m_fill(60, y + 100, W - 120, 3, C_FRAME);
		l.y0 = y + 130;
		ui_list_draw(&l, sel);
		y = ui_help_y(&l);
		m_fill(60, y + 10, W - 120, 3, C_FRAME);
		if (landed)
			m_text(XL, y + 40, "No timer here: nothing happens until you choose.", 2, C_ITEM, 0);
		if (multi)
			m_text(XL, y + (landed ? 84 : 40), "Slot b for good is locked: the extra ROMs use slot a.", 2, C_LABEL, 0);
		m_flush();
		for (;;) {
			k = get_key();
			if (k == 2)
				break;
			ui_move(&l, &sel, k);
		}
		k = e[sel].id;
		if (!k)
			return 0;
		if (k == 1)
			slot_always(0);
		else if (k == 2) {
			k = slotb_stay_once();
			if (k)
				return k;
		} else if (k == 3)
			slotb_once();
		else {
			static const char *const q[] = { "Slot b starts from now on.", "You can switch back here." };
			if (ui_ask("Always use slot b?", q, 2, "Switch", 0) == 1)
				slot_always(1);
		}
	}
}

/* ---------- the list ---------- */
enum { BF_ROM, BF_SLOT, BF_REC, BF_IMG, BF_BROWSE, BF_STOR, BF_BACK };
#define BF_VB 3                         /* images listed at most; Browse reaches the rest */
#define BF_BT 5
struct bfr { u8 kind, sec, grey; int col, arg; char name[48], note[32]; struct fent f; struct img im; };
#define BF_MAX (ROM_MAX + 1 + 1 + BF_VB + BF_BT + 3)

static struct bfr *bf_add(struct bfr *r, int *n, int kind, int sec, const char *name, const char *note)
{
	struct bfr *p = &r[(*n)++];
	memset(p, 0, sizeof(*p));
	p->kind = (u8)kind;
	p->sec = (u8)sec;
	p->col = C_LABEL;
	snprintf(p->name, sizeof(p->name), "%s", name);
	snprintf(p->note, sizeof(p->note), "%s", note);
	return p;
}

static const char *bf_imgs(struct fm *m, struct bfr *r, int *n, int *more)      /* MORPHEUS/BOOT; 0 = card read */
{
	struct dent d;
	u32 i, nv = 0, nb = 0;
	int pass;
	const char *e = fm_start(m);
	if (e) {
		fm_stop(m);
		return e;
	}
	if (dir_find(&m->v, m->v.f.root, "MORPHEUS   ", &d) || dir_find(&m->v, d.clus, "BOOT       ", &d) || !(d.attr & 0x10)) {
		fm_stop(m);
		return 0;
	}
	m->dir = d.clus;
	fm_load(m);
	for (pass = 0; pass < 2; pass++)
		for (i = 0; i < m->n; i++) {
			struct img im;
			struct bfr *p;
			if (m->e[i].kind != K_IMG || img_look(m, &m->e[i], &im) != (pass ? IM_BOOT : IM_VB))
				continue;
			if (pass ? nb == BF_BT : nv == BF_VB) {
				(*more)++;
				continue;
			}
			pass ? nb++ : nv++;
			p = bf_add(r, n, BF_IMG, pass ? 2 : 1, "", "SD card");
			fit(p->name, m->e[i].name, 36);
			p->f = m->e[i];
			p->im = im;
		}
	fm_stop(m);
	return 0;
}

/* Files: an image's menu */
static int img_is(struct fm *m, struct fent *f)
{
	struct img im;
	int k = img_look(m, f, &im);
	return k == IM_BOOT || k == IM_VB;
}

static int img_open(struct fm *m, struct fent *f)
{
	struct gpt *g = malloc(sizeof(*g));
	struct img im;
	int act = 0;
	if (!g)
		return 0;
	if (gpt_open(g))
		gpt_msg("Boot from it", g);
	else if (img_look(m, f, &im) == IM_BOOT || im.kind == IM_VB) {
		m->bf = 1;
		act = img_screen(m, g, f, &im);
		m->bf = 0;
	}
	gpt_close(g);
	free(g);
	return act;
}
