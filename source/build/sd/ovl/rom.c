/* Boot manager screens of the multi-boot system: "Select ROM" (list, switch), "ROM storage" (split, add, delete), and
 * the table check before the menu. Engine: gpt.c. Previews: design/multiboot_*.png, design/split_*.png.
 * storage.c is included here: both share its drawing helpers. */
#include "gpt.h"
#include "storage.c"
#ifdef MORPHEUS_DEV
#define T_SELROM "BOOT FROM"
#else
#define T_SELROM "SELECT ROM"
#endif

int m_gsetup(void);             /* asm: display + palette into the state block; 0 = no display */
#ifdef PANEL_W
static int scr_gsetup(void) { return m_gsetup() && scr_map(ST()); }
#define m_gsetup scr_gsetup
#endif
void m_info(void);              /* asm: slot + battery for the header */

#ifndef MORPHEUS_DEV                     /* developer build: the user can name them (cfg.c) */
static void rom_name(char *o, u32 num)
{
	if (num == 1)
		memcpy(o, "Main", 5);
	else
		snprintf(o, 8, "ROM %u", num);
}
#endif

static void gb_txt(char *o, u64 bytes)          /* decimal GB, rounded to 0.1 */
{
	u32 t = (u32)((bytes + GB / 20) / (GB / 10));
	if (t % 10)
		snprintf(o, 16, "%u.%u GB", t / 10, t % 10);
	else
		snprintf(o, 16, "%u GB", t / 10);
}

#ifdef MORPHEUS_DEV
static void citem(int y, const char *name, const char *desc, int on, int grey, int col)
{
	int c = on ? C_WHITE : grey ? C_SOON : C_ITEM;
	zrow(y - 20, 76, on, col, is_back(name));
	m_text(72, y, name, 2, c, 0);
	m_text(560, y, desc, 2, on ? C_WHITE : grey ? C_SOON : C_LABEL, 0);
}
#else
static void mark(int y, int h, int on, int c) { m_fill(60, y - 6, W - 120, h, on ? c : C_BG); }

/* item() with a colour for the selected row */
static void citem(int y, const char *name, const char *desc, int on, int grey, int col)
{
	int c = on ? C_WHITE : grey ? C_SOON : C_ITEM;
	mark(y, 48, on, col);
	m_text(72, y, name, 2, c, 0);
	m_text(560, y, desc, 2, on ? C_WHITE : grey ? C_SOON : C_LABEL, 0);
}
#endif

/* pop-up with Cancel (default) and yes; yes = 0: only a message with OK */
#ifdef MORPHEUS_DEV
static int ask(const char *title, const char *const *lines, int n, const char *yes, int col)
{
	if (n && lines[n - 1][0] == 'V' && lines[n - 1][1] == 'O' && lines[n - 1][2] == 'L')
		n--;           /* the key help is in the footer now */
	return ui_ask(title, lines, n, yes, col == C_RED);
}
#else
static int ask(const char *title, const char *const *lines, int n, const char *yes, int col)
{
	int x = 120, y = 1180, w = W - 240, h = 120 + 48 * n + 110, i, yy, bw = 220, bx = yes ? (W - 2 * 220 - 80) / 2 : (W - 220) / 2, sel = 0;
	m_fill(x, y, w, h, C_BG);
	m_box(x, y, w, h, col);
	m_box(x + 4, y + 4, w - 8, h - 8, col);
	m_text((W - tw(title)) / 2, y + 40, title, 2, C_WHITE, 0);
	yy = y + 104;
	for (i = 0; i < n; i++, yy += 48)
		m_text((W - tw(lines[i])) / 2, yy, lines[i], 2, C_ITEM, 0);
	for (;;) {
		for (i = 0; i < (yes ? 2 : 1); i++) {
			const char *t = i ? yes : yes ? "Cancel" : "OK";
			int bxi = bx + i * (bw + 80);
			m_fill(bxi, yy + 20, bw, 52, sel == i ? (i ? col : C_BLUE) : C_BG);
			if (sel != i)
				m_box(bxi, yy + 20, bw, 52, C_FRAME);
			m_text(bxi + (bw - tw(t)) / 2, yy + 30, t, 2, sel == i ? C_WHITE : C_ITEM, 0);
		}
		m_flush();
		if (get_key() == 2)
			return sel;
		sel = yes && !sel;
	}
}

#endif

static void footer(const char *t)
{
	m_fill(60, FOOT_Y - 16, FOOT_W, 50, C_BG);
#ifdef MORPHEUS_DEV
	foot_help(t);
#else
	m_text(72, FOOT_Y, t, 2, C_LABEL, 0);
#endif
}

#ifndef MORPHEUS_DEV
static void wait_power(void) { while (get_key() != 2) ; }
#endif

/* ---------- a job with numbered steps, then a restart ---------- */
struct job {
	const char *title, *what;
	const char *const *steps;       /* the LOG lines */
	int n, red, cur, off;           /* engine step s = line s + off */
};

static void job_draw(struct job *j, int step, const char *err)
{
	char l[80];
	int i, y, c = j->red ? C_RED : C_READ;
	m_fill(60, BODY_Y, W - 120, FOOT_RULE_Y - 6 - BODY_Y, C_BG);
	y = section(Y_TOP, "PROGRESS", 0);
	m_text(72, y, j->what, 2, C_ITEM, 0);
	snprintf(l, sizeof(l), "step %d of %d", step, j->n);
	rtext(y, l, C_ITEM);
	bar(y + 54, (u64)step, (u64)j->n, c);
	y = section(y + 54 + 28 + 62, "LOG", 1);
	for (i = 1; i <= j->n; i++, y += 48) {
		snprintf(l, sizeof(l), "%d. %s", i, j->steps[i - 1]);
		logl(y, i < step ? 0 : i > step ? 3 : err ? 2 : 4, l, C_ITEM);
	}
	if (err)
		m_text(72, y + 20, err, 2, C_FAIL, 0);
	m_flush();
	j->cur = step;
}

