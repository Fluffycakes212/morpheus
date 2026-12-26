/* Morpheus storage-code loader (v18+): the resident part, placed into lk's free pieces. It loads the storage code
 * (SD card layer, FAT, backup / restore, screens: build/sd/ovl/) from the empty tail of this slot's lk partition and
 * runs it (lk text is full; docs/LK_INTERNALS.md "Storage code"). Fastboot: `fastboot oem sd <command>` (`oem sd
 * help`); boot manager: menu_probe / menu_open. No .data/.bss: lk gives us no RAM of our own.
 */
#include "lk.h"

#define IO(a) (*(volatile u32 *)(0xffff000000000000UL | (u32)(a)))
static int neq(const void *a, const void *b, u32 n)      /* != 0 if the n bytes differ */
{
	const u8 *x = a, *y = b;
	while (n--)
		if (*x++ != *y++)
			return 1;
	return 0;
}

/* ---- storage code loader ----
 * The image file carries the storage code at OVL_OFF of the lk partition (after the lk container, which ends at
 * 0x299170 of 4 MiB; flashing the file writes it). Header (64 B): "MORPHOVL", size, entry offset, link VA, FNV-1a
 * of the code, and the resident addresses it was linked against (must equal ours). The code is read into a heap
 * buffer (4 KB aligned), mapped read-only + executable at OVL_VA (lk's vmm_alloc_physical; WXN forbids running it
 * from the RW heap mapping) and kept mapped until the next reboot. A second call finds the VA taken (-5) and
 * reuses the mapping after comparing its header with the partition's. */
/* OVL_OFF, OVL_VA, OVL_MAX: -D flags from the device file (add_sdcard.py) */
struct ovl_hdr {
	char magic[8];
	u32 size, entry;
	u64 va;
	u32 sum, pad;
	u64 link[4];                            /* resident ovl_load, cmd_sd as linked (same build), 0, 0 */
};

#ifdef MORPHEUS_DEV                    /* shorter texts: the developer build is short of lk rodata */
#define E_NOLK "no lk partition"
#define E_NOOVL "no storage code"
#define E_NOMEM "out of memory"
#define E_SUM "storage code damaged"
#define E_MAP "cannot map storage code"
#define E_CHG "changed: reboot first"
#else
#define E_NOLK "lk partition not found"
#define E_NOOVL "storage code missing or from another build"
#define E_NOMEM "out of memory"
#define E_SUM "storage code checksum mismatch"
#define E_MAP "could not map the storage code"
#define E_CHG "storage code changed: reboot first"
#endif
typedef int (*ovl_fn)(const char *arg, char *msg, u8 *st);
void cmd_sd(const char *arg, void *data, unsigned sz);

const char *ovl_load(ovl_fn *fn)
{
	char name[8] = "lk";
	const char *sfx = slot_suffix();
	struct ovl_hdr h, *m = (struct ovl_hdr *)OVL_VA;
	void *dev;
	u8 *raw, *buf;
	u32 i, sum = 0x811c9dc5u, n;
	u64 p;
	int r;
#ifdef MORPHEUS_DEV
	/* already mapped in this boot and this thread knows it: the storage code's RAM page (dev.c fb_ram) is in
	 * tpidr_el0 (per thread, only saved / restored by lk's context switch) with the code's entry inside */
	__asm__ volatile("mrs %0, tpidr_el0" : "=r"(p));
	if (p == OVL_RAM && ((u64 *)p)[0] == RAM_MAGIC) {
		*fn = ((ovl_fn *)p)[2];
		return 0;
	}
#endif
	memcpy(name + 2, sfx, 3);
	dev = bio_open_by_label(name);
	if (!dev)
		return E_NOLK;
	bio_read(dev, &h, OVL_OFF, sizeof(h));
	if (neq(h.magic, "MORPHOVL", 8) || h.size > OVL_MAX || h.entry >= h.size || h.va != OVL_VA ||
	    h.link[0] != (u64)ovl_load || h.link[1] != (u64)cmd_sd || h.link[2] || h.link[3]) {
		bio_close(dev);
		return E_NOOVL;
	}
	n = (sizeof(h) + h.size + 0xfff) & ~0xfffu;          /* header + code, whole pages */
	raw = malloc(n + 0x1000);
	if (!raw) {
		bio_close(dev);
		return E_NOMEM;
	}
	buf = (u8 *)(((u64)raw + 0xfff) & ~0xfffUL);
	memset(buf, 0, n);
	bio_read(dev, buf, OVL_OFF, sizeof(h) + h.size);
	bio_close(dev);
	for (i = 0; i < h.size; i++)
		sum = (sum ^ buf[sizeof(h) + i]) * 0x01000193u;
	if (sum != h.sum || neq(buf, &h, sizeof(h))) {
		free(raw);
		return E_SUM;
	}
	for (p = (u64)buf; p < (u64)buf + n; p += 64)
		__asm__ volatile("dc cvau, %0" :: "r"(p) : "memory");
	__asm__ volatile("dsb ish" ::: "memory");
	p = OVL_VA;
	r = vmm_alloc_physical(kernel_aspace, "morpheus", n, (void **)&p, 12, (u64)buf - 0xffff000000000000UL, 1, 8);
	if (r) {
		/* -5 = the VA is taken: by an earlier load in this boot (nothing else maps there); reuse it if it holds
		 * the same code, else the lk partition was flashed since: a reboot loads the new code */
		free(raw);
		if (r != -5)
			return E_MAP;
		if (neq(m, &h, sizeof(h)))
			return E_CHG;
	}
	__asm__ volatile("ic iallu; dsb ish; isb" ::: "memory");
	*fn = (ovl_fn)(OVL_VA + sizeof(h) + h.entry);
	return 0;
}

