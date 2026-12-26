/* Free tapping in the developer menu.
 * Every row a screen draws with zrow() / zadd() is also a touch area. A tap on a row is turned into the key presses that
 * lead to it: VOL up / down until that row is the highlighted one, then POWER. So each screen works with keys and touch,
 * and a tap can only do what the keys can do. A row the keys skip (grey) is not opened: the walk stops next to it.
 *   finger down          lights the row up at once (not in long lists, where it may become a scroll)
 *   tap                  opens the row when the finger lifts on it. Only the row itself counts, not the gaps
 *   tap, tap again       rows that leave the menu (ztwo): the first tap asks "Tap again to start" for 3 s
 *   up / down            long lists follow the finger and run out, text pages turn
 *   swipe from the left  back
 *   hold 2 s             the red button of a risky question (a short tap on it does nothing)
 * Touches in the first 0.4 s of a new screen or pop-up are ignored (a fast double tap hit what opened under the finger).
 * Touch needs the firmware file on the SD card (touch.c tp_start); without it only the keys work.
 * State: second page of the storage code's RAM (dev.c fb_ram). Included by ui2.c. */
struct zn { short x, y, w, h; u8 hot, back, hold, two, rep; };         /* rep: presses again while it is held (+ / - buttons) */
#define ZMAX 72
#define NS_MAX 12
/* a list longer than the screen: row i is drawn with its touch area starting at y */
struct scl { void (*row)(void *ctx, int i, int y, int on); void *ctx; int y0, pitch, vis, n, top, sel; };
/* screen timings for lk's log (anim.c show_rows), counter ticks */
struct perf { u32 n, rows, cp, cl, tr, mx, an, af, ams, seen; };

struct tui {
	struct tpst t;
	int on, nz;
	struct zn z[ZMAX];
	int down, mute, relseen, bad0;          /* finger on the glass; ignore it until it lifts; chip reports lifting */
	int sx, sy, x, y;
	u32 last, poll, rep;
	int go, gx, gy, dir, steps;             /* walking to the row at gx, gy (go 2: only light it up) */
	u32 t0, n0, gap;                        /* this touch, for the log: start, reports before it, longest wait between two */
	int pend;                               /* seen during an animation: 1 = lifted, 2 = finger down */
	int cur, noz;                           /* last row added; noz: rows are drawn for a moving list, no touch areas */
	int arm, ax, ay;                        /* this row was tapped once */
	u32 keyt;                               /* any_key(): last look */
	u32 armt, armd, guard;                  /* since when, last drawn; no touches before guard */
	struct scl sl;
	/* anim.c */
	u8 *raw, *bb, *fb, *strip, *st;         /* bb: the buffer everything is drawn into, 0 = straight to the display fb */
	u32 ns[NS_MAX];
	char clk[32];                           /* the clock as drawn; tick: drawn every second instead */
	void (*tick)(void);
	u32 ckt, rept;                          /* last look at the clock; next repeat */
	int repd, krep, rb;                     /* repeated already; by key; rb: an image waits in RAM (bootfrom.c) */
	int nd, nav, fresh, px, py, pw, ph;     /* screens opened; next flush: 1 / -1 slide, 2 pop-up; a new screen */
	int lx, ly, lw, lh, ltop;               /* the highlighted row on the display */
	const char *lab;                        /* text on the red button */
	struct perf pf;
	int tabs;                               /* a pager with buttons on top: a tap = that button, holding = options */
	/* touch stopped: only the chip starts again (tp_care) */
	const char *again;                      /* why; 0 = nothing to do */
	u32 chk, kt, kn, sayt;                  /* last question to the chip; last key; reports when a key last restarted it; message since */
	int ack, ackbad, fails, say;            /* the chip answers the question at all; wrong answers, restarts in a row; message on the footer */
	const char *sayb;                       /* second line of a message, when it is not fixed */
	char shotp[32];                         /* where the last screenshot went */
	void *ev;                               /* fastboot: get_key() waits for USB too (TK_USB); (void *)1 = only for the time limit */
	int evr, uev;                           /* what the wait gave; 1 = something came */
	u32 askt, askn;                         /* a question the PC waits for: since when, last sign of life */
	int scroll, pager;                      /* this screen: a list longer than the screen / a text pager */
};
_Static_assert(sizeof(struct tui) <= 0x1000, "touch state does not fit its page");
#define TP_HOLD_MS 2000
#define TP_SILENT 300                           /* ms without a report = the finger is gone */
#define TK_HELD 3                               /* get_key(): the red button was held */
#define TK_BACK 4                               /* get_key(): back swipe, the Back row is off screen */
#define TK_DRAW 5                               /* get_key(): holding stopped, draw the buttons again */
#define TK_SCROLL 6                             /* get_key(): the list moved, sl.top is its new first row */
#define TK_MORE 7                               /* get_key(): POWER or a finger was held (screens with tabs) */
#define TK_USB 8                                /* get_key(): a command came over USB, or the question's time is over; again until it is cleared */
#define TK_TAB 16                               /* get_key(): button TK_TAB + n was tapped */
#define MORE_MS 600
#define TWO_MS 3000
#define GUARD_MS 400

