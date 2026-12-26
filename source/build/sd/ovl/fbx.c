/* Fastboot screen, second part: target ROM, own writing with
 * read back, "save the old one", wrong file and erase questions, session log, safety switches, restart, flashing from the SD card, checksums and logs for
 * the PC. Included by dev.c in front of the screen itself. Replies to the PC are English: (snprintf), <= 59 letters. */

#define FL_N 64
struct fxl { u32 tod, ms, bytes; int tag; char t[48], why[60]; };       /* tag: T_OK_ ..., 9 = a note; tod: seconds of the day, ~0 = no clock */
struct fbx {
	u32 tgt;                                        /* the target ROM, 0 = the one in use */
	int sel;                                        /* chosen row of the first page */
	int chg, cab, sd;                               /* as shown: charger, card in the slot */
	u32 look;
	char sdt[24];
	struct fxl l[FL_N];
	u32 ln;
	/* a write */
	int ph;                                         /* 0 none, 1 saving, 2 writing, 3 comparing */
	int mine;                                       /* the last flash was ours */
	int save, chk, wait;                            /* wait: a question is open */
	u64 tot[4], done[4];
	u32 t0, last, info;
	u32 hold;                                       /* keep the bars on the screen until then */
	char show[48], what[64], sub[64];     /* what / sub: the card's text after our own work */
	int col;
	char err[96];
	/* undo */
	int un;
	u32 un_rom;
	u64 un_size;
	char un_part[40], un_show[24], un_n83[12], un_tm[8];
	u32 er_t;                                       /* userdata was allowed: metadata of the same `fastboot -w` too */
	struct pgs pg;
};
static int fb_draw(struct fbram *r, int what);

#define SF_NOCHK 4                      /* cfg.show, bits 2..5; 0 = the defaults */
#define SF_SAVE 8
#define SF_NOASK 16
#define SF_NOWARN 32
static int sf(int b) { struct cfgram *r = CR(); return r ? r->c.show & b : 0; }

/* ---------- drawing outside of an event: x28 and lk's colours, once ---------- */
struct fxin { u64 keep; int ok; };
static void fx_in(struct fbram *r, struct fxin *s)
{
	struct tui *u = TU();
	__asm__ volatile("mov %0, x28" : "=r"(s->keep));
	__asm__ volatile("mov x28, %0" ::"r"(r->st));
	s->ok = 1;
	if (!r->in) {
		s->ok = !!m_gsetup();
		if (s->ok) {
			if (u && !u->bb) {
				anim_begin(r->st);
				*(const char **)(r->st + B_ROMN) = r->romn;
				*(const char **)(r->st + B_DESC(ROMSEL)) = r->roms;
				m_info();
			} else if (u)
				draw_to(u, u->bb);
			th_apply();
		}
	}
	if (s->ok)
		r->in++;
}
static void fx_out(struct fbram *r, struct fxin *s)
{
	if (s->ok && !--r->in)
		m_grestore();
	__asm__ volatile("mov x28, %0" ::"r"(s->keep));
}

/* ---------- names ---------- */
static u32 fx_act(void) { return CR() && CR()->act ? CR()->act : 1; }
static int fx_other(struct fbx *x) { return x->tgt && x->tgt != fx_act(); }
static void fx_name(struct fbx *x, char *o) { rom_name(o, x->tgt ? x->tgt : fx_act()); }

/* "boot_a", "super" -> number in fm_base, *slot 'a', 'b' or 0; -1 = no part of a ROM */
static int fx_base(const char *p, char *slot)
{
	u32 b, n = slen(p);
	*slot = 0;
	for (b = 0; b < NBASE; b++) {
		u32 k = slen(fm_base[b]);
		if (n < k || neq(p, fm_base[b], k))
			continue;
		if (n == k)
			return (int)b;
		if (b < FM_SLOTTED && n == k + 2 && p[k] == '_' && (p[k + 1] == 'a' || p[k + 1] == 'b')) {
			*slot = p[k + 1];
			return (int)b;
		}
	}
	return -1;
}

/* the partition of the target ROM; 0 = ok, else why not (for the PC) */
static const char *fx_part(struct fbx *x, int b, char slot, const char *want, char *nm, u64 *by)
{
	struct gpt *g;
	struct rom *r;
	const char *e = 0;
	if (!fx_other(x)) {
		(snprintf)(nm, 40, "%s", want);
		*by = part_size(nm);
		return *by ? 0 : "no partition with this name";
	}
	if (slot == 'b') {
		(snprintf)(x->err, sizeof(x->err), "ROM %u has slot a only", x->tgt);
		return x->err;
	}
	g = malloc(sizeof(*g));
	if (!g)
		return "out of memory";
	if (gpt_open(g))
		e = "the partition table has a problem: oem rom list";
	else if (!(r = rom_get(g, x->tgt)) || rom_part(g, r, b, nm, by) < 0 || !*by) {
		(snprintf)(x->err, sizeof(x->err), "ROM %u has no %s", x->tgt, fm_base[b]);
		e = x->err;
	}
	gpt_close(g);
	free(g);
	return e;
}

/* `fastboot fetch` asks for the size first: lk's list gets the target's sizes (names stay) */
struct fvar { struct fvar *next; const char *name; char *val; };
static void fx_sizes(struct fbx *x)
{
	struct fvar *v;
	for (v = *(struct fvar *volatile *)(0xffff000050f00000UL + FB_VARS); v; v = v->next) {
		char s, nm[40], *o;
		int b;
		u64 by = 0;
		if (!v->name || neq(v->name, "partition-size:", 15))
			continue;
		b = fx_base(v->name + 15, &s);
		if (b < 0 || s == 'b' || b == 7 || b == B_DATA)
			continue;
		if (fx_part(x, b, s, v->name + 15, nm, &by) || !(o = malloc(20)))
			continue;
		(snprintf)(o, 20, "%llx", (unsigned long long)by);
		v->val = o;                             /* the old text stays: lk frees only what the list points at */
	}
}

/* ---------- session log ---------- */
static struct fxl *fx_log(struct fbx *x, int tag, const char *t)
{
	struct fxl *l = &x->l[x->ln++ % FL_N];
	struct ct c;
	memset(l, 0, sizeof(*l));
	l->tag = tag;
	l->tod = now_local(&c) ? (u32)(c.h * 3600 + c.mi * 60 + c.s) : ~0u;
	(snprintf)(l->t, sizeof(l->t), "%s", t);
	return l;
}

static void fx_count(struct fbx *x, u32 *ok, u32 *bad)
{
	u32 i, n = x->ln > FL_N ? FL_N : x->ln;
	*ok = *bad = 0;
	for (i = 0; i < n; i++) {
		*ok += x->l[i].tag == T_OK_;
		*bad += x->l[i].tag == T_FAIL_;
	}
}

static void fx_tod(char *o, u32 t)
{
	if (t == ~0u)
		(snprintf)(o, 12, "--:--:--");
	else
		(snprintf)(o, 12, "%02u:%02u:%02u", t / 3600, t / 60 % 60, t % 60);
}

/* ---------- the SD card for a moment ---------- */
static const char *fx_card(struct vol *v, u8 **sec)
{
	u32 mb;
	char msg[96];
	*sec = 0;
	if (!sd_present())
		return "no SD card in the phone";
	if (vol_now())
		return "the SD card is in use";
	*sec = malloc(4096);
	if (!*sec)
		return "out of memory";
	if ((!sd_ison() && sd_start(&mb, msg)) || vol_open(v, *sec)) {
		sd_hw_off();
		free(*sec);
		*sec = 0;
		return "the SD card can't be used";
	}
	return 0;
}
static void fx_cardoff(struct vol *v, u8 *sec)
{
	vol_close(v);
	sd_hw_off();
	free(sec);
}

