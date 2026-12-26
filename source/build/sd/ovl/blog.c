/* Tools > Logs > Bootloader log (2.2): what the preloader and lk wrote.
 *   this start          lk's own buffer in RAM: header (pointer at BL_HDR): +0x18 size, +0x34 0xcdab3412, +0x3c where the preloader's part starts, +0x40 its
 *                       length, +0x4c length of lk's part right behind it; text at the pointer in BL_BUF (found in lk 0x61650.., 0x63af4)
 *   the one before it   the last 2 MB of expdb, a ring; last block: 0x785690ef, u32 where the next one goes. The newest log that is not this start.
 * Read only. Included by klog.c after logview.c. */
#ifndef BL_HDR                  /* device file BL_HDR, BL_BUF; X6833B default */
#define BL_HDR 0x1c2c60
#define BL_BUF 0x1c2c70
#endif
#define BL_RING 0x200000u

static int bl_ok(char c) { return (c >= 32 && c < 127) || c == '\n' || c == '\t'; }
static u32 bl_pack(char *t, u32 n)              /* only text, in place */
{
	u32 i, o = 0;
	for (i = 0; i < n; i++)
		if (bl_ok(t[i]))
			t[o++] = t[i];
	return o;
}

static char *bl_now(u32 *len)
{
	const u8 *h = (const u8 *)LKG64(BL_HDR), *b = (const u8 *)LKG64(BL_BUF);
	u32 sz, at, pl, lk;
	char *t;
	*len = 0;
	if (!h || !b || g32le(h + 0x34) != 0xcdab3412u)
		return 0;
	sz = g32le(h + 0x18);
	at = g32le(h + 0x3c);
	pl = g32le(h + 0x40);
	lk = g32le(h + 0x4c);
	if (sz > 0x400000 || at > sz || pl > sz - at)
		return 0;
	if (lk > sz - at - pl)
		lk = sz - at - pl;
	t = malloc(pl + lk + 1);
	if (!t)
		return 0;
	memcpy(t, b + at, pl + lk);
	*len = bl_pack(t, pl + lk);
	return t;
}

static int bl_first(const char *t, u32 i, u32 n)        /* the first lines of a preloader log */
{
	return at_(t, i, n, "PL_LOG_STORE:set ram_header") || at_(t, i, n, "[SYST] CNTCV") || at_(t, i, n, "Pll init start");
}

/* a restart in between: after a hang the phone resets twice, and the first time lk only looks at the exception and resets again. Morpheus never runs in it */
static int bl_short(const char *t, u32 i, u32 e) { return find_(t, i, e, "Trigger exception flow") != ~0u && find_(t, i, e, "[Morpheus]") == ~0u; }

static char *bl_before(const char *now, u32 nnow, u32 *len, u32 *left)       /* left: restarts in between that were left out */
{
	void *d = bio_open_by_label("expdb");
	u64 size;
	u32 blk, off, n, i, e, cfg[2];
	char *t = 0, *o = 0;
	*len = *left = 0;
	if (!d)
		return 0;
	size = *(u64 *)((u8 *)d + 0x20);
	blk = (u32) * (u64 *)((u8 *)d + 0x28);
	if (size < 2 * (u64)BL_RING || blk < 512 || blk > 65536 || bio_read(d, cfg, size - blk, 8) != 8 || cfg[0] != 0x785690efu || cfg[1] > BL_RING - blk)
		goto out;
	t = malloc(BL_RING);
	o = malloc(BL_RING);
	if (!t || !o || bio_read(d, t, size - BL_RING, BL_RING) != (long)BL_RING)
		goto out;
	off = cfg[1];
	memcpy(o, t + off, BL_RING - blk - off);        /* oldest first */
	memcpy(o + (BL_RING - blk - off), t, off);
	n = bl_pack(o, BL_RING - blk);
	for (e = n;;) {
		for (i = e; i > 0 && !((i == 1 || o[i - 2] == '\n') && bl_first(o, i - 1, e)); i--)
			;
		if (!i)
			break;                          /* no beginning found */
		i--;
		while (i) {                             /* these first lines come together: the earliest of them */
			u32 q = i - 1, k;
			for (k = 0; q > 0 && k < 6; k += o[--q] == '\n')
				;
			for (; q < i && !((!q || o[q - 1] == '\n') && bl_first(o, q, e)); q++)
				;
			if (q >= i)
				break;
			i = q;
		}
		if (e - i > 2000 && bl_short(o, i, e))
			++*left;
		else if (e - i > 2000 && (nnow < 2000 || neq(o + i, now, 2000))) {
			memcpy(t, o + i, e - i);
			*len = e - i;
			break;
		}
		if (!i)
			break;
		e = i;
	}
out:
	bio_close(d);
	free(o);
	if (!*len) {
		free(t);
		return 0;
	}
	return t;
}

