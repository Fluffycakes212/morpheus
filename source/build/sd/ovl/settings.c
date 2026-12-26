/* Tools > Settings and Tools > Device info (developer build). Included by dev.c. Every screen is a list of items (rows, buttons, keys) in reading order: VOL goes to the
 * next one, POWER presses it, a tap goes there and presses it (tpui.c). Data: cfg.c. */

#define RP 140                                  /* row pitch */
#define FOOT_SEL "VOL: move   POWER: select"

typedef void (*item_fn)(void *ctx, int i, int on);      /* draws item i with its touch area */
static void klog_opts(u32 num);                         /* klog.c */

static void items(void *ctx, item_fn f, int n, int sel)
{
	int i;
	for (i = 0; i < n; i++)
		if (i != sel)
			f(ctx, i, 0);
	f(ctx, sel, 1);
}

/* waits until an item is pressed; returns it */
static int item_wait(void *ctx, item_fn f, int n, int *sel)
{
	int k;
	m_flush();
	for (;;) {
		k = get_key();
		if (k == 2)
			return *sel;
		if (k > 2)
			continue;
		f(ctx, *sel, 0);
		*sel = (*sel + (k ? 1 : n - 1)) % n;
		f(ctx, *sel, 1);
		m_flush();
	}
}

/* a row: name, help under it, value at the right ('>' = opens a page) */
static void vrow(int y, const char *name, const char *help, const char *val, int on)
{
	int h = RP - 14, c = on ? C_WHITE : C_ITEM, one = !help;
	zrow(y, h, on, C_BLUE, is_back(name));
	m_text(XL + 20, y + (one ? (h - 48) / 2 : 14), name, 3, c, 0);
	if (help)
		m_text(XL + 20, y + 74, help, 2, on ? C_WHITE : C_LABEL, 0);
	if (!val)
		return;
	if (val[0] == '>')
		m_text(XR - 44, y + (h - 48) / 2, ">", 3, on ? C_WHITE : C_LABEL, 0);
	else
		m_text(XR - 20 - tw(val), y + (one ? (h - 32) / 2 : 22), val, 2, on ? C_WHITE : C_SUB, 0);
}
struct vent { const char *name, *help, *val; };
static void vent_item(void *ctx, int i, int on)
{
	struct vent *e = ctx;
	vrow(332 + i * RP, e[i].name, e[i].help, e[i].val, on);
}

static void button(int x, int y, int w, int h, const char *t, int sc, int on, int back)
{
	int l = slen(tr(t)) * CW * sc;
	m_fill(x, y, w, h, on ? C_BLUE : C_BG);
	m_box(x, y, w, h, on ? C_WHITE : C_FRAME);
	m_text(x + (w - l) / 2, y + (h - 16 * sc) / 2, t, sc, on ? C_WHITE : C_ITEM, 0);
	zadd(x, y, w, h, on, back, 0);
}

/* choices side by side: blue = in use, white frame = the keys are here */
static void seg(int y, int n, int i, const char *t, int used, int on)
{
	int w = (W - 120) / n, x = 60 + i * w, sc = slen(tr(t)) * CW * 3 + 24 <= w - 12 ? 3 : 2;
	if (i < n - 1)
		w -= 12;
	else
		w = W - 60 - x;
	m_fill(x, y, w, 110, used ? C_BLUE : C_BG);
	m_box(x, y, w, 110, on || used ? C_WHITE : C_FRAME);
	if (on) {
		m_box(x + 3, y + 3, w - 6, 104, C_WHITE);
		m_box(x + 6, y + 6, w - 12, 98, C_WHITE);
	}
	m_text(x + (w - slen(tr(t)) * CW * sc) / 2, y + (110 - 16 * sc) / 2, t, sc, used || on ? C_WHITE : C_ITEM, 0);
	zadd(x, y, w, 110, on, 0, 0);
}

static void rule(int y) { m_fill(60, y, W - 120, 3, C_FRAME); }

static void save_msg(void)
{
	if (cfg_save())
		ui_msg("Settings not saved", "Could not write them to misc.", "They are used until the next restart.", 0);
}

/* ---------- on-screen keyboard ---------- */
#define KW 88
#define KH 132
#define KPX (KW + 8)
#define KPY (KH + 12)
#define KY 1240
struct kb { char *s; u32 max; int up, opts; const char *label; };
enum { KB_SHIFT = 29, KB_DEL = 37, KB_BOT = 38, KB_SPACE = 40, KB_CANCEL = 43, KB_SAVE, KB_N };  /* 10 + 10 + 9 + (shift 7 del) + 5 */

/* letter on key i, 0 = not a letter key */
static char kb_char(struct kb *k, int i)
{
	static const char low[] = "1234567890qwertyuiopasdfghjkl\0zxcvbnm\0", hi[] = "1234567890QWERTYUIOPASDFGHJKL\0ZXCVBNM\0",
		num[] = ":;@#%&*'/+", bot[2][6] = { "-. ()", "_= .-" }, botup[] = ",/ []";
	if (i >= KB_BOT && i < KB_CANCEL)
		return k->opts && k->up ? botup[i - KB_BOT] : bot[k->opts][i - KB_BOT];
	if (i >= KB_CANCEL)
		return 0;
	return k->up && k->opts && i < 10 ? num[i] : (k->up ? hi : low)[i];
}

