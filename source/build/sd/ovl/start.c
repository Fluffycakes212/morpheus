/* Developer build / 2.2: what happens before the menu, and the page in front of ROMs. Included by dev.c after roms.c.
 *  - Tools > Show Morpheus (design/proposed 2/show_*.png): cfg.show 0 only after a crash (default), 1 always, 2 always hidden.
 *  - an extra ROM that fails 3 times -> Main. Seen by time, nothing is asked from Android: at each normal start the clock is written down (misc
 *    +0x3fe0 "MORPHFST"); back here within FST_S seconds = that start failed. Opening the menu with the buttons starts the count again.
 *    Not seen: a ROM that hangs without restarting, and every start when the phone's clock stands still.
 *  - the page in front of ROMs (design/suggested/roms-warning/warning_page.png): every time ROMs is opened. */
#define MISC_FST 0x3fe0
#define FST_S 180
#define FST_N 3
struct fst { char magic[8]; u32 rom, n; long t; u32 pad, crc; };
_Static_assert(sizeof(struct fst) == 32 && MISC_FST + sizeof(struct fst) <= 0x4000, "start record");

static int fst_get(struct fst *f)               /* 1 = a good record */
{
	return !misc_io(MISC_FST, f, sizeof(*f), 0) && !neq(f->magic, "MORPHFST", 8) && f->crc == crc32(f, 28);
}
static void fst_put(u32 rom, u32 n, long t)     /* t 0: no start is being watched */
{
	struct fst f;
	memset(&f, 0, sizeof(f));
	memcpy(f.magic, "MORPHFST", 8);
	f.rom = rom;
	f.n = n;
	f.t = t;
	f.crc = crc32(&f, 28);
	misc_io(MISC_FST, &f, sizeof(f), 1);
}

static void fst_clear(void)                     /* writes only when there is something to forget */
{
	struct fst f;
	if (fst_get(&f) && (f.n || f.t))
		fst_put(0, 0, 0);
}

/* the kernel starts now (event 7). Main is not watched: there is nothing to go back to */
static void fst_start(void)
{
	struct fst f;
	int y, k = fst_get(&f);
	u32 rom = CR() && CR()->act ? CR()->act : rom_active();
	long t = rtc_read(&y);
	if (boot_mode() || rom < 2 || on_b()) {
		fst_clear();
		return;
	}
	fst_put(rom, k && f.rom == rom ? f.n : 0, t);
	{
		struct tryr r;
		if (try_get(&r) && r.rom == rom && !r.state)
			try_put(rom, 1, r.zip);         /* asked about it when the menu is opened next */
	}
}

/* the menu's start: how often the ROM in use failed in a row now */
static u32 fst_look(void)
{
	struct fst f;
	int y;
	long t = rtc_read(&y);
	u32 rom = CR() ? CR()->act : 0;
	if (!fst_get(&f) || !f.t)
		return 0;
	f.n = f.rom == rom && rom > 1 && t >= f.t && t - f.t < FST_S ? f.n + 1 : 0;
	fst_put(f.rom, f.n, 0);                         /* this start is counted; the next kernel start is watched again */
	lk_printf("[Morpheus] ROM %u: %u short starts in a row\n", f.rom, f.n);
	return f.n;
}

static void fst_step(void *ctx, int step) { (void)ctx; (void)step; }

