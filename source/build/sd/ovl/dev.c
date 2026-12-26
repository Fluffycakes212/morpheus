/* Morpheus Developer Mode (MORPHEUS_DEV, X6833B, build/build_dev.sh): menu items the storage code runs, included at
 * the end of rom.c (shares the storage.c / rom.c drawing helpers). Previews: design/dev_round1_preview.py.
 *   Boot slot b once: slot priorities in misc (AOSP bootloader_control at +0x800, CRC32) + a Morpheus record at
 *     misc +0x3f00 (bootloader vendor space, zero on the phone 2026-12-16). The UFS boot area is NOT switched (lk's
 *     set_active_slot would also start the other preloader copy, which is a different build on this phone).
 *       state 1: asked on slot a; written with the old slot bytes, then restart.
 *       early, state 1, running on _b: state 2 (this is the one boot on slot b).
 *       early, state 1, running on _a: the preloader did not take slot b: record cleared.
 *       early, state 2: old slot bytes back, record cleared, restart (-> slot a).
 *   Restore boot_a: boot_b copied over boot_a, read back and compared.
 *   Power off: confirm pop-up (default No).
 *   Developer tools: what this phone runs + the tools of the developer build. */

#define MISC_BC 0x800
#define MISC_REC 0x3f00
#define BC_MAGIC 0x42414342u            /* "BCAB" */
struct bctl {                           /* AOSP bootloader_control, 32 B */
	char sfx[4];
	u32 magic;
	u8 ver, nb, r0[2];
	u16 slot[4];                    /* bits 0-3 priority, 4-6 tries left, 7 boot successful */
	u8 r1[8];
	u32 crc;
};
struct mrec {                           /* Morpheus record, 32 B */
	char magic[8];                  /* "MORPHSLT" */
	u32 state;
	u16 a, b;                       /* slot bytes before "Boot slot b once" */
	u8 pad[12];
	u32 crc;
};

static int bc_read(struct bctl *c)
{
	return misc_io(MISC_BC, c, sizeof(*c), 0) || c->magic != BC_MAGIC || crc32(c, 28) != c->crc;
}

static int bc_write(struct bctl *c)
{
	c->crc = crc32(c, 28);
	return misc_io(MISC_BC, c, sizeof(*c), 1);
}

static int rec_read(struct mrec *m)     /* 0 = a valid record */
{
	return misc_io(MISC_REC, m, sizeof(*m), 0) || neq(m->magic, "MORPHSLT", 8) || crc32(m, 28) != m->crc;
}

static int rec_write(struct mrec *m)
{
	if (m)
		m->crc = crc32(m, 28);
	else {
		static const struct mrec zero;
		m = (struct mrec *)&zero;
	}
	return misc_io(MISC_REC, m, sizeof(*m), 1);
}

/* "the next menu has no timer": a second record behind the slot b one, written by the fastboot screen's Back to menu */
#define MISC_MENU (MISC_REC + 0x20)
static int menu_flag(int set)           /* set: write it, 0 = ok. 0: what was there (and is cleared): 1 the menu, 2 Android, 3 recovery, 4 fastboot */
{
	struct mrec m, z;
	memset(&z, 0, sizeof(z));
	if (!set) {
		if (misc_io(MISC_MENU, &m, sizeof(m), 0) || neq(m.magic, "MORPHMNU", 8) || crc32(&m, 28) != m.crc)
			return 0;
		misc_io(MISC_MENU, &z, sizeof(z), 1);
		return (int)m.state;
	}
	memcpy(z.magic, "MORPHMNU", 8);
	z.state = (u32)set;
	z.crc = crc32(&z, 28);
	return misc_io(MISC_MENU, &z, sizeof(z), 1);
}

static int on_b(void) { return slot_suffix()[1] == 'b'; }

static int has_magic(const char *name, const char *magic)      /* first 8 bytes of a partition */
{
	void *d = bio_open_by_label(name);
	char h[8];
	int r = 0;
	if (d) {
		r = bio_read(d, h, 0, 8) == 8 && !neq(h, magic, 8);
		bio_close(d);
	}
	return r;
}
static int has_boot(const char *name) { return has_magic(name, "ANDROID!"); }

/* ---------- before the menu (also on a charger boot) ---------- */
/* every start: MORPHEUS/TABLE.BIN = the table as it is now, a third copy besides the records in lk_a and lk_b. The card is switched on only when
 * the table is not the one saved last (misc +0x3fd0), and only once per table: the record is written first, so a card that makes trouble can't
 * stop every start. Not while the table was moved by something else. */
#define MISC_TSD 0x3fd0
void table_sd(void)
{
	struct gpt *g = malloc(sizeof(*g));
	struct { char magic[8]; u32 tab, crc; } m;
	char nm[16], msg[96];
	const char *e;
	u32 mb, tab;
	if (!g)
		return;
	gpt_open(g);
	if (!g->mem || !g->pri_ok || !g->bak_ok || !g->same || !sd_present())
		goto out;
	heal_look(g);
	tab = crc32(g->cur, 4096);
	if (g->rec == 3 || misc_io(MISC_TSD, &m, sizeof(m), 0) || (!neq(m.magic, "MORPHTSD", 8) && m.crc == crc32(&m, 12) && m.tab == tab))
		goto out;
	memcpy(m.magic, "MORPHTSD", 8);
	m.tab = tab;
	m.crc = crc32(&m, 12);
	if (misc_io(MISC_TSD, &m, sizeof(m), 1))
		goto out;
	e = sd_start(&mb, msg);
	if (!e)
		e = gpt_save_table(g, nm, msg);
	sd_hw_off();
	lk_printf("[Morpheus] table: MORPHEUS/TABLE.BIN %s\n", e ? e : "saved");
out:
	gpt_close(g);
	free(g);
}

void dev_early(void)
{
	struct mrec m;
	struct bctl c;
	if (rec_read(&m))
		return;
	if (m.state == 1 && on_b()) {
		m.state = 2;
		rec_write(&m);
		lk_printf("[Morpheus] slot b once: this boot\n");
		return;
	}
	if (m.state == 2 && !bc_read(&c)) {
		c.slot[0] = m.a;
		c.slot[1] = m.b;
		if (!bc_write(&c) && !rec_write(0)) {
			lk_printf("[Morpheus] slot b once: back to slot a, restart\n");
			udelay(500000);
			platform_halt(1, 1);
		}
		return;
	}
	lk_printf("[Morpheus] slot b once: not taken (state %u), record cleared\n", m.state);
	rec_write(0);
}

/* ---------- Boot slot b once ---------- */
static void slotb_once(void)
{
	static const char *const l[] = { "Slot b's boot images are used.", "The next restart goes back to slot a." };
	struct bctl c;
	struct mrec m;
	const char *e = 0;
	if (ui_ask("Start slot b once?", l, 2, "Start", 0) != 1)
		return;
	if (bc_read(&c))
		e = "Slot control in misc not readable.";
	else {
		memset(&m, 0, sizeof(m));
		memcpy(m.magic, "MORPHSLT", 8);
		m.state = 1;
		m.a = c.slot[0];
		m.b = c.slot[1];
		c.slot[1] = 0x7f;                               /* priority 15, 7 tries, not yet successful */
		c.slot[0] = (c.slot[0] & ~0xf) | 14;
		if (rec_write(&m) || rec_read(&m))
			e = "Could not write the record to misc.";
		else if (bc_write(&c)) {
			rec_write(0);
			e = "Could not write the slot control.";
		}
	}
	if (e) {
		const char *const x[] = { e, "Nothing else was changed." };
		ask("Slot b not started", x, 2, 0, C_RED);
		return;
	}
	lk_printf("[Morpheus] slot b once: restart\n");
	udelay(300000);
	platform_halt(1, 1);
}