static void kb_item(void *ctx, int i, int on)
{
	struct kb *k = ctx;
	char t[2] = { kb_char(k, i), 0 };
	int r, x;
	if (i >= KB_CANCEL) {
		button(i == KB_CANCEL ? 60 : 555, KY + 5 * KPY + 28, 465, 140, i == KB_CANCEL ? "Cancel" : "Save", 3, on, i == KB_CANCEL);
		return;
	}
	if (i < 29) {
		r = i / 10;
		button(62 + (r == 2 ? KPX / 2 : 0) + i % 10 * KPX, KY + r * KPY, KW, KH, t, 3, on, 0);
	} else if (i < KB_BOT) {
		x = i == KB_SHIFT ? 62 : i == KB_DEL ? 62 + 8 * KPX + KPX / 2 : 62 + KPX + KPX / 2 + (i - KB_SHIFT - 1) * KPX;
		button(x, KY + 3 * KPY, i == KB_SHIFT || i == KB_DEL ? KPX + KPX / 2 - 8 : KW, KH,
		       i == KB_SHIFT ? (k->up ? "aa" : "Aa") : i == KB_DEL ? "<-" : t, 3, on, 0);
		if (i == KB_DEL)
			zrep();
	} else {
		x = i - KB_BOT;
		button(62 + (x < 3 ? x : x + 5) * KPX, KY + 4 * KPY, i == KB_SPACE ? 6 * KPX - 8 : KW, KH, i == KB_SPACE ? "space" : t,
		       i == KB_SPACE ? 2 : 3, on, 0);
	}
}

static void kb_box(struct kb *k)                /* the text, its length, the cursor */
{
	u32 n = (u32)slen(k->s), a = 0, y = 423;
	int x, sc = k->max <= 38 ? 3 : 2, per = sc == 3 ? 38 : 56;
	char t[60];
	snprintf(t, sizeof(t), "%u / %u", n, k->max);
	m_fill(700, 332, W - 760, 32, C_BG);
	m_text(XR - tw(t), 332, t, 2, C_LABEL, 0);
	m_fill(60, 382, W - 120, 130, C_BG);
	m_box(60, 382, W - 120, 130, C_FRAME);
	if (sc == 2)
		y = 401;
	for (;; a += (u32)per, y += 44) {
		snprintf(t, (u32)per + 1, "%s", k->s + a);
		(m_text)(XL + 20, (int)y, t, sc, C_ITEM, 0);    /* what the user typed is never translated */
		if (a + (u32)per > n || y > 442)
			break;
	}
	x = XL + 20 + slen(t) * CW * sc + 4;
	m_fill(x, (int)y - 4, 6, 16 * sc + 8, C_BLUE);
}

/* 1 = saved into buf (max + 1 bytes) */
static int kb_edit(const char *crumb, const char *label, char *buf, u32 max, int opts, const char *h1, const char *h2)
{
	char s[OWN_LEN + 1];
	struct kb k = { s, max, 0, opts, label };
	int sel = KB_SAVE, i;
	u32 n;
	memcpy(s, buf, max + 1);
	ui_top(crumb);
	ui_foot("VOL: next key   POWER: press it");
	m_text(XL, 332, label, 2, C_LABEL, 0);
	m_text(XL, 542, h1, 2, C_LABEL, 0);
	if (h2)
		m_text(XL, 586, h2, 2, C_WARN, 0);
	kb_box(&k);
	items(&k, kb_item, KB_N, sel);
	for (;;) {
		i = item_wait(&k, kb_item, KB_N, &sel);
		if (i == KB_CANCEL)
			return 0;
		if (i == KB_SAVE)
			break;
		n = (u32)slen(s);
		if (i == KB_SHIFT)
			k.up = !k.up;
		else if (i == KB_DEL) {
			if (n)
				s[n - 1] = 0;
		} else if (n < max) {
			s[n] = kb_char(&k, i);
			s[n + 1] = 0;
		}
		if (i == KB_SHIFT || (k.up && !opts && i != KB_DEL && i != KB_SPACE)) {        /* one capital, then small again */
			if (i != KB_SHIFT)
				k.up = 0;
			items(&k, kb_item, KB_N, sel);
		}
		kb_box(&k);
	}
	clean(s, max);
	memcpy(buf, s, (u32)slen(s) + 1);
	return 1;
}

/* ---------- Clock ---------- */
static const struct { short m; const char *t; } zones[] = {
	{ -720, "Baker Island" }, { -660, "Pago Pago" }, { -600, "Honolulu" }, { -570, "Marquesas" }, { -540, "Anchorage" },
	{ -480, "Los Angeles, Vancouver" }, { -420, "Denver, Phoenix" }, { -360, "Mexico City, Chicago" }, { -300, "New York, Bogota, Lima" },
	{ -240, "Santiago, Caracas" }, { -210, "St. John's" }, { -180, "Sao Paulo, Buenos Aires" }, { -120, "South Georgia" },
	{ -60, "Azores, Cape Verde" }, { 0, "London, Accra" }, { 60, "Lagos, Paris, Berlin" }, { 120, "Cairo, Johannesburg" },
	{ 180, "Nairobi, Riyadh, Istanbul" }, { 210, "Tehran" }, { 240, "Dubai, Baku" }, { 270, "Kabul" }, { 300, "Karachi, Tashkent" },
	{ 330, "Delhi, Colombo" }, { 345, "Kathmandu" }, { 360, "Dhaka, Almaty" }, { 390, "Yangon" }, { 420, "Jakarta, Bangkok, Hanoi" },
	{ 480, "Manila, Singapore, Makassar" }, { 525, "Eucla" }, { 540, "Tokyo, Seoul, Jayapura" }, { 570, "Darwin" },
	{ 600, "Sydney, Port Moresby" }, { 630, "Lord Howe Island" }, { 660, "Noumea, Honiara" }, { 720, "Auckland, Suva" },
	{ 765, "Chatham Islands" }, { 780, "Apia, Nuku'alofa" }, { 840, "Kiritimati" },
};
#define NZONE ((int)(sizeof(zones) / sizeof(zones[0])))