static void job_step(void *ctx, int step)
{
	struct job *j = ctx;
	step += j->off;
	if (step >= j->n)
		step = j->n - 1;
	if (step != j->cur)
		job_draw(j, step, 0);
}

static void job_end(struct job *j, const char *e)
{
	if (!e) {
		job_draw(j, j->n, 0);
		udelay(700000);
	} else {
		job_draw(j, j->cur ? j->cur : 1, e);
		footer("POWER: restart");
#ifdef MORPHEUS_DEV
		wait_end("Restart");
#else
		m_flush();
		wait_power();
#endif
	}
	rom_restart();                          /* lk still has the old table in memory */
}

/* ---------- storage bar ---------- */
static const u8 cols[ROM_MAX + 1] = { 0, C_BATT, C_READ, C_OK, C_SUB, C_INFO, C_WARN, C_TITLE };

struct seg { u64 bytes; int c; };
static int segbar(int y, const struct seg *s, int n)
{
	u64 tot = 0;
	int i, x = 78, full = W - 156, w;
	for (i = 0; i < n; i++)
		tot += s[i].bytes;
	m_fill(72, y, W - 144, 64, C_BG);
	m_box(72, y, W - 144, 64, C_FRAME);
	for (i = 0; i < n && tot; i++, x += w) {
		w = i < n - 1 ? (int)((u64)full * (s[i].bytes >> 12) / (tot >> 12)) : 78 + full - x;
		if (w > 4)
			m_fill(x, y + 6, w - 4, 52, s[i].c);
	}
	return y + 88;
}

static int legend(int y, const char *name, const char *note, u64 bytes, int c)
{
	char t[16];
	m_fill(60, y - 4, W - 120, 48, C_BG);
	m_fill(72, y + 4, 24, 24, c);
	m_text(116, y, name, 2, C_ITEM, 0);
#ifdef MORPHEUS_DEV
	m_text(116 + tw(name) + 24 > 380 ? 116 + tw(name) + 24 : 380, y, note, 2, C_LABEL, 0);
#else
	m_text(380, y, note, 2, C_LABEL, 0);
#endif
	gb_txt(t, bytes);
	rtext(y, t, C_ITEM);
	return y + 48;
}

/* ---------- split: choose the sizes ---------- */
static u64 blk_b(u64 b) { return b * LBA; }

static int plan_draw(struct gpt *g, struct plan *p)     /* bar + legend; returns the y of the SIZES section */
{
	struct seg s[ROM_MAX + 2];
	char nm[RN(8)], a[16], b[16], note[48];
	u32 i;
	int y, n = 0;
	m_fill(60, BODY_Y, W - 120, 1500, C_BG);
	y = section(Y_TOP, "NEW LAYOUT", 0);
	s[n].bytes = blk_b(plan_main(g, p));
	s[n++].c = cols[1];
	for (i = 0; i < p->nrom; i++) {
		s[n].bytes = blk_b(plan_rom(g, p, i));
		s[n++].c = cols[i + 2];
	}
	if (p->empty10) {
		s[n].bytes = blk_b(plan_empty(p));
		s[n++].c = C_SOON;
	}
	y = segbar(y, s, n);
	#ifdef MORPHEUS_DEV
	rom_name(nm, 1);
	y = legend(y, nm, "data", s[0].bytes, cols[1]);
#else
	y = legend(y, "Main", "data", s[0].bytes, cols[1]);
#endif
	for (i = 0; i < p->nrom; i++) {
		u64 sys = blk_b(rom_sys(g));
		rom_name(nm, i + 2);
		gb_txt(a, sys);
		gb_txt(b, s[i + 1].bytes - sys);
		a[slen(a) - 3] = b[slen(b) - 3] = 0;            /* without " GB" */
		snprintf(note, sizeof(note), "%s system + %s data", a, b);
		y = legend(y, nm, note, s[i + 1].bytes, cols[i + 2]);
	}
	if (p->empty10)
		y = legend(y, "Empty", "for later", blk_b(plan_empty(p)), C_SOON);
	return y + 34;
}

enum { S_MAIN, S_NROM, S_EMPTY, S_GO, S_BACK, NS };

static void size_row(struct plan *p, int y0, int r, int sel, int edit, int go)
{
	static const char *const nm[NS] = { "Main's data", "Extra ROMs", "Leave empty", "Split now", "Back" };
	char v[24], d[32];
	int y = y0 + 54 + IROW * r + (r >= S_GO ? 34 + 54 : 0);
	if (r == S_MAIN)
		snprintf(v, sizeof(v), p->nrom ? "%u GB" : "all", p->main10 * 10);
	else if (r == S_NROM)
		snprintf(v, sizeof(v), "%u", p->nrom);
	else if (r == S_EMPTY)
		snprintf(v, sizeof(v), "%u GB", p->empty10 * 10);
	if (r < S_GO) {
		snprintf(d, sizeof(d), edit && sel == r ? "<  %s  >" : "%s", v);
		citem(y, nm[r], d, sel == r, 0, C_RED);
	} else if (r == S_GO)
		citem(y, nm[r], go ? "erases Main's data" : "nothing to change", sel == r, !go, C_RED);
	else
		citem(y, nm[r], "change nothing", sel == r, 0, C_RED);
}