/* ---------- Restore boot_a from boot_b ---------- */
#define CP_CHUNK 0x100000u
static const char *copy_part(const char *from, const char *to, int y)
{
	void *s = bio_open_by_label(from), *d = bio_open_by_label(to);
	u8 *buf = malloc(2 * CP_CHUNK);
	const char *e = 0;
	u64 n, off;
	char t[48];
	if (!s || !d || !buf) {
		e = !buf ? "out of memory" : "partition not found";
		goto out;
	}
	n = *(u64 *)((u8 *)s + 0x20);
	if (n != *(u64 *)((u8 *)d + 0x20)) {
		e = "the two partitions differ in size";
		goto out;
	}
	for (off = 0; off < n && !e; off += CP_CHUNK) {
		u32 k = n - off < CP_CHUNK ? (u32)(n - off) : CP_CHUNK;
		if (bio_read(s, buf, off, k) != (long)k)
			e = "read error";
		else if (bio_write(d, buf, off, k) != (long)k)
			e = "write error";
		else if (bio_read(d, buf + CP_CHUNK, off, k) != (long)k || neq(buf, buf + CP_CHUNK, k))
			e = "read back differs";
		wdt_kick();
		snprintf(t, sizeof(t), "%u / %u MB", (u32)((off + k) >> 20), (u32)(n >> 20));
		m_fill(120 + 8, y - 4, W - 256, 44, C_BG);
		m_text((W - tw(t)) / 2, y, t, 2, C_ITEM, 0);
		m_flush();
	}
out:
	if (buf)
		free(buf);
	if (s)
		bio_close(s);
	if (d)
		bio_close(d);
	return e;
}

static void restore_boot(void)
{
	static const char *const l[] = { "boot_a is overwritten.", "For when slot a won't boot.",
					 "Read back and compared after.", "VOL: choose   POWER: confirm" };
	const char *e;
	if (!confirm("Copy boot_b over boot_a?", l, 4))
		return;
	page("TOOLS  >  BACKUPS  >  REPAIR BOOT_A", "Do not turn the phone off");
	m_text(XL, 342, "Copying boot_b over boot_a ...", 2, C_ITEM, 0);
	m_flush();
	e = copy_part("boot_b", "boot_a", 422);
	if (e) {
		const char *const x[] = { e, "boot_a may be incomplete:", "copy again before you restart." };
		ask("Copy failed", x, 3, 0, C_RED);
	} else {
		const char *const x[] = { "boot_a <- boot_b, read back OK." };
		ask("boot_a restored", x, 1, 0, C_BLUE);
	}
}

/* ---------- Developer tools ---------- */
/* storage code header in an lk partition: 1 = the same as this one, 0 = another build, -1 = none */
static int lk_same(const char *name)
{
	void *d = bio_open_by_label(name);
	u8 h[64];
	int r = -1;
	if (d) {
		if (bio_read(d, h, OVL_OFF, 64) == 64 && !neq(h, "MORPHOVL", 8))
			r = !neq(h, (void *)OVL_VA, 64);
		bio_close(d);
	}
	return r;
}

/* ---------- the new menu (ui2.c look): main list + Tools / Slots / Power ----------
 * Runs from the menu's probe hook; the result goes to the asm menu in the state block (B_ACT): 0x100 | lk boot mode
 * (0 normal, 2 recovery, 0x63 fastboot). 0 = not run (no storage code): the asm menu shows as before. */
#define B_ACT (B_ROMN + 8)
#define TMR_MS 10000

#include "fm.c"
#include "tools2.c"
#include "rombk.c"
#include "bootfrom.c"
#include "settings.c"
#include "guard.c"
#include "theme.c"
#include "klog.c"
#include "roms.c"
#include "card2.c"
#include "start.c"
#include "nostart.c"
#include "shot.c"

static const char *const lv_short[] = { "none", "minimal", "standard", "strong" };
static int tools_menu(u8 *st)                   /* 0, or 0x100 | boot mode */
{
	struct pgs *p;
	int id = 1, act = 0;
	while (!act && (p = pg_new())) {
		prow(p, "< Back", 0, 0, 0);
		phead(p, "PHONE");
		prow(p, "Protection", "Block changes to important parts", lv_short[lvl_get() & 3], 1);
		prow(p, "Logs", "Kernel logs, crash report, history", ">", 2);
		prow(p, "Update Morpheus", "From a file on the SD card", ">", 3);
		phead(p, "SD CARD");
		prow(p, "Files", "Look, check, flash, delete", ">", 4);
		prow(p, "Card", "Backups of every partition, space", ">", 5);
		phead(p, "SETUP");
		prow(p, "Show Morpheus", "When this menu opens by itself", show_nm[show_mode()], 9);
		prow(p, "Settings", "Clock, language, theme", ">", 6);
		prow(p, "Device info", "Phone, memory, storage", ">", 7);
		prow(p, "Fastboot variables", "What the PC reads", ">", 8);
		id = pg_run("MENU  >  TOOLS", p, id);
		free(p);
		switch (id) {
		case 0: return 0;
		case 1: pro_menu(); break;
		case 2: logs_menu(); break;
		case 3: morph_page(st); break;
		case 4: act = fm_open(st); break;
		case 5: card_page(st); break;
		case 6: settings_menu(); break;
		case 7: info_page(); break;
		case 8: fb_vars(); break;
		case 9: show_page(); break;
		}
	}
	return act;
}

static void power_menu(u8 *st)
{
	struct ent e[] = {
		{ "< Back", 0, 0, 0 },
		{ "Reboot", "Restarts the phone.", TWO_R, 1 },
		{ "Power off", "Shuts the phone down.", 0, 2 },
		{ "Download mode", "Preloader download mode (antumbra).", 0, 3 },
	};
	static const char *const l[] = { "The phone shuts down.", "Hold POWER to start it again." };
	int sel = 1, id;
	(void)st;
	for (;;) {
		id = ui_pick("MENU  >  POWER", e, sizeof(e) / sizeof(e[0]), sel);
		for (sel = 0; e[sel].id != id; sel++)
			;
		if (id == 0)
			return;
		if (id == 1) {
			lk_printf("[Morpheus] menu: reboot\n");
			platform_halt(1, 1);
		}
		if (id == 3) {
			download_mode();
			continue;
		}
		if (ui_ask("Power off?", l, 2, "Yes", 0))
			platform_halt(2, 0);
	}
}

static void tmr_line(int y, u32 left, const char *rom)
{
	char t[64];
	m_fill(60, y - 4, W - 120, 84, C_BG);
	snprintf(t, sizeof(t), "Booting %s in %us", rom, (left + 999) / 1000);
	m_text(XL, y, t, 2, C_ITEM, 0);
	m_box(XL, y + 44, W - 2 * XL, 28, C_FRAME);
	m_fill(XL + 5, y + 49, (int)((u64)(W - 2 * XL - 10) * left / TMR_MS), 18, C_BLUE);
}

static struct fbram *fb_ram(void);

/* started on slot b although it is not the one-time boot, and there are extra ROMs (their boot images are on slot a) */
static int slotb_lock(struct gpt *g) { return on_b() && (g->nrom > 1 || g->active != 1) && !is_once(); }

static int slotb_landing(int *lock)             /* 0, or 0x100 | boot mode */
{
	struct gpt *g = malloc(sizeof(*g));
	int act = 0;
	if (!g)
		return 0;
	if (!gpt_open(g) && slotb_lock(g)) {
		*lock = 1;
		ui_top("YOU ARE ON SLOT B");
		m_flush();
		touch_begin();
		act = slot_screen(g, 1);
	}
	gpt_close(g);
	free(g);
	return act;
}

static int real_crash(const u8 *st);
#include "splash.c"