/* the page after FST_N short starts: Main by itself after 15 s, any key or touch stops that. Returns when the user stays on this ROM */
static void fst_page(void)
{
	struct gpt *g = malloc(sizeof(*g));
	struct rom *mn;
	char nm[RN(8)], t[RT(64)], m[RN(8)];
	const char *e = 0;
	int sel = 0, k, run = 1, y, r;
	u32 dl, s, shown = ~0u;
	if (!g)
		return;
	if (gpt_open(g) || !(mn = rom_get(g, 1)) || mn->state != R_READY || g->active < 2)
		goto out;
	rom_name(nm, g->active);
	rom_name(m, 1);
	wait_release();
	y = ui_top("STARTING") + 8;
	ui_foot("VOL: move   POWER: select");
	snprintf(t, sizeof(t), "%s does not start", nm);
	clip(XL, y, t, 3, C_WARN, XR - XL);
	snprintf(t, sizeof(t), "It restarted %u times within a few minutes.", FST_N);
	m_text(XL, y + 84, t, 2, C_ITEM, 0);
	m_text(XL, y + 130, "Its apps and data stay as they are.", 2, C_BATT, 0);
	m_fill(60, y + 186, W - 120, 3, C_FRAME);
	y += 216;
	r = y + 2 * 126 + 24;
	dl = cur_ms() + 15000;
	for (;;) {
		zreset();
		zrow(y, 112, !sel, C_BLUE, 0);
		snprintf(t, sizeof(t), "Go back to %s", m);
		clip(XL + 20, y + 10, t, 3, sel ? C_ITEM : C_WHITE, XR - XL - 40);
		m_text(XL + 20, y + 68, "Switches the ROM, then restarts", 2, sel ? C_LABEL : C_WHITE, 0);
		zrow(y + 126, 112, sel, C_BLUE, 0);
		snprintf(t, sizeof(t), "Stay on %s", nm);
		clip(XL + 20, y + 136, t, 3, sel ? C_WHITE : C_ITEM, XR - XL - 40);
		m_text(XL + 20, y + 194, "Opens the menu", 2, sel ? C_WHITE : C_LABEL, 0);
		m_flush();
		for (k = -1; k < 0;) {
			wdt_kick();
			k = key_poll();
			if (k < 0)
				key_wait();
			if (!run)
				continue;
			if (k >= 0) {
				run = 0;
				m_fill(60, r - 4, W - 120, 44, C_BG);
				break;
			}
			s = (int)(dl - cur_ms()) > 0 ? (dl - cur_ms() + 999) / 1000 : 0;
			if (s != shown) {
				shown = s;
				snprintf(t, sizeof(t), "Back to %s in %us. Any key stops this.", m, s);
				m_fill(60, r - 4, W - 120, 44, C_BG);
				clip(XL, r, t, 2, C_ITEM, XR - XL);
				m_flush();
			}
			if (!s)
				k = 2;
		}
		if (k == 0 || k == 1)
			sel = !sel;
		else if (k == 2)
			break;
	}
	fst_put(0, 0, 0);
	if (sel)
		goto out;
	m_fill(60, r - 4, W - 120, 44, C_BG);
	m_text(XL, r, "Switching ...", 2, C_ITEM, 0);
	m_flush();
	e = rom_select(g, 1, fst_step, 0);
	lk_printf("[Morpheus] ROM %u failed %u times: back to Main: %s\n", g->active, FST_N, e ? e : "ok");
	if (!e)
		rom_restart();
	run = 0;
	ui_msg("Not switched", e, "Pick a ROM in the menu.", 1);
out:
	gpt_close(g);
	free(g);
}

/* ---------- Tools > Show Morpheus ---------- */
static const char *const show_nm[3] = { "after a crash", "always", "hidden" };
static int show_mode(void) { struct cfgram *r = CR(); return r && (r->c.show & 3) < 3 ? r->c.show & 3 : 0; }
static void show_page(void)
{
	struct cfgram *r = CR();
	struct pgs *p;
	int id = -1, m;
	while (r && (p = pg_new())) {
		m = show_mode();
		if (id < 0)
			id = 1 + m;
		prow(p, "< Back", 0, 0, 0);
		phead(p, "WHEN THE PHONE STARTS");
		prow(p, "Always", "The menu opens at every start", m == 1 ? "ON" : "", 2);
		prow(p, "Only after a crash", "Else the start screen, Android after 5 s", !m ? "ON" : "", 1);
		prow(p, "Always hidden", "Only the phone's logo, also after a crash", m == 2 ? "ON" : "", 3);
		prule(p);
		ptext(p, "Volume down + POWER at the start opens Morpheus", C_ITEM);
		ptext(p, "in every mode, also when it is hidden.", C_ITEM);
		ptext(p, "Hidden: Android starts after 2 s.", C_LABEL);
		id = pg_run("TOOLS  >  SHOW MORPHEUS", p, id);
		free(p);
		if (!id)
			return;
		r->c.show = (u8)((r->c.show & ~3) | (id - 1));
		save_msg();
	}
}

