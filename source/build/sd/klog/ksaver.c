/* Kernel log saver: put into the kernel IN RAM by Morpheus (ovl/klog.c) before the kernel starts, like Protection (boot.img is not changed).
 * It writes the kernel log into a slot of the expdb partition while the phone runs: every 10 s for the first 2 minutes (the start), then
 * every 30 s (only new lines), or every 2 s when asked, and a last time with an "ended normally" mark when the kernel restarts, powers off or halts. lk reads the
 * slot at the next start: no end mark = the phone crashed, froze or lost power.
 * Hooks (a branch at the start of each, placed by lk):
 *   vmstat_shepherd   its first run starts the saver's own delayed work (a normal timer: vmstat_shepherd's own timer is deferrable,
 *                     so an idle phone runs it late). The work's function is vmstat_shepherd itself (a target the kernel's call
 *                     checks accept); this hook runs the save for it, re-arms the timer and returns.
 *   kernel_restart, kernel_power_off, kernel_halt: the last save + end mark, before the devices are shut down.
 *   smp_send_stop, crash_smp_send_stop (only with "At a crash: Last save"): panic() calls one of them right after it printed the panic
 *                     line and the call trace, before the other CPUs stop. The save is handed to a worker on another CPU (this one runs
 *                     with interrupts off) and waited for, 2 s at most; then the crash goes on as before. No end mark: it crashed.
 * Writes go through the block device's page cache (buffer heads), not through files: no SELinux or file checks, nothing mounted.
 * Built by mkblob.py into ovl/ksaver_blob.h. Calls to the kernel are 'b' stubs (k_*) and addresses are adrp+add stubs (a_*), both
 * filled in by lk, so the code works wherever the kernel is placed (KASLR). No global data: the state lives in the unused gap between
 * the kernel's .data and .bss (_edata..__bss_start), zeroed and filled in by lk. */
typedef unsigned long u64; typedef unsigned int u32; typedef unsigned char u8; typedef long s64;

__asm__(
"	.section .text.start, \"ax\"\n"
"	.globl ks_start\nks_start:\n"
/* hook: vmstat_shepherd(work). x0 = work */
"	.globl h_shep\nh_shep:	stp	x29, x30, [sp, #-32]!\n	mov	x29, sp\n	str	x0, [sp, #16]\n"
"	bl	ks_shep\n"
"	mov	w9, w0\n	ldr	x0, [sp, #16]\n	ldp	x29, x30, [sp], #32\n"
"	cbnz	w9, 1f\n"
"	.globl h_shep_o\nh_shep_o:	nop\n"
"	.globl h_shep_b\nh_shep_b:	nop\n"
"1:\n	.globl h_shep_a\nh_shep_a:	nop\n	ret\n"
/* hooks: kernel_restart(cmd), kernel_power_off(), kernel_halt(): the last save, then the function as usual */
#define END_HOOK(n, how) \
"	.globl h_" n "\nh_" n ":	stp	x29, x30, [sp, #-32]!\n	mov	x29, sp\n	str	x0, [sp, #16]\n" \
"	mov	w0, #" how "\n	bl	ks_end\n	ldr	x0, [sp, #16]\n	ldp	x29, x30, [sp], #32\n" \
"	.globl h_" n "_o\nh_" n "_o:	nop\n	.globl h_" n "_b\nh_" n "_b:	nop\n"
END_HOOK("rst", "1") END_HOOK("off", "2") END_HOOK("halt", "3")
/* hooks: smp_send_stop(), crash_smp_send_stop(): the save at a crash */
#define CRASH_HOOK(n) \
"	.globl h_" n "\nh_" n ":	stp	x29, x30, [sp, #-32]!\n	mov	x29, sp\n	str	x0, [sp, #16]\n" \
"	bl	ks_crash\n	ldr	x0, [sp, #16]\n	ldp	x29, x30, [sp], #32\n" \
"	.globl h_" n "_o\nh_" n "_o:	nop\n	.globl h_" n "_b\nh_" n "_b:	nop\n"
CRASH_HOOK("stop") CRASH_HOOK("cstop")
/* calls into the kernel: one 'b <function>' each, written by lk */
#define KF(n) "	.globl k_" n "\nk_" n ":	nop\n"
KF("queue_work_on") KF("vzalloc") KF("kmsg_dump_rewind") KF("kmsg_dump_get_line") KF("name_to_dev_t") KF("blkdev_get_by_dev")
KF("blkdev_put") KF("getblk") KF("mark_buffer_dirty") KF("brelse") KF("sync_blockdev") KF("msleep") KF("now_ns") KF("printk") KF("udelay") KF("qdw") KF("ms2j")
/* addresses: adrp x0 + add x0, written by lk */
#define KA(n) "	.globl a_" n "\na_" n ":	nop\n	nop\n	ret\n"
KA("state") KA("jt") KA("ubwq") KA("hpwq") KA("dwtf")
"	.text\n");

