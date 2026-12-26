/* Developer build: one page per ROM + tidy Tools (design/roms_preview.py -> r4_*.png).
 * Main menu: Start <ROM> / ROMs / Recovery / Fastboot / Tools / Power. ROMs = the list + Add a ROM + Saved backups; a ROM's page
 * holds everything for it (start, boot once, flash, boot options, back up, restore, other slot, name, wipe, delete). Included
 * by dev.c after the screens it calls. */

/* ---------- a page: rows (name, help, value on the right), headings, key / value lines, text lines, rules ---------- */
enum { PE_ROW, PE_HEAD, PE_KV, PE_TEXT, PE_RULE, PE_TITLE,
       PE_BAND, PE_BOXH, PE_BOXT, PE_BEND, PE_DOT, PE_SUBT };    /* start.c warn_page: a framed box (band = filled heading, e->sub 1 = thin frame), dot + text, text under it */
struct pe { u8 k, c, sub, grey; int id; const char *a, *b, *v; };
#define PE_MAX 44
#define PRW 112                         /* a row with a help line */
#define PRW1 92                         /* a row without one */
struct pgs { struct pe e[PE_MAX]; int n, kvx, ys[PE_MAX]; char pool[1800]; u32 pl; };

static const char *pcpy(struct pgs *p, const char *s)
{
	u32 n = slen(s) + 1;
	char *d;
	if (p->pl + n > sizeof(p->pool))
		return "";
	d = p->pool + p->pl;
	memcpy(d, s, n);
	p->pl += n;
	return d;
}

static struct pe *padd(struct pgs *p, int k, const char *a, const char *b, const char *v, int id)
{
	struct pe *e = &p->e[p->n < PE_MAX ? p->n++ : PE_MAX - 1];
	memset(e, 0, sizeof(*e));
	e->k = (u8)k;
	e->a = a;
	e->b = b;
	e->v = v;
	e->id = id;
	return e;
}
static struct pe *prow(struct pgs *p, const char *a, const char *b, const char *v, int id) { return padd(p, PE_ROW, a, b, v, id); }
static void phead(struct pgs *p, const char *a) { padd(p, PE_HEAD, a, 0, 0, -1); }
static void pkv(struct pgs *p, const char *a, const char *b, int c) { padd(p, PE_KV, a, b, 0, -1)->c = (u8)c; }
static void ptext(struct pgs *p, const char *a, int c) { padd(p, PE_TEXT, a, 0, 0, -1)->c = (u8)c; }
static void prule(struct pgs *p) { padd(p, PE_RULE, 0, 0, 0, -1); }
static void ptitle(struct pgs *p, const char *a, int c) { padd(p, PE_TITLE, a, 0, 0, -1)->c = (u8)c; }

/* text cut to w pixels (after translation) */
static void clip(int x, int y, const char *t, int sc, int c, int w)
{
	char b[96];
	const char *s = tr(t);
	int n = w / (CW * sc);
	if (n > 95)
		n = 95;
	if (slen(s) <= (u32)n) {
		(m_text)(x, y, s, sc, c, 0);
		return;
	}
	if (n < 2)
		return;
	memcpy(b, s, (u32)n - 1);
	b[n - 1] = '.';
	b[n] = 0;
	(m_text)(x, y, b, sc, c, 0);
}

static int pe_h(struct pe *e)
{
	switch (e->k) {
	case PE_ROW: return e->b ? PRW : PRW1;
	case PE_HEAD: return 50;
	case PE_RULE: return 34;
	case PE_TITLE: return 70;
	case PE_BAND: return 78;
	case PE_BOXH: return 52;
	case PE_BOXT: return 42;
	case PE_BEND: return 24;
	case PE_DOT: return 52;
	case PE_SUBT: return 38;
	default: return 46;
	}
}

static int pe_sel(struct pe *e) { return e->k == PE_ROW && !e->grey; }

