/* The log viewer (2.2): one button per kind of line, an information box for every crash.
 *   kernel log      ALL | NORMAL | WARN | ERRORS | CRASH (something crashed, the phone kept going) | PANIC (the crash that stopped the phone)
 *   bootloader log  ALL | STEPS | ERRORS | MORPHEUS (blog.c)
 * POWER = next view (empty ones are skipped), a tap = that view, VOL / swipe = page, holding POWER or a finger = options. Red = what went wrong,
 * grey = the details of a crash, white = normal lines. Long lines are wrapped at a word, never cut. Included by klog.c. */
#define LV_X (XL + 16)
#define LV_Y 506
#define LV_COL 13                       /* the message starts behind "[  12.345678] " */
#define LV_W ((XR - LV_X) / 16)
#define LV_DY(v) ((v)->blog ? 140 : 0)  /* THIS START | LAST START above the views */
#define LV_ROWS ((FOOT_RULE_Y - 16 - LV_Y - LV_DY(v)) / PG_LINE)
#define GR_N 64
enum { LKN, LKW, LKE, LKC, LKP, LKM };        /* normal, warning, error, crash, panic, Morpheus (bootloader log) */
struct km { u32 at, msg, e, ms; u8 lv, k, g, hd; };     /* a line: its start, its message, its end, time (~0 none), level (8 none), kind, crash number, 1 = red line of a crash */
struct kg { u32 a, b, ms; u8 pan; };                    /* a crash: first / last line, time */
struct sl_ { u32 m, at; u8 n, first, last; };           /* a line on the screen */
struct lpg { u32 a; u8 n, g; };                         /* a page: first screen line, how many, the box of this crash on top (0 none) */
struct lview {
	const char *t, *crumb;
	struct km *m;
	struct sl_ *s;
	struct lpg *p;
	struct kg g[GR_N + 1];
	u32 n, ng, ns, np, cnt[6], len;
	int nt, tab, blog, alt;
	/* bootloader log (blog.c) */
	int has, lbad;                          /* an older start is saved; it failed */
	u32 dog, left;                          /* seconds until the watchdog reset the phone; restarts in between */
	const char *last;                       /* the text on LAST START */
	char when[RT(24)];
	const char *const *nm;
};

static int at_(const char *t, u32 i, u32 e, const char *p) { u32 n = slen(p); return e - i >= n && !neq(t + i, p, n); }
static u32 find_(const char *t, u32 i, u32 e, const char *p)            /* ~0 = not in t[i..e) */
{
	for (; i < e; i++)
		if (t[i] == p[0] && at_(t, i, e, p))
			return i;
	return ~0u;
}
#define HAS_(p) (find_(t, m->msg, m->e, p) != ~0u)

/* the line that begins a crash */
static int cr_head(const char *t, const struct km *m)
{
	static const char *const h[] = { "WARNING: CPU:", "BUG: ", "kernel BUG at", "Unable to handle", "Internal error", "Kernel panic", "Unhandled fault", "Unexpected kernel",
					 "watchdog: BUG", "Insufficient stack", "SError Interrupt", "Bad mode in", "Watchdog detected hard" };
	u32 i;
	for (i = 0; i < sizeof(h) / sizeof(h[0]); i++)
		if (at_(t, m->msg, m->e, h[i]))
			return 1;
	return (at_(t, m->msg, m->e, "rcu: INFO:") && HAS_("stall")) || (at_(t, m->msg, m->e, "INFO: task ") && HAS_("blocked for more than"));
}