static int low_has(const char *t, u32 i, u32 e, const char *p)          /* p in small letters */
{
	u32 k;
	for (; i < e; i++) {
		for (k = 0; p[k] && i + k < e && (t[i + k] | (t[i + k] >= 'A' && t[i + k] <= 'Z' ? 32 : 0)) == p[k]; k++)
			;
		if (!p[k])
			return 1;
	}
	return 0;
}
static void bl_kinds(struct lview *v)
{
	u32 i;
	for (i = 0; i < v->n; i++) {
		struct km *m = &v->m[i];
		m->ms = ~0u;
		m->msg = m->at;
		m->k = at_(v->t, m->msg, m->e, "[Morpheus]") ? LKM : low_has(v->t, m->msg, m->e, "fail") || low_has(v->t, m->msg, m->e, "error") || low_has(v->t, m->msg, m->e, "panic") ||
		       low_has(v->t, m->msg, m->e, "assert") || low_has(v->t, m->msg, m->e, "invalid") || low_has(v->t, m->msg, m->e, "data fault") ? LKE : LKN;
		v->cnt[2] += m->k == LKE;
		v->cnt[3] += m->k == LKM;
	}
	v->cnt[0] = v->n;
	v->cnt[1] = 9;
}

static u32 bl_int(const char *t, u32 *i, u32 e)
{
	u32 v = 0;
	for (; *i < e && t[*i] == ' '; ++*i)
		;
	for (; *i < e && t[*i] >= '0' && t[*i] <= '9' && v < 100000000; ++*i)
		v = v * 10 + (u32)(t[*i] - '0');
	return v;
}
/* "Current RTC time:[2026/12/26 0:49:28]" (UTC, the preloader) -> "Sat 26 Dec  08:49" */
static void bl_when(struct lview *v)
{
	struct cfgram *r = CR();
	struct ct c;
	char h[16];
	u32 i = find_(v->t, 0, v->len, "Current RTC time:["), k, f[6];
	v->when[0] = 0;
	if (i == ~0u)
		return;
	i += 18;
	for (k = 0; k < 6; k++, i++)
		f[k] = bl_int(v->t, &i, v->len);
	if (f[0] < 2020 || f[0] > 2099 || f[1] < 1 || f[1] > 12 || f[2] < 1 || f[2] > 31)
		return;
	ct_of(days_of((int)f[0], (int)f[1], (int)f[2]) * 86400L + f[3] * 3600L + f[4] * 60L + (r ? r->c.tz : TZ_DEFAULT) * 60L, &c);
	hm_txt(h, sizeof(h), &c, h12(), 0);
	snprintf(v->when, sizeof(v->when), "%u %s  %s", c.d, monab[lang_now()][c.mo - 1], h);
}
/* the watchdog's line, written by the firmware when nothing answers: "NOTICE:  (0)[36.540653]watch dog timeout" -> seconds, 0 = none */
static u32 bl_dog(struct lview *v)
{
	u32 i = find_(v->t, 0, v->len, "]watch dog timeout"), k;
	if (i == ~0u)
		return 0;
	for (k = i; k > 0 && i - k < 16 && v->t[k] != '['; k--)
		;
	k++;
	k = bl_int(v->t, &k, i);
	return k ? k : 1;
}