/* ---------- in front of ROMs ---------- */
static void pbul(struct pgs *p, const char *a, const char *b, const char *b2, int c)
{
	padd(p, PE_DOT, a, 0, 0, -1)->c = (u8)c;
	padd(p, PE_SUBT, b, 0, 0, -1);
	if (b2)
		padd(p, PE_SUBT, b2, 0, 0, -1);
}
__attribute__((noinline)) static int warn_page(void)    /* 1 = go on to ROMs */
{
	struct pgs *p = pg_new();
	int id;
	if (!p)
		return 1;
	ptitle(p, "Using more than one ROM", C_ITEM);
	padd(p, PE_BAND, "THIS IS OPTIONAL", 0, 0, -1);
	padd(p, PE_BOXT, "For everyday use, one Android is enough.", 0, 0, -1)->c = C_WHITE;
	padd(p, PE_BOXT, "You can leave this page. Back up and Restore are also in", 0, 0, -1);
	padd(p, PE_BOXT, "Tools > Card (they save the system, not apps, photos).", 0, 0, -1);
	padd(p, PE_BEND, 0, 0, 0, -1);
	padd(p, PE_BOXH, "MORPHEUS IS NEW", 0, 0, -1)->sub = 1;
	padd(p, PE_BOXT, "There are few or no guides yet: read this page first.", 0, 0, -1)->sub = 1;
	padd(p, PE_BOXT, "It is one of the few boot managers for MediaTek phones.", 0, 0, -1)->sub = 1;
	padd(p, PE_BOXT, "It runs before Android and recovery, so this menu", 0, 0, -1)->sub = 1;
	padd(p, PE_BOXT, "still opens when they are broken.", 0, 0, -1)->sub = 1;
	padd(p, PE_BEND, 0, 0, 0, -1)->sub = 1;
	ptext(p, "YOU CAN", C_BATT);
	pbul(p, "Update or install a ROM from Morpheus", "Use the full ROM zip. Small OTA files do not work.", 0, C_BATT);
	pbul(p, "Try a new ROM in ROM 2 first", "It has its own apps and data. Main stays as it is.", 0, C_BATT);
	pbul(p, "Back up and restore each ROM", "On the SD card. Do it before every update.", 0, C_BATT);
	pbul(p, "Switch between ROMs at any time", "Each ROM keeps its own apps and data.", 0, C_BATT);
	pbul(p, "Use apps, root and modules as usual", "They belong to the ROM in use.", 0, C_BATT);
	prule(p);
	ptext(p, "DO NOT", C_WARN);
	pbul(p, "Use Android's own system update", "It can remove this menu or start the wrong slot.", "Turn off automatic updates in every ROM.", C_WARN);
	pbul(p, "Flash ROM zips in recovery", "They can replace Morpheus and the ROM in use.", 0, C_WARN);
	pbul(p, "Flash from the PC without checking the target", "boot_a, super and userdata are always the ROM in use.", 0, C_WARN);
	pbul(p, "Write a new partition table with a PC tool", "The other ROMs can become unreachable.", 0, C_WARN);
	prule(p);
	prow(p, "< Back", "Keep using one Android", 0, 0);
	prow(p, "I understand", "Open ROMs", ">", 1);
	id = pg_run("MENU  >  ROMS", p, 0);
	free(p);
	return id == 1;
}

/* ---------- after a zip was tried in another ROM (design/suggested/last-two/A3.png) ---------- */
static const char *try_drop(struct gpt *g, u32 num)     /* ROM num is empty again; 0 = done */
{
	char nm[16], msg[96];
	const char *e = 0;
	u32 mb;
	if (g->active == num) {
		if (!sd_start(&mb, msg))
			gpt_save_switch(g, nm, msg);    /* a safety copy, like before every switch */
		sd_hw_off();
		e = rom_select(g, 1, fst_step, 0);
		if (e)
			return e;
		gpt_close(g);
		e = gpt_open(g);
		if (e)
			return e;
	}
	return rom_clear(g, num, 1);
}