static int plan_step(struct gpt *g, struct plan *p, int r, int up)
{
	struct plan q = *p;
	u32 *v = r == S_MAIN ? &q.main10 : r == S_NROM ? &q.nrom : &q.empty10;
	if ((!up && !*v) || (r != S_NROM && !q.nrom))
		return 0;
	*v += up ? 1 : -1u;
	if (!q.nrom)
		q.empty10 = 0;
	if (r == S_NROM && up)                  /* one more ROM: Main gives way if it has to */
		while (!plan_ok(g, &q) && q.main10 > 5)
			q.main10--;
	if (!plan_ok(g, &q))
		return 0;
	*p = q;
	return 1;
}

/* VOL in edit mode: one step, then about 5 a second while it is held. 2 = POWER */
static int held_key(int *rep)
{
	int k, i;
	for (;;) {
		wdt_kick();
#ifdef MORPHEUS_DEV
		k = edit_tap();                         /* the row's left half: less, right half: more, anywhere else: done */
		if (k >= 0)
			return k;
#endif
		for (k = 0; k < 3; k++)
			if (detect_key(k))
				break;
		if (k == 2) {
			if (wait_release())
				continue;
			return 2;
		}
		if (k == 3) {
			*rep = -1;
			udelay(20000);
			continue;
		}
		if (*rep != k) {
			*rep = k;
			return k;                       /* first step at once */
		}
		for (i = 0; i < 10 && detect_key(k); i++)       /* held: 200 ms between steps */
			udelay(20000);
		if (i == 10)
			return k;
	}
}

static void do_split(u8 *st, struct gpt *g)
{
	static const char *const steps[] = { "Save the old table to the SD card", "Check the new layout",
		"Clear Main's data and the new ROMs", "Write both tables, read back", "Restart" };
	struct job j = { "SPLITTING STORAGE", "Splitting the storage", steps, 5, 1, 0, 1 };
	struct plan p;
	const char *e, *l[4];
	char msg[96], nm[16];
	u32 mb;
	int sel = S_MAIN, edit = 0, y, r, k, rep = -1, go, full = 1;
	plan_start(g, &p);
again:
	page("SPLIT STORAGE", "");
	for (;;) {
		go = p.nrom || g->gap_len;              /* 0 ROMs = Main gets everything back */
		if (full)
			y = plan_draw(g, &p);
		full = 0;
		section(y, "SIZES", 1);
		section(y + 54 + IROW * 3 + 34, "START", 1);
		for (r = 0; r < NS; r++)
			size_row(&p, y, r, sel, edit, go);
		r = y + 54 + IROW * 5 + 34 + 54 + 20;
		m_text(72, r, "Main's apps, photos and files will be erased.", 2, C_WARN, 0);
		m_text(72, r + 48, "Back them up to a PC first.", 2, C_WARN, 0);
#ifdef MORPHEUS_DEV
		if (edit && touch_on())
			footer("Tap < or > to change, elsewhere when done");
		else
#endif
		footer(edit ? sel == S_NROM ? "VOL: change   POWER: done" : "VOL: 10 GB (hold: faster)   POWER: done"
			    : "VOL: navigate   POWER: change / select");
		m_flush();
		if (edit) {
			k = held_key(&rep);
			if (k == 2)
				edit = 0;
			else
				full = plan_step(g, &p, sel, !k);
			continue;
		}
		k = get_key();
		if (k < 2) {
			do
				sel = (sel + (k ? 1 : NS - 1)) % NS;
			while ((sel == S_GO && !go) || (!p.nrom && (sel == S_MAIN || sel == S_EMPTY)));
			continue;
		}
		if (sel == S_BACK)
			return;
		if (sel < S_GO) {
			edit = 1;
			rep = -1;
			continue;
		}
		e = 0;
		if (!sd_present())
			e = "Insert the SD card first.";
		if (e) {
			l[0] = e;
			l[1] = sd_present() ? "Nothing was changed." : "The old table is saved on it.";
			ask("Can't split now", l, 2, 0, C_RED);
			full = 1;
			goto again;
		}
		l[0] = "All apps, photos and files on Main";
		l[1] = "are erased. This can't be undone.";
		l[2] = "The Main ROM itself stays installed.";
		l[3] = "VOL: choose   POWER: confirm";
		if (ask("Erase Main's data?", l, 4, "Erase", C_RED) && batt_go("the table can be left half written.", 0))
			break;
		full = 1;
		goto again;
	}
	page(j.title, "Do not turn the phone off");
	job_draw(&j, 1, 0);
	e = sd_start(&mb, msg);
	if (!e)
		e = gpt_save_sd(g, nm, msg);
	sd_hw_off();
	if (!e)
		e = rom_split(g, &p, job_step, &j);
	job_end(&j, e);
}

/* ---------- ROM storage ---------- */
#ifndef MORPHEUS_DEV
static u32 pick_del(struct gpt *g)              /* ROM to delete, 0 = back */
{
	char nm[RN(8)], t[16];
	int i, y, sel, n = (int)g->nrom;
	for (sel = 1; sel < n && g->rom[sel].num == g->active; sel++)
		;
	page("DELETE A ROM", "VOL: navigate   POWER: select");
	for (;;) {
		int k;
		y = section(Y_TOP, "CHOOSE A ROM", 0);
		for (i = 1; i < n; i++, y += IROW) {
			int act = g->rom[i].num == g->active;
			rom_name(nm, g->rom[i].num);
			gb_txt(t, g->rom[i].total);
			citem(y, nm, act ? "active: switch first" : t, sel == i, act, C_RED);
		}
		citem(y + 34, "Back", "return", sel == n, 0, C_RED);
		m_flush();
		k = get_key();
		if (k == 2)
			return sel == n ? 0 : g->rom[sel].num;
		do
			sel = sel == (k ? n : 1) ? (k ? 1 : n) : sel + (k ? 1 : -1);
		while (sel < n && g->rom[sel].num == g->active);
	}
}

#endif

