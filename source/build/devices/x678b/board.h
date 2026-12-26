/* NOT CHECKED ON THIS PHONE: every value below was copied from the X6833B (same chip, MT6789).
 * Board / SoC constants for the C code (build/sd): Infinix Note 30 Pro (X678B), MT6789, PMIC MT6358.
 * Included by sd/sd.c and sd/ovl/sdhw.c (add_sdcard.py puts this folder on the include path). Where each value
 * comes from: docs/LK_INTERNALS.md "SD card / msdc1". OVL_OFF / OVL_VA / OVL_MAX come from device.py (-D flags). */
#ifndef MORPHEUS_BOARD_H
#define MORPHEUS_BOARD_H

/* SoC register blocks (physical; IO() adds the kernel VA prefix) */
#define GPIO       0x10005000u
#define IOCFG_RT   0x11ea0000u
#define INFRA_AO   0x10001000u      /* CG set 0x88 / clr 0x8c / sta 0x94 */
#define TOPCK      0x10000000u      /* msdc30_1_sel: cfg 0x80, set 0x84, clr 0x88, update 0x04 bit 29 */
#define CG_MSDC1   ((1u << 4) | (1u << 16))
#define SRC_26MHZ  26000000u

/* card detect: GPIO 7, active high */
#define SD_CD_REG  (GPIO + 0x200)
#define SD_CD_BIT  7

/* PMIC (MT6358 via pwrap): card power VMCH, signal power VMC */
#define PMIC_VMCH_EN       0x1cd8   /* bit 0 */
#define PMIC_VMC_EN        0x1cc4   /* bit 0 */
#define PMIC_VMCH_VSEL     0x1e48   /* bits 8-10 */
#define PMIC_VMCH_VSEL_MASK 0x700
#define PMIC_VMCH_VSEL_VAL (3u << 8)    /* 3.0 V */
#define PMIC_VMC_VSEL      0x1e4c   /* bits 8-11 */
#define PMIC_VMC_VSEL_MASK 0xf00
#define PMIC_VMC_VSEL_VAL  (11u << 8)   /* 3.0 V */
#define PMIC_VMCH_STATUS   0x1ce6   /* bit 15 */
#define PMIC_VMC_STATUS    0x1cd2   /* bit 15 */

/* pins 71 CLK, 72 CMD, 73-76 DAT0-3: mode 1, drive 3, SMT, IES; CLK pull-down, CMD/DAT pull-up.
 * Needs rmw() from sdhw.c. */
#define SD_PINS_ON() do { \
	int i_; \
	rmw(GPIO + 0x380, 0xfu << 28, 1u << 28); \
	rmw(GPIO + 0x390, 0xfffffu, 0x11111u); \
	for (i_ = 0; i_ < 6; i_++) \
		rmw(IOCFG_RT + 0x30, 7u << (9 + 3 * i_), 3u << (9 + 3 * i_)); \
	rmw(IOCFG_RT + 0x140, 0x3fu << 16, 0x3fu << 16); \
	rmw(IOCFG_RT + 0x80, 0x3fu << 1, 0x3fu << 1); \
	rmw(IOCFG_RT + 0xb0, 0x3f, 0x01); \
	rmw(IOCFG_RT + 0xe0, 0x3f, 0x3e); \
	rmw(IOCFG_RT + 0xf0, 0x3f, 0x01); \
} while (0)

/* registers lk's generic msdc1 pad code writes for the *reference* board (pins 82-87); saved/restored around
 * msdc_init because pin 82 is in use on this phone */
#define LK_PAD_REGS \
	0x100053a0, 0x11d40000, 0x11d40010, 0x11d40060, 0x11d40090, \
	0x11d400b0, 0x11d400c0, 0x11d400d0, 0x11d40100, 0x11d40120,

/* lk's MMC host/card structs (msdc.c / mmc_core.c of this lk build) */
#define EMMC_HOST_SIZE   0xb0
#define EMMC_CARD_SIZE   0x298
#define HOST_CAPS_OFF    0x28       /* caps; bit 0x40 = UHS (cleared: no 1.8 V switch on this board) */
#define HOST_IO_MV_OFF   0x58
#define HOST_MUTEX_OFF   0x68
#define MSDC1_SRC_IDX    4          /* msdc1's entry in lk's source-clock table */
#endif
