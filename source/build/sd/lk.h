/* lk functions and objects used by the Morpheus C code */
#ifndef MORPHEUS_LK_H
#define MORPHEUS_LK_H
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned long size_t;

/* libc-ish */
void *memset(void *d, int c, size_t n);                 /* 0x6052c */
void *memcpy(void *d, const void *s, size_t n);         /* 0x60330 */
int snprintf(char *buf, size_t n, const char *fmt, ...);/* 0x5ed00 */
int lk_printf(const char *fmt, ...);                    /* 0x5f9b4, lk log */
void udelay(u32 us);                                    /* 0x5e168 */
void *malloc(size_t n);                                 /* 0x5e614 */
void free(void *p);                                     /* 0x5e744 */
void fastboot_info(const char *s);                      /* 0x4f64 "(bootloader) ..." line on the PC */
void fastboot_okay(const char *s);                      /* 0x503c */
void fastboot_fail(const char *s);                      /* 0x5004 */

const char *slot_suffix(void);                          /* 0x16f90: "_a" / "_b" */
void *bio_open(const char *name);                       /* 0x5d2e0 */
void *bio_open_by_label(const char *label);             /* 0x5d3dc: partition name, e.g */
void bio_close(void *dev);                              /* 0x5d36c */
long bio_read(void *dev, void *buf, u64 off, size_t len);        /* 0x5d468 */
long bio_write(void *dev, const void *buf, u64 off, size_t len); /* 0x5d4d8 */
int vmm_alloc_physical(void *aspace, const char *name, size_t size, void **va, u8 align_log2, u64 pa,
		       u32 vmm_flags, u32 arch_mmu_flags);      /* 0x5cf64 */
extern u8 kernel_aspace[];                              /* 0x1c2b90 */
int pwrap(int write, u32 reg, u32 val, u16 *out);       /* 0x4c41c */
void mutex_init(void *m);                               /* 0xe56c */
int msdc_init(void *host);                              /* 0x252e4 */
int mmc_init_card_stage1(void *host, void *card);       /* 0x2610c, 0 ok, 0xf = finish OCR in stage2 */
int mmc_init_card_stage2_core(void *host, void *card, int ocr_pending); /* 0x26734 (not the asserting 0x264f4) */
void *mmc_bio_register(const char *name, int part, u32 blocks, void *host, void *card); /* 0x27a08 */
extern u8 emmc_host[];          /* 0x1360f0, 0xb0 B: the static eMMC host struct, free on this phone */
extern u8 emmc_card[];          /* 0x136250, 0x298 B: the static eMMC card struct */
extern u32 *msdc_src_hz_tbl;    /* 0xc3cf0: pointer to the source-clock table */
int sd_present(void);
void sd_hw_off(void);
const char *sd_start(u32 *mb, char *msg);
int detect_key(int k);                                  /* 0x1cb30: 0 VOL up, 1 VOL down, 2 POWER */
void wdt_kick(void);                                    /* 0x39bd0 */
#endif