static void fx_sdtext(struct fbx *x)            /* "15.9 GB free" */
{
	struct vol v;
	u8 *sec, *b;
	const char *e;
	u32 f;
	char sz[16];
	if (vol_now())
		return;
	x->sd = sd_present();
	e = fx_card(&v, &sec);
	if (e) {
		snprintf(x->sdt, sizeof(x->sdt), x->sd ? "not readable" : "none");
		return;
	}
	b = malloc(256u << 10);
	f = b ? fat_free(&v.f, v.dev, b, 256u << 10) : ~0u;
	free(b);
	if (f == ~0u)
		snprintf(x->sdt, sizeof(x->sdt), "?");
	else {
		size_txt(sz, (u64)f * v.f.spc * 512);
		snprintf(x->sdt, sizeof(x->sdt), "%s free", sz);
	}
	fx_cardoff(&v, sec);
}

/* a folder of MORPHEUS/, made when it is missing. 0 = ok */
static int fx_dir(struct vol *v, const char *n83, const char *name, clus_t *dir)
{
	clus_t m;
	struct dent d;
	if (dir_morpheus(v, &m, 1))
		return -1;
	if (dir_find(v, m, n83, &d))
		return dir_mkdir(v, m, n83, name, dir);
	*dir = d.clus;
	return !(d.attr & 0x10);
}

/* ---------- what kind of file is it? ---------- */
enum { KF_BOOT, KF_INIT, KF_VB, KF_DTBO, KF_VBM, KF_SUPER, KF_LK, KF_UNK, KF_ZERO };
static const char *const kf_name[] = { "boot image", "init_boot image", "vendor_boot image", "dtbo image", "vbmeta image", "super image", "lk image", "unknown file", "empty file" };
static int fx_need(int b) { return b <= 3 ? b : b < FM_SLOTTED ? KF_VBM : b == B_SUPER ? KF_SUPER : KF_UNK; }
static int fx_sparse(const u8 *d, u32 n) { return n >= 28 && g32le(d) == 0xed26ff3a; }

static int fx_kind(const u8 *d, u32 n, u64 size)               /* n: bytes at d, size: of the whole file */
{
	u32 i;
	if (fx_sparse(d, n)) {
		u32 h = d[8] | d[9] << 8, c = d[10] | d[11] << 8;
		if ((u64)g32le(d + 12) * g32le(d + 16) > (256ull << 20))
			return KF_SUPER;                /* nothing else is that big; its later pieces start with "don't care" */
		if (h < 28 || c < 12 || h + c + 64 > n)
			return KF_UNK;
		i = d[h] | d[h + 1] << 8;
		if (i == 0xcac3)
			return KF_ZERO;
		if (i == 0xcac2)
			return g32le(d + h + c) ? KF_UNK : KF_ZERO;
		d += h + c;
		n -= h + c;
	}
	if (n < 64)
		return KF_UNK;
	if (!neq(d, "ANDROID!", 8))
		return g32le(d + 40) >= 3 && g32le(d + 40) < 16 && !g32le(d + 8) ? KF_INIT : KF_BOOT;
	if (!neq(d, "VNDRBOOT", 8))
		return KF_VB;
	if (!neq(d, "AVB0", 4))
		return KF_VBM;
	if (g32le(d) == 0x1eabb7d7)
		return KF_DTBO;
	if (g32le(d) == 0x58881688)
		return KF_LK;
	for (i = 0; i < n && i < 4096 && !d[i]; i++)
		;
	if (i == n || i == 4096)
		return n >= 4100 && g32le(d + 4096) == 0x616c4467 ? KF_SUPER : KF_ZERO;
	(void)size;
	return KF_UNK;
}

/* ---------- questions; pc: a command waits on the PC (a line every 10 s, no answer in 60 s = no) ---------- */
static int fx_ask(struct fbram *r, const char *title, const char *const *l, const u8 *c, int n, const char *yes, int pc)
{
	struct fxin s;
	struct tui *u = TU();
	int a;
	if (!r->tinit) {
		r->tinit = 1;
		touch_begin();
	}
	fx_in(r, &s);
	if (!s.ok || !u) {
		fx_out(r, &s);
		return 1;                               /* no display: as before */
	}
	if (pc) {
		r->x->wait = 1;
		fb_draw(r, 0);
		u->ev = (void *)1;
		u->uev = 0;
		u->askt = u->askn = cur_ms();
	}
	a = ui_ask_c(title, l, c, n, yes, 2);
	if (pc) {
		if (u->uev)
			fx_log(r->x, 9, "no answer in 60 seconds");
		u->ev = 0;
		u->uev = 0;
		r->x->wait = 0;
		wait_release();
	}
	fx_out(r, &s);
	return a == 1;
}

/* 1 = go on. src: "The PC wants to flash boot_a." or the file's name */
static int fx_warn(struct fbram *r, const char *src, const char *part, int need, int kind, int pc)
{
	char b[RT(48)], c[RT(48)];
	const char *l[4] = { src, b, c, "A ROM with a wrong file does not start." };
	static const u8 col[4] = { 0, C_WARN, C_WARN, 0 };
	if (kind == need || kind == KF_ZERO || need == KF_UNK || sf(SF_NOWARN))
		return 1;
	if (kind == KF_UNK)
		snprintf(b, sizeof(b), "The kind of this file is unknown.");
	else
		snprintf(b, sizeof(b), "The file is a %s.", kf_name[kind]);
	snprintf(c, sizeof(c), "%s needs: %s.", part, kf_name[need]);
	return fx_ask(r, "Wrong file?", l, col, 4, "Write anyway", pc);
}

/* ---------- writing ---------- */
static void fx_step(struct fbram *r, u32 n)     /* n more bytes of the step that runs */
{
	struct fbx *x = r->x;
	u32 now = cur_ms();
	x->done[x->ph] += n;
	wdt_kick();
	if (now - x->last < 200 && x->done[x->ph] < x->tot[x->ph])
		return;
	fb_draw(r, x->last ? 3 : 0);                    /* the first one draws the whole page */
	x->last = now;
	if (r->run && now - x->info > 8000) {           /* the PC sees it is alive */
		char t[64];
		x->info = now;
		(snprintf)(t, sizeof(t), "%s: %u of %u MB", x->ph == 1 ? "saving" : x->ph == 2 ? "writing" : "comparing", (u32)(x->done[x->ph] >> 20), (u32)(x->tot[x->ph] >> 20));
		fastboot_info(t);
	}
}
static void fx_phase(struct fbx *x, int ph) { x->ph = ph; x->t0 = cur_ms(); x->last = 0; }

/* write (cmp 0) or read back and compare (cmp 1) n bytes at off; s 0 = v again and again */
static const char *fx_io(struct fbram *r, void *dev, u8 *wb, u64 off, const u8 *s, u32 v, u64 n, int cmp)
{
	struct fbx *x = r->x;
	u32 k, i, filled = 0;
	for (; n; n -= k, off += k) {
		k = n < FCH ? (u32)n : FCH;
		if (s) {
			memcpy(wb, s, k);
			s += k;
		} else if (!filled) {
			for (i = 0; i < FCH / 4; i++)
				((u32 *)wb)[i] = v;
			filled = 1;
		}
		if (!cmp) {
			if (bio_write(dev, wb, off, k) != (long)k) {
				(snprintf)(x->err, sizeof(x->err), "write failed at %u MB", (u32)(off >> 20));
				return x->err;
			}
		} else {
			if (bio_read(dev, wb + FCH, off, k) != (long)k) {
				(snprintf)(x->err, sizeof(x->err), "read back failed at %u MB", (u32)(off >> 20));
				return x->err;
			}
			if (neq(wb, wb + FCH, k)) {
				(snprintf)(x->err, sizeof(x->err), "read back differs at %u MB: flash it again", (u32)(off >> 20));
				return x->err;
			}
		}
		fx_step(r, k);
	}
	return 0;
}