void *a_state(void); void *a_jt(void); void **a_ubwq(void); void **a_hpwq(void); void *a_dwtf(void);
int k_queue_work_on(int cpu, void *wq, void *work); void *k_vzalloc(u64 size); void k_kmsg_dump_rewind(void *d);
int k_kmsg_dump_get_line(void *d, int syslog, char *line, u64 size, u64 *len); u32 k_name_to_dev_t(const char *name);
void *k_blkdev_get_by_dev(u32 dev, u32 mode, void *holder); void k_blkdev_put(void *bdev, u32 mode);
void *k_getblk(void *bdev, u64 block, u32 size, u32 gfp); void k_mark_buffer_dirty(void *bh); void k_brelse(void *bh);
int k_sync_blockdev(void *bdev); void k_msleep(u32 ms); u64 k_now_ns(void); int k_printk(const char *fmt, ...); void k_udelay(u64 us);
int k_qdw(int cpu, void *wq, void *dwork, u64 delay); u64 k_ms2j(u32 ms);

#define BLK 4096u
#define LINE 1024u
struct kst {                    /* 512 B at most; lk zeroes it, fills the first part */
	char magic[8];          /* "MORPHKS1" */
	u32 slot_off, slot_size, boot_sz, seq, rom, t_start, flags;        /* from lk: where (bytes in expdb), start time (UTC s), flags: */
	u32 busy, phase, dev, ended, a_used, b_pos, b_wrap, saves, lost, lo, hi, crash;  /* bits 0-1 mode, 3 save at a crash, 4 every 2 s */
	u64 pad2;
	u8 *buf;                /* slot_size + LINE: the slot as on the disk, then a line */
	u64 work[17];           /* struct delayed_work: work_struct (data, entry, func, 2 reserved) 0..5, timer_list (entry, expires,
	                           function, flags, 2 reserved) 6..12, wq 13, cpu 14, 2 reserved. Its own timer, not deferrable: it fires
	                           on time even when the CPUs sleep (vmstat_shepherd's timer does not) */
	u64 cwork[6];           /* struct work_struct: the save at a crash */
	u64 dumper[8];          /* struct kmsg_dumper */
};
struct lhdr {                   /* first 4 KB of a slot; lk reads it (ovl/klog.c) */
	char magic[8];          /* "MORPHLG1" */
	u32 ver, seq, rom, t_start, slot_size, boot_sz, a_used, b_pos, b_wrap, ended, saves, last_ms, lost, mode, crash;
};
_Static_assert(sizeof(struct kst) <= 512, "state too big for the gap");

static void cpy(u8 *d, const u8 *s, u32 n) { while (n--) *d++ = *s++; }
static void put8(u8 *d, const char *s) { u32 i; for (i = 0; i < 8; i++) d[i] = (u8)s[i]; }

