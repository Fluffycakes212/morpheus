/* Tools > Fastboot variables, Tools > Kernel log, Power > Download mode (developer build; layout preview
 * design/dev_layout2_preview.py). Included by dev.c. */

/* ---------- a text pager: VOL up older / VOL down newer page, POWER back ---------- */
#define PG_COLS 58                      /* x2 text, 16 px per character */
#define PG_LINE 40
static void pager(const char *crumb, const char *txt, u32 len, int from_end, const char *empty)
{
	u32 *ln, n = 0, i, cap = len + 2, col = 0, rows, page, pages, k;     /* room for every line: kernel logs have ~60000 */
	char t[PG_COLS + 1], p[32];
	ln = malloc(cap * 4);
	if (!ln)
		return;
	ln[n++] = 0;                            /* line starts; long lines wrap */
	for (i = 0; i < len && n < cap; i++) {
		if (txt[i] == '\n' || col == PG_COLS) {
			ln[n++] = txt[i] == '\n' ? i + 1 : i;
			col = txt[i] == '\n' ? 0 : 1;
		} else
			col++;
	}
	if (n > 1 && ln[n - 1] >= len)
		n--;
	rows = (FOOT_RULE_Y - 20 - 322) / PG_LINE;
	pages = (n + rows - 1) / rows;
	page = from_end ? pages - 1 : 0;
	for (;;) {
		int y = ui_top(crumb);
		ui_foot(touch_on() ? "Swipe: page   Tap here: back" : "VOL: page   POWER: back");
		if (TU())
			TU()->pager = 1;
		if (!len) {
			m_text(XL, y, empty, 2, C_LABEL, 0);
		} else {
			for (k = 0; k < rows && page * rows + k < n; k++) {
				u32 a = ln[page * rows + k], b = page * rows + k + 1 < n ? ln[page * rows + k + 1] : len, j, o = 0;
				for (j = a; j < b && o < PG_COLS; j++)
					if (txt[j] != '\n')
						t[o++] = txt[j] >= 32 && txt[j] < 127 ? txt[j] : txt[j] == '\t' ? ' ' : '.';
				t[o] = 0;
				m_text(XL, y + k * PG_LINE, t, 2, C_ITEM, 0);
			}
			snprintf(p, sizeof(p), "page %u / %u", page + 1, pages);
			m_text(XR - tw(p), 248, p, 2, C_LABEL, 0);    /* right of the breadcrumb */
		}
		m_flush();
		k = get_key();
		if (k == 2)
			break;
		if (k == 0 && page)
			page--;
		else if (k == 1 && page + 1 < pages)
			page++;
	}
	free(ln);
}

