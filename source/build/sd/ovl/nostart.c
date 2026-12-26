/* "The kernel did not start" and "Stopped very early" (2.2). Included by dev.c after start.c.
 * Sure:      boot_<slot> has no valid header, or no kernel in it: seen at every start and before Android is started from the menu.
 * Probable:  a note in misc (+0x3e00 "MORPHNKL"): 1 = Android was chosen, 2 = lk was about to jump into the kernel. Back here with 1, or with 2, the kernel
 *            log on and nothing saved by that start = it stopped early. After more than NK_S seconds in between the phone did run: no page.
 *            Then the whole kernel is unpacked once in RAM as a check. The page comes once per start that failed. */
#define MISC_NKL 0x3e00
#define NK_S 120
struct nkl { char magic[8]; u32 state, rom, seq, pad; long t; u32 pad2, crc; };
_Static_assert(sizeof(struct nkl) == 40, "start note");

static int nk_get(struct nkl *k) { return !misc_io(MISC_NKL, k, sizeof(*k), 0) && !neq(k->magic, "MORPHNKL", 8) && k->crc == crc32(k, 36) && k->state; }
static void nk_put(u32 state, u32 rom, u32 seq)         /* seq: the number the log saver uses in this start, 0 = kernel log off */
{
	struct nkl k;
	int y;
	if (!state && !nk_get(&k))
		return;
	memset(&k, 0, sizeof(k));
	memcpy(k.magic, "MORPHNKL", 8);
	k.state = state;
	k.rom = rom;
	k.seq = seq;
	k.t = state ? rtc_read(&y) : 0;
	k.crc = crc32(&k, 36);
	misc_io(MISC_NKL, &k, sizeof(k), 1);
}

/* the kernel starts now (event 7); note = 1 + the saver's number, 0 = nothing is saved this start */
static void nk_start(u32 seq) { if (!boot_mode()) nk_put(2, CR() && CR()->act ? CR()->act : rom_active(), seq); }

/* ---------- is there a kernel in a boot partition? ---------- */
struct bchk { int hdr, kern, read; char ver[24]; };     /* hdr 1 valid; kern 1 found, 2 unpacked whole, -1 damaged, 0 not found */
static void boot_check(const char *part, struct bchk *b, int full)
{
	void *d = bio_open_by_label(part);
	u8 *h = malloc(4096), *in = 0, *out = 0;
	u64 size;
	u32 ks, rs, i, n, sum = 0, tot = 0, got = 0, keep = 0;
	void *s = 0;
	int r = 0;
	memset(b, 0, sizeof(*b));
	if (!d || !h || bio_read(d, h, 0, 4096) != 4096)
		goto out;
	b->read = 1;
	size = *(u64 *)((u8 *)d + 0x20);
	ks = g32le(h + 8);
	rs = g32le(h + 12);
	if (neq(h, "ANDROID!", 8) || g32le(h + 40) < 3 || g32le(h + 40) > 4 || (u64)ks + rs + 0x1000 > size || g32le(h + 20) < 1580 || g32le(h + 20) > 4096)
		goto out;
	b->hdr = 1;
	if (ks < 0x1000 || bio_read(d, h, 4096, 4096) != 4096)
		goto out;
	if (h[0] == 0x1f && h[1] == 0x8b && h[2] == 8)
		b->kern = 1;
	else {                                          /* not packed, or packed in another way lk may know: only looked at */
		b->kern = g32le(h + 0x38) == 0x644d5241 || g32le(h) == 0x184c2102 || g32le(h) == 0x184d2204;
		goto out;
	}
	if (!full)
		goto out;
	i = 10;                                         /* gzip: header, deflate stream, CRC-32, size */
	if (h[3] & 4)
		i += 2 + (u32)(h[10] | h[11] << 8);
	for (n = 0; n < 2; n++)
		if (h[3] & (n ? 16 : 8)) {
			while (i < 4000 && h[i])
				i++;
			i++;
		}
	if (h[3] & 2)
		i += 2;
	in = malloc(0x40000 + 8);
	out = malloc(0x100000 + 64);
	s = i < 4000 ? ds_open(1, 0, 0) : 0;
	if (!in || !out || !s)
		goto out;
	b->kern = -1;
	{
		const u8 *ip = 0;
		unsigned long il = 0, ol;
		u8 *op;
		u32 off = i, k;
		while (!r) {
			if (!il) {
				n = ks - off < 0x40000 ? ks - off : 0x40000;
				if (!n || bio_read(d, in, 4096 + (u64)off, n) != (long)n)
					break;
				off += n;
				ip = in;
				il = n;
			}
			op = out + keep;
			ol = 0x100000;
			r = ds_run(s, &ip, &il, &op, &ol);
			got = 0x100000 - (u32)ol;
			if (r < 0)
				break;
			sum = dec_crc32(sum, out + keep, got);
			tot += got;
			for (k = 0; !b->ver[0] && k + 48 < keep + got; k++)
				if (out[k] == 'L' && !neq(out + k, "Linux version ", 14) && out[k + 14] >= '0' && out[k + 14] <= '9')
					word_(b->ver, sizeof(b->ver), (const char *)out, k + 14, k + 48, " ");
			if (keep + got > 48) {
				memcpy(h, out + keep + got - 48, 48);
				memcpy(out, h, 48);
				keep = 48;
			} else
				keep += got;
			wdt_kick();
		}
		if (r == 1) {                           /* the last 8 bytes can lie behind the piece in hand */
			u8 e[8];
			if (off - il + 8 <= ks && bio_read(d, e, 4096 + (u64)(off - il), 8) == 8 && g32le(e) == sum && g32le(e + 4) == tot)
				b->kern = 2;
		}
	}
out:
	if (s)
		ds_close(s);
	if (d)
		bio_close(d);
	free(h);
	free(in);
	free(out);
}
static void boot_name(char *o) { (snprintf)(o, 8, "boot%s", slot_suffix()); }
static int boot_bad(void)                       /* 1 = it certainly can't start */
{
	struct bchk b;
	char n[8];
	boot_name(n);
	boot_check(n, &b, 0);
	return b.read && (!b.hdr || !b.kern);
}