/* fastboot oem sd <command>: all in the storage code (`oem sd help`) */
#ifdef MORPHEUS_MULTI
static __attribute__((noinline)) void fb_cmd(const char *arg, u8 *st)
#else
void cmd_sd(const char *arg, void *data, unsigned sz)
#endif
{
#ifndef MORPHEUS_MULTI
	u8 *st = 0;
#endif
	char msg[96];
	const char *e;
	ovl_fn fn;
	while (arg && *arg == ' ')
		arg++;
	e = ovl_load(&fn);
	if (!e && fn(arg && *arg ? arg : "init", msg, st))
		e = msg;
	if (e)
		fastboot_fail(e);
	else
		fastboot_okay("");
}

#ifdef MORPHEUS_MULTI
void cmd_sd(const char *arg, void *data, unsigned sz) { fb_cmd(arg, 0); }
void cmd_rom(const char *arg, void *data, unsigned sz) { fb_cmd(arg, (u8 *)1); }       /* fastboot oem rom */
#ifdef MORPHEUS_REL
void cmd_morpheus(const char *arg, void *data, unsigned sz) { fb_cmd(arg, (u8 *)2); }  /* fastboot oem morpheus */
#endif

/* boot manager hooks, multi-boot build. early: before anything else (also on a charger boot): finish or undo an
 * interrupted partition table write. probe: menu texts. open: "Select ROM" or "External storage" was chosen. */
static __attribute__((noinline)) void menu_run(const char *what, u8 *st)
{
	char msg[96];
	ovl_fn fn;
	if (!ovl_load(&fn))
		fn(what, msg, st);
}

void menu_early(u8 *st) { menu_run("early", st); }
#ifdef MORPHEUS_QKEY
/* release 2.2: lk's detect_key without the line it writes to lk's log on every call (the menu asks 50 times a second, that filled the log).
 * VOL up / down = keypad bit key_codes[k] at 0x10010004 + code / 16 * 4 (0 = held), POWER = pmic_key(0) == 1. add_sdcard.py sends the menu's calls here. */
int qkey(int k)
{
	u32 c;
	if (k == 2)
		return pmic_key(0) == 1;
	c = key_codes[k];
	return !(*(volatile u16 *)(0xffff000010010004ull + c / 16 * 4) >> c % 16 & 1);
}
#endif

void menu_probe(u8 *st, u32 n)
{
	memset(st + 264, 0, n);
#ifdef MORPHEUS_DEV
	*(u32 *)(st + 264 + n + 8) = 0;         /* B_ACT: the new C menu's result, 0 = not run */
#endif
	menu_run("probe", st);          /* no storage code: the fixed texts stay ("not available") */
}

#ifdef MORPHEUS_DEV
/* developer build: the menu is the storage code's (dev.c ui_main, run from the probe hook); this asm menu only shows
 * without storage code, when only Power off can still do something here */
void menu_open(u8 *st, u32 item)
{
	if (item == I_OFF)
		platform_halt(2, 0);
}