static int try_page(u8 *st);
#define MAIN_Y 1288                     /* the rows sit at the bottom, in reach of the thumb (design/suggested/menu-bottom) */
void ui_main(u8 *st)
{
	char sn[64], cr[64], sh[48], rh[48];
	const char *rom;
	const char *rsn = *(const char **)(st + B_REASON_);
	struct ent e[] = {
		{ sn, sh, TWO, 0 },
		{ "ROMs", "Start, try, flash, update, back up", 1, 1 },
		{ "Recovery", rh, TWO, 2 },
		{ "Fastboot", "Flash from the PC", TWO, 3 },
		{ "Tools", "Protection, logs, files, settings", 1, 4 },
		{ "Power", "Restart, power off, download mode", 1, 5 },
	};
	struct lst l = { 0, e, 6, 0, 0 };
	int crash = real_crash(st), lock = 0, run, sel = 0, k, ty, id, tried = 0, act, fbmenu, noopt = 0, quiet = 0, stay = 0, asked = 0, pic;
	u32 dl = 0, step = ~0u, now, left;
	*(u32 *)(st + B_ACT) = 0;
	lang_on(1);                                     /* RAM for the touch state, settings, language */
	if (GR())
		GR()->crash = crash;
	crash_count(crash);
#ifdef PANEL_W
	if (!scr_map(st))                               /* no memory for the canvas: the plain asm menu */
		return;
#endif
	anim_begin(st);
	fbmenu = menu_flag(0);
	act = 0;
	if (on_b()) {
		wait_release();
		act = slotb_landing(&lock);
	}
	if (act)
		goto leave;
	if (!lock && fbmenu > 1) {                      /* fastboot's Restart page */
		rom = *(const char **)(st + B_ROMN);
		rom = rom ? rom : "Android";
		ui_top(0);
		ui_foot("");
		act = fbmenu == 2 ? ACT_NORMAL : fbmenu == 3 ? ACT_RECOVERY : 0x163;
		goto leave;
	}
	if (!lock && !fbmenu && fst_look() >= FST_N) {   /* an extra ROM that never comes up: Main (start.c); back here = the user stays */
		fst_page();
		stay = 1;
	}
	run = !crash && !lock && !fbmenu && !stay;
	k = show_mode();
	if (!lock && !fbmenu && !stay && (act = nk_look(k == 2)) != NK_NO) {     /* the last start came to nothing (nostart.c) */
		wait_release();
		touch_begin();
		tried = stay = 1;
		run = 0;
		act = nk_page(st, act);
		if (act)
			goto leave;
	}
	act = 0;
	if (((run && k != 1) || (crash && k == 2 && !lock && !fbmenu && !stay)) && (k = splash(k == 2)) >= 0) {   /* the start screen; after a crash the menu opens by itself, unless hidden */
		run = 0;
		if (!k)
			fst_clear();                    /* opened by the user: not a ROM that fails by itself */
		if (k) {
			quiet = 1;
			act = ACT_NORMAL;
			goto leave;
		}
	}
	wait_release();
	if (run)
		dl = cur_ms() + TMR_MS;
redraw:
	rom = *(const char **)(st + B_ROMN);            /* the settings may have changed it */
	if (!rom)
		rom = "Android";
	snprintf(sn, sizeof(sn), "Start %s", rom);
	{
		u32 av = android_ver();
		if (av)
			snprintf(sh, sizeof(sh), "Android %u, slot %s", av, slot_suffix() + 1);
		else
			snprintf(sh, sizeof(sh), "Slot %s", slot_suffix() + 1);
	}
	snprintf(rh, sizeof(rh), "Of %s, the ROM in use", rom);
	step = ~0u;
	ui_top(0);
	pic = crash ? 0 : pic_now();            /* after a crash the place belongs to the facts */
	pic_frame(pic, 0);
	l.y0 = MAIN_Y;
	ui_foot("VOL: move   POWER: select");
	ui_list_draw(&l, sel);
	ty = ui_help_y(&l) + 44;
	m_fill(60, ty - 30, W - 120, 3, C_FRAME);
	if (crash) {
		int cy = 340;
		m_text(XL, ty, "Auto boot off: last boot crashed", 2, C_WARN, 0);
		if (lvl_get() != LV_NONE) {             /* design/guard2_preview.py g2_menu */
			snprintf(cr, sizeof(cr), "Protection stays on: %s", lv_name[lvl_get()]);
			(m_text)(XL, cy, cr, 2, C_BATT, 0);
			m_text(XL, cy + 46, "To start once without it: Tools > Protection", 2, C_LABEL, 0);
			m_fill(60, cy + 116, W - 120, 3, C_FRAME);
			cy += 146;
		}
		m_text(XL, cy, "LOG", 2, C_LABEL, 6);
		snprintf(cr, sizeof(cr), "Last boot crashed: %s", rsn ? rsn : "?");
		m_text(XL, cy + 48, "[WARN]", 2, C_WARN, 0);
		m_text(XL + 120, cy + 48, cr, 2, C_ITEM, 0);
		if (CR() && opt_any(CR()->act)) {
			m_text(XL, cy + 96, "[INFO]", 2, C_INFO, 0);
			m_text(XL + 120, cy + 96, "This ROM has boot options of yours", 2, C_ITEM, 0);
		}
	} else if (!run)
		m_text(XL, ty, fbmenu ? "Back from fastboot: auto boot is off this time." : "Auto boot stopped", 2, C_LABEL, 0);
	else
		tmr_line(ty, (int)(dl - cur_ms()) > 0 ? dl - cur_ms() : 0, rom);
	m_flush();
	if (tried && !run && !crash && !lock && !asked) {       /* a zip was tried in another ROM: how was it? */
		asked = 1;
		if ((act = try_page(st)) > 0)
			goto leave;
		if (!act)
			goto redraw;
		act = 0;
	}
	if (!tried) {                                   /* the menu is up: now the touch firmware (~1 s) */
		tried = 1;
		if (!touch_begin()) {
			ui_foot("VOL: move   POWER: select");
			m_flush();
		}
		if (!run && !crash && !lock)
			goto redraw;
	}
	for (;;) {
		wdt_kick();
		k = key_poll();
		if (run && (k >= 0 || (TU() && TU()->down))) {
			run = 0;
			m_fill(60, ty - 4, W - 120, 84, C_BG);
			m_text(XL, ty, "Auto boot stopped", 2, C_LABEL, 0);
			m_flush();
		}
		if (k == 0 || k == 1) {
			ui_move(&l, &sel, k);
			continue;
		}
		if (k == 2) {
			id = e[sel].id;
			if (id == 0)
				act = lock ? slotb_landing(&lock) : ACT_NORMAL;
			else if (id == 1)
				act = warn_page() ? roms_menu(st) : 0;
			else if (id == 2)
				act = ACT_RECOVERY;
			else if (id == 3)
				act = 0x163;
			else if (id == 4)
				act = tools_menu(st);
			else
				power_menu(st);
			if (!act)
				goto redraw;
			if (crash && act == ACT_NORMAL && GR() && GR()->row >= 2 && lvl_get() != LV_NONE) {
				k = crash_ask();                /* 2 crashes in a row with protection on */
				if (k < 0) {
					ram_drop();
					goto redraw;
				}
				GR()->once = k == 1;
			}
			if (crash && act == ACT_NORMAL && CR() && opt_any(CR()->act)) {
				k = opt_crash();
				if (!k) {
					ram_drop();
					goto redraw;
				}
				noopt = k == 2;
			}
			goto leave;
		}
		if (run) {
			now = cur_ms();
			if ((int)(dl - now) <= 0) {
				act = ACT_NORMAL;
				goto leave;
			}
			left = dl - now;
			if (left / 100 != step) {
				step = left / 100;
				tmr_line(ty, left, rom);
				m_flush();
			}
		}
		clock_tick();
		if (pic && pic_due())
			pic_frame(pic, 1);
		key_wait();
	}
leave:
	if (act == ACT_RECOVERY && GR()) {              /* would the level stop a flash there? */
		if (lvl_now() >= LV_STD) {
			k = rec_ask(0);
			if (k < 0) {
				ram_drop();
				goto redraw;
			}
			GR()->less = k;
		}
		GR()->asked = 1;
	}
	if (act == ACT_NORMAL && !(TU() && TU()->rb) && boot_bad()) {   /* nothing to start in there: say so instead of hanging */
		if (quiet)
			wait_release();
		quiet = 0;
		if (!tried)
			tried = 1, touch_begin();
		run = 0;
		act = nk_page(st, NK_BAD);
		if (!act)
			goto redraw;
		if (act == ACT_NORMAL && boot_bad())
			goto redraw;
	}
	if (lock && act == ACT_NORMAL && !slotb_stay_once())    /* extra ROMs: slot b only with a way back to a */
		goto redraw;
	rom = *(const char **)(st + B_ROMN);
	if (!rom)
		rom = "Android";
	if (quiet)
		goto quiet;
	snprintf(cr, sizeof(cr), act == 0x163 ? "Entering fastboot ..." : act == ACT_RECOVERY ? "Starting recovery ..." : "Starting %s ...", rom);
	touch_end();
	m_fill(0, FOOT_Y - 8, 700, 40, C_BG);
	m_text(XL, FOOT_Y, cr, 2, C_WHITE, 0);
	m_flush();
quiet:
	lk_printf("[Morpheus] menu: boot choice %#x\n", act);
	nk_put(act == ACT_NORMAL ? 1 : 0, CR() ? CR()->act : 0, 0);
	if (act == ACT_NORMAL && CR() && !noopt)
		opt_apply(CR()->act);
	anim_end(act != 0x163 && !quiet);               /* from the start screen the picture stays until Android draws */
	*(u32 *)(st + B_ACT) = (u32)act;
#ifdef PANEL_W
	scr_unmap(st);
#endif
}