static void mark(struct kst *s, u32 a, u32 b) { if (a < s->lo) s->lo = a; if (b > s->hi) s->hi = b; }
static void add(struct kst *s, const u8 *p, u32 n)
{
	u32 a0 = BLK, b0 = BLK + s->boot_sz, bsz = s->slot_size - b0, k;
	if (s->a_used + n <= s->boot_sz) {
		cpy(s->buf + a0 + s->a_used, p, n); mark(s, a0 + s->a_used, a0 + s->a_used + n); s->a_used += n; return;
	}
	if (s->a_used < s->boot_sz) {           /* the start part is full from here on: pad it with spaces up to its end */
		for (k = s->a_used; k < s->boot_sz; k++) s->buf[a0 + k] = k + 1 == s->boot_sz ? '\n' : ' ';
		mark(s, a0 + s->a_used, b0); s->a_used = s->boot_sz;
	}
	if (n > bsz) { p += n - bsz; n = bsz; }
	while (n) {
		k = bsz - s->b_pos < n ? bsz - s->b_pos : n;
		cpy(s->buf + b0 + s->b_pos, p, k); mark(s, b0 + s->b_pos, b0 + s->b_pos + k);
		s->b_pos += k; p += k; n -= k;
		if (s->b_pos == bsz) { s->b_pos = 0; s->b_wrap = 1; }
	}
}

static void save(struct kst *s, u32 ended)
{
	struct lhdr *h;
	u64 len, b;
	void *bd;
	u8 *line;
	if (!s->buf) {
		s->buf = k_vzalloc((u64)s->slot_size + LINE);
		if (!s->buf) return;
		((u8 *)s->dumper)[28] = 1;              /* active: the reading functions want it */
		k_kmsg_dump_rewind(s->dumper);
		s->lo = s->slot_size;
	}
	if (!s->dev) {
		s->dev = k_name_to_dev_t("PARTLABEL=expdb");
		if (!s->dev) return;                    /* storage not up yet: next time */
		k_printk("\001" "6Morpheus: log saver on, start %u\n", s->seq);
	}
	line = s->buf + s->slot_size;
	while (k_kmsg_dump_get_line(s->dumper, 1 /* with "<6>": Tools > Logs colours and counts by it */, (char *)line, LINE, &len) && len)
		add(s, line, (u32)len);
	h = (struct lhdr *)s->buf;
	put8((u8 *)h->magic, "MORPHLG1");
	h->ver = 1; h->seq = s->seq; h->rom = s->rom; h->t_start = s->t_start; h->slot_size = s->slot_size; h->boot_sz = s->boot_sz;
	h->a_used = s->a_used; h->b_pos = s->b_pos; h->b_wrap = s->b_wrap; h->ended = ended; h->saves = ++s->saves; h->lost = s->lost; h->mode = s->flags & 3; h->crash = s->crash;
	h->last_ms = (u32)(k_now_ns() / 1000000);
	bd = k_blkdev_get_by_dev(s->dev, 3, 0);         /* FMODE_READ | FMODE_WRITE */
	if ((s64)bd >= -4095) { s->lost++; return; }
	for (b = 0; b < s->slot_size / BLK; b++) {
		u8 *bh, **data;
		if (b && (b * BLK + BLK <= s->lo || b * BLK >= s->hi)) continue;     /* only blocks that changed, and the header */
		bh = k_getblk(bd, (s->slot_off / BLK) + b, BLK, 8);
		if (!bh) { s->lost++; continue; }
		data = (u8 **)(bh + 40);                /* b_data */
		cpy(*data, s->buf + b * BLK, BLK);
		__atomic_fetch_or((u64 *)bh, 1UL, __ATOMIC_SEQ_CST);  /* BH_Uptodate */
		k_mark_buffer_dirty(bh);
		k_brelse(bh);
	}
	k_sync_blockdev(bd);
	k_blkdev_put(bd, 3);
	s->lo = s->slot_size; s->hi = 0;
}

static struct kst *st(void)
{
	struct kst *s = a_state();
	const char *m = "MORPHKS1";
	u32 i;
	for (i = 0; i < 8; i++) if (s->magic[i] != m[i]) return 0;
	return s;
}

