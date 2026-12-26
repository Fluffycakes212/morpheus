/* The five moving pictures above the main menu (2.2). Original drawings,
 * made by code on a grid of 135 x 120 squares, 8 s loops. Whole numbers only. Included by theme.c; test/test_pics.py draws them on the PC.
 * Angles: 65536 = a full turn. Positions "in 16ths" have 4 bits behind the point. */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wshift-op-parentheses"
#define GW 135
#define GH 120
#define PIC_MS 8000
#define C3(r, g, b) (0xff000000u | (u32)(r) << 16 | (u32)(g) << 8 | (u32)(b))

/* (sin(i * 127.1 + 3.7) * 43758.5453) mod 1, as in the preview, times 256 */
static const u8 pic_r[112] = { 36, 137, 203, 159, 127, 3, 3, 86, 5, 157, 85, 206, 253, 197, 163, 56, 34, 134, 191, 232, 250, 9, 152, 117, 82, 210, 167, 224, 3, 79, 133, 225, 244, 33, 200, 46, 111, 15, 179, 102, 150, 211, 109, 38, 123, 27, 214, 3, 218, 87, 1, 110, 228, 196, 116, 84, 90, 225, 166, 69, 197, 234, 192, 188, 175, 228, 60, 51, 61, 97, 193, 64, 8, 200, 84, 42, 226, 147, 201, 39, 152, 66, 41, 80, 4, 172, 183, 26, 193, 106, 211, 6, 218, 170, 193, 196, 99, 161, 134, 17, 240, 126, 4, 153, 53, 224, 252, 182, 223, 74, 190, 46 };
#define RN_(i, n) ((int)(pic_r[(i) % 112] * (n) >> 8))

static int sn(int a)                            /* sine, -1024..1024 */
{
	int x = a & 0x7fff, q = x * (0x8000 - x) >> 15, v = 16384 * q / (163840 - 4 * q);
	return a & 0x8000 ? -v : v;
}
static int cs(int a) { return sn(a + 0x4000); }
static int cyc_(int t, int n, int ph) { return sn(t * n + ph); }        /* t: where the loop is, 0..65535; n whole turns in one loop */
static u32 mixc(u32 a, u32 b, int q)            /* q 0..1024 */
{
	u32 o = 0xff000000u;
	int s;
	for (s = 0; s < 24; s += 8) {
		int u = a >> s & 255, v = b >> s & 255;
		o |= (u32)(u + (v - u) * q / 1024) << s;
	}
	return o;
}