static struct tui *TU(void)                     /* 0 = no RAM page (then no touch) */
{
	u64 t;
	__asm__ volatile("mrs %0, tpidr_el0" : "=r"(t));
	return t == OVL_RAM ? (struct tui *)(OVL_RAM + 0x1000) : 0;
}
static int usb_came(void) { struct tui *u = TU(); return u && u->uev; }
static int tw3(const char *s);
static int touch_on(void) { struct tui *u = TU(); return u && u->on; }
static const char *pback(void) { return touch_on() ? "TOUCH or POWER: back" : "POWER: back"; }

#include "anim.c"

static int z_hot(struct tui *u)
{
	int i;
	for (i = 0; i < u->nz; i++)
		if (u->z[i].hot)
			return i;
	return -1;
}

/* the row that waits for its second tap: text at the right, a line at the bottom that runs out. Drawn on the display
 * only, so the row's own picture stays in the buffer */
static void arm_draw(struct tui *u)
{
	int i, y, w, ty;
	const char *t;
	struct zn *z;
	u32 el = cur_ms() - u->armt;
	for (i = 0; i < u->nz && !(u->z[i].x == u->ax && u->z[i].y == u->ay); i++)
		;
	if (i == u->nz || !u->z[i].hot || el >= TWO_MS) {
		u->arm = 0;
		return;
	}
	z = &u->z[i];
	t = z->two == 2 ? "Tap again to restart" : "Tap again to start";
	if (u->bb)
		draw_to(u, u->fb);
	if (z->h > 200) {                               /* a panel: along its bottom */
		y = z->y + z->h - 92;
		m_fill(z->x + 8, y, z->w - 16, 84, C_BLUE);
		m_text(z->x + (z->w - tw(t)) / 2, y + 22, t, 2, C_WHITE, 0);
		w = z->w - 16;
		m_fill(z->x + 8, y + 76, (int)((u64)w * (TWO_MS - el) / TWO_MS), 8, C_WHITE);
	} else {
		ty = z->y + (z->h == 126 ? 24 : (z->h - 32) / 2);
		m_fill(556, ty - 4, W - 60 - 556, 40, C_BLUE);
		m_text(W - 72 - tw(t), ty, t, 2, C_WHITE, 0);
		m_fill(z->x, z->y + z->h - 8, z->w, 8, C_BLUE);
		m_fill(z->x, z->y + z->h - 8, (int)((u64)z->w * (TWO_MS - el) / TWO_MS), 8, C_WHITE);
	}
	if (u->bb)
		draw_to(u, u->bb);
	u->armd = cur_ms();
}

/* a message on the footer for 3 s. On the display only, like arm_draw */
#define SAY_Y 2262
#define SAY_H 138
#define SAY_MS 3000
#define SAY_START 1
#define SAY_OK 2
#define SAY_BAD 3
#define SAY_SHOT 4
#define SAY_PC 5
#define SAY_NOSHOT 6
#define SAY_NONOW 7
static void say_box(int k)
{
	static const char *const t[][2] = { { "Touch stopped, starting it again", "The phone keeps running. The keys still work" },
		{ "Touch works again", "You can go on where you were" }, { "Touch does not answer", "Use VOL and POWER. Settings > Touch tries again" },
		{ "Screenshot saved", 0 }, { "The PC took a screenshot", "Sent over USB, not saved on the SD card" }, { "Screenshot not saved", 0 },
		{ "No screenshot now", "Not possible while writing" } };
	int c = k == SAY_START || k == SAY_PC || k == SAY_NONOW ? C_WARN : k == SAY_OK || k == SAY_SHOT ? C_BATT : C_FAIL;
	const char *b = t[k - 1][1] ? t[k - 1][1] : k == SAY_SHOT ? TU()->shotp : TU()->sayb;
	m_fill(60, SAY_Y, W - 120, SAY_H, C_BG);
	m_fill(60, SAY_Y, W - 120, 4, c);
	m_fill(60, SAY_Y + SAY_H - 4, W - 120, 4, c);
	m_fill(60, SAY_Y, 4, SAY_H, c);
	m_fill(W - 64, SAY_Y, 4, SAY_H, c);
	m_fill(84, SAY_Y + 34, 20, 20, c);
	m_text(124, SAY_Y + 20, t[k - 1][0], 3, C_WHITE, 0);
	m_text(124, SAY_Y + 82, b ? b : "", 2, C_ITEM, 0);
}
static void say_draw(struct tui *u)
{
	u64 at = (u64)ROWB * SAY_Y, n = (u64)ROWB * SAY_H;
	u8 *k = malloc(n + 64);
	if (!k) {
		draw_to(u, u->fb);
		say_box(u->say);
		draw_to(u, u->bb);
		return;
	}
	cp32(k, u->bb + at, n);                 /* drawn in the second buffer, shown in one go, and the page put back there */
	say_box(u->say);
	cp32(u->fb + at, u->bb + at, n);
	cp32(u->bb + at, k, n);
	free(k);
}