/* ---------- the new fastboot screen (design/fastboot2_preview.py -> fb2_*.png) ----------
 * Fed by resident hooks (build/sd/sd.c): the asm screen draw and every asm LOG event come here first (fbs / fbl), the
 * USB receive loop reports progress, the "flash:" guard asks about lk / preloader. State lives in one RW page mapped
 * at OVL_RAM (the storage code has no .data); tpidr_el0 of each thread points at it once seen (fast ovl_load). */
void m_grestore(void);
#define FB_HN 16
#define T_OK_ 0
#define T_FAIL_ 2
#define T_RUN_ 4
struct fbh { int tag; u32 ms; char cmd[48], why[60]; };
struct fbx;
struct fbram {
	u64 magic, self;
	void *fn;
	u8 st[0x200] __attribute__((aligned(16)));      /* drawing state block (x28) */
	int allow_lk, n, started, refused, in;          /* in: drawing is set up (fbx.c fx_in) */
	struct fbx *x;                                  /* target ROM, session log, writing ... (fbx.c) */
	u32 t0, rx_t0, rx_last, rx_done, rx_total, dl_bytes, wr_t0;
	int run;                                        /* 0 idle, 1 download, 2 flash, 3 other */
	char romn[24], roms[32], part[40];
	struct fbh h[FB_HN];
	int arm, tinit, kheld;                           /* Back to menu: asked once; touch tried (2 = off for good); keys held */
	u32 armt, armd;
	void *put;                                      /* put.c: a file being sent to the SD card */
	u64 put_done, put_total;
	char put_name[48];
	struct stk stk;                                 /* the storage code's own stack (ovl.c) */
};
_Static_assert(sizeof(struct fbram) <= 0x1000, "fastboot state does not fit its page");

static struct fbram *fb_ram(void)
{
	struct fbram *r = (struct fbram *)OVL_RAM;
	u64 t;
	u8 *raw, *buf;
	void *va = (void *)OVL_RAM;
	int e;
	__asm__ volatile("mrs %0, tpidr_el0" : "=r"(t));
	if (t == OVL_RAM)
		return r;
	raw = malloc(0x4000);
	if (!raw)
		return 0;
	buf = (u8 *)(((u64)raw + 0xfff) & ~0xfffUL);
	memset(buf, 0, 0x3000);
	e = vmm_alloc_physical(kernel_aspace, "morphram", 0x3000, &va, 12, (u64)buf - 0xffff000000000000UL, 1, 0x10);
	if (e) {
		free(raw);
		if (e != -5)
			return 0;               /* -5: mapped earlier in this boot (another thread) */
	} else {
		r->magic = RAM_MAGIC;
		r->self = OVL_RAM;
		r->fn = (void *)ovl_main;
	}
	if (r->magic != RAM_MAGIC)
		return 0;
	__asm__ volatile("msr tpidr_el0, %0" ::"r"((u64)OVL_RAM));
	return r;
}

/* the own stack: painted once, so the deepest use shows; told to lk's log when it grew by 1 KB or more */
#define STK_FILL 0x4d4f50534853544bUL
struct stk *stk_get(void)
{
	struct fbram *r = fb_ram();
	return r ? &r->stk : 0;
}

void stk_paint(u8 *b)
{
	u64 *p = (u64 *)b, *e = (u64 *)(b + STK_SIZE);
	while (p < e)
		*p++ = STK_FILL;
}

void stk_say(struct stk *k)
{
	const u64 *p = (const u64 *)k->base, *e = (const u64 *)(k->base + STK_SIZE - k->max);
	while (p < e && *p == STK_FILL)
		p++;
	if (p == e || (u32)((const u8 *)e - (const u8 *)p) < 1024)
		return;
	k->max = (u32)(k->base + STK_SIZE - (const u8 *)p);
	lk_printf("[Morpheus] stack: %u of %u B used%s\n", k->max, STK_SIZE, *(const u64 *)k->base == STK_FILL ? "" : ", FULL");
}


#include "fbx.c"

/* the parts of the screen; y positions as in the previews. Everything is drawn into the menu's second buffer (anim.c), zflush() shows it */
#define FB_CARD 322
#define FB_KV 500
#define FB_BODY 714                     /* rows, or the bars of a command that sends or writes */
#define FB_BTN 2070
#define FB_BTNH 170
#define FB_BACK 8                       /* x->sel: the button; 1..7 the rows */

static int fb_busy(struct fbram *r)
{
	struct fbx *x = r->x;
	return r->refused || r->run == 1 || r->run == 2 || x->ph || x->wait || r->put_total || (x->hold && (int)(x->hold - cur_ms()) > 0);
}

static void fb_speed(char *o, u32 n, u64 done, u64 tot, u32 t0)         /* "31 MB/s . about 4 s left" */
{
	u32 ms = cur_ms() - t0, kb = ms ? (u32)(done * 1000 / ms >> 10) : 0, s;
	if (ms < 400 || kb < 100) {
		snprintf(o, n, "do not unplug");
		return;
	}
	s = (u32)((tot - done) / 1024 / kb) + 1;
	if (s < 120)
		snprintf(o, n, "%u MB/s . about %u s left . do not unplug", kb >> 10, s);
	else
		snprintf(o, n, "%u MB/s . about %u min left . do not unplug", kb >> 10, s / 60);
}