static int tz_step(int tz, int up)
{
	int i;
	if (up) {
		for (i = 0; i < NZONE && zones[i].m <= tz; i++)
			;
		return zones[i < NZONE ? i : 0].m;
	}
	for (i = NZONE - 1; i >= 0 && zones[i].m >= tz; i--)
		;
	return zones[i >= 0 ? i : NZONE - 1].m;
}

static void clk_big(void)                       /* every second */
{
	char t[40];
	struct ct c;
	int k = now_local(&c);
	m_fill(60, 482, W - 120, 170, C_BG);
	if (k) {
		hm_txt(t, sizeof(t), &c, h12(), 1);
		ctext(492, t, 6, C_ITEM);
		date_txt(t, sizeof(t), &c);
		ctext(612, t, 2, C_LABEL);
	} else {
		ctext(492, "--:--", 6, C_WARN);
		ctext(612, "The phone does not know the time.", 2, C_WARN);
	}
	ui_status();
}

static void clk_item(void *ctx, int i, int on)
{
	char t[24];
	struct ct c;
	(void)ctx;
	if (!i)
		vrow(332, "< Back", 0, 0, on);
	else if (i < 3) {
		button(i == 1 ? 60 : W - 240, 770, 180, 130, i == 1 ? "-" : "+", 5, on, 0);
		zrep();
	} else if (i < 5) {
		if (!now_local(&c))
			c.h = 19, c.mi = 42;
		hm_txt(t, sizeof(t), &c, i == 4, 0);
		seg(1022, 2, i - 3, t, h12() == i - 3, on);
	} else
		vrow(1206, "Set the time", "Only needed when the clock is wrong", ">", on);
}

static void clk_zone(void)
{
	char t[16];
	int i, tz = CR()->c.tz;
	m_fill(250, 770, W - 500, 130, C_BG);
	tz_txt(t, sizeof(t), tz);
	ctext(788, t, 4, C_ITEM);
	for (i = 0; i < NZONE; i++)
		if (zones[i].m == tz)
			ctext(862, zones[i].t, 2, C_LABEL);
}

static void set_time(void);
static void clock_page(void)
{
	struct cfgram *r = CR();
	int sel = 0, i, dirty = 0;
	long t;
again:
	ui_top("SETTINGS  >  CLOCK");
	ui_foot(FOOT_SEL);
	rule(682);
	m_text(XL, 716, "TIME ZONE", 2, C_LABEL, 0);
	rule(934);
	m_text(XL, 968, "SHOW AS", 2, C_LABEL, 0);
	rule(1172);
	clk_big();
	clk_zone();
	i = now_utc(&t);
	m_text(XL, 1366, i == 1 ? "The clock chip is right: Android sets it." : i ? "Set by you. Starting Android once corrects it." :
	       "Set it here, or start Android once.", 2, i ? C_LABEL : C_WARN, 0);
	if (TU())
		TU()->tick = clk_big;
	items(0, clk_item, 6, sel);
	for (;;) {
		i = item_wait(0, clk_item, 6, &sel);
		if (!i)
			break;
		if (i == 5) {
			if (now_utc(&t) == 1)
				ui_msg("The clock is right", "Android sets the clock chip.", "Only the time zone is chosen here.", 0);
			else
				set_time();
			goto again;
		}
		dirty = 1;
		if (i < 3)
			r->c.tz = (short)tz_step(r->c.tz, i == 2);
		else
			r->c.h12 = i == 4;
		clk_zone();
		clk_big();
		items(0, clk_item, 6, sel);
	}
	if (dirty)
		save_msg();
}

/* Set the time: + and - over and under each number */
/* one field at a time (design/proposed 1/ux_settime.png): VOL changes the blue one, POWER goes on, then Save / Cancel / once more.
 * Touch: a field is chosen by a tap; above the middle of the blue one = more, below = less, held = faster */
#define SY 510
#define SB (SY + 440)
static const short st_x[5] = { 60, 265, 480, 725, 870 }, st_w[5] = { 150, 170, 200, 150, 150 };        /* day, month, year, hour, minute */
enum { ST_SAVE = 5, ST_CANCEL, ST_AGAIN };

static void st_tri(int cx, int y, int up, int c)
{
	int r, w;
	for (r = 0; r < 18; r++) {
		w = (up ? r : 17 - r) * 2 + 2;
		m_fill(cx - w / 2, y + r, w, 1, c);
	}
}

static void st_draw(struct ct *c, int f, int on)
{
	static const char *const lab[] = { "day", "month", "year", "hour", "minute" };
	int x, w;
	char t[12];
	if (f >= ST_SAVE) {
		button(f == ST_SAVE ? 555 : 60, f == ST_AGAIN ? SB + 160 : SB, f == ST_AGAIN ? W - 120 : 465, 130, f == ST_SAVE ? "Save" : f == ST_CANCEL ? "Cancel" : "Change it again", 3, on, f == ST_CANCEL);
		return;
	}
	x = st_x[f];
	w = st_w[f];
	m_fill(x, SY - 34, w, 206, C_BG);
	if (f == 1)
		(snprintf)(t, sizeof(t), "%s", monab[lang_now()][c->mo - 1]);
	else
		(snprintf)(t, sizeof(t), f > 2 ? "%02u" : "%u", f == 0 ? c->d : f == 2 ? (u32)c->y : f == 3 ? c->h : c->mi);
	if (on) {
		m_fill(x, SY, w, 130, C_BLUE);
		st_tri(x + w / 2, SY - 34, 1, C_WHITE);
		st_tri(x + w / 2, SY + 148, 0, C_WHITE);
	} else
		m_box(x, SY, w, 130, C_FRAME);
	(m_text)(x + (w - (int)slen(t) * CW * 4) / 2, SY + 33, t, 4, on ? C_WHITE : C_ITEM, 0);
	m_text(x + (w - tw(lab[f])) / 2, SY + 186, lab[f], 2, on ? C_SUB : C_LABEL, 0);
}