/* bring the drawn screen to the display. No update while a tap walks to its row: only the end result is shown */
static void zflush(void)
{
	struct tui *u = TU();
	int nav, h;
	if (!u || !u->bb) {
		if (u && u->go)
			return;
		if (u && u->fresh && u->nz)
			u->guard = cur_ms() + GUARD_MS, u->fresh = 0;
		if (u && u->arm)
			arm_draw(u);
		raw_flush();
		return;
	}
	if (u->go)
		return;
	nav = u->nav;
	u->nav = 0;
	if (u->fresh && u->nz) {
		u->guard = cur_ms() + GUARD_MS;
		u->fresh = 0;
	}
	h = z_hot(u);
	if (nav == 2)
		grow(u);
	else if (nav)
		slide(u, nav);
	else if (h >= 0 && u->lh && (u->z[h].y != u->ly || u->z[h].x != u->lx) && u->ltop == u->sl.top) {
		struct zn *z = &u->z[h];
		int i;
		for (i = 0; i < u->nz && !(u->z[i].x == u->lx && u->z[i].y == u->ly && u->z[i].h == u->lh); i++)
			;
		if (i < u->nz && z->w == W - 120 && u->lw == z->w && u->lh == z->h && z->h <= 200) {
			u32 bar = ((u32 *)(u->bb + (u64)ROWB * (z->y + z->h / 2)))[z->x + 3],
			    old = ((u32 *)(u->fb + (u64)ROWB * (u->ly + z->h / 2)))[z->x + 3];
			if (bar == old && bar != ((u32 *)(u->st + 64))[C_BG])
				glide(u, u->ly, z->y, z->h, bar);
		}
	}
	{
		u64 t = tk();
		int lo, hi;
		rows_diff(u->fb, u->bb, &lo, &hi);
		if (u->arm) {
			arm_draw(u);
			lo = 0;
			hi = SCR_H_;
		}
		if (u->say) {
			say_draw(u);
			lo = lo < SAY_Y ? lo : SAY_Y;
			hi = hi > SAY_Y + SAY_H ? hi : SAY_Y + SAY_H;
		}
		show_rows(u->fb, lo, hi, &u->pf, tk() - t, "menu");
	}
	u->lh = 0;
	if (h >= 0) {
		u->lx = u->z[h].x;
		u->ly = u->z[h].y;
		u->lw = u->z[h].w;
		u->lh = u->z[h].h;
		u->ltop = u->sl.top;
	}
}
#define m_flush zflush

static void zreset(void)
{
	struct tui *u = TU();
	if (u)
		u->nz = u->scroll = u->pager = u->tabs = u->arm = 0, u->tick = 0;
}

static void zadd(int x, int y, int w, int h, int on, int back, int hold)
{
	struct tui *u = TU();
	int i;
	if (!u || u->noz)
		return;
	for (i = 0; i < u->nz && !(u->z[i].x == x && u->z[i].y == y); i++)
		;
	if (i == ZMAX)
		return;
	if (i == u->nz)
		u->nz++;
	if (on) {
		int k;
		for (k = 0; k < u->nz; k++)
			u->z[k].hot = 0;
	}
	u->z[i] = (struct zn){ (short)x, (short)y, (short)w, (short)h, (u8)!!on, (u8)!!back, (u8)hold, 0, 0 };
	u->cur = i;
}

/* the row just drawn leaves the menu: a tap must be repeated. 1 = "... to start", 2 = "... to restart" */
static void ztwo(int how)
{
	struct tui *u = TU();
	if (u && !u->noz && u->cur < u->nz)
		u->z[u->cur].two = (u8)how;
}

static void zrep(void)                          /* the button just drawn repeats while it is held */
{
	struct tui *u = TU();
	if (u && !u->noz && u->cur < u->nz)
		u->z[u->cur].rep = 1;
}

