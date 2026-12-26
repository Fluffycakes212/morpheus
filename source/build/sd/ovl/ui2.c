/* Morpheus new look (developer build, MORPHEUS_DEV): MORPHEUS title + red DEVELOPER MODE tag, one status line (model . slot . battery), the active ROM
 * line, a breadcrumb, big (x3) rows with '>' for lists, one help line for the highlighted row, framed pop-ups.
 * Included by storage.c after its key helpers; every C screen of the developer build draws its top with ui_top().
 * No .data/.bss in the storage code: the menu's state block is reached through x28 (ST()). */

#define B_W_ 8
#define B_H_ 12
#define B_CRASH_ 32
#define B_MV_ 36
#define B_PCT_ 40
#define B_REASON_ 48
#define B_SLOT_ 128
#define XL 72                           /* text column */
#define XR (W - 72)                     /* right edge of text */
#define ROW3 96                         /* x3 row pitch */

static u8 *ST(void);
#include "cfg.c"
#include "look.c"
#include "tpui.c"

static u8 *ST(void)
{
	u8 *p;
	__asm__("mov %0, x28" : "=r"(p));
	return p;
}

static int tw3(const char *s) { return slen(tr(s)) * CW * 3; }
static void ctext(int y, const char *t, int sc, int c) { m_text((W - slen(tr(t)) * CW * sc) / 2, y, t, sc, c, 0); }

static int charging(void)
{
	u16 v = 0;
	pwrap(0, 0xa88, 0, &v);          /* MT6358 CHR_CON0 bit 5: charger in (0x60 seen with USB in) */
	return !!(v & 0x20);
}

/* The level is Android's own: it saves it in the clock chip, RTC_AL_MTH 0x5aa bits 8..14 (kernel mt6358_battery.ko rtc_ui_soc_set, cell fg_soc).
 * The guess from the voltage (B_PCT_, the asm menu) is not used any more: it said 24 % next to Android's 38 %. */
static int batt_saved(void)                     /* 1..100, 0 = none */
{
	u16 v = 0;
	pwrap(0, 0x5aa, 0, &v);
	v = v >> 8 & 0x7f;
	return v <= 100 ? v : 0;
}
static int batt_level(void)                     /* -1 = unknown */
{
	int v = batt_saved();
	return v ? v : -1;
}
#define BATT_MIN 30
static int batt_low(void) { return !charging() && batt_level() < BATT_MIN; }       /* unknown counts as low: the question says so */

#include "sysver.c"
static u32 android_ver(void)                    /* of the ROM and slot in use, 0 = unknown */
{
	const char *s = slot_suffix();
	return sys_ver("super", s && s[0] ? s[1] : 'a') >> 25;
}

/* the status line: clock . slot . battery */
#ifdef MORPHEUS_PUB
#define ST_X 336                        /* first column right of MORPHEUS */
#else
#define ST_X 428                        /* right of MORPHEUS + DEV */
#endif
static void ui_status_at(int y, int right)      /* right: ends at the text margin (slim top), else centred */
{
	u8 *st = ST();
	const char *slot = (const char *)(st + B_SLOT_);
	int pct = batt_level(), chg = charging(), x, tot, c;
	char b[8], cb[32], *ck = cb;
	struct tui *u = TU();
	clock_txt(cb, sizeof(cb));
	if (u)
		memcpy(u->clk, cb, sizeof(cb));
	if (!right)
		m_fill(60, y - 2, W - 120, 36, C_BG);
	if (pct >= 0)
		snprintf(b, sizeof(b), "%d%%", pct);
	else
		snprintf(b, sizeof(b), "?");
	tot = tw(ck) + tw(slot) + tw(b) + 48 + 2 * 56 + (chg ? 32 : 0);
	if (right && XR - tot < ST_X) {         /* 12-hour clock, charging: no room for the weekday */
		while (*ck && *ck != ' ')
			ck++, tot -= CW * 2;
		if (*ck)
			ck++, tot -= CW * 2;
	}
	x = right ? XR - tot : (W - tot) / 2;
	m_text(x, y, ck, 2, C_ITEM, 0);
	x += tw(ck) + 24;
	m_fill(x + 2, y + 14, 6, 6, C_LABEL);
	x += 32;
	m_text(x, y, slot, 2, slot_suffix()[1] == 'b' ? C_WARN : C_ITEM, 0);
	x += tw(slot) + 24;
	m_fill(x + 2, y + 14, 6, 6, C_LABEL);
	x += 32;
	m_box(x, y + 2, 36, 24, C_ITEM);
	m_fill(x + 36, y + 9, 4, 10, C_ITEM);
	c = pct > 30 ? C_BATT : pct > 15 ? C_WARN : C_FAIL;
	if (pct >= 0)
		m_fill(x + 4, y + 6, 28 * (pct > 100 ? 100 : pct) / 100, 16, c);
	m_text(x + 48, y, b, 2, C_ITEM, 0);
	if (chg)
		m_text(x + 48 + tw(b) + 16, y, "+", 2, C_BATT, 0);
}