static void p1(u32 *p, int x, int y, u32 c) { if (x >= 0 && x < GW && y >= 0 && y < GH) p[y * GW + x] = c; }
static void pr(u32 *p, int x0, int y0, int x1, int y1, u32 c)           /* filled, both corners included */
{
	int x, y;
	for (y = y0 < 0 ? 0 : y0; y <= y1 && y < GH; y++)
		for (x = x0 < 0 ? 0 : x0; x <= x1 && x < GW; x++)
			p[y * GW + x] = c;
}
/* a filled ellipse, all in 16ths; half: 0 all, 1 only the side away from (sx, sy) */
static void pe(u32 *p, int cx, int cy, int rx, int ry, u32 c, int half, int sx, int sy)
{
	int x, y;
	long a = rx + 5, b = ry + 5;
	for (y = (cy - ry >> 4) - 1; y <= (cy + ry >> 4) + 1; y++)
		for (x = (cx - rx >> 4) - 1; x <= (cx + rx >> 4) + 1; x++) {
			long dx = x * 16 - cx, dy = y * 16 - cy;
			if (dx * dx * b * b + dy * dy * a * a <= a * a * b * b && (!half || dx * sx + dy * sy < 0))
				p1(p, x, y, c);
		}
}
static void pd(u32 *p, int x, int y, int r, u32 c) { pe(p, x * 16, y * 16, r * 16, r * 16, c, 0, 0, 0); }
static void po(u32 *p, int cx, int cy, int rx, int ry, u32 c, int from, int to)         /* outline of an ellipse, 16ths; from..to: 256ths of a turn */
{
	int i, n = 2;
	for (i = from * n; i <= to * n; i++)
		p1(p, (cx + rx * cs(i * 256 / n) / 1024 + 8) >> 4, (cy + ry * sn(i * 256 / n) / 1024 + 8) >> 4, c);
}
static void pl(u32 *p, int x0, int y0, int x1, int y1, int w, u32 c)     /* a line, 16ths, w squares wide */
{
	int dx = x1 - x0, dy = y1 - y0, n = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : dy < 0 ? -dy : dy, i, x, y;
	n = n / 8 + 1;
	for (i = 0; i <= n; i++) {
		x = (x0 + dx * i / n + 8 >> 4) - (w - 1) / 2;
		y = (y0 + dy * i / n + 8 >> 4) - (w - 1) / 2;
		pr(p, x, y, x + w - 1, y + w - 1, c);
	}
}
static void pp(u32 *p, const short *q, int n, u32 c)                    /* a filled shape: n corners x, y in 16ths */
{
	int y, i, k, m, lo = 0x7fff, hi = -0x7fff, xs[8], t, x;
	for (i = 0; i < n; i++)
		lo = q[2 * i + 1] < lo ? q[2 * i + 1] : lo, hi = q[2 * i + 1] > hi ? q[2 * i + 1] : hi;
	for (y = lo + 15 >> 4; y <= hi >> 4; y++) {
		for (i = m = 0; i < n && m < 8; i++) {
			int ax = q[2 * i], ay = q[2 * i + 1], bx = q[2 * ((i + 1) % n)], by = q[2 * ((i + 1) % n) + 1], v = y * 16;
			if (v == hi)
				v--;
			if ((ay <= v) != (by <= v))
				xs[m++] = ax + (bx - ax) * (v - ay) / (by - ay);
		}
		for (i = 1; i < m; i++)
			for (k = i; k && xs[k] < xs[k - 1]; k--)
				t = xs[k], xs[k] = xs[k - 1], xs[k - 1] = t;
		for (i = 0; i + 1 < m; i += 2)
			for (x = xs[i] + 8 >> 4; x <= xs[i + 1] + 8 >> 4; x++)
				p1(p, x, y, c);
	}
}
#define T3(p, c, a, b, d, e, f, g) do { short q_[6] = { (short)(a), (short)(b), (short)(d), (short)(e), (short)(f), (short)(g) }; pp(p, q_, 3, c); } while (0)

static void stars_(u32 *p, int t, int n, int ymax)
{
	int i;
	for (i = 0; i < n; i++)
		p1(p, RN_(i, GW), RN_(i + 20, ymax), mixc(C3(0, 0, 0), C3(210, 225, 220), 563 + 461 * cyc_(t, 2 + i % 3, pic_r[(i + 50) % 112] * 256) / 1024));
}

static void pic_moon(u32 *p, int t)
{
	int x, y, q;
	pr(p, 0, 0, GW, GH, C3(4, 8, 22));
	stars_(p, t, 34, 60);
	pd(p, 92, 32, 13, C3(250, 236, 180));
	pd(p, 88, 28, 2, C3(222, 204, 146));
	pd(p, 96, 36, 3, C3(222, 204, 146));
	pd(p, 94, 25, 1, C3(222, 204, 146));
	for (y = 68; y < GH; y++) {
		int m = 92 * 16 - 32 * sn(y * 9387 + t * 4) / 1024, w = 64 + (y - 68) * 41 / 16;
		for (x = 0; x < GW; x++) {
			int r = sn((x * (9387 - y * 42) + y * 21904 + t * 3)) + sn(x * 2399 - y * 13560 - t * 2) * 614 / 1024, d = x * 16 - m;
			p[y * GW + x] = r > 102 && d < w && d > -w ? C3(214, 198, 140) : r > 1331 ? C3(40, 88, 130) : r > 768 ? C3(14, 44, 82) : C3(6, 22, 48);
		}
	}
	x = 38 * 16;
	y = (84 + (13 * cyc_(t, 2, 0) / 8 + 512 >> 10)) * 16;
	q = (cyc_(t, 2, 13107) * 6 / 5 + 512 >> 10) * 16;
	{
		short h[8] = { (short)(x - 208), (short)y, (short)(x + 208), (short)y, (short)(x + 128), (short)(y + 96), (short)(x - 144), (short)(y + 96) };
		pp(p, h, 4, C3(120, 66, 44));
	}
	pl(p, x, y, x + q, y - 384, 1, C3(170, 130, 90));
	T3(p, C3(226, 230, 224), x + 32, y - 32, x + 32 + q, y - 368, x + 208, y - 48);
	T3(p, C3(0, 190, 70), x - 32, y - 32, x - 16 + q, y - 304, x - 160, y - 48);
}

