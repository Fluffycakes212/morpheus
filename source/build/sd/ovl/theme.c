/* Settings > Theme and the picture above the main menu (2.2). Included by dev.c. */
#include "pics.c"
#define PIC_Y 296
#define PIC_Z 8                         /* one square of the drawing = 8 x 8 px */
#define PIC_STEP 66                     /* ms per frame */
#define MISC_PIC 0x3d00                 /* misc: the picture Random showed last */
struct picr { char magic[8]; u32 last, crc; };

static u32 *pic_buf(void)
{
	struct cfgram *r = CR();
	if (r && !r->pb)
		r->pb = malloc(GW * GH * 4);
	return r ? r->pb : 0;
}

/* which picture this start shows; Random: another one than the last time */
static int pic_now(void)
{
	struct cfgram *r = CR();
	struct picr p;
	int n = cfg_pic(), last;
	if (n != PIC_RND || !r)
		return n;
	if (!r->pic) {
		last = misc_io(MISC_PIC, &p, sizeof(p), 0) || neq(p.magic, "MORPHPIC", 8) || p.crc != crc32(&p, 12) || p.last > PIC_N ? 0 : (int)p.last;
		n = 1 + (int)(tk() / 7 % (last ? PIC_N - 1 : PIC_N));
		if (last && n >= last)
			n++;
		r->pic = (u8)n;
		memset(&p, 0, sizeof(p));
		memcpy(p.magic, "MORPHPIC", 8);
		p.last = (u32)n;
		p.crc = crc32(&p, 12);
		misc_io(MISC_PIC, &p, sizeof(p), 1);
	}
	return r->pic;
}

/* draw picture n into the menu's buffer; show: bring it to the display too (while the menu waits for a key) */
static void pic_frame(int n, int show)
{
	struct tui *u = TU();
	u32 *b = pic_buf();
	int x, y, i;
	if (!n || !u || !u->bb || !b)           /* no second buffer: no picture */
		return;
	CR()->pt = cur_ms();
	pic_draw(b, n, CR()->pt);
	for (y = 0; y < GH; y++) {
		u8 *d = u->bb + (u64)ROWB * (PIC_Y + y * PIC_Z);
		u64 *q = (u64 *)d;
		for (x = 0; x < GW; x++) {
			u64 c = b[y * GW + x];
			c |= c << 32;
			*q++ = c, *q++ = c, *q++ = c, *q++ = c;
		}
		for (i = 1; i < PIC_Z; i++)
			cp32(d + (u64)ROWB * i, d, ROWB);
	}
	if (!show)
		return;
	cp32(u->fb + (u64)ROWB * PIC_Y, u->bb + (u64)ROWB * PIC_Y, (u64)ROWB * GH * PIC_Z);
	show_rows(u->fb, PIC_Y, PIC_Y + GH * PIC_Z, &u->pf, 0, "menu");
}
static int pic_due(void) { struct cfgram *r = CR(); return r && cur_ms() - r->pt >= PIC_STEP; }

/* ---------- the page: 1..7 = Moon, Lights, Cat, Jeepney, Planets, Random, None; 8..14 = the colours ---------- */
#define TH_W 228
static int th_tile(int p) { return !p ? 7 : p; }        /* setting -> tile */
static void th_item(void *ctx, int i, int on)
{
	static const char *const pn[7] = { "Moon", "Lights", "Cat", "Jeepney", "Planets", "Random", "None" };
	int k = i <= 7 ? i - 1 : i - 8, x = 68 + k % 4 * 238, y = i <= 7 ? 536 + k / 4 * 280 : 1176 + k / 4 * 250, h = i <= 7 ? 200 : 170, used, a, b;
	const char *n;
	u32 *buf = pic_buf();
	(void)ctx;
	if (!i) {
		vrow(332, "< Back", 0, 0, on);
		return;
	}
	n = i <= 7 ? pn[k] : th_nm[k];
	used = i <= 7 ? th_tile(cfg_pic()) == i : cfg_theme() == k;
	m_fill(x - 8, y - 8, TH_W + 16, h + 56, on ? C_BLUE : C_BG);
	m_fill(x, y, TH_W, h, C_BG);
	m_box(x, y, TH_W, h, on ? C_WHITE : C_FRAME);
	m_text(x + (TH_W - tw(n)) / 2, y + h + 8, n, 2, on || used ? C_WHITE : C_ITEM, 0);
	if (i <= PIC_N && buf && *(int *)(ST() + 16) == 4) {
		pic_draw(buf, i, 1300);
		for (a = 0; a < 196; a++) {
			u32 *d = (u32 *)(*(u8 **)ST() + (u64) * (u32 *)(ST() + 20) * (y + 2 + a)) + x + 2;
			for (b = 0; b < 224; b++)
				d[b] = buf[(4 + a / 2) * GW + 12 + b / 2];
		}
	} else if (i == PIC_RND)
		(m_text)(x + 90, y + 52, "?", 6, C_TITLE, 0);
	else if (i >= 8) {                      /* a small menu in these colours */
		th_set(k);
		(m_text)(x + 16, y + 12, "Main", 3, C_TITLE, 0);
		m_fill(x + 14, y + 66, 200, 2, C_FRAME);
		m_fill(x + 14, y + 80, 200, 38, C_BLUE);
		m_text(x + 24, y + 83, "Start", 2, C_WHITE, 0);
		m_text(x + 24, y + 126, "Tools", 2, C_LABEL, 0);
		th_apply();
	}
	if (used) {
		m_fill(x + 184, y + 8, 36, 36, C_BG);
		m_box(x + 184, y + 8, 36, 36, C_WHITE);
		m_fill(x + 192, y + 16, 20, 20, C_BATT);
	}
	zadd(x - 8, y - 8, TH_W + 16, h + 56, on, 0, 0);
}

static void theme_page(void)
{
	struct cfgram *r = CR();
	u8 old = r->c.sdsafe;
	int sel = th_tile(cfg_pic()), i;
	for (;;) {
		ui_top("SETTINGS  >  THEME");
		ui_foot(FOOT_SEL);
		m_text(XL, 482, "PICTURE ABOVE THE MAIN MENU", 2, C_LABEL, 0);
		m_fill(60, 1096, W - 120, 2, C_FRAME);
		m_text(XL, 1122, "COLOUR", 2, C_LABEL, 0);
		m_fill(60, 1690, W - 120, 2, C_FRAME);
		m_text(XL, 1722, "Changes at once, on every page.", 2, C_LABEL, 0);
		m_text(XL, 1766, "Random: another picture at every start.", 2, C_LABEL, 0);
		m_text(XL, 1810, "Warnings stay amber and errors stay red.", 2, C_LABEL, 0);
		m_text(XL, 1854, "The start screen stays as it is.", 2, C_LABEL, 0);
		items(0, th_item, 15, sel);
		i = item_wait(0, th_item, 15, &sel);
		if (!i)
			break;
		if (i <= 7)
			r->c.sdsafe = (u8)((r->c.sdsafe & ~0x70u) | (i == 7 ? 0 : i) << 4), r->pic = 0;
		else
			r->c.sdsafe = (u8)((r->c.sdsafe & ~0x0eu) | (i - 8) << 1);
	}
	if (r->c.sdsafe != old)
		save_msg();
}