static void pe_draw(struct pgs *p, int i, int on)
{
	struct pe *e = &p->e[i];
	int y = p->ys[i], hh = pe_h(e) - 12, c, vw = 0, arrow = e->v && e->v[0] == '>' && !e->v[1];
	switch (e->k) {
	case PE_ROW:
		if (e->grey)
			m_fill(60, y, W - 120, hh, C_BG);
		else
			zrow(y, hh, on, C_BLUE, is_back(e->a));
		c = on ? C_WHITE : e->grey ? C_SOON : e->c ? e->c : C_ITEM;
		if (e->v && e->v[0])
			vw = arrow ? 74 : (int)slen(tr(e->v)) * CW * 2 + 30;
		clip(XL + 20, y + (e->b ? 10 : (hh - 48) / 2), e->a, 3, c, XR - XL - 40 - vw);
		if (e->b)
			clip(XL + 20, y + 66, e->b, 2, on ? C_WHITE : e->grey ? C_SOON : C_LABEL, XR - XL - 40);
		if (arrow)
			m_text(XR - 44, y + (hh - 48) / 2, ">", 3, on ? C_WHITE : e->grey ? C_SOON : C_LABEL, 0);
		else if (e->v && e->v[0])
			(m_text)(XR - (int)slen(tr(e->v)) * CW * 2, y + (e->b ? 18 : (hh - 32) / 2), tr(e->v), 2, on ? C_WHITE : e->grey ? C_SOON : C_SUB, 0);
		if (!e->grey && e->sub >= TWO)
			ztwo(e->sub - 1);
		break;
	case PE_HEAD:
		m_text(XL, y, e->a, 2, C_SUB, 0);
		break;
	case PE_KV:
		m_text(XL, y, e->a, 2, C_LABEL, 0);
		clip(p->kvx, y, e->b, 2, e->c ? e->c : C_ITEM, XR - p->kvx);
		break;
	case PE_TEXT:
		clip(XL, y, e->a, 2, e->c ? e->c : C_LABEL, XR - XL);
		break;
	case PE_TITLE:
		clip(XL, y + 4, e->a, 3, e->c ? e->c : C_WHITE, XR - XL);
		break;
	case PE_BAND:
		m_fill(60, y, W - 120, 72, C_BATT);
		clip(XL + 14, y + 12, e->a, 3, C_BG, XR - XL - 28);
		m_fill(60, y + 72, 4, 6, C_BATT);
		m_fill(W - 64, y + 72, 4, 6, C_BATT);
		break;
	case PE_BOXH:
	case PE_BOXT:
	case PE_BEND: {
		int t = e->sub ? 2 : 4, q = e->sub ? C_FRAME : C_BATT, h = e->k == PE_BEND ? 8 : e->k == PE_BOXT ? 42 : 52;
		if (e->k == PE_BOXH)
			m_fill(60, y, W - 120, t, q);
		m_fill(60, y, t, h, q);
		m_fill(W - 60 - t, y, t, h, q);
		if (e->k == PE_BEND)
			m_fill(60, y + h - t, W - 120, t, q);
		else
			clip(XL + 14, y + (e->k == PE_BOXH ? 12 : 4), e->a, 2, e->k == PE_BOXH ? C_SUB : e->c ? e->c : C_ITEM, XR - XL - 8);
		break;
	}
	case PE_DOT:
		m_fill(XL, y + 24, 12, 12, e->c);
		clip(XL + 32, y + 14, e->a, 2, C_ITEM, XR - XL - 32);
		break;
	case PE_SUBT:
		clip(XL + 32, y, e->a, 2, C_LABEL, XR - XL - 24);
		break;
	default:
		m_fill(60, y + 4, W - 120, 3, C_FRAME);
	}
}

/* shows the page, returns the id of the chosen row (the Back row has id 0; a back swipe = 0) */
static int pg_run(const char *crumb, struct pgs *p, int want)
{
	int i, y, k, sel = -1, old;
	if (!p->kvx)
		p->kvx = 330;
	{
		int first = -1, back = -1;                      /* the wanted row, else the first one that isn't Back */
		for (i = 0; i < p->n && sel < 0; i++) {
			if (!pe_sel(&p->e[i]))
				continue;
			if (p->e[i].id == want)
				sel = i;
			else if (p->e[i].id && first < 0)
				first = i;
			else if (!p->e[i].id && back < 0)
				back = i;
		}
		if (sel < 0)
			sel = first >= 0 ? first : back;
	}
	y = ui_top(crumb) + 6;
	ui_foot("VOL: move   POWER: select");
	for (i = 0; i < p->n; i++) {
		p->ys[i] = y;
		y += pe_h(&p->e[i]);
	}
	for (i = 0; i < p->n; i++)
		pe_draw(p, i, i == sel);
	m_flush();
	if (sel < 0) {
		wait_end("< Back");
		return 0;
	}
	for (;;) {
		k = get_key();
		if (k == TK_BACK || k == TK_USB)
			return 0;
		if (k == 2)
			return p->e[sel].id;
		if (k != 0 && k != 1)
			continue;
		old = sel;
		do
			sel = (sel + (k ? 1 : p->n - 1)) % p->n;
		while (!pe_sel(&p->e[sel]));
		pe_draw(p, old, 0);
		pe_draw(p, sel, 1);
		m_flush();
	}
}

static struct pgs *pg_new(void)
{
	struct pgs *p = malloc(sizeof(*p));
	if (p)
		memset(p, 0, sizeof(*p));
	return p;
}

/* ---------- facts about a ROM ---------- */
#define OS_HDR 0xf                              /* month 15: only the boot image says so, and a generic kernel says 12 for every ROM */
static u32 rom_os(struct gpt *g, struct rom *r)          /* its build.prop (sysver.c), else the boot header's os_version; 0 = unknown */
{
	char nm[40];
	u64 by;
	u32 h[12], v = 0;
	void *d;
	if (rom_part(g, r, B_SUPER, nm, &by) > 0)
		v = sys_ver(nm, r->num == g->active && slot_suffix()[1] == 'b' ? 'b' : 'a');
	if (v)
		return v;
	if (rom_part(g, r, 0, nm, &by) <= 0)
		return 0;
	d = bio_open_by_label(nm);
	if (!d)
		return 0;
	if (bio_read(d, h, 0, sizeof(h)) == sizeof(h) && !neq(h, "ANDROID!", 8))
		v = h[10] >= 3 ? h[4] : h[11];
	bio_close(d);
	return v >> 25 >= 8 && v >> 25 <= 40 ? (v & ~0xfu) | OS_HDR : 0;
}
static u32 rom_andr(struct gpt *g, struct rom *r)        /* for the lists: the version when it is certain */
{
	u32 v = rom_os(g, r);
	return (v & 0xf) == OS_HDR ? 0 : v >> 25;
}