static void fb_card(struct fbram *r)
{
	struct fbx *x = r->x;
	char t[RT(64)], sub[80], nm[RN(8)];
	int c = C_LABEL;
	if (x->wait) {
		snprintf(t, sizeof(t), "Waiting for you");
		snprintf(sub, sizeof(sub), "Answer on the phone, the PC waits");
		c = C_WARN;
	} else if (r->refused) {
		snprintf(t, sizeof(t), "%s NOT written", r->part);
		snprintf(sub, sizeof(sub), "This image can burn the eFuse");
		c = C_FAIL;
	} else if (x->ph) {
		fx_name(x, nm);
		if (x->ph == 1)
			snprintf(t, sizeof(t), "Saving the old %s", x->show);
		else if (x->ph == 3)
			snprintf(t, sizeof(t), "Comparing %s", x->show);
		else if (fx_other(x))
			snprintf(t, sizeof(t), "Writing %s of %s", x->show, nm);
		else
			snprintf(t, sizeof(t), "Writing %s", x->show);
		fb_speed(sub, sizeof(sub), x->done[x->ph], x->tot[x->ph], x->t0);
		c = x->ph == 3 ? C_READ : C_BATT;
	} else if (r->run == 1) {
		snprintf(t, sizeof(t), "Receiving  %u%%", r->rx_total ? (u32)((u64)r->rx_done * 100 / r->rx_total) : 0);
		fb_speed(sub, sizeof(sub), r->rx_done, r->rx_total, r->rx_t0);
		c = C_READ;
	} else if (r->run == 2) {
		snprintf(t, sizeof(t), "Writing %s", r->part);
		snprintf(sub, sizeof(sub), "Do not unplug");
		c = C_BATT;
	} else if (r->run == 3) {
		snprintf(t, sizeof(t), "Working");
		snprintf(sub, sizeof(sub), "%s", r->h[(r->n - 1) % FB_HN].cmd);
		c = C_ITEM;
	} else if (x->what[0]) {
		snprintf(t, sizeof(t), "%s", x->what);
		snprintf(sub, sizeof(sub), "%s", x->sub);
		c = x->col;
	} else if (!r->started) {
		snprintf(t, sizeof(t), "Waiting for USB");
		snprintf(sub, sizeof(sub), "Run fastboot on the PC");
	} else {
		snprintf(t, sizeof(t), "Ready");
		snprintf(sub, sizeof(sub), "Connected . waiting for a command");
		c = C_OK;
	}
	m_fill(60, FB_CARD, W - 120, 150, C_BG);
	m_box(60, FB_CARD, W - 120, 150, c);
	m_box(64, FB_CARD + 4, W - 128, 142, c);
	m_fill(84, FB_CARD + 40, 20, 20, c);
	(m_text)(124, FB_CARD + 28, t, slen(t) <= 36 ? 3 : 2, C_WHITE, 0);
	clip(124, FB_CARD + 92, sub, 2, C_LABEL, W - 124 - 80);
}

static void fb_kv(struct fbram *r)
{
	struct fbx *x = r->x;
	char t[48];
	int v = batt_level(), y = FB_KV;
	x->chg = charging();
	m_fill(60, y, W - 120, 4 * 46, C_BG);
	m_text(XL, y, "Battery", 2, C_LABEL, 0);
	if (v < 0)
		snprintf(t, sizeof(t), x->chg ? "not known, charging" : "not known");
	else
		snprintf(t, sizeof(t), x->chg ? "%d %%, charging" : "%d %%", v);
	(m_text)(330, y, t, 2, x->chg || v >= BATT_MIN ? C_BATT : C_WARN, 0);
	m_text(XL, y += 46, "Cable", 2, C_LABEL, 0);
	m_text(330, y, !x->chg ? "not connected" : r->started ? "connected to a PC" : "connected", 2, x->chg ? C_BATT : C_ITEM, 0);
	m_text(XL, y += 46, "SD card", 2, C_LABEL, 0);
	(m_text)(330, y, x->sdt[0] ? x->sdt : "...", 2, C_ITEM, 0);
	m_text(XL, y += 46, "Device", 2, C_LABEL, 0);
	(m_text)(330, y, MODEL_CHIP " . Morpheus " VER_NO, 2, C_ITEM, 0);
	m_fill(60, y + 50, W - 120, 3, C_FRAME);
}

static int fb_bar(int y, const char *l, const char *rt, u32 pct, int c)
{
	m_fill(60, y - 4, W - 120, 96, C_BG);
	(m_text)(XL, y, l, 2, C_ITEM, 0);
	(m_text)(XR - (int)slen(rt) * CW * 2, y, rt, 2, C_ITEM, 0);
	m_box(XL, y + 44, W - 2 * XL, 34, C_FRAME);
	m_fill(XL + 6, y + 50, (int)((u64)(W - 2 * XL - 12) * (pct > 100 ? 100 : pct) / 100), 22, c);
	return y + 104;
}

static void fb_amt(char *t, u32 n, u64 done, u64 tot)
{
	char a[16], b[16];
	fsz(a, done);
	fsz(b, tot);
	snprintf(t, n, done >= tot ? "%s / %s   done" : "%s / %s", a, b);
}

/* the target and one bar per step; returns the y behind them */
static int fb_bars(struct fbram *r)
{
	struct fbx *x = r->x;
	char t[RT(48)], nm[RN(8)], l[48];
	int y = FB_BODY, n = 1, o = fx_other(x), i;
	if (r->refused) {                               /* a stock lk: why, and what to do */
		static const char *const w[] = { "A stock lk can burn the eFuse on this phone", "(Disable_BROM_CMD: once, for good).",
						 "If you really mean it, first run:", "  fastboot oem morpheus allow-lk" };
		m_fill(60, y, W - 120, 200, C_BG);
		for (i = 0; i < 4; i++)
			m_text(XL, y + 6 + 44 * i, w[i], 2, i < 2 ? C_FAIL : i == 3 ? C_SUB : C_ITEM, 0);
		return y + 200;
	}
	fx_name(x, nm);
	m_fill(60, y, W - 120, 102, C_BG);
	m_box(60, y, W - 120, 102, o ? C_WARN : C_FRAME);
	snprintf(t, sizeof(t), "Target: %s", nm);
	(m_text)(XL + 20, y + 10, t, 3, o ? C_WARN : C_ITEM, 0);
	m_text(XL + 20, y + 64, o ? "Not the ROM in use. The others are not touched" : "The ROM in use", 2, C_LABEL, 0);
	y += 130;
	if (x->wait)
		return y;
	if (r->rx_total && (r->run || x->hold)) {
		fb_amt(t, sizeof(t), r->rx_done, r->rx_total);
		snprintf(l, sizeof(l), "%d Receive", n++);
		y = fb_bar(y, l, t, (u32)((u64)r->rx_done * 100 / r->rx_total), C_READ);
	}
	if (r->put_total) {                             /* put.c: a file going to the SD card */
		fb_amt(t, sizeof(t), r->put_done, r->put_total);
		snprintf(l, sizeof(l), "%d To the SD card", n++);
		y = fb_bar(y, l, t, (u32)(r->put_done * 100 / r->put_total), C_RED);
		clip(XL, y - 14, r->put_name, 2, C_LABEL, XR - XL);
		y += 34;
	} else if (x->ph) {
		for (i = 1; i < 4; i++) {
			if ((i == 1 && !x->save) || (i == 3 && !x->chk))
				continue;
			if (i == 1)
				snprintf(l, sizeof(l), "%d Save the old one to the SD card", n++);
			else if (i == 2)
				snprintf(l, sizeof(l), "%d Write %s", n++, x->show);
			else
				snprintf(l, sizeof(l), "%d Read back and compare", n++);
			if (i > x->ph)
				snprintf(t, sizeof(t), "waiting");
			else
				fb_amt(t, sizeof(t), x->done[i], x->tot[i]);
			y = fb_bar(y, l, t, x->tot[i] ? (u32)(x->done[i] * 100 / x->tot[i]) : 0, i == 3 ? C_READ : C_RED);
		}
	} else if (r->run == 2) {                       /* lk writes it itself and does not say how far it is */
		snprintf(l, sizeof(l), "%d Write %s", n++, r->part);
		snprintf(t, sizeof(t), "writing");
		y = fb_bar(y, l, t, 50, C_RED);
	}
	return y;
}

