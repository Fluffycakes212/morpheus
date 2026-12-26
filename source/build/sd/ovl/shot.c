/* Screenshot: POWER + VOL up together. The picture is the drawn screen without the message
 * about it; MORPHEUS/SHOTS/SHOT0001.PNG. Keys act when they are let go, so wait_release() sees both of them down. Included by dev.c. */
#define SHOT_ROW (W * 3 + 1)
struct bitw { u8 *p, *e; u64 v; u32 n; };
static inline void bw(struct bitw *b, u32 v, u32 n)            /* n bits, lowest first */
{
	b->v |= (u64)v << b->n;
	b->n += n;
	while (b->n >= 8) {
		if (b->p < b->e)
			*b->p++ = (u8)b->v;
		b->v >>= 8;
		b->n -= 8;
	}
}
static u32 brev(u32 v, u32 n) { u32 r = 0; while (n--) { r = r << 1 | (v & 1); v >>= 1; } return r; }
static void be32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }

/* fb: W x SCR_H_ pixels B G R x. The file in memory (free it), 0 = no memory */
static u8 *png_make(const u8 *fb, u32 *len)
{
	u32 max = (u32)W * SCR_H_ * 7 / 2 + 4096, a = 1, b = 0, i, y, k, lit[288], ll = 0;
	u8 *o = malloc(max), *rows = malloc(2 * SHOT_ROW + 16), *cur = rows, *prev = rows + SHOT_ROW, *t;
	struct bitw w;
	if (!o || !rows) {
		free(o);
		free(rows);
		return 0;
	}
	for (i = 0; i < 288; i++)                       /* the fixed code of deflate, bits turned round; length in the upper half */
		lit[i] = i < 144 ? brev(0x30 + i, 8) | 8u << 16 : i < 256 ? brev(0x190 + i - 144, 9) | 9u << 16 : i < 280 ? brev(i - 256, 7) | 7u << 16 : brev(0xc0 + i - 280, 8) | 8u << 16;
	memcpy(o, "\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16);
	be32(o + 16, W);
	be32(o + 20, SCR_H_);
	memcpy(o + 24, "\x08\x02\0\0", 4);
	o[28] = 0;
	be32(o + 29, crc32(o + 12, 17));
	memcpy(o + 37, "IDAT\x78\x01", 6);
	w = (struct bitw){ o + 43, o + max - 64, 0, 0 };
	bw(&w, 3, 3);                                   /* last block, fixed code */
	memset(prev, 0, SHOT_ROW);
	for (y = 0; y < SCR_H_; y++) {
		const u8 *p = fb + (u64)ROWB * y;
		cur[0] = 0;
		for (i = 0; i < W; i++) {
			cur[3 * i + 1] = p[4 * i + 2];
			cur[3 * i + 2] = p[4 * i + 1];
			cur[3 * i + 3] = p[4 * i];
		}
		for (i = 0; i < SHOT_ROW; i++) {
			a += cur[i];
			b += a;
			if ((i & 2047) == 2047)
				a %= 65521, b %= 65521;
		}
		a %= 65521;
		b %= 65521;
		for (i = 0; i < SHOT_ROW; ) {
			u32 lim = SHOT_ROW - i < 258 ? SHOT_ROW - i : 258, n1 = 0, n2 = 0, c, x, base;
			if (y)
				while (n1 < lim && cur[i + n1] == prev[i + n1])
					n1++;
			if (i > 3 && n1 < lim)
				while (n2 < lim && cur[i + n2] == cur[i + n2 - 3])
					n2++;
			k = n1 >= n2 ? n1 : n2;
			if (k < 4) {
				bw(&w, lit[cur[i]] & 0xffff, lit[cur[i]] >> 16);
				i++;
				continue;
			}
			if (k == 258)                   /* length code and its extra bits */
				c = 285, x = 0, base = 258;
			else if (k < 11)
				c = 254 + k, x = 0, base = k;
			else {
				for (x = 1; k >= (u32)(3 + (8u << x)); x++)
					;
				base = 3 + (4u << x);
				c = 261 + 4 * x + ((k - base) >> x);
				base += (k - base) >> x << x;
			}
			bw(&w, lit[c] & 0xffff, lit[c] >> 16);
			if (x)
				bw(&w, k - base, x);
			if (n1 >= n2) {                 /* the row above: distance SHOT_ROW (code 23: 3073..4096, 10 more bits) */
				_Static_assert(SHOT_ROW > 3072 && SHOT_ROW <= 4096, "distance code");
				bw(&w, brev(23, 5), 5);
				bw(&w, SHOT_ROW - 3073, 10);
			} else
				bw(&w, brev(2, 5), 5);  /* the pixel before: 3 */
			i += k;
		}
		t = cur;
		cur = prev;
		prev = t;
		if (!(y & 127))
			wdt_kick();
	}
	bw(&w, 0, 7);
	bw(&w, 0, 7);
	free(rows);
	if (w.p >= w.e) {
		free(o);
		return 0;
	}
	be32(w.p, b << 16 | a);
	w.p += 4;
	ll = (u32)(w.p - (o + 41));
	be32(o + 33, ll);
	be32(w.p, crc32(o + 37, ll + 4));
	memcpy(w.p + 4, "\0\0\0\0IEND\xae\x42\x60\x82", 12);
	*len = (u32)(w.p + 16 - o);
	return o;
}

/* what is on the screen, without the message box */
static u8 *shot_png(u32 *len)
{
	struct tui *u = TU();
	return u && u->bb ? png_make(u->bb, len) : 0;
}

/* a card that is on belongs to somebody (Files, a transfer): then its own volume is used, so nothing it remembers of the card gets old */
static const char *shot_save(const u8 *p, u32 n, char *path)
{
	struct cfgram *r = CR();
	struct vol own, *v = vol_now();
	int on = sd_ison();
	clus_t m, dir;
	struct dent d;
	char n83[12], msg[96];
	u32 mb, i = 0;
	u8 *sec = 0;
	const char *e = 0;
	if (!sd_present())
		return "No SD card in the phone";
	if (!v) {
		sec = malloc(4096);
		if (!sec)
			return "Not enough memory";
		v = &own;
		if (!on && sd_start(&mb, msg)) {
			free(sec);
			return "The SD card does not answer";
		}
		if (vol_open(v, sec)) {
			v = 0;
			e = "The card is not FAT32 or exFAT";
		}
	}
	if (!e && (dir_morpheus(v, &m, 1) || (!dir_find(v, m, "SHOTS      ", &d) ? ((dir = d.clus), !(d.attr & 0x10)) : dir_mkdir(v, m, "SHOTS      ", "SHOTS", &dir))))
		e = "Card write failed";
	if (!e) {
		for (i = r && r->shot ? r->shot : 1; i < 10000; i++) {
			(snprintf)(n83, sizeof(n83), "SHOT%04uPNG", i);
			if (dir_find(v, dir, n83, &d))
				break;
		}
		(snprintf)(path, 32, "MORPHEUS/SHOTS/SHOT%04u.PNG", i);
		e = i == 10000 ? "Too many: delete some first" : kl_file(v, dir, n83, path + 15, (const char *)p, n);
		if (e && i < 10000)
			e = !neq(e, "the card is full", 17) ? "The SD card is full" : "Card write failed";
		if (!e && r)
			r->shot = (u16)(i + 1);
	}
	if (v == &own)
		vol_close(v);
	if (sec) {
		if (!on)                        /* it was on: a page behind this one uses it */
			sd_hw_off();
		free(sec);
	}
	return e;
}

__attribute__((noinline)) static void shot_take(void)
{
	struct tui *u = TU();
	u32 n, t0 = cur_ms();
	u8 *p;
	const char *e;
	if (!u || !u->bb)
		return;
	p = shot_png(&n);
	e = p ? shot_save(p, n, u->shotp) : "Not enough memory";
	lk_printf("[Morpheus] screenshot: %s (%u B, %u ms)\n", e ? e : u->shotp, p ? n : 0, cur_ms() - t0);
	free(p);
	if (e)
		u->sayb = e;
	say(u, e ? SAY_NOSHOT : SAY_SHOT);
}

/* called by jobs that write or read for long: no picture then, only the message */
static void shot_busy(void)
{
	struct tui *u = TU();
	if (!u || !u->bb)
		return;
	if (detect_key(0) && detect_key(2)) {
		if (u->say != SAY_NONOW)
			say(u, SAY_NONOW);
		u->sayt = cur_ms();
	} else if (u->say == SAY_NONOW && cur_ms() - u->sayt >= SAY_MS)
		say(u, 0);
}