static void os_txt(char *o, u32 n, u32 v)
{
	u32 y = (v >> 4 & 0x7f) + 2000, m = v & 0xf;
	if (!v)
		snprintf(o, n, "not known");
	else if (m == OS_HDR)
		snprintf(o, n, "%u by the boot image, not certain", v >> 25);
	else if (m >= 1 && m <= 12)
		snprintf(o, n, "%u, patch level %u-%02u", v >> 25, y, m);
	else
		snprintf(o, n, "%u", v >> 25);
}

static void do_delete_rom(u8 *st, struct gpt *g, u32 num);
static int rom_lock(struct gpt *g) { return on_b() && !is_once(); }      /* ROM switching is locked on slot b */

static void name_edit(u32 num)
{
	char cr[40], lab[40], hint[48];
	if (!CR())
		return;
	snprintf(cr, sizeof(cr), "ROMS  >  ROM %u  >  NAME", num);
	snprintf(lab, sizeof(lab), "NAME OF ROM %u", num);
	if (num == 1)
		snprintf(hint, sizeof(hint), "Empty = back to \"Main\".");
	else
		snprintf(hint, sizeof(hint), "Empty = back to \"ROM %u\".", num);
	if (kb_edit(cr, lab, CR()->c.name[num - 1], NAME_LEN, 0, hint, 0)) {
		save_msg();
		rom_probe(ST());
	}
}

/* wipe one ROM's apps and data, then restart */
static void do_wipe(u8 *st, struct gpt *g, u32 num)
{
	static const char *const steps[] = { "Clear its apps and data", "Restart" };
	struct job j = { "WIPING APPS AND DATA", 0, steps, 2, 1, 0, 0 };
	const char *l[3];
	char t[RT(32)], nm[RN(8)], w[RT(48)];
	if (low_batt(st))
		return;
	rom_name(nm, num);
	snprintf(t, sizeof(t), "Wipe %s?", nm);
	snprintf(w, sizeof(w), "All apps, photos and files of %s", nm);
	l[0] = w;
	l[1] = "are erased. This can't be undone.";
	l[2] = "The ROM itself stays installed.";
	if (!ask(t, l, 3, "Wipe", C_RED))
		return;
	j.what = t;
	page(j.title, "Do not turn the phone off");
	job_end(&j, rom_wipe(g, num, job_step, &j));
}

/* the table goes to the SD card first; 0 = go on */
static const char *table_save(struct gpt *g, struct job *j)
{
	char msg[96], nm[16];
	u32 mb;
	const char *e;
	page(j->title, "Do not turn the phone off");
	job_draw(j, 1, 0);
	e = sd_start(&mb, msg);
	if (!e)
		e = gpt_save_sd(g, nm, msg);
	sd_hw_off();
	return e;
}

static int can_change(u8 *st)                   /* battery and card for a change of Main's space */
{
	const char *l[2];
	(void)st;
	if (sd_present())
		return batt_go("the table can be left half written.", 0);
	l[0] = "Insert the SD card first.";
	l[1] = "Nothing was changed.";
	ask("Not now", l, 2, 0, C_RED);
	return 0;
}

static int main_wipe_ok(const char *title)      /* the last question before Main's data goes */
{
	const char *l[4];
	l[0] = "All apps, photos and files on Main";
	l[1] = "are erased. This can't be undone.";
	l[2] = "The Main ROM itself stays installed.";
	l[3] = "The old table goes to the SD card first.";
	return ask(title, l, 4, "Erase", C_RED);
}

static void do_merge(u8 *st, struct gpt *g)
{
	static const char *const steps[] = { "Save the old table to the SD card", "Check the new layout", "Clear Main's data",
		"Write both tables, read back", "Restart" };
	struct job j = { "GIVING SPACE BACK", "All space back to Main", steps, 5, 1, 0, 1 };
	const char *e;
	if (!can_change(st) || !main_wipe_ok("Give all space to Main?"))
		return;
	e = table_save(g, &j);
	job_end(&j, e ? e : rom_merge(g, job_step, &j));
}