static int fb_rows(struct fbram *r)             /* the rows of the first page */
{
	struct fbx *x = r->x;
	struct pgs *p = &x->pg;
	char t[RT(48)], nm[RN(8)];
	u32 ok, bad;
	int i, y = FB_BODY, o = fx_other(x);
	memset(p, 0, sizeof(*p));
	if (x->un) {
		snprintf(t, sizeof(t), "Put the old %s back", x->un_show);
		if (x->un_tm[0])
			snprintf(nm, sizeof(nm), "%s", x->un_tm);
		prow(p, pcpy(p, t), 0, ">", 1);
		snprintf(t, sizeof(t), x->un_tm[0] ? "Saved before flashing, %s" : "Saved before flashing", x->un_tm);
		p->e[0].b = pcpy(p, t);
	}
	fx_name(x, nm);
	snprintf(t, sizeof(t), "Target: %s", nm);
	prow(p, pcpy(p, t), 0, ">", 2);
	if (o)
		p->e[p->n - 1].c = C_WARN;
	snprintf(t, sizeof(t), "Files you flash go into %s, slot %s", nm, slot_suffix() + 1);
	p->e[p->n - 1].b = o ? "Not the ROM in use. The others are not touched" : pcpy(p, t);
	prow(p, "Flash from the SD card", "Without a PC", ">", 3);
	fx_count(x, &ok, &bad);
	snprintf(t, sizeof(t), "%u commands, %u failed", ok + bad, bad);
	prow(p, "Session log", pcpy(p, t), ">", 4);
	prow(p, "Commands", "All commands stock fastboot does not have", ">", 5);
	snprintf(t, sizeof(t), "Check: %s . Save the old one: %s . Ask: %s", tr(sf(SF_NOCHK) ? "off" : "on"), tr(sf(SF_SAVE) ? "on" : "off"), tr(sf(SF_NOASK) ? "off" : "on"));
	prow(p, "Safety", pcpy(p, t), ">", 6);
	prow(p, "Restart", "Android, recovery, fastboot, power off", ">", 7);
	if (x->sel < 2 - x->un || x->sel > FB_BACK)
		x->sel = 2;
	for (i = 0; i < p->n; i++) {
		p->ys[i] = y;
		y += pe_h(&p->e[i]);
		pe_draw(p, i, p->e[i].id == x->sel);
	}
	return y + 6;
}

static void fb_hist(struct fbram *r, int y0)
{
	int i, y = y0 + 74, first = r->n > FB_HN ? r->n - FB_HN : 0, rows = 0;
	char t[16];
	m_fill(60, y0, W - 120, FB_BTN - 24 - y0, C_BG);
	m_fill(60, y0, W - 120, 3, C_FRAME);
	m_text(XL, y0 + 24, "LAST COMMANDS", 2, C_LABEL, 0);
	for (i = r->n - 1; i >= first; i--) {           /* the newest ones that fit */
		int h = r->h[i % FB_HN].why[0] ? 88 : 44;
		if (y + h > FB_BTN - 20)
			break;
		y += h;
		rows++;
	}
	for (i = r->n - rows, y = y0 + 74; i < r->n; i++) {
		struct fbh *h = &r->h[i % FB_HN];
		int c = h->tag == T_OK_ ? C_OK : h->tag == T_FAIL_ ? C_FAIL : h->tag == T_RUN_ ? C_WHITE : C_INFO;
		m_text(XL, y, h->tag == T_OK_ ? "OK" : h->tag == T_FAIL_ ? "FAIL" : h->tag == T_RUN_ ? ".." : "--", 2, c, 0);
		clip(XL + 90, y, h->cmd, 2, C_ITEM, XR - XL - 210);
		if (h->tag != T_RUN_) {
			snprintf(t, sizeof(t), "%u.%u s", h->ms / 1000, h->ms % 1000 / 100);
			m_text(XR - tw(t), y, t, 2, C_LABEL, 0);
		}
		y += 44;
		if (h->why[0]) {
			clip(XL + 90, y, h->why, 2, C_FAIL, XR - XL - 90);
			y += 44;
		}
	}
}

/* "< Back to menu", above the footer: tap twice, or POWER twice on it. Grey while a command runs */
static void fb_btn(struct fbram *r)
{
	u32 el = cur_ms() - r->armt;
	int lock = r->run != 0 || r->x->ph, on = !lock && r->x->sel == FB_BACK, c = lock ? C_SOON : on ? C_WHITE : C_FRAME;
	const char *a = r->arm ? "Tap again to go back" : "< Back to menu",
		   *b = r->arm ? (touch_on() ? "Or press POWER. The USB connection ends." : "Press POWER again. The USB connection ends.") :
			r->run == 1 || r->run == 2 || r->x->ph ? "Locked while a file is received or written." : lock ? "Locked while a command runs." :
			touch_on() ? "Tap twice. The phone restarts into Morpheus." : "Press POWER twice: restarts into Morpheus.";
	if (r->arm && !touch_on())
		a = "Go back?";
	m_fill(60, FB_BTN - 20, W - 120, FB_BTNH + 30, C_BG);
	if (r->arm || on)
		m_fill(60, FB_BTN, W - 120, FB_BTNH, C_BLUE);
	if (r->arm)
		m_fill(60, FB_BTN + FB_BTNH - 10, (int)((u64)(W - 120) * (el < TWO_MS ? TWO_MS - el : 0) / TWO_MS), 10, C_WHITE);
	else {
		m_box(60, FB_BTN, W - 120, FB_BTNH, c);
		m_box(62, FB_BTN + 2, W - 124, FB_BTNH - 4, c);
	}
	ctext(FB_BTN + 34, a, 3, lock ? C_SOON : C_WHITE);
	ctext(FB_BTN + 102, b, 2, r->arm || on ? C_WHITE : lock ? C_SOON : C_LABEL);
	if (!lock)
		zadd(60, FB_BTN, W - 120, FB_BTNH, on, 1, 0);
}

static void fb_full(struct fbram *r)
{
	int y;
	if (!r->romn[0]) {                      /* once (and after a change of the settings): the ROM in use */
		struct gpt *g = malloc(sizeof(*g));
		u32 i, k = 0;
		if (g && !gpt_open(g)) {
			for (i = 0; i < g->nrom; i++)
				k += g->rom[i].state == R_READY;
			rom_name(r->romn, g->active);
			if (CR())
				CR()->act = g->active;
			snprintf(r->roms, sizeof(r->roms), "%u installed", k);
		} else
			snprintf(r->romn, sizeof(r->romn), "?");
		if (g) {
			gpt_close(g);
			free(g);
		}
	}
	*(const char **)(r->st + B_ROMN) = r->romn;
	*(const char **)(r->st + B_DESC(ROMSEL)) = r->roms;
	ui_top("FASTBOOT");
	ui_foot(r->run == 1 || r->run == 2 || r->x->ph ? "Do not unplug the cable" : touch_on() ? "TOUCH or VOL / POWER" : "VOL: move   POWER: select");
	fb_card(r);
	fb_kv(r);
	y = fb_busy(r) ? fb_bars(r) : fb_rows(r);
	fb_hist(r, y);
	fb_btn(r);
}

static void fb_cmd_text(char *o, u32 n, const char *c)
{
	u32 i;
	for (i = 0; i + 1 < n && c[i]; i++)
		o[i] = c[i] == ':' ? ' ' : c[i];
	o[i] = 0;
}

/* draw a part of the fastboot screen: 0 = all, 1 = the button, 2 = the last words before the restart, 3 = card and bars. 0 = no display */
static int fb_draw(struct fbram *r, int what)
{
	struct fxin s;
	fx_in(r, &s);
	if (s.ok) {
		if (!what)
			fb_full(r);
		else if (what == 1)
			fb_btn(r);
		else if (what == 3) {
			fb_card(r);
			fb_bars(r);
		} else {
			m_fill(60, FB_BTN - 20, W - 120, FB_BTNH + 30, C_BG);
			ctext(FB_BTN + 60, "Restarting into Morpheus ...", 3, C_WHITE);
		}
		zflush();
	}
	fx_out(r, &s);
	return s.ok;
}