static void peak(u32 *p, int x, int y, int w, u32 c)
{
	short s[12] = { (short)(x - 6), (short)(y + 8), (short)x, (short)y, (short)(x + 6), (short)(y + 8), (short)(x + 2), (short)(y + 6), (short)(x - 1), (short)(y + 10), (short)(x - 3), (short)(y + 6) };
	int i;
	T3(p, c, (x - w) * 16, GH * 16, x * 16, y * 16, (x + w) * 16, GH * 16);
	for (i = 0; i < 12; i++)
		s[i] *= 16;
	pp(p, s, 6, C3(190, 210, 220));
}
static void pic_lights(u32 *p, int t)
{
	static const u8 col[2][6] = { { 30, 230, 120, 110, 60, 200 }, { 20, 180, 170, 190, 60, 150 } };
	int k, x, y, i, j;
	pr(p, 0, 0, GW, GH, C3(3, 6, 16));
	stars_(p, t, 40, 80);
	for (k = 0; k < 2; k++)
		for (x = 0; x < GW; x++) {
			int f = k ? 834 : 521, ph = k * 10430;
			int low = (k ? 52 : 66) * 1024 + 9 * sn(x * f + t + 2 * ph) + 5 * sn(x * f * 27 / 10 - 2 * t + ph), den = 34 * 1024 + 10 * sn(x * 1147 - t + ph);
			int ray = 666 + 358 * sn(x * 9387 + 61 * sn(x * 730 + t)) / 1024;
			for (y = 0; y < 82; y++) {
				int v = (int)((long)(low - y * 1024) * 1024 / den), s, w;
				if (v <= 0 || v >= 1024)
					continue;
				w = 1024 - v;
				s = w * (512 + w / 2) / 1024 * (v * 9 < 1024 ? v * 9 : 1024) / 1024 * ray / 1024 * 870 / 1024;
				s = (s * 6 + 512) / 1024;       /* six steps of brightness */
				if (s) {
					u32 *q = &p[y * GW + x], o = 0xff000000u;
					for (i = 0; i < 3; i++) {
						int c = (int)(*q >> (16 - 8 * i) & 255) + s * (col[k][i] * w + col[k][i + 3] * v) / 6144;
						o |= (u32)(c > 255 ? 255 : c) << (16 - 8 * i);
					}
					*q = o;
				}
			}
		}
	peak(p, 30, 66, 38, C3(20, 30, 48));
	peak(p, 104, 60, 44, C3(20, 30, 48));
	peak(p, 66, 76, 40, C3(13, 20, 34));
	pr(p, 0, 112, GW, GH, C3(8, 12, 20));
	for (i = 0; i < 13; i++) {
		int h = 9 + RN_(i + 9, 8);
		x = 4 + i * 11 + RN_(i, 5);
		for (j = 0; j < 3; j++)
			T3(p, C3(4, 20, 18), (x - 4 + j) * 16, (113 - j * 4) * 16, (x + 4 - j) * 16, (113 - j * 4) * 16, x * 16, (113 - h - j * 2) * 16);
	}
}