static void st_line(struct ct *c)
{
	char d[40], h[12], z[16], t[80];
	date_txt(d, sizeof(d), c);
	hm_txt(h, sizeof(h), c, h12(), 0);
	tz_txt(z, sizeof(z), CR()->c.tz);
	snprintf(t, sizeof(t), "%s, %s  %s", d, h, z);
	m_fill(60, SY + 260, W - 120, 40, C_BG);
	ctext(SY + 260, t, 2, C_ITEM);
}

static void st_step(struct ct *c, int f, int up)
{
	u32 n;
	if (f == 2) {
		c->y += up ? 1 : -1;
		if (!Y_OK(c->y))
			c->y = up ? 2026 : 2099;
	} else if (f == 1)
		c->mo = (c->mo + (up ? 0 : 10)) % 12 + 1;
	else if (f == 0) {
		n = mon_len(c->y, c->mo);
		c->d = (c->d + (up ? 0 : n - 2)) % n + 1;
	} else if (f == 3)
		c->h = (c->h + (up ? 1 : 23)) % 24;
	else
		c->mi = (c->mi + (up ? 1 : 59)) % 60;
	n = mon_len(c->y, c->mo);
	if (c->d > n)
		c->d = n;
}

static void time_store(long utc)
{
	struct cfgram *r = CR();
	int y;
	r->c.chip0 = rtc_read(&y);
	r->c.set0 = utc;
}

/* the next key: 0 / 1 VOL (again and again while held), 2 POWER, 10 + n = field or button n was tapped */
static int st_key(int sel)
{
	static const short by[3] = { SB, SB, SB + 160 };
	struct tui *u = TU();
	u32 t0 = 0, nx = 0;
	int k, r, i;
	for (;; udelay(5000)) {
		wdt_kick();
		for (k = 0; k < 3 && !detect_key(k); k++)
			;
		if (k == 2) {
			if (wait_release())
				continue;
			return 2;
		}
		if (k < 2)
			return k;
		tp_care(u);
		if (!u || !u->on)
			continue;
		r = tp_look(u);
		if (r == 1 && !t0)
			t0 = nx = cur_ms();
		if (!u->down && r != 0) {
			t0 = 0;
			continue;
		}
		for (i = 0; i < 5 && !(u->sx >= st_x[i] - 10 && u->sx < st_x[i] + st_w[i] + 10 && u->sy >= SY - 90 && u->sy < SY + 230); i++)
			;
		if (i == sel && u->down && (int)(cur_ms() - nx) >= 0) {
			nx = cur_ms() + (u->rep++ ? cur_ms() - t0 > 2500 ? 40 : 110 : 500);
			return u->sy > SY + 65;
		}
		if (r != 0)
			continue;
		u->down = 0;
		t0 = 0;
		if (i == sel)
			continue;
		if (i < 5)
			return 10 + i;
		for (i = 0; i < 3; i++)
			if (u->sy >= by[i] && u->sy < by[i] + 130 && (i == 2 || (i == 0) == (u->sx > W / 2)))
				return 10 + ST_SAVE + i;
	}
}

static void set_time(void)
{
	struct ct c;
	int sel = 0, f, k, last = -1;
	u32 t0 = 0, now;
	if (!now_local(&c))
		ct_of(days_of(2026, 12, 17) * 86400 + 12 * 3600, &c);
	c.s = 0;
	ui_top("CLOCK  >  SET THE TIME");
	ui_foot(touch_on() ? "Tap above or below the blue field" : "VOL: change   POWER: next field");
	m_text(XL, 328, "The battery ran empty: the phone lost the time.", 2, C_WARN, 0);
	m_text(XL, 372, "Starting Android once corrects it too.", 2, C_LABEL, 0);
	for (f = 0; f <= ST_AGAIN; f++)
		st_draw(&c, f, f == sel);
	m_text(XL, SY + 330, "VOL changes the blue field. Hold it: faster.", 2, C_LABEL, 0);
	m_text(XL, SY + 374, "POWER: next field, then Save.", 2, C_LABEL, 0);
	st_line(&c);
	wait_release();
	for (;;) {
		m_flush();
		k = st_key(sel);
		now = cur_ms();
		if (k < 2 && sel < ST_SAVE) {
			if (last == k && now - t0 < 5000 && detect_key(k)) {    /* still held: 0.5 s, then 9 and 25 steps a second */
				u32 w = t0 && now - t0 > 2500 ? 40 : 110;
				while (cur_ms() - now < w && detect_key(k))
					udelay(5000);
			}
			st_step(&c, sel, !k);
			ct_of(days_of(c.y, c.mo, c.d) * 86400 + c.h * 3600 + c.mi * 60, &c);    /* the weekday */
			if (sel < 3)
				st_draw(&c, 0, sel == 0);       /* a shorter month moves the day */
			st_draw(&c, sel, 1);
			st_line(&c);
			m_flush();
			if (last != k) {
				last = k;
				t0 = now;
				while (cur_ms() - now < 500 && detect_key(k))
					udelay(5000);
			}
			if (!detect_key(k))
				last = -1;
			continue;
		}
		last = -1;
		f = sel;
		if (k < 2) {
			sel = ST_SAVE + (sel - ST_SAVE + (k ? 1 : 2)) % 3;
			wait_release();
		} else if (k == 2 && sel < ST_SAVE)
			sel++;
		else {
			if (k >= 10)
				sel = k - 10;
			if (sel == ST_CANCEL)
				return;
			if (sel == ST_SAVE)
				break;
			if (sel == ST_AGAIN)
				sel = 0;
		}
		st_draw(&c, f, 0);
		st_draw(&c, sel, 1);
	}
	time_store(days_of(c.y, c.mo, c.d) * 86400 + c.h * 3600 + c.mi * 60 - CR()->c.tz * 60L);
	save_msg();
}

