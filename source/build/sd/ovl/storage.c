/* "External storage" in the boot manager (layout: design/storage_preview.py):
 *   device list (SD card with free space + %, USB drive greyed) -> SD card screen (card facts, Back up / Restore)
 *   -> backup: per-partition pick -> progress -> done;  restore: pick (rules) -> confirm -> 3-step progress -> done.
 * Engines: backup.c. Drawing: the menu's primitives (ui.h). Keys: VOL up/down move, POWER selects / ticks. */
#include "ovl.h"
#include "ui.h"

#ifdef MORPHEUS_DEV
/* lk's detect_key() (0x1cb30) writes a line to lk's log on every call: the menu polls the keys all the time, filled the 262 KB log and
 * pushed out what mattered (protection, kernel log). These are the same reads without the line (checked against lk's code):
 * VOL up / down = keypad bit key_codes[k] at 0x10010004 + code / 16 * 4 (0 = held), POWER = pmic_key(0) == 1 */
static __attribute__((noinline)) int quiet_key(int k)
{
	u32 c = key_codes[k];
	if (k == 2)
		return pmic_key(0) == 1;
	return !(*(volatile u16 *)(0xffff000010010004ull + c / 16 * 4) >> c % 16 & 1);
}
#define detect_key(k) quiet_key(k)
#endif

#define B_PCT 40                        /* menu state block: battery % (from the menu's info) */
#define MIN_BATT 30
#define W SCR_W

/* ---------- small drawing helpers ---------- */
#ifdef MORPHEUS_DEV
#define SEL_C C_BLUE                    /* new look: every selection is blue */
#define IROW 84                         /* pitch of one-line rows (finger size) */
#define FOOT_W 680                      /* footer text area: the version stands right of it */
#define FOOT_WW 680
static void zrow(int y, int h, int on, int c, int back);       /* ui2.c: a row's background + its touch area */
static int key_poll(void);
static void shot_take(void);
static void shot_busy(void);
static int usb_came(void);
static void wait_end(const char *label);
static void ztwo(int how);
#define WAIT_END(l) wait_end(l)
static void key_wait(void);
static const char *pback(void);
#define T_PBACK pback()
#else
#define SEL_C C_RED
#define IROW 48
#define FOOT_W 700
#define FOOT_WW (W - 120)
#define zrow(y, h, on, c, back) m_fill(60, y, W - 120, h, (on) ? (c) : C_BG)
#define T_PBACK "POWER: back"
#define WAIT_END(l) while (get_key() != 2)
#define ztwo(h)
#endif
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
#ifdef MORPHEUS_DEV
#define TR(s) tr(s)
#define PL(n) plural(n)
#define RN(n) 24                         /* a ROM name the user typed: 20 letters */
#define RT(n) ((n) + 16)                 /* a line with such a name */
static void clock_tick(void);
#else
#define TR(s) s
#define PL(n) ((n) == 1 ? "" : "s")
#define RN(n) (n)
#define RT(n) (n)
#endif
static int tw(const char *s) { return slen(TR(s)) * CW * 2; }

static void size_txt(char *o, u64 bytes)
{
	u32 mb = (u32)(bytes >> 20);
	if (mb >= 1024)
		snprintf(o, 16, "%u.%u GB", mb / 1024, (mb % 1024) * 10 / 1024);
	else
		snprintf(o, 16, "%u MB", mb);
}

#ifndef MORPHEUS_DEV
static void subtitle(const char *t)
{
	int w = slen(t) * (CW * 2 + 10) - 10;
	m_text((W - w) / 2, Y_SUB, t, 2, C_SUB, 10);
	m_fill(60, Y_SUB + 17, (W - w) / 2 - 90, 3, C_FRAME);
	m_fill((W + w) / 2 + 30, Y_SUB + 17, (W - w) / 2 - 90, 3, C_FRAME);
}

static void page(const char *title, const char *help)
{
	m_header();
	subtitle(title);
	m_text(72, FOOT_Y, help, 2, C_LABEL, 0);
}

static void body_clear(void) { m_fill(60, BODY_Y, W - 120, FOOT_RULE_Y - BODY_Y, C_BG); }

#else
static void page(const char *title, const char *help);
static void body_clear(void);
static void item(int y, const char *name, const char *desc, int on, int grey);
#endif

static int section(int y, const char *name, int rule)
{
	if (rule)
		m_fill(60, y - 28, W - 120, 3, C_FRAME);
	m_text(72, y, name, 2, C_LABEL, 6);
	return y + 54;
}

static int kv(int y, const char *k, const char *v, int c)
{
	m_text(72, y, k, 2, C_LABEL, 0);
	m_text(300, y, v, 2, c, 0);
	return y + 48;
}

#ifndef MORPHEUS_DEV
/* menu row: name + description, red bar when selected */
static void item(int y, const char *name, const char *desc, int on, int grey)
{
	m_fill(60, y - 6, W - 120, 48, on ? C_RED : C_BG);
	m_text(72, y, name, 2, on ? C_WHITE : grey ? C_SOON : C_ITEM, 0);
	m_text(560, y, desc, 2, on ? C_WHITE : grey ? C_SOON : C_LABEL, 0);
}

#endif

static void rtext(int y, const char *t, int c) { m_text(W - 72 - tw(t), y, t, 2, c, 0); }