static void zrow(int y, int h, int on, int c, int back)
{
	m_fill(60, y, W - 120, h, on ? c : C_BG);
	zadd(60, y, W - 120, h, on, back, 0);
}

/* "< Back", "Back": the rows a back swipe goes to */
static int is_back(const char *t)
{
	if (t[0] == '<' && t[1] == ' ')
		t += 2;
	return t[0] == 'B' && t[1] == 'a' && t[2] == 'c' && t[3] == 'k' && !t[4];
}

static int z_at(struct tui *u, int x, int y)    /* the row under x, y */
{
	int i;
	for (i = 0; i < u->nz; i++) {
		struct zn *z = &u->z[i];
		if (x >= z->x && x < z->x + z->w && y >= z->y && y < z->y + z->h)
			return i;
	}
	return -1;
}

/* order on screen: top to bottom, then left to right */
static int z_after(const struct zn *a, int x, int y) { return a->y > y + 8 || (a->y >= y - 8 && a->x > x); }

/* next key of a running walk; -1 = none (the walk ended without opening anything) */
static int tp_walk(struct tui *u)
{
	int h = z_hot(u), i, dir;
	for (i = 0; i < u->nz && !(u->z[i].x == u->gx && u->z[i].y == u->gy); i++)
		;
	if (h < 0 || i == u->nz)
		goto stop;
	if (h == i) {
		int open = u->go == 1;
		u->go = 0;
		zflush();                       /* show the row highlighted, then open it */
		return open ? 2 : -1;
	}
	dir = z_after(&u->z[i], u->z[h].x, u->z[h].y);
	if ((u->steps && dir != u->dir) || u->steps >= (u->scroll ? 200 : u->nz + 2))
		goto stop;                      /* went past it: the keys skip this row */
	u->steps++;
	return u->dir = dir;
stop:
	u->go = 0;
	zflush();
	return -1;
}

static int tp_goto(struct tui *u, int i, int go)
{
	u->go = go;
	u->steps = 0;
	u->gx = u->z[i].x;
	u->gy = u->z[i].y;
	return tp_walk(u);
}

static void arm_off(struct tui *u)
{
	if (u->arm) {
		u->arm = 0;
		zflush();
	}
}

static int tp_tap(struct tui *u, int i)         /* a tap on row i */
{
	struct zn *z = &u->z[i];
	if (z->two && !(u->arm && u->ax == z->x && u->ay == z->y && cur_ms() - u->armt < TWO_MS)) {
		u->arm = 1;
		u->ax = z->x;
		u->ay = z->y;
		u->armt = cur_ms();
		if (!z->hot)
			return tp_goto(u, i, 2);
		zflush();
		return -1;
	}
	u->arm = 0;
	return tp_goto(u, i, 1);
}

static int tp_lift(struct tui *u)               /* the finger left the glass: what was it? */
{
	int dx = u->x - u->sx, dy = u->y - u->sy, ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy, i;
	u->down = 0;
	lk_printf("[Morpheus] touch %d,%d -> %d,%d: %u ms, %u reports\n", u->sx, u->sy, u->x, u->y, cur_ms() - u->t0, u->t.n - u->n0);
	lk_printf("[Morpheus]   longest wait %u ms, last report %u ms ago, edges %u, level %u\n", u->gap, cur_ms() - u->last, u->t.edges, u->t.lows);
	if (u->repd) {                                  /* it was held and has counted already */
		u->repd = 0;
		return -1;
	}
	if (u->sx < 70 && dx > 200 && ay < dx) {        /* from the left edge: back */
		for (i = u->nz - 1; i >= 0; i--)
			if (u->z[i].back)
				return tp_goto(u, i, 1);
		return u->scroll || u->tabs ? TK_BACK : u->pager ? 2 : -1;
	}
	i = z_at(u, u->sx, u->sy);
	if ((ax < 40 && ay < 40 && (i >= 0 || u->pager)) ||                    /* tap: a rolling finger counts too while it stays on its row */
	    (i >= 0 && i == z_at(u, u->x, u->y) && ax < 250 && (ay < 60 || (!u->scroll && !u->pager)))) {
		if (u->tabs && i >= 0)
			return TK_TAB + i;
		if (u->tabs)
			return u->sy > FOOT_RULE_Y - 20 ? TK_MORE : -1;
		if (u->pager)
			return u->sy > FOOT_RULE_Y - 60 ? 2 : -1;
		return u->z[i].hold ? -1 : tp_tap(u, i);
	}
	if (ay < 100 || ay < 2 * ax)
		return -1;
	if (u->pager)
		return dy < 0;
	return -1;
}