/* a line that belongs to a crash (registers, call trace ...) */
static int cr_part(const char *t, const struct km *m)
{
	static const char *const h[] = { "CPU: ", "Hardware name", "pstate:", "pc : ", "lr : ", "sp : ", "Call trace:", "Modules linked in", "Code: ", "Mem abort info", "Data abort info",
					 "user pgtable", "swapper pgtable", "Workqueue: ", "---[ end", "SMP: ", "Kernel Offset", "PHYS_OFFSET", "CPU features", "Memory Limit", "Rebooting in",
					 "Dumping ftrace", "Morpheus: last save", "Process ", "Stack: ", "Task dump", "task:", "rcu: ", "Sending NMI", "Hello", "Internal error" };
	u32 i;
	if (m->e - m->msg > 1 && t[m->msg] == ' ' && (find_(t, m->msg, m->e, "+0x") != ~0u || t[m->msg + 1] == ' '))
		return 1;
	for (i = 0; i < sizeof(h) / sizeof(h[0]); i++)
		if (at_(t, m->msg, m->e, h[i]))
			return 1;
	return (t[m->msg] == 'x' && m->e - m->msg > 4 && (t[m->msg + 2] == ':' || t[m->msg + 3] == ':')) || (t[m->msg] == '[' && HAS_("pgd="));
}

/* behind "[   12.345678]": the caller tag "[    T0]" of newer kernels is not shown, then one space */
static u32 kv_msg(const char *t, u32 i, u32 e)
{
	u32 k = i;
	if (k < e && t[k] == '[') {
		while (k < e && k < i + 12 && t[k] != ']')
			k++;
		if (k < e && t[k] == ']')
			i = k + 1;
	}
	return i + (i < e && t[i] == ' ');
}

/* cut into messages; m 0: only counts */
static u32 lv_cut(const char *t, u32 len, struct km *m)
{
	u32 i = 0, n = 0, e, k, w, f;
	while (i < len) {
		struct km x = { i, i, 0, ~0u, 8, LKN, 0, 0 };
		for (e = i; e < len && t[e] != '\n'; e++)
			;
		x.e = e;
		k = i;
		if (k + 3 < e && t[k] == '<') {
			for (k++, w = 0; k < e && t[k] >= '0' && t[k] <= '9'; k++)
				w = w * 10 + (u32)(t[k] - '0');
			if (k < e && t[k] == '>' && k > i + 1)
				x.lv = w & 7, k++;
			else
				k = i;
		}
		x.at = k;
		x.msg = k;
		if (k < e && t[k] == '[' && e - k > 4 && (t[k + 1] == ' ' || (t[k + 1] >= '0' && t[k + 1] <= '9'))) {
			for (w = f = 0, k++; k < e && t[k] != ']'; k++)
				if (t[k] >= '0' && t[k] <= '9' && f < 4)
					w = w * 10 + (u32)(t[k] - '0'), f += f > 0;
				else if (t[k] == '.')
					f = 1;
			if (k < e && f == 4) {
				x.ms = w;
				x.msg = kv_msg(t, k + 1, e);
				if (x.lv == 8)
					x.lv = 6;
			}
		}
		if (x.e > x.msg && t[x.e - 1] == '\r')
			x.e--;
		if (x.e > x.at || x.lv < 8) {
			if (m)
				m[n] = x;
			n++;
		}
		i = e + 1;
	}
	return n;
}