/* ---------- Fastboot variables: what lk's getvar reports, read from the same places ---------- */
const char *bl_version(void);           /* lk 0x6420: "<vendor>_<version>" (version-bootloader) */
extern const char fb_product[];         /* lk "x6833b_h894" */
/* the same text as a table: values, then partitions with slot a and b side by side (design/proposed 1/ux_vars.png). 1 = show the raw list */
struct vrw { const char *k, *v, *w; u8 kl, vl, wl, c, h; };      /* pieces of the text; h: 1 a value, 2 a pair, 3 one copy, 4 / 5 a heading in front of those */
static u32 fb_eol(const char *t, u32 i, u32 n) { while (i < n && t[i] != '\n') i++; return i; }
static void fb_sz(char *o, const char *v)
{
	u64 b = 0;
	u32 i;
	for (i = 2; (v[i] >= '0' && v[i] <= '9') || (v[i] >= 'a' && v[i] <= 'f'); i++)
		b = b << 4 | (u32)(v[i] <= '9' ? v[i] - '0' : v[i] - 'a' + 10);
	fsz(o, b);
}
static int fb_table(const char *t, u32 n)
{
	static const char pre[] = "partition-size:";
	struct vrw *r = malloc(256 * sizeof(*r));
	u32 i, e, j, k, m = 0, page = 0, rows = (FOOT_RULE_Y - 20 - 322) / 44, pages, ps = 0;
	char s[60], z[16];
	int y, ret = 0, turn;
	if (!r)
		return 0;
	for (i = 0; i < n; i = e + 1) {                 /* values */
		e = fb_eol(t, i, n);
		if (!neq(t + i, pre, 15)) {
			ps = ps ? ps : i;
			continue;
		}
		for (j = e; j > i && !(t[j - 1] == ':' && (j == e || t[j] == ' ')); j--)
			;
		if (j == i || m == 255)
			continue;
		r[m] = (struct vrw){ t + i, t + j + (j < e), 0, (u8)(j - 1 - i), (u8)(j < e ? e - j - 1 : 0), 0, C_ITEM, 1 };
		m++;
	}
	for (turn = 2; turn < 4 && ps; turn++) {        /* pairs, then the rest */
		r[m++] = (struct vrw){ 0, 0, 0, 0, 0, 0, 0, (u8)(turn + 2) };
		for (i = ps; i < n && m < 254; i = e + 1) {
			const char *nm = t + i + 15, *v;
			u32 l, x, xe, sl;
			e = fb_eol(t, i, n);
			for (l = 0; i + 15 + l < e && nm[l] != ':'; l++)
				;
			v = nm + l + 2;
			sl = l > 2 && nm[l - 2] == '_' && (nm[l - 1] == 'a' || nm[l - 1] == 'b');
			for (x = ps, k = 0; sl && x < n; x = xe + 1) {          /* its other slot */
				xe = fb_eol(t, x, n);
				if (x != i && !neq(t + x + 15, nm, l - 1) && t[x + 15 + l - 1] == (nm[l - 1] ^ 3) && t[x + 15 + l] == ':') {
					k = x + 15 + l + 2;
					break;
				}
			}
			if ((turn == 2) != (k != 0) || (k && nm[l - 1] == 'b'))
				continue;
			r[m] = (struct vrw){ nm, v, k ? t + k : 0, (u8)(k ? l - 2 : l), (u8)(e - (u32)(v - t)), 0, C_ITEM, (u8)turn };
			if (k) {
				r[m].wl = (u8)(fb_eol(t, k, n) - k);
				if (r[m].wl != r[m].vl || neq(r[m].v, r[m].w, r[m].wl))
					r[m].c = C_WARN;
			}
			m++;
		}
	}
	pages = (m + rows - 1) / rows;
	for (;;) {
		struct ent o[3] = { { "< Back", 0, 0, 0 }, { "Keep reading", "Back to the same page", 0, 1 }, { "Raw list", "The exact text the PC gets", 1, 2 } };
		y = ui_top("TOOLS  >  FASTBOOT VARIABLES");
		ui_foot(touch_on() ? "Swipe: page   Tap here: options" : "VOL: page   POWER: options");
		if (TU())
			TU()->pager = 1;
		snprintf(s, sizeof(s), "page %u / %u", page + 1, pages);
		m_text(XR - tw(s), 248, s, 2, C_LABEL, 0);
		for (i = page * rows; i < m && i < (page + 1) * rows; i++, y += 44) {
			struct vrw *q = &r[i];
			if (q->h > 3) {
				m_text(XL, y, q->h == 4 ? "PARTITION" : "ONE COPY ONLY", 2, C_SUB, 0);
				if (q->h == 4) {
					m_text(560, y, "SLOT A", 2, C_SUB, 0);
					m_text(800, y, "SLOT B", 2, C_SUB, 0);
				}
				continue;
			}
			j = q->kl < 30 ? q->kl : 29;
			memcpy(s, q->k, j);
			s[j] = 0;
			(m_text)(XL, y, s, 2, q->h == 1 ? C_LABEL : C_ITEM, 0);
			if (q->h == 1) {
				j = q->vl < 30 ? q->vl : 30;
				memcpy(s, q->v, j);
				s[j] = 0;
				(m_text)(560, y, s[0] ? s : "-", 2, C_ITEM, 0);
				continue;
			}
			fb_sz(z, q->v);
			(m_text)(560, y, z, 2, q->c, 0);
			if (q->w) {
				fb_sz(z, q->w);
				(m_text)(800, y, z, 2, q->c, 0);
			}
		}
		m_flush();
		k = get_key();
		if (k == 0 && page)
			page--;
		else if (k == 1 && page + 1 < pages)
			page++;
		else if (k == 2) {
			k = (u32)ui_pick("FASTBOOT VARIABLES  >  OPTIONS", o, 3, 1);
			if (k == 1)
				continue;
			ret = k == 2;
			break;
		}
	}
	free(r);
	return ret;
}
static void fb_vars(void)
{
	u32 cap = 24 << 10, o = 0, i;
	char *t = malloc(cap);
	struct bctl c;
	struct gpt *g;
	if (!t)
		return;
#define ADD(...) (o += snprintf(t + o, o < cap ? cap - o : 0, __VA_ARGS__), o = o > cap ? cap : o)
	ADD("version: 0.5\nversion-bootloader: %s\nproduct: %s\n", bl_version(), fb_product);
	ADD("serialno: (hidden; fastboot devices)\nis-userspace: no\nversion-baseband:\n");
	ADD("secure: yes\nunlocked: no\nmax-download-size: 0x4000000\nmax-fetch-size: 0x4000000\n");
	ADD("current-slot: %s\nslot-count: 2\n", slot_suffix() + 1);
	if (!bc_read(&c))
		for (i = 0; i < 2; i++) {
			u16 v = c.slot[i];
			ADD("slot-unbootable:%s: %s\n", i ? "b" : "a", v & 0xf ? "no" : "yes");
			ADD("slot-successful:%s: %s\n", i ? "b" : "a", v & 0x80 ? "yes" : "no");
			ADD("slot-retry-count:%s: %u\n", i ? "b" : "a", v >> 4 & 7);
		}
	g = malloc(sizeof(*g));
	if (g && !gpt_open(g)) {
		for (i = 0; i < g->n; i++) {
			const u8 *e = g->ent + 128 * i;
			char nm[37];
			u32 k;
			u64 sz = (ent_lba(e, 1) - ent_lba(e, 0) + 1) * LBA;
			for (k = 0; k < 36 && e[56 + 2 * k]; k++)
				nm[k] = e[56 + 2 * k];
			nm[k] = 0;
			if (k)
				ADD("partition-size:%s: 0x%llx\n", nm, (unsigned long long)sz);
		}
	}
	if (g) {
		gpt_close(g);
		free(g);
	}
#undef ADD
	while (fb_table(t, o))
		pager("FASTBOOT VARIABLES  >  RAW LIST", t, o, 0, "");
	free(t);
}

/* The ramoops kernel log viewer was here: RAM is lost at every restart of this phone, so it never had anything to show.
 * Replaced by the log saver (klog.c, 2026-12-18). */

/* ---------- Download mode: the preloader listens ~2.6 s on every start (antumbra / SP Flash Tool) ---------- */
static void download_mode(void)
{
	static const char *const l[] = { "Start antumbra (or SP Flash Tool) on", "the PC first, then press Restart:",
					  "the preloader waits ~2.6 s for it." };
	if (ui_ask("Download mode", l, 3, "Restart", 0) == 1) {
		lk_printf("[Morpheus] menu: reboot for download mode\n");
		platform_halt(1, 1);
	}
}