static void fb_back(struct fbram *r)            /* asked for a second time: go */
{
	int e;
	if (!r->arm) {
		r->arm = 1;
		r->armt = r->armd = cur_ms();
		fb_draw(r, 1);
		return;
	}
	fb_draw(r, 2);
	touch_end();
	e = menu_flag(1);
	lk_printf("[Morpheus] fastboot: back to the menu%s\n", e ? " (timer flag not written)" : "");
	udelay(300000);
	platform_halt(1, 1);
}

static void fb_key(struct fbram *r, int k, void *ev)
{
	struct fbx *x = r->x;
	struct tui *u = TU();
	struct pgs *p = &x->pg;
	int i, n, cur, old;
	if (r->refused || x->hold) {                    /* the text about a refused lk, or the bar of a finished download: the rows come back first */
		i = r->refused;
		r->refused = 0;
		x->hold = 0;
		fb_draw(r, 0);
		if (i && x->sel != FB_BACK)
			return;
	}
	n = p->n + 1;
	cur = p->n;
	if (k == 0 || k == 1) {
		r->arm = 0;
		for (i = 0; i < p->n; i++)
			if (p->e[i].id == x->sel)
				cur = i;
		old = cur;
		cur = (cur + (k ? 1 : n - 1)) % n;
		x->sel = cur == p->n ? FB_BACK : p->e[cur].id;
		if (old < p->n)
			pe_draw(p, old, 0);
		if (cur < p->n)
			pe_draw(p, cur, 1);
		fb_btn(r);
		zflush();
		return;
	}
	if (k != 2)
		return;
	if (x->sel == FB_BACK) {
		fb_back(r);
		return;
	}
	r->arm = 0;
	if (u && x->sel != 3)                           /* the SD card page keeps the card open: USB waits */
		u->ev = ev;
	switch (x->sel) {
	case 1: fx_undo(r); break;
	case 2: fx_target(r); break;
	case 3: fx_sd(r); break;
	case 4: fx_logpage(r); break;
	case 5: fx_cmdpage(); break;
	case 6: fx_safety(r); break;
	case 7: fx_restart(r); break;
	}
	if (u)
		u->ev = 0;
	fb_draw(r, 0);
}

/* nothing came over USB for a moment: look at the keys and the glass. 1 = somebody uses the phone */
static int fb_idle(struct fbram *r, void *ev)
{
	struct tui *u = TU();
	struct fbx *x = r->x;
	struct fxin s;
	u32 now = cur_ms();
	int k, used = 0, c;
	if (r->run || !r->self || !x || !u)
		return 0;
	if (!r->tinit) {
		r->tinit = 1;
		r->kheld = 1;                           /* the key that opened fastboot must be let go first */
		touch_begin();
		fx_sdtext(x);
		u->guard = cur_ms() + GUARD_MS;
		fb_draw(r, 0);
		return 0;
	}
	if (r->kheld) {
		r->kheld = detect_key(0) || detect_key(1) || detect_key(2);
		return 0;
	}
	if (x->hold && (int)(now - x->hold) >= 0) {     /* a download was not followed by a flash */
		x->hold = 0;
		fb_draw(r, 0);
	}
	if (now - x->look >= 1000 && !u->go && !u->down && !r->arm) {
		x->look = now;
		c = charging();
		if (c != x->chg) {
			fx_log(x, 9, c ? "cable connected, charging" : "cable removed");
			if (!c)
				r->started = 0;
			fb_draw(r, 0);
		}
		if (!r->put && sd_present() != x->sd) {
			fx_sdtext(x);
			fb_draw(r, 0);
		} else if (!x->sdt[0] && !r->put) {
			fx_sdtext(x);
			fb_draw(r, 0);
		}
		if (u->clk[0] && clock_due(u))
			fb_draw(r, 0);
	}
	fx_in(r, &s);
	if (s.ok) {
		do {
			k = key_poll();
			if (k >= 0) {
				used = 1;
				fb_key(r, k, ev);
			}
		} while (u->go && !u->uev);
		now = cur_ms();
		if (r->arm && now - r->armt >= TWO_MS && !(u->on && u->down)) {
			r->arm = 0;
			fb_draw(r, 1);
		} else if (r->arm && now - r->armd >= 50) {
			r->armd = now;
			fb_draw(r, 1);
		}
	}
	fx_out(r, &s);
	return used;
}

/* instead of lk's event_wait_timeout(event, ms) in the USB receive loop and in the wait for a cable (resident hk_uwait):
 * the same wait in 15 ms pieces, with a look at the keys and the glass between them. Same thread as the commands, so
 * nothing is drawn twice at a time and the button cannot act during a command */
#define E_TIMEOUT -13
static int fb_wait(struct fbram *r, void *ev, u32 ms)
{
	struct tui *u = TU();
	u32 t0 = cur_ms();
	int e;
	for (;;) {
		e = event_wait_timeout(ev, ms < 15 ? ms : 15);
		if (e != E_TIMEOUT || (ms != ~0u && cur_ms() - t0 >= ms))
			return e;
		if (r && fb_idle(r, ev))
			t0 = cur_ms();                  /* lk restarts after 60 s without a cable: not while the phone is used */
		if (u && u->uev) {                      /* a page saw the command first */
			u->uev = 0;
			return u->evr;
		}
	}
}

/* one event; 1 = handled (the asm draws nothing) */
static int fb_event(const u64 *v);
/* The asm menu calls every watchdog reset with a hardware-reset bit a crash; on this phone EVERY restart is one ("HW_reboot",
 * Android's bootreason too). A crash is a reset that lk also gives an exception type for: watchdog, kernel panic, hang, mrdump, lk crash. */
static int real_crash(const u8 *st)
{
	u32 t = 0;
	if (!*(const u32 *)(st + B_CRASH_))
		return 0;
	return wdt_exp(&t) && t >= 1 && t <= 6;
}

int fb_event_ext(const u64 *v)
{
	int r;
	if (v[0] == 7) {
		{
			const char *ke, *ge, *ge2;
			int noc, r;
			u32 seq;
			fst_start();
			ke = klog_boot((u8 *)v[1], &noc, &seq);      /* before Protection: both use the free room at the end of the kernel text */
			r = guard_boot((u8 *)v[1], &ge, &ge2);
			boot_notice((u8 *)v[1], ke, ge, ge2, noc);
			nk_start(seq);
			return r;
		}
	}
	lang_on(1);                             /* the screen; the replies of the command that runs stay English */
	r = fb_event(v);
	lang_on(0);
	return r;
}