/* vmstat_shepherd(work): 1 = it was our save work (done, the function is skipped), 0 = go on with the function */
static void initw(u64 *w)                       /* INIT_WORK: data = WORK_STRUCT_NO_POOL, empty list, function */
{
	w[0] = 0xFFFFFFFE0UL; w[1] = w[2] = (u64)&w[1]; w[3] = (u64)a_jt();
}
static void arm(struct kst *s, u64 now)         /* the next timed save: 2 s, or 10 s for the first 2 minutes, then 30 s */
{
	u64 ms = s->flags & 0x10 ? 2000 : now < 120000000000UL ? 10000 : 30000;
	if (s->phase == 1)
		k_qdw(0, *a_ubwq(), s->work, k_ms2j((u32)ms));
}

int ks_shep(void *w)
{
	struct kst *s = st();
	u64 now;
	if (!s) return 0;
	if (w == s->work) {                     /* the timed save */
		if (s->phase != 1) return 1;    /* ended or crashed meanwhile */
		if (!__atomic_exchange_n(&s->busy, 1, __ATOMIC_ACQUIRE)) {
			save(s, 0);
			__atomic_store_n(&s->busy, 0, __ATOMIC_RELEASE);
		}
		arm(s, k_now_ns());
		return 1;
	}
	if (w == s->cwork) {                    /* the save at a crash (ks_crash holds busy) */
		save(s, 0);
		__atomic_store_n(&s->busy, 0, __ATOMIC_RELEASE);
		return 1;
	}
	if (s->phase) return 0;
	now = k_now_ns();                       /* the first run of vmstat_shepherd starts the timer */
	initw(s->work); initw(s->cwork);
	s->work[6] = s->work[7] = 0;            /* timer: not pending */
	s->work[9] = (u64)a_dwtf();             /* delayed_work_timer_fn */
	s->work[10] = 0;                        /* flags: not deferrable, CPU 0 */
	s->phase = 1;
	{
		u64 first = s->flags & 0x10 ? 2000000000UL : 5000000000UL;
		k_qdw(0, *a_ubwq(), s->work, k_ms2j(now < first ? (u32)((first - now) / 1000000) : 1));
	}
	return 0;
}

/* kernel_restart / kernel_power_off / kernel_halt: the last save, with the end mark */
void ks_end(int how)
{
	struct kst *s = st();
	u32 i;
	if (!s || s->phase != 1) return;
	for (i = 0; i < 300 && __atomic_exchange_n(&s->busy, 1, __ATOMIC_ACQUIRE); i++)
		k_msleep(10);                   /* a save is running: wait for it (3 s at most) */
	s->phase = 2;
	save(s, (u32)how);
}

/* panic(), after the panic line and the call trace, before the other CPUs stop: a last save by a worker on another CPU */
void ks_crash(void)
{
	struct kst *s = st();
	u32 i;
	if (!s || s->phase != 1 || !(s->flags & 8)) return;
	s->phase = 3;                           /* nothing else from here: no timed saves, no end mark */
	k_printk("\001" "0Morpheus: last save at the crash\n");
	for (i = 0; i < 1000 && __atomic_exchange_n(&s->busy, 1, __ATOMIC_ACQUIRE); i++)
		k_udelay(1000);                 /* a timed save is running on another CPU: let it end (1 s at most) */
	if (i == 1000) return;
	s->crash = 1;
	{       /* a per-CPU queue on another CPU: this one runs with interrupts off. CPU number from MPIDR (Aff1 on these cores, else Aff0) */
		u64 m; u32 me;
		__asm__ volatile("mrs %0, mpidr_el1" : "=r"(m));
		me = (u32)(m & (1UL << 24) ? (m >> 8) & 0xff : m & 0xff);
		i = !k_queue_work_on(me ? 0 : 1, *a_hpwq(), s->cwork);
	}
	if (i) { __atomic_store_n(&s->busy, 0, __ATOMIC_RELEASE); return; }
	for (i = 0; i < 2000 && __atomic_load_n(&s->busy, __ATOMIC_ACQUIRE); i++)
		k_udelay(1000);                 /* 2 s at most, then the crash goes on: an unfinished save is lost, the earlier ones stay */
}