/* what: 0 only look (*full = size on the phone, *data = bytes to write), 1 write, 2 compare */
static const char *fx_walk(struct fbram *r, void *dev, u8 *wb, const u8 *d, u32 n, int what, u64 *full, u64 *data)
{
	u32 hs, cs, bs, nc, i, at;
	u64 off = 0;
	const char *e = 0;
	if (!fx_sparse(d, n)) {
		*full = *data = n;
		return what ? fx_io(r, dev, wb, 0, d, 0, n, what == 2) : 0;
	}
	hs = d[8] | d[9] << 8;
	cs = d[10] | d[11] << 8;
	bs = g32le(d + 12);
	nc = g32le(d + 20);
	if (hs < 28 || cs < 12 || !bs || bs % 4 || bs > FCH || hs > n)
		return "bad sparse file";
	if (!what)
		*data = 0;
	for (i = 0, at = hs; i < nc && !e; i++) {
		u32 t, body;
		u64 by;
		if (n - at < cs)
			return "bad sparse file: cut short";
		t = d[at] | d[at + 1] << 8;
		by = (u64)g32le(d + at + 4) * bs;
		at += cs;
		body = t == 0xcac1 ? (by > n ? n + 1 : (u32)by) : t == 0xcac2 || t == 0xcac4 ? 4 : 0;
		if (t < 0xcac1 || t > 0xcac4)
			return "bad sparse file";
		if (body > n - at)
			return "bad sparse file: cut short";
		if (t == 0xcac1 || t == 0xcac2) {
			if (!what)
				*data += by;
			else
				e = fx_io(r, dev, wb, off, t == 0xcac1 ? d + at : 0, t == 0xcac2 ? g32le(d + at) : 0, by, what == 2);
		}
		at += body;
		if (t != 0xcac4)
			off += by;
	}
	if (!what)
		*full = off;
	return e;
}

/* the partition as it is now -> MORPHEUS/OLD on the card, read back */
static const char *fx_save(struct fbram *r, const char *part, const char *show, u32 rom, int b, u64 size, struct vol *use)
{
	struct fbx *x = r->x;
	struct vol own, *v = use ? use : &own;
	u8 *sec = 0, *wb = malloc(2 * FCH);
	void *dev = bio_open_by_label(part);
	const char *e = !wb ? "out of memory" : !dev ? "no partition with this name" : use ? 0 : fx_card(&own, &sec);
	char name[40];
	clus_t dir, first = 0;
	struct dent d;
	struct fcur fc;
	struct ct c;
	u32 clb, k, lba, got;
	u64 off;
	x->un = 0;
	if (e)
		goto out;
	clb = v->f.spc * 512;
	(snprintf)(x->un_n83, sizeof(x->un_n83), "R%uP%u    IMG", rom, (u32)b);
	(snprintf)(name, sizeof(name), "rom%u_%s.img", rom, show);
	e = "SD card write failed";
	if (fx_dir(v, "OLD        ", "OLD", &dir) || (!dir_find(v, dir, x->un_n83, &d) && (dir_del(v, &d) || (d.clus && fat_free_chain(v, d.clus)))))
		goto close;
	if (fat_alloc(v, (u32)((size + clb - 1) / clb), &first)) {
		e = "the SD card is full";
		goto close;
	}
	fc_start(v, &fc, first);
	for (off = 0; off < size; off += got) {
		k = fc_next(&fc, FCH, &lba);
		if (!k)
			goto close;
		got = size - off < k ? (u32)(size - off) : k;
		if (bio_read(dev, wb, off, got) != (long)got) {
			e = "the old one can't be read";
			goto close;
		}
		if (v_wr(v, lba, wb, (got + 511) / 512) || v_rd(v, lba, wb + FCH, (got + 511) / 512) || neq(wb, wb + FCH, got))
			goto close;
		fx_step(r, got);
	}
	if (dir_add(v, dir, x->un_n83, name, first, size, 0x20) || fat_flush(v))
		goto close;
	e = 0;
	x->un = 1;
	x->un_rom = rom;
	x->un_size = size;
	(snprintf)(x->un_part, sizeof(x->un_part), "%s", part);
	(snprintf)(x->un_show, sizeof(x->un_show), "%s", show);
	if (now_local(&c))
		(snprintf)(x->un_tm, sizeof(x->un_tm), "%02u:%02u", c.h, c.mi);
	else
		x->un_tm[0] = 0;
close:
	if (e && first)
		fat_free_chain(v, first), fat_flush(v);
	if (!use)
		fx_cardoff(v, sec);
out:
	if (dev)
		bio_close(dev);
	free(wb);
	return e;
}

/* n bytes at d (raw or sparse) into a partition: save the old one, write, compare. 0 = done */
static const char *fx_write(struct fbram *r, const char *part, const char *show, u32 rom, int b, const u8 *d, u32 n, u64 size, int save, struct vol *use)
{
	struct fbx *x = r->x;
	void *dev;
	u8 *wb;
	u64 full, data;
	const char *e = fx_walk(r, 0, 0, d, n, 0, &full, &data);
	if (e)
		return e;
	if (full > size) {
		(snprintf)(x->err, sizeof(x->err), "file is %u MB, %s holds %u MB", (u32)((full + 0xfffff) >> 20), show, (u32)(size >> 20));
		return x->err;
	}
	(snprintf)(x->show, sizeof(x->show), "%s", show);
	x->save = save && b < FM_SLOTTED && size <= (128u << 20);
	x->chk = !sf(SF_NOCHK) || !r->run;
	x->tot[1] = size;
	x->tot[2] = x->tot[3] = data;
	x->done[1] = x->done[2] = x->done[3] = 0;
	x->info = cur_ms();
	if (x->save) {
		fx_phase(x, 1);
		e = fx_save(r, part, show, rom, b, size, use);
		if (e) {
			char t[64];
			(snprintf)(t, sizeof(t), "not written: %s", e);
			(snprintf)(x->err, sizeof(x->err), "%s", t);
			x->ph = 0;
			return x->err;
		}
	}
	dev = bio_open_by_label(part);
	wb = malloc(2 * FCH);
	fx_phase(x, 2);
	e = !dev ? "no partition with this name" : !wb ? "out of memory" : fx_walk(r, dev, wb, d, n, 1, &full, &data);
	if (!e && x->chk) {
		fx_phase(x, 3);
		e = fx_walk(r, dev, wb, d, n, 2, &full, &data);
	}
	free(wb);
	if (dev)
		bio_close(dev);
	x->mine = !e;
	return e;
}

static void fx_result(struct fbram *r, const char *e, const char *show, u32 rom)      /* the card's text */
{
	struct fbx *x = r->x;
	char nm[RN(8)];
	x->ph = 0;
	x->hold = 0;
	rom_name(nm, rom);
	if (e) {
		x->what[0] = 0;
		return;
	}
	if (rom != fx_act())
		snprintf(x->what, sizeof(x->what), "%s of %s written", show, nm);
	else
		snprintf(x->what, sizeof(x->what), "%s written", show);
	snprintf(x->sub, sizeof(x->sub), x->chk ? "Read back: every byte is right" : "Not compared: the check is off");
	x->col = x->chk ? C_BATT : C_WARN;
}