/* kind of every kernel line; crashes become groups */
static void lv_kinds(struct lview *v)
{
	const char *t = v->t;
	u32 i, k, last = 0;
	int open = 0, ended = 0, warn = 0;
	struct kg *g = v->g;
	for (i = 0; i < v->n; i++) {
		struct km *m = &v->m[i];
		int cut = at_(t, m->msg, m->e, "------------[ cut here"), h = cr_head(t, m), pan = at_(t, m->msg, m->e, "Kernel panic");
		m->k = m->lv < 4 ? LKE : m->lv == 4 ? LKW : LKN;
		if (open && m->ms != ~0u && last != ~0u && (m->ms > last + 2000 || m->ms + 1000 < last))
			open = 0;
		if (open && (cut || (h && !pan && ended)))      /* the next one */
			open = 0;
		if (open && pan && ended && warn && !HAS_("panic_on_warn"))
			open = 0;
		if (!open && (cut || h) && v->ng < GR_N) {
			open = 1;
			ended = warn = 0;
			g = &v->g[++v->ng];
			g->a = i;
			g->ms = m->ms;
			g->pan = 0;
			m->hd = (u8)h;
		} else if (!open || !(cut || h || cr_part(t, m)))
			continue;
		if (h && (pan || !v->m[g->a].hd)) {             /* the red ones: the first real line, and "Kernel panic" */
			m->hd = 1;
			if (!v->m[g->a].hd)
				v->m[g->a].hd = 2;              /* "cut here" was first: grey, the group has its red line */
		}
		if (h && at_(t, m->msg, m->e, "WARNING:"))
			warn = 1;
		m->k = LKC;
		m->g = (u8)v->ng;
		g->b = i;
		g->pan |= pan;
		last = m->ms;
		if (at_(t, m->msg, m->e, "---[ end"))
			ended = 1;
	}
	memset(v->cnt, 0, sizeof(v->cnt));
	v->cnt[0] = v->n;
	for (i = 0; i < v->n; i++) {
		struct km *m = &v->m[i];
		if (m->g && v->g[m->g].pan)
			m->k = LKP;
		if (m->k < LKC)
			v->cnt[1 + m->k]++;
	}
	for (k = 1; k <= v->ng; k++)
		v->cnt[v->g[k].pan ? 5 : 4]++;
}

/* ---------- the information box ---------- */
struct bx { const char *k; char v[RT(64)]; int c; };
static u32 word_(char *o, u32 cap, const char *t, u32 i, u32 e, const char *stop)       /* up to a letter of stop */
{
	u32 n = 0, k;
	for (; i < e && n + 1 < cap; i++) {
		for (k = 0; stop[k] && stop[k] != t[i]; k++)
			;
		if (stop[k])
			break;
		o[n++] = t[i] >= 32 && t[i] < 127 ? t[i] : '.';
	}
	o[n] = 0;
	return n;
}

static void lv_when(char *o, u32 n, u32 ms)
{
	if (ms < 120000)
		snprintf(o, n, "%u s after the start", ms / 1000);
	else if (ms < 7200000)
		snprintf(o, n, "%u min %u s after the start", ms / 60000, ms / 1000 % 60);
	else
		snprintf(o, n, "%u h %u min after the start", ms / 3600000, ms / 60000 % 60);
}

static const char *lv_what(struct lview *v, const struct kg *g)         /* 0 = nothing known about it: the kernel's own words */
{
	static const struct { const char *has, *say; } w[] = {
		{ "sysrq triggered crash", "A crash made on purpose (sysrq)" }, { "Attempted to kill init", "Android's first process stopped" }, { "Unable to mount root", "The system could not be opened" },
		{ "Out of memory", "No memory left" }, { "NULL pointer", 0 }, { "stack overflow", "A stack ran full" }, { "Insufficient stack", "A stack ran full" }, { "stack-protector", "A stack was damaged" },
		{ "soft lockup", "A processor was stuck" }, { "hard LOCKUP", "A processor was stuck" }, { "detected stalls", "A processor was stuck" }, { "self-detected stall", "A processor was stuck" },
		{ "Watchdog detected hard", "A processor was stuck" }, { "blocked for more than", "A process was stuck" }, { "SError", "The hardware reported an error" },
		{ "Unable to handle", "A wrong memory address was used" }, { "kernel BUG at", "The kernel stopped itself (BUG)" }, { "scheduling while atomic", "Kernel check failed" },
		{ "sleeping function called", "Kernel check failed" }, { "WARNING: CPU:", "Kernel check failed" } };
	const char *t = v->t;
	u32 i, k;
	int wr = 0;
	for (i = g->a; i <= g->b; i++)
		if (v->m[i].g && find_(t, v->m[i].msg, v->m[i].e, "WnR = 1") != ~0u)
			wr = 1;
	for (k = 0; k < sizeof(w) / sizeof(w[0]); k++)
		for (i = g->a; i <= g->b; i++)
			if (v->m[i].g && v->m[i].hd == 1 && find_(t, v->m[i].msg, v->m[i].e, w[k].has) != ~0u)
				return w[k].say ? w[k].say : wr ? "Write to an empty address" : "Read from an empty address";
	return 0;
}