static void pic_cat(u32 *p, int t)
{
	const u32 K = C3(24, 26, 34), K2 = C3(44, 48, 60), L = C3(190, 200, 190);
	int b = (12 * (512 + cyc_(t, 2, 0) / 2) / 10 + 512 >> 10) * 16, w = 80 * cyc_(t, 2, 19661) / 1024, e = t > 42598 && t < 45056 ? 32 : 0, i, r, x;
	pr(p, 0, 0, GW, GH, C3(8, 10, 30));
	stars_(p, t, 30, 90);
	pd(p, 68, 52, 38, C3(236, 222, 160));
	pd(p, 50, 38, 5, C3(216, 198, 136));
	pd(p, 84, 34, 3, C3(216, 198, 136));
	pd(p, 90, 58, 4, C3(216, 198, 136));
	{
		static const short roof[10] = { 0, 104 * 16, 0, 120 * 16, 135 * 16, 120 * 16, 135 * 16, 104 * 16, 68 * 16, 88 * 16 };
		pp(p, roof, 5, C3(70, 34, 40));
	}
	for (r = 0; r < 4; r++)
		for (x = -4 + r % 2 * 5; x < GW; x += 10) {
			int a = 67 - x, c = 61 - x;
			a = 67 - (a < 0 ? -a : a);
			c = 67 - (c < 0 ? -c : c);
			pl(p, x * 16, (104 + r * 6 - a * 24 / 100) * 16, (x + 6) * 16, (104 + r * 6 - c * 24 / 100) * 16, 1, C3(104, 52, 54));
		}
	pl(p, 88 * 16, 88 * 16, 97 * 16, 90 * 16, 4, K);
	pl(p, 97 * 16, 90 * 16, 102 * 16, 98 * 16 + w * 2 / 5, 4, K);
	pl(p, 102 * 16, 98 * 16 + w * 2 / 5, 100 * 16 + w, 106 * 16, 4, K);
	pe(p, 68 * 16, 82 * 16 - b / 2, 24 * 16, 12 * 16 + b / 2, K, 0, 0, 0);
	pe(p, 74 * 16, 82 * 16 - b / 2, 14 * 16, 8 * 16 + b / 2, K2, 0, 0, 0);
	pe(p, 76 * 16, 85 * 16 - b / 2, 14 * 16, 8 * 16 + b / 2, K, 0, 0, 0);
	pe(p, 46 * 16, 83 * 16 + 8, 12 * 16, 9 * 16 + 8, K, 0, 0, 0);
	T3(p, K, 36 * 16, 79 * 16, 37 * 16, 68 * 16 + e, 45 * 16, 75 * 16);
	T3(p, K, 47 * 16, 75 * 16, 55 * 16, 68 * 16, 57 * 16, 79 * 16);
	T3(p, C3(150, 90, 100), 39 * 16, 76 * 16, 39 * 16, 71 * 16 + e, 43 * 16, 75 * 16);
	po(p, 41 * 16, 82 * 16 + 8, 48, 40, L, 7, 121);
	po(p, 51 * 16, 82 * 16 + 8, 48, 40, L, 7, 121);
	pr(p, 45, 87, 46, 87, C3(220, 130, 140));
	pe(p, 48 * 16, 92 * 16 + 8, 8 * 16, 40, K2, 0, 0, 0);
	for (i = 0; i < 3; i++) {                       /* z z z */
		int q = ((t * 2 + i * 21845) & 0xffff) >> 6, s = (2 + q * 4 / 1024) * 16, y = 68 * 16 - 40 * q / 64, a = (1024 - q) * 2, c = q * 6;
		u32 k = mixc(C3(8, 10, 30), C3(0, 235, 75), (a < 1024 ? a : 1024) * (c < 1024 ? c : 1024) / 1024);
		x = 30 * 16 - 14 * q / 64 + 48 * sn(q * 73) / 1024;
		pl(p, x, y, x + s, y, 1, k);
		pl(p, x + s, y, x, y + s, 1, k);
		pl(p, x, y + s, x + s, y + s, 1, k);
	}
}

