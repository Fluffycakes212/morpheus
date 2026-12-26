/* Self-healing partition table, the screens (gpt.c heal_* does the work).
 * heal_done: repaired / put back, then the phone restarts. heal_ask: partitions were moved, not by Morpheus and not the known small shift: the user
 * decides, nothing is written before. Shown before the menu, so keys only. Included by rom.c. */
void m_grestore(void);
static int hkv(int y, const char *k, const char *v, int c)
{
	m_text(XL, y, k, 2, C_LABEL, 0);
	m_text(330, y, v, 2, c, 0);
	return y + 46;
}

static void heal_done(int back, u32 blocks)
{
	char t[RT(64)];
	u32 t0, s, shown = ~0u;
	int y = ui_slim("PARTITION TABLE", "POWER: restart now");
	m_text(XL, y, back ? "The old table is back" : "Repaired", 4, C_BATT, 0);
	y += 100;
	if (back)
		m_text(XL, y, "The partitions are where they were before.", 2, C_ITEM, 0);
	else {
		m_text(XL, y, "Something moved the end of the partition", 2, C_ITEM, 0);
		m_text(XL, y + 44, "table by a few blocks. It is right again.", 2, C_ITEM, 0);
		y += 44;
	}
	y = hkv(y + 64, "Your data", "not touched", C_BATT);
	if (!back) {
		snprintf(t, sizeof(t), "end of flashinfo, %u blocks", blocks);
		y = hkv(y, "Changed", t, C_ITEM);
	}
	y = hkv(y, back ? "Other table" : "Old table", back ? "kept: fastboot oem rom heal undo" : "kept", C_ITEM);
	m_fill(60, y + 14, W - 120, 3, C_FRAME);
	y += 40;
	wait_release();
	for (t0 = cur_ms(); (s = (cur_ms() - t0) / 1000) < 8 && !detect_key(2); udelay(20000)) {
		wdt_kick();
		if (s == shown)
			continue;
		shown = s;
		snprintf(t, sizeof(t), "The phone restarts in %us.", 8 - s);
		m_fill(XL, y, W - 2 * XL, 36, C_BG);
		m_text(XL, y, t, 2, C_ITEM, 0);
		m_flush();
	}
}

static void blk_txt(char *o, u64 b)
{
	if (b >= GB / LBA)
		gb_txt(o, b * LBA);
	else if (b >= 256)
		snprintf(o, 16, "%u MB", (u32)((b + 128) >> 8));
	else
		snprintf(o, 16, "%u blocks", (u32)b);
}

/* the recorded entries that are somewhere else now; draws the first `show` at y (show 0: only counts) */
static u32 heal_list(struct gpt *g, const u8 *o, u32 n, int y, u32 show)
{
	u32 i, j, c = 0;
	char t[RT(48)], s[16], nm[40];
	for (i = 0; i < n; i++, o += 128) {
		const u8 *e = 0;
		u64 a = ent_lba(o, 0), z = ent_lba(o, 1), a2, l = z - a + 1, l2;
		if (!a && !z)
			continue;
		for (j = 0; j < g->n && !e; j++)
			if (!neq(o + 56, g->ent + 128 * j + 56, 72))
				e = g->ent + 128 * j;
		if (e && ent_lba(e, 0) == a && ent_lba(e, 1) == z)
			continue;
		if (c++ >= show)
			continue;
		if (!e)
			snprintf(t, sizeof(t), "gone");
		else {
			a2 = ent_lba(e, 0);
			l2 = ent_lba(e, 1) - a2 + 1;
			blk_txt(s, a2 > a ? a2 - a : a > a2 ? a - a2 : l2 > l ? l2 - l : l - l2);
			if (a2 != a)
				snprintf(t, sizeof(t), a2 > a ? "starts %s later" : "starts %s earlier", s);
			else
				snprintf(t, sizeof(t), l2 > l ? "%s bigger" : "%s smaller", s);
		}
		for (j = 0; j < 15 && (nm[j] = (char)o[56 + 2 * j]); j++)
			;
		nm[j] = 0;
		(m_text)(XL, y, nm, 2, C_LABEL, 0);
		m_text(330, y, t, 2, e ? C_ITEM : C_FAIL, 0);
		y += 46;
	}
	return c;
}

static const char *const heal_found[] = { "nothing found", "only a part found", "Android: found, data does not fit", "Android: found, data: unclear",
					  "Android, data: found" };
static const u8 heal_col[] = { C_FAIL, C_WARN, C_WARN, C_BATT, C_BATT };

static void heal_row(int y, int id, int on, int sug)
{
	static const char *const n[] = { "Put the old table back", "Keep the new table", "Decide later" };
	static const char *const h[] = { "Your system is still at the old places", "I changed the partitions myself", "Start Android, change nothing" };
	m_fill(60, y, W - 120, 102, on ? C_BLUE : C_BG);
	m_text(XL + 20, y + 10, n[id], 3, on ? C_WHITE : C_ITEM, 0);
	m_text(XL + 20, y + 66, h[id], 2, on ? C_WHITE : C_LABEL, 0);
	if (sug)
		m_text(XR - tw("suggested"), y + 18, "suggested", 2, on ? C_WHITE : C_SUB, 0);
}