static void do_shrink(u8 *st, struct gpt *g)
{
	static const char *const steps[] = { "Save the old table to the SD card", "Check the new layout", "Clear Main's data and the new ROM",
		"Write both tables, read back", "Restart" };
	struct job j = { "MAKING ROOM", "Main smaller, one more ROM", steps, 5, 1, 0, 1 };
	struct pgs *p;
	char a[16], b[16], c[16], nm[RN(8)], t[48];
	u64 len = (rom_need(g) + ALIGN_BLK + STEP_BLK - 1) / STEP_BLK * STEP_BLK;
	int id = 2;
	const char *e;
	rom_name(nm, rom_free_num(g));
	while ((p = pg_new())) {
		u64 keep = shrink_main(g, len);
		gb_txt(a, g->rom[0].data);
		gb_txt(b, blk_b(keep));
		gb_txt(c, blk_b(len));
		prow(p, "< Back", 0, 0, 0);
		pkv(p, "Main now", a, C_ITEM);
		pkv(p, "Main after", b, C_WARN);
		snprintf(t, sizeof(t), "%s gets", nm);
		pkv(p, pcpy(p, t), c, C_BATT);
		prule(p);
		prow(p, "Bigger new ROM", "10 GB more from Main", 0, 1)->grey = !shrink_main(g, len + STEP_BLK);
		prow(p, "Smaller new ROM", "10 GB less", 0, 2)->grey = !shrink_main(g, len - STEP_BLK);
		prow(p, "Make room", "Wipes Main's apps and data", 0, 3)->c = C_WARN;
		prule(p);
		ptext(p, "The other ROMs are not touched.", C_BATT);
		p->kvx = 360;
		id = pg_run("ADD A ROM  >  MAKE MAIN SMALLER", p, id);
		free(p);
		if (id == 1)
			len += STEP_BLK;
		else if (id == 2)
			len -= STEP_BLK;
		else if (!id)
			return;
		else if (can_change(st) && main_wipe_ok("Make Main smaller?")) {
			e = table_save(g, &j);
			job_end(&j, e ? e : rom_shrink(g, len, job_step, &j));
			return;
		}
	}
}

/* ---------- ROMs > Add a ROM ---------- */
static void add_page(u8 *st, struct gpt *g)
{
	struct pgs *p = pg_new();
	char t[48], v[48], gb[16];
	u32 i, fn = rom_free_num(g);
	int id, mn = g->active == 1, more = mn && (g->nrom > 1 || g->gap_len >= ALIGN_BLK);
	if (!p)
		return;
	prow(p, "< Back", 0, 0, 0);
	for (i = 0; i < g->nrom; i++) {
		rom_name(t, g->rom[i].num);
		gb_txt(gb, g->rom[i].data);
		snprintf(v, sizeof(v), i ? "%s for data" : "%s for data (kept)", gb);
		pkv(p, pcpy(p, t), pcpy(p, v), C_ITEM);
	}
	gb_txt(gb, blk_b(g->gap_len));
	snprintf(v, sizeof(v), "%s", gb);
	pkv(p, "Free", g->gap_len >= ALIGN_BLK ? pcpy(p, v) : "none", g->gap_len >= ALIGN_BLK ? C_BATT : C_LABEL);
	gb_txt(gb, blk_b(rom_sys(g)));
	snprintf(v, sizeof(v), "%s system + 20 GB data", gb);
	pkv(p, "One ROM needs", pcpy(p, v), C_LABEL);
	prule(p);
	phead(p, "USE THE FREE SPACE");
	rom_name(t, fn ? fn : 2);
	snprintf(v, sizeof(v), "Add %s here", t);
	prow(p, pcpy(p, v), can_add(g) ? "Main is not touched" : g->nrom == 1 ? "No free space yet: make room first" : "Not enough free space",
	     ">", 1)->grey = !can_add(g);
	prule(p);
	phead(p, "TAKE SPACE FROM MAIN");
	{
		struct pe *e = prow(p, "Make Main smaller", mn ? "For more ROMs: wipes Main's apps and data" : "Start Main first", ">", 2);
		e->c = C_WARN;
		e->grey = !mn || (g->nrom > 1 && !shrink_main(g, (rom_need(g) + ALIGN_BLK + STEP_BLK - 1) / STEP_BLK * STEP_BLK));
		e = prow(p, "Give all space back to Main", !mn ? "Start Main first" : more ? "Removes every extra ROM, wipes Main's data" :
			 "Main has all the space already", ">", 3);
		e->c = C_WARN;
		e->grey = !more;
	}
	prule(p);
	ptext(p, "Main's data is encrypted: its space can only", C_LABEL);
	ptext(p, "change when it is wiped. Back it up first.", C_LABEL);
	ptext(p, "The old table goes to the SD card each time.", C_LABEL);
	p->kvx = 380;
	id = pg_run("ROMS  >  ADD A ROM", p, 1);
	free(p);
	if (id == 1)
		do_add(st, g);
	else if (id == 2) {
		if (g->nrom == 1)
			do_split(st, g);
		else
			do_shrink(st, g);
	} else if (id == 3)
		do_merge(st, g);
}

#include "upd.c"

/* ---------- a ROM's page ---------- */
enum { P_START = 1, P_ONCE, P_FLASH, P_OPTS, P_BACKUP, P_RESTORE, P_SLOT, P_REPAIR, P_NAME, P_WIPE, P_DEL, P_UPDATE,
       P_CHANGE, P_BACKUPS, P_MORE };                   /* the last three open a short page of their own */

static int once_page(u8 *st, struct gpt *g);
static int flash_page(struct gpt *g, u32 num);

/* the pages behind a ROM's page */
static void page_change(struct pgs *p)
{
	prow(p, "< Back", 0, 0, 0);
#ifdef HAVE_ZIP
	prow(p, "Update from a ROM zip", "Newer build, keeps apps and data", ">", P_UPDATE);
#endif
	prow(p, "Flash an image", "boot, vendor_boot, dtbo ... old one saved", ">", P_FLASH);
	prule(p);
	ptext(p, "Zips go in MORPHEUS/UPDATES on the card, or", C_LABEL);
	ptext(p, "send one from the PC: tools/morpheus_send.py", C_LABEL);
}