/* ---------- Language ---------- */
static void lang_item(void *ctx, int i, int on)
{
	int y = 332 + i * RP, c = on ? C_WHITE : C_FRAME;
	(void)ctx;
	if (!i) {
		vrow(y, "< Back", 0, 0, on);
		return;
	}
	zrow(y, RP - 14, on, C_BLUE, 0);
	(m_text)(XL + 20, y + 14, lang_nm[i - 1], 3, on ? C_WHITE : C_ITEM, 0);
	(m_text)(XL + 20, y + 74, lang_help[i - 1], 2, on ? C_WHITE : C_LABEL, 0);
	m_box(XR - 60, y + 43, 40, 40, c);
	if (CR()->c.lang == i - 1)
		m_fill(XR - 50, y + 53, 20, 20, on ? C_WHITE : C_BATT);
}

static void lang_page(void)
{
	struct cfgram *r = CR();
	int sel = r->c.lang + 1, i;
	for (;;) {
		ui_top("SETTINGS  >  LANGUAGE");
		ui_foot(FOOT_SEL);
		items(0, lang_item, LT_LANGS + 2, sel);
		rule(1182);
		m_text(XL, 1216, "The whole menu changes when you tap.", 2, C_LABEL, 0);
		m_text(XL, 1260, "Fastboot replies to the PC stay in English.", 2, C_LABEL, 0);
		i = item_wait(0, lang_item, LT_LANGS + 2, &sel);
		if (!i)
			return;
		if (r->c.lang == i - 1)
			continue;
		r->c.lang = (u8)(i - 1);
		lang_on(1);
		save_msg();
		rom_probe(ST());                        /* the ROM line, in the new language */
	}
}

/* ---------- Boot options of each ROM ---------- */
struct bo { struct gpt *g; u32 num; int n; u32 rom[ROM_MAX]; };         /* n ROMs to choose from */
static void bo_item(void *ctx, int i, int on)
{
	struct bo *b = ctx;
	struct ropt *p = &CR()->c.opt[b->num - 1];
	char t[RN(0)], s[24];
	int y = 726;
	if (!i) {
		vrow(332, "< Back", 0, 0, on);
		return;
	}
	if (i <= b->n) {
		rom_name(s, b->rom[i - 1]);
		fit(t, s, b->n > 4 ? 7 : b->n > 3 ? 12 : b->n > 2 ? 17 : 20);
		seg(526, b->n, i - 1, t, b->rom[i - 1] == b->num, on);
		return;
	}
	i -= b->n + 1;
	y += i * RP;
	if (i == 0) {
		static const char *const m[3] = { "OFF", "CRASH", "EVERY" };
		vrow(y, "Kernel log", (p->klog & 1) ? "Kept and shown, detailed" : "Kept and shown in Tools > Logs", m[(p->klog >> 1) % 3], on);
	}
	else if (i == 1) {
		fit(s, p->skip, 16);
		vrow(y, "Skip a driver", "For a module that stops the start", p->skip[0] ? s : "none", on);
	} else if (i == 2)
		vrow(y, "My options", "Typed here, or from the PC with fastboot", p->own[0] ? "set" : "none", on);
	else
		vrow(y, "Clear all", "Only for this ROM", 0, on);
}

static int opts_page(u32 num)                   /* 1 = something was changed; num 0 = the ROM in use */
{
	struct cfgram *r = CR();
	struct bo b;
	struct ropt *p;
	int sel = 0, i, y, ch = 0, j;
	char t[256], l[60];
	b.g = malloc(sizeof(*b.g));
	b.num = num ? num : r->act;
	b.n = 0;
	if (!b.g)
		return 0;
	if (gpt_open(b.g))
		gpt_msg("Boot options", b.g);
	else
		for (i = 0; i < (int)b.g->nrom; i++)
			if (b.g->rom[i].state != R_EMPTY || b.g->rom[i].num == b.g->active)
				b.rom[b.n++] = b.g->rom[i].num;
	while (b.n) {
		p = &r->c.opt[b.num - 1];
		ui_top("SETTINGS  >  BOOT OPTIONS");
		ui_foot(FOOT_SEL);
		m_text(XL, 476, "FOR THIS ROM", 2, C_LABEL, 0);
		rule(676);
		y = 726 + 4 * RP + 6;
		rule(y);
		y += 34;
		m_text(XL, y, b.num == r->act ? "ADDED AT THE NEXT START" : "ADDED WHEN THIS ROM STARTS", 2, C_LABEL, 0);
		y += 50;
		opt_txt(t, sizeof(t), b.num);
		if (!t[0])
			m_text(XL, y, "nothing", 2, C_LABEL, 0), y += 44;
		for (i = 0; t[i]; y += 44) {            /* whole words, 58 letters a line */
			int e = i, w = 0;
			for (j = i; t[j] && j - i < 58; j++)
				if (t[j + 1] == ' ' || !t[j + 1])
					w = j + 1;
			e = w ? w : j;
			memcpy(l, t + i, (u32)(e - i));
			l[e - i] = 0;
			(m_text)(XL, y, l, 2, C_ITEM, 0);
			for (i = e; t[i] == ' '; i++)
				;
		}
		y += 16;
		m_text(XL, y, "If that start crashes, the menu offers a start", 2, C_LABEL, 0);
		m_text(XL, y + 44, "without them. Clear all takes them away.", 2, C_LABEL, 0);
		items(&b, bo_item, b.n + 5, sel);
		i = item_wait(&b, bo_item, b.n + 5, &sel);
		if (!i)
			break;
		if (i <= b.n) {
			b.num = b.rom[i - 1];
			continue;
		}
		i -= b.n + 1;
		if (i == 0) {
			klog_opts(b.num);
			continue;
		}
		else if (i == 1) {
			if (!kb_edit("BOOT OPTIONS  >  SKIP A DRIVER", "NAME OF THE MODULE", p->skip, SKIP_LEN, 1,
				     "As in lsmod. More than one: with a comma.", "Android may not start without some drivers."))
				continue;
			for (j = 0; p->skip[j]; j++)
				if (p->skip[j] == ' ')
					p->skip[j] = ',';
		} else if (i == 2) {
			if (!kb_edit("BOOT OPTIONS  >  MY OPTIONS", "KERNEL OPTIONS", p->own, OWN_LEN, 1,
				     "Added as typed, with a space between them.", "A wrong option can stop the start."))
				continue;
		} else {
			if (!opt_any(b.num))
				continue;
			memset(p, 0, sizeof(*p));
		}
		ch = 1;
		save_msg();
	}
	gpt_close(b.g);
	free(b.g);
	return ch;
}