static void heal_ask(struct gpt *g)
{
	static const char *const q[] = { "Only the table is written, no data.", "The new one is kept, so you can undo it.", "Then the phone restarts." };
	u8 *b = malloc(HEAL_BUF);
	const u8 *o = b + 2 * LBA;
	const char *e;
	char t[RT(64)];
	int id[3], nr, was, now, sug, sel, i, k, y, yr;
	u32 n, c, on;
	if (!b)
		return;
	n = heal_old(g, b, 0);
	if (!n)
		goto out;
	was = heal_marks(g, o, n);
	now = heal_marks(g, g->ent, g->n);
	/* suggested only when the system stands at one of the two and not (or worse) at the other */
	sug = was > now && was >= 3 ? 0 : now > was && now >= 3 && !g->bad ? 1 : -1;
	nr = 0;
	if (was >= 3)
		id[nr++] = 0;                   /* offered only when the system really is at the old places */
	if (!g->bad)
		id[nr++] = 1;
	id[nr++] = 2;
	for (sel = nr - 1, i = 0; i < nr; i++)
		if (id[i] == sug)
			sel = i;
	for (on = 0, i = 0; i < (int)n; i++)
		on += ent_lba(o + 128 * i, 1) != 0;
	lk_printf("[Morpheus] table: asking (old places %d, new places %d)\n", was, now);
draw:
	y = ui_slim("PARTITION TABLE", "VOL: move   POWER: select");
	m_text(XL, y, "Partitions were moved", 4, C_WARN, 0);
	m_text(XL, y + 100, "Not by Morpheus. A PC tool may have done it.", 2, C_ITEM, 0);
	m_text(XL, y + 144, "Nothing was changed. You decide.", 2, C_ITEM, 0);
	y += 198;
	c = heal_list(g, o, n, y + 66, 4);
	snprintf(t, sizeof(t), "MOVED: %u OF %u", c, on);
	m_text(XL, y + 18, t, 2, C_SUB, 0);
	y += 66 + 46 * (c > 4 ? 4 : c);
	if (c > 4) {
		snprintf(t, sizeof(t), "and %u more", c - 4);
		m_text(330, y, t, 2, C_LABEL, 0);
		y += 46;
	}
	m_text(XL, y + 18, "WHERE YOUR SYSTEM WAS FOUND", 2, C_SUB, 0);
	y = hkv(y + 66, "Old places", heal_found[was], heal_col[was]);
	y = hkv(y, "New places", heal_found[now], heal_col[now]);
	m_text(XL, y + 18, "WHAT TO DO", 2, C_SUB, 0);
	yr = y + 66;
	for (;;) {
		for (i = 0; i < nr; i++)
			heal_row(yr + 112 * i, id[i], i == sel, id[i] == sug);
		m_flush();
		k = get_key();
		if (k == 0 || k == 1) {
			sel = (sel + (k ? 1 : nr - 1)) % nr;
			continue;
		}
		if (k != 2)
			continue;
		if (id[sel] == 2)
			break;
		if (id[sel] == 1) {
			if (!heal_keep(g))
				break;
			ui_msg("Not saved", "The table could not be recorded.", "The question comes again at the next start.", 1);
			break;
		}
		if (ui_ask("Put the old table back?", q, 3, "Yes", 0) != 1)
			goto draw;
		e = heal_back(g, 0);
		if (e)                          /* the next start repairs a half written table and asks again */
			ui_msg("The table was not put back", e, "The phone restarts now.", 1);
		else
			heal_done(1, 0);
		rom_restart();
		break;
	}
out:
	free(b);
}

#ifdef MORPHEUS_PUB
/* the known small shift of the table's end, in the public release: asked first (the developer build repairs it by itself). No answer for 60 s = not now */
static int heal_fix_ask(void)
{
	static const char *const n[] = { "Repair it", "Not now" }, *const h[] = { "Writes the partition table, then restarts", "Starts Android, asks again next time" };
	int sel = 0, i, k, y = ui_slim("PARTITION TABLE", "VOL: move   POWER: select"), yr;
	u32 t0;
	m_text(XL, y, "The table needs a repair", 3, C_WARN, 0);
	m_text(XL, y + 90, "Something moved its end by a few blocks,", 2, C_ITEM, 0);
	m_text(XL, y + 134, "often a PC flash tool. Android still starts,", 2, C_ITEM, 0);
	m_text(XL, y + 178, "but Morpheus can't use more than one ROM.", 2, C_ITEM, 0);
	y = hkv(y + 242, "Your data", "not touched", C_BATT);
	y = hkv(y, "Old table", "kept, can be put back", C_ITEM);
	yr = y + 30;                            /* rom_early waited for the keys already */
	for (t0 = cur_ms();;) {
		for (i = 0; i < 2; i++) {
			m_fill(60, yr + 112 * i, W - 120, 102, i == sel ? C_BLUE : C_BG);
			m_text(XL + 20, yr + 112 * i + 10, n[i], 3, i == sel ? C_WHITE : C_ITEM, 0);
			m_text(XL + 20, yr + 112 * i + 66, h[i], 2, i == sel ? C_WHITE : C_LABEL, 0);
		}
		m_flush();
		while ((k = key_poll()) < 0) {
			wdt_kick();
			if (cur_ms() - t0 > 60000)
				return 0;
			key_wait();
		}
		t0 = cur_ms();
		if (k == 2)
			return !sel;
		if (k < 2)
			sel = !sel;
	}
}
#endif
