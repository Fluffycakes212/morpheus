/* Entry of the storage code: fastboot `oem sd <command>` (init/off are handled by the resident part). */
#include "ovl.h"
#ifdef MORPHEUS_MULTI
#include "gpt.h"
#endif

int streq(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return *a == *b;
}

int neq(const void *a, const void *b, u32 n)
{
	const u8 *x = a, *y = b;
	while (n--)
		if (*x++ != *y++)
			return 1;
	return 0;
}

/* oem sd info: what the storage screen shows (card on, read, off) */
static int info(char *msg)
{
	u32 mb = 0, fr;
	char name[6];
	struct fat f;
	const char *e = sd_start(&mb, msg);
	void *dev;
	u8 *buf;
	if (e) {
		if (e != msg)
			snprintf(msg, 96, "%s", e);
		return 1;
	}
	if (card_name(name))
		memcpy(name, "?", 2);
	dev = bio_open("sdmmc1");
	buf = malloc(256u << 10);
	e = dev && buf ? fat_open(&f, dev, buf) : "no memory";
	if (e) {
		snprintf(msg, 96, "card %s, %u MB, %s", name, mb, e);
	} else {
		fr = fat_free(&f, dev, buf, 256u << 10);
#ifdef MORPHEUS_DEV
#define FSF "%s"
#define FSV f.ex ? "exFAT" : "FAT32",
#else
#define FSF "FAT32"
#define FSV
#endif
		snprintf(msg, 96, "card %s, %u MB, " FSF " at LBA %u, %u KB clusters, free %u MB, label %.11s", name, mb,
			 FSV f.lba, f.spc / 2, (u32)(((u64)fr * f.spc) >> 11), f.label);
	}
	fastboot_info(msg);
	if (buf)
		free(buf);
	if (dev)
		bio_close(dev);
	sd_hw_off();
	return 0;
}

static void hex(char *out, const u8 *p, u32 n)
{
	static const char d[] = "0123456789abcdef";
	u32 i;
	for (i = 0; i < n; i++) {
		out[2*i] = d[p[i] >> 4];
		out[2*i+1] = d[p[i] & 15];
	}
	out[2*n] = 0;
}