static int lv_box(struct lview *v, int gi, struct bx *b)
{
	const struct kg *g = &v->g[gi];
	const char *t = v->t, *s = lv_what(v, g);
	char a[48], c[48], *p;
	u32 i, k, q, run = ~0u, pc = ~0u, tr1 = ~0u, red = g->a;
	int n = 0, tr0 = 0;
	for (i = g->a; i <= g->b; i++) {
		struct km *m = &v->m[i];
		if (m->g != gi)
			continue;
		if (m->hd == 1 && v->m[red].hd != 1)
			red = i;
		if (run == ~0u && at_(t, m->msg, m->e, "CPU: ") && HAS_("Comm: "))
			run = i;
		if (pc == ~0u && at_(t, m->msg, m->e, "pc : "))
			pc = i;
		if (at_(t, m->msg, m->e, "Call trace:"))
			tr0 = 1;
		else if (tr0 && tr1 == ~0u && HAS_("+0x") && !HAS_("dump_") && !HAS_("show_stack") && !HAS_(" panic+") && !HAS_("__warn") && !HAS_("report_bug") && !HAS_("die+"))
			tr1 = i;
	}
#define ROW_(K, C) (b[n].k = K, b[n].c = C, p = b[n].v, n++, p)
	ROW_("What", C_ITEM);
	if (s)
		snprintf(p, sizeof(b->v), "%s", tr(s));
	else {                                  /* not known: the kernel's own words */
		struct km *m = &v->m[red];
		i = m->msg;
		if (at_(t, i, m->e, "Kernel panic - not syncing: "))
			i += 28;
		word_(p, 47, t, i, m->e, "");
	}
	{                                       /* WARNING: ... at drivers/x/cam.c:412 cam_stop+0x88/0xa0 */
		struct km *m = &v->m[red];
		k = find_(t, m->msg, m->e, " at ");
		if (k != ~0u && (at_(t, m->msg, m->e, "WARNING:") || at_(t, m->msg, m->e, "kernel BUG at")) && (q = find_(t, k, m->e, ":")) != ~0u) {
			u32 z = q, ln = 0;
			while (z > k + 4 && t[z - 1] != '/')
				z--;
			word_(a, 24, t, z, q, "");
			for (q++; q < m->e && t[q] >= '0' && t[q] <= '9'; q++)
				ln = ln * 10 + (u32)(t[q] - '0');
			while (q < m->e && t[q] == ' ')
				q++;
			c[0] = 0;
			if (q < m->e && t[q] != '!')
				word_(c, 28, t, q, m->e, "+ ");
			ROW_("Where", C_ITEM);
			if (c[0])
				snprintf(p, sizeof(b->v), "%s, %s line %u", c, a, ln);
			else
				snprintf(p, sizeof(b->v), "%s line %u", a, ln);
		} else if (pc != ~0u || tr1 != ~0u) {
			m = &v->m[pc != ~0u ? pc : tr1];
			i = m->msg + (pc != ~0u ? 5 : 0);
			while (i < m->e && t[i] == ' ')
				i++;
			word_(a, 40, t, i, m->e, "+ ");
			k = find_(t, i, m->e, " [");
			c[0] = 0;
			if (k != ~0u)
				word_(c, 24, t, k + 2, m->e, "] ");
			ROW_("Where", C_ITEM);
			if (c[0])
				snprintf(p, sizeof(b->v), "%s, in %s", a, c);
			else
				(snprintf)(p, sizeof(b->v), "%s", a);
		}
	}
	if (run != ~0u) {
		struct km *m = &v->m[run];
		for (i = m->msg + 5, q = 0; i < m->e && t[i] >= '0' && t[i] <= '9'; i++)
			q = q * 10 + (u32)(t[i] - '0');
		k = find_(t, m->msg, m->e, "Comm: ") + 6;
		word_(a, 20, t, k, m->e, " ");
		ROW_("Running", C_ITEM);
		snprintf(p, sizeof(b->v), "%s on processor %u", a, q);
	}
	if (g->ms != ~0u) {
		ROW_("When", C_ITEM);
		lv_when(p, sizeof(b->v), g->ms);
	}
	if (g->pan) {
		for (i = 0; i < v->n; i++)
			if (at_(t, v->m[i].msg, v->m[i].e, "Linux version ")) {
				ROW_("Kernel", C_ITEM);
				word_(p, 47, t, v->m[i].msg + 14, v->m[i].e, " ");
				break;
			}
		for (i = g->a; i-- > 0;) {              /* the last warning or error before it, up to a minute */
			struct km *m = &v->m[i];
			if (g->ms == ~0u || m->ms == ~0u || m->ms > g->ms || g->ms - m->ms > 60000)
				break;
			if (m->k == LKW || m->k == LKE) {
				q = (g->ms - m->ms) / 1000;
				k = word_(a, 31, t, m->msg, m->e, "");
				if (m->e - m->msg > k)
					a[k - 1] = '.', a[k - 2] = '.';
				ROW_("Before", C_WARN);
				snprintf(p, sizeof(b->v), "%s (%u s earlier)", a, q);
				break;
			}
		}
	} else {
		u32 end = v->m[v->n - 1].ms;
		int stop = g->ms != ~0u && end != ~0u && end - g->ms < 3000;
		ROW_("Result", stop ? C_WARN : C_BATT);
		snprintf(p, sizeof(b->v), "%s", tr(stop ? "the log ends right after it" : "the phone kept going"));
	}
	return n;
}