/* one look at the chip: 1 = finger down (u->x, u->y new), 0 = just lifted, -1 = nothing new */
static int tp_look(struct tui *u)
{
	u32 now = cur_ms();
	int x = 0, y = 0, r, i;
	if (u->again)                                   /* tp_care() is about to start it again */
		return -1;
	if (now - u->poll > 500) {                      /* after a long job: forget what was touched meanwhile */
		for (i = 0; i < 4 && tp_read(&u->t, &x, &y) >= 0; i++)
			;
		u->down = u->pend = 0;
		u->mute = 1;                            /* a finger still there must lift first */
		u->poll = now;
		return -1;
	}
	u->poll = now;
	r = tp_read(&u->t, &x, &y);
	if (u->t.bad - (u32)u->bad0 > 200) {            /* the chip talks nonsense */
		u->again = "200 bad reports";
		return -1;
	}
	if (r >= 0)
		u->fails = u->ackbad = 0;
	else if (u->ack && !u->down && now - u->last > 1000 && now - u->chk >= (u->ackbad ? 100u : 2000u)) {
		u->chk = now;                           /* quiet: is it still there? Three wrong answers in a row = no */
		u->ackbad = tp_ok(&u->t) ? 0 : u->ackbad + 1;
		if (u->ackbad >= 3) {
			u->again = "no answer";
			return -1;
		}
	}
	if (r == 1) {
		u->bad0 = (int)u->t.bad;
		if (u->down && now - u->last > u->gap)
			u->gap = now - u->last;
		u->last = now;
		if (u->mute)
			return -1;
		if (!u->down && (int)(u->guard - now) > 0) {    /* the screen just opened */
			u->mute = 1;
			return -1;
		}
		u->x = x;
		u->y = y;
		if (!u->down) {
			u->down = 1;
			u->sx = x;
			u->sy = y;
			u->rep = u->repd = 0;
			u->t0 = now;
			u->n0 = u->t.n - 1;
			u->gap = 0;
		}
		return 1;
	}
	if (r == 0) {
		u->relseen = 1;
		u->mute = 0;
		return u->down ? 0 : -1;
	}
	if (now - u->last > TP_SILENT) {
		u->mute = 0;
		if (u->down)                            /* no report for a while: lifted (or held still) */
			return 0;
	}
	return -1;
}

/* the finger is on the red button: fill it for 2 s. Letting go, sliding off or silence stops it */
static int tp_hold(struct tui *u, struct zn *z, int key)         /* key: POWER is held instead of a finger */
{
	u32 t0 = cur_ms(), el, drawn = 0;
	for (;;) {
		int r;
		wdt_kick();
		r = key ? -1 : tp_look(u);
		el = cur_ms() - t0;
		if (key && detect_key(0))               /* POWER + VOL up: a screenshot (the caller waits for the release) */
			return TK_DRAW;
		if (key ? !detect_key(2) : !u->on || r == 0 || u->x < z->x - 30 || u->x > z->x + z->w + 30 || u->y < z->y - 40 || u->y > z->y + z->h + 40 ||
		    any_key(u)) {
			u->mute = u->down && r;
			u->down = 0;
			return TK_DRAW;
		}
		if (el >= TP_HOLD_MS) {
			u->down = 0;
			u->mute = 1;                    /* this finger must lift before it can do anything else */
			m_fill(z->x + 4, z->y + 4, z->w - 8, z->h - 8, C_RED);
			if (u->lab)
				m_text(z->x + (z->w - tw3(u->lab)) / 2, z->y + (z->h - 48) / 2, u->lab, 3, C_WHITE, 0);
			zflush();
			return TK_HELD;
		}
		if (el - drawn >= 32) {
			int w = (z->w - 8) * (int)el / TP_HOLD_MS;
			drawn = el;
			m_fill(z->x + 4, z->y + 4, w, z->h - 8, C_RED);
			if (u->lab)
				m_text(z->x + (z->w - tw3(u->lab)) / 2, z->y + (z->h - 48) / 2, u->lab, 3, C_WHITE, 0);
			zflush();
		}
		udelay(2000);
	}
}

/* ---------- a long list follows the finger and runs out; ends on a whole row ---------- */
static void list_show(struct tui *u, int off, int *have)
{
	struct scl *s = &u->sl;
	int i, y, ns = s->vis + 2, h = s->vis * s->pitch, last = (off + h - 1) / s->pitch;
	for (i = off / s->pitch; i <= last && i < s->n; i++)
		if (have[i % ns] != i) {                /* each row is drawn once, when it comes into view */
			draw_to(u, u->strip);
			m_fill(0, i % ns * s->pitch, W, s->pitch, C_BG);
			u->noz = 1;
			s->row(s->ctx, i, i % ns * s->pitch, i == s->sel);
			u->noz = 0;
			draw_to(u, u->bb);
			have[i % ns] = i;
		}
	for (y = 0; y < h; y++) {
		i = (off + y) / s->pitch;
		cp32(u->fb + (u64)ROWB * (s->y0 + y), u->strip + (u64)ROWB * (i % ns * s->pitch + (off + y) % s->pitch), ROWB);
	}
	show_rows(u->fb, s->y0, s->y0 + h, &u->pf, 0, "menu");
}