static void pic_jeep(u32 *p, int t)
{
	static const u32 sky[5] = { C3(58, 32, 78), C3(96, 46, 88), C3(150, 66, 84), C3(206, 100, 78), C3(240, 146, 84) },
		face[4] = { C3(226, 180, 130), C3(196, 146, 100), C3(236, 196, 150), C3(180, 130, 90) }, lamp[3] = { C3(255, 90, 90), C3(90, 255, 140), C3(255, 230, 90) };
	const u32 R = C3(214, 40, 48), S = C3(206, 212, 220);
	int i, k, a, b, x, y, ms = t >> 3;              /* ms: 8192 = the loop */
	pr(p, 0, 0, GW, GH, C3(38, 24, 62));
	for (i = 0; i < 5; i++)
		pr(p, 0, 24 + i * 12, GW, GH, sky[i]);
	pd(p, 98, 74, 14, C3(255, 214, 120));
	for (i = 0; i < 9; i++) {                       /* houses, one round per loop */
		int h = 14 + RN_(i, 22);
		x = (i * 18 * 16 - (t * 162 >> 12) + 162 * 16) % (162 * 16) / 16 - 18;
		pr(p, x, 88 - h, x + 15, 90, C3(66, 36, 70));
		for (a = 0; a < 3; a++)
			for (b = 0; b < h / 6; b++)
				if (pic_r[(i * 9 + a + b * 4) % 112] > 102)
					p1(p, x + 3 + a * 4, 92 - h + b * 5, C3(240, 180, 100));
	}
	pr(p, 0, 88, GW, 91, C3(40, 60, 44));
	pr(p, 0, 92, GW, GH, C3(34, 34, 42));
	for (i = 0; i < 6; i++) {
		x = ((i * 30 * 16 - (int)((long)t * 480 >> 12)) % 2880 + 2880) % 2880 / 16 - 30;
		pr(p, x, 111, x + 15, 112, C3(220, 200, 90));
	}
	for (i = 0; i < 2; i++) {                       /* palms */
		x = ((i * 1600 - (int)((long)t * 400 >> 12)) % 3200 + 3200) % 3200 - 480;
		pl(p, x, 92 * 16, x + 32, 72 * 16, 2, C3(96, 60, 44));
		pl(p, x + 32, 72 * 16, x + 16, 54 * 16, 2, C3(96, 60, 44));
		for (a = 0; a < 6; a++) {
			int u = a * 10923 + 1565 * cyc_(t, 4, a * 6554) / 1024, c = cs(u), s = sn(u);
			pl(p, x + 16, 54 * 16, x + 16 + 128 * c / 1024, 50 * 16 + 48 * s / 1024, 2, C3(24, 110, 60));
			pl(p, x + 16 + 128 * c / 1024, 50 * 16 + 48 * s / 1024, x + 16 + 224 * c / 1024, 56 * 16 + 80 * s / 1024, 2, C3(24, 110, 60));
		}
	}
	x = 28;
	y = 74 + (4 * cyc_(t, 24, 0) / 5 + 512 >> 10);
	pr(p, x, y, x + 58, y + 27, R);
	pr(p, x - 2, y - 4, x + 62, y, S);
	{
		short h[8] = { (short)((x + 58) * 16), (short)((y + 11) * 16), (short)((x + 78) * 16), (short)((y + 13) * 16), (short)((x + 80) * 16), (short)((y + 27) * 16), (short)((x + 58) * 16), (short)((y + 27) * 16) },
		      g[8] = { (short)((x + 58) * 16), (short)(y * 16), (short)((x + 62) * 16), (short)(y * 16), (short)((x + 67) * 16), (short)((y + 11) * 16), (short)((x + 58) * 16), (short)((y + 11) * 16) };
		pp(p, h, 4, R);
		pp(p, g, 4, C3(130, 190, 210));
	}
	for (k = 0; k < 4; k++) {
		pr(p, x + 4 + k * 13, y + 3, x + 13 + k * 13, y + 11, C3(40, 30, 50));
		pd(p, x + 9 + k * 13, y + 9 - (ms * 32 / 8192 + k) % 2, 2, face[k]);
	}
	pr(p, x, y + 14, x + 79, y + 16, C3(250, 210, 60));
	pr(p, x, y + 18, x + 79, y + 19, C3(40, 90, 200));
	pr(p, x + 77, y + 20, x + 82, y + 26, S);
	pr(p, x + 79, y + 17, x + 81, y + 19, C3(255, 246, 190));
	pr(p, x - 3, y + 24, x, y + 27, S);
	for (k = 0; k < 6; k++)
		p1(p, x + 2 + k * 11, y - 5, lamp[(k + ms * 24 / 8192) % 3]);
	for (i = 0; i < 2; i++) {
		a = x + 13 + i * 52;
		pd(p, a, 103, 8, C3(18, 18, 22));
		pd(p, a, 103, 4, S);
		b = t * 16;
		pl(p, a * 16 - 48 * cs(b) / 1024, 103 * 16 - 48 * sn(b) / 1024, a * 16 + 48 * cs(b) / 1024, 103 * 16 + 48 * sn(b) / 1024, 1, C3(80, 84, 92));
	}
	for (i = 0; i < 3; i++) {                       /* smoke */
		int q = ((t * 8 + i * 21845) & 0xffff) >> 6;
		pe(p, (x - 5) * 16 - q / 4, 1600 - 96 * q / 1024, 16 + q / 32, 16 + q / 32, mixc(C3(110, 90, 96), C3(34, 34, 42), q), 0, 0, 0);
	}
}

