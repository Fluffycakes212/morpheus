/* Smooth movement in the developer menu.
 * While the menu runs, every screen is drawn into a second buffer (the state block's framebuffer pointer points there);
 * zflush() brings it to the display: a new screen slides in, the blue bar glides, a pop-up grows, everything else is
 * copied. An animation never delays input: a key, a new touch or the finger lifting ends it at once.
 * No memory for the buffer = everything is drawn directly, as before. Included by tpui.c. */

#define SCR_H_ SCR_H
#define STRIP_H 1560                            /* rows of a scrolled list, and the saved row while the bar glides */
#define N_POP 2                                 /* stack entry of a pop-up */
#define BODY_A 228                              /* what slides: between the status lines and the footer */
#define BODY_E (FOOT_RULE_Y - 6)
#define ROWB (W * 4)

#ifdef PANEL_W
/* A panel of another shape (tablet): every page is drawn on a canvas of W x SCR_H_ and scaled onto the panel, centred. scr_map() points the state
 * block at the canvas (behind m_gsetup, and at the start of the menu), scr_unmap() back at the panel for lk's and the asm menu's own drawing. */
#define SC_A 32                                 /* panel pixels ... */
#define SC_B 41                                 /* ... for this many canvas pixels */
_Static_assert(PANEL_H * SC_B == SCR_H_ * SC_A, "scale");
#define PV_W ((W * SC_A + SC_B - 1) / SC_B)
#define PV_X ((PANEL_W - PV_W) / 2)
static struct fbram *fb_ram(void);

__attribute__((noinline)) u8 *scr_canvas(void)
{
	u8 *p = malloc((u64)ROWB * SCR_H_ + 64);
	if (p) {
		p = (u8 *)(((u64)p + 63) & ~63UL);
		memset(p, 0, (u64)ROWB * SCR_H_);
	}
	return p;
}

static int scr_map(u8 *st)                      /* 1 = drawing goes to the canvas */
{
	struct cfgram *r;
	fb_ram();
	r = CR();
	if (!r || *(int *)(st + 16) != 4)
		return 0;
	if (r->cv && *(int *)(st + 8) == W && *(int *)(st + 12) == SCR_H_)
		return 1;
	if (*(int *)(st + 8) != PANEL_W || *(int *)(st + 12) != PANEL_H || *(int *)(st + 20) != PANEL_W * 4 || (!r->cv && !(r->cv = scr_canvas())))
		return 0;
	r->pfb = *(u8 **)st;
	*(u8 **)st = r->cv;
	*(int *)(st + 8) = W;
	*(int *)(st + 12) = SCR_H_;
	*(int *)(st + 20) = ROWB;
	return 1;
}
static void scr_unmap(u8 *st)
{
	struct cfgram *r = CR();
	if (!r || !r->cv || *(int *)(st + 8) != W || *(int *)(st + 12) != SCR_H_)
		return;
	*(u8 **)st = r->pfb;
	*(int *)(st + 8) = PANEL_W;
	*(int *)(st + 12) = PANEL_H;
	*(int *)(st + 20) = PANEL_W * 4;
}