/* ---------- commands: 1 = answered here, 0 = lk's own handler goes on ---------- */
static int fx_no(const char *why) { lang_on(0); fastboot_fail(why); lang_on(1); return 1; }

static int fx_lk(const char *a) { return !neq(a, "lk", 2) || !neq(a, "pre", 3); }

static int fx_flash(struct fbram *r, const char *a)
{
	struct fbx *x = r->x;
	const u8 *d = (const u8 *)LKG64(DL_BASE);
	u32 n = LKG(DL_SIZE), rom = x->tgt ? x->tgt : fx_act();
	char slot, nm[40], q[RT(48)], show[24];
	const char *e;
	u64 by = 0;
	int b, k;
	if (fx_lk(a)) {                                 /* lk / preloader: only without the eFuse call */
		const u32 *w = (const u32 *)d;
		if (a[0] == 'l' && n > NOBLOW_FILE + 4 && w[0] == 0x58881688u && w[NOBLOW_FILE / 4] == 0xd503201fu)
			return 0;                       /* an lk container whose eFuse call is the Morpheus nop */
		if (r->allow_lk) {
			r->allow_lk = 0;
			return 0;
		}
		snprintf(r->part, sizeof(r->part), "%s", a);
		r->refused = 1;
		r->run = 0;
		return fx_no("this lk can burn the eFuse: see allow-lk");
	}
	b = fx_base(a, &slot);
	if (fx_other(x) && b < 0 && neq(a, "logo", 4)) {
		(snprintf)(x->err, sizeof(x->err), "ROM %u is the target: this one is not part of a ROM", x->tgt);
		return fx_no(x->err);
	}
	if (fx_other(x) && (b == B_DATA || b == 7)) {
		(snprintf)(x->err, sizeof(x->err), "ROM %u is the target: only Main's data can go here", x->tgt);
		return fx_no(x->err);
	}
	if (b < 0 || b == B_DATA || b == 7) {
		void *dev = bio_open_by_label(a);
		if (!dev)
			dev = bio_open(a);
		if (dev)
			bio_close(dev);
		else if (neq(a, "gpt", 4) && neq(a, "auth_cert", 10) && neq(a, "partition", 9))
			return fx_no("no partition with this name");
		return 0;
	}
	e = fx_part(x, b, slot, a, nm, &by);
	if (e)
		return fx_no(e);
	if (!d || !n)
		return fx_no("no file was sent");
	if (b < FM_SLOTTED)
		(snprintf)(show, sizeof(show), "%s_%c", fm_base[b], slot ? slot : 'a');
	else
		(snprintf)(show, sizeof(show), "%s", fm_base[b]);
	k = fx_kind(d, n, n);
	snprintf(q, sizeof(q), "The PC wants to flash %s.", show);
	if (!fx_warn(r, q, show, fx_need(b), k, 1)) {
		if (k == KF_UNK)
			(snprintf)(x->err, sizeof(x->err), "not a %s: unknown kind of file", kf_name[fx_need(b)]);
		else
			(snprintf)(x->err, sizeof(x->err), "not a %s: this is a %s", kf_name[fx_need(b)], kf_name[k]);
		return fx_no(x->err);
	}
	e = fx_write(r, nm, show, rom, b, d, n, by, !!sf(SF_SAVE), 0);
	fx_result(r, e, show, rom);
	if (e)
		return fx_no(e);
	lang_on(0);
	fastboot_okay("");
	lang_on(1);
	return 1;
}

static int fx_erase(struct fbram *r, const char *a)
{
	struct fbx *x = r->x;
	char t[RT(48)], nm[RN(8)], slot;
	const char *l[3] = { t, "All apps, photos and files are gone.", "No answer in 60 seconds = not erased." };
	static const u8 col[3] = { 0, C_FAIL, 0 };
	void *dev;
	int b = fx_base(a, &slot);
	if (fx_other(x)) {
		(snprintf)(x->err, sizeof(x->err), "ROM %u is the target: erase is for the ROM in use only", x->tgt);
		return fx_no(x->err);
	}
	dev = bio_open_by_label(a);
	if (!dev)
		return fx_no("no partition with this name");
	bio_close(dev);
	if (sf(SF_NOASK))
		return 0;
	if (b == 7 && x->er_t && cur_ms() - x->er_t < 30000)
		return 0;
	rom_name(nm, fx_act());
	snprintf(t, sizeof(t), "The PC wants to erase %s of %s.", a, nm);
	if (b != B_DATA && b != 7)
		l[1] = "What is in it can not be brought back.";
	{
		char ti[64];
		snprintf(ti, sizeof(ti), "Erase %s?", a);
		if (!fx_ask(r, ti, l, col, 3, "Erase", 1))
			return fx_no("refused on the phone");
	}
	x->er_t = b == B_DATA ? cur_ms() | 1 : 0;
	return 0;
}

/* fetch:<name>[:offset[:size]]: the name in lk's command buffer (64 letters) becomes the target's */
static int fx_fetch(struct fbram *r, char *a)
{
	struct fbx *x = r->x;
	char nm[40], slot, rest[40];
	const char *e;
	u64 by = 0;
	u32 k = 0;
	int b;
	if (!fx_other(x))
		return 0;
	while (a[k] && a[k] != ':')
		k++;
	if (k >= sizeof(nm) || slen(a + k) >= sizeof(rest))
		return 0;
	memcpy(nm, a, k);
	nm[k] = 0;
	b = fx_base(nm, &slot);
	if (b < 0)
		return 0;                               /* shared by every ROM */
	if (b == B_DATA || b == 7) {
		(snprintf)(x->err, sizeof(x->err), "ROM %u is the target: its data is not copied", x->tgt);
		return fx_no(x->err);
	}
	(snprintf)(rest, sizeof(rest), "%s", a + k);
	e = fx_part(x, b, slot, nm, nm, &by);
	if (e)
		return fx_no(e);
	if (slen(nm) + slen(rest) > 56)
		return fx_no("this name is too long");
	(snprintf)(a, 58, "%s%s", nm, rest);
	return 0;
}