static int try_page(u8 *st)                     /* -1 nothing to ask, 0 = to the menu, 0x100 | boot mode */
{
	struct tryr t;
	struct gpt *g;
	struct rom *r;
	struct pgs *p;
	char nm[RN(0)], w[RT(48)];
	int id = 1, act = -1, sw;
	if (!try_get(&t) || !t.state)
		return -1;
	g = malloc(sizeof(*g));
	if (!g)
		return -1;
	if (gpt_open(g))
		goto out;
	r = rom_get(g, t.rom);
	if (!r || (r->state != R_READY && t.rom != g->active)) {        /* deleted or emptied since */
		try_put(0, 0, "");
		goto out;
	}
	act = 0;
	rom_name(nm, t.rom);
	while (!act && (p = pg_new())) {
		prow(p, "< Back", 0, 0, 0);
		pkv(p, "Tried in", pcpy(p, nm), C_ITEM);
		pkv(p, "Zip", t.zip, C_ITEM);
		prule(p);
		ptitle(p, "Did it work well?", C_ITEM);
		prow(p, "Install it in Main", "Keeps apps and data. Backup first", ">", 1);
		snprintf(w, sizeof(w), "Start %s again", nm);
		prow(p, "Keep trying", pcpy(p, w), 0, 2)->sub = t.rom == g->active ? TWO : 0;
		snprintf(w, sizeof(w), "Remove it from %s", nm);
		{
			struct pe *e = prow(p, pcpy(p, w), "", 0, 3);
			snprintf(w, sizeof(w), "%s is emptied, the phone restarts", nm);
			e->b = t.rom == g->active ? pcpy(p, w) : "Main stays as it is";
			e->c = C_WARN;
		}
		prule(p);
		ptext(p, "Seen when you open Morpheus after the try.", C_LABEL);
		id = pg_run("UPDATE  >  AFTER THE TRY", p, id);
		free(p);
		if (!id)
			break;
		if (id == 1) {
			act = zip_page_(st, g, 1, t.zip);
			break;
		}
		if (id == 2) {
			if (t.rom == g->active)
				act = ACT_NORMAL;
			else
				do_switch(g, t.rom);
			continue;
		}
		{
			const char *l[2] = { w, "Main is not touched." };
			const char *e;
			snprintf(w, sizeof(w), "Erases %s and its data.", nm);
			sw = g->active == t.rom;
			if (low_batt(st) || !ask("Remove it?", l, 2, "Remove", C_RED))
				continue;
			ui_top("UPDATE  >  AFTER THE TRY");
			ui_foot("Do not turn the phone off");
			m_text(XL, 382, "Removing ...", 2, C_ITEM, 0);
			m_flush();
			e = try_drop(g, t.rom);
			if (!e)
				try_put(0, 0, "");
			ui_msg(e ? "Not removed" : "Removed", e ? e : sw ? "Main is used again." : "Main stays as it is", sw ? "The phone restarts now." : 0, e != 0);
			if (sw)
				rom_restart();
			break;
		}
	}
out:
	gpt_close(g);
	free(g);
	return act;
}

/* ---------- Tools > Card > Partition table (design/suggested/last-two/B*.png) ---------- */
static void tbl_when(char *o, u32 n, u32 w)     /* FAT date << 16 | time -> "23 Dec 06:40" */
{
	u32 mo = w >> 21 & 15;
	(snprintf)(o, n, "%u %s %02u:%02u", w >> 16 & 31, monab[lang_now()][(mo ? mo - 1 : 0) % 12], w >> 11 & 31, w >> 5 & 63);
}

static u32 tbl_diff(struct pgs *p, struct gpt *g, const u8 *o, u32 n)   /* what changes when the copy is put back; p 0 = only counts */
{
	u32 i, j, c = 0;
	char t[RT(48)], s[16], nm[40];
	for (i = 0; i < n + g->n; i++) {
		int gone = i >= n;                      /* second round: entries the copy does not have */
		const u8 *a = gone ? g->ent + 128 * (i - n) : o + 128 * i, *l = gone ? o : g->ent, *b = 0;
		u32 m = gone ? n : g->n;
		if (!ent_lba(a, 0) && !ent_lba(a, 1))
			continue;
		for (j = 0; j < m && !b; j++)           /* the same partition: by its own number, else by its name */
			if (!neq(a + 16, l + 128 * j + 16, 16))
				b = l + 128 * j;
		for (j = 0; j < m && !b; j++)
			if (!neq(a + 56, l + 128 * j + 56, 72))
				b = l + 128 * j;
		if (gone) {
			if (b)
				continue;
			snprintf(t, sizeof(t), "is removed");
		} else if (!b)
			snprintf(t, sizeof(t), "comes back");
		else {
			u64 a0 = ent_lba(a, 0), a1 = ent_lba(a, 1), b0 = ent_lba(b, 0), b1 = ent_lba(b, 1);
			if (a0 != b0) {
				blk_txt(s, a0 > b0 ? a0 - b0 : b0 - a0);
				snprintf(t, sizeof(t), a0 > b0 ? "starts %s later" : "starts %s earlier", s);
			} else if (a1 != b1) {
				blk_txt(s, a1 > b1 ? a1 - b1 : b1 - a1);
				snprintf(t, sizeof(t), a1 > b1 ? "ends %s later" : "ends %s earlier", s);
			} else if (neq(a + 56, b + 56, 72)) {
				for (j = 0; j < 20 && (nm[j] = (char)a[56 + 2 * j]); j++)
					;
				nm[j] = 0;
				snprintf(t, sizeof(t), "will be %s", nm);
				a = b;
			} else
				continue;
		}
		if (c++ >= 8 || !p)
			continue;
		for (j = 0; j < 17 && (nm[j] = (char)a[56 + 2 * j]); j++)
			;
		nm[j] = 0;
		pkv(p, pcpy(p, nm), pcpy(p, t), C_WARN);
	}
	if (c > 8 && p) {
		snprintf(t, sizeof(t), "and %u more", c - 8);
		ptext(p, pcpy(p, t), C_WARN);
	}
	return c;
}