/* canvas rows y0 .. y1 -> the panel: every panel pixel is the average of the 41/32 x 41/32 canvas pixels under it. Three colours in one u64 */
__attribute__((noinline)) void panel_put(const u8 *cv, u8 *fb, int y0, int y1)
{
	u64 acc[W], a;
	int d = y0 * SC_A / SC_B, e = (y1 * SC_A + SC_B - 1) / SC_B, x, i;
	u8 *p0 = fb + (u64)d * PANEL_W * 4, *p;
	if (e > PANEL_H)
		e = PANEL_H;
	for (p = p0; d < e; d++, p += PANEL_W * 4) {
		int s = d * SC_B, y = s / SC_A, w = SC_A - s % SC_A, left = SC_B, first = 1;
		u32 *o = (u32 *)p;
		for (; left; left -= w, w = left < SC_A ? left : SC_A, y++, first = 0) {
			const u32 *c = (const u32 *)(cv + (u64)y * ROWB);
			if (w > left)
				w = left;
			for (x = 0; x < W; x++) {
				u64 v = ((c[x] & 0xff) | (u64)(c[x] & 0xff00) << 13 | (u64)(c[x] & 0xff0000) << 26) * (u32)w;
				acc[x] = first ? v : acc[x] + v;
			}
		}
		for (i = 0; i < PV_X; i++)
			o[i] = 0xff000000;
		for (i = PV_X + PV_W; i < PANEL_W; i++)
			o[i] = 0xff000000;
		for (i = 0; i < PV_W; i++) {
			u64 v = 0;
			s = i * SC_B;
			x = s / SC_A;
			w = SC_A - s % SC_A;
			for (left = SC_B; left && x < W; left -= w, w = left < SC_A ? left : SC_A, x++) {
				if (w > left)
					w = left;
				v += acc[x] * (u32)w;
			}
#define SC_DIV(q) ((((u32)(q) & 0x1fffff) * 39) >> 16)          /* / (41 * 41) */
			o[PV_X + i] = 0xff000000 | SC_DIV(v >> 42) << 16 | SC_DIV(v >> 21) << 8 | SC_DIV(v);
		}
	}
	for (a = (u64)p0 & ~63UL; a < (u64)p; a += 64)
		__asm__ volatile("dc cvac, %0" ::"r"(a) : "memory");
	__asm__ volatile("dsb sy" ::: "memory");
}

static void cache_clean(u8 *fb, int y0, int y1);
static void raw_flush(void)
{
	struct cfgram *r = CR();
	u8 *st = ST(), *keep = *(u8 **)st;
	if (!r || !r->cv || *(int *)(st + 8) != W) {
		m_flush();
		return;
	}
	cache_clean(r->cv, 0, SCR_H_);
	scr_unmap(st);
	m_flush();
	scr_map(st);
	*(u8 **)st = keep;                      /* the menu's second buffer */
}
#else
static void raw_flush(void) { m_flush(); }
#endif

static __attribute__((noinline)) void cp32(void *d, const void *s, u64 n)         /* n: multiple of 32 */
{
	u64 a, b, c, e;
	for (; n; n -= 32)
		__asm__ volatile("ldp %0, %1, [%5], #16\n ldp %2, %3, [%5], #16\n stp %0, %1, [%4], #16\n stp %2, %3, [%4], #16"
				 : "=&r"(a), "=&r"(b), "=&r"(c), "=&r"(e), "+r"(d), "+r"(s) :: "memory");
}
static __attribute__((noinline)) void cp32r(u8 *d, const u8 *s, u64 n)            /* the same from the end: d above s, overlapping */
{
	u64 a, b, c, e;
	d += n;
	s += n;
	for (; n; n -= 32)
		__asm__ volatile("ldp %0, %1, [%5, #-16]!\n ldp %2, %3, [%5, #-16]!\n stp %0, %1, [%4, #-16]!\n stp %2, %3, [%4, #-16]!"
				 : "=&r"(a), "=&r"(b), "=&r"(c), "=&r"(e), "+r"(d), "+r"(s) :: "memory");
}

/* ---------- putting a frame on the display ----------
 * lk's mt_disp_update writes "fb dump: ..." to lk's log and cleans the cache of the whole 10.6 MB screen at EVERY frame. show_rows() cleans
 * only the rows that changed and starts the same refresh (disp_trigger). The first frame of a screen session still goes through lk's own
 * function (it may set things up). Timings go to lk's log every 64 frames: "[Morpheus] screen <where>: ..." */
static u64 tk(void) { u64 v; __asm__ volatile("isb\n mrs %0, cntvct_el0" : "=r"(v)); return v; }
static u32 us_of(u64 t) { u64 f; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f)); return f ? (u32)(t * 1000000 / f) : 0; }

static void perf_say(struct perf *p, const char *where)
{
	if (!p || !p->n)
		return;
	lk_printf("[Morpheus] screen %s: %u frames, %u rows, copy %u us, cache %u us, refresh %u us (max %u us); %u animations: %u frames in %u ms\n",
		  where, p->n, p->rows / p->n, us_of(p->cp) / p->n, us_of(p->cl) / p->n, us_of(p->tr) / p->n, us_of(p->mx), p->an, p->af, p->ams);
	p->n = p->rows = p->cp = p->cl = p->tr = p->mx = p->an = p->af = p->ams = 0;
}