static void page_backups(struct pgs *p, u32 num)
{
	struct info *in = malloc(sizeof(*in));
	struct bset *s = 0;
	u32 i, n = 0, mine = 0, shown = 0;
	char t[RT(64)], a[16], msg[96];
	int card = 0;
	if (in) {
		card_info(in, msg, 1);
		sd_hw_off();
		card = !in->err && in->fat;
	}
	if (card)
		s = load_sets(&n);
	for (i = 0; s && i < n; i++)
		mine += s[i].ok && s[i].rom == num;
	prow(p, "< Back", 0, 0, 0);
	prow(p, "Back up", card ? "To the SD card" : "No SD card", ">", P_BACKUP)->grey = !card;
	snprintf(t, sizeof(t), mine == 1 ? "%u backup of this ROM" : "%u backups of this ROM", mine);
	prow(p, "Restore a backup", !card ? "No SD card" : n ? pcpy(p, t) : "No backups on the card", ">", P_RESTORE)->grey = !card || !n;
	if (card) {
		prule(p);
		phead(p, "ON THE CARD");
		for (i = 0; s && i < n && shown < 8; i++) {
			char *k;
			if (!s[i].ok || s[i].rom != num)
				continue;
			snprintf(t, sizeof(t), "BACKUP%02u", s[i].num);
			k = (char *)pcpy(p, t);
			size_txt(a, s[i].bytes);
			snprintf(t, sizeof(t), s[i].nparts == 1 ? "%s, %u partition" : "%s, %u partitions", a, s[i].nparts);
			pkv(p, k, pcpy(p, t), C_ITEM);
			shown++;
		}
		if (mine > shown) {
			snprintf(t, sizeof(t), "and %u more", mine - shown);
			ptext(p, pcpy(p, t), C_LABEL);
		}
		pkv(p, "Card free", pcpy(p, in->free), C_ITEM);
	}
	if (s)
		free(s);
	if (in)
		free(in);
}

static void page_more(struct pgs *p, int act, const char *nm)
{
	const char *bwhy = on_b() ? "Only from slot a." : !has_boot("boot_b") ? "boot_b is empty: nothing to copy." : 0;
	prow(p, "< Back", 0, 0, 0);
	if (act) {
		const char *sb = on_b() ? 0 : slotb_bad();
		prow(p, "Other slot (b)", sb ? sb : "Second copy of this ROM", ">", P_SLOT)->grey = !!sb;
		prow(p, "Repair boot_a", bwhy ? bwhy : "Copies boot_b over boot_a, then checks it", ">", P_REPAIR)->grey = !!bwhy;
	}
	prow(p, "Name", "Shown in the menus", pcpy(p, nm), P_NAME);
	prule(p);
	prow(p, "Wipe apps and data", "Starts like new: Android sets it up again", 0, P_WIPE)->c = C_WARN;
	if (!act)
		prow(p, "Delete this ROM", "Its space becomes free for a new ROM", 0, P_DEL)->c = C_WARN;
}

/* the newest start of this ROM the kernel log saver wrote down; 0 = none (kernel log off) */
static int last_start(u32 num, char *when, u32 n, char *how, u32 m)
{
	struct lhdr *h = malloc(KL_N * sizeof(*h));
	u32 i, k = KL_N, c = h ? kl_heads(h) : 0;
	for (i = 0; i < c; i++)
		if (h[i].seq && h[i].rom == num && (k == KL_N || h[i].seq > h[k].seq))
			k = i;
	if (k < KL_N) {
		kl_when(when, n, &h[k]);
		kl_dur(how, m, h[k].last_ms);
		c = h[k].ended ? 1 : h[k].crash == 1 ? 3 : 2;
	}
	free(h);
	return k < KL_N ? (int)c : 0;
}