/* the nine steps; states: 0 = OK, 1 = failed / stopped here, 2 = not reached */
struct bst { const char *n; char d[RT(48)]; int st; };
static int bl_steps(struct lview *v, struct bst *s)     /* the step where it stopped, -1 = none (good, or not started yet) */
{
	static const char *const nm[9] = { "Preloader", "Memory", "Morpheus", "Storage", "Partition table", "vendor_boot_%c", "boot_%c", "Kernel unpacked", "Kernel started" };
	static const char *const ok[9] = { "[GPT_PL]", "Total DRAM = 0x", "[Morpheus]", "ufs init OK", "find valid GPT", "vendor_boot exists", ": boot image header loaded", "decompress_kernel takes ",
					   "lk finished --> jump" };
	static const char *const bad[9] = { 0, 0, 0, 0, 0, "vendor_boot image header invalid", "invalid boot image", "decompress kernel image fail", 0 };
	const char *t = v->t;
	u32 a[9], i;
	int k, last = -1, stop = -1, go;
	char c = find_(t, 0, v->len, "name = lk_b") != ~0u || find_(t, 0, v->len, "name = gz_b") != ~0u ? 'b' : 'a';
	for (k = 0; k < 9; k++) {
		a[k] = find_(t, 0, v->len, ok[k]);
		if (a[k] != ~0u)
			last = k;
	}
	go = find_(t, 0, v->len, "[Morpheus] menu: boot choice 0x100") != ~0u;
	for (k = 0; k < 9; k++) {
		s[k].st = k <= last ? 0 : 2;
		if (bad[k] && a[k] == ~0u && find_(t, 0, v->len, bad[k]) != ~0u && stop < 0)
			s[k].st = 1, stop = k;
	}
	if (stop < 0 && last < 8 && last >= 0 && go && v->alt)  /* Android was to be started and the log ends before the kernel */
		s[last + 1].st = 1, stop = last + 1;
	if (v->alt && v->dog && a[8] != ~0u && v->dog < 180)     /* the kernel was started and never answered */
		s[8].st = 1, stop = 8;
	for (k = 0; k < 9; k++) {
		char *d = s[k].d;
		const u32 n = sizeof(s->d);
		s[k].n = nm[k];
		if (stop >= 0 && k > stop)
			s[k].st = 2;
		if (s[k].st) {
			snprintf(d, n, s[k].st == 2 ? v->alt || stop >= 0 ? "not reached" : "comes when Android starts" : k == 6 ? "the header is not valid" : k == 7 ? "it could not be unpacked" : "the log ends here");
			if (s[k].st == 1 && k == 8 && v->dog && a[8] != ~0u)
				snprintf(d, n, "no answer: the phone reset itself after %u s", v->dog);
			continue;
		}
		i = a[k];
		switch (k) {
		case 0: snprintf(d, n, "slot %c", c); break;
		case 1:
			if (i != ~0u) {
				u64 b = 0;
				for (i += 15; i < v->len && ((t[i] >= '0' && t[i] <= '9') || (t[i] >= 'a' && t[i] <= 'f')); i++)
					b = b << 4 | (u32)(t[i] <= '9' ? t[i] - '0' : t[i] - 'a' + 10);
				(snprintf)(d, n, "%u GB", (u32)(b >> 30));
			} else if (!v->alt && mem_gb())
				(snprintf)(d, n, "%u GB", mem_gb());
			else
				snprintf(d, n, "found");
			break;
		case 2:
			if (v->alt)
				snprintf(d, n, "slot %c", c);
			else
				snprintf(d, n, "%s, slot %c", VER_NO, slot_suffix()[1]);
			break;
		case 3: snprintf(d, n, "the UFS chip answers"); break;
		case 4: snprintf(d, n, "valid"); break;
		case 5: snprintf(d, n, "found"); break;
		case 6: snprintf(d, n, "header read"); break;
		case 7: snprintf(d, n, "done"); break;
		case 8: snprintf(d, n, "the bootloader is done"); break;
		}
	}
	for (k = 5; k < 7; k++)
		if (s[k].n == nm[k])
			s[k].n = c == 'b' ? k == 5 ? "vendor_boot_b" : "boot_b" : k == 5 ? "vendor_boot_a" : "boot_a";
	return stop;
}