static void bar(int y, u64 done, u64 total, int c)
{
	m_box(72, y, W - 144, 28, C_FRAME);
	m_fill(78, y + 6, W - 156, 16, C_BG);
	if (total)
		m_fill(78, y + 6, (int)((u64)(W - 156) * (done > total ? total : done) / total), 16, c);
}

static const char *const tags[] = { "[ OK ]", "[WARN]", "[FAIL]", "[INFO]", "[ .. ]" };
static void logl(int y, int tag, const char *msg, int c)
{
	m_fill(60, y - 4, W - 120, 44, C_BG);
	m_text(72, y, tags[tag], 2, C_OK + tag, 0);
	m_text(72 + 6 * CW * 2 + 20, y, msg, 2, c, 0);
}

/* ---------- keys ---------- */
static int wait_release(void)           /* 1 = POWER and VOL up were down together: a picture was taken (shot.c), the keys count for nothing else */
{
	int shot = 0, up, dn, pw;
	do {
		wdt_kick();
		udelay(20000);
		up = detect_key(0);
		dn = detect_key(1);
		pw = detect_key(2);
#ifdef MORPHEUS_DEV
		if (up && pw && !shot) {
			shot = 1;
			shot_take();
		}
#endif
	} while (up | dn | pw);
	udelay(40000);
	return shot;
}

static int get_key(void)                /* 0 VOL up, 1 VOL down, 2 POWER */
{
	int k;
	for (;;) {
		wdt_kick();
#ifdef MORPHEUS_DEV
		if (usb_came())
			return 8;               /* TK_USB */
		k = key_poll();                 /* keys + touch; 3 = the red button was held */
		if (k >= 0)
			return k;
		clock_tick();
		key_wait();
#else
		for (k = 0; k < 3; k++)
			if (detect_key(k)) {
				wait_release();
				return k;
			}
		udelay(20000);
#endif
	}
}

#ifdef MORPHEUS_DEV
#include "ui2.c"
#endif

/* ---------- card facts ---------- */
struct info {
	char name[6], size[16], free[16];
	u64 bytes, freeb;
	const char *err;
	int fat, pct;                   /* pct = free % */
	u32 nsets, hi;                  /* backups on the card, highest number */
	u64 bkbytes;                    /* all backups together */
};

#ifdef MORPHEUS_DEV
#define FS_NAME(in) ((in).fat == 2 ? "exFAT" : "FAT32")
#define FS_NOT "not FAT32 or exFAT"
#define FS_NOT_LOG "Not FAT32 or exFAT: format it first"
#else
#define FS_NAME(in) "FAT32"
#define FS_NOT "not FAT32"
#define FS_NOT_LOG "Not FAT32: format the card first"
#endif
#define MB_BUF (256u << 10)
static void card_info(struct info *in, char *msg, int sets)
{
	u32 mb = 0, fr, i;
	struct fat f;
	void *dev;
	u8 *buf;
	memset(in, 0, sizeof(*in));
	in->err = sd_start(&mb, msg);
	if (in->err)
		return;
	in->bytes = (u64)mb << 20;
	size_txt(in->size, in->bytes);
	if (card_name(in->name))
		memcpy(in->name, "SD", 3);
	dev = bio_open("sdmmc1");
	buf = malloc(MB_BUF);
	if (dev && buf && !fat_open(&f, dev, buf)) {
		in->fat = 1;
#ifdef MORPHEUS_DEV
		in->fat += (int)f.ex;
#endif
		fr = fat_count(&f, dev, buf, MB_BUF);
		if (fr != 0xffffffffu) {
			in->freeb = (u64)fr * f.spc * 512;
			size_txt(in->free, in->freeb);
			in->pct = (int)(in->freeb * 100 / ((u64)f.nclus * f.spc * 512));
		}
	}
	if (buf)
		free(buf);
	if (dev)
		bio_close(dev);
	if (in->fat && sets) {
		struct bset *s = malloc(sizeof(*s) * MAXSET);
		if (s && !backup_sets(s, &in->nsets, msg))
			for (i = 0; i < in->nsets; i++) {
				in->bkbytes += s[i].bytes;
				if (s[i].num > in->hi)
					in->hi = s[i].num;
			}
		if (s)
			free(s);
	}
}

#ifndef MORPHEUS_DEV
void storage_probe(u8 *st)
{
	char msg[96], *d;
	struct info in;
	if (!sd_present())
		return;
	card_info(&in, msg, 0);
	sd_hw_off();
	d = malloc(32);                         /* the menu keeps the pointer (lk heap, once per menu) */
	if (!d)
		return;
	if (in.err)
		snprintf(d, 32, "card error");
	else
		snprintf(d, 32, "%s  %s", in.name, in.size);
	*(char **)(st + B_DESC5) = d;
	if (!in.err)
		*(u32 *)(st + B_SOON) &= ~(1u << STORE);
}
#endif

