/* Settings of the developer menu, the clock and the menu language. Included by ui2.c.
 *   Record: "MORPHCFG" in misc, two copies (the older one is overwritten, newest valid one wins), so a ROM wipe keeps it.
 *   Clock: read from the PMIC's clock (MT6358; Android keeps it in UTC). Never written: "Set the time" only stores what the
 *     chip showed then and the right time, used while the chip's own date makes no sense (battery ran empty).
 *   Language: tr() looks an English text up in the table made from build/lang/menu.txt (build/lang.py). Texts are translated
 *     where they are drawn or formatted, so the code keeps the English ones. Off while a fastboot command runs.
 * In RAM: third page of the storage code's RAM (dev.c fb_ram). */
#include "lang_tab.h"

#define MISC_CFG(i) (0x3000 + 0x700 * (i))      /* vendor space of misc; the slot and menu records are at 0x3f00 */
#define NAME_LEN 20
#define SKIP_LEN 40
#define OWN_LEN 110
#define TZ_DEFAULT 480
struct ropt { u8 klog; char skip[SKIP_LEN + 1], own[OWN_LEN + 1]; };
struct cfg {
	char magic[8];
	u32 size, seq;
	long chip0, set0;                       /* "Set the time": chip then, UTC then; set0 0 = not set */
	short tz;                               /* minutes east of UTC */
	u8 h12, lang;
	char name[ROM_MAX][NAME_LEN + 1];       /* "" = the usual name */
	struct ropt opt[ROM_MAX];
	u8 sdsafe;                              /* bit 0: SD card always at 26 MHz (Tools > Card > Safe); bits 1-3 colours, 4-6 picture (Settings > Theme); was padding, old records read 0 */
	u8 show;                                /* Tools > Show Morpheus: 0 after a crash, 1 always, 2 hidden (start.c); was padding too */
	u32 crc;
};
_Static_assert(sizeof(struct cfg) <= 0x700, "settings record does not fit");
_Static_assert(__builtin_offsetof(struct cfg, sdsafe) == 1254 && sizeof(struct cfg) == 1264, "settings record layout changed");
struct cfgram { struct cfg c; int loaded, lang; u32 act; u8 sd_mhz, sd_slow, tl, pic; u16 shot; u8 sd_on; struct vol *vol; char *tx; unsigned short *to; u32 *pb, pt;
#ifdef PANEL_W
	u8 *cv, *pfb;                           /* anim.c: the 1080 x 2460 canvas, the panel's real framebuffer */
#endif
};
	/* tx, to: the texts of language tl, unpacked, and where each one starts; pic: the picture of this start when it is Random; pb, pt: its drawing, when it was drawn */
	   /* sd_mhz: the card's speed now (0 = off); sd_slow: errors at 48 MHz this start */
_Static_assert(sizeof(struct cfgram) <= 0x1000, "settings do not fit their page");

static struct cfgram *CR(void)                  /* 0 = no RAM page: default settings, English */
{
	u64 t;
	__asm__ volatile("mrs %0, tpidr_el0" : "=r"(t));
	return t == OVL_RAM ? (struct cfgram *)(OVL_RAM + 0x2000) : 0;
}

__attribute__((noinline)) const char *tr(const char *s)
{
	struct cfgram *r = CR();
	u32 h = 0x811c9dc5, a = 0, b = LT_N, m;
	const char *p = s;
	if (!r || r->lang < 1 || r->lang > LT_LANGS || !s)
		return s;
	for (; *p; p++)
		h = (h ^ (u8)*p) * 0x01000193;
	while (a < b) {
		m = (a + b) / 2;
		if (lt_hash[m] < h)
			a = m + 1;
		else
			b = m;
	}
	if (a == LT_N || lt_hash[a] != h || !r->tx || r->tl != r->lang || !r->tx[r->to[a]])
		return s;
	return r->tx + r->to[a];
}