static void pic_planets(u32 *p, int t)
{
	static const struct { u8 r, n, s; u32 c; u16 ph; } o[4] = { { 20, 4, 2, C3(170, 160, 150), 6554 }, { 31, 2, 3, C3(70, 150, 230), 36045 },
		{ 42, 1, 4, C3(220, 100, 60), 19661 }, { 54, 1, 5, C3(226, 190, 120), 52429 } };
	const int cx = 67 * 16, cy = 60 * 16;
	int i, k, z[5], at[5] = { 0, 1, 2, 3, 4 };
	pr(p, 0, 0, GW, GH, C3(3, 4, 12));
	stars_(p, t, 60, GH);
	for (i = 0; i < 4; i++)
		po(p, cx, cy, o[i].r * 16, o[i].r * 576 / 100, C3(0, 60, 26), 0, 256);
	for (i = 0; i < 4; i++)
		z[i] = sn(t * o[i].n + o[i].ph);
	z[4] = 0;                                       /* the sun; far ones are drawn first */
	for (i = 1; i < 5; i++)
		for (k = i; k && z[at[k]] < z[at[k - 1]]; k--) {
			int w = at[k];
			at[k] = at[k - 1];
			at[k - 1] = w;
		}
	for (k = 0; k < 5; k++) {
		int x, y, s;
		i = at[k];
		if (i == 4) {
			s = 13 * 16 + 8 + cyc_(t, 4, 0) / 128;
			pe(p, cx, cy, s, s, C3(110, 60, 10), 0, 0, 0);
			pd(p, 67, 60, 11, C3(250, 180, 50));
			pd(p, 65, 58, 7, C3(255, 226, 120));
			continue;
		}
		x = cx + o[i].r * cs(t * o[i].n + o[i].ph) / 64;
		y = cy + o[i].r * 36 * z[i] / 6400;
		s = o[i].s * 16 + o[i].s * z[i] * 18 / 6400;
		if (i == 3)
			po(p, x, y, s * 2, s * 7 / 10, C3(180, 150, 110), 128, 256);
		pe(p, x, y, s, s, o[i].c, 0, 0, 0);
		pe(p, x, y, s, s, mixc(C3(0, 0, 0), o[i].c, 461), 1, cx - x, cy - y);
		if (i == 3)
			po(p, x, y, s * 2, s * 7 / 10, C3(210, 180, 130), 0, 128);
		if (i == 1)
			p1(p, (x + 96 * cs(t * 8) / 1024 + 8) >> 4, (y + 48 * sn(t * 8) / 1024 + 8) >> 4, C3(210, 210, 210));
	}
}

static void pic_draw(u32 *p, int n, u32 ms)      /* picture 1..5 as it is at ms */
{
	int t = (int)(ms % PIC_MS * 8192 / 1000);
	if (n == 1)
		pic_moon(p, t);
	else if (n == 2)
		pic_lights(p, t);
	else if (n == 3)
		pic_cat(p, t);
	else if (n == 4)
		pic_jeep(p, t);
	else
		pic_planets(p, t);
}
#pragma clang diagnostic pop