/* ---------- confirm pop-up: 1 = Yes (default No) ---------- */
#ifdef MORPHEUS_DEV
static int confirm(const char *title, const char *const *lines, int n)
{
	if (n && lines[n - 1][0] == 'V' && lines[n - 1][1] == 'O' && lines[n - 1][2] == 'L')
		n--;                    /* the key help is in the footer now */
	return ui_ask(title, lines, n, "Yes", 1);
}
#else
static int confirm(const char *title, const char *const *lines, int n)
{
	int x = 120, y = 1180, w = W - 240, h = 120 + 48 * n + 110, i, yy, bw = 220, gap = 80, bx = (W - 2 * 220 - 80) / 2;
	int yes = 0, k;
	m_fill(x, y, w, h, C_BG);
	m_box(x, y, w, h, C_RED);
	m_box(x + 4, y + 4, w - 8, h - 8, C_RED);
	m_text((W - tw(title)) / 2, y + 40, title, 2, C_WHITE, 0);
	yy = y + 104;
	for (i = 0; i < n; i++, yy += 48)
		m_text((W - tw(lines[i])) / 2, yy, lines[i], 2, C_ITEM, 0);
	for (;;) {
		m_fill(bx - 4, yy + 16, 2 * bw + gap + 8, 60, C_BG);
		if (!yes) {
			m_fill(bx, yy + 20, bw, 52, C_BLUE);
			m_text(bx + (bw - tw("No")) / 2, yy + 30, "No", 2, C_WHITE, 0);
			m_box(bx + bw + gap, yy + 20, bw, 52, C_FRAME);
			m_text(bx + bw + gap + (bw - tw("Yes")) / 2, yy + 30, "Yes", 2, C_ITEM, 0);
		} else {
			m_box(bx, yy + 20, bw, 52, C_FRAME);
			m_text(bx + (bw - tw("No")) / 2, yy + 30, "No", 2, C_ITEM, 0);
			m_fill(bx + bw + gap, yy + 20, bw, 52, C_RED);
			m_text(bx + bw + gap + (bw - tw("Yes")) / 2, yy + 30, "Yes", 2, C_WHITE, 0);
		}
		m_flush();
		k = get_key();
		if (k == 2)
			return yes;
		yes = !yes;
	}
}

#endif

/* ---------- partition pick lists ---------- */
static const char *const gname[3] = { "BOOT IMAGES", "SYSTEM", "RADIO / IMEI" };

/* rows: -1 = "All partitions" (backup only), 0..NPART-1, NPART = Start, NPART+1 = Back */
struct pick {
	int restore;
	u32 mask, avail;                /* ticked / selectable */
	u64 size[NPART];
	struct bk *b;
	int other;                      /* restore: backup from another phone */
	int y[NPART + 3];               /* screen y of each row (index row + 1) */
	u64 freeb;
	int batt;
	u32 num;                        /* backup: the new number; restore: the source */
#ifdef MORPHEUS_DEV
	int hide;                       /* per-ROM: rows outside avail are not shown */
	const char *rom;                /* per-ROM: whose partitions (header line) */
	int pit;                        /* row pitch */
#endif
};
#ifdef MORPHEUS_DEV
#define PIT(p) ((p)->pit)
#else
#define PIT(p) 44
#endif
#ifdef MORPHEUS_DEV
#define HIDDEN(p, r) ((p)->hide && (r) >= 0 && (r) < NPART && !((p)->avail >> (r) & 1))
#else
#define HIDDEN(p, r) 0
#endif

#define SUPER 16
static u32 super_needs(void)
{
	u32 m = 0, i;
	for (i = 0; i < NPART; i++)
		if (!neq(parts[i].name, "vbmeta", 6) || streq(parts[i].name, "metadata"))
			m |= 1u << i;
	return m;
}

static u64 pick_bytes(struct pick *p)
{
	u64 t = 0;
	u32 i;
	for (i = 0; i < NPART; i++)
		if (p->mask >> i & 1)
			t += p->size[i];
	return t;
}

static void pick_row(struct pick *p, int r, int on)
{
	int y = p->y[r + 1], fg, grey = 0;
	char sz[16];
	const char *note = 0;
	int nc = C_LABEL;
	if (HIDDEN(p, r))
		return;
	if (r == NPART || r == NPART + 1) {
		char d[48];
		u64 t = pick_bytes(p);
		if (r == NPART) {
			if (!p->restore && t > p->freeb) {
				item(y, "Start backup", "not enough space", on, 1);
				return;
			}
			size_txt(sz, t);
			snprintf(d, sizeof(d), "%s, about %u min", sz, (u32)(t * (p->restore ? 3 : 2) / (8u << 20) / 60 + 1));
			item(y, p->restore ? "Start restore" : "Start backup", p->mask ? d : "tick something first", on, !p->mask);
			if (!p->restore && p->mask)
				ztwo(1);
		} else
			item(y, "Back", "return", on, 0);
		return;
	}
	zrow(y - 6 - (PIT(p) - 44) / 2, PIT(p), on, SEL_C, 0);
	if (r >= 0) {
		grey = !(p->avail >> r & 1);
		if (p->restore) {
			if (!p->b[r].present)
				note = "not in backup";
			else if (r == SUPER)
				note = "+ metadata + vbmeta";
			else if ((p->mask >> SUPER & 1) && (super_needs() >> r & 1))
				note = "needed by super";
			else if (parts[r].group == G_RADIO) {
				note = p->other ? "locked: other phone" : "this phone only";
				nc = p->other ? C_SOON : C_WARN;
			}
		}
	}
	fg = on ? C_WHITE : grey ? C_SOON : C_ITEM;
	m_box(84, y + 2, 24, 24, fg);
	if (r < 0 ? p->mask == p->avail : (p->mask >> r & 1))
		m_fill(89, y + 7, 14, 14, fg);
	m_text(124, y, r < 0 ? "All partitions" : parts[r].name, 2, fg, 0);
	if (note)
		m_text(470, y, note, 2, on ? C_WHITE : grey ? C_SOON : nc, 0);
	if (r < 0) {
		u64 t = 0;
		u32 i;
		for (i = 0; i < NPART; i++)
			if (p->avail >> i & 1)
				t += p->size[i];
		size_txt(sz, t);
	} else
		size_txt(sz, p->size[r]);
	rtext(y, sz, fg);
}