static int list_drag(struct tui *u)
{
	struct scl *s = &u->sl;
	int have[24], i, max = (s->n - s->vis) * s->pitch, off = s->top * s->pitch, shown = -1, run = 1, r, y = u->sy, v = 0, to, from;
	u32 last = cur_ms() - 16, moved = last, now, t0;        /* off in pixels, v in 1/256 pixel per ms */
	int fine = off << 8;
	for (i = 0; i < 24; i++)
		have[i] = -1;
	if (u->y != y)                                  /* the part that told a scroll from a tap is not jumped over */
		y = u->y;
	while (run) {
		wdt_kick();
		now = cur_ms();
		r = tp_look(u);
		if (!u->on || any_key(u))
			break;
		if (r == 1) {
			if (u->y != y) {
				int dt = (int)(now - moved);
				if (dt < 4)
					dt = 4;
				fine -= (u->y - y) << 8;
				v = (v + 3 * (-((u->y - y) << 8) / dt)) / 4;
				y = u->y;
				moved = now;
			}
		} else if (r == 0) {                    /* let go: it runs on, slower and slower */
			u32 f = now;
			int step;
			if (now - moved > 60)
				v = 0;
			for (; v > 25 || v < -25; ) {
				wdt_kick();
				now = cur_ms();
				r = tp_look(u);
				if (r == 1) {           /* caught */
					y = u->y;
					v = 0;
					moved = now;
					u->rep = 1;
					break;
				}
				if (!u->on || any_key(u))
					break;
				step = (int)(now - f);
				if (step < 16) {
					udelay(1000);
					continue;
				}
				f = now;
				if (step > 50)
					step = 50;
				fine += v * step;
				v -= v * step / 270;
				if (fine < 0 || fine > max << 8)
					v = 0;
				fine = fine < 0 ? 0 : fine > max << 8 ? max << 8 : fine;
				list_show(u, fine >> 8, have);
			}
			if (r != 1)
				run = 0;
			continue;
		}
		fine = fine < 0 ? 0 : fine > max << 8 ? max << 8 : fine;
		if (now - last >= 16 && fine >> 8 != shown) {
			last = now;
			shown = fine >> 8;
			list_show(u, shown, have);
		}
		udelay(1000);
	}
	from = fine >> 8;
	to = (from + s->pitch / 2) / s->pitch * s->pitch;
	t0 = cur_ms();
	last = t0 - 16;
	while (to != from && (i = frame(u, t0, 100, &last)) < 1024)
		list_show(u, from + (to - from) * i / 1024, have);
	u->down = 0;
	s->top = to / s->pitch;
	return TK_SCROLL;
}

/* what a (re)started chip begins with. It is asked for its answer only if it gives the right one now: a chip that never
 * does would be restarted again and again */
static void tp_fresh(struct tui *u)
{
	int i;
	u->down = u->mute = u->go = u->pend = u->arm = u->ackbad = 0;
	u->again = 0;
	u->bad0 = (int)u->t.bad;
	u->kn = u->t.n;
	for (i = 0; i < 3 && tp_ok(&u->t); i++)
		;
	u->ack = i == 3;
	u->poll = u->last = u->chk = cur_ms();
}

/* only the chip, never the phone. 0 = it runs */
static const char *tp_redo(struct tui *u, const char *why)
{
	u32 t0 = cur_ms();
	const char *e = "3 restarts did not help";
	int had = u->ack;                       /* it did answer once: then it must after a restart too */
	while (e && u->fails < 3) {
		u->fails++;
		wdt_kick();
		e = tp_again(&u->t);
		if (e)
			continue;
		tp_fresh(u);
		if (had && !u->ack)
			e = "started, but no answer";
	}
	u->ack = u->ack || (e && had);
	u->on = !e;
	u->again = 0;
	lk_printf("[Morpheus] touch restarted (%s): %s (%u ms, answers %d, reports %u, bad %u, edges %u)\n", why, e ? e : "on", cur_ms() - t0, u->ack, u->t.n,
		  u->t.bad, u->t.edges);
	return e;
}

