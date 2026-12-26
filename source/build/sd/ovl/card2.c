/* Developer build: Tools > Card (design/dev3_preview.py v3_sd.png): the card, its speed now, the last
 * speed test, SPEED Automatic (48 MHz, 26 MHz after errors) | Safe (always 26 MHz), Test the card (64 MB written, read back,
 * compared, deleted; the result kept in MORPHEUS/CARDTEST.TXT, so it belongs to that card), and the backups screen.
 * Included by dev.c after roms.c (page engine). */

#define CT_N83 "CARDTESTTXT"
#define CT_LFN "CARDTEST.TXT"
#define ST_N83 "SPEEDTSTTMP"
#define ST_LFN "SPEEDTEST.TMP"
#define ST_MB 64

static void ct_drop(struct vol *v, clus_t dir, const char *n83)          /* delete a file of MORPHEUS/ if it is there */
{
	struct dent e;
	if (!dir_find(v, dir, n83, &e)) {
		dir_del(v, &e);
		if (e.clus)
			fat_free_chain(v, e.clus);
	}
}

/* the last result on this card ("" = none) */
static void ct_read(char *o, u32 n)
{
	struct vol v;
	struct dent e;
	clus_t dir;
	u8 *b = malloc(512 * 2);
	u32 i;
	o[0] = 0;
	if (!b)
		return;
	if (!vol_open(&v, b)) {
		if (!dir_morpheus(&v, &dir, 0) && !dir_find(&v, dir, CT_N83, &e) && e.size && e.size < 200 &&
		    !v_rd(&v, clus_lba(&v, (u32)e.clus), b + 512, 1)) {
			for (i = 0; i < n - 1 && i < (u32)e.size && b[512 + i] >= ' ' && b[512 + i] < 127; i++)
				o[i] = (char)b[512 + i];
			o[i] = 0;
		}
		vol_close(&v);
	}
	free(b);
}

static void ct_step(int y, const char *t)
{
	m_fill(60, y, W - 120, 48, C_BG);
	m_text(XL, y, t, 2, C_ITEM, 0);
	m_flush();
}

/* 64 MB written, read back and compared, then deleted. 0 = done (res = the line kept on the card), else a reason */
static const char *ct_run(char *res, u32 rn, char *msg)
{
	struct vol v;
	struct fcur fc;
	clus_t dir, first;
	u8 *b = malloc((1 << 20) + 512), *sec;
	u32 need, fr, lba, n, i, k, t0, tw, trd, seed = cur_ms() | 1;
	u64 done;
	const char *e = 0;
	int y = Y_TOP + 400;
	if (!b)
		return "out of memory";
	sec = b + (1 << 20);
	if (sd_start(&need, msg)) {
		free(b);
		return msg;
	}
	e = vol_open(&v, sec);
	if (e) {
		sd_hw_off();
		free(b);
		return e;
	}
	if (dir_morpheus(&v, &dir, 1)) {
		e = "card write failed (folder)";
		goto out;
	}
	ct_drop(&v, dir, ST_N83);                       /* left by a test that was cut off */
	fat_flush(&v);
	need = (u32)(((u64)ST_MB << 20) / (v.f.spc * 512));
	fr = fat_count(&v.f, v.dev, b, 1 << 20);
	if (fr != 0xffffffffu && fr < need + 8) {
		e = "not enough room on the card (64 MB)";
		goto out;
	}
	if (fat_alloc(&v, need, &first) || dir_add(&v, dir, ST_N83, ST_LFN, first, (fsize_t)ST_MB << 20, 0x20) || fat_flush(&v)) {
		e = "card write failed";
		goto out;
	}
	ct_step(y, "Writing 64 MB ...");
	t0 = cur_ms();
	fc_start(&v, &fc, first);
	for (done = 0; done < ((u64)ST_MB << 20); done += n) {
		n = fc_next(&fc, 1 << 20, &lba);
		if (!n) {
			e = "test file shorter than it should be";
			goto del;
		}
		for (i = 0; i < n / 4; i++)
			((u32 *)b)[i] = (u32)(done / 4 + i) * 2654435761u ^ seed;
		if (v_wr(&v, lba, b, n / 512)) {
			e = "card write failed";
			goto del;
		}
		wdt_kick();
	}
	tw = cur_ms() - t0;
	ct_step(y, "Reading back ...");
	t0 = cur_ms();
	fc_start(&v, &fc, first);
	for (done = 0; done < ((u64)ST_MB << 20); done += n) {
		n = fc_next(&fc, 1 << 20, &lba);
		if (!n || v_rd(&v, lba, b, n / 512)) {
			e = "card read failed";
			goto del;
		}
		for (i = 0; i < n / 4; i++)
			if (((u32 *)b)[i] != ((u32)(done / 4 + i) * 2654435761u ^ seed)) {
				e = "read back differs from what was written";
				goto del;
			}
		wdt_kick();
	}
	trd = cur_ms() - t0;
	tw = tw ? tw : 1;
	trd = trd ? trd : 1;
	k = (u32)snprintf(res, rn, "read %u.%u MB/s, write %u.%u MB/s, %u MHz", ST_MB * 10000 / trd / 10, ST_MB * 10000 / trd % 10,
			  ST_MB * 10000 / tw / 10, ST_MB * 10000 / tw % 10, sd_mhz() ? sd_mhz() : 26);
del:
	ct_drop(&v, dir, ST_N83);
	if (!e) {                                       /* the result, for the next look at this page */
		ct_drop(&v, dir, CT_N83);
		memset(sec, 0, 512);
		memcpy(sec, res, k);
		sec[k] = '\n';
		if (fat_alloc(&v, 1, &first) || v_wr(&v, clus_lba(&v, (u32)first), sec, 1) ||
		    dir_add(&v, dir, CT_N83, CT_LFN, first, k + 1, 0x20))
			e = "card write failed (CARDTEST.TXT)";
	}
	fat_flush(&v);
out:
	vol_close(&v);
	sd_hw_off();
	free(b);
	lk_printf("[Morpheus] card test: %s\n", e ? e : res);
	return e;
}