static void pick_footer(struct pick *p)
{
	char l[80], a[16], f[16];
	int y = p->y[NPART + 2] + IROW + 10, full;
	u64 t = pick_bytes(p);
	m_fill(60, y - 4, W - 120, 92, C_BG);
	size_txt(a, t);
	size_txt(f, p->freeb);
	full = !p->restore && t > p->freeb;
	if (p->restore)
		snprintf(l, sizeof(l), "Writes %s to this phone", a);
	else if (full)
		snprintf(l, sizeof(l), "Needs %s, %s free on the card", a, f);
	else
		snprintf(l, sizeof(l), "New backup %02u . needs %s . %s free", p->num, a, f);
	m_text(72, y, l, 2, full ? C_WARN : C_LABEL, 0);
	if (full)
		m_text(72, y + 48, "Delete an old backup first", 2, C_WARN, 0);
	else {
		if (batt_level() < 0)
			snprintf(l, sizeof(l), "battery level not known");
		else
			snprintf(l, sizeof(l), "battery %d%%%s", batt_level(), charging() ? TR(": charging") : batt_low() ? TR(": low") : "");
		m_text(72, y + 48, l, 2, batt_low() ? C_WARN : C_LABEL, 0);
	}
}

static void pick_draw(struct pick *p, int sel)
{
	int y = Y_TOP, g, i, r;
#ifdef MORPHEUS_DEV
	for (i = 0, r = !p->restore; i < NPART; i++)
		r += !HIDDEN(p, i);
	p->pit = (FOOT_RULE_Y - 10 - Y_TOP - (p->rom ? 52 : 0) - (p->restore ? 44 : 0) - 4 * 86 - 2 * IROW - 102) / r;
	if (p->pit > IROW)
		p->pit = IROW;
	if (p->rom) {                           /* per-ROM: whose partitions */
		char h[48];
		snprintf(h, sizeof(h), "ROM: %s", p->rom);
		m_text(72, y, h, 2, C_SUB, 0);
		y += 52;
	}
#endif
	if (p->restore) {
		char h[64];
		snprintf(h, sizeof(h), "Backup %02u: %s", p->num, p->other ? TR("ANOTHER PHONE") : TR("this phone (serial matches)"));
		m_text(72, y, h, 2, p->other ? C_WARN : C_ITEM, 0);
		y += 44;
		p->y[0] = 0;
	} else {
		p->y[0] = y;
		y += PIT(p);
	}
	for (g = 0; g < 3; g++) {
#ifdef MORPHEUS_DEV
		for (i = 0; i < NPART && !(parts[i].group == g && !HIDDEN(p, (int)i)); i++)
			;
		if (i == NPART)
			continue;               /* nothing of this group shown */
#endif
		y += 20;
		m_fill(60, y - 16, W - 120, 3, C_FRAME);
		m_text(72, y, gname[g], 2, C_LABEL, 6);
		y += 46 + (PIT(p) - 44) / 2;
		for (i = 0; i < NPART; i++)
			if (parts[i].group == g && !HIDDEN(p, (int)i)) {
				p->y[i + 1] = y;
				y += PIT(p);
			}
	}
	y += 20;
	m_fill(60, y - 16, W - 120, 3, C_FRAME);
	m_text(72, y, "START", 2, C_LABEL, 6);
	y += 46 + (PIT(p) - 44) / 2;
	p->y[NPART + 1] = y;
	p->y[NPART + 2] = y + IROW;
	for (r = p->restore ? 0 : -1; r < NPART + 2; r++)
		pick_row(p, r, r == sel);
	pick_footer(p);
}

/* the restore rules on a tick change */
static void rules(struct pick *p, int r)
{
	u32 need = super_needs() & p->avail;
	if (!p->restore)
		return;
	if (r == SUPER && (p->mask >> SUPER & 1))
		p->mask |= need;                /* super brings its metadata + vbmeta along */
	if (r != SUPER && (need >> r & 1) && !(p->mask >> r & 1) && (p->mask >> SUPER & 1))
		p->mask |= 1u << r;             /* can't untick them while super is ticked */
}

/* returns 1 = start, 0 = back */
static int pick_run(struct pick *p)
{
	int sel = NPART + 1, k, old, first = p->restore ? 0 : -1, i;
	pick_draw(p, sel);
	m_flush();
	for (;;) {
		k = get_key();
		old = sel;
		if (k == 2) {
			if (sel == NPART + 1)
				return 0;
			if (sel == NPART) {
				if (!p->mask || (!p->restore && pick_bytes(p) > p->freeb))
					continue;
				if (!batt_go(p->restore ? "this ROM may not start." : "this backup is not complete.", 0)) {
					pick_draw(p, sel);
					m_flush();
					continue;
				}
				return 1;
			}
			if (sel < 0)
				p->mask = p->mask == p->avail ? 0 : p->avail;
			else {
				p->mask ^= 1u << sel;
				rules(p, sel);
			}
			for (i = first; i <= NPART; i++)
				pick_row(p, i, i == sel);
			pick_footer(p);
			m_flush();
			continue;
		}
		do {
			sel += k ? 1 : -1;
			if (sel > NPART + 1)
				sel = first;
			if (sel < first)
				sel = NPART + 1;
		} while (sel >= 0 && sel < NPART && !(p->avail >> sel & 1));
		pick_row(p, old, 0);
		pick_row(p, sel, 1);
		m_flush();
	}
}