static int box_h(struct lview *v, int g) { struct bx *b = malloc(8 * sizeof(*b)); int n = b ? lv_box(v, g, b) : 0; if (b) free(b); return n ? 72 + 44 * n + 26 : 0; }
static int box_draw(struct lview *v, int gi, int y)
{
	struct bx *b = malloc(8 * sizeof(*b));
	int n, i, h;
	char s[RT(32)];
	u32 k, no = 0;
	if (!b)
		return y;
	n = lv_box(v, gi, b);
	h = 72 + 44 * n;
	m_box(60, y, W - 120, h, C_FAIL);
	m_box(61, y + 1, W - 122, h - 2, C_FAIL);
	for (k = 1; k <= (u32)gi; k++)
		no += v->g[k].pan == v->g[gi].pan;
	if (v->g[gi].pan && v->cnt[5] < 2)
		m_text(LV_X, y + 16, "PANIC", 2, C_FAIL, 0);
	else {
		snprintf(s, sizeof(s), v->g[gi].pan ? "PANIC %u OF %u" : "CRASH %u OF %u", no, v->cnt[v->g[gi].pan ? 5 : 4]);
		(m_text)(LV_X, y + 16, s, 2, C_FAIL, 0);
	}
	for (i = 0; i < n; i++) {
		m_text(LV_X, y + 62 + 44 * i, b[i].k, 2, C_LABEL, 0);
		clip(260, y + 62 + 44 * i, b[i].v, 2, b[i].c, XR - 260);
	}
	free(b);
	return y + h + 26;
}

/* ---------- a view: its screen lines and pages ---------- */
static int lv_in(struct lview *v, const struct km *m, int tab)
{
	if (!tab)
		return 1;
	if (v->blog)
		return tab == 2 ? m->k == LKE : tab == 3 ? m->k == LKM : 0;
	return m->k == tab - 1;
}