#ifdef PANEL_W
static __attribute__((noinline)) void cache_clean(u8 *fb, int y0, int y1)       /* here: the rows onto the panel */
{
	if (y0 < 0)
		y0 = 0;
	if (y1 > SCR_H_)
		y1 = SCR_H_;
	if (y0 < y1 && CR())
		panel_put(fb, CR()->pfb, y0, y1);
}
#else
/* rows y0 .. y1 of fb from the cache to memory, where the display reads them */
static __attribute__((noinline)) void cache_clean(u8 *fb, int y0, int y1)
{
	u64 a, e;
	if (y0 < 0)
		y0 = 0;
	if (y1 > SCR_H_)
		y1 = SCR_H_;
	for (a = (u64)(fb + (u64)ROWB * y0) & ~63UL, e = (u64)(fb + (u64)ROWB * y1); a < e; a += 64)
		__asm__ volatile("dc cvac, %0" ::"r"(a) : "memory");
	__asm__ volatile("dsb sy" ::: "memory");
}
#endif

static __attribute__((noinline)) void show_rows(u8 *fb, int y0, int y1, struct perf *p, u64 cp, const char *where)
{
	u64 t0 = tk(), t1, a;
	if (y0 < 0)
		y0 = 0;
	if (y1 > SCR_H_)
		y1 = SCR_H_;
	if (!(disp_flags & 1) || !p || !p->seen) {
		if (p)
			p->seen = 1;
		raw_flush();
		return;
	}
	if (y1 <= y0)
		return;                         /* nothing changed */
	cache_clean(fb, y0, y1);
	t1 = tk();
	disp_trigger(1);
	a = tk() - t1;
	p->n++;
	p->rows += (u32)(y1 - y0);
	p->cp += (u32)cp;
	p->cl += (u32)(t1 - t0);
	p->tr += (u32)a;
	if (a > p->mx)
		p->mx = (u32)a;
	if (p->n >= 64)
		perf_say(p, where);
}

/* rows of bb that differ from fb are copied there; *lo .. *hi (end not included) = the changed ones */
static __attribute__((noinline)) void rows_diff(u8 *fb, const u8 *bb, int *lo, int *hi)
{
	int y, i;
	*lo = SCR_H_;
	*hi = 0;
	for (y = 0; y < SCR_H_; y++) {
		const u64 *a = (const u64 *)(fb + (u64)ROWB * y), *b = (const u64 *)(bb + (u64)ROWB * y);
		for (i = 0; i < ROWB / 8 && a[i] == b[i]; i++)
			;
		if (i == ROWB / 8)
			continue;
		cp32(fb + (u64)ROWB * y, bb + (u64)ROWB * y, ROWB);
		if (y < *lo)
			*lo = y;
		*hi = y + 1;
	}
}

static void perf_anim(struct perf *p, u32 frames, u32 t0)
{
	if (!p)
		return;
	p->an++;
	p->af += frames;
	p->ams += cur_ms() - t0;
}

static __attribute__((noinline)) void dim(u8 *p, u32 f)                           /* the whole screen times f / 256 */
{
	u64 *q = (u64 *)p, *e = q + (u64)W * SCR_H_ / 2, m = 0x00ff00ff00ff00ffUL;
	for (; q < e; q++)
		*q = (((*q & m) * f >> 8) & m) | ((((*q >> 8) & m) * f) & ~m) | 0xff000000ff000000UL;
}

/* the m_* drawing functions draw into p */
static void draw_to(struct tui *u, u8 *p) { *(u8 **)u->st = p; }

static void anim_begin(u8 *st)
{
	struct tui *u = TU();
	u8 *raw;
	if (!u || u->bb || *(int *)(st + 8) != W || *(int *)(st + 12) != SCR_H_ || *(int *)(st + 16) != 4)
		return;
	raw = malloc((u64)ROWB * (SCR_H_ + STRIP_H) + 64);
	if (!raw)
		return;
	u->raw = raw;
	u->st = st;
	u->fb = *(u8 **)st;
	u->bb = (u8 *)(((u64)raw + 63) & ~63UL);
	u->strip = u->bb + (u64)ROWB * SCR_H_;
	cp32(u->bb, u->fb, (u64)ROWB * SCR_H_);
	draw_to(u, u->bb);
	u->nd = u->nav = u->fresh = 0;
}