#ifdef MORPHEUS_DEV
u32 rom_active(void);
#include "prog.c"
#else
/* ---------- progress ---------- */
struct pstate {
	struct prog pg;
	int restore, logy0, nlog;
	u32 last;
	char lines[8][64];
};

static void prog_draw(struct prog *pg)
{
	struct pstate *s = (struct pstate *)pg;
	char a[16], b[16], l[80];
	u32 now = cur_ms(), el, i;
	int y = (Y_TOP + 54), c = s->restore ? C_RED : C_READ;
	if (pg->logline) {
		pg->logline = 0;
		if (s->nlog == 8) {
			for (i = 0; i < 7; i++)
				memcpy(s->lines[i], s->lines[i + 1], 64);
			s->nlog = 7;
		}
		memcpy(s->lines[s->nlog++], pg->line, 64);
		for (i = 0; i < (u32)s->nlog; i++)
			logl(s->logy0 + 48 * i, 0, s->lines[i], C_ITEM);
	} else if (now - s->last < 500)
		return;
	s->last = now;
	m_fill(60, y - 4, W - 120, 330, C_BG);
	m_text(72, y, pg->step ? pg->step : "", 2, C_LABEL, 0);
	y += 48;
	size_txt(a, pg->pdone);
	size_txt(b, pg->ptotal);
	snprintf(l, sizeof(l), "%s / %s", a, b);
	m_text(72, y, pg->name ? pg->name : "", 2, C_ITEM, 0);
	rtext(y, l, C_ITEM);
	y += 50;
	bar(y, pg->pdone, pg->ptotal, c);
	y += 50;
	size_txt(a, pg->done);
	size_txt(b, pg->total);
	snprintf(l, sizeof(l), "%s / %s", a, b);
	m_text(72, y, "Total", 2, C_ITEM, 0);
	rtext(y, l, C_ITEM);
	y += 50;
	bar(y, pg->done, pg->total, c);
	y += 50;
	el = (now - pg->t0) / 1000;
	if (el && pg->done) {
		u32 rate = (u32)(pg->done / el);   /* B/s */
		u32 left = rate ? (u32)((pg->total - pg->done) / rate) : 0;
		snprintf(l, sizeof(l), "%u.%u MB/s . about %u min %u s left", rate >> 20, (rate % (1u << 20)) * 10 >> 20,
			 left / 60, left % 60);
		m_text(72, y, l, 2, C_LABEL, 0);
	}
	m_flush();
}

/* runs backup (restore = 0) or restore (from backup num); shows the result; waits for POWER */
static void run_job(int restore, u32 num, u32 mask, struct bk *b)
{
	struct pstate s;
	char msg[96], l[96], a[16];
	const char *e;
	u32 t, mb;
	int y;
	memset(&s, 0, sizeof(s));
	s.restore = restore;
	s.pg.cb = prog_draw;
	s.pg.t0 = cur_ms();
	page(restore ? "RESTORING" : "BACKING UP", "Do not remove the card");
	y = section(Y_TOP, "PROGRESS", 0);
	section(1100, "LOG", 1);
	s.logy0 = 1154;
	m_flush();
	e = sd_start(&mb, msg);
	if (!e)
		e = restore ? restore_run(num, mask, b, &s.pg, msg) : backup_run(mask, &s.pg, msg, &num);
	sd_hw_off();
	t = (cur_ms() - s.pg.t0) / 1000;
	m_fill(60, y - 4, W - 120, 330, C_BG);
	if (e) {
		m_text(72, y, restore ? "Restore stopped" : "Backup failed", 2, C_FAIL, 0);
		logl(s.logy0 + 48 * (s.nlog < 8 ? s.nlog : 7), 2, e, C_FAIL);
	} else {
		snprintf(l, sizeof(l), restore ? "Restore from backup %02u complete" : "Backup %02u complete", num);
		m_text(72, y, l, 2, C_OK, 0);
		bar(y + 54, 1, 1, C_BATT);
		size_txt(a, s.pg.total / (restore ? 3 : 2));
		snprintf(l, sizeof(l), "%s in %u min %u s", a, t / 60, t % 60);
		m_text(72, y + 104, l, 2, C_LABEL, 0);
		if (!restore) {
			snprintf(l, sizeof(l), "Saved in MORPHEUS/BACKUP%02u (BACKUP.TXT)", num);
			logl(s.logy0 + 48 * (s.nlog < 8 ? s.nlog : 7), 0, l, C_ITEM);
		}
	}
	m_fill(60, FOOT_Y - 16, FOOT_WW, 50, C_BG);
	m_text(72, FOOT_Y, T_PBACK, 2, C_LABEL, 0);
	m_flush();
	WAIT_END("< Back");
}
#endif

