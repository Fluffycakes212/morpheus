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
	memcpy(name + 2, sfx, 3);
	dev = bio_open_by_label(name);
	if (!dev)
		return "lk partition not found";
	bio_read(dev, &h, OVL_OFF, sizeof(h));
	if (neq(h.magic, "MORPHOVL", 8) || h.size > OVL_MAX || h.entry >= h.size || h.va != OVL_VA ||
	    h.link[0] != (u64)ovl_load || h.link[1] != (u64)cmd_sd || h.link[2] || h.link[3]) {
		bio_close(dev);
		return "storage code missing or from another build";
	}
	n = (sizeof(h) + h.size + 0xfff) & ~0xfffu;          /* header + code, whole pages */
	raw = malloc(n + 0x1000);
	if (!raw) {
		bio_close(dev);
		return "out of memory";
	}
	buf = (u8 *)(((u64)raw + 0xfff) & ~0xfffUL);
	memset(buf, 0, n);
	bio_read(dev, buf, OVL_OFF, sizeof(h) + h.size);
	bio_close(dev);
	for (i = 0; i < h.size; i++)
		sum = (sum ^ buf[sizeof(h) + i]) * 0x01000193u;
	if (sum != h.sum || neq(buf, &h, sizeof(h))) {
		free(raw);
		return "storage code checksum mismatch";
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
			return "could not map the storage code";
		if (neq(m, &h, sizeof(h)))
			return "storage code changed: reboot first";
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

void menu_probe(u8 *st, u32 n)
{
	memset(st + 264, 0, n);
	menu_run("probe", st);          /* no storage code: the fixed texts stay ("not available") */
}

void menu_open(u8 *st, u32 item) { menu_run(item == 1 ? "rom" : "open", st); }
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
