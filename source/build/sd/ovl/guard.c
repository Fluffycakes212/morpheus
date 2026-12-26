/* Protection: a check added to the kernel IN RAM just before it starts (the boot partition is not changed). Included by dev.c.
 *   lk unpacks the kernel (0xc504), then resident hk_kern -> event 7 -> guard_boot(): finds the kernel's functions through its own
 *   symbol list (kallsyms), puts the code below into the unused end of the kernel's text and lets three functions start there:
 *     submit_bio_noacct   every read / write of a block device: a write into a protected range ends with an I/O error
 *     blkdev_write_iter   write() on /dev/block/...: "Operation not permitted" at once (else dd would look successful)
 *     blk_execute_rq      raw SCSI commands from programs (SG_IO, bsg): the writing ones end with an error
 *   The kernel maps its text read-only, so the check and its table can't be changed by a normal write. Root with a kernel module can.
 *   Only for Linux 5.10: bio, gendisk and hd_struct start the same in every 5.10 build; the places that depend on the kernel's
 *   settings (file, block_device) are looked up in blkdev_write_iter itself. Anything unexpected: nothing is changed.
 * Tests: test/test_guard.py (this code on real kernels), test/qemu_guard.py (those kernels running). */
__asm__(
"	.pushsection .text.guard, \"ax\"\n	.balign 16\n"
"gp_start:\n"
/* submit_bio_noacct(bio): x0 = bio, everything else up to x17 is free */
"gp_bio:	ldr	w1, [x0, #16]\n"                /* bi_opf: odd = writes, discards, ... */
"	tbz	w1, #0, 9f\n"
"	ldr	x2, [x0, #8]\n"                         /* bi_disk */
"	cbz	x2, 9f\n"
"	ldr	w6, [x0, #40]\n"                        /* bi_iter.bi_size, bytes; 0 = only a flush */
"	cbz	w6, 9f\n"
"	ldr	x5, [x0, #32]\n"                        /* bi_iter.bi_sector */
"	ldrb	w3, [x0, #27]\n"                        /* bi_partno */
"	cbz	w3, 2f\n"
"	mrs	x9, daif\n	msr	daifset, #2\n"          /* interrupts off = an RCU reader: the partition can't go away */
"	ldr	x4, [x2, #48]\n"                        /* part_tbl */
"	cbz	x4, 1f\n"
"	ldr	w7, [x4, #16]\n"                        /* len */
"	cmp	w3, w7\n	b.hs	1f\n"
"	add	x4, x4, x3, lsl #3\n"
"	ldr	x4, [x4, #32]\n"                        /* part[partno] */
"	cbz	x4, 1f\n"
"	ldr	x4, [x4]\n"                             /* start_sect */
"	add	x5, x5, x4\n"
"1:	msr	daif, x9\n"
"2:	add	x6, x5, x6, lsr #9\n"
"	mov	x13, x30\n	bl	gp_chk\n	mov	x30, x13\n"
"	cbnz	w7, 3f\n"
"9:\n"
"gp_bio_o:	nop\n"                                  /* the instruction the branch replaced */
"gp_bio_b:	nop\n"                                  /* back behind it */
"3:	stp	x29, x30, [sp, #-32]!\n	mov	x29, sp\n	str	x0, [sp, #16]\n"
"	bl	gp_say\n"
"	ldr	x0, [sp, #16]\n"
"	mov	w1, #10\n	strb	w1, [x0, #26]\n"        /* bi_status = BLK_STS_IOERR */
"gp_endio:	nop\n"                                  /* bl bio_endio */
"	mov	w0, #-1\n"                              /* BLK_QC_T_NONE */
"	ldp	x29, x30, [sp], #32\n"
"gp_bio_a:	nop\n"                                  /* autiasp when the function signed its return address */
"	ret\n"
/* blkdev_write_iter(iocb, from): x0, x1 live */
"gp_iter:	ldr	x6, [x1, #16]\n"                /* bytes */
"	cbz	x6, 9f\n"
"	ldr	x2, [x0]\n	ldr	x2, [x2, #256]\n	ldr	x2, [x2]\n"     /* file -> f_mapping -> host */
"	sub	x3, x2, #256\n"                         /* I_BDEV */
"	ldr	x5, [x0, #8]\n"                         /* position */
"	ldr	x2, [x3, #144]\n	cbz	x2, 9f\n"       /* bd_disk */
"	ldr	x3, [x3, #128]\n	cbz	x3, 9f\n"       /* bd_part */
"	ldr	x3, [x3]\n"
"	add	x6, x6, x5\n	add	x6, x6, #511\n"
"	add	x6, x3, x6, lsr #9\n	add	x5, x3, x5, lsr #9\n"
"	mov	x13, x30\n	bl	gp_chk\n	mov	x30, x13\n"
"	cbnz	w7, 3f\n"
"9:\n"
"gp_iter_o:	nop\n"
"gp_iter_b:	nop\n"
"3:	stp	x29, x30, [sp, #-16]!\n	mov	x29, sp\n"
"	bl	gp_say\n"
"	mov	x0, #-1\n"                              /* -EPERM */
"	ldp	x29, x30, [sp], #16\n"
"gp_iter_a:	nop\n"
"	ret\n"
/* blk_execute_rq(queue, disk, rq, at_head): x0 - x3 live. The SCSI request lies behind the block request (0x130 bytes in every kernel
 * that takes Android 12's vendor modules); it must look like one, else nothing is refused */
"gp_cmd:\n"
#ifdef MORPHEUS_EMMC
"	cbz	x1, 9f\n	ldr	w5, [x1]\n	cmp	w5, #8\n	b.ne	9f\n"  /* only real SCSI disks: an MMC request has other things behind it */
#endif
"	add	x5, x2, #0x130\n"
"	ldr	x6, [x5, #16]\n"                        /* cmd: its own 16 bytes, or longer ones elsewhere */
"	ldrh	w7, [x5, #24]\n"                       /* cmd_len */
"	cmp	x6, x5\n	b.eq	1f\n"
"	sub	w8, w7, #17\n	cmp	w8, #240\n	b.hs	9f\n"
"	asr	x8, x6, #48\n	cmn	x8, #1\n	b.ne	9f\n"     /* a kernel address */
"1:	ldrb	w6, [x6]\n"
"	adr	x8, gp_ops\n"
"2:	ldrb	w4, [x8], #1\n	cbz	w4, 9f\n"
"	cmp	w4, w6\n	b.ne	2b\n"
"	mov	x9, x5\n"
"	cbz	x1, 3f\n"                              /* no disk named (bsg): refused */
"	mov	x14, x2\n	mov	x2, x1\n	mov	x5, #0\n	mov	x6, #-1\n"
"	mov	x13, x30\n	bl	gp_chk\n	mov	x30, x13\n"
"	mov	x2, x14\n"
"	cbz	w7, 9f\n"                              /* a disk without protected places */
"3:	mov	w4, #0x70000\n	str	w4, [x9, #28]\n"       /* result = DID_ERROR */
"gp_cmd_a:	nop\n"
"	ret\n"
"9:\n"
"gp_cmd_o:	nop\n"
"gp_cmd_b:	nop\n"
/* ufs_bsg_request(job): x0 live (Standard and up). /dev/bsg/ufs-bsg* talks to the storage chip itself: queries that write (descriptor,
 * attribute, flag: boot LU choice, LU layout, permanent write protect, ...) and UIC commands other than DME_GET / DME_PEER_GET are refused,
 * reads go on. Refused like the function's own errors: reply result and return value -EPERM, the job is not completed */
"gp_ufs:	ldr	w5, [x0, #32]\n"                /* job->request_len */
"	cmp	w5, #20\n	b.lo	9f\n"
"	ldr	x5, [x0, #16]\n	cbz	x5, 9f\n"     /* job->request: u32 msgcode, 12 B header, then the query / UIC command */
"	ldr	w6, [x5]\n"
"	ldr	w7, [x5, #16]\n"
"	cmp	w6, #0x16\n	b.ne	1f\n"          /* UPIU_TRANSACTION_QUERY_REQ */
"	and	w7, w7, #0xff\n"                       /* opcode: 0 nop, 1 / 3 / 5 read desc / attr / flag */
"	cmp	w7, #5\n	b.hi	3f\n"
"	cbz	w7, 9f\n"
"	tbz	w7, #0, 3f\n"
"	b	9f\n"
"1:	cmp	w6, #0x1f\n	b.ne	9f\n"          /* UPIU_TRANSACTION_UIC_CMD */
"	cmp	w7, #1\n	b.eq	9f\n"
"	cmp	w7, #3\n	b.eq	9f\n"
"3:	stp	x29, x30, [sp, #-48]!\n	mov	x29, sp\n	stp	x0, x6, [sp, #16]\n	str	x7, [sp, #32]\n"
"	adr	x0, gp_nm\n"
"gp_rl2:	nop\n"                                  /* bl __printk_ratelimit */
"	cbz	w0, 1f\n"
"	ldp	x1, x2, [sp, #24]\n"
"	adr	x0, gp_fmt2\n"
"gp_pr2:	nop\n"                                  /* bl printk */
"1:	ldr	x0, [sp, #16]\n	ldr	x1, [x0, #24]\n"     /* job->reply: result first */
"	mov	w0, #-1\n"                              /* -EPERM */
"	cbz	x1, 2f\n	str	w0, [x1]\n"
"2:	ldp	x29, x30, [sp], #48\n"
"gp_ufs_a:	nop\n"
"	ret\n"
"9:\n"
"gp_ufs_o:	nop\n"
"gp_ufs_b:	nop\n"
/* x2 = gendisk, sectors x5 .. x6 (end not included) of the whole disk -> w7 = 1: protected. Uses x4, x8, x10..x12 */
"gp_chk:	mov	w7, #0\n"
#ifdef MORPHEUS_EMMC
"	ldr	w4, [x2]\n	cmp	w4, #179\n	b.ne	9f\n"   /* major 179 = mmcblk; preloader: mmcblk0boot0 / boot1, disks of their own */
#else
"	ldr	w4, [x2]\n	cmp	w4, #8\n	b.ne	9f\n"   /* major 8 = sd */
#endif
"	ldr	x4, [x2, #64]\n	cbz	x4, 9f\n"               /* size of the disk */
"	adr	x10, gp_tab\n"
"1:	ldr	x11, [x10], #8\n	cbz	x11, 9f\n"
"	ldp	w8, w12, [x10], #8\n"
"	cmp	x11, #1\n	b.ne	2f\n"
"	cmp	x4, #16, lsl #12\n	b.lo	3f\n"           /* 1 = every disk below 32 MB: the two preloader units */
"	b	1b\n"
"2:	cmp	x11, x4\n	b.ne	1b\n"
"	cmp	x5, x12\n	b.hs	1b\n"
"	cmp	x6, x8\n	b.ls	1b\n"
"3:	mov	w7, #1\n"
"9:	ret\n"
"gp_say:	stp	x29, x30, [sp, #-32]!\n	mov	x29, sp\n	stp	x2, x5, [sp, #16]\n"
"	adr	x0, gp_nm\n"
"gp_rl:	nop\n"                                          /* bl __printk_ratelimit */
"	cbz	w0, 1f\n"
"	ldp	x1, x2, [sp, #16]\n	add	x1, x1, #12\n"  /* disk_name */
"	adr	x0, gp_fmt\n"
"gp_pr:	nop\n"                                          /* bl printk */
"1:	ldp	x29, x30, [sp], #32\n	ret\n"
"gp_ops:	.byte 0x04, 0x0a, 0x2a, 0xaa, 0x8a, 0x2e, 0xae, 0x8e, 0x3f, 0x41, 0x42, 0x48, 0x7f, 0x89, 0x93, 0x9b, 0x9c, 0x9f, 0\n"
"gp_nm:	.asciz \"Morpheus\"\n"
"gp_fmt:	.asciz \"\\0014Morpheus: protected, write refused: %s sector %llu\\n\"\n"
"gp_fmt2:	.asciz \"\\0014Morpheus: protected, storage chip setting refused (ufs-bsg %#x %#x)\\n\"\n"
"	.balign 16\n"
"gp_tab:\n"
"	.popsection\n");
extern const u8 gp_start[], gp_tab[], gp_bio[], gp_bio_o[], gp_bio_b[], gp_bio_a[], gp_endio[], gp_iter[], gp_iter_o[], gp_iter_b[], gp_iter_a[],
	gp_cmd[], gp_cmd_o[], gp_cmd_b[], gp_cmd_a[], gp_rl[], gp_pr[], gp_ufs[], gp_ufs_o[], gp_ufs_b[], gp_ufs_a[], gp_rl2[], gp_pr2[];

