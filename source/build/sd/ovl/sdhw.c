/* SD card layer */
#include "ovl.h"

#define IO(a) (*(volatile u32 *)(0xffff000000000000UL | (u32)(a)))
static void rmw(u32 a, u32 mask, u32 val) { IO(a) = (IO(a) & ~mask) | val; }

#define GPIO       0x10005000u
#define IOCFG_RT   0x11ea0000u
#define INFRA_AO   0x10001000u      /* CG set 0x88 / clr 0x8c / sta 0x94 */
#define TOPCK      0x10000000u      /* msdc30_1_sel: cfg 0x80, set 0x84, clr 0x88, update 0x04 bit 29 */
#define CG_MSDC1   ((1u << 4) | (1u << 16))
#define SRC_26MHZ  26000000u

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

/* Registers lk's generic msdc1 pad code */
static const u32 lk_pad_regs[] = {
	0x100053a0, 0x11d40000, 0x11d40010, 0x11d40060, 0x11d40090,
	0x11d400b0, 0x11d400c0, 0x11d400d0, 0x11d40100, 0x11d40120,
};
#define NPAD (sizeof(lk_pad_regs) / sizeof(lk_pad_regs[0]))

/* card present? */
int sd_present(void)
{
	return !!(IO(GPIO + 0x200) & (1u << 7));
}

void sd_hw_off(void)
{
	pmic_rmw(0x1cd8, 1, 0);                 /* VMCH off */
	pmic_rmw(0x1cc4, 1, 0);                 /* VMC off */
	IO(INFRA_AO + 0x88) = CG_MSDC1;         /* gate msdc1 clocks */
	IO(TOPCK + 0x88) = 7u << 8;             /* mux back to msdcpll_d2 */
	IO(TOPCK + 0x84) = (4u << 8) | (1u << 15);
	IO(TOPCK + 0x04) = 1u << 29;
}

/* returns 0 or a short reason */
static __attribute__((noinline)) const char *sd_hw_on(void)
{
	int i;
	if (!sd_present())
		return "no card in the slot";
	/* pins 71 CLK, 72 CMD, 73-76 DAT0-3: mode 1, drive 3, SMT, IES */
	rmw(GPIO + 0x380, 0xfu << 28, 1u << 28);
	rmw(GPIO + 0x390, 0xfffffu, 0x11111u);
	for (i = 0; i < 6; i++)
		rmw(IOCFG_RT + 0x30, 7u << (9 + 3 * i), 3u << (9 + 3 * i));
	rmw(IOCFG_RT + 0x140, 0x3fu << 16, 0x3fu << 16);
	rmw(IOCFG_RT + 0x80, 0x3fu << 1, 0x3fu << 1);
	rmw(IOCFG_RT + 0xb0, 0x3f, 0x01);
	rmw(IOCFG_RT + 0xe0, 0x3f, 0x3e);
	rmw(IOCFG_RT + 0xf0, 0x3f, 0x01);
	/* clocks: msdc1 hclk + source on, source = 26 MHz crystal */
	IO(INFRA_AO + 0x8c) = CG_MSDC1;
	IO(TOPCK + 0x88) = (7u << 8) | (1u << 15);
	IO(TOPCK + 0x04) = 1u << 29;
	/* power: off first */
	pmic_rmw(0x1cd8, 1, 0);
	pmic_rmw(0x1cc4, 1, 0);
	udelay(50000);
	pmic_rmw(0x1e48, 0x700, 3u << 8);
	pmic_rmw(0x1e4c, 0xf00, 11u << 8);
	pmic_rmw(0x1cd8, 1, 1);
	pmic_rmw(0x1cc4, 1, 1);
	udelay(20000);
	if (!pmic_bit(0x1ce6, 15) || !pmic_bit(0x1cd2, 15)) {
		sd_hw_off();
		return "card power did not come up";
	}
	return 0;
}

/* Power on, set up the card with lk's MMC stack */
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
	src = msdc_src_hz_tbl[4];
	msdc_src_hz_tbl[4] = SRC_26MHZ;         /* lk assumes 192 MHz for host 1 */
	memset(host, 0, 0xb0);
	memset(card, 0, 0x298);
	host[0] = 1;                            /* host id 1 = msdc1 */
	*(u32 *)(host + 0x58) = 3000;           /* I/O mV (anything but 1800 = 3.3 V pad mode) */
	mutex_init(host + 0x68);
	r = msdc_init(host);
	for (i = 0; i < NPAD; i++)
		IO(lk_pad_regs[i]) = saved[i];
	/* no UHS: with caps bit 0x40 lk asks the card for 1.8 V signalling */
	*(u32 *)(host + 0x28) &= ~0x40u;
	if (!r) {
		r = mmc_init_card_stage1(host, card);
		if (r == 0 || r == 0xf)
			r = mmc_init_card_stage2_core(host, card, r == 0xf);   /* second CMD2 patched out: 0x26ae0 */
		else
			r |= 0x100;
	} else
		r |= 0x200;
	msdc_src_hz_tbl[4] = src;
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