static u32 lv_wrap(const char *t, const struct km *m, struct sl_ *o, u32 mi)
{
	u32 w = m->ms == ~0u ? LV_W : LV_W - LV_COL, i = m->msg, n = 0, k, l;
	do {
		l = m->e - i;
		if (l > w) {
			for (k = w; k > w / 2 && t[i + k] != ' '; k--)
				;
			l = t[i + k] == ' ' && k > w / 2 ? k : w;
		}
		if (o)
			o[n] = (struct sl_){ mi, i, (u8)l, !n, 0 };
		n++;
		i += l;
		while (i < m->e && t[i] == ' ')
			i++;
	} while (i < m->e);
	if (o)
		o[n - 1].last = 1;
	return n;
}

static int lv_build(struct lview *v)            /* 0 = done */
{
	u32 i, n = 0, a, g, room;
	free(v->s);
	free(v->p);
	v->p = 0;
	for (i = 0; i < v->n; i++)
		if (lv_in(v, &v->m[i], v->tab))
			n += lv_wrap(v->t, &v->m[i], 0, i);
	v->s = malloc((n + 1) * sizeof(*v->s));
	v->p = malloc((n / LV_ROWS + v->ng + 2) * sizeof(*v->p));
	if (!v->s || !v->p)
		return 1;
	for (i = v->ns = 0; i < v->n; i++)
		if (lv_in(v, &v->m[i], v->tab))
			v->ns += lv_wrap(v->t, &v->m[i], v->s + v->ns, i);
	for (a = v->np = 0; a < v->ns; v->np++) {
		struct lpg *p = &v->p[v->np];
		g = !v->blog && v->tab >= 4 ? v->m[v->s[a].m].g : 0;
		p->a = a;
		p->g = (u8)(g && (!a || v->m[v->s[a - 1].m].g != g) ? g : 0);
		room = LV_ROWS - (p->g ? (u32)(box_h(v, p->g) + PG_LINE - 1) / PG_LINE : 0);
		for (n = 0; a < v->ns && n < room && (!g || v->m[v->s[a].m].g == g); a++)
			n++;
		p->n = (u8)n;
	}
	if (!v->np)
		v->np = 1, v->p[0] = (struct lpg){ 0, 0, 0 };
	return 0;
}

static void lv_line(struct lview *v, int y, const struct sl_ *s)
{
	const struct km *m = &v->m[s->m];
	char b[60];
	u32 i, o = 0;
	int c = m->k == LKW ? C_WARN : m->k == LKE ? v->blog ? C_WARN : C_FAIL : m->k == LKM ? C_SUB : m->k == LKN ? C_ITEM : m->hd == 1 ? C_FAIL : C_INFO;
	if (c == C_WARN || c == C_FAIL)
		m_fill(60, y + 2, 8, s->last ? PG_LINE - 8 : PG_LINE, c);
	if (s->first && m->ms != ~0u) {
		for (i = m->at + 1; v->t[i] == ' '; i++)
			;
		for (; v->t[i] != ']' && o < 10; i++)
			b[o++] = v->t[i];
		b[o] = 0;
		(m_text)(LV_X, y, "[", 2, C_SOON, 0);
		(m_text)(LV_X + 16 + 8 * (10 - (int)o), y, b, 2, C_LABEL, 0);
		(m_text)(LV_X + 16 * 11, y, "]", 2, C_SOON, 0);
	}
	for (i = 0; i < s->n; i++) {
		char q = v->t[s->at + i];
		b[i] = q >= 32 && q < 127 ? q : q == '\t' ? ' ' : '.';
	}
	b[i] = 0;
	(m_text)(LV_X + (m->ms == ~0u ? 0 : LV_COL * 16), y, b, 2, c, 0);
}