/* ---------- list of backups ---------- */
#define VIS 12                          /* rows on screen */
static void set_row(int y, struct bset *b, int on, int newest, int grey)
{
	char t[RT(48)], sz[16];
	int fg = on ? C_WHITE : grey ? C_SOON : C_ITEM, lc = on ? C_WHITE : grey ? C_SOON : C_LABEL;
	zrow(y - 6, 96, on, SEL_C, 0);
	snprintf(t, sizeof(t), "Backup %02u", b->num);
	m_text(72, y, t, 2, fg, 0);
	if (b->ok) {
		size_txt(sz, b->bytes);
		rtext(y, sz, fg);
#ifdef MORPHEUS_MULTI
		if (b->rom != 1)
			snprintf(t, sizeof(t), "ROM %u . %u partitions%s", b->rom, b->nparts, newest ? TR(" . newest") : "");
		else
#endif
		snprintf(t, sizeof(t), "%u partitions%s", b->nparts, newest ? TR(" . newest") : "");
		m_text(72, y + 46, t, 2, lc, 0);
		rtext(y + 46, b->mine ? "this phone" : "ANOTHER PHONE", on ? C_WHITE : b->mine ? lc : C_WARN);
	} else
		m_text(72, y + 46, "incomplete (no BACKUP.TXT)", 2, on ? C_WHITE : C_WARN, 0);
}

#ifdef MORPHEUS_DEV
struct setl { struct bset *s; int restore; };
static void set_rowz(void *ctx, int i, int y, int on)          /* for the moving list: y = top of the row's area */
{
	struct setl *l = ctx;
	set_row(y + 6, &l->s[i], on, i == 0, l->restore && !l->s[i].ok);
}
#endif

/* returns the chosen index, or -1 for Back. restore: incomplete backups can't be chosen */
static int set_pick(const char *title, struct bset *s, int n, int restore)
{
	int sel, top = 0, k, i, y, by;
#ifdef MORPHEUS_DEV
	struct setl sl = { s, restore };
#endif
	page(title, "VOL: navigate   POWER: select");
	for (sel = 0; sel < n && restore && !s[sel].ok; sel++)
		;
	for (;;) {
		if (sel < n) {
			if (sel < top)
				top = sel;
			if (sel >= top + VIS)
				top = sel - VIS + 1;
		}
		body_clear();
		y = section(Y_TOP, "CHOOSE A BACKUP", 0);
		for (i = top; i < n && i < top + VIS; i++, y += 108)
			set_row(y, &s[i], i == sel, i == 0, restore && !s[i].ok);
		if (n > VIS) {
			char t[32];
			snprintf(t, sizeof(t), "%d-%d of %d", top + 1, i, n);
			rtext(Y_TOP, t, C_LABEL);
#ifdef MORPHEUS_DEV
			if (TU()) {
				TU()->scroll = 1;
				TU()->sl = (struct scl){ set_rowz, &sl, Y_TOP + 54 - 6, 108, VIS, n, top, sel };
			}
#endif
		}
		m_fill(60, y - 16, W - 120, 3, C_FRAME);
		by = y + 20;
		item(by, "Back", "return", sel == n, 0);
		m_flush();
		k = get_key();
		if (k == 2)
			return sel == n ? -1 : sel;
#ifdef MORPHEUS_DEV
		if (k == TK_BACK)
			return -1;
		if (k == TK_SCROLL) {                   /* keep the bar on a row that is in view */
			top = TU()->sl.top;
			if (sel < n && sel < top)
				sel = top;
			if (sel < n && sel >= top + VIS)
				sel = top + VIS - 1;
			while (sel < n && restore && !s[sel].ok)
				if (++sel >= top + VIS)
					sel = n;
			continue;
		}
#endif
		do
			sel = (sel + (k ? 1 : n)) % (n + 1);
		while (sel < n && restore && !s[sel].ok);
	}
}

static struct bset *load_sets(u32 *n)
{
	char msg[96];
	u32 mb;
	struct bset *s = malloc(sizeof(*s) * MAXSET);
	*n = 0;
	if (!s)
		return 0;
	if (!sd_start(&mb, msg))
		backup_sets(s, n, msg);
	sd_hw_off();
	return s;
}

/* ---------- backup / restore / delete ---------- */
static void do_backup(u8 *st, struct info *in)
{
	struct pick *p = malloc(sizeof(*p));
	u32 i;
	if (!p)
		return;
	memset(p, 0, sizeof(*p));
	for (i = 0; i < NPART; i++) {
		p->size[i] = part_size(parts[i].name);
		if (p->size[i])
			p->avail |= 1u << i;
	}
	p->mask = p->avail & ~(1u << SUPER);   /* default: everything but the big one */
	p->freeb = in->freeb > (4u << 20) ? in->freeb - (4u << 20) : 0;   /* room for folders + list */
	p->num = in->hi + 1;
	page("BACKUP", "VOL: navigate   POWER: tick / select");
	if (pick_run(p))
		run_job(0, 0, p->mask, 0);
	free(p);
}

