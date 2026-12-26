/* Progress screens, one bar per step (developer build). Each bar counts the
 * real size once. Writing = red, reading / checking = blue; a finished step: label green, bar full; a step that waits: grey, empty.
 * Back up, restore (storage.c run_job_n) and the ROM zip install (upd.c) draw with it. Included by storage.c. */
struct pstep { const char *name, *note; u64 done, total; int state, wr; };      /* state: 0 waits, 1 now, 2 done; note: text at the right when done */
#define PS_BAR 122                      /* one label + bar */

static int ps_bar(int y, u32 num, struct pstep *s)
{
	char t[RT(64)], a[16], b[16];
	int c = s->state == 2 ? C_BATT : s->state ? C_ITEM : C_LABEL, w = W - 132;
	snprintf(t, sizeof(t), "%u  %s", num, TR(s->name));
	m_text(XL, y, t, 2, c, 0);
	if (s->state == 1) {
		size_txt(a, s->done < s->total ? s->done : s->total);
		size_txt(b, s->total);
		snprintf(t, sizeof(t), "%s of %s", a, b);
		rtext(y, t, C_LABEL);
	} else
		rtext(y, s->state ? s->note ? s->note : "done" : "waits", c);
	y += 48;
	m_box(60, y, W - 120, 44, C_FRAME);
	if (s->state == 2)
		m_fill(66, y + 6, w, 32, s->wr ? C_RED : C_READ);
	else if (s->state && s->total)
		m_fill(66, y + 6, (int)((u64)w * (s->done < s->total ? s->done : s->total) / s->total), 32, s->wr ? C_RED : C_READ);
	return y + 74;
}

static int ps_kv(int y, const char *k, const char *v, int c)
{
	char b[48];
	const char *s = TR(v);
	u32 i, room = (XR - 330) / (CW * 2);
	m_text(XL, y, k, 2, C_LABEL, 0);
	if (slen(s) > (int)room) {              /* cut to the screen */
		for (i = 0; i < room - 1; i++)
			b[i] = s[i];
		b[i] = '.';
		b[i + 1] = 0;
		s = b;
	}
	(m_text)(330, y, s, 2, c, 0);
	return y + 52;
}

static int ps_rule(int y) { m_fill(60, y + 4, W - 120, 3, C_FRAME); return y + 34; }

/* title, "Now" line, a second line (Into / From / Zip) and the bars; returns the y below them */
static int ps_top(const char *crumb, const char *title, int tc, const char *now, const char *k2, const char *v2, struct pstep *s, u32 n)
{
	u32 i;
	int y = ui_top(crumb) + 20;
	ui_foot("");
	m_text(XL, y, title, 3, tc, 0);
	y += 80;
	if (now)
		y = ps_kv(y, "Now", now, C_ITEM);
	if (k2)
		y = ps_kv(y, k2, v2, C_ITEM);
	y += 16;
	for (i = 0; i < n; i++)
		y = ps_bar(y, i + 1, &s[i]);
	return y;
}

/* speed + time left; done / total: all steps together */
static int ps_left(int y, u64 done, u64 total, u32 t0, int speed)
{
	char l[RT(80)];
	u32 el = (cur_ms() - t0) / 1000;
	if (el > 2 && done > total / 200) {
		u32 rate = (u32)(done / el), left = rate ? (u32)((total > done ? total - done : 0) / rate) : 0, min = (left + 59) / 60;
		if (speed)
			snprintf(l, sizeof(l), "%u.%u MB/s . about %u min left", rate >> 20, (rate % (1u << 20)) * 10 >> 20, min);
		else
			snprintf(l, sizeof(l), "about %u min left", min);
		m_text(XL, y, l, 2, C_LABEL, 0);
	}
	return ps_rule(y + 60);
}

/* ---------- back up / restore ---------- */
#define PJ_LINES 9
struct pstate {
	struct prog pg;
	int restore, nlog;
	u32 last, *num;
	char lines[PJ_LINES][64], rom[RN(8)];
	const char *crumb;
	char cr[RT(48)];
};

static void pj_steps(struct pstate *s, struct pstep *p, int ended)     /* ended: everything went well */
{
	static const char *const n[2][3] = { { "Writing to the card", "Reading back (check)", 0 }, { "Checking the backup", "Writing to the phone", "Reading back (check)" } };
	u32 i, k = s->restore ? 3 : 2;
	memset(p, 0, sizeof(*p) * 3);
	for (i = 0; i < k; i++) {
		p[i].name = n[s->restore][i];
		p[i].wr = i == (u32)s->restore;
		p[i].done = s->pg.sdone[i];
		p[i].total = s->pg.stot;
		/* back up: both bars move, one partition after the other */
		p[i].state = ended || (p[i].total && p[i].done >= p[i].total) ? 2 : s->restore ? i == (u32)s->pg.cur : s->pg.sdone[i] || !i;
	}
}

