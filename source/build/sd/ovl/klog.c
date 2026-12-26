/* Kernel log saver, lk side (developer build).
 * RAM is lost at every restart of this phone (research/b2_warmreset/RESULT.md), so the kernel itself writes its log into the expdb
 * partition while it runs: build/sd/klog/ksaver.c, put into the kernel in RAM here (like Protection, guard.c; boot.img is not changed).
 *   expdb + 16 MB: 20 slots of 3 MB, one per start: 4 KB header (struct lhdr), 1 MB start part (from 0.000 s), 2 MB ring (the latest lines).
 *   The kernel writes the header with ended = 0 while it runs, 1/2/3 at a restart / power off / halt. 0 at the next start = it crashed, froze
 *   or lost power.
 * At the next normal start lk copies the logs the ROM's setting keeps (After a crash: ended 0; Every restart: all) to MORPHEUS/LOGS on the SD
 * card (newest 20), remembered in misc (+0x3f40) so the card is only switched on when there is something new.
 * Per ROM (cfg.c ropt.klog): bit 0 = Detailed (ignore_loglevel printk.devkmsg=on), bits 1-2 = 0 off, 1 after a crash, 2 every restart.
 * Included by dev.c after guard.c. From the PC: tools/klog.py (fastboot fetch expdb:<offset>:<size>). */
#include "ksaver_blob.h"

#define KL_BASE 0x1000000u
#define KL_SLOT 0x300000u
#define KL_BOOT 0x100000u
#define KL_N 20u
#define KL_KEEP 20u                             /* files on the card */
#define MISC_KLOG (MISC_REC + 0x40)

struct lhdr {                                   /* = ksaver.c */
	char magic[8];
	u32 ver, seq, rom, t_start, slot_size, boot_sz, a_used, b_pos, b_wrap, ended, saves, last_ms, lost, mode, crash;
};
struct kst {                                    /* = ksaver.c, the part lk fills in */
	char magic[8];
	u32 slot_off, slot_size, boot_sz, seq, rom, t_start, flags;
};
struct kdone { char magic[8]; u32 seq, crc; };

static int kl_mode(u32 rom)                     /* 0 off, 1 after a crash, 2 every restart */
{
	struct cfgram *r = CR();
	return r && rom >= 1 && rom <= ROM_MAX ? (r->c.opt[rom - 1].klog >> 1) & 3 : 0;
}
static u32 kl_more(u32 rom)                     /* bit 3 save at a crash, bit 4 save every 2 s */
{
	struct cfgram *r = CR();
	return r && rom >= 1 && rom <= ROM_MAX ? r->c.opt[rom - 1].klog & 0x18u : 0;
}

/* ---------- into the kernel ---------- */
enum { S_TEXT, S_ETEXT, S_SHEP, S_RST, S_OFF, S_HALT, S_QW, S_VZ, S_REW, S_LINE, S_DEVT, S_GET, S_PUT, S_GETBLK, S_DIRTY, S_BREL, S_SYNC,
	S_SLEEP, S_NOW, S_PR, S_STOP, S_CSTOP, S_UDLY, S_QDW, S_M2J, S_DWTF, S_DWTFJ, S_JT, S_NTEXT = S_JT + 1, S_UBWQ = S_NTEXT, S_HPWQ, S_EDATA, S_BSS, S_N };
static u32 adrp_x0(u32 pc, u32 to)             /* to can be below pc: the page distance is signed */
{
	u32 d = (u32)((int)((to & ~0xfffu) - (pc & ~0xfffu)) >> 12);
	return 0x90000000u | (d & 3) << 29 | ((d >> 2) & 0x7ffff) << 5;
}
static u32 add_x0(u32 to) { return 0x91000000u | (to & 0xfff) << 10; }

