/* Multi-boot: the phone's partition table (GPT) and the ROM sets in it (gpt.c). Design: docs/MULTIBOOT.md */
#ifndef MORPHEUS_GPT_H
#define MORPHEUS_GPT_H
#include "ovl.h"

#ifndef LBA                             /* device file STORAGE_BLOCK: 512 on eMMC */
#define LBA 4096u                       /* UFS block */
#endif
#define SUPER1 (4096 / LBA)             /* super: its first data is 4 KB in */
#define NENT 128                        /* most entries the preloader accepts */
#define ENT_BLK (NENT * 128 / LBA)      /* blocks of 128 entries: 4 on UFS, 32 on eMMC */
#define TAB (LBA * (1 + ENT_BLK))       /* one copy in RAM: header block + entries */
#define NBASE 10                        /* partitions of one ROM */
#define B_SUPER 8
#define B_DATA 9
#define ROM_MAX 7                       /* ROM 2..7: 66 + 6 * 10 entries <= 128 */
#define GB 1000000000ull
#define STEP_BLK (10 * GB / LBA)        /* one 10 GB step */
#define ALIGN_BLK ((8u << 20) / LBA)    /* partitions start on 8 MB */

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
#ifdef MORPHEUS_DEV
	int rec, recok;                 /* self-healing (heal_look) */
	u32 moved;
#endif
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
#ifdef MORPHEUS_DEV
const char *rom_wipe(struct gpt *g, u32 num, step_fn fn, void *ctx);
const char *rom_merge(struct gpt *g, step_fn fn, void *ctx);
const char *rom_shrink(struct gpt *g, u64 len, step_fn fn, void *ctx);
u64 shrink_main(struct gpt *g, u64 len);
int gpt_info(char *msg);                        /* fastboot oem morpheus gpt (read only) */
void heal_look(struct gpt *g);                  /* self-healing: the table against the last good one */
int heal_keep(struct gpt *g);
u32 heal_old(struct gpt *g, u8 *b, int undo);
int heal_marks(struct gpt *g, const u8 *e, u32 n);
const char *heal_back(struct gpt *g, int undo);
#define HEAL_BUF (2 * (2 + ENT_BLK) * LBA)
int heal_start(struct gpt *g, char *msg, int ok);
struct tcopy { u8 *t; u32 n, when; };           /* MORPHEUS/TABLE.BIN: header block + entries, FAT date << 16 | time */
const char *table_load(struct gpt *g, struct tcopy *c);         /* the card must be started; 0 = good and for this phone */
const char *table_put(struct gpt *g, struct tcopy *c);          /* 0 = written: restart */
int gpt_fix_end(struct gpt *g, int write, char *msg);   /* oem rom repair: 1 fixable / fixed, 0 nothing, -1 refused */
#endif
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
#ifdef MORPHEUS_DEV
int rom_open(u8 *st);                           /* Boot from; a boot choice (0x100 | lk boot mode), 0 = back */
const char *gpt_save_switch(struct gpt *g, char *name, char *msg);  /* MORPHEUS/SWITCH.BIN: the table before the last switch */
const char *gpt_save_table(struct gpt *g, char *name, char *msg);   /* MORPHEUS/TABLE.BIN: the table as it is now */
#else
void rom_open(u8 *st);
#endif
int rom_fb(const char *arg, char *msg);         /* fastboot oem rom */
#endif
