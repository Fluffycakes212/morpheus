/* Morpheus storage code (loaded from the lk partition tail, see build/sd/sd.c "storage code loader"). */
#ifndef MORPHEUS_OVL_H
#define MORPHEUS_OVL_H
#include "../lk.h"
#ifdef MORPHEUS_PUB                     /* the public release of the developer source: no DEV tag, no "-dev", no research commands, repairs only after a question */
#define VER_NO MORPHEUS_REL
#define VER_C C_LABEL
#else
#define VER_NO MORPHEUS_REL "-dev"
#define VER_C C_RED
#endif

#ifdef MORPHEUS_DEV                     /* menu language (cfg.c): a format is translated before it is filled in */
const char *tr(const char *s) __attribute__((format_arg(1)));
#define snprintf(b, n, f, ...) snprintf(b, n, tr(f), ##__VA_ARGS__)
#endif

struct sha256 { u32 h[8]; u64 len; u8 buf[64]; };
void sha256_init(struct sha256 *c);
void sha256_update(struct sha256 *c, const void *data, u64 n);
void sha256_final(struct sha256 *c, u8 out[32]);

int mmc_cmd(void *host, void *cmd);     /* 0x23978: send + wait, 0 ok */
int neq(const void *a, const void *b, u32 n);
int streq(const char *a, const char *b);

#ifdef MORPHEUS_DEV                     /* exFAT too (exfat.c) */
typedef u64 clus_t;                     /* first cluster; upper half: number of clusters of an exFAT file in one piece */
typedef u64 fsize_t;
#else
typedef u32 clus_t;
typedef u32 fsize_t;
#endif
struct fat { u32 lba, spc, fat, nfat, fatsz, data, root, nclus, fsinfo; char label[12];
#ifdef MORPHEUS_DEV
	u32 ex, bmp;                    /* exFAT: 1, LBA of the bitmap */
#endif
};
int card_name(char *name);
const char *fat_open(struct fat *f, void *dev, u8 *sec);
u32 fat_free(struct fat *f, void *dev, u8 *buf, u32 bufsz);
u32 fat_count(struct fat *f, void *dev, u8 *buf, u32 bufsz);
u32 ex_count(struct fat *f, void *dev, u8 *buf, u32 bufsz);

#define NEXFO 4
struct exfo { clus_t cur, in; u32 idx; };       /* a folder in use: itself, the folder it is in, its entry there */
struct vol { void *dev; struct fat f; u8 *fs, *cb; u32 fsec, cbc, next; int dirty;
#ifdef MORPHEUS_DEV
	u8 *bs, vf;                     /* bitmap sector + 1 spare sector; volume flags before the first change */
	u32 bsec, wk, wc, nfo;          /* last place in a folder: cluster number wk = wc */
	int bdirty, wrote, rerr;
	clus_t wd;
	struct exfo fo[NEXFO];
#endif
};
struct dent { clus_t clus; fsize_t size; clus_t dc; u32 idx; u8 attr; };
struct fcur { struct vol *v; u32 c, left, after;
#ifdef MORPHEUS_DEV
	u32 off;                        /* exFAT: sectors of cluster c already given out */
#endif
};
int v_rd(struct vol *v, u32 lba, void *buf, u32 nsec);
int v_wr(struct vol *v, u32 lba, const void *buf, u32 nsec);
const char *vol_open(struct vol *v, u8 *sec);
void vol_note(struct vol *v);
struct vol *vol_now(void);
int sd_ison(void);
void vol_close(struct vol *v);
int fat_flush(struct vol *v);
u32 fat_get(struct vol *v, u32 c);
int fat_set(struct vol *v, u32 c, u32 val);
int fat_alloc(struct vol *v, u32 n, clus_t *first);
int fat_free_chain(struct vol *v, clus_t c);
u32 fat_run(struct vol *v, u32 c, u32 max, u32 *after);
int dir_find(struct vol *v, clus_t dir, const char *n83, struct dent *e);
int dir_match(struct vol *v, clus_t dir, const char *pat, struct dent *e);   /* MORPHEUS_TOUCH */
int dir_add(struct vol *v, clus_t dir, const char *n83, const char *lfn, clus_t clus, fsize_t size, u8 attr);
int dir_morpheus(struct vol *v, clus_t *dir, int make);
int dir_new(struct vol *v, clus_t parent, clus_t *dir);
int dir_mkdir(struct vol *v, clus_t parent, const char *n83, const char *lfn, clus_t *dir);
u32 dir_subdirs(struct vol *v, clus_t dir, char (*n83)[11], clus_t *clus, u32 max);
int dir_del(struct vol *v, struct dent *e);
int dir_setclus(struct vol *v, clus_t dc, u32 idx, clus_t clus);
int dir_clear(struct vol *v, clus_t dir);
struct fent { char name[48]; clus_t clus; fsize_t size; clus_t dc; u32 idx; u8 attr, kind; };     /* file manager (MORPHEUS_DEV) */
int ex_find(struct vol *v, clus_t dir, const char *name, struct dent *e);       /* exFAT: by long name */
u32 dir_list(struct vol *v, clus_t dir, struct fent *o, u32 max);
u32 clus_lba(struct vol *v, u32 c);
void fc_start(struct vol *v, struct fcur *fc, clus_t first);
u32 fc_next(struct fcur *fc, u32 max_bytes, u32 *lba);