/* the last start crashed and this ROM has boot options: 0 = back to the menu, 1 = with them, 2 = without */
static int opt_crash(void)
{
	struct ent e[] = {
		{ "< Back", 0, 0, 0 },
		{ "Start without them", "Only this time. They stay saved.", TWO, 2 },
		{ "Start with them", "Tries the same options again.", TWO, 1 },
		{ "Change them", "ROMs > this ROM > Boot options", 1, 3 },
	};
	int id;
	while (opt_any(CR()->act)) {
		id = ui_pick_w("YOUR BOOT OPTIONS", e, 4, 1, "The last start crashed. Boot options are on.");
		if (id < 3)
			return id;
		opts_page(0);
	}
	return 0;
}

static void theme_page(void);                  /* theme.c */
/* ---------- Touch: start only the chip again, by hand ---------- */
static void touch_page(void)
{
	static const char *const l[] = { "Starts only the touch part again, about 1 second.", "The phone does not restart and nothing is lost.", 0,
					 "Reach this row with VOL and POWER." };
	int sel = 1, i, y;
	for (;;) {
		struct vent e[] = { { "< Back", 0, 0 }, { "Restart touch", "If the screen does not react to your finger", 0 } };
		ui_top("SETTINGS  >  TOUCH");
		ui_foot(FOOT_SEL);
		items(e, vent_item, 2, sel);
		for (i = 0, y = 640; i < 4; i++, y += 46)
			if (l[i])
				m_text(XL, y, l[i], 2, i == 3 ? C_LABEL : C_ITEM, 0);
		if (!item_wait(e, vent_item, 2, &sel))
			return;
		touch_hand();
	}
}

/* ---------- Settings ---------- */
static void settings_menu(void)
{
	struct cfgram *r = CR();
	char ck[32];
	int sel = 1, i;
	if (!r) {
		ui_msg("Settings", "Not enough memory.", 0, 0);
		return;
	}
	for (;;) {
		struct ct c;
		struct vent e[] = {
			{ "< Back", 0, 0 },
			{ "Clock", "Time zone, 24 or 12 hours, set the time", ck },
			{ "Language", "Menus and help text", lang_nm[r->c.lang] },
			{ "Theme", "Colours, picture above the main menu", 0 },
			{ "Touch", "If the screen does not react to your finger", 0 },
			{ "Reset settings", "Names, clock, language, theme, options", 0 },
		};
		if (now_local(&c))
			hm_txt(ck, sizeof(ck), &c, h12(), 0);
		else
			snprintf(ck, sizeof(ck), "--:--");
		ui_top("TOOLS  >  SETTINGS");
		ui_foot(FOOT_SEL);
		e[3].val = th_nm[cfg_theme()];
		items(e, vent_item, 6, sel);
		i = item_wait(e, vent_item, 6, &sel);
		if (!i)
			return;
		if (i == 1)
			clock_page();
		else if (i == 2)
			lang_page();
		else if (i == 3)
			theme_page();
		else if (i == 4)
			touch_page();
		else {
			static const char *const l[] = { "Names, clock, language, theme and boot", "options go back to how they were at first.",
							 "Your ROMs and data are not touched." };
			if (ui_ask("Reset settings?", l, 3, "Reset", 0) == 1) {
				cfg_default(&r->c);
				r->pic = 0;
				lang_on(1);
				save_msg();
				rom_probe(ST());
			}
		}
	}
}

/* ---------- Device info ---------- */
static u32 mem_gb(void)                         /* what lk adds up for its "Total DRAM" line (0x10270), in whole GB; 0 = unknown */
{
	const u8 *t = mb_tab;                   /* u32 free blocks; {start, size, rank} x 128 at +8; u32 reserved at +0xc10; {start, size, map, name} at +0xc18 */
	u64 sum = 0;
	u32 i, n;
	if ((u64)t >> 32 != 0xffff0000u)        /* not lk's own memory */
		return 0;
	n = *(const u32 *)t;
	for (i = 0; i < n && i < 128; i++)
		sum += *(const u64 *)(t + 16 + 24 * i);
	n = *(const u32 *)(t + 0xc10);
	for (i = 0; i < n && i < 128; i++)
		sum += *(const u64 *)(t + 0xc18 + 8 + 152 * i);
	sum = (sum + (1u << 30) - 1) >> 30;
	return sum <= 64 ? (u32)sum : 0;
}