/* the kernel image k is unpacked and not running yet. 0 = the saver is in, else why not (then nothing was changed) */
/* in->flags bit 3 (save at a crash) is cleared when the kernel has no place for it */
__attribute__((noinline)) const char *klog_patch(u8 *k, struct kst *in)
{
	static const char *const want[S_N] = { "_text", "_etext", "vmstat_shepherd$", "kernel_restart", "kernel_power_off", "kernel_halt",
		"queue_work_on", "vzalloc", "kmsg_dump_rewind", "kmsg_dump_get_line", "name_to_dev_t", "blkdev_get_by_dev", "blkdev_put",
		"__getblk_gfp", "mark_buffer_dirty", "__brelse", "sync_blockdev", "msleep", "ktime_get_boot_fast_ns", "printk",
		"smp_send_stop", "crash_smp_send_stop", "__udelay", "queue_delayed_work_on", "__msecs_to_jiffies", "delayed_work_timer_fn",
		"delayed_work_timer_fn.cfi_jt", "vmstat_shepherd$.cfi_jt", "system_unbound_wq", "system_highpri_wq", "_edata", "__bss_start" };
	static const u16 call[][2] = { { KS_k_queue_work_on, S_QW }, { KS_k_vzalloc, S_VZ }, { KS_k_kmsg_dump_rewind, S_REW },
		{ KS_k_kmsg_dump_get_line, S_LINE }, { KS_k_name_to_dev_t, S_DEVT }, { KS_k_blkdev_get_by_dev, S_GET }, { KS_k_blkdev_put, S_PUT },
		{ KS_k_getblk, S_GETBLK }, { KS_k_mark_buffer_dirty, S_DIRTY }, { KS_k_brelse, S_BREL }, { KS_k_sync_blockdev, S_SYNC },
		{ KS_k_msleep, S_SLEEP }, { KS_k_now_ns, S_NOW }, { KS_k_printk, S_PR }, { KS_k_qdw, S_QDW }, { KS_k_ms2j, S_M2J } };
	static const u16 hk[6][4] = { { S_SHEP, KS_h_shep, KS_h_shep_o, KS_h_shep_b }, { S_RST, KS_h_rst, KS_h_rst_o, KS_h_rst_b },
		{ S_OFF, KS_h_off, KS_h_off_o, KS_h_off_b }, { S_HALT, KS_h_halt, KS_h_halt_o, KS_h_halt_b },
		{ S_STOP, KS_h_stop, KS_h_stop_o, KS_h_stop_b }, { S_CSTOP, KS_h_cstop, KS_h_cstop_o, KS_h_cstop_b } };    /* last two: crash, optional */
	u32 at[S_N], i, len, base, end, gap, site[6], ins[6], use[6] = { 0, 1, 2, 3 }, jt, nh = 4;
	int pac[6];
	const char *e;
	u64 p;
	if (ru32(k + 0x38) != 0x644d5241)
		return "not an arm64 kernel";
	len = ru32(k + 16);
	if (ru32(k + 20) || len < 0x800000 || len > 0x7c80000)
		return "kernel size";
	if (!version_ok(k, len))
		return "kernel version not known";
	e = ksyms_n(k, len, want, S_N, S_NTEXT, 1u << S_JT | 1u << S_DWTFJ | 1u << S_STOP | 1u << S_CSTOP | 1u << S_UDLY | 1u << S_HPWQ, at);
	if (e)
		return e;
	for (i = 0; i < 4; i++) {
		pac[i] = entry_at(k, at[hk[i][0]], &site[i], &ins[i]);
		if (pac[i] < 0)
			return "a kernel function looks different";
	}
	if (in->flags & 8 && at[S_UDLY] && at[S_HPWQ])  /* the crash hooks (only when asked for): each one that looks as expected */
		for (i = 4; i < 6; i++)
			if (at[hk[i][0]] && (pac[nh] = entry_at(k, at[hk[i][0]], &site[nh], &ins[nh])) >= 0)
				use[nh++] = i;
	if (nh == 4 || use[4] != 4) {                   /* panic() calls smp_send_stop: without that hook, no crash save */
		in->flags &= ~8u;
		nh = 4;                                 /* and no crash hook at all */
	}
	gap = (at[S_EDATA] + 63) & ~63u;                /* the state: unused bytes between .data and .bss */
	if (at[S_BSS] < gap || at[S_BSS] - gap < 512 || at[S_EDATA] < at[S_ETEXT])
		return "no room for the state";
	end = at[S_ETEXT];
	for (base = end; base > 0x100000 && !ru32(k + base - 4); base -= 4)
		;
	base = (base + 127) & ~63u;
	if (base >= end || end - base < KS_SIZE + 64)
		return "no room in the kernel";
	jt = at[S_JT] ? at[S_JT] : at[S_SHEP];          /* the work item's function: the jump table entry when the kernel checks calls */
	/* from here on nothing can fail */
	memcpy(k + base, ks_blob, KS_SIZE);
	memset(k + gap, 0, 512);
	memcpy(k + gap, in, sizeof(*in));
#define KPUT(o, w) (*(u32 *)(k + base + (o)) = (w))
	for (i = 0; i < sizeof(call) / sizeof(call[0]); i++)
		KPUT(call[i][0], br(A_B, base + call[i][0], at[call[i][1]]));
	KPUT(KS_a_state, adrp_x0(base + KS_a_state, gap)); KPUT(KS_a_state + 4, add_x0(gap));
	KPUT(KS_a_jt, adrp_x0(base + KS_a_jt, jt)); KPUT(KS_a_jt + 4, add_x0(jt));
	KPUT(KS_a_ubwq, adrp_x0(base + KS_a_ubwq, at[S_UBWQ])); KPUT(KS_a_ubwq + 4, add_x0(at[S_UBWQ]));
	jt = at[S_DWTFJ] ? at[S_DWTFJ] : at[S_DWTF];   /* the saver's own timer: delayed_work_timer_fn */
	KPUT(KS_a_dwtf, adrp_x0(base + KS_a_dwtf, jt)); KPUT(KS_a_dwtf + 4, add_x0(jt));
	if (at[S_HPWQ]) { KPUT(KS_a_hpwq, adrp_x0(base + KS_a_hpwq, at[S_HPWQ])); KPUT(KS_a_hpwq + 4, add_x0(at[S_HPWQ])); }
	KPUT(KS_h_shep_a, pac[0] ? A_AUT : A_NOP);
	KPUT(KS_k_udelay, at[S_UDLY] ? br(A_B, base + KS_k_udelay, at[S_UDLY]) : A_NOP);
	for (i = 0; i < nh; i++) {
		KPUT(hk[use[i]][2], ins[i]);
		KPUT(hk[use[i]][3], br(A_B, base + hk[use[i]][3], site[i] + 4));
		*(u32 *)(k + site[i]) = br(A_B, site[i], base + hk[use[i]][1]);
		__asm__ volatile("dc civac, %0" ::"r"(k + site[i]) : "memory");
	}
	for (p = (u64)(k + base); p < (u64)(k + base + KS_SIZE); p += 64)
		__asm__ volatile("dc civac, %0" ::"r"(p) : "memory");
	for (p = (u64)(k + gap); p < (u64)(k + gap + 512); p += 64)
		__asm__ volatile("dc civac, %0" ::"r"(p) : "memory");
	__asm__ volatile("dsb sy" ::: "memory");
	return 0;
}

/* ---------- the slots in expdb ---------- */
static int kl_hdr_ok(const struct lhdr *h)
{
	return !neq(h->magic, "MORPHLG1", 8) && h->ver == 1 && h->slot_size == KL_SLOT && h->boot_sz == KL_BOOT && h->a_used <= KL_BOOT &&
	       h->b_pos < KL_SLOT - 4096 - KL_BOOT && h->seq;
}

/* every slot's header; returns how many were read (0 = no expdb) */
static u32 kl_heads(struct lhdr *h)
{
	void *d = bio_open_by_label("expdb");
	u32 i;
	if (!d)
		return 0;
	for (i = 0; i < KL_N; i++)
		if (bio_read(d, &h[i], KL_BASE + (u64)i * KL_SLOT, sizeof(*h)) != (long)sizeof(*h) || !kl_hdr_ok(&h[i]))
			memset(&h[i], 0, sizeof(*h));
	bio_close(d);
	return KL_N;
}

