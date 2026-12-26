/* Multi-boot: the phone's partition table (GPT) and the ROM sets in it (gpt.c). Design: docs/MULTIBOOT.md */
#ifndef MORPHEUS_GPT_H
#define MORPHEUS_GPT_H
#include "ovl.h"

#define LBA 4096u                       /* UFS block */
#define NENT 128                        /* most entries the preloader accepts */
#define ENT_BLK 4                       /* blocks of 128 entries */
#define TAB (LBA * (1 + ENT_BLK))       /* one copy in RAM: header block + entries */
#define NBASE 10                        /* partitions of one ROM */
#define B_SUPER 8
#define B_DATA 9
#define ROM_MAX 7                       /* ROM 2..7: 66 + 6 * 10 entries <= 128 */
#define GB 1000000000ull
#define STEP_BLK (10 * GB / LBA)        /* one 10 GB step */
#define ALIGN_BLK 2048u                 /* partitions start on 8 MB */

enum { R_READY, R_EMPTY, R_BAD };       /* R_EMPTY: the partitions are there, nothing is installed */
struct rom {
	u32 num, state;                 /* 1 = Main */
	int idx[NBASE];                 /* entry index, -1 = missing */
	u64 sys, data, total;           /* bytes: super, userdata, everything */
};
struct gpt {
	void *dev;
	u64 nb;                         /* blocks on the LUN */
	u8 *mem, *cur, *tmp, *zero;     /* cur / tmp: TAB each; zero: 1 MB */
	int pri_ok, bak_ok, same;       /* as found on the phone */
	u8 *ent;                        /* = cur + LBA */
	u32 n;                          /* entries in use */
	/* from gpt_scan: */
	const char *bad;                /* why the ROM names make no sense (nothing is written then) */
	char badbuf[48];
	u32 nrom, active;
	struct rom rom[ROM_MAX];
	u64 data0, pool_end;            /* Main's userdata start .. first partition after the pool */
	u64 gap, gap_len;               /* biggest empty piece in the pool */
};
struct plan { u32 main10, nrom, empty10; };     /* main / empty in 10 GB steps */
typedef void (*step_fn)(void *ctx, int step);   /* step starts (1..), for the progress screen */

const char *gpt_open(struct gpt *g);            /* read both copies, scan; nonzero = unusable */
void gpt_close(struct gpt *g);
const char *gpt_commit(struct gpt *g, step_fn fn, void *ctx, int step);
int gpt_repair(struct gpt *g);                  /* 0 nothing to do / only the backup copy, 1 main copy rewritten, -1 failed */
u64 ent_lba(const u8 *e, int last);
struct rom *rom_get(struct gpt *g, u32 num);
const char *rom_missing(struct rom *r);
const char *rom_select(struct gpt *g, u32 num, step_fn fn, void *ctx);
const char *rom_delete(struct gpt *g, u32 num, step_fn fn, void *ctx);
const char *rom_add(struct gpt *g, step_fn fn, void *ctx);
u32 rom_free_num(struct gpt *g);
u64 rom_need(struct gpt *g);                    /* blocks: smallest new ROM (system + 20 GB) */
u64 rom_sys(struct gpt *g);                     /* blocks of a new ROM without its data */
void plan_start(struct gpt *g, struct plan *p);
int plan_ok(struct gpt *g, struct plan *p);
u64 plan_main(struct gpt *g, struct plan *p);   /* blocks */
u64 plan_empty(struct plan *p);
u64 plan_rom(struct gpt *g, struct plan *p, u32 i);
const char *rom_split(struct gpt *g, struct plan *p, step_fn fn, void *ctx);
const char *gpt_save_sd(struct gpt *g, char *name, char *msg);  /* MORPHEUS/GPTnn.BIN; the card must be started */
u32 rom_active(void);                           /* number of the running ROM, 0 = unknown */
void rom_restart(void);
#ifdef MORPHEUS_REL
int rom_part(struct gpt *g, struct rom *r, int b, char *name, u64 *bytes);     /* 1 = has content, 0 = empty, -1 = missing */
const char *rom_clear(struct gpt *g, u32 num, int all);        /* all = 0: only its data */
const char *rom_usable(struct gpt *g);
#endif

void rom_early(u8 *st);                         /* before the menu: check + repair */
void rom_probe(u8 *st);
void rom_open(u8 *st);
int rom_fb(const char *arg, char *msg);         /* fastboot oem rom */
#endif