/* ---------- pages (inside the wait for USB: a command that comes in closes them) ---------- */
static void fx_target(struct fbram *r)
{
	struct fbx *x = r->x;
	struct gpt *g = malloc(sizeof(*g));
	struct pgs *p;
	char t[RT(48)], nm[RN(8)], ex[RT(48)];
	u32 i, act = fx_act();
	int id;
	if (!g)
		return;
	if (gpt_open(g)) {
		gpt_msg("Target ROM", g);
		goto out;
	}
	p = pg_new();
	if (!p)
		goto out;
	ptitle(p, "Where should flashed files go?", C_WHITE);
	prow(p, "< Back", 0, 0, 0);
	ex[0] = 0;
	for (i = 0; i < g->nrom; i++) {
		struct rom *m = &g->rom[i];
		u32 v = m->state == R_READY ? rom_andr(g, m) : 0;
		int on = m->num == (x->tgt ? x->tgt : act);
		struct pe *e;
		rom_name(nm, m->num);
		if (m->state != R_READY)
			snprintf(t, sizeof(t), m->state == R_EMPTY ? "Empty" : "Incomplete");
		else if (m->num == act)
			snprintf(t, sizeof(t), v ? "Android %u, slot %s. The ROM in use" : "The ROM in use", v, slot_suffix() + 1);
		else
			snprintf(t, sizeof(t), v ? "Android %u, slot a" : "Slot a", v);
		e = prow(p, pcpy(p, nm), pcpy(p, t), on ? "TARGET" : "", (int)m->num);
		e->grey = m->state == R_BAD;
		if (!ex[0] && m->num != act && m->state != R_BAD)
			snprintf(ex, sizeof(ex), "Example: with %s as the target,", nm);
	}
	prule(p);
	if (ex[0]) {
		ptext(p, pcpy(p, ex), C_ITEM);
		ptext(p, "  fastboot flash boot_a boot.img", C_SUB);
		ptext(p, "writes the boot file of that ROM only.", C_ITEM);
	} else
		ptext(p, "This phone has one ROM.", C_ITEM);
	ptext(p, "", C_ITEM);
	ptext(p, "Changes with the target:", C_LABEL);
	ptext(p, "boot, init_boot, vendor_boot, dtbo, vbmeta, super", C_ITEM);
	ptext(p, "fetch copies from the target too.", C_ITEM);
	ptext(p, "", C_ITEM);
	ptext(p, "Always the same for every ROM:", C_LABEL);
	ptext(p, "logo, and Morpheus itself (lk)", C_ITEM);
	ptext(p, "", C_ITEM);
	ptext(p, "This does not switch the ROM that starts.", C_WARN);
	ptext(p, "It goes back to the ROM in use when you leave", C_WARN);
	ptext(p, "fastboot.", C_WARN);
	id = pg_run("FASTBOOT  >  TARGET ROM", p, (int)(x->tgt ? x->tgt : act));
	free(p);
	if (id && (u32)id != (x->tgt ? x->tgt : act)) {
		x->tgt = (u32)id == act ? 0 : (u32)id;
		x->what[0] = 0;
		rom_name(nm, (u32)id);
		(snprintf)(t, sizeof(t), "target changed to %s", nm);
		fx_log(x, 9, t);
		fx_sizes(x);
	}
out:
	gpt_close(g);
	free(g);
}

static const char *fx_logsave(struct fbx *x, char *name)
{
	struct vol v;
	u8 *sec;
	clus_t dir;
	struct dent d;
	char n83[12], tm[12], *b = malloc(FL_N * 140 + 256);
	u32 i, n = 0, first = x->ln > FL_N ? x->ln - FL_N : 0, max = FL_N * 140 + 256, num, ok, bad;
	const char *e = b ? fx_card(&v, &sec) : "out of memory";
	struct ct c;
	static const char *const tg[] = { "OK  ", "WARN", "FAIL", "INFO", ".." };
	if (e) {
		free(b);
		return e;
	}
	fx_count(x, &ok, &bad);
	n = (u32)(snprintf)(b, max, "Morpheus " VER_NO " fastboot session\r\n");
	if (now_local(&c))
		n += (u32)(snprintf)(b + n, max - n, "%04d-%02u-%02u, time zone %d min\r\n", c.y, c.mo, c.d, CR() ? CR()->c.tz : 0);
	n += (u32)(snprintf)(b + n, max - n, "%u OK, %u failed\r\n\r\n", ok, bad);
	for (i = first; i < x->ln; i++) {
		struct fxl *l = &x->l[i % FL_N];
		fx_tod(tm, l->tod);
		n += (u32)(snprintf)(b + n, max - n, "%s  %s  %s", tm, l->tag < 5 ? tg[l->tag] : "--  ", l->t);
		if (l->tag < 3)
			n += (u32)(snprintf)(b + n, max - n, "  %u.%u s", l->ms / 1000, l->ms % 1000 / 100);
		n += (u32)(snprintf)(b + n, max - n, l->why[0] ? "\r\n          %s\r\n" : "\r\n", l->why);
	}
	e = kl_dir(&v, &dir);
	for (num = 1; !e && num < 1000000; num++) {
		kl_n83(n83, name, num, "F");
		if (dir_find(&v, dir, n83, &d))
			break;
	}
	if (!e)
		e = kl_file(&v, dir, n83, name, b, n);
	fx_cardoff(&v, sec);
	free(b);
	return e;
}

#define FX_LROWS 34
static void fx_logpage(struct fbram *r)
{
	struct fbx *x = r->x;
	struct pgs *p = &x->pg;
	u32 have = x->ln > FL_N ? FL_N : x->ln, page = 0, pages, i, n, ok, bad;
	char t[64], tm[12];
	int k, y, sel = 1, rows, old;
	for (i = x->ln - have, n = 0; i < x->ln; i++)
		n += x->l[i % FL_N].why[0] ? 2 : 1;
	pages = (n + FX_LROWS - 1) / FX_LROWS;
	if (!pages)
		pages = 1;
	page = pages - 1;                               /* the newest lines */
	for (;;) {
		memset(p, 0, sizeof(*p));
		prow(p, "< Back", 0, 0, 0);
		prow(p, "Save to the SD card", "MORPHEUS/LOGS, as a text file", 0, 1);
		if (pages > 1)
			prow(p, "Next page", 0, 0, 2);
		rows = p->n;
		y = ui_top("FASTBOOT  >  SESSION LOG");
		(snprintf)(tm, sizeof(tm), "%u / %u", page + 1, pages);
		m_text(XR - tw(tm), 248, tm, 2, C_LABEL, 0);
		ui_foot("VOL: move   POWER: select");
		for (i = 0; i < (u32)rows; i++) {
			p->ys[i] = y;
			y += pe_h(&p->e[i]);
			pe_draw(p, (int)i, (int)i == sel);
		}
		m_fill(60, y + 2, W - 120, 3, C_FRAME);
		y += 20;
		fx_count(x, &ok, &bad);
		snprintf(t, sizeof(t), "%u commands: %u OK, %u failed", ok + bad, ok, bad);
		m_text(XL, y, t, 2, C_ITEM, 0);
		y += 56;
		for (i = x->ln - have, n = 0; i < x->ln; i++) {
			struct fxl *l = &x->l[i % FL_N];
			if (n / FX_LROWS == page) {
				fx_tod(tm, l->tod);
				m_text(XL, y, tm, 2, C_LABEL, 0);
				m_text(220, y, l->tag == T_OK_ ? "OK" : l->tag == T_FAIL_ ? "FAIL" : l->tag == T_RUN_ ? ".." : "--", 2, l->tag == T_OK_ ? C_OK : l->tag == T_FAIL_ ? C_FAIL : C_INFO, 0);
				clip(310, y, l->t, 2, C_ITEM, XR - 310 - (l->tag < 3 ? 110 : 0));
				if (l->tag < 3) {
					(snprintf)(tm, sizeof(tm), "%u.%u s", l->ms / 1000, l->ms % 1000 / 100);
					m_text(XR - tw(tm), y, tm, 2, C_LABEL, 0);
				}
				y += 46;
			}
			n++;
			if (l->why[0]) {
				if (n / FX_LROWS == page) {
					clip(310, y, l->why, 2, C_FAIL, XR - 310);
					y += 46;
				}
				n++;
			}
		}
		m_flush();
		for (;;) {
			k = get_key();
			if (k == TK_USB || k == TK_BACK || (k == 2 && !sel))
				return;
			if (k == 2)
				break;
			if (k > 1)
				continue;
			old = sel;
			sel = (sel + (k ? 1 : rows - 1)) % rows;
			pe_draw(p, old, 0);
			pe_draw(p, sel, 1);
			m_flush();
		}
		if (sel == 2) {
			page = (page + 1) % pages;
			continue;
		}
		{
			char nm[24], b[48];
			const char *e = fx_logsave(x, nm);
			(snprintf)(b, sizeof(b), "MORPHEUS/LOGS/%s", nm);
			ui_msg(e ? "Not saved" : "Session log saved", e ? e : b, 0, !!e);
			if (usb_came())
				return;
		}
	}
}