/* index of the newest valid slots, newest first; returns how many */
static u32 kl_order(const struct lhdr *h, u32 *o)
{
	u32 n = 0, i, j, t;
	for (i = 0; i < KL_N; i++)
		if (h[i].seq)
			o[n++] = i;
	for (i = 1; i < n; i++)
		for (j = i; j && h[o[j]].seq > h[o[j - 1]].seq; j--)
			t = o[j], o[j] = o[j - 1], o[j - 1] = t;
	return n;
}

static void kl_when(char *o, u32 n, const struct lhdr *h)      /* "Fri 18 Dec  13:14", or "start 42" with no clock */
{
	struct cfgram *r = CR();
	struct ct c;
	char t[16];
	if (!h->t_start) {
		snprintf(o, n, "start %u", h->seq);
		return;
	}
	ct_of((long)h->t_start + (r ? r->c.tz : TZ_DEFAULT) * 60L, &c);
	hm_txt(t, sizeof(t), &c, h12(), 0);
	snprintf(o, n, "%s %u %s  %s", wdab[lang_now()][c.wd], c.d, monab[lang_now()][c.mo - 1], t);
}

static void kl_dur(char *o, u32 n, u32 ms)
{
	u32 s = ms / 1000;
	if (s < 120)
		snprintf(o, n, "%u s", s);
	else if (s < 7200)
		snprintf(o, n, "%u min", s / 60);
	else
		snprintf(o, n, "%u h %u min", s / 3600, s / 60 % 60);
}

static void kl_end(char *o, u32 n, const struct lhdr *h)        /* how that start ended */
{
	char d[24];
	kl_dur(d, sizeof(d), h->last_ms);
	if (h->ended == 1 || h->ended == 2 || h->ended == 3)
		snprintf(o, n, "%s after %s", tr(h->ended == 2 ? "powered off" : "ended normally"), d);
	else if (h->crash == 1)
		snprintf(o, n, "crashed after %s, saved at the crash", d);
	else
		snprintf(o, n, "stopped after %s", d);
}

/* the log of slot i as text: a few lines about the start, then the start part, then the ring in order. *len = bytes; free() it */
static char *kl_text(u32 i, const struct lhdr *h, u32 *len)
{
	void *d = bio_open_by_label("expdb");
	u32 bsz = KL_SLOT - 4096 - KL_BOOT, n = 0, a, b;
	char *t, w[40], e[48], rn[RN(0)];
	u8 *s;
	struct cfgram *r = CR();
	int lg = r ? r->lang : 0;
	if (!d)
		return 0;
	if (r)                                  /* the text is English in every language: it goes to files and to the PC */
		r->lang = 0;
	s = malloc(KL_SLOT);
	t = s ? malloc(KL_SLOT + 512) : 0;
	if (!t || bio_read(d, s, KL_BASE + (u64)i * KL_SLOT, KL_SLOT) != (long)KL_SLOT) {
		bio_close(d);
		free(s);
		free(t);
		if (r)
			r->lang = lg;
		return 0;
	}
	bio_close(d);
	kl_when(w, sizeof(w), h);
	kl_end(e, sizeof(e), h);
	rom_name(rn, h->rom);
	n = (u32)snprintf(t, 512, "Morpheus kernel log\nROM: %s\nStarted: %s\nEnded: %s%s\nSaved %u times%s\n\n", rn, w,
			  h->ended || h->crash == 1 ? "" : "did not end normally (crash, freeze or power loss), ", e, h->saves, h->lost ? ", some saves failed" : "");
	memcpy(t + n, s + 4096, h->a_used);             /* the start part, without the padding at its end */
	n += h->a_used;
	while (n && t[n - 1] == ' ')
		n--;
	if (h->a_used == KL_BOOT && h->b_pos && !h->b_wrap) {
		memcpy(t + n, s + 4096 + KL_BOOT, h->b_pos);
		n += h->b_pos;
	} else if (h->a_used == KL_BOOT && h->b_wrap) { /* the ring from its oldest whole line */
		const u8 *rg = s + 4096 + KL_BOOT;
		for (a = 0; a < bsz && rg[(h->b_pos + a) % bsz] != '\n'; a++)
			;
		b = a < bsz ? bsz - a - 1 : 0;          /* bytes behind that line end */
		a = (h->b_pos + a + 1) % bsz;           /* where they start */
		n += (u32)snprintf(t + n, 64, "\n[... older lines were dropped ...]\n");
		memcpy(t + n, rg + a, b < bsz - a ? b : bsz - a);
		if (b > bsz - a)
			memcpy(t + n + (bsz - a), rg, b - (bsz - a));
		n += b;
	}
	free(s);
	if (r)
		r->lang = lg;
	*len = n;
	return t;
}

/* ---------- the SD card: MORPHEUS/LOGS/K<seq>.TXT ---------- */
static const char *kl_dir(struct vol *v, clus_t *dir)
{
	clus_t m;
	struct dent d;
	if (dir_morpheus(v, &m, 1))
		return "card write failed";
	if (!dir_find(v, m, "LOGS       ", &d) && (d.attr & 0x10)) {
		*dir = d.clus;
		return 0;
	}
	return dir_mkdir(v, m, "LOGS       ", "LOGS", dir) ? "card write failed" : 0;
}

static void kl_n83(char *n83, char *name, u32 seq, const char *kind)
{
	snprintf(n83, 12, "%s%06u TXT", kind, seq % 1000000);
	snprintf(name, 24, "%s%06u.TXT", kind, seq % 1000000);
}