/* unpack the texts of language l (1..); they stay in memory until another language is chosen. No memory = English */
void *ds_open(int kind, const void *head, unsigned long n);
int ds_run(void *s, const u8 **in, unsigned long *inlen, u8 **out, unsigned long *outlen);
void ds_close(void *s);
static void lang_load(struct cfgram *r, int l)
{
	unsigned long il, ol;
	const u8 *ip;
	u8 *op, *t;
	void *s;
	u32 i, k, n;
	int e = 0;
	if (l < 1 || l > LT_LANGS || (r->tx && r->tl == l))
		return;
	n = lt_pk[l - 1].n;
	t = malloc(n + 1 + 2 * LT_N + 1);
	s = t ? ds_open(1, 0, 0) : 0;
	ip = lt_pk[l - 1].z;
	il = lt_pk[l - 1].zn;
	op = t;
	ol = n;
	while (s && !e && ol) {
		unsigned long i0 = il, o0 = ol;
		e = ds_run(s, &ip, &il, &op, &ol);
		if (!e && i0 == il && o0 == ol)
			break;
	}
	if (s)
		ds_close(s);
	if (!s || e < 0 || ol) {
		lk_printf("[Morpheus] language %d: %s\n", l, t ? "not unpacked" : "no memory");
		if (t)
			free(t);
		return;
	}
	if (r->tx)
		free(r->tx);
	r->tx = (char *)t;
	r->to = (unsigned short *)(t + ((n + 1) & ~1u));
	for (i = k = 0; i < LT_N; i++) {
		r->to[i] = (unsigned short)k;
		while (k < n && t[k])
			k++;
		k++;
	}
	r->tl = (u8)l;
}
static const char *plural(u32 n) { struct cfgram *r = CR(); return n == 1 || (r && r->lang) ? "" : "s"; }

/* ---------- misc ---------- */
static u32 crc32(const void *p, u32 n)
{
	const u8 *b = p;
	u32 c = ~0u, k;
	while (n--) {
		c ^= *b++;
		for (k = 0; k < 8; k++)
			c = c >> 1 ^ (0xedb88320u & -(c & 1));
	}
	return ~c;
}

static int misc_io(u64 off, void *buf, u32 n, int write)        /* 0 = ok */
{
	void *d = bio_open_by_label("misc");
	long r;
	if (!d)
		return -1;
	r = write ? bio_write(d, buf, off, n) : bio_read(d, buf, off, n);
	bio_close(d);
	return r == (long)n ? 0 : -1;
}

static void cfg_default(struct cfg *c)
{
	u32 seq = c->seq;
	memset(c, 0, sizeof(*c));
	memcpy(c->magic, "MORPHCFG", 8);
	c->size = sizeof(*c);
	c->seq = seq;
	c->tz = TZ_DEFAULT;
}

static int cfg_good(struct cfg *c)
{
	return !neq(c->magic, "MORPHCFG", 8) && c->size == sizeof(*c) && crc32(c, __builtin_offsetof(struct cfg, crc)) == c->crc;
}

/* text from misc or the PC ends up on the screen and on the kernel's command line: printable only */
static void clean(char *s, u32 max)
{
	u32 i, o = 0;
	for (i = 0; i < max && s[i]; i++)
		if (s[i] > 32 && s[i] < 127)
			s[o++] = s[i];
		else if (o && s[o - 1] != ' ')          /* one space between words, none in front */
			s[o++] = ' ';
	while (o && s[o - 1] == ' ')
		o--;
	s[o] = 0;
}

static void cfg_load(void)                      /* once per boot */
{
	struct cfgram *r = CR();
	struct cfg *t;
	int i, k;
	if (!r || r->loaded)
		return;
	r->loaded = 1;
	r->c.seq = 0;
	cfg_default(&r->c);
	t = malloc(sizeof(*t));
	if (!t)
		return;
	for (i = k = 0; i < 2; i++)
		if (!misc_io(MISC_CFG(i), t, sizeof(*t), 0) && cfg_good(t) && (!k || (int)(t->seq - r->c.seq) > 0)) {
			r->c = *t;
			k = 1;
		}
	free(t);
	if (r->c.lang > LT_LANGS)
		r->c.lang = 0;
	if (r->c.tz < -720 || r->c.tz > 840)
		r->c.tz = TZ_DEFAULT;
	for (i = 0; i < ROM_MAX; i++) {
		clean(r->c.name[i], NAME_LEN);
		clean(r->c.opt[i].skip, SKIP_LEN);
		clean(r->c.opt[i].own, OWN_LEN);
	}
}