static const int lv_c[2][6] = { { C_ITEM, C_ITEM, C_WARN, C_FAIL, C_FAIL, C_FAIL }, { C_ITEM, C_ITEM, C_WARN, C_SUB, 0, 0 } };
static void lv_tabs(struct lview *v)
{
	int i, w = (W - 120 - (v->nt - 1) * 12) / v->nt, x = 60, c, y = 322 + LV_DY(v);
	char s[16];
	for (i = 0; i < v->nt; i++, x += w + 12) {
		int on = i == v->tab;
		if (on)
			m_fill(x, y, w, 92, C_BLUE);
		else {
			m_fill(x, y, w, 92, C_BG);
			m_box(x, y, w, 92, C_FRAME);
		}
		c = on ? C_WHITE : v->cnt[i] ? lv_c[v->blog][i] : C_SOON;
		m_text(x + (w - tw(v->nm[i])) / 2, y + 8, v->nm[i], 2, c, 0);
		(snprintf)(s, sizeof(s), "%u", v->cnt[i]);
		(m_text)(x + (w - (int)slen(s) * 16) / 2, y + 48, s, 2, on ? C_WHITE : v->cnt[i] ? C_LABEL : C_SOON, 0);
		zadd(x, y, w, 92, on, 0, 0);
	}
}

static const char *lv_info(struct lview *v, char *b, u32 n)
{
	u32 c = v->cnt[v->tab];
	if (v->blog)
		return v->tab == 0 ? "Preloader + lk, every line" : v->tab == 2 ? "A good start has lines like these too" : "What Morpheus wrote";
	switch (v->tab) {
	case 0: return "Every line, nothing hidden";
	case 1: return "Only plain messages";
	case 4: return c ? "Something crashed, the phone kept going" : "No crash in this log";
	case 5: return c ? "The crash that stopped the phone" : "No panic in this log";
	}
	snprintf(b, n, v->tab == 2 ? c == 1 ? "%u warning" : "%u warnings" : c == 1 ? "%u error" : "%u errors", c);
	return b;
}