static void do_restore(u8 *st)
{
	struct pick *p = malloc(sizeof(*p));
	struct bk *b = malloc(sizeof(*b) * NPART);
	struct bset *set;
	char ser[64], msg[96], t[48], a[16];
	u32 i, n;
	int c;
	set = load_sets(&n);
	if (!p || !b || !set)
		goto out;
	while ((c = set_pick("RESTORE", set, (int)n, 1)) >= 0) {
		memset(p, 0, sizeof(*p));
		if (sd_start(&i, msg) || backup_read(set[c].num, b, ser, msg)) {
			sd_hw_off();
			continue;
		}
		sd_hw_off();
		p->restore = 1;
		p->b = b;
		p->num = set[c].num;
		p->other = !streq(ser, phone_serial());
		for (i = 0; i < NPART; i++) {
			p->size[i] = b[i].size;
			if (b[i].present && part_size(parts[i].name) == b[i].size && !(p->other && parts[i].group == G_RADIO))
				p->avail |= 1u << i;
		}
		page("RESTORE", "VOL: navigate   POWER: tick / select");
		while (pick_run(p)) {
			const char *l[4];
			int k = 0, radio = 0;
			for (i = 0; i < NPART; i++)
				radio |= (p->mask >> i & 1) && parts[i].group == G_RADIO;
			if ((p->mask >> SUPER & 1) && (p->mask & super_needs() & p->avail) != (super_needs() & p->avail))
				continue;               /* rules() keeps this from happening */
			size_txt(a, pick_bytes(p));
			snprintf(t, sizeof(t), "Overwrites %s on this phone.", a);
			l[k++] = t;
			if (radio)
				l[k++] = "Includes Radio / IMEI: this phone only.";
			l[k++] = "Checked first; read back after.";
			l[k++] = "VOL: choose   POWER: confirm";
			if (confirm(radio ? "Restore Radio / IMEI?" : "Restore these partitions?", l, k)) {
				run_job(1, p->num, p->mask, b);
				goto out;
			}
			page("RESTORE", "VOL: navigate   POWER: tick / select");
		}
	}
out:
	if (p)
		free(p);
	if (b)
		free(b);
	if (set)
		free(set);
}

static void do_delete(void)
{
	struct bset *set;
	char t[48], l1[48], l2[48], msg[96], a[16];
	const char *e, *l[3];
	u32 n, mb;
	int c, y;
	set = load_sets(&n);
	if (!set)
		return;
	while ((c = set_pick("DELETE A BACKUP", set, (int)n, 0)) >= 0) {
		snprintf(t, sizeof(t), "Delete backup %02u?", set[c].num);
		if (set[c].ok) {
			size_txt(a, set[c].bytes);
			snprintf(l1, sizeof(l1), "%u partitions, %s.", set[c].nparts, a);
			snprintf(l2, sizeof(l2), "Frees %s. Can't be undone.", a);
		} else {
			snprintf(l1, sizeof(l1), "Incomplete backup.");
			snprintf(l2, sizeof(l2), "Can't be undone.");
		}
		l[0] = l1;
		l[1] = l2;
		l[2] = "VOL: choose   POWER: confirm";
		if (!confirm(t, l, 3))
			continue;
		page("DELETE A BACKUP", "Do not remove the card");
		y = section(Y_TOP, "PROGRESS", 0);
		snprintf(t, sizeof(t), "Deleting backup %02u ...", set[c].num);
		m_text(72, y, t, 2, C_ITEM, 0);
		m_flush();
		e = sd_start(&mb, msg);
		if (!e)
			e = backup_delete(set[c].num, msg);
		sd_hw_off();
		if (e) {
			logl(y + 54, 2, e, C_FAIL);
			m_fill(60, FOOT_Y - 16, FOOT_WW, 50, C_BG);
			m_text(72, FOOT_Y, T_PBACK, 2, C_LABEL, 0);
			m_flush();
			WAIT_END("< Back");
		}
		free(set);
		set = load_sets(&n);
		if (!set || !n)
			break;
	}
	if (set)
		free(set);
}

/* ---------- SD card screen ---------- */
enum { A_BACKUP, A_RESTORE, A_DELETE, A_BACK, NA };