static int low_batt(u8 *st)
{
	(void)st;
	return !batt_go("this ROM may not start.", 0);
}

#ifdef MORPHEUS_DEV
static void do_delete_rom(u8 *st, struct gpt *g, u32 num)       /* from the ROM's page */
#else
static void do_delete_rom(u8 *st, struct gpt *g)
#endif
{
	static const char *const steps[] = { "Clear the ROM and its data", "Write the backup table", "Write the main table",
		"Restart" };
	struct job j = { "DELETING ROM", 0, steps, 4, 1, 0, 0 };
	const char *l[3];
	char t[RT(24)], nm[RN(8)], gb[16], f[RT(64)], w[RT(48)];
#ifndef MORPHEUS_DEV
	u32 num = pick_del(g);
#endif
	if (!num || low_batt(st))
		return;
	rom_name(nm, num);
	gb_txt(gb, rom_get(g, num)->total);
	snprintf(t, sizeof(t), "Delete %s?", nm);
	snprintf(w, sizeof(w), "Erases %s and its data.", nm);
	snprintf(f, sizeof(f), "Frees %s. Main is not touched.", gb);
	l[0] = w;
	l[1] = f;
	l[2] = "VOL: choose   POWER: confirm";
	if (!ask(t, l, 3, "Delete", C_RED))
		return;
	snprintf(t, sizeof(t), "Deleting %s", nm);
	j.what = t;
	page(j.title, "Do not turn the phone off");
#ifdef MORPHEUS_DEV
	{
		const char *e = rom_delete(g, num, job_step, &j);
		if (!e)
			rom_forget(num);
		job_end(&j, e);
	}
#else
	job_end(&j, rom_delete(g, num, job_step, &j));
#endif
}

static void do_add(u8 *st, struct gpt *g)
{
	static const char *const steps[] = { "Clear the empty space", "Write the backup table", "Write the main table",
		"Restart" };
	struct job j = { "ADDING ROM", 0, steps, 4, 1, 0, 0 };
	const char *l[3];
	char t[RT(24)], nm[RN(8)], gb[16], w[RT(40)];
	if (low_batt(st))
		return;
	rom_name(nm, rom_free_num(g));
	gb_txt(gb, blk_b(g->gap_len));
	snprintf(t, sizeof(t), "Add %s?", nm);
	snprintf(w, sizeof(w), "Uses the empty %s.", gb);
	l[0] = w;
	l[1] = "The other ROMs are not touched.";
	l[2] = "VOL: choose   POWER: confirm";
	if (!ask(t, l, 3, "Add", C_BLUE))
		return;
	snprintf(t, sizeof(t), "Adding %s", nm);
	j.what = t;
	page(j.title, "Do not turn the phone off");
	job_end(&j, rom_add(g, job_step, &j));
}

static int can_add(struct gpt *g)
{
	return g->nrom > 1 && rom_free_num(g) && g->gap_len >= rom_need(g) + ALIGN_BLK;
}

#ifndef MORPHEUS_DEV
enum { T_SPLIT, T_ADD, T_DEL, T_BACK, NT };

static void storage_rom(u8 *st, struct gpt *g)
{
	static const char *const nm[NT] = { "Split storage", "Add a ROM", "Delete a ROM", "Back" };
	const char *ds[NT];
	struct seg s[ROM_MAX + 2];
	int grey[NT], sel, y, n, k, i, del;
	char t[RN(8)];
	u32 r;
	for (;;) {
		page("ROM STORAGE", "VOL: navigate   POWER: select");
		y = section(Y_TOP, "LAYOUT", 0);
		for (n = 0, r = 0; r < g->nrom; r++, n++) {
			s[n].bytes = r ? g->rom[r].total : g->rom[0].data;
			s[n].c = cols[g->rom[r].num];
		}
		if (g->gap_len >= ALIGN_BLK) {
			s[n].bytes = blk_b(g->gap_len);
			s[n++].c = C_SOON;
		}
		y = segbar(y, s, n);
		for (r = 0; r < g->nrom; r++) {
			rom_name(t, g->rom[r].num);
			y = legend(y, t, r ? "system + data" : g->nrom > 1 || g->gap_len ? "data" : "data, not split yet",
				   s[r].bytes, s[r].c);
		}
		if (g->gap_len >= ALIGN_BLK)
			y = legend(y, "Empty", can_add(g) ? "room for another ROM" : "", blk_b(g->gap_len), C_SOON);
		y = section(y + 34, "ACTIONS", 1);
		del = g->nrom > 2 || (g->nrom == 2 && g->active == 1);
		grey[T_SPLIT] = g->nrom > 1;
		grey[T_ADD] = !can_add(g);
		grey[T_DEL] = !del;
		grey[T_BACK] = 0;
		ds[T_SPLIT] = grey[T_SPLIT] ? "already split" : g->gap_len ? "change the sizes" : "make room for more ROMs";
		ds[T_ADD] = g->nrom == 1 ? "split first" : grey[T_ADD] ? "no empty space" : "use the empty space";
		ds[T_DEL] = g->nrom == 1 ? "none" : del ? "erases that ROM only" : "switch to Main first";
		ds[T_BACK] = "return";
		for (sel = 0; grey[sel]; sel++)
			;
		for (;;) {
			for (i = 0; i < NT; i++)
				citem(y + IROW * i, nm[i], ds[i], sel == i, grey[i], C_RED);
			m_flush();
			k = get_key();
			if (k == 2)
				break;
			do
				sel = (sel + (k ? 1 : NT - 1)) % NT;
			while (grey[sel]);
		}
		if (sel == T_BACK)
			return;
		if (sel == T_SPLIT)
			do_split(st, g);
		else if (sel == T_ADD)
			do_add(st, g);
		else
			do_delete_rom(st, g);
	}
}