/* ---------- the page ---------- */
enum { NK_NO, NK_BAD, NK_EARLY, NK_LK, NK_OFF, NK_RST };        /* boot image damaged | started, no log | stopped inside lk | hard reset: kernel log off | log saved */
static int nk_page(u8 *st, int kind)            /* 0 = to the menu, or 0x100 | boot mode */
{
	struct gpt *g = malloc(sizeof(*g));
	struct pgs *p;
	struct bchk b, o;
	char n[8], nm[RN(0)], c[RT(48)], w[40], msg[96];
	u32 rom = CR() && CR()->act ? CR()->act : 1, mb;
	int id, bk = 0, act = 0, sure, a = slot_suffix()[1] == 'a';
	if (!g)
		return 0;
	if (gpt_open(g)) {
		free(g);
		return 0;                               /* the table is the bigger problem: its own page */
	}
	if (g->active)
		rom = g->active;
	boot_name(n);
	boot_check(n, &b, 1);
	if (kind != NK_BAD && b.read && (!b.hdr || b.kern <= 0))
		kind = NK_BAD;
	sure = kind == NK_BAD;
	lk_printf("[Morpheus] start problem %d: %s header %d, kernel %d %s\n", kind, n, b.hdr, b.kern, b.ver);
	if (!sd_start(&mb, msg))
		bk = bk_find(rom, n);
	sd_hw_off();
	boot_check("boot_b", &o, 0);
	rom_name(nm, rom);
	id = sure ? bk ? 1 : 3 : 7;
	while (!act && (p = pg_new())) {
		int ob = a && o.hdr && o.kern;
		ptitle(p, sure ? "The kernel did not start" : "Stopped very early", sure ? C_FAIL : C_WARN);
		if (sure) {
			snprintf(c, sizeof(c), "%s is damaged, so Android can not start.", n);
			ptext(p, pcpy(p, c), C_ITEM);
			ptext(p, "Your apps and photos were not touched.", C_BATT);
		} else if (kind == NK_EARLY) {
			ptext(p, "The last start left no kernel log. The kernel", C_ITEM);
			ptext(p, "probably stopped in its first seconds.", C_ITEM);
		} else if (kind == NK_OFF || kind == NK_RST) {
			ptext(p, "The phone reset itself soon after the start,", C_ITEM);
			ptext(p, "so Android is not started again by itself.", C_ITEM);
		} else {
			ptext(p, "The last start ended before the kernel ran.", C_ITEM);
			ptext(p, "The bootloader log tells how far it came.", C_ITEM);
		}
		prule(p);
		snprintf(c, sizeof(c), "%s, slot %c", nm, slot_suffix()[1]);
		pkv(p, "ROM", pcpy(p, c), C_ITEM);
		pkv(p, "Header", b.hdr ? "valid" : "not valid", b.hdr ? C_BATT : C_FAIL);
		if (b.kern == 2 && b.ver[0]) {
			snprintf(c, sizeof(c), "can be unpacked, %s", b.ver);
			pkv(p, "Kernel", pcpy(p, c), C_BATT);
		} else
			pkv(p, "Kernel", b.kern == 2 ? "can be unpacked" : b.kern == 1 ? "found" : b.kern < 0 ? "damaged, can not be unpacked" : "not found", b.kern > 0 ? C_BATT : C_FAIL);
		if (sure) {
			if (a)
				pkv(p, "boot_b", ob ? "looks complete" : "no kernel in it", ob ? C_BATT : C_WARN);
			if (bk) {
				snprintf(w, sizeof(w), "Backup %02d", bk);
				pkv(p, pcpy(p, w), "has a boot file", C_BATT);
			} else
				pkv(p, "Backup", "none found on the SD card", C_WARN);
		} else {
			pkv(p, "Bootloader", kind != NK_LK ? "started the kernel" : "stopped before the kernel", kind != NK_LK ? C_BATT : C_WARN);
			if (kind != NK_LK)
				pkv(p, "Kernel log", kind == NK_EARLY ? "nothing saved" : kind == NK_OFF ? "off: Boot options turn it on" : "saved: see Tools, Logs", kind == NK_RST ? C_BATT : C_WARN);
		}
		prule(p);
		phead(p, "WHAT YOU CAN DO");
		if (!sure) {
			snprintf(c, sizeof(c), "Starts %s once more", nm);
			prow(p, "Try again", pcpy(p, c), 0, 7);
		}
		if (bk) {
			snprintf(c, sizeof(c), "Backup %02d: %s, checked before writing", bk, n);
			prow(p, "Restore from a backup", pcpy(p, c), ">", 1);
		}
		if (sure && ob)
			prow(p, "Copy boot_b to boot_a", "Only if both belong to the same ROM version", ">", 2);
		prow(p, "Flash an image", "A boot file on the SD card", ">", 3);
		prow(p, "Bootloader log", "What happened before the kernel", ">", 4);
		prow(p, "Fastboot", "Repair from the PC", 0, 5);
		prow(p, "Main menu", "Decide later", 0, 6);
		prule(p);
		if (sure)
			ptext(p, "Nothing is written before you confirm.", C_LABEL);
		else {
			ptext(p, "Other causes: a wrong kernel, a damaged", C_LABEL);
			ptext(p, "vendor_boot, or the power was cut.", C_LABEL);
		}
		snprintf(c, sizeof(c), "START PROBLEM  >  %s", nm);
		id = pg_run(c, p, id);
		free(p);
		if (id == 7) {
			act = ACT_NORMAL;
			break;
		}
		if (id == 5) {
			act = 0x163;
			break;
		}
		if (!id || id == 6)
			break;
		if (id == 4) {
			bl_page(1);
			continue;
		}
		if (id == 1)
			rb_restore(st, g, rom);
		else if (id == 2 && !low_batt(st))
			restore_boot();
		else if (id == 3)
			act = flash_page(g, rom);
		if (act < 0x100)
			act = 0;
		boot_check(n, &b, 1);
		if (sure && b.hdr && b.kern > 0) {
			snprintf(c, sizeof(c), "%s has a kernel again.", n);
			ui_msg("Repaired", c, "Android can be started now.", 0);
			break;
		}
	}
	gpt_close(g);
	free(g);
	return act;
}

