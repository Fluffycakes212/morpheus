/* Start screen "Morpheus Inside" (developer build): the phone's own
 * start picture (logo partition of this slot, picture 0), "Morpheus Inside" under it, and an icon next to Volume down and POWER that is green
 * while its button is down. Both down together = the menu. Nothing pressed for 5 s = Android. A picture that can't be read = black behind the text.
 * Included by dev.c. */
void *ds_open(int kind, const void *head, unsigned long n);
int ds_run(void *s, const u8 **in, unsigned long *inlen, u8 **out, unsigned long *outlen);
void ds_close(void *s);

#define SPL_MS 5000
#define SPL_VOL (SCR_H / 2 - 370)                     /* icon rows: POWER = Android's own value for this phone (1100); Volume down is measured by eye */
#define SPL_PWR (SCR_H / 2 - 130)
#define SPL_X 1000
#define SPL_R 46

/* picture 0 -> d (W x SCR_H x 4). File: 512 B header, u32 count, u32 size, u32 offset[count], each picture a zlib stream of BGRA rows */
#ifdef PANEL_W
#define SPL_BYTES ((u64)PANEL_W * PANEL_H * 4)
static int spl_read(u8 *d);
/* the picture has the panel's size: put it on the canvas so that it comes out in its own size (the canvas shows the middle PV_W columns) */
static int spl_picture(u8 *d)
{
	u8 *t = malloc(SPL_BYTES);
	int x, y, r = 1;
	memset(d, 0, (u64)ROWB * SCR_H);
	if (!t)
		return 1;
	if (!(r = spl_read(t)))
		for (y = 0; y < SCR_H; y++) {
			const u32 *f = (const u32 *)t + (u64)((2 * y + 1) * SC_A / (2 * SC_B)) * PANEL_W + PV_X;
			u32 *o = (u32 *)(d + (u64)y * ROWB);
			for (x = 0; x < W; x++)
				o[x] = f[(2 * x + 1) * SC_A / (2 * SC_B)];
		}
	free(t);
	return r;
}
static int spl_read(u8 *d)
#else
#define SPL_BYTES ((u64)W * SCR_H * 4)
static int spl_picture(u8 *d)
#endif
{
	char nm[16];
	u32 h[4], n;
	unsigned long il, ol = SPL_BYTES;
	const u8 *ip;
	u8 *z = 0, *op = d;
	void *b, *s = 0;
	int r = 0;
	snprintf(nm, sizeof(nm), "logo%s", slot_suffix());
	if (!(b = bio_open_by_label(nm)))
		return 1;
	if (bio_read(b, h, 0, 4) != 4 || h[0] != 0x58881688 || bio_read(b, h, 512, 16) != 16 || h[0] < 2 || h[0] > 1000 || h[2] < 16 || h[3] <= h[2] + 8 ||
	    h[3] > (24u << 20) || (n = h[3] - h[2]) > (4u << 20) || !(z = malloc(n)) || bio_read(b, z, 512 + h[2], n) != (long)n || (z[0] & 15) != 8)
		r = 1;
	bio_close(b);
	if (!r && (s = ds_open(1, 0, 0))) {
		ip = z + 2;                     /* behind the zlib header */
		il = n - 2;
		do {
			unsigned long i0 = il, o0 = ol;
			r = ds_run(s, &ip, &il, &op, &ol);
			wdt_kick();
			if (!r && i0 == il && o0 == ol)
				break;
		} while (!r && ol);
		ds_close(s);
	}
	if (z)
		free(z);
	if (r < 0 || ol || !s) {
		memset(d, 0, SPL_BYTES);
		return 1;
	}
	return 0;
}

static void spl_disc(int cy, int r0, int r1, int c, int cut)  /* rows of the ring r0..r1; cut: open at the top (POWER sign) */
{
	int x, y, a;
	for (y = -r1; y <= r1; y++)
		for (x = -r1, a = r1 + 1; x <= r1 + 1; x++) {
			int q = x * x + y * y, in = x <= r1 && q <= r1 * r1 && q >= r0 * r0 && (!cut || y > -9 || x > 11 || x < -11);
			if (in && a > r1)
				a = x;
			else if (!in && a <= r1) {
				m_fill(SPL_X + a, cy + y, x - a, 1, c);
				a = r1 + 1;
			}
		}
}

static void spl_icon(int pwr, int on)
{
	int y = pwr ? SPL_PWR : SPL_VOL, ink = on ? C_BG : C_ITEM;
	spl_disc(y, on ? 0 : SPL_R - 4, SPL_R, on ? C_TITLE : C_ITEM, 0);
	if (pwr) {
		spl_disc(y, 15, 20, ink, 1);
		m_fill(SPL_X - 2, y - 24, 5, 24, ink);
	} else
		m_fill(SPL_X - 17, y - 3, 35, 6, ink);
}

#define SPL_B (2 * SPL_R + 4)           /* the picture under an icon */
static void spl_under(u8 *keep, int put)
{
	int i, k;
	for (k = 0; k < 2; k++)
		for (i = 0; i < SPL_B; i++) {
			u8 *f = *(u8 **)TU()->st + (u64)ROWB * ((k ? SPL_PWR : SPL_VOL) - SPL_R - 2 + i) + (SPL_X - SPL_R - 2) * 4, *q = keep + (k * SPL_B + i) * SPL_B * 4;
			memcpy(put ? f : q, put ? q : f, SPL_B * 4);
		}
}

/* 0 = both buttons: open the menu, 1 = start Android, -1 = no memory: the menu with its timer, as before */
static __attribute__((noinline)) int splash(int hidden)   /* hidden: the bare picture for 2 s, no text, no icons; the buttons work the same */
{
	static const char a[] = "Morpheus", b[] = " Inside";
	struct tui *u = TU();
	u8 *keep;
	u32 dl, t0 = cur_ms(), ms = hidden ? 2000 : SPL_MS;
	int v = -1, p = -1, r, x = (W - 15 * CW * 3) / 2;
	if (!u || !u->bb || !(keep = malloc(2 * SPL_B * SPL_B * 4)))
		return -1;
	r = spl_picture(u->bb);
	if (!hidden) {
		(m_text)(x, SCR_H / 2 + 32, a, 3, C_TITLE, 0);
		(m_text)(x + 8 * CW * 3, SCR_H / 2 + 32, b, 3, C_ITEM, 0);
	} else
		m_flush();
	spl_under(keep, 0);
	lk_printf("[Morpheus] start screen: picture %s, %u ms\n", r ? "not read" : "ok", cur_ms() - t0);
	for (dl = cur_ms() + ms;;) {
		int nv = quiet_key(1), np = quiet_key(2);
		wdt_kick();
		if (nv != v || np != p) {
			v = nv;
			p = np;
			if (!hidden) {
				spl_under(keep, 1);
				spl_icon(0, v);
				spl_icon(1, p);
				m_flush();
			}
		}
		if (v && p) {                           /* seen as green for a moment; the menu comes when both are let go */
			r = 0;
			udelay(150000);
			break;
		}
		if (v || p)
			dl = cur_ms() + ms;         /* a button is down: the 5 s start again when it is let go */
		else if ((int)(dl - cur_ms()) <= 0) {
			spl_under(keep, 1);             /* the icons do nothing any more */
			m_flush();
			r = 1;
			break;
		}
		udelay(10000);
	}
	free(keep);
	return r;
}