/* every command stock lk does not have, on one page: "command|what it does", first letter 0 safe, 1 changes something, 2 erases, # a heading */
static const char *const fx_cmds[] = {
	"#PARTITIONS AND STARTING", "0fetch <partition> <file>|copies it to the PC", "0boot <image>|starts it once, not written", "0oem vendor_boot|uses the staged one once", "0oem recovery|starts recovery",
	"0oem morpheus hash <part> [n]|its checksum, n = ROM",
	"#ROMS", "0oem rom list|every ROM and its size", "0oem rom info <n>|its partitions", "0oem rom check|ready to split the storage?", "1oem rom select <n>|this ROM starts, restarts",
	"2oem rom wipe <n> yes|ERASES its apps and data", "2oem rom erase <n> yes|ERASES the whole ROM",
	"#PARTITION TABLE", "0oem morpheus gpt|shows it, read only", "0oem rom savetable|saves it to the SD card", "1oem rom heal [keep|undo]|against the last good one", "1oem rom repair [yes]|yes = repairs, restarts",
	"#SD CARD", "0oem sd init | off|card on or off", "0oem sd info|name, size, free space", "0oem sd list [n]|backups, or what is in one", "0oem sd backup <names|all>|partitions, with commas",
	"1oem sd restore <n>:<names>|writes them to the phone", "2oem sd delete <n>|DELETES this backup", "0oem morpheus put|used by morpheus_send.py", "0oem morpheus get|used by morpheus_get.py",
	"#SETTINGS", "0oem morpheus settings|shows all of them", "0oem morpheus version|which version is running", "1oem morpheus name <n> <text>|names a ROM", "1oem morpheus opt <n> <text>|its boot options",
	"1oem morpheus lang <code>|en, fil, id, ru, tr", "1oem morpheus tz <hours>|time zone, like +8", "1oem morpheus clock <12|24>|clock style", "1oem morpheus time <seconds>|sets a wrong clock",
	"#PROTECTION", "1oem morpheus protect [level]|none minimal standard strong", "0oem morpheus protect list|what is blocked", "1oem morpheus protect once|next start without it", "1oem morpheus allow-lk|allows ONE lk write",
	"#HELP ON THE PC", "0oem rom help|ROM commands", "0oem sd help|SD card commands" };
#define FX_CN (sizeof(fx_cmds) / sizeof(fx_cmds[0]))
static u32 fx_ncmd(void)
{
	u32 i, n = 0;
	for (i = 0; i < FX_CN; i++)
		n += fx_cmds[i][0] != '#';
	return n;
}
static void fx_cmdpage(void)
{
	char t[40], c[40];
	u32 i, k;
	int y, x, key;
	static const u8 c1[] = { C_ITEM, C_WARN, C_FAIL }, c2[] = { C_LABEL, C_WARN, C_FAIL };
	y = ui_top("FASTBOOT  >  COMMANDS") - 8;
	ui_foot("POWER: back");
	snprintf(t, sizeof(t), "%u commands", fx_ncmd());
	m_text(XR - tw(t), 248, t, 2, C_LABEL, 0);
	zrow(y, 74, 1, C_BLUE, 1);
	m_text(XL + 20, y + 13, "< Back", 3, C_WHITE, 0);
	y += 82;
	clip(XL, y, "Type  fastboot  first.  <n> = number  [ ] = optional", 2, C_LABEL, XR - XL);
	y += 38;
	x = m_text(XL, y, "White: safe", 2, C_ITEM, 0) + 32;
	x = m_text(x, y, "Amber: changes something", 2, C_WARN, 0) + 32;
	m_text(x, y, "Red: erases", 2, C_FAIL, 0);
	y += 42;
	for (i = 0; i < FX_CN; i++) {
		const char *s = fx_cmds[i];
		if (s[0] == '#') {
			y += i ? 3 : 0;
			m_fill(60, y, W - 120, 2, C_FRAME);
			m_text(XL, y + 5, s + 1, 2, C_SUB, 0);
			y += 40;
			continue;
		}
		k = slen(s);
		while (s[k] != '|')                     /* the last | : some commands have one themselves */
			k--;
		memcpy(c, s + 1, k - 1);
		c[k - 1] = 0;
		(m_text)(XL, y, c, 2, c1[s[0] - '0'], 0);
		clip(552, y, s + k + 1, 2, c2[s[0] - '0'], XR - 552);
		y += 37;
	}
	m_flush();
	do
		key = get_key();
	while (key < 2);
}

static void fx_safety(struct fbram *r)
{
	struct pgs *p;
	int id = 1;
	(void)r;
	while ((p = pg_new())) {
		static const u8 bit[] = { 0, SF_NOCHK, SF_SAVE, SF_NOASK, SF_NOWARN };
		int i, on;
		prow(p, "< Back", 0, 0, 0);
		prow(p, "Check after flashing", "Reads it back and compares, about 1 s for boot", 0, 1);
		prow(p, "Save the old one first", "To the SD card, about 10 s for boot. Gives an undo", 0, 2);
		prow(p, "Ask before erasing", "The phone asks, the PC waits", 0, 3);
		prow(p, "Warn about a wrong file", "The kind of file against the partition", 0, 4);
		for (i = 1; i < 5; i++) {
			on = !!sf(bit[i]) == (i == 2);
			p->e[i].v = on ? "ON" : "OFF";
		}
		prule(p);
		ptext(p, "Saving the old one leaves out super and userdata:", C_LABEL);
		ptext(p, "they are too big. Use Backups for those.", C_LABEL);
		ptext(p, "", C_LABEL);
		ptext(p, "Kept until you change them, also after a restart.", C_ITEM);
		id = pg_run("FASTBOOT  >  SAFETY", p, id);
		free(p);
		if (!id || usb_came() || !CR())
			return;
		CR()->c.show ^= bit[id];
		if (cfg_save())
			save_msg();
	}
}

static void fx_restart(struct fbram *r)
{
	struct pgs *p = pg_new();
	char a[RT(32)], b[RT(32)], nm[RN(8)];
	int id;
	if (!p)
		return;
	rom_name(nm, fx_act());
	snprintf(a, sizeof(a), "%s, the ROM in use", nm);
	snprintf(b, sizeof(b), "Of %s", nm);
	prow(p, "< Back", 0, 0, 0);
	prow(p, "Android", a, ">", 1);
	prow(p, "Recovery", b, ">", 2);
	prow(p, "Fastboot", "Starts fastboot again", ">", 3);
	prow(p, "Morpheus menu", 0, ">", 4);
	prow(p, "Power off", "Asks first", ">", 5);
	prule(p);
	ptext(p, "The USB connection ends. The target goes back to", C_LABEL);
	ptext(p, "the ROM in use.", C_LABEL);
	id = pg_run("FASTBOOT  >  RESTART", p, 1);
	free(p);
	if (!id)
		return;
	if (id == 5) {
		static const char *const l[] = { "The phone switches off." };
		if (ui_ask("Power off?", l, 1, "Yes", 0) != 1 || usb_came())
			return;
	}
	ui_top("FASTBOOT  >  RESTART");
	ui_foot("Please wait");
	m_text(XL, 326, id == 5 ? "Powering off ..." : "Restarting ...", 3, C_WHITE, 0);
	m_flush();
	touch_end();
	if (id < 5)
		menu_flag(id == 4 ? 1 : id + 1);        /* 2 Android, 3 recovery, 4 fastboot: ui_main */
	lk_printf("[Morpheus] fastboot: restart page %d\n", id);
	udelay(300000);
	platform_halt(id == 5 ? 2 : 1, id == 5 ? 0 : 1);
}