static void say(struct tui *u, int k)           /* menu only; k 0 = take the message away */
{
	u->say = k;
	u->sayt = cur_ms();
	if (!u->bb)
		return;
	if (k)
		say_draw(u);
	else
		cp32(u->fb + (u64)ROWB * SAY_Y, u->bb + (u64)ROWB * SAY_Y, (u64)ROWB * SAY_H);
	show_rows(u->fb, SAY_Y, SAY_Y + SAY_H, &u->pf, 0, "menu");
}

/* a key was used after touch had worked: perhaps because touch does not any more (a chip can stop and still answer). Once, quietly,
 * when the keys have been left alone for a moment; again only after touch was used again */
static int tp_keyed(struct tui *u)
{
	u32 now = cur_ms();
	return u->on && !u->down && u->kt && u->t.n != u->kn && (int)(u->kt - u->last) > 0 && now - u->kt > 800 && now - u->last > 1500;
}

/* called by every loop of the menu that waits for keys or touch */
static void tp_care(struct tui *u)
{
	const char *why;
	if (!u)
		return;
	if (u->say && cur_ms() - u->sayt >= SAY_MS)
		say(u, 0);
	if (u->on && u->again) {
		why = u->again;
		say(u, SAY_START);
		say(u, tp_redo(u, why) ? SAY_BAD : SAY_OK);
	} else if (tp_keyed(u)) {
		u->kt = 0;
		if (tp_redo(u, "keys used"))
			say(u, SAY_BAD);
		else
			u->fails = 0;
	}
}

/* the next key from the keys or the glass, -1 = none right now. Keys win and stop a running walk */
static int key_poll(void)
{
	struct tui *u = TU();
	int k, r, hold = 0;
	tp_care(u);
	if (u && u->on && u->go)                        /* a walk to the tapped row takes no time: not interrupted */
		return tp_walk(u);
	for (k = 0; k < 3; k++)
		if (detect_key(k)) {
			r = u ? z_hot(u) : -1;
			if (k == 2 && r >= 0 && u->z[r].rep) {  /* POWER held on + or -: again and again */
				u32 t0 = cur_ms();
				while (cur_ms() - t0 < (u->krep ? 100u : 500u) && detect_key(2) && !detect_key(0)) {
					wdt_kick();
					udelay(20000);
				}
				if (detect_key(0)) {
					wait_release();
					return -1;
				}
				u->krep = detect_key(2) != 0;
				return 2;
			}
			if (k == 2 && u && u->tabs) {            /* held: options */
				u32 t0 = cur_ms();
				while (cur_ms() - t0 < MORE_MS && detect_key(2) && !detect_key(0)) {
					wdt_kick();
					udelay(20000);
				}
				if (cur_ms() - t0 >= MORE_MS)
					hold = 1;
			}
			if (u) {
				u->go = u->pend = 0;
				u->mute = u->down;
				u->down = 0;
			}
			if (k == 2 && r >= 0 && u->z[r].hold == 2) {     /* the red button of a question that must be held */
				k = tp_hold(u, &u->z[r], 1);
				wait_release();
				u->kt = cur_ms() | 1;
				return k;
			}
			r = wait_release();
			if (u)
				u->kt = cur_ms() | 1;
			if (r)
				return -1;
			if (u)
				arm_off(u);
			return hold ? TK_MORE : k;
		}
	if (!u || !u->on)
		return -1;
	r = u->pend ? u->pend - 1 : tp_look(u);
	u->pend = 0;
	if (r == 0)
		return tp_lift(u);
	if (u->down && u->tabs && cur_ms() - u->t0 >= MORE_MS && u->x - u->sx < 40 && u->sx - u->x < 40 && u->y - u->sy < 40 && u->sy - u->y < 40) {
		u->mute = 1;                            /* it must lift before it counts again */
		u->down = 0;
		return TK_MORE;
	}
	if (u->down && cur_ms() - u->t0 >= 500) {        /* a finger resting on + or - */
		k = z_at(u, u->x, u->y);
		if (k >= 0 && u->z[k].rep && u->z[k].hot && k == z_at(u, u->sx, u->sy) && (!u->repd || (int)(cur_ms() - u->rept) >= 0)) {
			u->rept = cur_ms() + (cur_ms() - u->t0 > 2500 ? 40 : 110);
			u->repd = 1;
			return 2;
		}
	}
	if (u->arm && r != 1 && !u->down) {              /* waiting for the second tap */
		if (cur_ms() - u->armt >= TWO_MS)
			arm_off(u);
		else if (cur_ms() - u->armd >= 32) {
			arm_draw(u);
			if (u->bb)
				show_rows(u->fb, 0, SCR_H_, &u->pf, 0, "menu");
			else
				raw_flush();
		}
	}
	if (u->down && u->scroll && u->bb && u->sx >= 70) {
		int dx = u->x - u->sx, dy = u->y - u->sy;
		dx = dx < 0 ? -dx : dx;
		if ((dy > 24 || dy < -24) && (dy > dx || -dy > dx))
			return list_drag(u);
	}
	if (r == 1 && !u->rep) {
		u->rep = 1;
		for (k = 0; k < u->nz; k++)
			if (u->z[k].hold && k == z_at(u, u->x, u->y))
				return tp_hold(u, &u->z[k], 0);
		k = z_at(u, u->x, u->y);
		if (u->arm && !(k >= 0 && u->z[k].x == u->ax && u->z[k].y == u->ay))
			arm_off(u);
		if (k >= 0 && !u->z[k].hold && !u->z[k].hot && !u->scroll && !u->pager && u->x >= 70)
			return tp_goto(u, k, 2);
	}
	return -1;
}

