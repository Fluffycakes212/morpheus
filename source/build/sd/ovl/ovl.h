/* Morpheus storage code (loaded from the lk partition tail, see build/sd/sd.c "storage code loader"). */
#ifndef MORPHEUS_OVL_H
#define MORPHEUS_OVL_H
#include "../lk.h"

struct sha256 { u32 h[8]; u64 len; u8 buf[64]; };
void sha256_init(struct sha256 *c);
void sha256_update(struct sha256 *c, const void *data, u64 n);
void sha256_final(struct sha256 *c, u8 out[32]);

int mmc_cmd(void *host, void *cmd);     /* 0x23978: send + wait, 0 ok */
int neq(const void *a, const void *b, u32 n);
int streq(const char *a, const char *b);

struct fat { u32 lba, spc, fat, nfat, fatsz, data, root, nclus, fsinfo; char label[12]; };
int card_name(char *name);
const char *fat_open(struct fat *f, void *dev, u8 *sec);
u32 fat_free(struct fat *f, void *dev, u8 *buf, u32 bufsz);
u32 fat_count(struct fat *f, void *dev, u8 *buf, u32 bufsz);

struct vol { void *dev; struct fat f; u8 *fs, *cb; u32 fsec, cbc, next; int dirty; };
struct dent { u32 clus, size, dc, idx; u8 attr; };
struct fcur { struct vol *v; u32 c, left, after; };
int v_rd(struct vol *v, u32 lba, void *buf, u32 nsec);
int v_wr(struct vol *v, u32 lba, const void *buf, u32 nsec);
const char *vol_open(struct vol *v, u8 *sec);
void vol_close(struct vol *v);
int fat_flush(struct vol *v);
u32 fat_get(struct vol *v, u32 c);
int fat_set(struct vol *v, u32 c, u32 val);
int fat_alloc(struct vol *v, u32 n, u32 *first);
int fat_free_chain(struct vol *v, u32 c);
u32 fat_run(struct vol *v, u32 c, u32 max, u32 *after);
int dir_find(struct vol *v, u32 dir, const char *n83, struct dent *e);
int dir_add(struct vol *v, u32 dir, const char *n83, const char *lfn, u32 clus, u32 size, u8 attr);
int dir_morpheus(struct vol *v, u32 *dir, int make);
int dir_new(struct vol *v, u32 parent, u32 *dir);
int dir_mkdir(struct vol *v, u32 parent, const char *n83, const char *lfn, u32 *dir);
u32 dir_subdirs(struct vol *v, u32 dir, char (*n83)[11], u32 *clus, u32 max);
int dir_del(struct vol *v, struct dent *e);
int dir_setclus(struct vol *v, u32 dc, u32 idx, u32 clus);
int dir_clear(struct vol *v, u32 dir);
void fc_start(struct vol *v, struct fcur *fc, u32 first);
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
};
#define MAXSET 32                       /* backups listed (folders MORPHEUS/BACKUP01..99) */
struct bset { u32 num, dir, nparts, ok; u64 bytes; int mine;      /* ok = BACKUP.TXT readable */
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

int ovl_main(const char *arg, char *msg, u8 *st);
#endif