static void prog_draw(struct prog *pg)
{
	struct pstate *s = (struct pstate *)pg;
	struct pstep p[3];
	char a[16], l[RT(80)], d[32];
	u32 now = cur_ms(), i;
	int y, n = s->restore ? 3 : 2;
#ifdef MORPHEUS_DEV
	shot_busy();
#endif
	if (pg->logline) {
		pg->logline = 0;
		if (!s->restore) {
			if (s->nlog == PJ_LINES) {
				for (i = 0; i < PJ_LINES - 1; i++)
					memcpy(s->lines[i], s->lines[i + 1], 64);
				s->nlog--;
			}
			memcpy(s->lines[s->nlog++], pg->line, 64);
		}
	} else if (now - s->last < 500)
		return;
	s->last = now;
	pj_steps(s, p, 0);
	snprintf(l, sizeof(l), s->restore ? "Restoring %s" : "Backing up %s", s->rom);
	snprintf(d, sizeof(d), "MORPHEUS/BACKUP%02u", *s->num);
	size_txt(a, pg->ptotal / (s->restore ? 1 : 2));
	{
		char w[RT(64)];
		snprintf(w, sizeof(w), "%s: %s", pg->name ? pg->name : "", a);
		y = ps_top(s->cr, l, C_ITEM, pg->name ? w : "", s->restore ? "From" : "Into", d, p, (u32)n);
	}
	y = ps_left(y, pg->done, pg->total, pg->t0, 1);
	if (s->nlog) {
		for (i = 0; i < (u32)s->nlog; i++, y += 50) {
			m_text(XL, y, "[ OK ]", 2, C_BATT, 0);
			m_text(XL + 7 * CW * 2, y, s->lines[i], 2, C_BATT, 0);
		}
		y = ps_rule(y);
	}
	m_text(XL, y, "Keep the phone on. Don't take out the SD card.", 2, C_WARN, 0);
	snprintf(l, sizeof(l), s->restore ? pg->cur ? "If it stops, restore %s again." : "Nothing is written yet." :
		 "%s is only read: nothing on it changes.", s->rom);
	m_text(XL, y + 50, l, 2, C_LABEL, 0);
	m_flush();
}

/* runs backup (restore = 0) or restore (from backup num); shows the result; waits for its button. 0 = done */
static int run_job_n(int restore, u32 num, u32 mask, struct bk *b, const char *const *names, u32 rom)
{
	struct pstate *s = malloc(sizeof(*s));
	struct pstep p[3];
	char msg[96], l[RT(96)], a[16];
	const char *e;
	u32 t, mb, i, k;
	int y;
	if (!s)
		return 1;
	memset(s, 0, sizeof(*s));
	s->pg.names = names;
	s->pg.rom = rom;
	s->restore = restore;
	s->num = &num;
	if (!rom)
		rom = rom_active();
	if (rom)
		rom_name(s->rom, rom);
	else
		snprintf(s->rom, sizeof(s->rom), "Android");
	snprintf(s->cr, sizeof(s->cr), restore ? "%s  >  RESTORE" : "%s  >  BACK UP", s->rom);
	s->pg.cb = prog_draw;
	s->pg.t0 = cur_ms();
	ui_top(s->cr);
	ui_foot("");
	m_flush();
	e = sd_start(&mb, msg);
	if (!e)
		e = restore ? restore_run(num, mask, b, &s->pg, msg) : backup_run(mask, &s->pg, msg, &num);
	sd_hw_off();
	t = (cur_ms() - s->pg.t0) / 1000;
	pj_steps(s, p, !e);
	for (i = 0; i < 3 && !e; i++) {
		size_txt(a, s->pg.stot);
		p[i].note = a;
	}
	if (e)
		snprintf(l, sizeof(l), restore ? "Restore stopped" : "Backup failed");
	else
		snprintf(l, sizeof(l), restore ? "%s is restored" : "%s is backed up", s->rom);
	y = ps_top(s->cr, l, e ? C_FAIL : C_BATT, 0, 0, 0, p, restore ? 3 : 2);
	y = ps_rule(y);
	if (e) {
		y = ps_kv(y, "Problem", "", C_FAIL);
		m_text(XL, y, e, 2, C_FAIL, 0);
		if (!restore)
			m_text(XL, y + 60, "Nothing on the phone was changed.", 2, C_LABEL, 0);
		else if (s->pg.cur) {
			snprintf(l, sizeof(l), "%s may not start: restore it again.", s->rom);
			m_text(XL, y + 60, l, 2, C_WARN, 0);
		}
	} else {
		struct info *in = restore ? 0 : malloc(sizeof(*in));
		m_text(XL, y, "Every part was read back and is right.", 2, C_LABEL, 0);
		y += 60;
		snprintf(l, sizeof(l), "MORPHEUS/BACKUP%02u", num);
		y = ps_kv(y, "Backup", l, C_ITEM);
		for (i = k = 0; i < NPART; i++)
			if (mask >> i & 1) {
				const char *q = parts[i].name;
				if (k + slen(q) + 3 > sizeof(l))
					break;
				if (k) {
					l[k++] = ',';
					l[k++] = ' ';
				}
				while (*q)
					l[k++] = *q++;
			}
		l[k] = 0;
		y = ps_kv(y, "Parts", l, C_ITEM);
		snprintf(l, sizeof(l), "%u min %u s", t / 60, t % 60);
		y = ps_kv(y, "Took", l, C_ITEM);
		if (in) {
			card_info(in, msg, 1);
			sd_hw_off();
			if (!in->err && in->fat)
				ps_kv(y, "Card free", in->free, C_ITEM);
			free(in);
		}
	}
	m_flush();
	wait_end("OK");
	free(s);
	return !!e;
}
#define run_job(r, n, m, b) run_job_n(r, n, m, b, 0, 0)