/* "FlashID=Hosing+eUFS2.2_256" on the kernel's command line (lk puts it there) -> "Hosing eUFS2.2, 256 GB" */
static void flash_txt(char *o, u32 n)
{
	const char *p = (const char *)kcmd_buf[0], *e = (const char *)kcmd_buf[1];
	char a[40];
	u32 i = 0, us = 0;
	snprintf(o, n, "-");
	if (!p || e < p || e - p > 0x2000)
		return;
	for (; e - p > 10 && neq(p, "FlashID=", 8); p++)
		;
	if (e - p <= 10)
		return;
	for (p += 8; p < e && *p > ' ' && i < sizeof(a) - 1; p++) {
		if (*p == '_')
			us = i;
		a[i++] = *p == '+' ? ' ' : *p;
	}
	a[i] = 0;
	if (us && a[us + 1] >= '0' && a[us + 1] <= '9') {
		a[us] = 0;
		snprintf(o, n, "%s, %s GB", a, a + us + 1);
	} else
		snprintf(o, n, "%s", a);
}

static int di_head(int y, const char *t, const char *r)
{
	m_text(XL, y, t, 2, C_SUB, 0);
	if (r)
		m_text(XR - tw(r), y, r, 2, C_LABEL, 0);
	return y + 54;
}
static int di_line(int y) { rule(y + 8); return y + 40; }
static int di_kv(int y, const char *k, const char *v, int c) { m_text(XL, y, k, 2, C_LABEL, 0); m_text(300, y, v, 2, c, 0); return y + 46; }

static void di_item(void *ctx, int i, int on)
{
	if (i)
		vrow(*(int *)ctx, "Fastboot variables", "Every value fastboot reports", ">", on);
	else
		vrow(332, "< Back", 0, 0, on);
}

static void info_page(void)
{
	struct gpt *g = malloc(sizeof(*g));
	struct info *in = malloc(sizeof(*in));
	char t[64], n[RN(0)], msg[96];
	u8 *st = ST();
	int y, ysd, yv, sel = 1, card = 0, i, b = on_b(), same, bad;
	u32 gb = mem_gb();
	if (!g || !in)
		goto out;
	bad = gpt_open(g) != 0;
	same = lk_same(b ? "lk_a" : "lk_b");
	for (;;) {
		y = ui_top("TOOLS  >  DEVICE INFO") + 10 + RP;
		ui_foot(FOOT_SEL);
		y = di_head(y, "PHONE", 0);
		y = di_kv(y, "Model", MODEL_NAME "  " MODEL_CHIP "  " MODEL_SOC, C_ITEM);
		if (gb)
			snprintf(t, sizeof(t), "%u GB", gb);
		else
			snprintf(t, sizeof(t), "-");
		y = di_kv(y, "Memory", t, C_ITEM);
		flash_txt(t, sizeof(t));
		y = di_kv(y, "Storage", t, C_ITEM);
		i = *(int *)(st + B_MV_);
		if (i >= 0 && batt_level() >= 0)
			snprintf(t, sizeof(t), charging() ? "%u.%02u V  %d%%  charging" : "%u.%02u V  %d%%", i / 1000, i % 1000 / 10, batt_level());
		else if (i >= 0)
			snprintf(t, sizeof(t), "%u.%02u V", i / 1000, i % 1000 / 10);
		else
			snprintf(t, sizeof(t), "?");
		y = di_line(di_kv(y, "Battery", t, C_ITEM));
		y = di_head(y, "MORPHEUS", 0);
		y = di_kv(y, "Version", VER_NO, C_ITEM);
		snprintf(t, sizeof(t), same == 1 ? "in use: %s    same version on a and b" : same ? "in use: %s    no Morpheus on the other" :
			 "in use: %s    other version on the other", b ? "b" : "a");
		y = di_line(di_kv(y, "Slots", t, same == 1 ? C_ITEM : C_WARN));
		y = di_head(y, "ROMS", "space for data");
		for (i = 0; i < (int)g->nrom && !bad; i++, y += 46) {
			struct rom *r = &g->rom[i];
			int c = r->state == R_EMPTY ? C_LABEL : C_ITEM;
			rom_name(n, r->num);
			snprintf(t, sizeof(t), r->state == R_EMPTY ? "%s  (empty)" : "%s", n);
			m_text(XL, y, t, 2, c, 0);
			gb_txt(t, r->data);
			m_text(XR - tw(t), y, t, 2, c, 0);
		}
		if (bad)
			m_text(XL, y, g->bad, 2, C_WARN, 0), y += 46;
		y = di_line(y);
		ysd = y = di_head(y, "SD CARD", 0);
		yv = y + 46 + 46 + 40;
		rule(yv - 32);
		for (;;) {
			m_fill(60, ysd - 4, W - 120, 92, C_BG);
			if (!card)
				m_text(XL, ysd, "Reading the SD card ...", 2, C_LABEL, 0);
			else if (in->err)
				di_kv(ysd, "Card", sd_present() ? "card error" : "no SD card", C_LABEL);
			else {
				snprintf(t, sizeof(t), in->fat ? "%s  %s  %s free" : "%s  %s  not FAT32 or exFAT", in->name, in->size, in->free);
				di_kv(ysd, "Card", t, C_ITEM);
				m_box(XL, ysd + 46, XR - XL, 22, C_FRAME);
				if (in->fat)
					m_fill(XL + 4, ysd + 50, (XR - XL - 8) * (100 - in->pct) / 100, 14, C_BATT);
			}
			items(&yv, di_item, 2, sel);
			if (card)
				break;
			m_flush();
			if (sd_present()) {
				card_info(in, msg, 0);
				sd_hw_off();
			} else {
				memset(in, 0, sizeof(*in));
				in->err = "";
			}
			card = 1;
		}
		if (!item_wait(&yv, di_item, 2, &sel))
			break;
		fb_vars();
	}
out:
	if (g) {
		gpt_close(g);
		free(g);
	}
	if (in)
		free(in);
}