static int cfg_save(void)                       /* 0 = written and read back */
{
	struct cfgram *r = CR();
	struct cfg *t = malloc(sizeof(*t));
	int e = -1;
	if (r && t) {
		r->c.seq++;
		r->c.crc = crc32(&r->c, __builtin_offsetof(struct cfg, crc));
		e = misc_io(MISC_CFG(r->c.seq & 1), &r->c, sizeof(r->c), 1) || misc_io(MISC_CFG(r->c.seq & 1), t, sizeof(*t), 0) ||
		    neq(t, &r->c, sizeof(*t));
	}
	if (t)
		free(t);
	lk_printf("[Morpheus] settings saved: %s\n", e ? "FAILED" : "ok");
	return e;
}

/* Settings > Theme: colours 0..6 (0 = Green), picture 0..6 (0 = None, 1..5, 6 = Random: another one at every start) */
#define PIC_N 5
#define PIC_RND 6
static int cfg_theme(void) { struct cfgram *r = CR(); return r ? r->c.sdsafe >> 1 & 7 : 0; }
static int cfg_pic(void) { struct cfgram *r = CR(); int p = r ? r->c.sdsafe >> 4 & 7 : 0; return p > PIC_RND ? 0 : p; }

/* SD card speed, asked by sdhw.c (another file). 48 MHz unless Safe is chosen or the card had errors at 48 MHz since this start. No RAM page: 26 MHz. */
int sd_fast(void)
{
	struct cfgram *r = CR();
	if (!r)
		return 0;
	cfg_load();
	return !(r->c.sdsafe & 1) && !r->sd_slow;
}

void sd_note(int mhz, int slow)
{
	struct cfgram *r = CR();
	if (!r)
		return;
	r->sd_mhz = (u8)mhz;
	if (slow)
		r->sd_slow = 1;
}

/* the card has power (sdhw.c): a screenshot or the fastboot page must not switch off what another page uses. Off = nothing is open on it any more */
void sd_power(int on)
{
	struct cfgram *r = CR();
	if (!r)
		return;
	r->sd_on = (u8)on;
	if (!on)
		r->vol = 0;
}
int sd_ison(void) { struct cfgram *r = CR(); return r && r->sd_on; }
struct vol *vol_now(void) { struct cfgram *r = CR(); return r ? r->vol : 0; }

/* the volume that is open on the card (fat.c), 0 = none: a screenshot is written through it */
void vol_note(struct vol *v)
{
	struct cfgram *r = CR();
	if (r)
		r->vol = v;
}

int sd_mhz(void) { struct cfgram *r = CR(); return r ? r->sd_mhz : 0; }

/* the RAM page, the settings, and the language for what is drawn next (on = 0: English, for fastboot replies) */
static struct fbram *fb_ram(void);
static void lang_on(int on)
{
	struct cfgram *r;
	if (!fb_ram())
		return;
	r = CR();
	cfg_load();
	r->lang = on ? r->c.lang : 0;
	if (r->lang)
		lang_load(r, r->lang);
}

/* ---------- clock ---------- */
#define Y_OK(y) ((y) >= 2026 && (y) < 2100)     /* older than this build = the chip lost its time */
struct ct { int y; u32 mo, d, h, mi, s, wd; };  /* mo, d from 1; wd 0 = Sunday */