static const char *kl_file(struct vol *v, clus_t dir, const char *n83, const char *name, const char *t, u32 n)
{
	u32 clb = v->f.spc * 512, k, i, lba;
	clus_t first;
	struct fcur fc;
	struct dent d;
	u8 *last = malloc(512);                 /* the last, partial sector */
	if (!last)
		return "out of memory";
	if (!dir_find(v, dir, n83, &d) && (dir_del(v, &d) || (d.clus && fat_free_chain(v, d.clus)))) {
		free(last);
		return "card write failed";
	}
	if (fat_alloc(v, (n + clb - 1) / clb, &first)) {
		free(last);
		return "the card is full";
	}
	fc_start(v, &fc, first);
	for (k = 0; k < n; k += i) {
		i = fc_next(&fc, 1u << 20, &lba);
		if (!i)
			break;
		if (n - k >= i) {
			if (v_wr(v, lba, t + k, i / 512))
				break;
		} else {                                /* the end: whole sectors from the text, the rest through a sector buffer */
			u32 full = (n - k) & ~511u;
			if (full && v_wr(v, lba, t + k, full / 512))
				break;
			if (n - k > full) {
				memset(last, 0, 512);
				memcpy(last, t + k + full, n - k - full);
				if (v_wr(v, lba + full / 512, last, 1))
					break;
			}
			i = n - k;
		}
	}
	free(last);
	if (k < n || dir_add(v, dir, n83, name, first, n, 0x20) || fat_flush(v))
		return "card write failed";
	return 0;
}

static int kl_keep(const struct lhdr *h) { return h->ended ? h->mode == 2 : h->mode != 0; }

/* copy what the settings keep; *done = the newest start looked at. 0 = ok */
static const char *kl_copy(const struct lhdr *h, u32 *done)
{
	u32 o[KL_N], n = kl_order(h, o), i, len, mb, s;
	struct vol v;
	clus_t dir;
	struct dent de;
	char n83[12], name[24], msg[80], *t;
	const char *e = 0;
	u8 *sec;
	for (i = 0; i < n; i++)
		if (h[o[i]].seq > *done && kl_keep(&h[o[i]]))
			break;
	if (i == n)
		goto all;                               /* nothing to keep: no card needed */
	if (sd_start(&mb, msg))
		return "no SD card";
	sec = malloc(512);
	e = !sec ? "out of memory" : vol_open(&v, sec);
	if (!e) {
		e = kl_dir(&v, &dir);
		for (i = n; !e && i--;) {               /* oldest first */
			const struct lhdr *x = &h[o[i]];
			if (x->seq <= *done || !kl_keep(x))
				continue;
			t = kl_text(o[i], x, &len);
			kl_n83(n83, name, x->seq, "K");
			e = t ? kl_file(&v, dir, n83, name, t, len) : "expdb read failed";
			free(t);
			for (s = x->seq > KL_KEEP * 3 ? x->seq - KL_KEEP * 3 : 1; !e && s + KL_KEEP <= x->seq; s++) {
				kl_n83(n83, name, s, "K");      /* keep the newest 20 */
				if (!dir_find(&v, dir, n83, &de))
					e = dir_del(&v, &de) || (de.clus && fat_free_chain(&v, de.clus)) || fat_flush(&v) ? "card write failed" : 0;
			}
		}
		vol_close(&v);
	}
	free(sec);
	sd_hw_off();
	if (e)
		return e;
all:
	for (i = 0; i < n; i++)
		if (h[o[i]].seq > *done)
			*done = h[o[i]].seq;
	return 0;
}

static u32 kl_done(int write, u32 seq)
{
	struct kdone r;
	if (write) {
		memset(&r, 0, sizeof(r));
		memcpy(r.magic, "MORPHKLD", 8);
		r.seq = seq;
		r.crc = crc32(&r, 12);
		misc_io(MISC_KLOG, &r, sizeof(r), 1);
		return seq;
	}
	if (misc_io(MISC_KLOG, &r, sizeof(r), 0) || neq(r.magic, "MORPHKLD", 8) || crc32(&r, 12) != r.crc)
		return 0;
	return r.seq;
}

/* the kernel is unpacked (event 7, before Protection): copy the last starts' logs, then put the saver in if this ROM wants it */
static const char *klog_boot(u8 *k, int *noc, u32 *seq)    /* the saver's problem this start (0 = none or off); *noc: no crash save here */
{
	struct lhdr *h;
	struct kst in;
	u32 o[KL_N], n, done, d0, rom, t0 = cur_ms();
	int mode;
	long t;
	const char *e;
	char a[64];
	*noc = 0;
	*seq = 0;
	if (boot_mode() != 0)                           /* normal starts only, like the boot options */
		return 0;
	lang_on(0);                                     /* the files are in English; guard_boot switches the language back on */
	rom = CR() && CR()->act ? CR()->act : rom_active();
	mode = kl_mode(rom);
	h = malloc(KL_N * sizeof(*h));
	if (!h)
		return 0;
	if (!kl_heads(h)) {
		free(h);
		return 0;
	}
	n = kl_order(h, o);
	d0 = done = kl_done(0, 0);
	if (n && h[o[0]].seq < done)                    /* expdb was wiped: start again */
		d0 = done = 0;
	if (n && h[o[0]].seq > done)                    /* one try per start: marked first, so a copy that fails can't stop every start */
		kl_done(1, h[o[0]].seq);                /* (the logs stay in expdb: Tools > Logs, tools/klog.py) */
	e = n ? kl_copy(h, &done) : 0;
	(void)d0;
	if (e)
		lk_printf("[Morpheus] kernel log: not copied: %s\n", e);
	if (mode) {
		memset(&in, 0, sizeof(in));
		memcpy(in.magic, "MORPHKS1", 8);
		in.seq = n ? h[o[0]].seq + 1 : 1;
		in.slot_off = KL_BASE + (in.seq % KL_N) * KL_SLOT;
		in.slot_size = KL_SLOT;
		in.boot_sz = KL_BOOT;
		in.rom = rom;
		in.t_start = now_utc(&t) ? (u32)t : 0;
		in.flags = (u32)mode | kl_more(rom);       /* + bit 3 save at a crash, bit 4 every 2 s */
		e = klog_patch(k, &in);
		lk_printf("[Morpheus] kernel log: %s%s, start %u, slot %u, %u ms%s\n", e ? "NOT SAVED: " : "saver on", e ? e : "", in.seq, in.seq % KL_N,
			  cur_ms() - t0, kl_more(rom) & 8 ? in.flags & 8 ? ", crash save on" : ", crash save: not in this kernel" : "");
		snprintf(a, sizeof(a), "androidboot.morpheus.klog=%d,%s%s", mode, e ? "error" : "on", !e && in.flags & 8 ? ",crash" : "");
		if (kcmd_buf[0] && kcmd_buf[1] >= kcmd_buf[0] && kcmd_buf[1] + slen(a) + 258 <= kcmd_buf[2])
			kcmd_add(a);
		*seq = e ? 0 : in.seq;
		*noc = !e && kl_more(rom) & 8 && !(in.flags & 8);
		free(h);
		return e;
	}
	free(h);
	return 0;
}