#endif

/* ---------- Select ROM ---------- */
static void do_switch(struct gpt *g, u32 num)
{
#ifdef MORPHEUS_DEV
	static const char *const tail[] = { "Save the table to the SD card", "Check the partitions of both ROMs", "Write the backup table, read back",
		"Write the main table, read back", "Restart" };
	struct job j = { "SWITCHING ROM", 0, tail, 5, 0, 0, 1 };
	const char *e;
	char msg[96], gn[16];
	u32 mb;
#else
	static const char *const tail[] = { "Check the partitions of both ROMs", "Write the backup table, read back",
		"Write the main table, read back", "Restart" };
	struct job j = { "SWITCHING ROM", 0, tail, 4, 0, 0, 0 };
#endif
	char a[RN(8)], b[RN(8)], t[RT(32)], w[RT(48)];
	const char *l[3];
	rom_name(a, g->active);
	rom_name(b, num);
	snprintf(t, sizeof(t), "Switch to %s?", b);
	snprintf(w, sizeof(w), "%s stays installed, with its data.", a);
	l[0] = w;
	l[1] = "The phone restarts once.";
	l[2] = "VOL: choose   POWER: confirm";
	if (!ask(t, l, 3, "Switch", C_BLUE))
		return;
	snprintf(w, sizeof(w), "%s  ->  %s", a, b);
	j.what = w;
	page(j.title, "Do not turn the phone off");
#ifdef MORPHEUS_DEV
	job_draw(&j, 1, 0);
	e = sd_present() ? sd_start(&mb, msg) : "No SD card in the phone.";
	if (!e)
		e = gpt_save_switch(g, gn, msg);
	sd_hw_off();
	if (e) {                                /* a safety copy only: the user decides */
		l[0] = e;
		l[1] = "The table could not be saved first.";
		if (!ask("Switch anyway?", l, 2, "Switch", C_BLUE))
			return;
		page(j.title, "Do not turn the phone off");
	}
#endif
	job_end(&j, rom_select(g, num, job_step, &j));
}

#ifndef MORPHEUS_DEV                   /* developer build: Boot from (bootfrom.c) */
static void rom_row(struct gpt *g, int y, struct rom *r, int on)
{
	char nm[8], a[16], b[16], d[64];
	int bad = r->state != R_READY, act = r->num == g->active;
	int fg = on ? C_WHITE : bad ? C_SOON : C_ITEM;
	const char *t = act ? "ACTIVE" : r->state == R_READY ? "ready" : r->state == R_EMPTY ? "empty" : "incomplete";
	mark(y, 96, on, C_BLUE);
	rom_name(nm, r->num);
	m_text(72, y, nm, 2, fg, 0);
	rtext(y, t, on ? C_WHITE : act ? C_OK : bad ? C_WARN : C_LABEL);
	gb_txt(a, r->sys);
	gb_txt(b, r->data);
	if (r->state == R_BAD)
		snprintf(d, sizeof(d), "r%u_%s is missing", r->num, rom_missing(r));
	else if (r->state == R_EMPTY)
		snprintf(d, sizeof(d), "nothing installed yet . data %s", b);
	else
		snprintf(d, sizeof(d), "system %s . data %s", a, b);
	m_text(72, y + 46, d, 2, on ? C_WHITE : bad ? C_SOON : C_LABEL, 0);
}

static void rom_screen(u8 *st, struct gpt *g)
{
	int n = (int)g->nrom, sel = 0, i, y, k;
	char l[64], t[16];
again:
	page("SELECT ROM", "VOL: navigate   POWER: select");
	for (;;) {
		y = section(Y_TOP, "INSTALLED", 0);
		for (i = 0; i < n; i++, y += 108)
			rom_row(g, y, &g->rom[i], sel == i);
		m_fill(60, y - 10, W - 120, 3, C_FRAME);
		y += 26;
		citem(y, "ROM storage", "split, add, delete", sel == n, 0, C_BLUE);
		citem(y + 48, "Back", "return to the menu", sel == n + 1, 0, C_BLUE);
		y = section(y + 96 + 64, "LOG", 1);
		logl(y, 0, "Partition table: both copies valid", C_ITEM);
		rom_name(t, g->active);
		snprintf(l, sizeof(l), "Active ROM: %s", t);
		logl(y + 48, 3, l, C_ITEM);
		if (g->gap_len >= ALIGN_BLK) {
			gb_txt(t, blk_b(g->gap_len));
			snprintf(l, sizeof(l), "Empty space: %s", t);
			logl(y + 96, 3, l, C_ITEM);
		} else
			logl(y + 96, 3, n > 1 ? "Empty space: none" : "Storage not split yet", C_ITEM);
		m_flush();
		k = get_key();
		if (k < 2) {
			do
				sel = (sel + (k ? 1 : n + 1)) % (n + 2);
			while (sel < n && g->rom[sel].state != R_READY);
			continue;
		}
		if (sel == n + 1)
			return;
		if (sel == n)
			storage_rom(st, g);
		else if (g->rom[sel].num != g->active)
			do_switch(g, g->rom[sel].num);
		else
			continue;
		goto again;
	}
}

#endif

static void trouble(const char *title, const char *why, const char *what)
{
	int y;
	page(T_SELROM, "POWER: continue");
	y = section(Y_TOP, title, 0);
	m_text(72, y, why, 2, C_FAIL, 0);
	m_text(72, y + 48, what, 2, C_ITEM, 0);
	m_flush();
}