static void ui_status(void) { m_fill(ST_X, 148, W - ST_X, 44, C_BG); ui_status_at(152, 1); }

/* 1 = the minute on the screen is over (asks the chip once a second) */
static int clock_due(struct tui *u)
{
	char ck[32];
	u32 now = cur_ms();
	if (now - u->ckt < 1000)
		return 0;
	u->ckt = now;
	clock_txt(ck, sizeof(ck));
	return !streq(ck, u->clk);
}

/* called while a screen waits for a key */
static void clock_tick(void)
{
	struct tui *u = TU();
	if (!u || u->go || u->down || (u->nd && u->ns[u->nd - 1] == N_POP))     /* behind a pop-up it stays dark */
		return;
	if (u->tick) {
		if (cur_ms() - u->ckt >= 1000) {
			u->ckt = cur_ms();
			u->tick();
			m_flush();
		}
	} else if (u->clk[0] && clock_due(u)) {
		ui_status();
		m_flush();
	}
}

/* the compact top of every screen (one line, no block title); returns the first body y */
#define BODY_Y_ 310
static int ui_top(const char *crumb)
{
	u8 *st = ST();
	const char *rom = *(const char **)(st + B_ROMN), *roms = *(const char **)(st + B_DESC(ROMSEL));
	int x = XL - 12, y = 134;
	char l[96];
	th_apply();
	m_fill(0, 0, W, *(u32 *)(st + B_H_), C_BG);
	zreset();
	nav_to(crumb);
	(m_text)(x + 3, y + 3, "MORPHEUS", 4, C_DEPTH, 0);
	(m_text)(x, y, "MORPHEUS", 4, C_TITLE, 0);
#ifndef MORPHEUS_PUB
	x += 8 * CW * 4 + 22;
	m_fill(x, y + 12, 3 * CW * 2 + 24, 40, C_RED);
	(m_text)(x + 12, y + 16, "DEV", 2, C_WHITE, 0);
#endif
	ui_status();
	m_fill(60, 222, W - 120, 3, C_FRAME);
	m_text(XL, 248, crumb ? crumb : "MENU", 2, C_LABEL, 0);
	if (!crumb && (rom || roms)) {
		u32 av = android_ver();
		if (av)
			snprintf(l, sizeof(l), "ROM: %s  .  Android %u  .  %s", rom ? rom : "?", av, roms ? roms : "");
		if (!av || slen(l) > 50)        /* a long ROM name: the Android version does not fit next to "MENU" */
			snprintf(l, sizeof(l), "ROM: %s  .  %s", rom ? rom : "?", roms ? roms : "");
		(m_text)(XR - (int)slen(l) * CW * 2, 248, l, 2, C_LABEL, 0);
	}
	return crumb ? 322 : 314;
}

/* the key help; with touch on it says so */
static void foot_help(const char *t)
{
	int x = XL;
	if (touch_on()) {
		if (t[0] == 'V' && t[1] == 'O')
			t = "TOUCH or VOL / POWER";
		else if (t[0] == 'P' && t[1] == 'O' && t[5] == ':')
			x = m_text(x, FOOT_Y, "TAP or ", 2, C_LABEL, 0);
	}
	m_text(x, FOOT_Y, t, 2, C_LABEL, 0);
}

static void ui_foot(const char *help)
{
	m_fill(0, FOOT_RULE_Y - 4, W, 120, C_BG);
	m_fill(60, FOOT_RULE_Y, W - 120, 2, C_FRAME);
	foot_help(help);
	m_text(XR - tw("Morpheus " VER_NO), FOOT_Y, "Morpheus " VER_NO, 2, VER_C, 0);
}

static int ui_slim(const char *crumb, const char *help) { ui_top(crumb); ui_foot(help); return 322; }

/* the old screens' page(): new top, the title as breadcrumb */
static void page(const char *title, const char *help)
{
	ui_top(title);
	ui_foot(help);
}

static void body_clear(void)
{
	m_fill(60, BODY_Y_, W - 120, FOOT_RULE_Y - BODY_Y_ - 4, C_BG);
	zreset();
}