/* ---------- the last start's problems (design/klog3_preview.py, guard3_preview.py): misc record, start screen ---------- */
static void kver(const u8 *k, char *o, u32 n)    /* "Linux 6.1.57-android14-11" from the kernel's banner */
{
	u32 len = ru32(k + 16), i;
	const u8 *p, *e = k + (len > 0x800000 && len <= 0x7c80000 ? len : 0x800000) - 200;
	snprintf(o, n, "Linux (version not found)");
	if (ru32(k + 0x38) != 0x644d5241)
		return;
	for (p = k + 0x100000; p < e; p += 4)
		if (ru32(p) == 0x756e694c && !neq(p, "Linux version ", 14) && p[14] >= '0' && p[14] <= '9') {   /* not a "%s" format */
			memcpy(o, "Linux ", 6);
			for (i = 0; i + 7 < n && p[14 + i] > ' ' && p[14 + i] < 0x7f; i++)
				o[6 + i] = (char)p[14 + i];
			o[6 + i] = 0;
			return;
		}
}

/* after the saver and Protection: remember what failed, and say it on the screen for 4 s (POWER: at once). Android starts anyway */
static void boot_notice(u8 *k, const char *ke, const char *ge, const char *ge2, int noc)
{
	char v[60], t[80];
	u64 keep;
	u8 *st;
	u32 t0, rom = CR() && CR()->act ? CR()->act : rom_active();
	int y;
	kver(k, v, 57);                                 /* one screen line */
	kr_put(rom, (ke ? KR_LOG : 0) | (ge ? KR_PRO : 0) | (noc ? KR_NOCRASH : 0), v);
	if (!(ke || ge || ge2) || !(st = scr_on(&keep)))
		return;
	rom_probe(ST());
	if (ke || ge) {
		ui_top(ke && ge ? "THIS START" : ke ? "KERNEL LOG" : "PROTECTION");
		m_text(XL, 342, ke && ge ? "Protection and kernel log are off" : ke ? "The kernel log is off for this start" :
		       "Protection is off for this start", 3, C_WARN, 0);
		m_text(XL, 422, "Morpheus does not know this kernel:", 2, C_ITEM, 0);
		snprintf(t, sizeof(t), "%s%s", v, neq(v, "Linux 5.10.", 11) && slen(v) <= 41 ? " (it knows 5.10)" : "");
		(m_text)(XL, 468, t, 2, C_ITEM, 0);
		y = 534;
		if (neq(ke ? ke : ge, "kernel version not known", 24)) {
			(m_text)(XL, y, ke ? ke : ge, 2, C_LABEL, 0);   /* not the version (e.g. a 5.10 built differently): the reason */
			y += 66;
		}
		if (ke && ge) {
			m_text(XL, y, "Protection", 2, C_LABEL, 0);
			m_text(400, y, "not active", 2, C_WARN, 0);
			m_text(XL, y + 48, "Kernel log", 2, C_LABEL, 0);
			m_text(400, y + 48, "not saved", 2, C_WARN, 0);
			m_text(XL, y + 116, "Android starts anyway. The kernel was not changed.", 2, C_LABEL, 0);
			y += 182;
		} else if (ke) {
			m_text(XL, y, "Android starts anyway. Nothing of this start", 2, C_LABEL, 0);
			m_text(XL, y + 46, "is saved. The kernel was not changed.", 2, C_LABEL, 0);
			y += 112;
		} else {
			m_text(XL, y, "Android starts anyway, NOT protected: Android,", 2, C_LABEL, 0);
			m_text(XL, y + 46, "root and recovery can write everywhere.", 2, C_LABEL, 0);
			m_text(XL, y + 92, "The kernel was not changed.", 2, C_LABEL, 0);
			y += 158;
		}
		rule(y + 4);
		m_text(XL, y + 34, "It starts in 4 seconds.", 2, C_LABEL, 0);
		if (!(ke && ge)) {
			m_text(XL, y + 80, ke ? "To stop this message: Settings > Boot options >" : "To stop this message: Tools > Protection >", 2, C_LABEL, 0);
			m_text(XL, y + 126, ke ? "Kernel log > Off." : "No protection, or start a kernel Morpheus knows.", 2, C_LABEL, 0);
		}
		ui_foot("POWER: start now");
	} else {                                        /* the kernel is fine, the partition table is not: only the preloader */
		ui_top("PROTECTION");
		m_text(XL, 336, "Only the preloader is protected", 3, C_WARN, 0);
		m_text(XL, 416, "Not everything could be protected:", 2, C_ITEM, 0);
		(m_text)(XL, 462, ge2, 2, C_ITEM, 0);
		m_text(XL, 542, "It starts in 4 seconds.", 2, C_LABEL, 0);
		ui_foot("POWER: start now");
	}
	m_flush();
	for (t0 = cur_ms(); cur_ms() - t0 < 4000 && !detect_key(2); udelay(20000))
		wdt_kick();
	scr_off(st, keep);
}

/* ---------- Settings > Boot options > Kernel log (design/v3_klog.png) ---------- */
struct klo { u8 *v; int box, noc; };            /* box: the last start's kernel was not known (design/klog3_preview.py kl3_page),
                                                   noc: it had no place for the crash save (kl3_nocrash) */