/* backup / restore (backup.c) */
#define NPART 23
#define G_BOOT 0
#define G_SYS 1
#define G_RADIO 2
struct part { const char *name; u8 group; };
extern const struct part parts[NPART];
struct bk {                     /* one partition in a backup (BACKUP.TXT) */
	u64 size;
	u8 sha[32];
	u32 nfile;              /* pieces: MB<idx><piece>.BIN */
	u64 used;               /* bytes in the files: size, or less for super (its unused end is not saved; BACKUP.TXT "used N") */
	int present;
#ifdef MORPHEUS_MULTI
	u32 rom;                /* which ROM it came from (the same in all entries): 1 = Main */
#endif
};
struct prog {                   /* progress callback: what the screen shows */
	void (*cb)(struct prog *p);
	const char *step, *name;        /* step text, current partition */
	u64 done, total, pdone, ptotal; /* bytes: all / this partition */
	u32 t0;                         /* ms clock at start */
	char line[64];                  /* finished-partition line for the LOG */
	int logline;                    /* set when line is new */
	u8 *st;
#ifdef MORPHEUS_DEV
	const char *const *names;       /* per-ROM backup / restore: device name per parts[] entry (0 = parts[] name) */
	u32 rom;                        /* the ROM those names belong to */
	int cur;                        /* step running: back up 0 write, 1 read back; restore 0 check, 1 write, 2 read back */
	u64 sdone[3], stot;             /* bytes done per step; every step counts the real size once */
#endif
};
#define MAXSET 32                       /* backups listed (folders MORPHEUS/BACKUP01..99) */
struct bset { u32 num; clus_t dir; u32 nparts, ok; u64 bytes; int mine;      /* ok = BACKUP.TXT readable */
#ifdef MORPHEUS_MULTI
	u32 rom;
#endif
};
u64 part_size(const char *name);
const char *backup_sets(struct bset *s, u32 *n, char *msg);        /* newest first */
const char *backup_run(u32 mask, struct prog *pg, char *msg, u32 *num);   /* into a new BACKUPnn */
const char *backup_read(u32 num, struct bk *b, char *serial, char *msg);  /* num 0 = newest */
const char *restore_run(u32 num, u32 mask, struct bk *b, struct prog *pg, char *msg);
const char *backup_delete(u32 num, char *msg);
const char *phone_serial(void);
u32 cur_ms(void);
int vbat_mv(void);

void storage_probe(u8 *st);
void storage_open(u8 *st);

#ifdef MORPHEUS_EMMC
u8 *sd_host(void);                      /* sdhw.c: the card's, not the internal storage's */
u8 *sd_card(void);
#else
#define sd_host() emmc_host
#define sd_card() emmc_card
#endif
int ovl_main(const char *arg, char *msg, u8 *st);
#ifdef MORPHEUS_DEV                     /* the storage code's own stack (ovl.c ovl_main, dev.c) */
#define STK_SIZE 0x20000
struct stk { u8 *base; u32 busy, max; };
struct stk *stk_get(void);
void stk_paint(u8 *b);
void stk_say(struct stk *k);
#endif
#ifdef MORPHEUS_DEV                     /* dev.c (in rom.c) */
void dev_early(void);
void table_sd(void);
int dev_fb(const char *arg, char *msg);
void ui_main(u8 *st);
int fb_event_ext(const u64 *v);
#endif
struct tpst { u32 spi[12], n, bad;
#ifdef TOUCH_PORT
	u32 rw, rh;                     /* the firmware's report range */
#endif
	 int pinit, first; u32 edges, lows; u8 last[12];
	 u8 *fw; u32 lowt, lowbad; };    /* touch in the menu (touch.c, developer build) */
const char *tp_start(struct tpst *t);
void tp_stop(struct tpst *t);
const char *tp_again(struct tpst *t);    /* the chip only: reset, firmware from memory, start */
int tp_ok(struct tpst *t);
int tp_irq(struct tpst *t);
int tp_read(struct tpst *t, int *x, int *y);
int touch_fb(const char *arg, char *msg);  /* touch.c, MORPHEUS_TOUCH research build */
#endif