static void table_page(u8 *st)
{
	struct gpt *g = malloc(sizeof(*g));
	struct tcopy c = { 0, 0, 0 };
	struct pgs *p;
	char msg[96], t[RT(64)], w[24];
	const char *e;
	u32 mb, n;
	int id, bad;
	if (!g)
		return;
	gpt_open(g);
	ui_top("CARD  >  PARTITION TABLE");
	ui_foot("Please wait");
	m_text(XL, Y_TOP + 10, "Reading the card ...", 2, C_LABEL, 0);
	m_flush();
	e = !g->dev ? "can't read the storage" : !sd_present() ? "no SD card" : sd_start(&mb, msg) ? "the card does not answer" : table_load(g, &c);
	sd_hw_off();
	p = pg_new();
	if (!p)
		goto out;
	if (e) {
		prow(p, "< Back", 0, 0, 0);
		ptitle(p, "This copy can not be used", C_WARN);
		pkv(p, "Copy", "MORPHEUS/TABLE.BIN", C_ITEM);
		pkv(p, "Reason", e, C_WARN);
		ptext(p, "Nothing was written.", C_BATT);
		prule(p);
		ptext(p, "Morpheus saves the table on the card by itself,", C_LABEL);
		ptext(p, "at the next start after it changed.", C_LABEL);
		pg_run("CARD  >  PARTITION TABLE", p, 0);
		free(p);
		goto out;
	}
	tbl_when(w, sizeof(w), c.when);
	prow(p, "< Back", 0, 0, 0);
	snprintf(t, sizeof(t), "MORPHEUS/TABLE.BIN, %s", w);
	pkv(p, "Copy", pcpy(p, t), C_ITEM);
	pkv(p, "Phone", "this phone", C_BATT);
	pkv(p, "Copy check", "complete, not damaged", C_BATT);
	prule(p);
	phead(p, "WHAT CHANGES");
	p->kvx = 360;
	n = g->mem && (g->pri_ok || g->bak_ok) ? tbl_diff(p, g, c.t + LBA, c.n) : 1;
	if (!g->mem || (!g->pri_ok && !g->bak_ok))
		pkv(p, "Table now", "damaged: it can't be compared", C_WARN);
	else if (!n)
		ptext(p, "Nothing: the table is still the same.", C_BATT);
	bad = !g->mem || heal_marks(g, c.t + LBA, c.n) < 3;                        /* boot, vendor_boot and super must be where the copy says */
	prule(p);
	ptext(p, "Only the table is written, not your data.", C_ITEM);
	ptext(p, "If a partition was really moved, its data can", C_WARN);
	ptext(p, "become unreadable. The table of now is saved first.", C_WARN);
	prow(p, "Cancel", 0, 0, 0);
	{
		struct pe *q = prow(p, "Put it back", !n ? "Not needed" : bad ? "Your system is not at these places" : on_b() ? "Only from slot a" :
				    "Then the phone restarts", 0, 1);
		q->c = C_WARN;
		q->grey = !n || bad || on_b();
	}
	id = pg_run("CARD  >  PARTITION TABLE", p, 0);
	free(p);
	if (id != 1)
		goto out;
	if (batt_low()) {
		if (!batt_go("the table can be left half written.", 0))
			goto out;
	} else {
		static const char *const l[2] = { "The partition table is written now.", "Then the phone restarts." };
		if (ui_ask("Put it back now?", l, 2, "Put it back", 2) != 1)
			goto out;
	}
	ui_top("CARD  >  PARTITION TABLE");
	ui_foot("Do not turn the phone off");
	m_text(XL, 382, "Writing the partition table ...", 2, C_ITEM, 0);
	m_flush();
	e = sd_start(&mb, msg) ? "the card does not answer" : gpt_save_sd(g, w, msg);
	sd_hw_off();
	if (e) {
		ui_msg("Nothing was written", "The table of now could not be saved first:", e, 1);
		goto out;
	}
	e = table_put(g, &c);
	if (!e) {
		heal_done(1, 0);
		rom_restart();
	}
	ui_msg("Not put back", e, "Do not restart. Try it again.", 1);
out:
	if (c.t)
		free(c.t);
	gpt_close(g);
	free(g);
}