#ifdef MORPHEUS_DEV
static int roms_menu(u8 *st);
int rom_open(u8 *st) { return roms_menu(st); }  /* dev.c / roms.c */
#else
void
rom_open(u8 *st)
{
	struct gpt *g = malloc(sizeof(*g));
	const char *e;
#ifdef MORPHEUS_DEV
	int ret = 0;
	if (!g)
		return 0;
#else
	if (!g)
		return;
#endif
	e = gpt_open(g);
	if (!e && !(g->pri_ok && g->bak_ok && g->same))
		e = "The two copies of the table differ.";
	if (e) {
		trouble("PARTITION TABLE PROBLEM", e, "Switching is off. Nothing was changed.");
#ifdef MORPHEUS_DEV
		wait_end("< Back");
#else
		wait_power();
#endif
	} else
#ifdef MORPHEUS_DEV
		ret = rom_screen(st, g);
	gpt_close(g);
	free(g);
	return ret;
#else
		rom_screen(st, g);
	gpt_close(g);
	free(g);
#endif
}
#endif

#ifdef MORPHEUS_DEV
/* why the phone's table was not accepted (it is not about the SD card) */
static void gpt_msg(const char *title, struct gpt *g)
{
	ui_msg(title, "The phone's partition table, not the SD card:", g->bad, 1);
}
#endif

/* menu texts: "start Main", "2 installed", "Booting in 10s . Main" (the heap blocks stay until lk is gone) */
void rom_probe(u8 *st)
{
	struct gpt *g = malloc(sizeof(*g));
	char *d = malloc(64), nm[RN(8)];
	u32 i, n = 0;
	if (!g || !d)
		return;
#ifdef MORPHEUS_DEV
	lang_on(1);                             /* names and texts of the menu */
#endif
#ifdef MORPHEUS_DEV
	if (gpt_open(g)) {                      /* without extra ROMs it is still Main that starts */
		n = rom_active();
		if (n)
			rom_name(nm, n);
		else
			memcpy(nm, "Android", 8);
		snprintf(d, 32, "start %s", nm);
		*(char **)(st + B_ROMN) = d + 6;
		if (CR())
			CR()->act = n;
		snprintf(d + 32, 32, "partition table problem");
	}
#else
	if (gpt_open(g))
		snprintf(d + 32, 32, "partition table problem");
#endif
	else {
		for (i = 0; i < g->nrom; i++)
			n += g->rom[i].state == R_READY;
		rom_name(nm, g->active);
		snprintf(d, 32, "start %s", nm);
		snprintf(d + 32, 32, "%u installed", n);
		*(char **)(st + B_DESC(0)) = d;
		*(char **)(st + B_ROMN) = d + 6;
#ifdef MORPHEUS_DEV
		if (CR())
			CR()->act = g->active;
#endif
	}
	*(char **)(st + B_DESC(ROMSEL)) = d + 32;
	gpt_close(g);
	free(g);
}

/* POWER, or 10 s without a key */
static void wait_some(void)
{
	u32 t = cur_ms();
	wait_release();
	while (cur_ms() - t < 10000 && !detect_key(2)) {
		wdt_kick();
		udelay(20000);
	}
}

#ifdef MORPHEUS_DEV
#include "heal.c"
#endif

/* before the menu and before a normal boot: an interrupted table write is finished or undone here */
void rom_early(u8 *st)
{
	struct gpt *g = malloc(sizeof(*g));
	const char *e;
	char nm[RN(8)], l[RT(40)];
	int r, y;
	(void)st;
	if (!g)
		return;
#ifdef MORPHEUS_DEV
	/* the page header reads the ROM name and texts from here; menu_probe clears them only later: until now this was whatever the stack held */
	memset(st + B_DESC(0), 0, B_ROMN + 16 - B_DESC(0));
#endif
	e = gpt_open(g);
	if (g->mem && !g->pri_ok && !g->bak_ok) {
		lk_printf("[Morpheus] both partition tables are damaged\n");
		if (m_gsetup()) {
#ifdef MORPHEUS_DEV
			lang_on(1);
#endif
			m_info();
			trouble("PARTITION TABLE PROBLEM", "Both copies of the table are damaged.",
				"Android may not start. Use fastboot.");
			wait_some();
		}
		goto out;
	}
	r = gpt_repair(g);
#ifdef MORPHEUS_DEV
	if (!r) {
		char m[96];
		if (g->mem && !(g->pri_ok && g->bak_ok && g->same)) {   /* gpt_repair wrote the backup copy again: look at both as they are now */
			gpt_close(g);
			gpt_open(g);
		}
#ifdef MORPHEUS_PUB
		r = g->mem ? heal_start(g, m, 0) : 0;
		if (r != 2 && r != 3)
			goto out;
#else
		r = g->mem ? heal_start(g, m, 1) : 0;
		if (r != 1 && r != 2)
			goto out;
#endif
		if (m_gsetup()) {
			lang_on(1);
			m_info();
			anim_begin(st);
			wait_release();
#ifdef MORPHEUS_PUB
			if (r == 3 && (!heal_fix_ask() || (r = heal_start(g, m, 1)) != 1)) {
				if (r != 3)
					ui_msg("Not repaired", m, "Nothing else was changed.", 1);
				r = 0;
			}
#endif
			if (r == 1)
				heal_done(0, g->moved);
			else if (r == 2)
				heal_ask(g);
			anim_end(0);
			m_grestore();           /* the menu sets the display up again */
		}
		if (r == 1)
			rom_restart();
		goto out;
	}
#endif
	if (!r)
		goto out;
	lk_printf("[Morpheus] main partition table repaired: %s\n", r > 0 ? "ok" : "FAILED");
	if (r < 0)
		goto out;                       /* lk and Android may still start from the backup copy */
	if (m_gsetup()) {
#ifdef MORPHEUS_DEV
		lang_on(1);
#endif
		m_info();
		page(T_SELROM, "POWER: continue");
		y = section(Y_TOP, "PARTITION TABLE REPAIRED", 0);
		m_text(72, y, "The last change was interrupted.", 2, C_ITEM, 0);
		m_text(72, y + 48, "The table was restored from its backup.", 2, C_ITEM, 0);
		m_text(72, y + 96, "The phone restarts now.", 2, C_ITEM, 0);
		y = section(y + 144 + 64, "LOG", 1);
		logl(y, 1, "Main table: checksum wrong", C_ITEM);
		logl(y + 48, 0, "Backup table: valid", C_ITEM);
		logl(y + 96, 0, "Main table rewritten, read back", C_ITEM);
		if (!e) {
			rom_name(nm, g->active);
			snprintf(l, sizeof(l), "Active ROM: %s", nm);
			logl(y + 144, 3, l, C_ITEM);
		}
		m_flush();
		wait_some();
	}
	rom_restart();                          /* lk read the damaged table */
out:
	gpt_close(g);
	free(g);
#ifdef PANEL_W
	scr_unmap(st);
#endif
}