/* a file of the open card into memory; 0 = no memory / not readable */
static u8 *fx_load(struct fm *m, struct fent *f)
{
	struct frd q;
	u64 left = f->size;
	u8 *b = malloc(f->size + 64), *p = b;
	if (!b)
		return 0;
	frd_start(&q, m, f);
	while (left) {
		u32 n = left < FCH ? (u32)left : FCH;
		if (frd_get(&q, p, n)) {
			free(b);
			return 0;
		}
		p += n;
		left -= n;
		wdt_kick();
	}
	return b;
}

static void fx_undo(struct fbram *r)
{
	struct fbx *x = r->x;
	char t[RT(48)], ti[64], nm[RN(8)];
	const char *l[2] = { t, "What is there now is overwritten." }, *e;
	struct fm *m;
	struct fent f;
	struct dent d;
	clus_t dir;
	u8 *b = 0;
	char slot;
	int k = fx_base(x->un_show, &slot);
	rom_name(nm, x->un_rom);
	snprintf(ti, sizeof(ti), "Put the old %s back?", x->un_show);
	if (x->un_tm[0])
		snprintf(t, sizeof(t), "Of %s, saved before flashing at %s.", nm, x->un_tm);
	else
		snprintf(t, sizeof(t), "Of %s, saved before flashing.", nm);
	if (ui_ask(ti, l, 2, "Put back", 2) != 1 || usb_came())
		return;
	m = malloc(sizeof(*m));
	if (!m)
		return;
	e = fm_start(m);
	if (!e) {
		memset(&f, 0, sizeof(f));
		if (fx_dir(&m->v, "OLD        ", "OLD", &dir) || dir_find(&m->v, dir, x->un_n83, &d) || d.size != x->un_size)
			e = "The saved file is not on this card.";
		else {
			f.clus = d.clus;
			f.size = d.size;
			b = fx_load(m, &f);
			if (!b)
				e = "The saved file can't be read.";
		}
	}
	fm_stop(m);
	free(m);
	if (!e) {
		e = fx_write(r, x->un_part, x->un_show, x->un_rom, k, b, (u32)x->un_size, x->un_size, 0, 0);
		fx_result(r, e, x->un_show, x->un_rom);
		(snprintf)(t, sizeof(t), "the old %s of %s put back", x->un_show, nm);
		{
			struct fxl *q = fx_log(x, e ? T_FAIL_ : 9, t);
			if (e)
				(snprintf)(q->why, sizeof(q->why), "%s", e);
		}
		if (!e)
			x->un = 0;
	}
	free(b);
	if (e)
		ui_msg("Not put back", e, 0, 1);
}

/* MORPHEUS/FLASH: the PC waits while this is open (no look at USB) */
#define FX_FILES 9
static void fx_sdone(struct fbram *r, struct fm *m, struct gpt *g, struct fent *f, int kind)
{
	struct fjob *j = &m->job[0];
	struct ftgt t[FT_MAX];
	struct pgs *p;
	char nm[RN(8)], a[64], q[64], sz[16], cr[] = "FASTBOOT  >  SD CARD";
	u32 n = fm_targets(m, g, t), i;
	int id = 2, b;
	char slot;
	m->nj = 1;
	j->f = f;
	j->part[0] = j->show[0] = 0;
	j->done = 0;
	for (i = 0; i < n; i++) {
		b = fx_base(t[i].show, &slot);
		if (b >= 0 && kind < KF_LK && fx_need(b) == kind && (kind != KF_VBM || b == 4 || fm_same(f->name, t[i].show)) && !(kind == KF_VBM && b == 4 && j->part[0])) {
			(snprintf)(j->part, sizeof(j->part), "%s", t[i].part);
			(snprintf)(j->show, sizeof(j->show), "%s", t[i].show);
			j->room = t[i].bytes;
		}
	}
	rom_name(nm, m->rom);
	fsz(sz, f->size);
	for (;;) {
		if (!j->part[0] && !fm_pick_part(m, g, j, cr))
			return;
		p = pg_new();
		if (!p)
			return;
		prow(p, "< Back", 0, 0, 0);
		fit(a, f->name, 34);
		pkv(p, "File", pcpy(p, a), C_ITEM);
		snprintf(a, sizeof(a), "%s, %s", tr(kf_name[kind]), sz);
		pkv(p, "Kind", pcpy(p, a), C_ITEM);
		snprintf(a, sizeof(a), "%s of %s", j->show, nm);
		pkv(p, "Goes to", pcpy(p, a), C_ITEM);
		prule(p);
		prow(p, "Another partition", "Choose where the file goes", ">", 1);
		prow(p, "Flash", "Asks first, then writes and compares", 0, 2)->c = C_WARN;
		p->kvx = 300;
		id = pg_run(cr, p, id);
		free(p);
		if (!id)
			return;
		if (id == 1) {
			j->part[0] = 0;
			id = 2;
			continue;
		}
		b = fx_base(j->show, &slot);
		fit(a, f->name, 40);
		if (b >= 0 && !fx_warn(r, a, j->show, fx_need(b), kind, 0))
			continue;
		{
			const char *l[] = { a, q, "What is there now is overwritten." };
			snprintf(q, sizeof(q), "Goes to: %s of %s", j->show, nm);
			if (ui_ask("Flash this file?", l, 3, "Flash", 2) != 1 || fm_low_batt())
				continue;
		}
		if (sf(SF_SAVE) && b >= 0 && b < FM_SLOTTED && j->room <= (128u << 20)) {
			const char *e;
			struct fbx *x = r->x;
			(snprintf)(x->show, sizeof(x->show), "%s", j->show);
			x->save = 1;
			x->chk = 1;
			x->tot[1] = j->room;
			x->tot[2] = x->tot[3] = f->size;
			x->done[1] = x->done[2] = x->done[3] = 0;
			fx_phase(x, 1);
			e = fx_save(r, j->part, j->show, m->rom, b, j->room, &m->v);
			x->ph = 0;
			if (e) {
				ui_msg("Not flashed", "The old one could not be saved.", e, 1);
				continue;
			}
		}
		m->asked = 1;
		fm_run(m, g);
		m->asked = 0;
		(snprintf)(a, sizeof(a), "SD card: %s of %s", j->show, nm);
		fx_log(r->x, j->done ? T_OK_ : T_FAIL_, a);
		return;
	}
}