static void blog_steps(struct lview *v, int y)
{
	struct bst *s = malloc(9 * sizeof(*s));
	int k, stop;
	char b[RT(56)];
	if (!s)
		return;
	stop = bl_steps(v, s);
	for (k = 0; k < 9; k++, y += 100) {
		int c = s[k].st == 2 ? C_SOON : s[k].st ? C_FAIL : C_BATT;
		const char *g = s[k].st == 2 ? "-" : s[k].st ? "FAILED" : "OK";
		if (s[k].st == 1)
			m_fill(60, y + 2, 8, 80, C_FAIL);
		m_text(LV_X, y, s[k].n, 2, s[k].st == 2 ? C_SOON : s[k].st ? C_FAIL : C_ITEM, 0);
		m_text(XR - tw(g), y, g, 2, c, 0);
		clip(LV_X, y + 42, s[k].d, 2, s[k].st == 2 ? C_SOON : C_LABEL, XR - LV_X);
	}
	rule(y);
	if (stop == 8 && v->dog) {
		m_text(XL, y + 24, "The kernel was started but never answered.", 2, C_WARN, 0);
	} else if (v->alt && v->dog && s[8].st) {        /* not the kernel: Morpheus or lk itself */
		snprintf(b, sizeof(b), "Morpheus stopped answering: reset after %u s.", v->dog);
		(m_text)(XL, y + 24, b, 2, C_WARN, 0);
	} else if (stop >= 0) {
		snprintf(b, sizeof(b), "It stopped at %s. The kernel never ran,", tr(s[stop].n));
		(m_text)(XL, y + 24, b, 2, C_WARN, 0);
		m_text(XL, y + 70, "so there is no kernel log for this start.", 2, C_WARN, 0);
	} else if (!s[8].st)
		m_text(XL, y + 24, "From here on the kernel writes its own log.", 2, C_LABEL, 0);
	else
		m_text(XL, y + 24, v->alt ? "Android was not started that time." : "The menu is open: the kernel comes next.", 2, C_LABEL, 0);
	if (v->alt && v->left) {
		snprintf(b, sizeof(b), "Short restarts in between, left out: %u", v->left);
		(m_text)(XL, y + (stop >= 0 && !v->dog ? 116 : 70), b, 2, C_LABEL, 0);
	}
	free(s);
}

/* above the views: THIS START | LAST START, side by side. A tap changes; keys: POWER goes on to the
 * other start after the last view */
static void blog_which(struct lview *v)
{
	static const char *const nm[2] = { "THIS START", "LAST START" };
	int i, w = (W - 120 - 16) / 2;
	for (i = 0; i < 2; i++) {
		int x = 60 + i * (w + 16), on = i == v->alt, c = on ? C_WHITE : C_LABEL;
		const char *s = i ? v->has ? v->last : "none saved" : "since power on";
		m_fill(x, 322, w, 120, on ? C_BLUE : C_BG);
		if (!on)
			m_box(x, 322, w, 120, C_FRAME);
		m_text(x + (w - tw3(nm[i])) / 2, 334, nm[i], 3, on ? C_WHITE : i && !v->has ? C_SOON : C_ITEM, 0);
		if (i && v->has && v->lbad && !on)
			c = C_FAIL;
		m_text(x + (w - tw(s)) / 2, 398, s, 2, c, 0);
		zadd(x, 322, w, 120, on, 0, 0);
	}
}

static void bl_page(int alt)                    /* alt 1: opens with the start before this one */
{
	static const char *const nm[4] = { "ALL", "STEPS", "ERRORS", "MORPHEUS" };
	u32 n[2] = { 0, 0 }, left = 0;
	char *t[2], last[RT(40)];
	struct lview *v;
	int more = 1, lbad = 0, tab = 1;
	t[0] = bl_now(&n[0]);
	t[1] = bl_before(t[0] ? t[0] : "", n[0], &n[1], &left);
	last[0] = 0;
	if (t[1] && (v = lv_open("", t[1], n[1]))) {     /* what the button says about it */
		struct bst *s = malloc(9 * sizeof(*s));
		v->alt = 1;
		v->dog = bl_dog(v);
		bl_when(v);
		lbad = v->dog || (s && bl_steps(v, s) >= 0);
		if (v->when[0])
			snprintf(last, sizeof(last), lbad ? "%s, FAILED" : "%s", v->when);
		else
			snprintf(last, sizeof(last), lbad ? "FAILED" : "the newest one saved");
		free(s);
		lv_close(v);
	}
	if (!t[alt])
		alt = !alt;
	if (!t[alt])
		ui_msg("Bootloader log", "It could not be read.", 0, 1);
	while (t[alt] && more) {
		v = lv_open("LOGS  >  BOOTLOADER", t[alt], n[alt]);
		if (!v)
			break;
		v->blog = 1;
		v->alt = alt;
		v->has = t[1] != 0;
		v->last = last;
		v->lbad = lbad;
		v->left = left;
		v->dog = bl_dog(v);
		bl_when(v);
		v->nt = 4;
		v->nm = nm;
		v->tab = tab;
		bl_kinds(v);
		more = lv_show(v, 0);
		tab = v->tab;
		lv_close(v);
		if (!more)
			break;
		if (more == 2)                          /* POWER went past the last view */
			tab = 1;
		if (t[!alt])
			alt = !alt;
		else
			ui_msg("Bootloader log", alt ? "This start could not be read." : "No older start is saved.", 0, 0);
	}
	free(t[0]);
	free(t[1]);
}