/* ---------- fastboot oem rom list | select <n> ---------- */
static void no_step(void *ctx, int step) { (void)ctx; (void)step; }

#ifdef MORPHEUS_REL
int get_vbat(void);                     /* lk 0x16cc0 */
#define BATT_30 3794                    /* mV; BATT_MV in morpheus_layout.py */
/* lk cuts an answer line to 59 characters */
static void fb_info(struct gpt *g, struct rom *r, char *msg)
{
	static const char *const what[] = { "ready", "empty", "incomplete" };
	char nm[40], t[16];
	u64 n = 0;
	int b, k;
	rom_name(nm, r->num);
	snprintf(msg, 96, "%u: %s, %s", r->num, nm, r->num == g->active ? "active" : what[r->state]);
	fastboot_info(msg);
	for (b = 0; b < NBASE; b++) {
		k = rom_part(g, r, b, nm, &n);
		if (n < GB)
			snprintf(t, sizeof(t), "%u MB", (u32)(n >> 20));
		else
			gb_txt(t, n);
		if (k < 0)
			snprintf(msg, 96, "   %s: MISSING", nm);
		else
			snprintf(msg, 96, "   %s: %s, %s", nm, t, k ? "has content" : "empty");
		fastboot_info(msg);
	}
}

static const char *card_fat(char *msg)          /* is there a card the split could use? */
{
	struct vol v;
	u8 *b = malloc(64u << 10);
	u32 mb;
	const char *e = b ? sd_start(&mb, msg) : "out of memory";
	if (!e) {
		e = vol_open(&v, b);
		if (!e)
			vol_close(&v);
	}
	sd_hw_off();
	if (b)
		free(b);
	return e;
}

static void fb_check(struct gpt *g, char *msg)
{
	const char *e = rom_usable(g), *c;
	char cm[96];
	int mv = get_vbat(), lv = batt_level();
	snprintf(msg, 96, "tables + slot: %s", e ? e : "ok");
	fastboot_info(msg);
	if (lv < 0)
		snprintf(msg, 96, "battery: %d.%02d V, level not known", mv < 0 ? 0 : mv / 1000, mv < 0 ? 0 : mv % 1000 / 10);
	else
		snprintf(msg, 96, "battery: %d %%, %d.%02d V, %s", lv, mv < 0 ? 0 : mv / 1000, mv < 0 ? 0 : mv % 1000 / 10, charging() ? "charging" : batt_low() ? "low: better charge first" : "ok");
	fastboot_info(msg);
	c = card_fat(cm);
	snprintf(msg, 96, "SD card: %s", c ? c : "ok");
	fastboot_info(msg);
	if (g->nrom > 1)
		snprintf(msg, 96, "split: already done, %u extra ROMs", g->nrom - 1);
	else
		snprintf(msg, 96, "split: %s", e || c ? "NOT possible now" : "possible (erases Main's data)");
	fastboot_info(msg);
}

static int fb_more(struct gpt *g, const char *arg, char *msg, const char **e)  /* 0 = not one of these */
{
	static const char *const help[] = {
		"list              ROMs, sizes, empty space", "info [n]          partitions of a ROM",
		"check             is the phone ready for a split?", "select <n>        switch to ROM n, restarts",
		"wipe <n> yes      factory reset: erases ROM n's data", "erase <n> yes     empties ROM n, keeps its space",
		"savetable         partition table to the SD card",
#ifdef MORPHEUS_DEV
		"repair [yes]      fix flashinfo past the table end",
		"heal [keep|undo]  table against the last good one",
#endif
	};
	int all = !neq(arg, "erase ", 6);
	char nm[16];
	u32 i, n, mb;
	if (streq(arg, "help")) {
		for (i = 0; i < sizeof(help) / sizeof(help[0]); i++)
			fastboot_info(help[i]);
	} else if (streq(arg, "info")) {
		for (i = 0; i < g->nrom; i++)
			fb_info(g, &g->rom[i], msg);
	} else if (!neq(arg, "info ", 5) && arg[5] >= '1' && arg[5] <= '9' && !arg[6]) {
		struct rom *r = rom_get(g, (u32)(arg[5] - '0'));
		if (r)
			fb_info(g, r, msg);
		else
			*e = "no such ROM";
	} else if (streq(arg, "check")) {
		fb_check(g, msg);
	} else if (streq(arg, "savetable")) {
		*e = sd_start(&mb, msg);
		if (!*e)
			*e = gpt_save_sd(g, nm, msg);
		sd_hw_off();
		if (!*e) {
			snprintf(msg, 96, "saved as MORPHEUS/%s", nm);
			fastboot_info(msg);
		}
	} else if (all || !neq(arg, "wipe ", 5)) {
		const char *a = arg + (all ? 6 : 5);
		n = (u32)(*a - '0');
		if (n < 1 || n > 9 || (a[1] && !streq(a + 1, " yes")))
			*e = all ? "usage: oem rom erase <number> yes" : "usage: oem rom wipe <number> yes";
		else if (!a[1])
			*e = all ? "erases this whole ROM: add yes to confirm" : "erases this ROM's data: add yes to confirm";
		else
			*e = rom_clear(g, n, all);
#ifdef MORPHEUS_DEV
		if (!*e && all && a[1])
			rom_forget(n);
#endif
	} else
		return 0;
	return 1;
}
#endif

