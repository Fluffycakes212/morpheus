/* SD card layer (moved from the resident part in v19): powers, wires and clocks the microSD slot (msdc1), then
 * lets lk's own MediaTek MMC stack set up the card and register it as "sdmmc1". Register values: docs/LK_INTERNALS.md
 * "SD card / msdc1". */
#include "ovl.h"

#define IO(a) (*(volatile u32 *)(0xffff000000000000UL | (u32)(a)))
static void rmw(u32 a, u32 mask, u32 val) { IO(a) = (IO(a) & ~mask) | val; }

#include "board.h"                      /* build/devices/<device>/board.h: pins, PMIC, SoC registers */

static void pmic_rmw(u32 reg, u32 mask, u32 val)
{
	u16 v = 0;
	pwrap(0, reg, 0, &v);
	pwrap(1, reg, (v & ~mask) | val, 0);
}

static int pmic_bit(u32 reg, u32 bit)
{
	u16 v = 0;
	pwrap(0, reg, 0, &v);
	return (v >> bit) & 1;
}

/* Registers lk's generic msdc1 pad code (0x48e68 & co.) writes for the *reference* board's pins.
 * They are put back right after msdc_init (board.h). */
static const u32 lk_pad_regs[] = { LK_PAD_REGS };
#define NPAD (sizeof(lk_pad_regs) / sizeof(lk_pad_regs[0]))

/* SD_OFF 1: board.h was not checked on this phone (no SD_ON in device.py), so none of its registers is touched */
#ifndef SD_OFF
#define SD_OFF 0
#endif

/* card present? (GPIO 7, active high) */
int sd_present(void)
{
	if (SD_OFF)
		return 0;
	return !!(IO(SD_CD_REG) & (1u << SD_CD_BIT));
}

void sd_hw_off(void)
{
	if (SD_OFF)
		return;
	pmic_rmw(PMIC_VMCH_EN, 1, 0);           /* VMCH off */
	pmic_rmw(PMIC_VMC_EN, 1, 0);            /* VMC off */
	IO(INFRA_AO + 0x88) = CG_MSDC1;         /* gate msdc1 clocks */
	IO(TOPCK + 0x88) = 7u << 8;             /* mux back to msdcpll_d2 (what Android uses), gated */
	IO(TOPCK + 0x84) = (4u << 8) | (1u << 15);
	IO(TOPCK + 0x04) = 1u << 29;
}

/* returns 0 or a short reason */
static __attribute__((noinline)) const char *sd_hw_on(void)
{
	if (SD_OFF)
		return "SD is off: not checked on this phone";
	if (!sd_present())
		return "no card in the slot";
	SD_PINS_ON();                           /* board.h */
	/* clocks: msdc1 hclk + source on, source = 26 MHz crystal (always running) */
	IO(INFRA_AO + 0x8c) = CG_MSDC1;
	IO(TOPCK + 0x88) = (7u << 8) | (1u << 15);
	IO(TOPCK + 0x04) = 1u << 29;
	/* power: off first (a card left half set up by an earlier try must start clean), then
	 * VMCH (card) 3.0 V, VMC (signals) 3.0 V */
	pmic_rmw(PMIC_VMCH_EN, 1, 0);
	pmic_rmw(PMIC_VMC_EN, 1, 0);
	udelay(50000);
	pmic_rmw(PMIC_VMCH_VSEL, PMIC_VMCH_VSEL_MASK, PMIC_VMCH_VSEL_VAL);
	pmic_rmw(PMIC_VMC_VSEL, PMIC_VMC_VSEL_MASK, PMIC_VMC_VSEL_VAL);
	pmic_rmw(PMIC_VMCH_EN, 1, 1);
	pmic_rmw(PMIC_VMC_EN, 1, 1);
	udelay(20000);
	if (!pmic_bit(PMIC_VMCH_STATUS, 15) || !pmic_bit(PMIC_VMC_STATUS, 15)) {
		sd_hw_off();
		return "card power did not come up";
	}
	return 0;
}

/* Power on, set up the card with lk's MMC stack, register "sdmmc1". 0 or a reason (also logged).
 * msg: caller's buffer (96 B) for reasons that need formatting. *mb = card size in MB. */
const char *sd_start(u32 *mb, char *msg)
{
	u32 saved[NPAD], src, i;
	int r;
	const char *e = sd_hw_on();
	u8 *host = emmc_host, *card = emmc_card;
	void *dev;
	if (e)
		return e;
	for (i = 0; i < NPAD; i++)
		saved[i] = IO(lk_pad_regs[i]);
	src = msdc_src_hz_tbl[MSDC1_SRC_IDX];
	msdc_src_hz_tbl[MSDC1_SRC_IDX] = SRC_26MHZ;         /* lk assumes 192 MHz for host 1; we run the 26 MHz crystal */
	memset(host, 0, EMMC_HOST_SIZE);
	memset(card, 0, EMMC_CARD_SIZE);
	host[0] = 1;                            /* host id 1 = msdc1 */
	*(u32 *)(host + HOST_IO_MV_OFF) = 3000;           /* I/O mV (anything but 1800 = 3.3 V pad mode) */
	mutex_init(host + HOST_MUTEX_OFF);
	r = msdc_init(host);
	for (i = 0; i < NPAD; i++)
		IO(lk_pad_regs[i]) = saved[i];
	/* no UHS: with caps bit 0x40 lk asks the card for 1.8 V signalling (S18R) and then fails CMD11, since
	 * nothing lowers VMC to 1.8 V on this board (phone test 2026-12-11: "sd1 v18 switch failed"). */
	*(u32 *)(host + HOST_CAPS_OFF) &= ~0x40u;
	if (!r) {
		r = mmc_init_card_stage1(host, card);
		if (r == 0 || r == 0xf)
			r = mmc_init_card_stage2_core(host, card, r == 0xf);   /* second CMD2 patched out: 0x26ae0 */
		else
			r |= 0x100;
	} else
		r |= 0x200;
	msdc_src_hz_tbl[MSDC1_SRC_IDX] = src;
	if (r) {
		sd_hw_off();
		snprintf(msg, 96, "card setup failed (%#x)", r);
		lk_printf("[Morpheus] SD: %s\n", msg);
		return msg;
	}
	*mb = (u32)(((u64)*(u32 *)(card + 8) * *(u32 *)(card + 0xc)) >> 20);
	dev = bio_open("sdmmc1");
	if (dev)
		bio_close(dev);                 /* registered by an earlier init: same host/card structs */
	else
		mmc_bio_register("sdmmc1", 0, *(u32 *)(card + 8), host, card);
	lk_printf("[Morpheus] SD: sdmmc1 %u MB, block %u\n", *mb, *(u32 *)(card + 0xc));
	return 0;
}