static int fb_event(const u64 *v)
{
	struct fbram *r = fb_ram();
	struct fbx *x;
	int part = 0;
	u32 now = cur_ms();
	if (r && !r->x && (x = malloc(sizeof(*x)))) {   /* the first event of this fastboot */
		char t[48];
		memset(x, 0, sizeof(*x));
		x->sel = 2;
		x->chg = charging();
		r->x = x;
		(snprintf)(t, sizeof(t), batt_level() < 0 ? "fastboot opened, battery not known" : "fastboot opened, battery %d %%", batt_level());
		fx_log(x, 9, t);
	}
	if (v[0] == 6)
		return fb_wait(r, (void *)v[1], (u32)v[2]);
	if (!r || !r->x)
		return 0;
	x = r->x;
	if (v[0] == 3) {                        /* receive progress: cheap unless a redraw is due */
		u32 done = (u32)v[1], left = (u32)v[2];
		if (r->run != 1 || done + left < (256u << 10))
			return 1;
		r->rx_done = done;
		r->rx_total = done + left;
		if (now - r->rx_last < 200)
			return 1;
		r->rx_last = now;
		shot_busy();
		part = 3;
	} else if (v[0] == 4) {                 /* "flash:", "set_active:", "erase:", "fetch:" (resident gates): 1 = answered here */
		return fx_flash(r, (const char *)v[1]);
	} else if (v[0] == 8) {
		return fx_erase(r, (const char *)v[1]);
	} else if (v[0] == 9) {
		return fx_fetch(r, (char *)v[1]);
	} else if (v[0] == 5) {                 /* slot b: not with extra ROMs */
		struct gpt *g = malloc(sizeof(*g));
		const char *a = (const char *)v[1];
		int no;
		if (!g)
			return 0;
		no = a[a[0] == '_'] == 'b' && !gpt_open(g) && (g->nrom > 1 || g->active != 1);
		gpt_close(g);
		free(g);
		return no ? fx_no("multi-boot: slot a only") : 0;
	} else if (v[0] == 2) {                 /* LOG event: retag the last command, start a new one */
		int retag = (int)(u32)v[1], tag = (int)(u32)(v[1] >> 32);
		char *m = (char *)v[2];
		struct fbh *h = r->n ? &r->h[(r->n - 1) % FB_HN] : 0;
		struct fxl *l = 0;
		u32 j;
		r->arm = 0;
		if (tag == T_RUN_ && m && (!neq(m, "boot", 4) || !neq(m, "continue", 8) || !neq(m, "reboot", 6) || !neq(m, "oem sd touch", 12))) {
			touch_end();                    /* Android / the research commands take the chip over */
			r->tinit = 2;
		}
		for (j = 1; j <= 4 && j <= x->ln && !l; j++)            /* the command that runs: notes may stand behind it */
			if (x->l[(x->ln - j) % FL_N].tag == T_RUN_)
				l = &x->l[(x->ln - j) % FL_N];
		if (retag >= 0 && h && h->tag == T_RUN_) {
			h->tag = retag;
			h->ms = now - r->t0;
			if (l) {
				l->tag = retag;
				l->ms = h->ms;
			}
			if (r->run == 1 && retag == T_OK_) {
				r->rx_done = r->rx_total;
				r->n--;                 /* a finished download is no row of its own here (the session log has it) */
				x->hold = (now + 1500) | 1;
			}
			if (r->run == 2 && retag == T_OK_ && x->mine && x->chk && slen(h->cmd) < 38) {
				memcpy(h->cmd + slen(h->cmd), "  checked", 10);
				if (l)
					(snprintf)(l->t, sizeof(l->t), "%s", h->cmd);
			}
			r->run = 0;
		}
		if (tag >= 0 && retag >= 0 && h && m) {          /* the reason of a FAIL */
			(snprintf)(h->why, sizeof(h->why), "%s", m);
			if (l)
				(snprintf)(l->why, sizeof(l->why), "%s", m);
		} else if (tag >= 0 && m) {
			if (!neq(m, "Waiting", 7))
				return 1;               /* the asm screen's first line: the card says it */
			h = &r->h[r->n++ % FB_HN];
			memset(h, 0, sizeof(*h));
			h->tag = tag;
			fb_cmd_text(h->cmd, sizeof(h->cmd), m);
			if (fx_other(x)) {
				u32 k = slen(h->cmd);
				if ((!neq(m, "flash:", 6) || !neq(m, "fetch:", 6)) && k < 34)
					(snprintf)(h->cmd + k, sizeof(h->cmd) - k, "  (ROM %u)", x->tgt);
				if (tag == T_RUN_) {    /* MediaTek's ultraflash writes super while it receives and knows no target: its name is made unknown */
					char *c = !neq(m, "ultraflash:", 11) ? m + 11 : !neq(m, "oem ultraflash:", 15) ? m + 15 : 0;
					if (c && *c)
						*c = '#';
				}
			}
			r->started = 1;
			r->t0 = now;
			if (tag == T_RUN_) {
				r->refused = 0;
				if (neq(m, "getvar", 6))
					x->what[0] = 0;
				x->mine = 0;
				if (!neq(m, "download:", 9)) {
					u32 sz = 0, k;
					char a[16];
					for (k = 9; (m[k] >= '0' && m[k] <= '9') || (m[k] >= 'a' && m[k] <= 'f'); k++)
						sz = sz << 4 | (u32)(m[k] <= '9' ? m[k] - '0' : m[k] - 'a' + 10);
					fsz(a, sz);
					(snprintf)(h->cmd, sizeof(h->cmd), "download %s", a);
					r->run = 1;
					r->rx_t0 = r->rx_last = now;
					r->rx_done = 0;
					r->rx_total = 0;
					x->hold = 0;
				} else if (!neq(m, "flash:", 6)) {
					r->run = 2;
					(snprintf)(r->part, sizeof(r->part), "%s", m + 6);
				} else {
					r->run = 3;
					x->hold = 0;
				}
			}
			(snprintf)(fx_log(x, tag, "")->t, 48, "%s", h->cmd);
		}
	}
	return fb_draw(r, part);
}

#include "put.c"

/* fastboot oem morpheus chr: PMIC charger-detect register (for the "+" on the battery chip) */
int dev_fb(const char *arg, char *msg)
{
	u16 v = 0;
	struct mrec m;
	int k;
	lang_on(0);
	if ((k = put_fb(arg, msg)) >= 0)
		return k;
	k = set_fb(arg, msg);
	if (k >= 0) {
		if (!k && fb_ram())
			fb_ram()->romn[0] = 0;          /* the screen reads name and language again */
		return k;
	}
#ifndef MORPHEUS_PUB                    /* research commands */
	if (streq(arg, "chr")) {
		pwrap(0, 0xa88, 0, &v);
		snprintf(msg, 96, "CHR_CON0 0xa88 = %#x (charger %s)", v, v & 0x20 ? "in" : "out");
		fastboot_info(msg);
		return 0;
	}
#else
	(void)v;
	(void)m;
#endif
	if (streq(arg, "gpt"))
		return gpt_info(msg);
#ifndef MORPHEUS_PUB
	if (streq(arg, "slot")) {
		struct bctl c;
		int r = bc_read(&c);
		snprintf(msg, 96, "suffix %s, bctl %s a=%#x b=%#x, record %s", slot_suffix(), r ? "BAD" : "ok", c.slot[0], c.slot[1],
			 rec_read(&m) ? "none" : m.state == 1 ? "state 1" : "state 2");
		fastboot_info(msg);
		return 0;
	}
#endif
	if (!neq(arg, "protect", 7) && (!arg[7] || arg[7] == ' '))
		return pro_fb(arg[7] ? arg + 8 : arg + 7, msg);
	msg[0] = 0;
	if (!neq(arg, "hash", 4) && (!arg[4] || arg[4] == ' '))
		return fx_hash(arg[4] ? arg + 5 : arg + 4, msg);
	if (!neq(arg, "get", 3) && (!arg[3] || arg[3] == ' '))
		return fx_get(arg[3] ? arg + 4 : arg + 3, msg);
	if (streq(arg, "allow-lk")) {
		struct fbram *r = fb_ram();
		if (!r) {
			snprintf(msg, 96, "no RAM page");
			return 1;
		}
		r->allow_lk = 1;
		fastboot_info("the next lk / preloader write is allowed (once)");
		return 0;
	}
#ifdef MORPHEUS_PUB
	snprintf(msg, 96, "oem morpheus version|settings|name|opt|tz|clock|time|lang|gpt|protect|allow-lk|put|hash|get");
#else
	snprintf(msg, 96, "oem morpheus version|settings|name|opt|tz|clock|time|lang|chr|slot|gpt|protect|allow-lk|put|hash|get");
#endif
	return 1;
}