/* is a key down? lk logs every detect_key() call, so a loop asks once per frame only */
static int any_key(struct tui *u)
{
	u32 now = cur_ms();
	if (now - u->keyt < 16)
		return 0;
	u->keyt = now;
	return detect_key(0) || detect_key(1) || detect_key(2);
}

/* 1 = a key or the finger wants attention: end the animation. What happened stays for key_poll() */
static int tp_look(struct tui *u);
static int anim_stop(struct tui *u)
{
	int r;
	wdt_kick();
	if (any_key(u))
		return 1;
	if (!u->on || u->pend)
		return u->pend;
	r = tp_look(u);
	if (r == 0)
		u->pend = 1;
	else if (r == 1 && !u->rep)
		u->pend = 2;
	return u->pend;
}

/* the next frame: waits for it, returns how far the movement is (0..1024, slowing down), 1024 = the end */
static int frame(struct tui *u, u32 t0, u32 dur, u32 *last)
{
	int t;
	for (;;) {
		u32 now = cur_ms();
		if (now - t0 >= dur || anim_stop(u))
			return 1024;
		if (now - *last >= 16) {
			*last = now;
			t = 1024 - (int)((now - t0) * 1024 / dur);
			return 1024 - (int)((u64)t * t * t >> 20);
		}
		udelay(1000);
	}
}

static void slide(struct tui *u, int dir)               /* 1: the new screen comes from the right, -1: from the left */
{
	u32 t0 = cur_ms(), last = t0 - 16, nf = 0;
	int x = 0, e, y;
	cp32(u->fb, u->bb, (u64)ROWB * BODY_A);
	cp32(u->fb + (u64)ROWB * BODY_E, u->bb + (u64)ROWB * BODY_E, (u64)ROWB * (SCR_H_ - BODY_E));
	cache_clean(u->fb, 0, BODY_A);                  /* shown with the first frame (or the flush after it) */
	cache_clean(u->fb, BODY_E, SCR_H_);
	while ((e = frame(u, t0, 150, &last)) < 1024) {
		int nx = (W * e >> 10) & ~7, d = (nx - x) * 4, w = nx * 4;
		for (y = BODY_A; y < BODY_E && d; y++) {
			u8 *f = u->fb + (u64)ROWB * y, *n = u->bb + (u64)ROWB * y;
			if (dir > 0) {
				cp32(f, f + d, ROWB - d);
				cp32(f + ROWB - w, n, w);
			} else {
				cp32r(f + d, f, ROWB - d);
				cp32(f, n + ROWB - w, w);
			}
		}
		x = nx;
		show_rows(u->fb, BODY_A, BODY_E, &u->pf, 0, "menu");
		nf++;
	}
	perf_anim(&u->pf, nf, t0);
}

static void grow(struct tui *u)                         /* the pop-up opens from its middle, the rest gets darker */
{
	u32 t0 = cur_ms(), last = t0 - 16, nf = 0;
	int e, y;
	while ((e = frame(u, t0, 120, &last)) < 1024) {
		int h = u->ph * e >> 10, w = ((u->pw * (614 + (410 * e >> 10)) >> 10) + 7) & ~7, x = (u->px + (u->pw - w) / 2) & ~7;
		dim(u->fb, 232);
		for (y = u->py + (u->ph - h) / 2; h > 0; h--, y++)
			cp32(u->fb + (u64)ROWB * y + x * 4, u->bb + (u64)ROWB * y + x * 4, w * 4);
		show_rows(u->fb, 0, SCR_H_, &u->pf, 0, "menu");
		nf++;
	}
	perf_anim(&u->pf, nf, t0);
}

/* the bar moves from the row at ly to the row at y (both h high): rows without the bar come from the new picture, the
 * target row from the old one */