/* old-style x2 row (lists inside storage / ROM screens), blue bar when selected */
static void item(int y, const char *name, const char *desc, int on, int grey)
{
	zrow(y - 20, 76, on, C_BLUE, is_back(name));
	m_text(XL, y, name, 2, on ? C_WHITE : grey ? C_SOON : C_ITEM, 0);
	m_text(560, y, desc, 2, on ? C_WHITE : grey ? C_SOON : C_LABEL, 0);
}

/* ---------- pop-up: framed box, No (default) / yes; yes = 0: only OK. danger: red frame + red Yes. With touch, the Yes
 * of a danger question must be held for 2 s; keys work as always ---------- */
#define BTN_W 350
#define BTN_H 130
static int ui_ask_c(const char *title, const char *const *lines, const u8 *cols, int n, const char *yes, int danger)       /* cols: a colour per line, 0 = the usual one */
{
	int hint = yes && (danger == 2 || (danger && touch_on()));      /* danger 2: POWER must be held as well */
	int bw = 860, bh = 170 + 44 * (n + hint) + BTN_H + 50, bx = (W - bw) / 2, by = 900, i, k, sel = 0, fr = danger ? C_RED : C_FRAME;
	int wide = yes && slen(tr(yes)) > 13, bwd = wide ? 390 : BTN_W, big = wide ? 15 : 13;
	const char *no = !yes ? "OK" : (yes[0] == 'Y' && yes[1] == 'e' && yes[2] == 's' && !yes[3]) ? "No" : "Cancel";
	if (TU())
		TU()->lab = yes && (int)slen(tr(yes)) <= big ? yes : 0;
	zreset();                                       /* the rows under the pop-up can't be tapped */
	nav_pop(bx, by, bw, bh);
	m_fill(bx, by, bw, bh, C_BG);
	m_box(bx, by, bw, bh, fr);
	m_box(bx + 4, by + 4, bw - 8, bh - 8, fr);
	ctext(by + 40, title, slen(tr(title)) <= 33 ? 3 : 2, C_WHITE);
	for (i = 0; i < n; i++)
		ctext(by + 120 + 44 * i, lines[i], 2, cols && cols[i] ? cols[i] : C_ITEM);
	if (hint)
		ctext(by + 120 + 44 * n, danger == 2 && !touch_on() ? "Choose it, then hold POWER for 2 seconds." : "Hold the red button for 2 seconds.", 2, C_WARN);
	m_fill(0, FOOT_Y - 8, 700, 40, C_BG);
	foot_help(yes ? "VOL: choose   POWER: confirm" : "POWER: OK");
	for (;;) {
		for (i = 0; i < (yes ? 2 : 1); i++) {
			const char *t = i ? yes : no;
			int x = wide ? bx + 30 + i * 410 : yes ? bx + 50 + i * (BTN_W + 60) : (W - BTN_W) / 2, y = by + bh - BTN_H - 40, on = sel == i;
			m_fill(x, y, bwd, BTN_H, on ? (i && danger ? C_RED : C_BLUE) : C_BG);
			m_box(x, y, bwd, BTN_H, on ? C_WHITE : i && danger ? C_RED : C_FRAME);
			m_text(x + (bwd - ((int)slen(tr(t)) <= big ? tw3(t) : tw(t))) / 2, y + (BTN_H - 48) / 2 + ((int)slen(tr(t)) <= big ? 0 : 8), t,
			       (int)slen(tr(t)) <= big ? 3 : 2, on ? C_WHITE : C_ITEM, 0);
			zadd(x, y, bwd, BTN_H, on, !i, i && hint ? danger : 0);
		}
		m_flush();
		k = get_key();
		if (k == TK_USB)
			return 0;
		if (k == TK_DRAW)
			continue;
		if (k == TK_HELD)
			return 1;
		if (k == 2)
			return sel;
		if (k < 2)
			sel = yes && !sel;
	}
}

static int ui_ask(const char *title, const char *const *lines, int n, const char *yes, int danger) { return ui_ask_c(title, lines, 0, n, yes, danger); }

/* ---------- lists: x3 rows, '>' = opens a list. Two looks: big framed rows with one help line under the list (main
 * menu), or the help as a second line in each row ---------- */
struct ent { const char *name, *help; int sub, id; };    /* sub: 1 = '>', TWO / TWO_R = a tap starts something */
#define TWO 2
#define TWO_R 3
struct lst {
	const char *crumb;
	struct ent *e;
	int n, y0, big;
};
#define BIGP 150
#define TWOP 140

static int ui_pitch(struct lst *l) { return l->big ? BIGP : TWOP; }