static void card_screen(u8 *st)
{
	char msg[96], line[64], a[16];
	struct info in;
	int y, ay, sel, k, i, grey[NA];
	const char *desc[NA];
	static const char *const name[NA] = { "Back up", "Restore", "Delete a backup", "Back" };
again:
	page("SD CARD", "VOL: navigate   POWER: select");
	m_text(72, Y_TOP, "Reading the card ...", 2, C_LABEL, 0);
	m_flush();
	card_info(&in, msg, 1);
	sd_hw_off();
	body_clear();
	y = section(Y_TOP, "CARD", 0);
	if (in.err) {
		y = kv(y, "Name", "-", C_SOON);
		y = kv(y, "Size", "-", C_SOON);
	} else {
		y = kv(y, "Name", in.name, C_ITEM);
		snprintf(line, sizeof(line), "%s  %s", in.size, in.fat ? FS_NAME(in) : TR(FS_NOT));
		y = kv(y, "Size", line, in.fat ? C_ITEM : C_WARN);
		snprintf(line, sizeof(line), "%s (%d%%)", in.free, in.pct);
		y = kv(y, "Free", in.free[0] ? line : "-", in.free[0] ? C_ITEM : C_SOON);
	}
	if (in.nsets) {
		size_txt(a, in.bkbytes);
		snprintf(line, sizeof(line), "%u backup%s, %s", in.nsets, PL(in.nsets), a);
	}
	y = kv(y, "Backups", in.nsets ? line : "none", in.nsets ? C_ITEM : C_SOON);
	grey[A_BACKUP] = in.err || !in.fat;
	grey[A_RESTORE] = grey[A_DELETE] = grey[A_BACKUP] || !in.nsets;
	grey[A_BACK] = 0;
	desc[A_BACKUP] = grey[A_BACKUP] ? "card not usable" : "make a new backup";
	desc[A_RESTORE] = in.nsets ? "choose a backup" : "no backup on the card";
	desc[A_DELETE] = in.nsets ? "free space on the card" : "no backup on the card";
	desc[A_BACK] = "return";
	y = section(y + 34, "ACTIONS", 1);
	ay = y;
	sel = grey[A_BACKUP] ? A_BACK : A_BACKUP;
	for (i = 0; i < NA; i++)
		item(ay + IROW * i, name[i], desc[i], i == sel, grey[i]);
	y = section(ay + IROW * NA + 64, "LOG", 1);
	if (in.err)
		logl(y, 2, in.err, C_ITEM);
	else {
		snprintf(line, sizeof(line), "Card ready: %s, %s", in.name, in.size);
		logl(y, 0, line, C_ITEM);
		if (!in.fat)
			logl(y + 48, 1, FS_NOT_LOG, C_ITEM);
		else if (in.nsets) {
			snprintf(line, sizeof(line), "%u backup%s in MORPHEUS/, newest: %02u", in.nsets,
				 PL(in.nsets), in.hi);
			logl(y + 48, 3, line, C_ITEM);
		} else
			logl(y + 48, 3, "No backup on the card yet", C_ITEM);
		if (batt_low() && batt_level() >= 0)
			logl(y + 96, 1, "Battery below 30%: better charge first", C_ITEM);
	}
	m_flush();
	for (;;) {
		k = get_key();
		if (k == 2) {
			if (sel == A_BACK)
				break;
			if (sel == A_BACKUP)
				do_backup(st, &in);
			else if (sel == A_RESTORE)
				do_restore(st);
			else
				do_delete();
			goto again;
		}
		i = sel;
		do
			sel = (sel + (k ? 1 : NA - 1)) % NA;
		while (grey[sel]);
		if (sel != i) {
			item(ay + IROW * i, name[i], desc[i], 0, grey[i]);
			item(ay + IROW * sel, name[sel], desc[sel], 1, grey[sel]);
			m_flush();
		}
	}
}

#ifndef MORPHEUS_DEV
/* ---------- device list (External storage) ---------- */
void storage_open(u8 *st)
{
	char msg[96], l[64];
	struct info in;
	int sel = 0, k, y, have;
	for (;;) {
		page("EXTERNAL STORAGE", "VOL: navigate   POWER: select");
		m_text(72, Y_TOP, "Looking for storage ...", 2, C_LABEL, 0);
		m_flush();
		memset(&in, 0, sizeof(in));
		have = sd_present();
		if (have) {
			card_info(&in, msg, 0);
			sd_hw_off();
			have = !in.err;
		}
		body_clear();
		y = section(Y_TOP, "DEVICES", 0);
		for (;;) {
			int yy = y;
			/* SD card: two lines + usage bar */
			m_fill(60, yy - 6, W - 120, 140, sel == 0 && have ? SEL_C : C_BG);
			k = sel == 0 && have ? C_WHITE : have ? C_ITEM : C_SOON;
			m_text(72, yy, "SD card", 2, k, 0);
			if (have) {
				snprintf(l, sizeof(l), "%s  %s", in.name, in.size);
				rtext(yy, l, k);
				if (in.fat)
					snprintf(l, sizeof(l), "%s free . %d%% available", in.free, in.pct);
				else
					snprintf(l, sizeof(l), FS_NOT);
				m_text(72, yy + 46, l, 2, sel == 0 ? C_WHITE : C_LABEL, 0);
				m_box(72, yy + 92, W - 144, 24, k);
				if (in.fat)
					m_fill(76, yy + 96, (W - 152) * (100 - in.pct) / 100, 16,
					       sel == 0 ? C_WHITE : in.pct < 10 ? C_WARN : C_BLUE);
			} else {
				rtext(yy, in.err && sd_present() ? "card error" : "no card", k);
				m_text(72, yy + 46, in.err && sd_present() ? in.err : "insert a microSD card", 2, C_SOON, 0);
			}
			yy += 152;
			m_fill(60, yy - 6, W - 120, 96, C_BG);
			m_text(72, yy, "USB drive", 2, C_SOON, 0);
			rtext(yy, "not supported", C_SOON);
			m_text(72, yy + 46, "lk has no USB host (OTG) driver", 2, C_SOON, 0);
			yy += 120;
			m_fill(60, yy - 28, W - 120, 3, C_FRAME);
			item(yy, "Refresh", "look again", sel == 1, 0);
			item(yy + 48, "Back", "return to the menu", sel == 2, 0);
			m_flush();
			k = get_key();
			if (k == 2)
				break;
			do
				sel = (sel + (k ? 1 : 2)) % 3;
			while (sel == 0 && !have);
		}
		if (sel == 2)
			break;
		if (sel == 0)
			card_screen(st);
	}
	*(char **)(st + B_DESC5) = 0;
	*(u32 *)(st + B_SOON) |= 1u << STORE;
	storage_probe(st);                      /* the menu row may have changed (card swapped) */
}
#endif