/* fastboot events for the new fastboot screen (dev.c fb_event): 1 = screen draw, 2 = LOG line (retag, tag, msg),
 * 3 = USB receive progress (done, left), 4 flash, 5 set_active, 8 erase, 9 fetch wanted. 1 = the storage code took it, -1 = no storage code */
__attribute__((noinline)) int fb_ev(u64 ev, u64 a, u64 b)
{
	u64 v[3] = { ev, a, b };
	ovl_fn fn;
	return ovl_load(&fn) ? -1 : fn((const char *)v, 0, (u8 *)3);
}
int dev_fbs(void) { return fb_ev(1, 0, 0) == 1; }
int dev_fbl(int retag, int tag, const char *msg) { return fb_ev(2, (u32)retag | (u64)(u32)tag << 32, (u64)msg) == 1; }

/* replaces `bl udc_request_queue` in lk's USB read loop: w21 = bytes done, w19 = bytes left */
__attribute__((naked)) void hk_rx(void)
{
	__asm__("stp x29, x30, [sp, #-0x20]!\n mov x29, sp\n stp x0, x1, [sp, #16]\n"
		"mov x0, #3\n mov w1, w21\n mov w2, w19\n bl fb_ev\n"
		"ldp x0, x1, [sp, #16]\n ldp x29, x30, [sp], #0x20\n b udc_request_queue\n");
}

/* replaces event_wait_timeout in lk's USB receive loop and in its wait for the cable: the storage code waits in short
 * pieces and looks at the keys and the glass (dev.c fb_wait) */
int hk_uwait(void *ev, u32 ms)
{
	u64 v[3] = { 6, (u64)ev, ms };
	ovl_fn fn;
	return ovl_load(&fn) ? event_wait_timeout(ev, ms) : fn((const char *)v, 0, (u8 *)3);
}

/* replaces a harmless call right after lk unpacked the kernel: protection goes in (guard.c). [x29 - 0x80] = the kernel in RAM */
__attribute__((naked)) void hk_kern(void)
{
	__asm__("stp x29, x30, [sp, #-16]!\n ldur x1, [x29, #-0x80]\n mov w0, #7\n bl fb_ev\n ldp x29, x30, [sp], #16\n b kern_next\n");
}

/* handlers of "flash:", "erase:", "set_active:", "fetch:": the storage code looks first (fbx.c) and answers itself, or lk's own handler goes on.
 * Without storage code lk / preloader are never written (stock ones can burn the eFuse) */
typedef void (*lkh)(const char *, void *, unsigned);
__attribute__((noinline)) void gate(const char *arg, void *data, unsigned sz, u32 ev, lkh h)
{
	int r = fb_ev(ev, (u64)arg, (u64)data);
	if (r < 0 && ev == 4 && (arg[0] == 'l' || arg[0] == 'p'))
		fastboot_fail("refused");
	else if (r != 1)
		h(arg, data, sz);
}
void flash_guard(const char *arg, void *data, unsigned sz) { gate(arg, data, sz, 4, flash_cmd); }
void active_guard(const char *arg, void *data, unsigned sz) { gate(arg, data, sz, 5, active_cmd); }
void erase_guard(const char *arg, void *data, unsigned sz) { gate(arg, data, sz, 8, erase_cmd); }
void fetch_guard(const char *arg, void *data, unsigned sz) { gate(arg, data, sz, 9, fetch_cmd); }
#else
void menu_open(u8 *st, u32 item) { menu_run(item == 1 ? "rom" : "open", st); }
#endif
#elif defined(MORPHEUS_MENU)
#include "board.h"
/* card present? (board.h: SD_CD_REG / SD_CD_BIT) */
static int card_in(void)
{
	return !!(IO(SD_CD_REG) & (1u << SD_CD_BIT));
}

/* Boot manager hooks (storage builds: build_morpheus MORPHEUS_STORAGE=1 leaves a `nop` at each site, the builder turns
 * them into calls). st = the menu's state block (x28); the storage code draws with the menu's primitives.
 * probe: at menu start, sets the "External storage" description + greyed bit; open: the item was chosen. */
void menu_probe(u8 *st)
{
	char msg[96];
	ovl_fn fn;
	if (!card_in())
		return;                         /* stays greyed "none" */
	if (ovl_load(&fn)) {
		*(const char **)(st + 264) = "storage code missing";
		return;
	}
	fn("probe", msg, st);
}

void menu_open(u8 *st)
{
	char msg[96];
	ovl_fn fn;
	if (!ovl_load(&fn))
		fn("open", msg, st);
}
#endif