static void key_wait(void)                      /* 20 ms, or until the chip has something */
{
	int i, on = touch_on();
	struct tui *u = TU();
	if (u && u->ev == (void *)1) {                  /* a question the PC waits for: a line every 10 s (fastboot gives up after 30), 60 s in all */
		u32 now = cur_ms();
		if (now - u->askn >= 10000) {
			u->askn = now;
			fastboot_info("waiting for an answer on the phone");
		}
		if (now - u->askt >= 60000)
			u->uev = 1;
	} else if (u && u->ev && !u->uev) {
		if (on && (u->go || u->pend || tp_irq(&u->t)))
			return;
		u->evr = event_wait_timeout(u->ev, 15);
		if (u->evr != -13)
			u->uev = 1;
		return;
	}
	for (i = 0; i < 10; i++) {
		if (on && (u->go || u->pend || tp_irq(&u->t)))
			return;
		udelay(2000);
	}
}

/* a value being changed (split sizes): left half of its row = less (1), right half = more (0), repeats while held;
 * a tap anywhere else = done (2). -1 = nothing */
#define EDIT_X 670                              /* between the < and the > */
static int edit_tap(void)
{
	struct tui *u = TU();
	int h, r;
	u32 now = cur_ms();
	tp_care(u);
	if (!u || !u->on)
		return -1;
	r = tp_look(u);
	h = z_hot(u);
	if (r == 0) {
		int was = u->rep != 0;
		u->down = 0;
		return was || h < 0 ? -1 : 2;
	}
	if (!u->down || h < 0 || z_at(u, u->sx, u->sy) != h)
		return -1;
	if (!u->rep)
		u->rep = now + 500;                     /* first step at once, then 5 a second */
	else if ((int)(now - u->rep) >= 0)
		u->rep = now + 200;
	else
		return -1;
	return u->sx < EDIT_X;
}

/* after the menu is on the screen: start the chip with the firmware from the SD card */
static const char *touch_begin(void)
{
	struct tui *u = TU();
	char msg[96];
	const char *e;
	u32 mb, t0 = cur_ms();
	if (!u)
		return "no RAM page";
	if (u->on)
		return 0;
	if (u->t.fw) {                          /* it failed before: the card is not needed again */
		u->fails = 0;
		return tp_redo(u, "next screen");
	}
	if (!sd_present())
		return "no SD card";
	e = sd_start(&mb, msg);
	if (!e)
		e = tp_start(&u->t);
	sd_hw_off();
	lk_printf("[Morpheus] touch: %s (%u ms, try %d, first report %d)\n", e ? e : "on", cur_ms() - t0, u->t.pinit + 1, u->t.first);
	if (e && u->t.fw) {
		u->fails = u->ack = u->say = 0;
		e = tp_redo(u, "failed at the start");
		if (e)
			say(u, SAY_BAD);
		u->fails = 0;
		return e;
	}
	if (e)
		return e;
	u->on = 1;
	tp_fresh(u);
	u->fails = u->say = 0;
	u->kt = 0;
	return 0;
}

static void touch_hand(void)                    /* Settings > Touch > Restart touch */
{
	struct tui *u = TU();
	const char *e;
	if (!u)
		return;
	u->fails = 0;
	say(u, SAY_START);
	e = u->t.fw ? tp_redo(u, "by hand") : touch_begin();
	u->fails = 0;
	say(u, e ? SAY_BAD : SAY_OK);
}

static void touch_end(void)                     /* before Android, recovery or fastboot: give the SPI pins and clock back */
{
	struct tui *u = TU();
	if (u && (u->on || u->t.fw)) {
		u->on = 0;
		tp_stop(&u->t);
	}
	if (u)
		u->say = 0;
}