static void kl_gseg(int y, int on)              /* "Last save", greyed: this kernel has no place for it */
{
	int w = (W - 120) / 2, x = 60 + w;
	w = W - 60 - x;
	m_fill(x, y, w, 110, C_BG);
	m_box(x, y, w, 110, on ? C_WHITE : C_FRAME);
	m_text(x + (w - slen(tr("Last save")) * CW * 3) / 2, y + 31, "Last save", 3, C_SOON, 0);
	zadd(x, y, w, 110, on, 0, 0);
}
static void kl_opt_item(void *ctx, int i, int on)
{
	static const char *const nm[3] = { "Off", "After a crash", "Every restart" }, *const hp[3] = { "Nothing is kept",
		"Only when the phone crashed or froze", "Also without a crash" };
	struct klo *o = ctx;
	u8 v = *o->v;
	int y, c = on ? C_WHITE : C_ITEM, b = o->box;
	if (!i) {
		vrow(332, "< Back", 0, 0, on);
		return;
	}
	if (i <= 3) {
		y = (b ? 642 : 532) + (i - 1) * RP;
		zrow(y, RP - 14, on, C_BLUE, 0);
		m_text(XL + 20, y + 14, nm[i - 1], 3, c, 0);
		m_text(XL + 20, y + 74, hp[i - 1], 2, on ? C_WHITE : C_LABEL, 0);
		m_box(XR - 60, y + 43, 40, 40, on ? C_WHITE : C_FRAME);
		if (((v >> 1) & 3) == i - 1)
			m_fill(XR - 50, y + 53, 20, 20, on ? C_WHITE : C_BATT);
		return;
	}
	if (i <= 5)
		seg(b ? 1146 : 532 + 3 * RP + 100, 2, i - 4, i == 4 ? "Normal" : "Detailed", (v & 1) == i - 4, on);
	else if (i == 7 && o->noc)
		kl_gseg(1322, on);
	else if (i <= 7)
		seg(b ? 1364 : 1322, 2, i - 6, i == 6 ? "Off" : "Last save", ((v >> 3) & 1) == i - 6, on);
	else
		seg(b ? 1582 : 1632, 2, i - 8, i == 8 ? "10 s" : "2 s", ((v >> 4) & 1) == i - 8, on);
}

static void klog_opts(u32 num)
{
	struct cfgram *r = CR();
	struct kres kr;
	struct klo o;
	char t[80];
	int sel = 1, i, ch = 0;
	if (!r || num < 1 || num > ROM_MAX)
		return;
	o.v = &r->c.opt[num - 1].klog;
	kr_get(&kr);
	o.box = kr.rom == num && kr.bits & KR_LOG;
	o.noc = kr.rom == num && kr.bits & KR_NOCRASH;
	sel = 1 + ((*o.v >> 1) & 3);
	for (;;) {
		ui_top("BOOT OPTIONS  >  KERNEL LOG");
		ui_foot(FOOT_SEL);
		if (o.box) {                            /* positions: design/klog3_preview.py (kl3_page.png) */
			char rn[RN(0)];
			rom_name(rn, num);
			m_box(60, 466, W - 120, 104, C_WARN);
			snprintf(t, sizeof(t), "Last start of %s: kernel not known", rn);
			(m_text)(XL + 20, 480, t, 2, C_WARN, 0);
			kr.ver[36] = 0;                 /* the line must fit: 57 letters */
			snprintf(t, sizeof(t), "%s: nothing was saved", kr.ver);
			(m_text)(XL + 20, 524, t, 2, C_ITEM, 0);
			m_text(XL, 592, "KEEP AND SHOW THE LOG", 2, C_SUB, 0);
			rule(1066);
			m_text(XL, 1096, "HOW MUCH", 2, C_SUB, 0);
			rule(1284);
			m_text(XL, 1314, "AT A CRASH", 2, C_SUB, 0);
			rule(1502);
			m_text(XL, 1532, "SAVE EVERY", 2, C_SUB, 0);
			rule(2038);
			m_text(XL, 2068, "The choices stay: they work again with a", 2, C_LABEL, 0);
			m_text(XL, 2114, "kernel Morpheus knows.", 2, C_LABEL, 0);
		} else {                                /* positions: design/klog2_preview.py (kl2_page.png) */
			m_text(XL, 476, "KEEP AND SHOW THE LOG", 2, C_SUB, 0);
			rule(532 + 3 * RP + 4);
			m_text(XL, 532 + 3 * RP + 50, "HOW MUCH", 2, C_SUB, 0);
			m_text(XL, 1192, "Detailed adds driver messages, starts slower.", 2, C_LABEL, 0);
			rule(1242);
			m_text(XL, 1272, "AT A CRASH", 2, C_SUB, 0);
			if (o.noc) {
				m_text(XL, 1456, "Last save: not in this kernel (no place for it).", 2, C_WARN, 0);
				m_text(XL, 1502, "The rest of the log is saved as usual.", 2, C_LABEL, 0);
			} else {
				m_text(XL, 1456, "Last save: keeps the error report. Tried while", 2, C_LABEL, 0);
				m_text(XL, 1502, "the kernel is broken, so it can fail.", 2, C_WARN, 0);
			}
			rule(1552);
			m_text(XL, 1582, "SAVE EVERY", 2, C_SUB, 0);
			m_text(XL, 2084, "2 s: less is missing at a crash, more writes.", 2, C_LABEL, 0);
			rule(2134);
			m_text(XL, 2164, "Saved to the SD card: MORPHEUS/LOGS, the newest 20.", 2, C_ITEM, 0);
			m_text(XL, 2210, "Read it in Tools > Logs.", 2, C_LABEL, 0);
		}
		items(&o, kl_opt_item, 10, sel);
		i = item_wait(&o, kl_opt_item, 10, &sel);
		if (!i)
			break;
		if (i == 7 && o.noc)
			continue;                       /* greyed */
		if (i <= 3)
			*o.v = (u8)((*o.v & ~6u) | (i - 1) << 1);
		else if (i <= 5)
			*o.v = (u8)((*o.v & ~1u) | (i == 5));
		else if (i <= 7)
			*o.v = (u8)((*o.v & ~8u) | (i == 7) << 3);
		else
			*o.v = (u8)((*o.v & ~16u) | (i == 9) << 4);
		ch = 1;
	}
	if (ch)
		save_msg();
}

/* ---------- Tools > Logs (design/lg_*.png) ---------- */
struct kls { struct lhdr h[KL_N]; u32 o[KL_N], n; };