struct grng { u64 cap; u32 s, e; };             /* sectors of 512 B, e = first one behind; cap = the disk's size, 1 = preloader units */
#define GR_MAX 110
struct gtab { u32 n, chip; struct grng r[GR_MAX + 1]; };     /* chip: refuse ufs-bsg chip settings (Standard and up) */

/* ---------- the kernel's symbol list ---------- */
enum { K_TEXT, K_ETEXT, K_BIO, K_ENDIO, K_ITER, K_CMD, K_UFS, K_RL, K_PR, K_N };
static u32 ru32(const u8 *p) { return *(const u32 *)p; }        /* aligned */

static int tok_is(const u8 *p)                  /* "0\0" "1\0" ... "9\0": these tokens always stand for themselves */
{
	u32 i;
	for (i = 0; i < 10; i++)
		if (p[2 * i] != '0' + i || p[2 * i + 1])
			return 0;
	return 1;
}

/* a symbol name against a wanted one. "name$" also takes the name with the hash a LTO build adds ("name$3f0a..."), "name$.cfi_jt" the
 * jump table entry of either */
static int sym_is(const char *s, const char *w)
{
	u32 i;
	for (i = 0; w[i] && w[i] != '$'; i++)
		if (s[i] != w[i])
			return 0;
	if (!w[i])
		return !s[i];
	s += i;
	w += i + 1;
	if (*s == '$')
		for (s++; (*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f'); s++)
			;
	return streq(s, w);
}

/* offsets of the wanted symbols from the start of the image; 0 = ok. want[0] = "_text", want[1] = "_etext", then functions up to
 * want[ntext - 1], then data. Bits of opt: those may be missing (offset 0) */
static const char *ksyms_n(const u8 *k, u32 len, const char *const *want, u32 nw, u32 ntext, u32 opt, u32 *at)
{
	const u8 *t, *end = k + len, *tab, *idx, *mk, *nm, *p, *off;
	u32 i, j, n, cnt, off_[32], seen[32];
	char s[96];
	for (t = k + 0x10000; t + 0x2000 < end; t++) {
		if (*(const u16 *)t != 0x30 || !tok_is(t))
			continue;
		for (tab = t, i = 0; i < '0' && tab > t - 0x800; tab--)         /* back over the 48 tokens before "0" */
			if (!tab[-2])
				i++;
		if (i != '0')
			continue;
		tab = i == '0' ? tab : t;
		for (idx = t, i = '0'; i < 256 && idx < t + 0x1000; idx++)
			if (!*idx)
				i++;
		idx = (const u8 *)(((u64)idx + 7) & ~7UL);
		for (i = 0, p = tab; i < 256; i++) {                            /* the index must agree with the table */
			if (((const u16 *)idx)[i] != p - tab)
				break;
			while (*p++)
				;
		}
		if (i == 256 && !((u64)tab & 7))
			goto found;
	}
	return "no symbol list";
found:
	/* before the tokens: offsets, base address, number of names, names, markers (where every 256th name starts), in some kernels
	 * one more table. The number is found by walking the names behind it: they must end at the markers and agree with them */
	for (nm = (const u8 *)((u64)tab & ~7UL) - 0x80000; nm > k + 0x100000; nm -= 8) {
		n = ru32(nm - 8);
		if (n < 20000 || n > 1000000 || ru32(nm - 4))
			continue;
		for (p = nm, i = 0, j = 0, cnt = 0; i < n && *p && p < tab; i++, p += *p + 1) {
			if (i == 256)
				j = (u32)(p - nm);
			if (i == 512)
				cnt = (u32)(p - nm);
		}
		mk = (const u8 *)(((u64)p + 7) & ~7UL);
		if (i == n && mk + 12 < tab && !ru32(mk) && ru32(mk + 4) == j && ru32(mk + 8) == cnt)
			goto names;
	}
	return "symbol names";
names:
	off = nm - 16 - (((u64)n * 4 + 7) & ~7UL);      /* offsets, base address, number of names */
	memset(seen, 0, sizeof(seen));
	if (nw > 32)
		return "symbol list";
	for (p = nm, i = 0; i < n; i++) {
		const u8 *q = p + 1, *e = q + *p;
		for (cnt = 0; q < e; q++) {
			const u8 *c = tab + ((const u16 *)idx)[*q];
			while (*c && cnt < sizeof(s) - 1)
				s[cnt++] = (char)*c++;
		}
		p = e;
		if (p >= mk)
			return "symbol names";
		s[cnt] = 0;
		for (j = 0; j < nw; j++)
			if (s[1] == want[j][0] && sym_is(s + 1, want[j])) {
				off_[j] = ru32(off + 4 * i);
				seen[j]++;
			}
	}
	for (j = 0; j < nw; j++) {
		if (!seen[j] && (opt >> j & 1)) {
			at[j] = 0;
			continue;
		}
		if (seen[j] != 1)
			return want[j];
		at[j] = off_[j] - off_[K_TEXT];
		if (at[j] >= len || (j < ntext && (at[j] & 3 || (j > K_ETEXT && at[j] >= at[K_ETEXT]))))
			return want[j];
	}
	return 0;
}
static const char *ksyms(const u8 *k, u32 len, u32 *at)
{
	static const char *const want[K_N] = { "_text", "_etext", "submit_bio_noacct", "bio_endio", "blkdev_write_iter", "blk_execute_rq",
		"ufs_bsg_request$", "__printk_ratelimit", "printk" };
	return ksyms_n(k, len, want, K_N, K_N, 1u << K_UFS, at);   /* no ufs_bsg_request: no ufs-bsg device either */
}

static u32 br(u32 op, u32 from, u32 to) { return op | (((u32)((int)(to - from) >> 2)) & 0x3ffffff); }
#define A_B 0x14000000u
#define A_BL 0x94000000u
#define A_PAC 0xd503233fu       /* paciasp */
#define A_AUT 0xd50323bfu       /* autiasp */
#define A_NOP 0xd503201fu

/* where a function can be entered: behind paciasp (also the landing pad of indirect calls). The replaced instruction must work
 * anywhere else too: sub sp, sp, #n | stp x, x, [sp, #-n]! | str x30, [x18], #8 | mov x, x */
static int entry_at(const u8 *k, u32 f, u32 *site, u32 *ins)
{
	u32 w = ru32(k + f), pac = w == A_PAC;
	if (pac)
		w = ru32(k + (f += 4));
	if ((w & 0xff8003ff) != 0xd10003ff && (w & 0xffc003e0) != 0xa98003e0 && w != 0xf800865e && (w & 0xffe0ffe0) != 0xaa0003e0)
		return -1;
	*site = f;
	*ins = w;
	return pac;
}

static int has_ins(const u8 *k, u32 f, u32 mask, u32 val)        /* in the first 40 instructions */
{
	u32 i;
	for (i = 0; i < 40; i++)
		if ((ru32(k + f + 4 * i) & mask) == val)
			return 1;
	return 0;
}

static int version_ok(const u8 *k, u32 len)
{
	const u8 *p, *e = k + len - 400;
	for (p = k + 0x100000; p < e; p += 4)           /* linux_banner is aligned */
		if (ru32(p) == 0x756e694c && !neq(p, "Linux version 5.10.", 19))
			return 1;
	return 0;
}

/* the kernel image k is unpacked and not running yet. 0 = the check is in, else why not (then nothing was changed) */
__attribute__((noinline)) const char *guard_patch(u8 *k, const struct gtab *t)
{
	u32 at[K_N], i, len, code = (u32)(gp_tab - gp_start), need = code + (t->n + 1) * sizeof(struct grng), base, end;
	u32 site[4], ins[4], nh;
	int pac[4];
	const char *e;
	u64 p;
	const u32 fn[4] = { K_BIO, K_ITER, K_CMD, K_UFS };
	const struct { const u8 *in, *o, *b, *a; } h[4] = { { gp_bio, gp_bio_o, gp_bio_b, gp_bio_a }, { gp_iter, gp_iter_o, gp_iter_b, gp_iter_a },
		{ gp_cmd, gp_cmd_o, gp_cmd_b, gp_cmd_a }, { gp_ufs, gp_ufs_o, gp_ufs_b, gp_ufs_a } };
	if (ru32(k + 0x38) != 0x644d5241)
		return "not an arm64 kernel";
	len = ru32(k + 16);
	if (ru32(k + 20) || len < 0x800000 || len > 0x7c80000)
		return "kernel size";
	if (!version_ok(k, len))
		return "kernel version not known";
	e = ksyms(k, len, at);
	if (e)
		return e;
	nh = t->chip && at[K_UFS] ? 4 : 3;
	for (i = 0; i < nh; i++) {
		pac[i] = entry_at(k, at[fn[i]], &site[i], &ins[i]);
		if (pac[i] < 0)
			return "a kernel function looks different";
	}
	/* blkdev_write_iter must use the places the check uses: file + 256, inode - 256, iov_iter + 16 */
	if (!has_ins(k, at[K_ITER], 0xfffffc00, 0xf9408000) || !has_ins(k, at[K_ITER], 0xdffffc00, 0xd1040000) || !has_ins(k, at[K_ITER], 0xfffffc00, 0xf9400800))
		return "kernel structures look different";
	end = at[K_ETEXT];
	for (base = end; base > 0x100000 && !ru32(k + base - 4); base -= 4)
		;
	base = (base + 127) & ~63u;
	if (base >= end || end - base < need + 64)
		return "no room in the kernel";
	/* from here on nothing can fail */
	memcpy(k + base, gp_start, code);
	memcpy(k + base + code, t->r, t->n * sizeof(struct grng));
#define PUT(sym, w) (*(u32 *)(k + base + ((sym) - gp_start)) = (w))
#define AT(sym) (base + (u32)((sym) - gp_start))
	PUT(gp_endio, br(A_BL, AT(gp_endio), at[K_ENDIO]));
	PUT(gp_rl, br(A_BL, AT(gp_rl), at[K_RL]));
	PUT(gp_pr, br(A_BL, AT(gp_pr), at[K_PR]));
	PUT(gp_rl2, br(A_BL, AT(gp_rl2), at[K_RL]));
	PUT(gp_pr2, br(A_BL, AT(gp_pr2), at[K_PR]));
	for (i = 0; i < nh; i++) {
		PUT(h[i].o, ins[i]);
		PUT(h[i].b, br(A_B, AT(h[i].b), site[i] + 4));
		PUT(h[i].a, pac[i] ? A_AUT : A_NOP);
		*(u32 *)(k + site[i]) = br(A_B, site[i], AT(h[i].in));
		__asm__ volatile("dc civac, %0" ::"r"(k + site[i]) : "memory");
	}
	for (p = (u64)(k + base); p < (u64)(k + base + need); p += 64)
		__asm__ volatile("dc civac, %0" ::"r"(p) : "memory");
	__asm__ volatile("dsb sy" ::: "memory");
	return 0;
}

/* ---------- the level ----------
 * Kept behind the Morpheus image in both lk partitions (+0x3ff000): flashing a new image over it leaves it alone, and misc could be
 * changed by any root program. No record = No protection (default since 2026-12-18). */
#define LVL_OFF 0x3ff000u
enum { LV_NONE, LV_MIN, LV_STD, LV_STRONG };
struct lrec { char magic[8]; u32 level, crc; };
struct gram { int loaded, level, once, crash, asked, less, counted, row; };  /* this start only; once: no protection, less: one step down (recovery);
                                                   row: crashes in a row with protection on (misc record, crash_count) */
static struct gram *GR(void) { return CR() ? (struct gram *)(OVL_RAM + 0x2800) : 0; }
_Static_assert(sizeof(struct cfgram) <= 0x800, "settings and protection share a page");
static const char *const lv_name[] = { "No protection", "Minimal", "Standard", "Strong" };

static int lvl_io(char slot, struct lrec *r, int write)         /* 0 = ok */
{
	char nm[] = "lk_a";
	u8 *b = malloc(LBA);
	void *d;
	int e = -1;
	nm[3] = slot;
	d = b ? bio_open_by_label(nm) : 0;
	if (d && *(u64 *)((u8 *)d + 0x20) >= LVL_OFF + LBA) {
		if (write) {
			memset(b, 0, LBA);
			memcpy(b, r, sizeof(*r));
			e = bio_write(d, b, LVL_OFF, LBA) == LBA ? 0 : -1;
			memset(b, 0, LBA);
		} else
			e = 0;
		if (!e && bio_read(d, b, LVL_OFF, LBA) != LBA)
			e = -1;
		if (!e && write)
			e = neq(b, r, sizeof(*r)) ? -1 : 0;
		if (!write)
			memcpy(r, b, sizeof(*r));
	}
	if (d)
		bio_close(d);
	if (b)
		free(b);
	return e;
}

static int lvl_good(struct lrec *r) { return !neq(r->magic, "MORPHGRD", 8) && r->level <= LV_STRONG && crc32(r, 12) == r->crc; }

static int lvl_get(void)
{
	struct gram *g = GR();
	struct lrec r;
	char me = slot_suffix()[1];
	int l = LV_NONE;
	if (g && g->loaded)
		return g->level;
	if ((!lvl_io(me, &r, 0) && lvl_good(&r)) || (!lvl_io(me == 'b' ? 'a' : 'b', &r, 0) && lvl_good(&r)))
		l = (int)r.level;
	if (g) {
		g->level = l;
		g->loaded = 1;
	}
	return l;
}

static int lvl_set(int l)                       /* 0 = saved in both lk partitions */
{
	struct lrec r;
	int e;
	memcpy(r.magic, "MORPHGRD", 8);
	r.level = (u32)l;
	r.crc = crc32(&r, 12);
	e = lvl_io('a', &r, 1);
	e |= lvl_io('b', &r, 1);
	if (GR()) {
		GR()->level = l;
		GR()->loaded = 1;
	}
	return e;
}

static int lvl_now(void)                        /* what this start gets */
{
	struct gram *g = GR();
	int l = lvl_get();
	if (g && g->once)                               /* a crash no longer turns it off (design/guard2_preview.py) */
		return LV_NONE;
	return g && g->less && l > LV_MIN ? l - 1 : l;
}

/* ---------- what a level blocks ---------- */
static const char *const grd_std[] = { "lk", "tee", "gz", "scp", "sspm", "mcupm", "spmfw", "pi_img", "dpm", "md1img", "seccfg", "otp", "efuse", "sec1", 0 };
static const char *const grd_strong[] = { "boot", "init_boot", "vendor_boot", "dtbo", "vbmeta", "vbmeta_system", "vbmeta_vendor", "super", "logo",
	"connsys_bt", "connsys_wifi", "connsys_gnss", 0 };

static int grd_name(const char *n, int level)
{
	const char *const *l;
	char b[40];
	u32 k;
	if ((n[0] == 'r' || n[0] == 'm') && n[1] >= '0' && n[1] <= '9' && n[2] == '_')     /* the parked parts of a ROM (gpt.c mkname) */
		n += 3;
	for (k = 0; n[k] && k < sizeof(b) - 1; k++)
		b[k] = n[k];
	b[k] = 0;
	if (k > 2 && b[k - 2] == '_' && (b[k - 1] == 'a' || b[k - 1] == 'b'))
		b[k - 2] = 0;
	for (l = grd_std; *l; l++)
		if (streq(b, *l))
			return 1;
	for (l = grd_strong; level == LV_STRONG && *l; l++)
		if (streq(b, *l))
			return 1;
	return 0;
}

static int rng_add(struct gtab *t, u64 cap, u64 lba, u64 n)     /* 4 KB blocks; after the last one = the same range */
{
	struct grng *r = &t->r[t->n];
	if (t->n && r[-1].cap == cap && r[-1].e == lba * (LBA / 512)) {
		r[-1].e += (u32)n * (LBA / 512);
		return 0;
	}
	if (t->n >= GR_MAX)
		return -1;
	r->cap = cap;
	r->s = (u32)lba * (LBA / 512);
	r->e = (u32)(lba + n) * (LBA / 512);
	t->n++;
	return 0;
}

/* an Android update that is still being put in place must be able to write super (misc + 32 KB: virtual A/B message) */
static int ota_open(void)
{
	u8 m[8];
	return !misc_io(0x8000, m, 8, 0) && ru32(m) >> 8 == 0x740ab0 && m[4] == 0x56 && (m[5] == 2 || m[5] == 3);
}

static const char *grd_table(struct gtab *t, int level)         /* 0 = ok; the preloader is always in it */
{
	struct gpt *g;
	const char *e = 0;
	char nm[40];
	u64 last = 0, cap, lo = ~0UL, hi = 0, a;
	u32 i, best;
	memset(t, 0, sizeof(*t));
	if (level == LV_NONE)
		return 0;
	t->r[t->n++].cap = 1;
	if (level < LV_STD)
		return 0;
	g = malloc(sizeof(*g));
	if (!g)
		return "out of memory";
	gpt_open(g);                                    /* the ROM names may make no sense: only the table itself matters here */
	if (!g->mem || (!g->pri_ok && !g->bak_ok) || !g->n || g->nb * (LBA / 512) > 0xffffffffu)
		e = "partition table not readable";
	if (!e) {
		cap = g->nb * (LBA / 512);
		for (i = 0; i < g->n; i++) {
			a = ent_lba(g->ent + 128 * i, 0);
			if (a && a < lo)
				lo = a;
			if (a && ent_lba(g->ent + 128 * i, 1) > hi)
				hi = ent_lba(g->ent + 128 * i, 1);
		}
		if (lo > hi || hi >= g->nb || rng_add(t, cap, 0, lo))
			e = "partition table not readable";
		for (; !e; last = a) {                  /* by position: neighbours become one range */
			for (best = ~0u, a = ~0UL, i = 0; i < g->n; i++)
				if (ent_lba(g->ent + 128 * i, 0) > last && ent_lba(g->ent + 128 * i, 0) < a) {
					a = ent_lba(g->ent + 128 * i, 0);
					best = i;
				}
			if (best == ~0u)
				break;
			for (i = 0; i < 36; i++)
				nm[i] = (char)g->ent[128 * best + 56 + 2 * i];
			nm[36] = 0;
			if (grd_name(nm, level) && rng_add(t, cap, a, ent_lba(g->ent + 128 * best, 1) - a + 1))
				e = "too many places";
		}
		if (!e && hi + 1 < g->nb && rng_add(t, cap, hi + 1, g->nb - hi - 1))
			e = "too many places";
	}
	gpt_close(g);
	free(g);
	return e;
}

/* ---------- the last start's problems: Protection or the kernel log (klog.c boot_notice) could not go into the kernel ---------- */
#define MISC_KRES (MISC_REC + 0x60)
struct kres { char magic[8]; u32 rom, bits; char ver[48]; u32 crc; };    /* "MORPHKRS"; bits: */
enum { KR_LOG = 1, KR_PRO = 2, KR_NOCRASH = 4 };                    /* kernel log not saved, not protected, no crash save */
static int kr_get(struct kres *r)
{
	if (misc_io(MISC_KRES, r, sizeof(*r), 0) || neq(r->magic, "MORPHKRS", 8) || crc32(r, sizeof(*r) - 4) != r->crc) {
		memset(r, 0, sizeof(*r));
		return 0;
	}
	return 1;
}
static void kr_put(u32 rom, u32 bits, const char *ver)          /* written only when it changes */
{
	struct kres o, r;
	kr_get(&o);
	memset(&r, 0, sizeof(r));
	memcpy(r.magic, "MORPHKRS", 8);
	r.rom = rom;
	r.bits = bits;
	if (bits & (KR_LOG | KR_PRO))
		snprintf(r.ver, sizeof(r.ver), "%s", ver);
	r.crc = crc32(&r, sizeof(r) - 4);
	if (!bits && !o.bits)
		return;
	if (neq(&o, &r, sizeof(r)))
		misc_io(MISC_KRES, &r, sizeof(r), 1);
}
/* ---------- screens ---------- */
static void pro_item(void *ctx, int i, int on)
{
	static const char *const help[] = { "Everything can be changed (default)", "Blocks the preloader", "+ Morpheus, firmware, partition table", "+ kernel, recovery, system" };
	int y, c = on ? C_WHITE : C_ITEM, bx = ctx ? 120 : 0;     /* ctx: the amber box is on top (design/guard3_preview.py g3_page) */
	if (!i) {
		vrow(332, "< Back", 0, 0, on);
		return;
	}
	if (i <= 4) {
		int sel = lvl_get() == i - 1;
		y = (bx ? 652 : 532) + (i - 1) * RP;
		zrow(y, RP - 14, on, C_BLUE, 0);
		m_text(XL + 20, y + 14, lv_name[i - 1], 3, c, 0);
		m_text(XL + 20, y + 74, help[i - 1], 2, on ? C_WHITE : C_LABEL, 0);
		m_box(XR - 60, y + 43, 40, 40, on ? C_WHITE : C_FRAME);
		if (sel)
			m_fill(XR - 50, y + 53, 20, 20, on ? C_WHITE : C_BATT);
		return;
	}
	y = (bx ? 1246 : 532 + 4 * RP + 34) + (i - 5) * RP;
	if (i == 5)
		vrow(y, "What is blocked", "The full list for each level", ">", on);
	else
		vrow(y, "Allow changes once", "Off for the next start only", GR() && GR()->once ? "ON" : "OFF", on);
}

static void pro_table(void)
{
	static const struct { const char *n, *sub; u8 v; } r[] = {
		{ "Preloader", "a and b", 7 }, { "Partition table", "sizes of all ROMs", 6 }, { "Morpheus", "lk_a, lk_b", 6 },
		{ "Phone firmware", "tee, gz, scp, sspm", 6 }, { "Modem", "md1img_a, _b", 6 }, { "Lock state", "seccfg, otp, efuse", 6 },
		{ "Chip settings", "storage chip commands", 6 },
		{ "Kernel", "boot, init_boot, dtbo", 4 }, { "Recovery", "vendor_boot", 4 }, { "Verification", "vbmeta", 4 }, { "System", "super", 4 },
		{ "Wi-Fi firmware", "connsys, logo", 4 }, { "Apps and data", "userdata, metadata", 0 }, { "Phone IDs", "nvram, nvdata, persist", 0 } };
	static const char *const h[] = { "Min", "Std", "Strong" };
	int x, y = 462, i, j;
	ui_top("PROTECTION  >  WHAT IS BLOCKED");
	ui_foot(FOOT_SEL);
	vrow(328, "< Back", 0, 0, 1);
	for (j = 0; j < 3; j++)
		m_text(620 + 160 * j - tw(h[j]) / 2, y, h[j], 2, C_SUB, 0);
	y += 50;
	rule(y);
	y += 26;
	for (i = 0; i < (int)(sizeof(r) / sizeof(r[0])); i++, y += 92) {
		m_text(XL, y, r[i].n, 2, C_ITEM, 0);
		m_text(XL, y + 36, r[i].sub, 2, C_LABEL, 0);
		for (j = 0; j < 3; j++) {
			x = 620 + 160 * j;
			if (r[i].v >> j & 1) {
				m_fill(x - 56, y + 12, 112, 40, C_BLUE);
				m_text(x - tw("block") / 2, y + 16, "block", 2, C_WHITE, 0);
			} else
				m_text(x - 8, y + 16, "-", 2, C_LABEL, 0);
		}
	}
	rule(y + 4);
	m_text(XL, y + 38, "Android must write the last two to work.", 2, C_LABEL, 0);
	m_flush();
	while (get_key() != 2)
		;
}

static void pro_menu(void)
{
	int sel = 1 + lvl_get(), i, y, box;
	struct kres kr;
	char t[80], rn[RN(0)];
	kr_get(&kr);
	box = (kr.bits & KR_PRO) != 0;
	while (1) {
		ui_top("TOOLS  >  PROTECTION");
		ui_foot(FOOT_SEL);
		if (box) {                              /* positions: design/guard3_preview.py (g3_page.png) */
			rom_name(rn, kr.rom);
			m_box(60, 466, W - 120, 104, C_WARN);
			snprintf(t, sizeof(t), "Last start of %s: NOT protected", rn);
			(m_text)(XL + 20, 480, t, 2, C_WARN, 0);
			kr.ver[34] = 0;                 /* the line must fit */
			snprintf(t, sizeof(t), "Kernel not known: %s", kr.ver);
			(m_text)(XL + 20, 524, t, 2, C_ITEM, 0);
		}
		m_text(XL, box ? 592 : 476, GR() && GR()->crash && lvl_get() ? "The last start crashed: protection stays on." :
		       "Android, root and recovery can't write there.", 2, GR() && GR()->crash && lvl_get() ? C_WARN : C_ITEM, 0);
		rule(box ? 1216 : 532 + 4 * RP + 4);
		y = box ? 1530 : 532 + 6 * RP + 38;
		rule(y);
		if (box) {
			m_text(XL, y + 30, "The level stays: it works again with a kernel", 2, C_LABEL, 0);
			m_text(XL, y + 76, "Morpheus knows.", 2, C_LABEL, 0);
		} else {
			m_text(XL, y + 30, "The kernel refuses the write.", 2, C_ITEM, 0);
			m_text(XL, y + 76, "Morpheus and its fastboot can still flash:", 2, C_LABEL, 0);
			m_text(XL, y + 122, "protection starts when Android or recovery starts.", 2, C_LABEL, 0);
		}
		y = FOOT_RULE_Y - 6 * 46 - 34;          /* the warning: at the very bottom, the user's text */
		rule(y);
		m_text(XL, y + 30, "It should be a strong guard against accidents, bad", 2, C_ITEM, 0);
		m_text(XL, y + 76, "zips and most malware, but not against someone", 2, C_ITEM, 0);
		m_text(XL, y + 122, "holding your phone with a PC.", 2, C_ITEM, 0);
		m_text(XL, y + 168, "Do not change the protection set by the Maintainer", 2, C_WARN, 0);
		m_text(XL, y + 214, "if you do not know what you are doing.", 2, C_WARN, 0);
		items(box ? (void *)&box : 0, pro_item, 7, sel);
		i = item_wait(box ? (void *)&box : 0, pro_item, 7, &sel);
		if (!i)
			return;
		if (i == 5)
			pro_table();
		else if (i == 6) {
			if (GR())
				GR()->once = !GR()->once;
		} else if (i - 1 != lvl_get() && lvl_set(i - 1))
			ui_msg("Protection not saved", "Could not write it to the lk partitions.", "It is used until the next restart.", 1);
	}
}

/* before recovery when the level would stop a flash. tmr: Android asked for recovery, the menu was not shown: nobody may be there,
 * so it starts protected after 10 s. -1 = back, 0 = protected, 1 = one step less for this start */
static int rec_ask(int tmr)
{
	int strong = lvl_get() == LV_STRONG, sel = 0, y, k, i, n = tmr ? 2 : 3, r = -1;
	u32 t0 = cur_ms(), step = ~0u, left;
	char t[64];
	struct vent e[3] = { { "Start protected", "For backups, wiping data, files", 0 },
		{ "Allow changes this time", strong ? "For flashing. Firmware stays blocked" : "For flashing. Only the preloader is blocked", 0 }, { "< Back", 0, 0 } };
	ui_top("MENU  >  RECOVERY");
	ui_foot(FOOT_SEL);
	m_text(XL, 336, strong ? "Protection is on: Strong" : "Protection is on: Standard", 3, C_ITEM, 0);
	m_text(XL, 416, strong ? "Recovery can't change the kernel, recovery or" : "Recovery can't change Morpheus, the firmware or", 2, C_ITEM, 0);
	m_text(XL, 462, strong ? "system. A ROM zip would fail." : "the partition table. Some zips would fail.", 2, C_ITEM, 0);
	rule(528);
	y = 562 + n * RP;
	rule(y);
	m_text(XL, y + 34, "Protection is back at the next start.", 2, C_BATT, 0);
	if (!tmr)
		m_text(XL, y + 80, "No timer here: nothing happens until you choose.", 2, C_LABEL, 0);
	for (i = 0; i < n; i++)
		vrow(562 + i * RP, e[i].name, e[i].help, 0, i == sel);
	m_flush();
	for (;;) {
		wdt_kick();
		k = key_poll();
		if (tmr && (k >= 0 || (TU() && TU()->down))) {
			tmr = 0;
			m_fill(60, y + 76, W - 120, 48, C_BG);
			m_flush();
		}
		if (k == 2) {
			r = sel == 2 ? -1 : sel;
			break;
		}
		if (k == 0 || k == 1) {
			vrow(562 + sel * RP, e[sel].name, e[sel].help, 0, 0);
			sel = (sel + (k ? 1 : n - 1)) % n;
			vrow(562 + sel * RP, e[sel].name, e[sel].help, 0, 1);
			m_flush();
			continue;
		}
		if (tmr) {
			left = cur_ms() - t0;
			if (left >= TMR_MS)
				return 0;
			left = (TMR_MS - left + 999) / 1000;
			if (left != step) {
				step = left;
				snprintf(t, sizeof(t), "Starts protected in %us", left);
				m_fill(60, y + 76, W - 120, 48, C_BG);
				m_text(XL, y + 80, t, 2, C_LABEL, 0);
				m_flush();
			}
		}
		key_wait();
	}
	return r;
}

/* crashes in a row with protection on: misc record "MORPHCRC" (written only when the count changes). Kept in misc, not in lk: lk
 * would be written at every crash. A faked count can only bring up the question below, never turn protection off */
#define MISC_CRC (MISC_REC + 0xb0)
struct crec { char magic[8]; u32 n, crc; };
static int crash_count(int crash)               /* once per start, from the menu: the count now */
{
	struct gram *g = GR();
	struct crec c;
	u32 n = 0, old;
	if (!g)
		return 0;
	if (g->counted)
		return g->row;
	g->counted = 1;
	if (!misc_io(MISC_CRC, &c, sizeof(c), 0) && !neq(c.magic, "MORPHCRC", 8) && crc32(&c, 12) == c.crc)
		n = c.n;
	old = n;
	n = crash && lvl_get() != LV_NONE ? n + 1 : 0;
	if (n != old) {
		memcpy(c.magic, "MORPHCRC", 8);
		c.n = n;
		c.crc = crc32(&c, 12);
		misc_io(MISC_CRC, &c, sizeof(c), 1);
	}
	return g->row = (int)n;
}

/* Normal boot after 2 crashes in a row with protection on (design/guard2_preview.py g2_twice). No timer. -1 back, 0 protected, 1 once without */
static int crash_ask(void)
{
	int sel = 0, k, n = 3;
	char t[64];
	struct vent e[3] = { { "Start protected", 0, 0 }, { "Start without protection once", "Back on at the next start", 0 }, { "< Back", 0, 0 } };
	snprintf(t, sizeof(t), "%s, as set", lv_name[lvl_get()]);
	e[0].help = t;
	ui_top("MENU  >  NORMAL BOOT");
	ui_foot(FOOT_SEL);
	m_text(XL, 336, "2 crashes in a row", 3, C_WARN, 0);
	m_text(XL, 416, "The last two starts crashed with protection on.", 2, C_ITEM, 0);
	m_text(XL, 462, "Protection may be the reason, or something else.", 2, C_ITEM, 0);
	rule(528);
	for (k = 0; k < n; k++)
		vrow(562 + k * RP, e[k].name, e[k].help, 0, k == sel);
	rule(562 + n * RP + 4);
	m_text(XL, 562 + n * RP + 34, "An app can make the phone crash,", 2, C_LABEL, 0);
	m_text(XL, 562 + n * RP + 80, "but it can't choose here.", 2, C_LABEL, 0);
	m_text(XL, 562 + n * RP + 126, "No timer here: nothing happens until you choose.", 2, C_LABEL, 0);
	m_flush();
	for (;;) {
		wdt_kick();
		k = key_poll();
		if (k == 2)
			return sel == 2 ? -1 : sel;
		if (k == 0 || k == 1) {
			vrow(562 + sel * RP, e[sel].name, e[sel].help, 0, 0);
			sel = (sel + (k ? 1 : n - 1)) % n;
			vrow(562 + sel * RP, e[sel].name, e[sel].help, 0, 1);
			m_flush();
			continue;
		}
		key_wait();
	}
}

void m_grestore(void);
void m_info(void);

/* ---------- the kernel is unpacked (resident hk_kern, event 7) ---------- */
static u8 *scr_on(u64 *keep)                    /* a drawing state of its own: the menu's is gone */
{
	u8 *st = malloc(0x400);
	if (!st)
		return 0;
	memset(st, 0, 0x400);
	__asm__ volatile("mov %0, x28" : "=r"(*keep));
	__asm__ volatile("mov x28, %0" ::"r"(st));
	if (m_gsetup()) {
		m_info();                               /* slot, battery */
		return st;
	}
	__asm__ volatile("mov x28, %0" ::"r"(*keep));
	free(st);
	return 0;
}
static void scr_off(u8 *st, u64 keep)
{
	m_grestore();
	__asm__ volatile("mov x28, %0" ::"r"(keep));
	free(st);
}

/* what this start got, for Android and apps: androidboot.morpheus.protect=<level 0-3>,<on|off|once|crash|error text> (ro.boot.morpheus.protect) */
static void grd_say(int l, const char *how)
{
	char t[96];
	u32 n = (u32)snprintf(t, sizeof(t), "androidboot.morpheus.protect=%d,%s", l, how), i;
	for (i = 0; i < n && t[i]; i++)
		if (t[i] == ' ' || t[i] == ':' || t[i] == 0x22)       /* 0x22: a double quote */
			t[i] = '_';
	if (!kcmd_buf[0] || kcmd_buf[1] < kcmd_buf[0] || kcmd_buf[1] + n + 258 > kcmd_buf[2])
		return;                                 /* lk's function panics when full */
	kcmd_add(t);
}

static int guard_boot(u8 *k, const char **pe, const char **pe2)   /* *pe: kernel not protected, *pe2: only the preloader */
{
	struct gram *g;
	struct gtab *t;
	const char *e, *e2 = 0;
	u64 keep;
	u8 *st;
	u32 t0 = cur_ms();
	int l;
	*pe = *pe2 = 0;
	lang_on(1);                                     /* RAM page: settings, language, this start's choices */
	g = GR();
	l = lvl_now();
	if (g && !g->asked && boot_mode() == 2 && l >= LV_STD && (st = scr_on(&keep))) {
		g->asked = 1;
		rom_probe(ST());
		touch_begin();
		g->less = rec_ask(1) == 1;
		touch_end();
		scr_off(st, keep);
		l = lvl_now();
	}
	if (l == LV_STRONG && ota_open()) {
		lk_printf("[Morpheus] protection: an Android update is not finished, Standard this time\n");
		l = LV_STD;
	}
	if (l == LV_NONE) {
		lk_printf("[Morpheus] protection: off (level %d, once %d, crash %d)\n", lvl_get(), g ? g->once : 0, g ? g->crash : 0);
		grd_say(lvl_get(), g && g->once ? "once" : "off");
		return 1;
	}
	t = malloc(sizeof(*t));
	if (!t) {
		grd_say(l, "no_memory");
		return 1;
	}
	e2 = grd_table(t, l);                           /* a problem there: still the preloader */
	t->chip = l >= LV_STD;
	e = guard_patch(k, t);
	lk_printf("[Morpheus] protection: %s, %u places, %s%s%s, %u ms\n", lv_name[l], t->n, e ? "NOT ACTIVE: " : "on", e ? e : "", e2 ? e2 : "", cur_ms() - t0);
	grd_say(l, e ? e : e2 ? "preloader_only" : "on");
	free(t);
	*pe = e;                                        /* said on the screen by boot_notice() (klog.c), Android starts anyway */
	*pe2 = e ? 0 : e2;
	return 1;
}

/* fastboot oem morpheus protect [none|minimal|standard|strong|once|list] */
static int pro_fb(const char *a, char *msg)
{
	static const char *const w[] = { "none", "minimal", "standard", "strong" };
	struct gtab *t;
	const char *e;
	int i;
	for (i = 0; i < 4; i++)
		if (streq(a, w[i])) {
			if (lvl_set(i)) {
				snprintf(msg, 96, "could not be saved");
				return 1;
			}
			a = "";
		}
	if (streq(a, "once")) {
		if (GR())
			GR()->once = 1;
		a = "";
	}
	if (streq(a, "list")) {
		t = malloc(sizeof(*t));
		if (!t)
			return 1;
		e = grd_table(t, lvl_get());
		for (i = 0; i < (int)t->n; i++) {
			if (t->r[i].cap == 1)
				snprintf(msg, 96, "preloader a, b");
			else
				snprintf(msg, 96, "block %u + %u", t->r[i].s / (LBA / 512), (t->r[i].e - t->r[i].s) / (LBA / 512));
			fastboot_info(msg);
		}
		free(t);
		snprintf(msg, 96, "%s", e ? e : "");
		return !!e;
	}
	if (*a) {
		snprintf(msg, 96, "protect none|minimal|standard|strong|once|list");
		return 1;
	}
	snprintf(msg, 96, "protection: %s%s", w[lvl_get()], GR() && GR()->once ? " (off for this start)" : "");
	fastboot_info(msg);
	return 0;
}
