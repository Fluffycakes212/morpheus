/* The look of the menu (2.2): texts with Russian and Turkish letters, and the colours of Settings > Theme. Included by ui2.c. ui.h sends every m_text / m_fill of the C screens here. */

/* A text: plain letters are drawn by the asm with lk's own font. A byte from 128 on is letter lt_uni[byte - 128] (build/lang/letters.txt). */
int (m_text)(int x, int y, const char *s, int sc, int c, int sp)
{
	const u8 *p = (const u8 *)s;
	char t[2] = { 0, 0 };
	u32 *pal = (u32 *)(ST() + 64), blue = pal[C_BLUE];
	int i, a, b, ex = x;
	if (c == C_READ)
		pal[c = C_BLUE] = READ_RGB;
	for (; *p && *p < 128; p++)
		;
	if (!*p)
		ex = asm_text(x, y, s, sc, c, sp);
	else
		for (p = (const u8 *)s; *p; p++, x += CW * sc + sp, ex = x) {
			const u8 *g;
			t[0] = (char)*p;
			if (*p < 128 || *p - 128 >= LT_LET) {
				if (*p >= 128)
					t[0] = '?';
				if (t[0] != ' ')
					asm_text(x, y, t, sc, c, sp);
				continue;
			}
			g = lt_glyph[*p - 128];
			for (i = 0; i < 16; i++)
				for (a = 0; a < 8; a = b + 1) {         /* a run of pixels at once */
					for (; a < 8 && !(g[i] << a & 128); a++)
						;
					for (b = a; b < 8 && g[i] << b & 128; b++)
						;
					if (b > a)
						asm_fill(x + a * sc, y + i * sc, (b - a) * sc, sc, c);
				}
		}
	pal[C_BLUE] = blue;
	return ex;
}

/* C_READ: reading and checking are blue in every theme (writing is red); C_BLUE is the selected row's colour, which the theme changes */
void m_fill(int x, int y, int w, int h, int c)
{
	u32 *pal = (u32 *)(ST() + 64), blue = pal[C_BLUE];
	if (c == C_READ)
		pal[c = C_BLUE] = READ_RGB;
	asm_fill(x, y, w, h, c);
	pal[C_BLUE] = blue;
}

/* a text for a file: UTF-8. Returns the bytes, o has room for 2 per letter */
static u32 txt_utf8(char *o, const char *s, u32 n)
{
	u32 i, k = 0;
	for (i = 0; i < n; i++) {
		u32 c = (u8)s[i];
		if (c < 128 || c - 128 >= LT_LET) {
			o[k++] = c < 128 ? s[i] : '?';
			continue;
		}
		c = lt_uni[c - 128];
		o[k++] = (char)(0xc0 | c >> 6);
		o[k++] = (char)(0x80 | (c & 63));
	}
	return k;
}

/* ---------- colours: title, its depth, lines, light text, small text, selected row. Warnings, errors, OK and the battery stay ---------- */
#define TH_N 7
#define RGB_(r, g, b) (0xff000000u | (r) << 16 | (g) << 8 | (b))
static const char *const th_nm[TH_N] = { "Green", "Blue", "Ice", "Violet", "Pink", "Gold", "Silver" };
static const u32 th_c[TH_N][6] = {
	{ RGB_(0, 255, 65), RGB_(0, 90, 30), RGB_(0, 140, 40), RGB_(150, 255, 170), RGB_(90, 160, 100), RGB_(30, 90, 255) },
	{ RGB_(64, 156, 255), RGB_(12, 52, 110), RGB_(28, 92, 176), RGB_(170, 210, 255), RGB_(104, 146, 196), RGB_(30, 90, 255) },
	{ RGB_(90, 236, 240), RGB_(14, 84, 92), RGB_(24, 132, 142), RGB_(180, 246, 248), RGB_(100, 164, 170), RGB_(0, 112, 140) },
	{ RGB_(184, 124, 255), RGB_(66, 34, 110), RGB_(108, 66, 168), RGB_(220, 192, 255), RGB_(150, 126, 190), RGB_(108, 58, 200) },
	{ RGB_(255, 122, 190), RGB_(108, 32, 74), RGB_(164, 60, 118), RGB_(255, 196, 226), RGB_(188, 124, 158), RGB_(186, 44, 120) },
	{ RGB_(246, 212, 122), RGB_(100, 76, 24), RGB_(150, 116, 46), RGB_(255, 236, 184), RGB_(178, 156, 108), RGB_(134, 94, 14) },
	{ RGB_(236, 240, 244), RGB_(82, 88, 96), RGB_(116, 124, 134), RGB_(246, 248, 250), RGB_(150, 158, 168), RGB_(74, 88, 108) } };

static void th_set(int t)                       /* what is drawn next uses theme t */
{
	static const u8 at[6] = { C_TITLE, C_DEPTH, C_FRAME, C_SUB, C_LABEL, C_BLUE };
	int i;
	if (*(int *)(ST() + 16) != 4)           /* not a 32-bit screen: lk's own colours */
		return;
	for (i = 0; i < 6; i++)
		((u32 *)(ST() + 64))[at[i]] = th_c[t >= 0 && t < TH_N ? t : 0][i];
}
static void th_apply(void) { th_set(cfg_theme()); }