static int rom_page(u8 *st, struct gpt *g, u32 num)     /* 0, or 0x100 | boot mode */
{
	struct rom *r = rom_get(g, num);
	struct pgs *p;
	struct kres kr;
	char nm[RN(8)], t[64], cr[48];
	int id = -1, act = r && num == g->active, lock, bfree, sub = 0;   /* sub: P_CHANGE .. P_MORE = that page is open */
	u32 os;
	char ls[32], ld[24];
	int lk = r ? last_start(num, ls, sizeof(ls), ld, sizeof(ld)) : 0;      /* once per visit: 20 small reads */
	while (r && (p = pg_new())) {
		lock = rom_lock(g);
		rom_name(nm, num);
		snprintf(cr, sizeof(cr), "ROMS  >  %s", nm);
		if (r->state != R_READY && !act)
			sub = 0;
		if (sub) {
			snprintf(cr, sizeof(cr), sub == P_CHANGE ? "%s  >  UPDATE OR FLASH" : sub == P_BACKUPS ? "%s  >  BACKUPS" : "%s  >  MORE", nm);
			if (sub == P_CHANGE)
				page_change(p);
			else if (sub == P_BACKUPS)
				page_backups(p, num);
			else
				page_more(p, act, nm);
			goto show;
		}
		prow(p, "< Back", 0, 0, 0);
		if (r->state == R_READY || act) {
			os = rom_os(g, r);
			os_txt(t, sizeof(t), os);
			pkv(p, "Android", pcpy(p, t), os ? C_ITEM : C_LABEL);
			if (!kr_get(&kr) && kr.rom == num && kr.ver[0]) {
				fit(t, kr.ver, 36);
				pkv(p, "Kernel", pcpy(p, t), C_ITEM);
			}
			gb_txt(t, r->data);
			pkv(p, "Data space", pcpy(p, t), C_ITEM);
			pkv(p, "State", act ? on_b() ? "in use, slot b" : "in use" : "installed", act ? C_BATT : C_ITEM);
			if (lk) {
				snprintf(t, sizeof(t), lk == 1 ? "%s" : lk == 2 ? "%s, stopped after %s" : "%s, crashed after %s", ls, ld);
				pkv(p, "Last start", pcpy(p, t), lk == 1 ? C_ITEM : C_WARN);
			}
			prule(p);
			phead(p, "START");
			snprintf(t, sizeof(t), "Start %s", nm);
			prow(p, pcpy(p, t), act ? 0 : lock ? "Locked while on slot b" : "Switches to it and restarts", 0, P_START)->grey = !act && lock;
			if (act)
				p->e[p->n - 1].sub = TWO;
			prow(p, "Boot once from a file", act ? "A kernel or recovery on the SD card" : "Only for the ROM in use", ">", P_ONCE)->grey = !act;
			prule(p);
			phead(p, "THIS ROM");
			prow(p, "Update or flash", "From a ROM zip, or one image", ">", P_CHANGE);
			prow(p, "Backups", "Back up, restore", ">", P_BACKUPS);
			{
				static const char *const kl[4] = { "Kernel log: off", "Kernel log: after a crash", "Kernel log: every restart", "Kernel log: off" };
				prow(p, "Boot options", kl[kl_mode(num)], ">", P_OPTS);
			}
			prow(p, "More", act ? "Other slot, repair, name, wipe" : "Name, wipe, delete", ">", P_MORE);
		} else {                                /* empty or incomplete */
			gb_txt(t, r->data);
			pkv(p, "State", r->state == R_EMPTY ? "empty: nothing installed" : "incomplete: install it again", r->state == R_EMPTY ? C_SUB : C_WARN);
			snprintf(t + 16, sizeof(t) - 16, "%s for data", t);
			pkv(p, "Space", pcpy(p, t + 16), C_ITEM);
			prule(p);
			phead(p, "PUT A ROM HERE");
#ifdef HAVE_ZIP
			prow(p, "Install from a ROM zip", "Main stays as it is", ">", P_UPDATE);
#endif
			prow(p, "Restore a backup", "A backup of any ROM", ">", P_RESTORE);
			prule(p);
			phead(p, "MORE");
			prow(p, "Name", "Shown in the menus", pcpy(p, nm), P_NAME);
			bfree = num >= 2;
			if (bfree)
				prow(p, "Delete this ROM space", "Becomes free space for a new ROM", 0, P_DEL)->c = C_WARN;
			prule(p);
			if (bfree) {
				ptext(p, "Delete: Main is not touched, its apps and data", C_BATT);
				ptext(p, "stay. The table is saved to the SD card first.", C_LABEL);
			}
		}
show:
		id = pg_run(cr, p, id);
		free(p);
		switch (id) {
		case 0:
			if (!sub)
				return 0;
			id = sub;                       /* back on the ROM's page, on the row that opened this one */
			sub = 0;
			break;
		case P_CHANGE:
		case P_BACKUPS:
		case P_MORE:
			sub = id;
			id = -1;
			break;
		case P_START:
			if (act)
				return ACT_NORMAL;
			do_switch(g, num);              /* restarts when it switched */
			break;
		case P_ONCE:
			if ((id = once_page(st, g)))
				return id;
			id = P_ONCE;
			break;
#ifdef HAVE_ZIP
		case P_UPDATE:
			if ((id = zip_page(st, g, num)))
				return id;
			id = P_UPDATE;
			gpt_close(g);                   /* the ROM's state may be different now */
			if (gpt_open(g))
				return 0;
			break;
#endif
		case P_FLASH:
			flash_page(g, num);
			break;
		case P_OPTS:
			opts_page(num);
			break;
		case P_BACKUP:
			rb_backup(st, g, num);
			break;
		case P_RESTORE:
			rb_restore(st, g, num);
			break;
		case P_SLOT:
			if ((id = slot_screen(g, 0)))
				return id;
			id = P_SLOT;
			break;
		case P_REPAIR:
			restore_boot();
			break;
		case P_NAME:
			name_edit(num);
			break;
		case P_WIPE:
			do_wipe(st, g, num);
			break;
		case P_DEL:
			do_delete_rom(st, g, num);
			break;
		}
		r = rom_get(g, num);
	}
	return 0;
}