static void blog_steps(struct lview *v, int y);
static void blog_which(struct lview *v);
/* shows it until the user leaves; returns 1 = the other start's log is wanted (bootloader log) */
static int lv_show(struct lview *v, int end)
{
	u32 page_, k, i;
	int y, r = 0, steps;
	char s[RT(48)];
view:
	if (lv_build(v))
		return 0;
	page_ = end ? v->np - 1 : 0;
	end = 0;
	for (;;) {
		steps = v->blog && v->tab == 1;
		ui_top(v->crumb);
		if (TU())
			TU()->pager = TU()->tabs = 1;
		ui_foot(touch_on() ? "Tap: view   Swipe: page   Hold: more" : "POWER: next view   VOL: page   Hold: more");
		lv_tabs(v);                             /* first: a tap gives the number of its button */
		if (v->blog)
			blog_which(v);
		{
			const char *q = steps ? v->alt ? "The start before this one, step by step" : "This start, step by step" : lv_info(v, s, sizeof(s));
			m_text(XL, 434 + LV_DY(v), q, 2, C_LABEL, 0);
		}
		m_fill(60, 484 + LV_DY(v), W - 120, 3, C_FRAME);
		y = LV_Y + LV_DY(v);
		if (steps)
			blog_steps(v, y);
		else {
			struct lpg *p = &v->p[page_];
			if (p->g)
				y = box_draw(v, p->g, y);
			for (k = 0; k < p->n; k++)
				lv_line(v, y + (int)k * PG_LINE, &v->s[p->a + k]);
			if (!v->ns)
				m_text(XL, y, "Nothing here.", 2, C_LABEL, 0);
		}
		snprintf(s, sizeof(s), "page %u / %u", steps ? 1 : page_ + 1, steps ? 1 : v->np);
		m_text(XR - tw(s), 248, s, 2, C_LABEL, 0);
		m_flush();
		k = (u32)get_key();
		if (k == 0 && page_ && !steps)
			page_--;
		else if (k == 1 && page_ + 1 < v->np && !steps)
			page_++;
		else if (k == 2 && !TU())
			return 0;                               /* no RAM for the options: POWER leaves */
		else if (k == 2) {                              /* the next view with something in it */
			if (v->blog && v->has && v->tab == v->nt - 1)
				return 2;                       /* behind the last one: the other start */
			for (i = 0; i < (u32)v->nt; i++) {
				v->tab = (v->tab + 1) % v->nt;
				if (v->cnt[v->tab] || !v->tab)
					break;
			}
			goto view;
		} else if (k >= TK_TAB && k < TK_TAB + (u32)v->nt) {
			v->tab = (int)k - TK_TAB;
			goto view;
		} else if (v->blog && k >= TK_TAB + (u32)v->nt && k < TK_TAB + (u32)v->nt + 2) {
			if ((int)k - TK_TAB - v->nt != v->alt)
				return 1;
		} else if (k == TK_BACK)
			return 0;
		else if (k == TK_MORE) {
			struct ent o[7];
			i = 0;
			o[i++] = (struct ent){ "< Back", "Close this log", 0, 0 };
			o[i++] = (struct ent){ "Keep reading", "Back to the same page", 0, 1 };
			if (!v->blog && v->cnt[3])
				o[i++] = (struct ent){ "Next error", "Jumps to the next red line", 0, 2 };
			if (v->blog)
				o[i++] = v->alt ? (struct ent){ "This start", "What happened since the phone was switched on", 0, 3 } :
					 (struct ent){ "The start before this one", "The newest one the phone has saved", 0, 3 };
			if (!steps) {
				o[i++] = (struct ent){ "Go to the start", "First page", 0, 4 };
				o[i++] = (struct ent){ "Go to the end", "Last page", 0, 5 };
			}
			switch (ui_pick(v->blog ? "BOOTLOADER LOG  >  OPTIONS" : "KERNEL LOG  >  OPTIONS", o, (int)i, 1)) {
			case 0:
				return r;
			case 2:                                 /* the next page that has one; behind the last one: from the start again */
				if (v->tab != 0 && v->tab != 3) {
					v->tab = 0;
					if (lv_build(v))
						return 0;
					page_ = v->np - 1;
				}
				for (i = 1; i <= v->np; i++) {
					struct lpg *p = &v->p[(page_ + i) % v->np];
					for (k = 0; k < p->n && v->m[v->s[p->a + k].m].k != LKE && v->m[v->s[p->a + k].m].hd != 1; k++)
						;
					if (k < p->n)
						break;
				}
				if (i <= v->np)
					page_ = (page_ + i) % v->np;
				break;
			case 3:
				return 1;
			case 4:
				page_ = 0;
				break;
			case 5:
				page_ = v->np - 1;
				break;
			}
		}
	}
}

static struct lview *lv_open(const char *crumb, const char *t, u32 len)
{
	struct lview *v = malloc(sizeof(*v));
	if (!v)
		return 0;
	memset(v, 0, sizeof(*v));
	v->t = t;
	v->len = len;
	v->crumb = crumb;
	v->n = lv_cut(t, len, 0);
	v->m = malloc((v->n + 1) * sizeof(*v->m));
	if (!v->m) {
		free(v);
		return 0;
	}
	lv_cut(t, len, v->m);
	return v;
}
static void lv_close(struct lview *v)
{
	free(v->s);
	free(v->p);
	free(v->m);
	free(v);
}

static void kv_run(const char *crumb, const char *t, u32 len, int end)
{
	static const char *const nm[6] = { "ALL", "NORMAL", "WARN", "ERRORS", "CRASH", "PANIC" };
	struct lview *v = lv_open(crumb, t, len);
	if (!v)
		return;
	v->nt = 6;
	v->nm = nm;
	lv_kinds(v);
	v->tab = v->cnt[5] ? 5 : 0;             /* a panic opens by itself */
	lv_show(v, end && !v->tab);
	lv_close(v);
}