static void clip(int x, int y, const char *t, int sc, int c, int w);
static void kl_row(int y, const struct lhdr *h, int on)
{
	char w[40], e[56], rn[RN(0)], s[24];
	u32 kb = h->a_used + (h->b_wrap ? KL_SLOT - 4096 - KL_BOOT : h->b_pos);
	kl_when(w, sizeof(w), h);
	rom_name(rn, h->rom);
	kl_end(e, sizeof(e), h);
	snprintf(s, sizeof(s), kb >= 1048576 ? "%u.%u MB" : "%u KB", kb >= 1048576 ? kb >> 20 : kb >> 10, (kb >> 10) % 1024 * 10 / 1024);
	zrow(y, RP - 14, on, C_BLUE, 0);
	m_text(XL + 20, y + 14, w, 3, on ? C_WHITE : C_ITEM, 0);
	{                                       /* a word, not only a colour (design/proposed 1/ux_logs.png) */
		int cr = !h->ended && (h->crash == 1 || h->last_ms < 120000), c = h->ended ? C_OK : cr ? C_FAIL : C_WARN, x;
		const char *g = h->ended ? "OK" : cr ? "CRASH" : "STOPPED";
		m_fill(60, y, 8, RP - 14, c);
		m_box(XL + 20, y + 68, tw(g) + 20, 42, on ? C_WHITE : c);
		m_text(XL + 30, y + 73, g, 2, on ? C_WHITE : c, 0);
		x = XL + 20 + tw(g) + 36;
		snprintf(w, sizeof(w), "%s . ", rn);
		(m_text)(x, y + 74, w, 2, on ? C_WHITE : C_LABEL, 0);
		x += (int)slen(w) * CW * 2;
		if ((int)slen(e) * CW * 2 > XR - 20 - x)        /* long ROM name: the time alone, the word in front says how it ended */
			kl_dur(e, sizeof(e), h->last_ms);
		clip(x, y + 74, e, 2, on ? C_WHITE : C_LABEL, XR - 20 - x);
	}
	m_text(XR - 20 - tw(s), y + 22, s, 2, on ? C_WHITE : C_SUB, 0);
}

#include "logview.c"
#include "blog.c"

static void kl_view(u32 i, const struct lhdr *h)
{
	u32 len = 0;
	char cr[48], w[32], *t = kl_text(i, h, &len);
	if (!t) {
		ui_msg("Kernel log", "It could not be read from expdb.", 0, 1);
		return;
	}
	kl_when(w, sizeof(w), h);
	snprintf(cr, sizeof(cr), "KERNEL LOGS  >  %s", w);
	kv_run(cr, t, len, !h->ended);                  /* opens at the end when it stopped: that is where it went wrong */
	free(t);
}

struct klv { struct kls *s; int top; };
static void kl_list_item(void *ctx, int i, int on)
{
	struct klv *c = ctx;
	if (!i) {
		vrow(332, "< Back", 0, 0, on);
		return;
	}
	if (i - 1 >= c->top && i - 1 < c->top + 9)
		kl_row(332 + (i - c->top) * RP, &c->s->h[c->s->o[i - 1]], on);
}

static void kl_list(struct kls *s)
{
	struct klv c = { s, 0 };
	int sel = s->n ? 1 : 0, i;
	char t[24];
	for (;;) {
		if (sel - 1 >= c.top + 9)
			c.top = sel - 9;
		if (sel >= 1 && sel - 1 < c.top)
			c.top = sel - 1;
		ui_top("LOGS  >  KERNEL LOGS");
		ui_foot(FOOT_SEL);
		snprintf(t, sizeof(t), "%u saved", s->n);
		m_text(XR - tw(t), 248, t, 2, C_LABEL, 0);
		if (!s->n)
			m_text(XL, 532, "No kernel log saved yet.", 2, C_LABEL, 0);
		else
			m_text(XL, 332 + 10 * RP + 6, "CRASH = a crash, or stopped in the first 2 min.", 2, C_LABEL, 0),
			m_text(XL, 332 + 10 * RP + 50, "STOPPED = later. OK = ended normally.", 2, C_LABEL, 0);
		items(&c, kl_list_item, (int)s->n + 1, sel);
		i = item_wait(&c, kl_list_item, (int)s->n + 1, &sel);
		if (!i)
			return;
		kl_view(s->o[i - 1], &s->h[s->o[i - 1]]);
	}
}

static void kl_history(struct kls *s)                   /* one start per two lines, in the log viewer (pages, taps) */
{
	char w[40], e[56], rn[RN(0)], *t = malloc(KL_N * 140 + 1);
	u32 i, n = 0;
	if (!t)
		return;
	for (i = 0; i < s->n; i++) {
		const struct lhdr *h = &s->h[s->o[i]];
		kl_when(w, sizeof(w), h);
		rom_name(rn, h->rom);
		kl_end(e, sizeof(e), h);
		n += (u32)snprintf(t + n, 140, "%s  .  %s\n    %s%s\n", w, rn, h->ended ? "" : "! ", e);
	}
	pager("LOGS  >  BOOT HISTORY", t, n, 0, "Only starts with the kernel log on are listed.");
	free(t);
}

/* one file: the newest start that did not end normally, its kernel log, and the preloader + lk log store's last 256 KB */
static const char *kl_report(struct kls *s, char *name)
{
	u32 i, len = 0, mb, n;
	const struct lhdr *h = 0;
	char *t = 0, n83[12], msg[80], *r;
	u8 *sec = 0, *pl = 0;
	struct vol v;
	clus_t dir;
	void *d;
	const char *e;
	for (i = 0; i < s->n && !h; i++)
		if (!s->h[s->o[i]].ended)
			h = &s->h[s->o[i]];
	if (!h)
		return "no crash in the saved logs";
	t = kl_text((u32)(h - s->h), h, &len);
	pl = malloc(0x40000);
	r = t && pl ? malloc(len + 0x40000 + 512) : 0;    /* header 256 + log + marker line + filtered store */
	d = bio_open_by_label("expdb");
	e = !r ? "out of memory" : !d || bio_read(d, pl, 0x8000000 - 0x40000, 0x40000) != 0x40000 ? "expdb read failed" : 0;
	if (d)
		bio_close(d);
	if (!e) {
		n = (u32)snprintf(r, 256, "Morpheus crash report (no serial number, IMEI or files)\nMorpheus %s\n\n", VER_NO);
		memcpy(r + n, t, len);
		n += len;
		n += (u32)snprintf(r + n, 128, "\n\n---- preloader + lk log (the last 256 KB of their store in expdb) ----\n");
		for (i = 0; i < 0x40000; i++)
			if ((pl[i] >= 32 && pl[i] < 127) || pl[i] == '\n')
				r[n++] = (char)pl[i];
		if (sd_start(&mb, msg))
			e = "no SD card";
		else {
			sec = malloc(512);
			e = !sec ? "out of memory" : vol_open(&v, sec);
			if (!e) {
				e = kl_dir(&v, &dir);
				kl_n83(n83, name, h->seq, "R");
				if (!e)
					e = kl_file(&v, dir, n83, name, r, n);
				vol_close(&v);
			}
			sd_hw_off();
		}
	}
	free(sec);
	free(pl);
	free(r);
	free(t);
	return e;
}