static void fx_sd(struct fbram *r)
{
	struct fbx *x = r->x;
	struct fm *m = malloc(sizeof(*m));
	struct gpt *g = malloc(sizeof(*g));
	struct pgs *p;
	struct dent d;
	clus_t mo;
	char ti[RT(48)], nm[RN(8)], t[64], sz[16];
	u32 i, n, rom = x->tgt ? x->tgt : fx_act();
	int id = 1, kind[FX_FILES], at[FX_FILES], more;
	const char *e;
	if (!m || !g)
		goto out2;
	if (gpt_open(g)) {
		gpt_msg("Cannot flash", g);
		goto out;
	}
	rom_name(nm, rom);
	for (;;) {
		e = fm_start(m);
		if (e) {
			fm_stop(m);
			ui_msg("Flash from the SD card", e, 0, 1);
			break;
		}
		m->rom = rom;
		m->slot_b = rom == fx_act() && on_b();
		m->n = 0;
		if (!dir_morpheus(&m->v, &mo, 0) && !dir_find(&m->v, mo, "FLASH      ", &d) && (d.attr & 0x10))
			m->n = dir_list(&m->v, d.clus, m->e, FM_MAX);
		p = pg_new();
		if (!p) {
			fm_stop(m);
			break;
		}
		snprintf(ti, sizeof(ti), "Flash from the SD card into %s", nm);
		ptitle(p, ti, C_WHITE);
		prow(p, "< Back", 0, 0, 0);
		for (i = n = more = 0; i < m->n; i++) {
			struct fent *f = &m->e[i];
			struct frd q;
			u32 k = slen(f->name), h = f->size < 8192 ? (u32)f->size : 8192;
			int need;
			struct ftgt tg[FT_MAX];
			const char *to = "?";
			if ((f->attr & 0x10) || k < 5 || neq(f->name + k - 4, ".img", 4) || !f->clus)
				continue;
			if (n == FX_FILES) {
				more++;
				continue;
			}
			frd_start(&q, m, f);
			kind[n] = frd_get(&q, m->wb, h) ? KF_UNK : fx_kind(m->wb, h, f->size);
			at[n] = (int)i;
			u32 nt = fm_targets(m, g, tg), w;
			for (w = 0; w < nt; w++) {
				char s;
				need = fx_base(tg[w].show, &s);
				if (need >= 0 && kind[n] < KF_LK && fx_need(need) == kind[n] && to[0] == '?')
					to = tg[w].show;
			}
			fsz(sz, f->size);
			if (kind[n] >= KF_LK)
				snprintf(t, sizeof(t), "Unknown kind: you choose where it goes");
			else
				snprintf(t, sizeof(t), "%s . %s", tr(kf_name[kind[n]]), sz);
			char fn[40];
			fit(fn, f->name, 26);
			prow(p, pcpy(p, fn), pcpy(p, t), pcpy(p, to), 10 + (int)n);
			n++;
		}
		prow(p, "Other folder", "Now: MORPHEUS/FLASH", ">", 1);
		prule(p);
		if (!n)
			ptext(p, "No .img file in MORPHEUS/FLASH.", C_WARN);
		if (more) {
			snprintf(t, sizeof(t), "%d more: use Other folder", more);
			ptext(p, pcpy(p, t), C_WARN);
		}
		ptext(p, "Next: the partition can be changed, then it asks and", C_LABEL);
		ptext(p, "needs a 2 second hold. Checked after writing.", C_LABEL);
		ptext(p, "The PC waits while this page is open.", C_WARN);
		id = pg_run("FASTBOOT  >  SD CARD", p, n ? 10 : 1);
		free(p);
		if (id >= 10)
			fx_sdone(r, m, g, &m->e[at[id - 10]], kind[id - 10]);
		fm_stop(m);
		if (!id)
			break;
		if (id == 1)
			flash_page(g, rom);
	}
out:
	gpt_close(g);
out2:
	free(g);
	free(m);
	fx_sdtext(x);
}

/* ---------- for the PC ---------- */
/* oem morpheus hash <partition> [rom] */
static int fx_hash(const char *a, char *msg)
{
	struct fbram *r = fb_ram();
	struct sha256 h;
	struct fbx *x;
	char p[40], nm[40], slot, hx[68];
	const char *e = 0;
	u8 *b, sum[32];
	void *dev;
	u64 by = 0, off;
	u32 k = 0, n, rom = 0, t0 = cur_ms();
	int bs;
	if (!r || !r->x)
		return 1;
	while (a[k] && a[k] != ' ' && k < sizeof(p) - 1)
		p[k] = a[k], k++;
	p[k] = 0;
	if (a[k] == ' ' && a[k + 1] >= '1' && a[k + 1] <= '9' && !a[k + 2])
		rom = (u32)(a[k + 1] - '0');
	if (!p[0] || (a[k] && !rom)) {
		(snprintf)(msg, 96, "oem morpheus hash <partition> [rom number]");
		return 1;
	}
	x = malloc(sizeof(*x));                         /* only its tgt and err are used */
	if (!x)
		return 1;
	x->tgt = rom ? rom : r->x->tgt;
	bs = fx_base(p, &slot);
	if (fx_other(x) && (bs < 0 || bs == 7 || bs == B_DATA)) {
		(snprintf)(msg, 96, "ROM %u has no %s of its own to read here", x->tgt, p);
		e = msg;
	} else if ((e = fx_part(x, bs, slot, p, nm, &by)))
		(snprintf)(msg, 96, "%s", e);
	rom = fx_other(x) ? x->tgt : 0;
	free(x);
	if (e)
		return 1;
	if (rom)
		(snprintf)(hx, sizeof(hx), "%s of ROM %u  %u MB", p, rom, (u32)(by >> 20));
	else
		(snprintf)(hx, sizeof(hx), by < (1u << 20) ? "%s  %u KB" : "%s  %u MB", p, (u32)(by < (1u << 20) ? by >> 10 : by >> 20));
	fastboot_info(hx);
	dev = bio_open_by_label(nm);
	b = malloc(FCH);
	sha256_init(&h);
	for (off = 0; dev && b && off < by; off += n) {
		n = by - off < FCH ? (u32)(by - off) : FCH;
		if (bio_read(dev, b, off, n) != (long)n)
			break;
		sha256_update(&h, b, n);
		wdt_kick();
		if (cur_ms() - t0 > 8000) {
			t0 = cur_ms();
			(snprintf)(hx, sizeof(hx), "%u of %u MB", (u32)(off >> 20), (u32)(by >> 20));
			fastboot_info(hx);
		}
	}
	if (dev)
		bio_close(dev);
	free(b);
	if (off < by) {
		(snprintf)(msg, 96, "read failed at %u MB", (u32)(off >> 20));
		return 1;
	}
	sha256_final(&h, sum);
	fm_hex(hx, sum, 32);
	(snprintf)(msg, 96, "%.32s", hx);
	fastboot_info(msg);
	fastboot_info(hx + 32);
	return 0;
}

static int fx_send(const u8 *b, u32 n)          /* DATA + n bytes, 16 KB at a time as lk's own reads. 0 = sent */
{
	char h[16];
	u32 k;
	(snprintf)(h, sizeof(h), "DATA%08x", n);
	if (usb_write(h, 12) != 12)
		return -1;
	for (; n; n -= k, b += k) {
		k = n < 0x4000 ? n : 0x4000;
		if (usb_write(b, k) != (int)k)
			return -1;
		wdt_kick();
	}
	return 0;
}

/* oem morpheus get log | kernel | screenshot (tools/morpheus_get.py) */
static int fx_get(const char *a, char *msg)
{
	struct fbram *r = fb_ram();
	struct tui *u = TU();
	char *t = 0;
	u32 n = 0;
	int shot = streq(a, "screenshot");
	if (streq(a, "log")) {
		t = bl_now(&n);
	} else if (streq(a, "kernel")) {
		struct lhdr *h = malloc(sizeof(*h) * KL_N);
		u32 o[KL_N];
		if (h && kl_heads(h) && kl_order(h, o))
			t = kl_text(o[0], &h[o[0]], &n);
		else
			(snprintf)(msg, 96, "no kernel log saved: turn it on for this ROM first");
		free(h);
		if (!t && n)
			return 1;
	} else if (shot)
		t = (char *)shot_png(&n);
	else {
		(snprintf)(msg, 96, "oem morpheus get log|kernel|screenshot");
		return 1;
	}
	if (!t || !n) {
		if (!streq(a, "kernel"))
			(snprintf)(msg, 96, shot ? "no picture: not enough memory" : "the log can't be read");
		else if (!msg[0])
			(snprintf)(msg, 96, "the kernel log can't be read");
		free(t);
		return 1;
	}
	if (fx_send((const u8 *)t, n))
		lk_printf("[Morpheus] get %s: USB write failed\n", a);
	free(t);
	if (shot && u && r) {
		u->say = SAY_PC;
		u->sayt = cur_ms();
	}
	return 0;
}