/* the menu's start: is there something to say about the last start? */
/* Did the phone reset itself? lk's reset marks can't tell: a kernel that hangs gives TWO resets, and the second one looks like any other (exception
 * type 0, phone tests 2026-12-26). The first one is a short restart in which lk only handles the exception (bl_short); the second one is a full
 * power reset, "PMIC full rst: true" in the preloader's log. That line alone is not enough: power off + on and a restart from lk's menu have it too. */
static int hard_reset(void)
{
	u32 n, m, left = 0;
	char *t, *p;
	int r = 0;
	t = bl_now(&n);
	if (t && find_(t, 0, n, "PMIC full rst: true") != ~0u) {
		p = bl_before(t, n, &m, &left);
		free(p);
		r = left > 0;
	}
	free(t);
	return r;
}

static int nk_look(int quiet)                   /* quiet: Morpheus stays hidden, only for a sure problem */
{
	struct nkl k;
	int y, r = NK_NO;
	long t;
	if (nk_get(&k)) {
		t = rtc_read(&y);
		int hard = k.state == 2 && hard_reset();
		if ((!quiet || hard) && (!k.t || !t || t < k.t || t - k.t < NK_S) && k.rom == (CR() && CR()->act ? CR()->act : k.rom)) {
			if (k.state == 1)
				r = NK_LK;
			else if (k.state == 2 && k.seq) {
				struct lhdr *h = malloc(KL_N * sizeof(*h));
				u32 o[KL_N], i, n = h && kl_heads(h) ? kl_order(h, o) : 0;
				r = h && n < KL_N + 1 ? NK_EARLY : NK_NO;
				for (i = 0; i < n; i++)
					if (h[o[i]].seq == k.seq)
						r = NK_NO;
				free(h);
				if (hard && r == NK_NO)
					r = NK_RST;
			} else if (k.state == 2 && hard)
				r = NK_OFF;
		}
		nk_put(0, 0, 0);
	}
	return boot_bad() ? NK_BAD : r;
}