/* SHA-256 self-test: "abc" and the 56-byte two-block vector (FIPS 180-4 examples) */
__attribute__((unused)) static int sha_selftest(char *msg)
{
	static const char v2[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
	struct sha256 c;
	u8 d[32];
	char hx[65];
	sha256_init(&c); sha256_update(&c, "abc", 3); sha256_final(&c, d);
	hex(hx, d, 32);
	if (!streq(hx, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"))
		return 1;
	sha256_init(&c); sha256_update(&c, v2, 20); sha256_update(&c, v2 + 20, 36); sha256_final(&c, d);
	hex(hx, d, 32);
	return !streq(hx, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

/* oem sd wtest: first SD write from lk. 8 sectors in the gap between the MBR and partition 1 (unused by FAT):
 * save, write a pattern, read back + compare, write the saved bytes back, read back + compare. */
__attribute__((unused)) static int wtest(char *msg)
{
	u32 mb, i, lba;
	const char *e = sd_start(&mb, msg);
	void *dev;
	u8 *b, *save, *chk;
	int bad = 0;
	if (e) {
		if (e != msg)
			snprintf(msg, 96, "%s", e);
		return 1;
	}
	dev = bio_open("sdmmc1");
	b = malloc(3 * 4096);
	if (!dev || !b) {
		snprintf(msg, 96, "no device / memory");
		return 1;
	}
	save = b + 4096; chk = b + 8192;
	bio_read(dev, b, 0, 512);
	lba = b[0x1c6] | b[0x1c7] << 8 | b[0x1c8] << 16 | (u32)b[0x1c9] << 24;
	if (lba < 1100) {
		snprintf(msg, 96, "partition starts at %u: no gap to test in", lba);
		bad = 2;
		goto out;
	}
	bio_read(dev, save, 1000 * 512, 4096);
	for (i = 0; i < 4096; i++)
		b[i] = (u8)(i * 7 + 0x5a);
	i = (u32)bio_write(dev, b, 1000 * 512, 4096);
	bio_read(dev, chk, 1000 * 512, 4096);
	bad = neq(chk, b, 4096);
	snprintf(msg, 96, "write %u B at LBA 1000: read back %s", i, bad ? "DIFFERS" : "matches");
	fastboot_info(msg);
	bio_write(dev, save, 1000 * 512, 4096);
	bio_read(dev, chk, 1000 * 512, 4096);
	if (neq(chk, save, 4096))
		bad = 1;
	snprintf(msg, 96, "original bytes restored: %s", neq(chk, save, 4096) ? "NO" : "yes");
out:
	fastboot_info(msg);
	free(b);
	bio_close(dev);
	sd_hw_off();
	return bad;
}

/* partition names "boot_a,dtbo_a" (or "all") -> mask */
static u32 names_mask(const char *a)
{
	u32 m = 0, i, n;
	if (streq(a, "all"))
		return (1u << NPART) - 1;
	while (*a) {
		for (n = 0; a[n] && a[n] != ','; n++)
			;
		for (i = 0; i < NPART; i++)
			if (!neq(a, parts[i].name, n) && !parts[i].name[n])
				m |= 1u << i;
		a += n;
		if (*a == ',')
			a++;
	}
	return m;
}

static void fb_prog(struct prog *pg)
{
	char l[64];
	if (pg->logline) {
		pg->logline = 0;
		fastboot_info(pg->line);
	}
	if (cur_ms() - pg->t0 > 5000) {         /* a line every 5 s on the PC */
		pg->t0 = cur_ms();
		snprintf(l, sizeof(l), "%s %s: %llu / %llu MB", pg->step, pg->name, (unsigned long long)(pg->done >> 20),
			 (unsigned long long)(pg->total >> 20));
		fastboot_info(l);
	}
}

/* oem sd backup <names|all>: the backup engine without the screens */
static int fb_backup(const char *a, char *msg)
{
	struct prog pg;
	u32 mb, m = names_mask(a), t0 = cur_ms(), num = 0;
	const char *e;
	if (!m) {
		snprintf(msg, 96, "no known partition in '%s'", a);
		return 1;
	}
	e = sd_start(&mb, msg);
	if (!e) {
		memset(&pg, 0, sizeof(pg));
		pg.cb = fb_prog;
		pg.t0 = t0;
		e = backup_run(m, &pg, msg, &num);
		sd_hw_off();
	}
	if (e) {
		if (e != msg)
			snprintf(msg, 96, "%s", e);
		return 1;
	}
	snprintf(msg, 96, "backup %02u done: %llu MB in %u s", num, (unsigned long long)(pg.total >> 21),
		 (cur_ms() - t0) / 1000);
	fastboot_info(msg);
	return 0;
}

static u32 dec(const char **a)
{
	u32 n = 0;
	while (**a >= '0' && **a <= '9')
		n = n * 10 + (u32)(*(*a)++ - '0');
	return n;
}

/* oem sd list: every backup; oem sd list <n>: what backup n holds */
static int fb_list(const char *a, char *msg)
{
	struct bk *b = malloc(sizeof(struct bk) * NPART);
	struct bset *set = malloc(sizeof(struct bset) * MAXSET);
	char ser[64], l[96];
	u32 mb, i, n, num = dec(&a);
	const char *e = b && set ? sd_start(&mb, msg) : "out of memory";
	if (!e && !num) {
		e = backup_sets(set, &n, msg);
		sd_hw_off();
		if (!e && !n)
			e = "no backup on the card";
		for (i = 0; !e && i < n; i++) {
			if (set[i].ok)
				snprintf(l, sizeof(l), "backup %02u: %u partitions, %llu MB, %s", set[i].num, set[i].nparts,
					 (unsigned long long)(set[i].bytes >> 20), set[i].mine ? "this phone" : "OTHER phone");
			else
				snprintf(l, sizeof(l), "backup %02u: incomplete (no BACKUP.TXT)", set[i].num);
			fastboot_info(l);
		}
	} else if (!e) {
		e = backup_read(num, b, ser, msg);
		sd_hw_off();
		if (!e) {
			snprintf(l, sizeof(l), "backup %02u of %s (%s)", num, ser,
				 streq(ser, phone_serial()) ? "this phone" : "OTHER phone");
			fastboot_info(l);
		}
		for (i = 0; !e && i < NPART; i++)
			if (b[i].present) {
				snprintf(l, sizeof(l), "%s %llu B, %u file(s), sha %02x%02x%02x%02x..", parts[i].name,
					 (unsigned long long)b[i].size, b[i].nfile, b[i].sha[0], b[i].sha[1], b[i].sha[2], b[i].sha[3]);
				fastboot_info(l);
			}
	}
	if (b)
		free(b);
	if (set)
		free(set);
	if (e) {
		if (e != msg)
			snprintf(msg, 96, "%s", e);
		return 1;
	}
	return 0;
}

/* oem sd delete <n> */
static int fb_delete(const char *a, char *msg)
{
	u32 mb, num = dec(&a);
	const char *e = num && !*a ? sd_start(&mb, msg) : "usage: oem sd delete <backup number>";
	if (!e) {
		e = backup_delete(num, msg);
		sd_hw_off();
	}
	if (e) {
		if (e != msg)
			snprintf(msg, 96, "%s", e);
		return 1;
	}
	snprintf(msg, 96, "backup %02u deleted", num);
	fastboot_info(msg);
	return 0;
}

/* oem sd restore [<n>:]<names> (default: the newest backup): the restore engine without the screens (writes phone partitions!). Same rules as the
 * screens: super only with metadata + every vbmeta; radio partitions only from a backup of this phone. */
static int fb_restore(const char *a, char *msg)
{
	struct bk *b = malloc(sizeof(struct bk) * NPART);
	struct prog pg;
	char ser[64];
	u32 mb, m, i, need, t0 = cur_ms(), num = dec(&a);
	const char *e;
	if (num && *a == ':')
		a++;
	m = names_mask(a);
	e = b ? sd_start(&mb, msg) : "out of memory";
	if (!e) {
		e = backup_read(num, b, ser, msg);
		if (!e && !m)
			e = "no known partition named";
		need = 0;
		for (i = 0; i < NPART; i++)
			if (!neq(parts[i].name, "vbmeta", 6) || streq(parts[i].name, "metadata"))
				need |= 1u << i;
		if (!e && (m >> 16 & 1) && (m & need) != need)
			e = "super needs metadata + all vbmeta from the same backup";
		for (i = 0; !e && i < NPART; i++)
			if ((m >> i & 1) && parts[i].group == G_RADIO && !streq(ser, phone_serial()))
				e = "radio partitions: backup is from another phone";
		if (!e) {
			memset(&pg, 0, sizeof(pg));
			pg.cb = fb_prog;
			pg.t0 = t0;
			e = restore_run(num, m, b, &pg, msg);
		}
		sd_hw_off();
	}
	if (b)
		free(b);
	if (e) {
		if (e != msg)
			snprintf(msg, 96, "%s", e);
		return 1;
	}
	snprintf(msg, 96, "restore done in %u s", (cur_ms() - t0) / 1000);
	fastboot_info(msg);
	return 0;
}

#ifdef MORPHEUS_DEV
int ovl_run(const char *arg, char *msg, u8 *st);

/* f(arg, msg, st) with the stack pointer at top; x29 (kept by every function) brings the caller's stack back */
static __attribute__((naked, noinline)) int stk_call(const char *arg, char *msg, u8 *st, u8 *top)
{
	__asm__("stp x29, x30, [sp, #-16]!\n mov x29, sp\n mov sp, x3\n bl ovl_run\n mov sp, x29\n ldp x29, x30, [sp], #16\n ret\n");
}

/* Entry. lk's boot thread has a stack of 8 KB only (app record of mt_boot_init) and its thread record right below it: a ROM page + a card job
 * ran over it (data fault in wait_queue_wake_one, 2026-12-19). So everything here runs on a stack of its own, STK_SIZE, kept until the next
 * reboot. A second thread that comes in meanwhile (USB events) gets one for that call. No memory = lk's stack, as before. */
int ovl_main(const char *arg, char *msg, u8 *st)
{
	struct stk *k = stk_get();
	u8 *t, *sp = __builtin_frame_address(0);
	int r;
	if (k && k->base && sp > k->base && sp <= k->base + STK_SIZE)
		return ovl_run(arg, msg, st);           /* called from the storage code itself */
	if (k && !__atomic_exchange_n(&k->busy, 1, __ATOMIC_ACQUIRE)) {
		if (!k->base && (t = malloc(STK_SIZE + 16))) {
			t = (u8 *)(((u64)t + 15) & ~15UL);
			stk_paint(t);
			k->base = t;
		}
		r = k->base ? stk_call(arg, msg, st, k->base + STK_SIZE) : ovl_run(arg, msg, st);
		if (k->base && st != (u8 *)3)            /* not for the many small fastboot events */
			stk_say(k);
		__atomic_store_n(&k->busy, 0, __ATOMIC_RELEASE);
		return r;
	}
	t = malloc(STK_SIZE + 16);
	if (!t)
		return ovl_run(arg, msg, st);
	r = stk_call(arg, msg, st, (u8 *)(((u64)t + 15) & ~15UL) + STK_SIZE);
	free(t);
	return r;
}

int ovl_run(const char *arg, char *msg, u8 *st)
#else
int ovl_main(const char *arg, char *msg, u8 *st)
#endif
{
	u32 mb;
#ifdef MORPHEUS_DEV
	if (st == (u8 *)3)                         /* fastboot event (resident fb_ev) */
		return fb_event_ext((const u64 *)arg);
#endif
#ifdef MORPHEUS_MULTI
	if (st == (u8 *)1)                         /* fastboot oem rom */
		return rom_fb(arg, msg);
#ifdef MORPHEUS_REL
	if (st == (u8 *)2) {                       /* fastboot oem morpheus */
		if (streq(arg, "version") || streq(arg, "init")) {
#ifdef MORPHEUS_DEV
			fastboot_info("Morpheus " VER_NO);
#else
			fastboot_info("Morpheus " MORPHEUS_REL);
#endif
			return 0;
		}
#ifdef MORPHEUS_DEV
		return dev_fb(arg, msg);
#else
		snprintf(msg, 96, "usage: oem morpheus version");
		return 1;
#endif
	}
#endif
	if (st && streq(arg, "early")) {
		rom_early(st);
#ifdef MORPHEUS_DEV
		dev_early();
		table_sd();
#endif
		return 0;
	}
#ifdef MORPHEUS_DEV
#else
	if (st && streq(arg, "rom")) {
		rom_open(st);
		return 0;
	}
#endif
	if (st && streq(arg, "probe"))
		rom_probe(st);
#endif
	if (streq(arg, "init")) {
		const char *e = sd_start(&mb, msg);
		if (e) {
			if (e != msg)
				snprintf(msg, 96, "%s", e);
			return 1;
		}
		snprintf(msg, 96, "sdmmc1: %u MB, block %u", mb, *(u32 *)(sd_card() + 0xc));
		fastboot_info(msg);
		return 0;
	}
	if (streq(arg, "off")) {
		sd_hw_off();
		return 0;
	}
#ifdef MORPHEUS_MENU
	if (st && streq(arg, "probe")) {           /* from the menu (x28 = st) */
#ifdef MORPHEUS_DEV
		ui_main(st);
#else
		storage_probe(st);
#endif
		return 0;
	}
#ifndef MORPHEUS_DEV
	if (st && streq(arg, "open")) {
		storage_open(st);
		return 0;
	}
#endif
#endif
	if (streq(arg, "info"))
		return info(msg);
#ifndef MORPHEUS_PUB
	if (streq(arg, "wtest"))
		return wtest(msg);
#endif
	if (!neq(arg, "backup ", 7))
		return fb_backup(arg + 7, msg);
	if (streq(arg, "list"))
		return fb_list("", msg);
	if (!neq(arg, "list ", 5))
		return fb_list(arg + 5, msg);
	if (!neq(arg, "delete ", 7))
		return fb_delete(arg + 7, msg);
	if (!neq(arg, "restore ", 8))
		return fb_restore(arg + 8, msg);
#if defined(MORPHEUS_TOUCH) && !defined(MORPHEUS_PUB)
	if (streq(arg, "touch"))
		return touch_fb("", msg);
	if (!neq(arg, "touch ", 6))
		return touch_fb(arg + 6, msg);
#endif
#ifndef MORPHEUS_PUB
	if (streq(arg, "hello")) {
		snprintf(msg, 96, "storage code at %p, sha256 self-test %s", (void *)ovl_main,
			 sha_selftest(msg) ? "FAILED" : "ok");
		fastboot_info(msg);
		return 0;
	}
#else
	if (streq(arg, "help")) {
		fastboot_info("oem sd init|off|info|backup <p,..|all>|list [n]|restore [n:]<p,..>|delete <n>");
		return 0;
	}
#endif
	if (streq(arg, "help")) {
		fastboot_info("oem sd init|off|info|wtest|backup <p,..|all>|list [n]|restore [n:]<p,..>|delete <n>|hello");
		return 0;
	}
	snprintf(msg, 96, "unknown: oem sd %s (try: oem sd help)", arg);
	return 1;
}