static long days_of(int y, u32 mo, u32 d)       /* since 1970-01-01 */
{
	long yy = y - (mo <= 2), era = yy / 400, yoe = yy - era * 400, doy = (153 * (long)(mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static void ct_of(long t, struct ct *c)         /* t: seconds since 1970, also before */
{
	long days = t / 86400, r = t % 86400, z, era, doe, yoe, doy, mp;
	if (r < 0)
		r += 86400, days--;
	c->h = (u32)(r / 3600);
	c->mi = (u32)(r / 60 % 60);
	c->s = (u32)(r % 60);
	c->wd = (u32)(((days + 4) % 7 + 7) % 7);
	z = days + 719468;
	era = z / 146097;
	doe = z - era * 146097;
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp = (5 * doy + 2) / 153;
	c->d = (u32)(doy - (153 * mp + 2) / 5 + 1);
	c->mo = (u32)(mp < 10 ? mp + 3 : mp - 9);
	c->y = (int)(yoe + era * 400 + (c->mo <= 2));
}

static u32 mon_len(int y, u32 mo)
{
	return mo == 2 ? 28 + (y % 4 == 0 && (y % 100 || y % 400 == 0)) : 30 + ((mo + (mo > 7)) & 1);
}

static long rtc_read(int *year)                 /* what the chip says, as seconds since 1970 */
{
	static const u16 reg[6] = { 0x592, 0x594, 0x596, 0x598, 0x59c, 0x59e };         /* s, min, h, day, month, year */
	static const u8 mask[6] = { 0x3f, 0x3f, 0x1f, 0x1f, 0xf, 0x7f };
	u16 v[6], again = 0;
	int i, n;
	for (n = 0; n < 3; n++) {
		for (i = 0; i < 6; i++) {
			v[i] = 0;
			pwrap(0, reg[i], 0, &v[i]);
			v[i] &= mask[i];
		}
		pwrap(0, reg[0], 0, &again);
		if ((again & mask[0]) >= v[0])          /* no minute change while reading */
			break;
	}
	*year = 1968 + v[5];
	if (!v[3] || v[4] < 1 || v[4] > 12)
		*year = 1968, v[3] = v[4] = 1;
	return days_of(*year, v[4], v[3]) * 86400 + v[2] * 3600 + v[1] * 60 + v[0];
}

static int now_utc(long *t)                     /* 0 = unknown, 1 = the chip is right, 2 = set by the user */
{
	struct cfgram *r = CR();
	int y;
	*t = rtc_read(&y);
	if (Y_OK(y))
		return 1;
	if (r && r->c.set0 && *t >= r->c.chip0) {       /* smaller: the chip lost power once more */
		*t += r->c.set0 - r->c.chip0;
		return 2;
	}
	return 0;
}

static int now_local(struct ct *c)
{
	struct cfgram *r = CR();
	long t;
	int k = now_utc(&t);
	ct_of(t + (r ? r->c.tz : TZ_DEFAULT) * 60L, c);
	return k;
}

#ifdef MORPHEUS_DEV
u32 fat_when(void);
u32 fat_when(void)                              /* FAT / exFAT time stamp: local time now; unknown clock: 2026-12-11 00:00 */
{
	struct ct c;
	if (!CR() || !now_local(&c) || c.y < 1980 || c.y > 2107)
		return ((46u << 9) | (12 << 5) | 11) << 16;
	return ((u32)(c.y - 1980) << 25 | c.mo << 21 | c.d << 16) | (c.h << 11 | c.mi << 5 | c.s / 2);
}
#endif

static int lang_now(void) { struct cfgram *r = CR(); return r && r->lang > 0 && r->lang <= LT_LANGS && r->tl == r->lang ? r->lang : 0; }

static void hm_txt(char *o, u32 n, const struct ct *c, int h12, int sec)
{
	char s[8];
	s[0] = 0;
	if (sec)
		snprintf(s, sizeof(s), ":%02u", c->s);
	if (h12)
		snprintf(o, n, "%u:%02u%s %s", (c->h + 11) % 12 + 1, c->mi, s, c->h < 12 ? "AM" : "PM");
	else
		snprintf(o, n, "%02u:%02u%s", c->h, c->mi, s);
}

static int h12(void) { struct cfgram *r = CR(); return r && r->c.h12; }

static void clock_txt(char *o, u32 n)           /* the status line: "Thu 17 Dec  19:42" */
{
	char t[16];
	struct ct c;
	if (!now_local(&c)) {
		snprintf(o, n, "--:--");
		return;
	}
	hm_txt(t, sizeof(t), &c, h12(), 0);
	snprintf(o, n, "%s %u %s  %s", wdab[lang_now()][c.wd], c.d, monab[lang_now()][c.mo - 1], t);
}

static void date_txt(char *o, u32 n, const struct ct *c)
{
	snprintf(o, n, "%s, %u %s %d", wday[lang_now()][c->wd], c->d, month[lang_now()][c->mo - 1], c->y);
}

static void tz_txt(char *o, u32 n, int tz)
{
	int a = tz < 0 ? -tz : tz;
	if (a % 60)
		snprintf(o, n, "UTC%c%d:%02d", tz < 0 ? '-' : '+', a / 60, a % 60);
	else
		snprintf(o, n, "UTC%c%d", tz < 0 ? '-' : '+', a / 60);
}

/* ---------- ROM names ---------- */
static void rom_name(char *o, u32 num)          /* o: 21 bytes */
{
	struct cfgram *r = CR();
	if (r && num >= 1 && num <= ROM_MAX && r->c.name[num - 1][0])
		memcpy(o, r->c.name[num - 1], NAME_LEN + 1);
	else if (num == 1)
		memcpy(o, "Main", 5);
	else
		snprintf(o, 8, "ROM %u", num);
}

/* the ROM is gone: the next one in its place starts without its name and boot options */
static void rom_forget(u32 num)
{
	struct cfgram *r = CR();
	struct ropt *p;
	if (!r || num < 1 || num > ROM_MAX)
		return;
	p = &r->c.opt[num - 1];
	if (!r->c.name[num - 1][0] && !p->klog && !p->skip[0] && !p->own[0])
		return;
	memset(r->c.name[num - 1], 0, NAME_LEN + 1);
	memset(p, 0, sizeof(*p));
	cfg_save();
}

/* ---------- kernel options of a ROM ---------- */
static int opt_any(u32 num)
{
	struct cfgram *r = CR();
	struct ropt *p = r && num >= 1 && num <= ROM_MAX ? &r->c.opt[num - 1] : 0;
	return p && ((p->klog & 1) || p->skip[0] || p->own[0]);
}

static void opt_txt(char *o, u32 n, u32 num)    /* what the kernel gets; "" = nothing */
{
	struct cfgram *r = CR();
	struct ropt *p;
	u32 k = 0;
	o[0] = 0;
	if (!opt_any(num))
		return;
	p = &r->c.opt[num - 1];
	if (p->klog & 1)                        /* bit 0: Detailed; bits 1-2: the log saver (klog.c) */
		k += (u32)snprintf(o, n, "ignore_loglevel printk.devkmsg=on");
	if (p->skip[0])
		k += (u32)snprintf(o + k, n - k, "%smodule_blacklist=%s", k ? " " : "", p->skip);
	if (p->own[0])
		snprintf(o + k, n - k, "%s%s", k ? " " : "", p->own);
}

/* put them on the kernel's command line. lk's own function panics when its buffer is full, so look first */
static void opt_apply(u32 num)
{
	char t[256];
	u32 n = 0;
	opt_txt(t, sizeof(t), num);
	while (t[n])
		n++;
	if (!n)
		return;
	if (!kcmd_buf[0] || kcmd_buf[1] < kcmd_buf[0] || kcmd_buf[1] + n + 258 > kcmd_buf[2]) {         /* leaves lk 256 B */
		lk_printf("[Morpheus] boot options: no room, left out\n");
		return;
	}
	lk_printf("[Morpheus] boot options (%d): %s\n", kcmd_add(t), t);
}