#ifdef MORPHEUS_DEV
/* oem rom repair [yes]: the end of the table as written by some PC tools (gpt_fix_end); without yes nothing is written */
static const char *fb_repair(struct gpt *g, int yes, char *msg)
{
	char nm[16];
	u32 mb;
	int k = gpt_fix_end(g, 0, msg);
	if (k < 0)
		return msg;
	fastboot_info(msg);
	if (!k)
		return 0;
	if (!yes) {
		fastboot_info("nothing moves, data stays; nothing written yet");
		fastboot_info("to write it: oem rom repair yes");
		return 0;
	}
	if (!sd_start(&mb, msg) && !gpt_save_sd(g, nm, msg))
		snprintf(msg, 96, "old table saved as MORPHEUS/%s", nm);
	else
		snprintf(msg, 96, "no SD card: old table not saved (numbers above)");
	sd_hw_off();
	fastboot_info(msg);
	if (gpt_fix_end(g, 1, msg) < 0)
		return msg;
	fastboot_info(msg);
	fastboot_info("repaired, restarting");      /* lk's own copy of the table is old now */
	fastboot_okay("");
	rom_restart();
	return 0;
}
#endif

#ifdef MORPHEUS_DEV
/* oem rom heal [keep]: is the table the last good one; keep = the table as it is now becomes the good one */
static const char *fb_heal(struct gpt *g, int keep, char *msg)
{
	static const char *const t[] = { "no good table recorded yet", "table: as recorded", "table: names changed since the record", 0 };
	heal_look(g);
	if (keep) {
		if (g->bad)
			return g->bad;
		if (!g->pri_ok || !g->bak_ok || !g->same)
			return "table copies damaged or different: restart first";
		if (heal_keep(g))
			return "can't write the record";
		heal_look(g);
	}
	if (g->rec == 3)
		snprintf(msg, 96, "table: %u partitions moved, not by Morpheus", g->moved);
	else
		snprintf(msg, 96, "%s", t[g->rec]);
	fastboot_info(msg);
	snprintf(msg, 96, "records: lk_a %s, lk_b %s", g->recok & 1 ? "ok" : "no", g->recok & 2 ? "ok" : "no");
	fastboot_info(msg);
	if (g->rec == 3)
		fastboot_info("all ROMs start fine? then: oem rom heal keep");
	return 0;
}
#endif

int rom_fb(const char *arg, char *msg)
{
	struct gpt *g = malloc(sizeof(*g));
	const char *e = g ? gpt_open(g) : "out of memory";
	char nm[RN(8)], a[16], b[16];
	u32 i;
#ifdef MORPHEUS_DEV
	lang_on(0);
#endif
#ifdef MORPHEUS_DEV
	if (g && (streq(arg, "repair") || streq(arg, "repair yes"))) {
		e = fb_repair(g, arg[6] != 0, msg);  /* also on a table gpt_open did not accept: that is what it repairs */
		goto out;
	}
#endif
#ifdef MORPHEUS_DEV
	if (g && g->mem && (g->pri_ok || g->bak_ok) && (streq(arg, "heal") || streq(arg, "heal keep") || streq(arg, "heal undo"))) {
		if (arg[4] && arg[5] == 'u') {
			e = heal_back(g, 1);
			if (e)
				goto out;
			fastboot_info("the kept table is back, restarting");
			fastboot_okay("");
			rom_restart();
			goto out;
		}
		e = fb_heal(g, arg[4] != 0, msg);
		goto out;
	}
#endif
	if (e)
		goto out;
	if (streq(arg, "list") || streq(arg, "init")) {
		for (i = 0; i < g->nrom; i++) {
			struct rom *r = &g->rom[i];
			rom_name(nm, r->num);
			gb_txt(a, r->sys);
			gb_txt(b, r->data);
			snprintf(msg, 96, "%u: %s, %s, system %s, data %s", r->num, nm, r->num == g->active ? "active" :
				 r->state == R_READY ? "ready" : r->state == R_EMPTY ? "empty" : "incomplete", a, b);
			fastboot_info(msg);
		}
		gb_txt(a, blk_b(g->gap_len));
		snprintf(msg, 96, "empty space: %s; tables: %s", a, g->pri_ok && g->bak_ok && g->same ? "ok" : "NOT ok");
		fastboot_info(msg);
	} else if (!neq(arg, "select ", 7) && arg[7] >= '1' && arg[7] <= '9' && !arg[8]) {
		e = rom_select(g, (u32)(arg[7] - '0'), no_step, 0);
		if (!e) {                       /* lk's own copy of the table is old now: no more commands, restart */
			fastboot_info("switched, restarting");
			fastboot_okay("");
			rom_restart();
		}
	} else
#ifdef MORPHEUS_REL
	if (!fb_more(g, arg, msg, &e))
		e = "unknown: see oem rom help";
out:
	if (e && e != msg)
#else
		e = "usage: oem rom list | select <number>";
out:
	if (e)
#endif
		snprintf(msg, 96, "%s", e);
	if (g) {
		gpt_close(g);
		free(g);
	}
	return !!e;
}

#ifdef MORPHEUS_DEV
#include "dev.c"
#endif