static const char *kl_delete(u32 *nd)                  /* every K*.TXT and R*.TXT in MORPHEUS/LOGS */
{
	struct vol v;
	clus_t dir;
	struct fent *f = malloc(256 * sizeof(*f));
	struct dent de;
	char n83[12], msg[80];
	u32 n, i, j, mb;
	u8 *sec = malloc(512);
	const char *e;
	*nd = 0;
	if (!f || !sec) {
		free(f);
		free(sec);
		return "out of memory";
	}
	if (sd_start(&mb, msg)) {
		free(f);
		free(sec);
		return "no SD card";
	}
	e = vol_open(&v, sec);
	if (!e) {
		e = kl_dir(&v, &dir);
		n = e ? 0 : dir_list(&v, dir, f, 256);
		for (i = 0; i < n && !e; i++) {
			const char *s = f[i].name;
			if ((s[0] != 'K' && s[0] != 'R') || slen(s) != 11 || neq(s + 7, ".TXT", 4))
				continue;
			for (j = 0; j < 7; j++)
				n83[j] = s[j];
			memcpy(n83 + 7, " TXT", 5);
			if (!dir_find(&v, dir, n83, &de)) {
				e = dir_del(&v, &de) || (de.clus && fat_free_chain(&v, de.clus)) || fat_flush(&v) ? "card write failed" : 0;
				*nd += !e;
			}
		}
		vol_close(&v);
	}
	sd_hw_off();
	free(f);
	free(sec);
	return e;
}

static void logs_item(void *ctx, int i, int on)
{
	struct kls *s = ctx;
	char t[64], w[56];
	static const int y[6] = { 332, 472, 612, 752, 892, 1032 };
	if (!i)
		vrow(y[0], "< Back", 0, 0, on);
	else if (i == 1) {
		if (s->n) {
			kl_end(w, sizeof(w), &s->h[s->o[0]]);
			snprintf(t, sizeof(t), "%u saved, newest: %s", s->n, w);
		} else
			snprintf(t, sizeof(t), "None saved yet");
		vrow(y[1], "Kernel logs", t, ">", on);
	} else if (i == 2)
		vrow(y[2], "Bootloader log", "This start and the one before it", ">", on);
	else if (i == 3)
		vrow(y[3], "Boot history", "The last 20 starts", ">", on);
	else if (i == 4)
		vrow(y[4], "Save a crash report", "Newest crash, lk + preloader logs", "SD card", on);
	else
		vrow(y[5], "Delete saved logs", "Kernel logs and reports on the card", 0, on);
}

static void logs_menu(void)
{
	struct kls *s = malloc(sizeof(*s));
	static const char *const mn[3] = { "off", "after a crash", "every restart" };
	char t[64], name[24], a[64];
	const char *e;
	int sel = 1, i, y, m;
	u32 nd, rom = CR() ? CR()->act : 0;
	if (!s)
		return;
	if (!kl_heads(s->h))
		memset(s->h, 0, sizeof(s->h));
	s->n = kl_order(s->h, s->o);
	for (;;) {
		ui_top("TOOLS  >  LOGS");
		ui_foot(FOOT_SEL);
		y = 1032 + RP + 4;
		rule(y);
		m_text(XL, y + 30, "THIS ROM", 2, C_SUB, 0);
		m = kl_mode(rom);
		snprintf(t, sizeof(t), "%s, %s", tr(mn[m]), tr(CR() && rom && (CR()->c.opt[rom - 1].klog & 1) ? "detailed" : "normal"));
		m_text(XL, y + 84, "Kernel log", 2, C_LABEL, 0);
		(m_text)(330, y + 84, t, 2, C_ITEM, 0);
		m_text(XL, y + 130, "Saved in", 2, C_LABEL, 0);
		m_text(330, y + 130, "MORPHEUS/LOGS, the newest 20", 2, C_ITEM, 0);
		m_text(XL, y + 190, "Change it: Settings > Boot options.", 2, C_LABEL, 0);
		m_text(XL, y + 236, "From the PC: tools/klog.py", 2, C_LABEL, 0);
		items(s, logs_item, 6, sel);
		i = item_wait(s, logs_item, 6, &sel);
		if (!i)
			break;
		if (i == 1)
			kl_list(s);
		else if (i == 2)
			bl_page(0);
		else if (i == 3)
			kl_history(s);
		else if (i == 4) {
			e = kl_report(s, name);
			snprintf(a, sizeof(a), "MORPHEUS/LOGS/%s", name);
			if (e)
				ui_msg("No report saved", e, 0, 1);
			else
				ui_msg("Crash report saved", a, 0, 0);
		} else {
			static const char *const l[] = { "Every kernel log and report in", "MORPHEUS/LOGS on the SD card." };
			if (ui_ask("DELETE SAVED LOGS", l, 2, "Delete", 1) != 1)
				continue;
			e = kl_delete(&nd);
			snprintf(a, sizeof(a), "%u files deleted", nd);
			ui_msg(e ? "Not all deleted" : "Deleted", e ? e : a, 0, e != 0);
		}
	}
	free(s);
}