static void glide(struct tui *u, int ly, int y, int h, u32 bar)
{
	u32 t0 = cur_ms(), last = t0 - 16, *pal = (u32 *)(u->st + 64), bg = pal[C_BG], fr = pal[C_FRAME], wh = pal[C_WHITE], ic = pal[C_SOON], wa = pal[C_WARN];
	int a = ly < y ? ly : y, z = (ly < y ? y : ly) + h, e, i, k;
	u32 nf = 0;
	cp32(u->strip, u->fb + (u64)ROWB * y, (u64)ROWB * h);
	while ((e = frame(u, t0, 120, &last)) < 1024) {
		int p = ly + ((y - ly) * e) / 1024;
		for (i = a; i < z; i++) {
			u8 *s = i >= y && i < y + h ? u->strip + (u64)ROWB * (i - y) : u->bb + (u64)ROWB * i;
			if (i >= p && i < p + h) {              /* the row is made ready behind the saved one, then shown in one go */
				u32 *d = (u32 *)(u->strip + (u64)ROWB * h);
				cp32(d, s, ROWB);
				for (k = 60; k < W - 60; k++)           /* file icons keep their colour */
					d[k] = d[k] == bg || d[k] == fr ? bar : k < 136 && (d[k] == ic || d[k] == wa) ? d[k] : wh;
				s = (u8 *)d;
			}
			cp32(u->fb + (u64)ROWB * i, s, ROWB);
		}
		show_rows(u->fb, a, z, &u->pf, 0, "menu");
		nf++;
	}
	perf_anim(&u->pf, nf, t0);
}

static void fade(struct tui *u)                         /* Android or recovery starts */
{
	u32 t0 = cur_ms(), last = t0;
	while (frame(u, t0, 300, &last) < 1024) {
		dim(u->fb, 205);
		show_rows(u->fb, 0, SCR_H_, &u->pf, 0, "menu");
	}
	dim(u->fb, 0);
	show_rows(u->fb, 0, SCR_H_, &u->pf, 0, "menu");
}

static void anim_end(int dark)                          /* drawing goes to the display again */
{
	struct tui *u = TU();
	if (!u || !u->bb)
		return;
	cp32(u->fb, u->bb, (u64)ROWB * SCR_H_);
	show_rows(u->fb, 0, SCR_H_, &u->pf, 0, "menu");
	if (dark) {
		udelay(250000);
		fade(u);
	}
	draw_to(u, u->fb);
	u->bb = 0;
	free(u->raw);
	perf_say(&u->pf, "menu");
}

/* ---------- which screen this is: deeper = slide in, one of the earlier ones = slide back ---------- */
static void nav_to(const char *crumb)
{
	struct tui *u = TU();
	u32 h = 0x811c9dc5;
	int i, pop = 0;
	if (!u)
		return;
	for (; crumb && *crumb; crumb++)
		h = (h ^ (u8)*crumb) * 0x01000193;
	while (u->nd && u->ns[u->nd - 1] == N_POP)
		u->nd--, pop = 1;
	u->fresh |= pop;
	for (i = u->nd - 1; i >= 0 && u->ns[i] != h; i--)
		;
	if (i == u->nd - 1 && i >= 0)
		return;                         /* the same screen again */
	u->fresh = 1;
	if (i >= 0) {
		u->nd = i + 1;
		u->nav = -1;
		return;
	}
	if (u->nd == NS_MAX)
		memcpy(u->ns, u->ns + 1, (NS_MAX - 1) * 4), u->nd--;
	u->nav = u->nd ? 1 : 0;
	u->ns[u->nd++] = h;
}
static void nav_set(int dir)                    /* the same kind of screen, other content (folders) */
{
	struct tui *u = TU();
	if (u)
		u->nav = dir, u->fresh = 1;
}
static void nav_pop(int x, int y, int w, int h)         /* a pop-up is drawn next; the screen under it gets dark */
{
	struct tui *u = TU();
	if (!u)
		return;
	u->fresh = 1;
	if (u->nd < NS_MAX && !(u->nd && u->ns[u->nd - 1] == N_POP))
		u->ns[u->nd++] = N_POP;
	if (!u->bb)
		return;
	dim(u->bb, 115);
	u->nav = 2;
	u->px = x;
	u->py = y;
	u->pw = w;
	u->ph = h;
}