/* ---------- fastboot oem morpheus name | tz | clock | time | lang | opt (the replies stay English) ---------- */
static int dec(const char **s, long *v)         /* a number without sign; 0 = read */
{
	const char *p = *s;
	*v = 0;
	if (*p < '0' || *p > '9')
		return -1;
	for (; *p >= '0' && *p <= '9' && *v < 100000000000L; p++)
		*v = *v * 10 + *p - '0';
	*s = p;
	return 0;
}

static int set_fb(const char *a, char *msg)     /* -1 = not one of these */
{
	struct cfgram *r = CR();
	char t[OWN_LEN + 2], nm[24];
	long v, w = 0;
	u32 i;
	int neg;
	const char *bad = 0;
	if (!r)
		return -1;
	if (!neq(a, "name ", 5) || !neq(a, "opt ", 4)) {
		int opt = a[0] == 'o';
		a += opt ? 4 : 5;
		if (dec(&a, &v) || v < 1 || v > ROM_MAX || (*a && *a != ' ')) {
			snprintf(msg, 96, "which ROM? 1 to %u", ROM_MAX);
			return 1;
		}
		while (*a == ' ')
			a++;
		for (i = 0; i < OWN_LEN + 1 && a[i]; i++)
			t[i] = a[i] == '"' ? ' ' : a[i];
		t[i] = 0;
		clean(t, OWN_LEN + 1);
		i = (u32)slen(t);
		if (!opt) {
			if (i > NAME_LEN) {
				snprintf(msg, 96, "too long: %u letters, %u fit", i, NAME_LEN);
				return 1;
			}
			memcpy(r->c.name[v - 1], t, i + 1);
		} else if (i) {
			char *o = r->c.opt[v - 1].own;
			u32 n = (u32)slen(o);
			if (streq(t, "clear"))
				memset(&r->c.opt[v - 1], 0, sizeof(struct ropt));
			else if (n + 1 + i > OWN_LEN) {
				snprintf(msg, 96, "too long: %u letters left", OWN_LEN - n);
				return 1;
			} else
				snprintf(o + n, OWN_LEN + 1 - n, "%s%s", n ? " " : "", t);
		}
		if (!opt || i)
			if (cfg_save())
				goto nosave;
		rom_name(nm, (u32)v);
		if (opt) {
			char l[256];
			opt_txt(l, sizeof(l), (u32)v);
			snprintf(msg, 96, "ROM %u adds: %s", (u32)v, l[0] ? "" : "nothing");
			fastboot_info(msg);
			for (i = 0; l[i]; i += (u32)slen(t)) {  /* lk cuts a line after 59 letters */
				snprintf(t, 51, "%s", l + i);
				fastboot_info(t);
			}
		} else {
			snprintf(msg, 96, "ROM %u: %s", (u32)v, nm);
			fastboot_info(msg);
		}
		return 0;
	}
	if (!neq(a, "tz ", 3)) {
		a += 3;
		neg = *a == '-';
		if (*a == '-' || *a == '+')
			a++;
		if (dec(&a, &v) || (*a == ':' && (a++, dec(&a, &w))) || *a || v > 14 || w > 59 || w % 15 || (v = v * 60 + w, v > (neg ? 720 : 840)))
			bad = "tz +8, tz -3:30 (-12 to +14)";
		else
			r->c.tz = (short)(neg ? -v : v);
	} else if (!neq(a, "clock ", 6)) {
		if (streq(a + 6, "12") || streq(a + 6, "24"))
			r->c.h12 = a[6] == '1';
		else
			bad = "clock 12 or clock 24";
	} else if (!neq(a, "time ", 5)) {
		a += 5;
		if (dec(&a, &v) || *a || v < days_of(2026, 1, 1) * 86400 || v >= days_of(2100, 1, 1) * 86400)
			bad = "time <seconds since 1970>, on Linux: date +%s";
		else if (now_utc(&w) == 1) {
			snprintf(msg, 96, "the clock is right already, Android sets it");
			return 1;
		} else
			time_store(v);
	} else if (!neq(a, "lang ", 5)) {
		a += 5;
		for (i = 0; i <= LT_LANGS && !streq(a, lang_id[i]); i++)
			;
		if (i <= LT_LANGS)
			r->c.lang = (u8)i;
		else
			bad = "lang en, fil, id, ru or tr";
	} else if (!streq(a, "settings"))
		return -1;
	else
		goto show;
	if (bad) {
		snprintf(msg, 96, "use: oem morpheus %s", bad);
		return 1;
	}
	if (cfg_save())
		goto nosave;
show:
	{
		char z[16], k[32];
		tz_txt(z, sizeof(z), r->c.tz);
		clock_txt(k, sizeof(k));
		snprintf(msg, 96, "%s, %s, %s hours, lang %s", k, z, r->c.h12 ? "12" : "24", lang_id[r->c.lang]);
		fastboot_info(msg);
	}
	return 0;
nosave:
	snprintf(msg, 96, "could not write the settings to misc");
	return 1;
}