static void ct_test(void)
{
	char res[64], msg[96];
	const char *e;
	ui_top("CARD  >  TEST");
	ui_foot("Please wait");
	m_text(XL, Y_TOP + 300, "Testing the card: nothing else is changed.", 2, C_LABEL, 0);
	m_flush();
	e = ct_run(res, sizeof(res), msg);
	if (e && sd_mhz() == 48)
		sd_note(48, 1);                         /* errors at 48 MHz: 26 MHz until the next start */
	if (e)
		ui_msg("Card test failed", e, "Nothing else on the card was changed.", 1);
	else
		ui_msg("Card test done", res, 0, 0);
}

static void table_page(u8 *st);          /* start.c */
static void card_page(u8 *st)
{
	struct info in;
	struct pgs *p;
	struct cfgram *r = CR();
	char msg[96], a[48], b[48], last[64];
	int id = 1, mhz, slow, safe;
	for (;;) {
		ui_top("TOOLS  >  CARD");
		ui_foot("Please wait");
		m_text(XL, Y_TOP + 10, "Reading the card ...", 2, C_LABEL, 0);
		m_flush();
		card_info(&in, msg, 0);
		mhz = sd_mhz();
		last[0] = 0;
		if (!in.err && in.fat)
			ct_read(last, sizeof(last));
		sd_hw_off();
		p = pg_new();
		if (!p)
			return;
		cfg_load();
		safe = r && (r->c.sdsafe & 1);
		slow = r && r->sd_slow;
		prow(p, "< Back", 0, 0, 0);
		if (in.err) {
			pkv(p, "Card", in.err, C_WARN);
		} else {
			snprintf(a, sizeof(a), "%s, %s", in.name, in.size);
			pkv(p, "Card", a, C_ITEM);
			pkv(p, "Format", in.fat ? FS_NAME(in) : FS_NOT, in.fat ? C_ITEM : C_WARN);
			pkv(p, "Free", in.free[0] ? in.free : "-", in.free[0] ? C_ITEM : C_SOON);
		}
		if (in.err)
			pkv(p, "Speed mode", "-", C_SOON);
		else if (slow && !safe)
			pkv(p, "Speed mode", "26 MHz: errors at 48 MHz", C_WARN);
		else {
			snprintf(b, sizeof(b), mhz == 48 ? "fast, 48 MHz" : "safe, 26 MHz");
			pkv(p, "Speed mode", b, mhz == 48 ? C_BATT : C_ITEM);
		}
		pkv(p, "Last test", last[0] ? last : "not tested yet", last[0] ? C_ITEM : C_SOON);
		prule(p);
		phead(p, "SPEED");
		prow(p, "Automatic", "Fast, slows down if the card has errors", safe ? "" : "ON", 1);
		prow(p, "Safe", "Always 26 MHz, for old or weak cards", safe ? "ON" : "", 2);
		prule(p);
		prow(p, "Test the card", in.err || !in.fat ? "Card not usable" : "Writes and checks a 64 MB test file", 0, 3)->grey = in.err || !in.fat;
		prow(p, "Backups", "Back up, restore, delete", ">", 4);
		prow(p, "Partition table", "Put the saved copy back", ">", 5)->grey = in.err || !in.fat;
		prule(p);
		ptext(p, "Two partitions? The first FAT32 or exFAT one is used.", C_LABEL);
		id = pg_run("TOOLS  >  CARD", p, id);
		free(p);
		if (!id)
			return;
		if ((id == 1 || id == 2) && r && (safe != (id == 2) || (id == 1 && slow))) {
			r->c.sdsafe = (u8)((r->c.sdsafe & ~1u) | (id == 2));
			if (id == 1)
				r->sd_slow = 0;                 /* Automatic chosen again: 48 MHz is tried again */
			if (cfg_save())
				ui_msg("Not saved", "The setting could not be written.", 0, 1);
		} else if (id == 3)
			ct_test();
		else if (id == 4)
			card_screen(st);
		else if (id == 5)
			table_page(st);
	}
}