/* ---------- ROMs ---------- */
static int roms_menu(u8 *st)                    /* 0, or 0x100 | boot mode */
{
	struct gpt *g = malloc(sizeof(*g));
	struct pgs *p;
	char nm[RN(8)], t[64], gb[16];
	const char *v;
	u32 i, os;
	int id = -1, act = 0;
	if (!g)
		return 0;
	if (gpt_open(g)) {                      /* the backups work by partition name without the ROM list */
		const char *bwhy = on_b() ? "Only from slot a." : !has_boot("boot_b") ? "boot_b is empty: nothing to copy." : 0;
		while (!act && (p = pg_new())) {
			prow(p, "< Back", 0, 0, 0);
			snprintf(t, sizeof(t), "Partition table: %s", TR(g->bad));
			ptext(p, pcpy(p, t), C_WARN);
			ptext(p, "ROMs can't be shown or changed.", C_LABEL);
			prule(p);
			prow(p, "Saved backups", "On the SD card: back up, restore, delete", ">", 1);
			prow(p, "Repair boot_a", bwhy ? bwhy : "Copies boot_b over boot_a, then checks it", ">", 2)->grey = !!bwhy;
			id = pg_run("MENU  >  ROMS", p, id);
			free(p);
			if (id == 1)
				card_screen(st);
			else if (id == 2)
				restore_boot();
			else
				break;
		}
		goto out;
	}
	while (!act && (p = pg_new())) {
		prow(p, "< Back", 0, 0, 0);
		phead(p, "ON THIS PHONE");
		for (i = 0; i < g->nrom; i++) {
			struct rom *r = &g->rom[i];
			int in = r->num == g->active;
			rom_name(nm, r->num);
			gb_txt(gb, r->data);
			os = r->state == R_READY ? rom_andr(g, r) : 0;
			if (r->state == R_EMPTY && !in) {
				snprintf(t, sizeof(t), "Empty, %s: install a ROM", gb);
				v = "empty";
			} else if (r->state == R_BAD && !in) {
				snprintf(t, sizeof(t), "Incomplete: install it again or delete it");
				v = "incomplete";
			} else {
				if (os)
					snprintf(t, sizeof(t), in ? "Android %u, started from slot %s" : "Android %u, starts from slot %s", os, in ? slot_suffix() + 1 : "a");
				else
					snprintf(t, sizeof(t), in ? "Started from slot %s" : "Starts from slot %s", in ? slot_suffix() + 1 : "a");
				v = in ? "in use" : "installed";
			}
			prow(p, pcpy(p, nm), pcpy(p, t), v, (int)r->num);
		}
		prule(p);
		phead(p, "MORE");
		gb_txt(gb, blk_b(g->gap_len));
		if (can_add(g))
			snprintf(t, sizeof(t), "Free space: %s, enough for one", gb);
		else
			snprintf(t, sizeof(t), "Make room from Main's space");
		prow(p, "Add a ROM", pcpy(p, t), ">", 100);
		prow(p, "Saved backups", "On the SD card, for every ROM", ">", 101);
		prule(p);
		ptext(p, "Pick a ROM: everything for it is on its page.", C_LABEL);
		id = pg_run("MENU  >  ROMS", p, id < 0 ? (int)g->active : id);
		free(p);
		if (!id)
			break;
		if (id == 100)
			add_page(st, g);
		else if (id == 101)
			card_screen(st);
		else
			act = rom_page(st, g, (u32)id);
	}
out:
	gpt_close(g);
	free(g);
	return act;
}

/* ---------- ROM > Boot once from a file (images in MORPHEUS/BOOT, or any file) ---------- */
static int once_page(u8 *st, struct gpt *g)
{
	struct fm *m = malloc(sizeof(*m));
	struct bfr *r = malloc(sizeof(*r) * BF_MAX);
	struct pgs *p;
	char t[64];
	const char *e;
	int n = 0, more = 0, i, id = -1, act = 0;
	if (!m || !r)
		goto out;
	ui_top("BOOT ONCE FROM A FILE");
	m_text(XL, 382, "Reading the SD card ...", 2, C_LABEL, 0);
	m_flush();
	e = sd_present() ? bf_imgs(m, r, &n, &more) : "No SD card in the phone.";
	while (!act && (p = pg_new())) {
		prow(p, "< Back", 0, 0, 0);
		phead(p, "ON THE SD CARD");
		if (e)
			ptext(p, e, C_WARN);
		else if (!n)
			ptext(p, "No images in MORPHEUS/BOOT.", C_LABEL);
		for (i = 0; i < n; i++) {
			if (r[i].im.os >> 25)
				snprintf(t, sizeof(t), r[i].sec == 1 ? "Recovery, Android %u" : "Kernel, Android %u", r[i].im.os >> 25);
			else
				snprintf(t, sizeof(t), r[i].sec == 1 ? "Recovery" : "Kernel");
			prow(p, r[i].name, pcpy(p, t), "try", 10 + i);
		}
		if (more) {
			snprintf(t, sizeof(t), "%d more: Find another file", more);
			ptext(p, pcpy(p, t), C_LABEL);
		}
		prule(p);
		prow(p, "Find another file", "Any folder on the card", ">", 1)->grey = !!e;
		prule(p);
		ptext(p, "Boot once writes nothing: restart to undo.", C_BATT);
		ptext(p, "Folder: MORPHEUS/BOOT", C_LABEL);
		id = pg_run("ROM  >  BOOT ONCE FROM A FILE", p, id);
		free(p);
		if (!id)
			break;
		if (id == 1) {
			act = fm_open(st);
			continue;
		}
		i = id - 10;
		e = fm_start(m);
		if (!e && img_look(m, &r[i].f, &r[i].im) != (r[i].sec == 1 ? IM_VB : IM_BOOT))
			e = "The file is not there any more.";
		if (e)
			ui_msg("Cannot open the image", e, 0, 0);
		else {
			m->bf = 1;
			act = img_screen(m, g, &r[i].f, &r[i].im);
		}
		fm_stop(m);
		e = 0;
	}
out:
	if (m)
		free(m);
	if (r)
		free(r);
	return act;
}