static void ui_row(struct lst *l, int i, int on)
{
	int y = l->y0 + i * ui_pitch(l);
	struct ent *e = &l->e[i];
	int h = l->big ? 136 : 126, one = l->big || is_back(e->name) || !e->help;
	zrow(y, h, on, C_BLUE, is_back(e->name));
	if (l->big && !on)
		m_box(60, y, W - 120, h, C_FRAME);
	y += one ? (h - 48) / 2 : 14;
	m_text(XL + 20, y, e->name, 3, on ? C_WHITE : C_ITEM, 0);
	if (!one)
		m_text(XL + 20, y + 60, e->help, 2, on ? C_WHITE : C_LABEL, 0);
	if (e->sub >= TWO)
		ztwo(e->sub - 1);
	else if (e->sub)
		m_text(XR - 20 - CW * 3, l->y0 + i * ui_pitch(l) + (h - 48) / 2, ">", 3, on ? C_WHITE : C_LABEL, 0);
}

static int ui_help_y(struct lst *l) { return l->y0 + l->n * ui_pitch(l); }

static void ui_help(struct lst *l, const char *t)        /* big rows only */
{
	int y = ui_help_y(l);
	m_fill(60, y + 14, W - 120, 48, C_BG);
	m_text(XL, y + 18, t ? t : "", 2, C_ITEM, 0);
}

static void ui_list_draw(struct lst *l, int sel)
{
	int i;
	for (i = 0; i < l->n; i++)
		ui_row(l, i, i == sel);
	if (l->big)
		ui_help(l, l->e[sel].help);
}

static void ui_move(struct lst *l, int *sel, int k)
{
	ui_row(l, *sel, 0);
	*sel = (*sel + (k ? 1 : l->n - 1)) % l->n;
	ui_row(l, *sel, 1);
	if (l->big)
		ui_help(l, l->e[*sel].help);
	m_flush();
}

/* a list screen; returns the chosen entry's id. warn: one line above the list (0 = none) */
static int ui_pick_w(const char *crumb, struct ent *e, int n, int sel, const char *warn)
{
	struct lst l = { crumb, e, n, 0, 0 };
	int k;
	l.y0 = ui_top(crumb) + 10;
	if (warn) {
		m_text(XL, l.y0, warn, 2, C_WARN, 0);
		l.y0 += 60;
	}
	ui_foot("VOL: move   POWER: select");
	ui_list_draw(&l, sel);
	m_flush();
	for (;;) {
		k = get_key();
		if (k == 2 || k == TK_USB)
			return k == 2 ? e[sel].id : 0;
		ui_move(&l, &sel, k);
	}
}
static int ui_pick(const char *crumb, struct ent *e, int n, int sel) { return ui_pick_w(crumb, e, n, sel, 0); }

/* a message with OK */
/* 1 = go on. Low: the user may go on anyway, by holding for 2 seconds. what: the line that says what can happen; min: below it never (0 = always asks) */
static int batt_go(const char *what, int min)
{
	int v = batt_level();
	char t[RT(48)];
	const char *l[4];
	if (!batt_low())
		return 1;
	if (v >= 0)
		snprintf(t, sizeof(t), "The battery is at %d %%. Advised: 30 %% or more.", v);
	else
		snprintf(t, sizeof(t), "Advised: 30 %% or more.");
	l[0] = t;
	if (v >= 0 && v < min) {
		snprintf(t, sizeof(t), "The battery is at %d %%. Needed: %d %% or more.", v, min);
		l[1] = "Plug in the charger, then try again.";
		ui_ask("Battery is low", l, 2, 0, 0);
		return 0;
	}
	l[1] = "If the phone turns off while writing,";
	l[2] = what;
	l[3] = "Best: plug in the charger first.";
	return ui_ask(v >= 0 ? "Battery is low" : "Battery level not known", l, 4, "Proceed anyway", 2) == 1;
}

static void ui_msg(const char *title, const char *a, const char *b, int bad)
{
	const char *l[2] = { a, b };
	ui_ask(title, l, b ? 2 : 1, 0, bad);
}

/* the end of a job: one button above the footer (a tap beside it does nothing, so the result can't vanish unread) */
#define END_Y (FOOT_RULE_Y - 150)
static void wait_end(const char *label)
{
	m_fill(60, END_Y, W - 120, 130, C_BLUE);
	m_box(60, END_Y, W - 120, 130, C_WHITE);
	ctext(END_Y + 41, label, 3, C_WHITE);
	zreset();
	zadd(60, END_Y, W - 120, 130, 1, 1, 0);
	if (TU())
		TU()->fresh = 1;
	m_flush();
	{
		int k;
		while ((k = get_key()) != 2 && k != TK_USB)
			;
	}
}