/* ---------- ROM > Flash an image: file -> partition -> this page -> write + read back ---------- */
static u32 save_mask(struct gpt *g, u32 num, const char *part, struct rbn *n)    /* the parts[] bit of part, 0 = can't be saved */
{
	u32 k;
	rb_names(g, num, n);
	for (k = 0; k < NPART; k++)
		if (n->names[k] && streq(n->names[k], part))
			return 1u << k;
	if (num == g->active)                   /* the running ROM's slot b set keeps the normal names */
		for (k = 0; k < NPART; k++)
			if (streq(parts[k].name, part))
				return 1u << k;
	return 0;
}

static int flash_ask(struct fm *m, struct gpt *g, const char *cr)        /* 1 = flash now */
{
	struct fjob *j = &m->job[0];
	struct rbn *n = malloc(sizeof(*n));
	struct pgs *p;
	char t[64], nm[RN(8)], sz[16];
	u32 mask;
	int save, id = 2, ok = 0;
	if (!n)
		return 0;
	mask = save_mask(g, m->rom, j->part, n);
	save = mask && j->room <= (512u << 20);
	rom_name(nm, m->rom);
	while ((p = pg_new())) {
		prow(p, "< Back", 0, 0, 0);
		fit(t, j->f->name, 34);
		pkv(p, "File", pcpy(p, t), C_ITEM);
		fm_type(m, j->f, t);
		fsz(sz, j->f->size);
		if (t[0]) {
			char u[64];
			snprintf(u, sizeof(u), "%s, %s", t, sz);
			pkv(p, "Kind", pcpy(p, u), C_ITEM);
		} else
			pkv(p, "Size", pcpy(p, sz), C_ITEM);
		snprintf(t, sizeof(t), "%s of %s", j->show, nm);
		pkv(p, "Goes to", pcpy(p, t), C_ITEM);
		prule(p);
		snprintf(t, sizeof(t), "%s to the SD card", j->show);
		prow(p, "Save the old one first", mask ? pcpy(p, t) : "Not possible for this partition", save ? "ON" : "OFF", 1)->grey = !mask;
		prow(p, "Flash", "Writes it, then reads every byte back", 0, 2)->c = C_WARN;
		p->e[p->n - 1].sub = TWO_R;
		prule(p);
		ptext(p, "Not sure? Use Boot once first.", C_ITEM);
		ptext(p, "Never flashed here: lk, preloader, firmware.", C_LABEL);
		p->kvx = 300;
		id = pg_run(cr, p, id);
		free(p);
		if (!id)
			break;
		if (id == 1) {
			save = !save;
			continue;
		}
		if (fm_low_batt())
			continue;
		if (save) {
			int bad;
			char msg[96];
			u32 mb;
			vol_close(&m->v);       /* the backup engine opens the card itself; the file list stays */
			sd_hw_off();
			bad = run_job_n(0, 0, mask, 0, n->names, m->rom);
			if (sd_start(&mb, msg) || vol_open(&m->v, m->rb)) {
				m->v.dev = 0;
				ui_msg("Not flashed", "The card does not answer any more.", 0, 0);
				break;
			}
			if (bad) {
				static const char *const l[] = { "The old one could not be saved.", "Flash without a copy?" };
				if (ui_ask("Not saved", l, 2, "Flash", 1) != 1)
					break;
			}
		}
		m->asked = 1;
		ok = 1;
		break;
	}
	free(n);
	return ok;
}

static void fm_flash_rom(struct fm *m, struct fent *f, u32 num)
{
	struct gpt *g = malloc(sizeof(*g));
	char cr[48], nm[RN(8)];
	if (!g)
		return;
	if (gpt_open(g)) {
		gpt_msg("Cannot flash", g);
		goto out;
	}
	m->nj = 1;
	m->job[0].f = f;
	m->job[0].done = 0;
	m->rom = num;
	m->slot_b = num == g->active && on_b();
	m->asked = 0;
	rom_name(nm, num);
	snprintf(cr, sizeof(cr), "%s  >  FLASH AN IMAGE", nm);
	if (fm_pick_part(m, g, &m->job[0], cr) && flash_ask(m, g, cr))
		fm_run(m, g);
out:
	gpt_close(g);
	free(g);
}

static int flash_page(struct gpt *g, u32 num)
{
	(void)g;
	return fm_open_for(ST(), num);
}
