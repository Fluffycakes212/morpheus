/* Touch research, test build 1 (X6833B only, MORPHEUS_TOUCH): `fastboot oem sd touch [rst]`.
 * Turns on SPI1 (pins GPIO34..37 mode 1, clocks), then asks the ILITEK ILI7807S touch chip for its id in ICE mode:
 * ICE on, read 0x4009C, ICE off. Nothing is written to the chip's memory and no firmware is loaded.
 * "rst" first pulses the touch reset line (GPIO152) like Android does before talking to the chip.
 * Registers and protocol: research/touch/NOTES.md. Every wait is bounded; SPI is switched off again at the end. */
#include "ovl.h"
#ifndef SCR_W
#define SCR_W 1080
#define SCR_H 2460
#endif

#define IO(a) (*(volatile u32 *)(0xffff000000000000UL | (u32)(a)))

#define GPIO        0x10005000u
#define INFRA_AO    0x10001000u
#define TOPCK       0x10000000u
#define SPI1        0x11010000u

/* spi-mt65xx registers (enhance_timing layout, same as mainline mt8183) */
#define SPI_CFG0    0x00    /* cs hold (0..15), cs setup (16..31) */
#define SPI_CFG1    0x04    /* cs idle (0..7), packet loop (8..15), packet length (16..28) */
#define SPI_TX_DATA 0x10
#define SPI_RX_DATA 0x14
#define SPI_CMD     0x18
#define SPI_STATUS0 0x1c
#define SPI_STATUS1 0x20    /* bit 0: busy */
#define SPI_PAD_SEL 0x24
#define SPI_CFG2    0x28    /* sck high (0..15), sck low (16..31) */

#define CMD_ACT     (1u << 0)
#define CMD_RST     (1u << 2)
#define CMD_PAUSE   (1u << 4)
#define CMD_DEASS   (1u << 5)
#define CMD_SAMPLE  (1u << 6)
#define CMD_CSPOL   (1u << 7)
#define CMD_CPHA    (1u << 8)
#define CMD_CPOL    (1u << 9)
#define CMD_RXDMA   (1u << 10)
#define CMD_TXDMA   (1u << 11)
#define CMD_TXMSBF  (1u << 12)
#define CMD_RXMSBF  (1u << 13)
#define CMD_RXEND   (1u << 14)
#define CMD_TXEND   (1u << 15)
#define CMD_FIN_IE  (1u << 16)
#define CMD_PAU_IE  (1u << 17)

#define SPI_FIFO    32

struct spi_st { u32 mux, cg, st0, st1, div, chunk, pio, norst, pinit, force, quiet; };     /* no writable globals in the storage code */

/* progress lines for the PC; the menu (quiet) has no fastboot session to talk to */
static void tinfo(struct spi_st *z, const char *m)
{
	if (!z->quiet)
		fastboot_info(m);
}

static void spi_on(struct spi_st *z)
{
	u32 sck;
	IO(GPIO + 0x340) = (IO(GPIO + 0x340) & ~0x00ffff00u) | 0x00111100u;   /* GPIO34..37 = SPI1 (mode 1) */
	z->mux = IO(TOPCK + 0x70);
	z->cg = IO(INFRA_AO + 0xac) & (1u << 6);
	IO(INFRA_AO + 0xa8) = 1u << 6;                       /* ifrao_spi1 clock on */
	if (z->mux & (1u << 23)) {                        /* spi_sel gated: ungate, keep its source */
		IO(TOPCK + 0x78) = 1u << 23;
		IO(TOPCK + 0x04) = 1u << 26;
	}
	udelay(10);
	/* sck = source / (2 * sck), about 6 MHz: 192 MHz (msdcpll_d2, what lk and Android use) -> 16, 26 MHz -> 2 */
	sck = z->div ? z->div : ((z->mux >> 16) & 7) == 0 ? 2 : 16;

	u32 c = IO(SPI1 + SPI_CMD);
	c &= ~(CMD_CPHA | CMD_CPOL | CMD_RXEND | CMD_TXEND | CMD_SAMPLE | CMD_CSPOL | CMD_RXDMA | CMD_TXDMA |
	       CMD_FIN_IE | CMD_PAU_IE | CMD_DEASS | CMD_PAUSE);
	c |= CMD_TXMSBF | CMD_RXMSBF | CMD_FIN_IE;           /* mode 0, MSB first, little-endian words; finish status */
	IO(SPI1 + SPI_CMD) = c | CMD_RST;
	IO(SPI1 + SPI_CMD) = c;
	IO(SPI1 + SPI_PAD_SEL) = 0;
	IO(SPI1 + SPI_CFG2) = (sck - 1) | ((sck - 1) << 16);      /* sck high / low */
	IO(SPI1 + SPI_CFG0) = (2 * sck - 1) | ((2 * sck - 1) << 16);   /* cs hold / setup 2 sck (Android: sck_time * 2) */
	IO(SPI1 + SPI_CFG1) = (IO(SPI1 + SPI_CFG1) & ~0xffu) | (2 * sck - 1);   /* cs idle the same */
}

static void spi_off(struct spi_st *z)
{
	u32 c = IO(SPI1 + SPI_CMD) & ~CMD_ACT;
	IO(SPI1 + SPI_CMD) = c | CMD_RST;
	IO(SPI1 + SPI_CMD) = c;
	if (z->mux & (1u << 23)) {                        /* put the clocks back the way they were */
		IO(TOPCK + 0x74) = 1u << 23;
		IO(TOPCK + 0x04) = 1u << 26;
	}
	if (z->cg)
		IO(INFRA_AO + 0xa4) = 1u << 6;
}

/* one full-duplex transfer of n <= 32 bytes with CS held for the whole of it; rx may be 0. 0 ok */
static int spi_xfer(struct spi_st *z, const u8 *tx, u8 *rx, u32 n)
{
	u32 i, w, t;
	if (!n || n > SPI_FIFO)
		return -1;
	IO(SPI1 + SPI_CFG1) = (IO(SPI1 + SPI_CFG1) & ~0x1fffff00u) | ((n - 1) << 16);   /* 1 packet of n bytes */
	for (i = 0; i < n; i += 4) {
		w = 0;
		for (t = 0; t < 4 && i + t < n; t++)
			w |= (u32)tx[i + t] << (8 * t);
		IO(SPI1 + SPI_TX_DATA) = w;
	}
	(void)IO(SPI1 + SPI_STATUS0);                         /* clear old status */
	w = IO(SPI1 + SPI_CMD) & ~CMD_ACT;                   /* start from ACT = 0 whether or not it clears itself */
	IO(SPI1 + SPI_CMD) = w;
	IO(SPI1 + SPI_CMD) = w | CMD_ACT;
	for (t = 0; t < 1000; t++) {                         /* 32 bytes at 6 MHz take ~45 us */
		udelay(10);
		z->st0 = IO(SPI1 + SPI_STATUS0);
		if (z->st0 & 3)
			break;
	}
	z->st1 = IO(SPI1 + SPI_STATUS1);
	if (t == 1000)
		return -2;
	for (i = 0; i < n; i += 4) {
		w = IO(SPI1 + SPI_RX_DATA);
		for (t = 0; t < 4 && i + t < n; t++)
			if (rx)
				rx[i + t] = w >> (8 * t);
	}
	return 0;
}

/* ICE mode packets: [0x82, data...] write; [0x83] + n bytes read (data from byte 1) */
static int ice_write(struct spi_st *z, const u8 *d, u32 n)
{
	u8 b[SPI_FIFO];
	if (n + 1 > SPI_FIFO)
		return -1;
	b[0] = 0x82;
	memcpy(b + 1, d, n);
	return spi_xfer(z, b, 0, n + 1);
}

static int ice_read32(struct spi_st *z, u32 addr, u32 *val, u8 *rx)
{
	u8 a[4] = { 0x25, addr, addr >> 8, addr >> 16 }, tx[5] = { 0x83 };
	int e = ice_write(z, a, 4);
	if (e)
		return e;
	e = spi_xfer(z, tx, rx, 5);
	if (!e)
		*val = rx[1] | rx[2] << 8 | rx[3] << 16 | (u32)rx[4] << 24;
	return e;
}

static void tp_reset(void)
{
	IO(GPIO + 0x430) &= ~(0xfu << 0);                    /* GPIO152 = GPIO (mode 0) */
	IO(GPIO + 0x044) = 1u << 24;                         /* direction out (DIR set) */
	IO(GPIO + 0x144) = 1u << 24;  udelay(1000);          /* high, low 5 ms, high, 10 ms (Android's ili_tp_reset) */
	IO(GPIO + 0x148) = 1u << 24;  udelay(5000);
	IO(GPIO + 0x144) = 1u << 24;  udelay(10000);
}

/* ILITEK "pll clk wakeup": nine 0xA3 bytes in the normal (non-ICE) packet format [0x82, len_hi, len_lo, data] */
static int pll_wakeup(struct spi_st *z)
{
	static const u8 w[12] = { 0x82, 0x00, 0x09, 0xa3, 0xa3, 0xa3, 0xa3, 0xa3, 0xa3, 0xa3, 0xa3, 0xa3 };
	return spi_xfer(z, w, 0, 12);
}

/* one try: [reset] [wakeup] ICE on, wait, read the id twice, ICE off. Reports the raw bytes. 0 = ILI7807 found */
static int try_id(struct spi_st *z, const char *name, int rst, int wake, char *msg)
{
	static const u8 ice_on[4] = { 0x25, 0x62, 0x10, 0x18 }, ice_off[4] = { 0x1b, 0x62, 0x10, 0x18 };
	u32 pid = 0, pid2 = 0;
	u8 rx[5] = { 0 };
	int e = 0;
	if (rst)
		tp_reset();
	if (wake)
		e = pll_wakeup(z);
	if (!e)
		e = ice_write(z, ice_on, 4);
	udelay(2000);
	if (!e)
		e = ice_read32(z, 0x4009c, &pid, rx);
	if (!e)
		e = ice_read32(z, 0x4009c, &pid2, rx);
	ice_write(z, ice_off, 4);
	if (e)
		snprintf(msg, 96, "%s: spi error %d st0 %08x", name, e, z->st0);
	else
		snprintf(msg, 96, "%s: id %08x/%08x raw %02x %02x %02x %02x %02x%s", name, pid, pid2, rx[0], rx[1], rx[2],
			 rx[3], rx[4], (pid >> 16) == 0x7807 && pid == pid2 ? " ILI7807 found" : "");
	fastboot_info(msg);
	return e ? -1 : !((pid >> 16) == 0x7807 && pid == pid2);
}

/* research mode: oem sd touch x [r] [w] [m] [d<sck>] [l<len>] [g<us>] [a<hexaddr>]
 * r reset, w PLL wakeup, m ICE on with MCU on (0x1F), d sck cycles (16 = 6 MHz), l read length (2..32),
 * g delay between the address write and the read, a ICE address (default 4009c). Prints every raw byte. */
static u32 num(const char **p, int base)
{
	u32 v = 0;
	for (;; (*p)++) {
		char c = **p;
		u32 d = c >= '0' && c <= '9' ? c - '0' : base == 16 && c >= 'a' && c <= 'f' ? c - 'a' + 10 : 99;
		if (d >= (u32)base)
			return v;
		v = v * base + d;
	}
}

static int touch_x(const char *p, char *msg)
{
	struct spi_st z = { 0 };
	u8 on[4] = { 0x25, 0x62, 0x10, 0x18 }, off[4] = { 0x1b, 0x62, 0x10, 0x18 }, tx[32] = { 0x83 }, rx[32] = { 0 };
	u32 rst = 0, wake = 0, len = 5, gap = 0, addr = 0x4009c, i, o;
	int e;
	while (*p) {
		char c = *p++;
		if (c == 'r') rst = 1;
		else if (c == 'w') wake = 1;
		else if (c == 'm') on[0] = 0x1f;
		else if (c == 'd') z.div = num(&p, 10);
		else if (c == 'l') len = num(&p, 10);
		else if (c == 'g') gap = num(&p, 10);
		else if (c == 'a') addr = num(&p, 16);
		else if (c != ' ') break;
	}
	if (len < 2 || len > 24 || z.div > 256 || gap > 100000) {
		snprintf(msg, 96, "usage: oem sd touch x [r] [w] [m] [d1..256] [l2..24] [g<us>] [a<hex>]");
		return 1;
	}
	spi_on(&z);
	if (rst)
		tp_reset();
	e = wake ? pll_wakeup(&z) : 0;
	if (!e)
		e = ice_write(&z, on, 4);
	udelay(2000);
	if (!e) {
		u8 a[4] = { 0x25, addr, addr >> 8, addr >> 16 };
		e = ice_write(&z, a, 4);
	}
	udelay(gap);
	if (!e)
		e = spi_xfer(&z, tx, rx, len);
	ice_write(&z, off, 4);
	spi_off(&z);
	if (e) {
		snprintf(msg, 96, "spi error %d st0 %08x", e, z.st0);
		return 1;
	}
	o = snprintf(msg, 96, "d%u l%u g%u a%x:", z.div, len, gap, addr);
	for (i = 0; i < len && o < 92; i++)
		o += snprintf(msg + o, 96 - o, " %02x", rx[i]);
	fastboot_info(msg);
	return 0;
}

/* ======== test build 2: firmware from the SD card into the chip's IRAM, then touch reports ======== */
#define CMD_RESUME  (1u << 1)
#define FW_MAX      0x22000u            /* AP 0..13fff, MP 14000..1cfff, DATA 1d000.., TUNING 1f000.., GESTURE 20000..21fff */
#define TP_DIV      32                  /* 192 MHz / 64 = 3 MHz: reads are clean up to 4 MHz (test 1d) */

/* n > 32 bytes with CS held: pause mode (spi-mt65xx: PAUSE_EN while CS is down, RESUME for every next FIFO load) */
static int spi_long(struct spi_st *z, const u8 *tx, u8 *rx, u32 n)
{
	u32 i, k, w, t, cmd, off;
	if (n <= SPI_FIFO)
		return spi_xfer(z, tx, rx, n);
	cmd = IO(SPI1 + SPI_CMD) & ~(CMD_ACT | CMD_RESUME);
	IO(SPI1 + SPI_CMD) = cmd | CMD_PAUSE;
	for (off = 0; off < n; off += k) {
		k = n - off < SPI_FIFO ? n - off : SPI_FIFO;
		IO(SPI1 + SPI_CFG1) = (IO(SPI1 + SPI_CFG1) & ~0x1fffff00u) | ((k - 1) << 16);
		for (i = 0; i < k; i += 4) {
			w = 0;
			for (t = 0; t < 4 && i + t < k; t++)
				w |= (u32)(tx ? tx[off + i + t] : 0) << (8 * t);
			IO(SPI1 + SPI_TX_DATA) = w;
		}
		(void)IO(SPI1 + SPI_STATUS0);
		w = IO(SPI1 + SPI_CMD) & ~(CMD_ACT | CMD_RESUME);
		IO(SPI1 + SPI_CMD) = w;
		IO(SPI1 + SPI_CMD) = w | (off ? CMD_RESUME : CMD_ACT);
		for (t = 0; t < 1000; t++) {
			udelay(10);
			z->st0 = IO(SPI1 + SPI_STATUS0);
			if (z->st0 & 3)
				break;
		}
		if (t == 1000) {
			IO(SPI1 + SPI_CMD) = cmd | CMD_RST;
			IO(SPI1 + SPI_CMD) = cmd;
			return -2;
		}
		for (i = 0; i < k; i += 4) {
			w = IO(SPI1 + SPI_RX_DATA);
			for (t = 0; t < 4 && i + t < k; t++)
				if (rx)
					rx[off + i + t] = w >> (8 * t);
		}
	}
	IO(SPI1 + SPI_CMD) = cmd | CMD_RST;                  /* end of the message: CS up (pause off + reset) */
	IO(SPI1 + SPI_CMD) = cmd;
	return 0;
}

/* long write the way Android sends it: TX DMA, 1024-byte packets x loop count per segment, the rest as a second
 * segment after a pause (spi-mt65xx: TX_SRC 0x08 + high word 0x2c). buf must be lk heap memory (PA = VA - 0xffff...) */
static int spi_dma_write(struct spi_st *z, const u8 *buf, u32 n)
{
	u32 off, seg, pkt, t, w, cmd;
	unsigned long a;
	for (a = (unsigned long)buf & ~63ul; a < (unsigned long)buf + n; a += 64)
		__asm__ volatile("dc cvac, %0" : : "r"(a) : "memory");
	__asm__ volatile("dsb sy" : : : "memory");
	cmd = IO(SPI1 + SPI_CMD) & ~(CMD_ACT | CMD_RESUME | CMD_RXDMA);
	IO(SPI1 + SPI_CMD) = cmd | CMD_PAUSE | CMD_TXDMA;
	for (off = 0; off < n; off += seg) {
		seg = n - off >= 1024 ? (n - off) - (n - off) % 1024 : n - off;
		pkt = seg < 1024 ? seg : 1024;
		if (seg / pkt > 256)
			seg = 256 * 1024;
		IO(SPI1 + SPI_CFG1) = (IO(SPI1 + SPI_CFG1) & ~0x03ffff00u) | ((pkt - 1) << 16) | ((seg / pkt - 1) << 8);
		a = (unsigned long)(buf + off) - 0xffff000000000000ul;
		IO(SPI1 + 0x08) = (u32)a;
		IO(SPI1 + 0x2c) = (u32)(a >> 32);
		(void)IO(SPI1 + SPI_STATUS0);
		w = IO(SPI1 + SPI_CMD) & ~(CMD_ACT | CMD_RESUME);
		IO(SPI1 + SPI_CMD) = w;
		IO(SPI1 + SPI_CMD) = w | (off ? CMD_RESUME : CMD_ACT);
		for (t = 0; t < 2000; t++) {
			udelay(10);
			z->st0 = IO(SPI1 + SPI_STATUS0);
			if (z->st0 & 3)
				break;
		}
		if (t == 2000)
			break;
	}
	IO(SPI1 + SPI_CFG1) &= ~0xff00u;                     /* loop count back to 1 for the PIO transfers */
	IO(SPI1 + SPI_CMD) = cmd | CMD_RST;                  /* CS up, DMA off */
	IO(SPI1 + SPI_CMD) = cmd;
	return off < n ? -2 : 0;
}

/* ICE read of a 32-bit value that this chip delivers late (DMA/IRAM side: 1 byte late at 3 MHz, 3 at 8 MHz, phone
 * 2026-12-16): read 12 bytes and look for `want` at byte 1..8. Returns the lag (0 = on time), -1 not found; *got = bytes 1..4 */
static int ice_find32(struct spi_st *z, u32 addr, u32 want, u32 *got)
{
	u8 a[4] = { 0x25, addr, addr >> 8, addr >> 16 }, tx[12] = { 0x83 }, rx[12];
	u32 k;
	*got = 0;
	if (ice_write(z, a, 4) || spi_xfer(z, tx, rx, 12))
		return -1;
	*got = rx[1] | rx[2] << 8 | rx[3] << 16 | (u32)rx[4] << 24;
	for (k = 1; k <= 8; k++)
		if ((rx[k] | rx[k + 1] << 8 | rx[k + 2] << 16 | (u32)rx[k + 3] << 24) == want)
			return k - 1;
	return -1;
}

static int ice_w(struct spi_st *z, u32 addr, u32 val, u32 len)       /* ICE register write, len 1..4 */
{
	u8 b[8] = { 0x25, addr, addr >> 8, addr >> 16, val, val >> 8, val >> 16, val >> 24 };
	return ice_write(z, b, 4 + len);
}

static u32 crc32_ili(const u8 *p, u32 len)
{
	u32 c = 0xffffffffu, j;
	while (len--) {
		c ^= (u32)*p++ << 24;
		for (j = 0; j < 8; j++)
			c = c & 0x80000000u ? c << 1 ^ 0x04c11db7u : c << 1;
	}
	return c;
}

static u32 hx(const u8 *p, u32 n)
{
	u32 v = 0;
	while (n--) {
		u8 c = *p++;
		v = v << 4 | (c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
	}
	return v;
}

struct blk { u32 start, end, mem; };

/* Intel HEX text (the phone's /vendor/firmware/ilitek_ts_fw.bin) -> fw[FW_MAX] + block table; 0 or a message */
static const char *hex_parse(const u8 *t, u32 size, u8 *fw, struct blk *b)
{
	u32 i = 0, ex = 0, n, a, ty, k, num;
	memset(fw, 0xff, FW_MAX);
	memset(b, 0, sizeof(struct blk) * 8);
	while (i + 11 <= size) {
		if (t[i] != ':') {
			i++;
			continue;
		}
		n = hx(t + i + 1, 2);
		a = hx(t + i + 3, 4);
		ty = hx(t + i + 7, 2);
		if (i + 11 + 2 * n > size)
			return "firmware file cut short";
		if (ty == 4)
			ex = hx(t + i + 9, 4);
		else if (ty == 2)
			ex = hx(t + i + 9, 4) >> 12;
		else if (ty == 0xaf) {
			num = hx(t + i + 21, 2);
			if (num < 8) {
				b[num].start = hx(t + i + 9, 6);
				b[num].end = hx(t + i + 15, 6);
			}
		} else if (ty == 0xb0) {
			num = hx(t + i + 15, 2);
			if (num < 8)
				b[num].mem = hx(t + i + 9, 6);
		} else if (ty == 0) {
			a += ex << 16;
			if (a + n > FW_MAX)
				return "firmware larger than expected";
			for (k = 0; k < n; k++)
				fw[a + k] = hx(t + i + 9 + 2 * k, 2);
		}
		i += 11 + 2 * n;
	}
	/* AP (1) at IRAM 0, DATA (2) / TUNING (3) at their B0 addresses; each block ends with its CRC */
	for (k = 1; k <= 3; k++) {
		u32 len = b[k].end - b[k].start + 1, e = b[k].end;
		if (!b[k].end || b[k].end >= FW_MAX || len < 8)
			return "firmware block missing";
		if (crc32_ili(fw + b[k].start, len - 4) != ((u32)fw[e - 3] << 24 | fw[e - 2] << 16 | fw[e - 1] << 8 | fw[e]))
			return "firmware file damaged (block crc)";
	}
	if (!b[2].mem)
		b[2].mem = 0x20610;
	if (!b[3].mem)
		b[3].mem = b[2].mem + (b[2].end - b[2].start + 1);
	return 0;
}

/* MORPHEUS/TOUCH/ILITEK~1.BIN (any ILITEK??.BIN 8.3 name) -> malloc'd text */
static const char *fw_read(u8 **out, u32 *size)
{
	struct vol v;
	struct dent e;
	struct fcur fc;
	clus_t mdir;
	u32 left, n, lba, off = 0;
	u8 *buf, *sec = malloc(512);
	const char *r;
	if (!sec)
		return "out of memory";
	r = vol_open(&v, sec);
	free(sec);
	if (r)
		return r;
	r = "no MORPHEUS/TOUCH folder on the card";
	if (dir_morpheus(&v, &mdir, 0) || dir_find(&v, mdir, "TOUCH      ", &e) || !(e.attr & 0x10))
		goto out;
	r = "no ILITEK*.BIN in MORPHEUS/TOUCH";
	if (dir_match(&v, e.clus, "ILITEK??BIN", &e))
		goto out;
	r = "firmware file size wrong";
	if (e.size < 0x10000 || e.size > 0x100000)
		goto out;
	r = "out of memory";
	buf = malloc((u32)e.size + 0x8000);
	if (!buf)
		goto out;
	fc_start(&v, &fc, e.clus);
	for (left = (u32)e.size; left; ) {
		n = fc_next(&fc, 0x8000, &lba);
		if (!n || v_rd(&v, lba, buf + off, (n + 511) / 512)) {
			free(buf);
			r = "card read failed";
			goto out;
		}
		n = n > left ? left : n;
		off += n;
		left -= n;
	}
	*out = buf;
	*size = (u32)e.size;
	r = 0;
out:
	vol_close(&v);
	return r;
}

/* Same sequence as Android on this phone (spi trace 2026-12-16, research/touch/android_spi_trace.txt): hardware reset (done
 * by the caller), ICE on, AP -> IRAM 0 / DATA -> 0x20900 / TUNING -> 0x20700 in 2048-byte writes (CS held, pause mode),
 * chip DMA CRC + stored CRC per block, then start: 0x041014 = 0, DMA reset, 0x40050 = 0xA0009878, 0xA0019878 (no ICE off). */
static const char *fw_upload(struct spi_st *z, const u8 *fw, const struct blk *b, char *msg)
{
	static const u8 on[4] = { 0x25, 0x62, 0x10, 0x18 }, off[4] = { 0x1b, 0x62, 0x10, 0x18 };
	u8 *pk = malloc(5 + 2048), rx[5];
	u32 ck = z->chunk ? z->chunk : 2048;
	u32 k, a, i, n, len, mem, dma, iram, busy, t, want;
	(void)iram;
	if (!pk)
		return "out of memory";
	if (ice_write(z, on, 4)) {
		free(pk);
		return "spi error (ICE on)";
	}
	for (k = 1; k <= 3; k++) {
		len = b[k].end - b[k].start + 1;
		mem = k == 1 ? 0 : b[k].mem;
		for (i = 0; i < len; i += n) {
			n = len - i < ck ? len - i : ck;
			a = mem + i;
			pk[0] = 0x82; pk[1] = 0x25; pk[2] = a; pk[3] = a >> 8; pk[4] = a >> 16;
			memcpy(pk + 5, fw + b[k].start + i, n);
			if (z->pio ? spi_long(z, pk, 0, 5 + n) : spi_dma_write(z, pk, 5 + n)) {
				free(pk);
				return "spi error (upload)";
			}
			wdt_kick();
		}
		if (k == 1) {                                /* research: first and last words as the chip holds them */
			u32 w0 = 0, w1 = 0, w2 = 0;
			ice_read32(z, 0, &w0, rx);
			ice_read32(z, 4, &w1, rx);
			ice_read32(z, len - 8, &w2, rx);
			snprintf(msg, 96, "iram %08x %08x .. %08x", w0, w1, w2);
			tinfo(z, msg);
		}
		ice_w(z, 0x072104, mem, 4);                  /* chip DMA CRC over len-4 bytes */
		ice_w(z, 0x072108, 0x80000001, 4);
		ice_w(z, 0x072114, 0x0002725c, 4);
		ice_w(z, 0x072118, 0x80000000, 4);
		ice_w(z, 0x07211c, len - 4, 4);
		ice_w(z, 0x041016, 0x00, 1);
		ice_w(z, 0x041017, 0x03, 1);
		ice_w(z, 0x041016, 0x01, 1);
		ice_w(z, 0x072100, 0x02000000, 4);
		ice_w(z, 0x048006, 0x2, 1);
		ice_w(z, 0x072100, 0x01000000, 4);
		for (t = 0, busy = 0; t < 50 && !(busy & 2); t++) {
			udelay(1000);
			ice_read32(z, 0x048006, &busy, rx);
		}
		want = crc32_ili(fw + b[k].start, len - 4);
		int lag = ice_find32(z, 0x04101c, want, &dma);
		int lag2 = ice_find32(z, mem + len - 4, __builtin_bswap32(want), &iram);
		snprintf(msg, 96, "blk %u %s: want %08x chip %08x (lag %d) stored (lag %d)", k,
			 lag >= 0 && lag2 >= 0 ? "ok" : "BAD", want, dma, lag, lag2);
		tinfo(z, msg);
		/* blocks 1 / 2 always read back one byte short on this chip (FINDINGS.md); block 3 reads right */
		if (((lag < 0 || lag2 < 0) && !z->force) || (z->quiet && k == 3 && lag < 0)) {  /* a matching 32-bit CRC also proves the DMA finished */
			free(pk);
			ice_write(z, off, 4);
			return "firmware check failed";
		}
	}
	free(pk);
	ice_w(z, 0x041014, 0, 4);                            /* start, as Android does it */
	ice_w(z, 0x072100, 0x02040000, 4);
	ice_w(z, 0x048006, 0x2, 1);
	ice_w(z, 0x072100, 0x01040000, 4);
	ice_w(z, 0x040050, 0xa0009878, 4);
	ice_w(z, 0x040050, 0xa0019878, 4);
	udelay(30000);
	return 0;
}

/* one report: [0x83] + 74 bytes, as Android reads it; rx[1] = ACK 0xA3, packet = rx[3..74] (72 bytes) */
static int report(struct spi_st *z, u8 *pk)
{
	u8 tx[75] = { 0x83 }, rx[75];
	if (spi_long(z, tx, rx, 75))
		return -1;
	memcpy(pk, rx + 1, 72);                              /* research: raw from byte 1 (ACK, pad, packet...) */
	return 0;
}

/* lk's ILI7807S panel driver (lk+0x4dc00): helpers in lk .data (lk+0x1c2970, filled by lk's DSI code):
 * +0x00 set_reset_pin(val, x), +0x20 mdelay(ms), +0x50 dsi_set_cmdq_V2(cmd, count, params, force).
 * Command table lk+0xcf228: 0x13f entries of 0xa8 bytes {u32 cmd, u8 count, params}; 0xfffd skip, 0xfffc = delay.
 * Android (dmesg): panel reset, then touch reset + ICE on + 5 ms, then the panel commands, then the upload. */
#define LK_VA       0xffff000050f00000UL
#define LK_UTIL     0x1c2970u
#define LK_PANEL    0xcf228u
typedef void (*rst_fn)(u32, void *);
typedef void (*dly_fn)(u32);
typedef void (*cmd_fn)(u32, u32, const u8 *, u32);
static int okfn(u64 f)
{
	return f >= LK_VA + 0x400 && f < LK_VA + 0x8d000 && !(f & 3);
}
static int panel_init(struct spi_st *z, char *msg)
{
	static const u8 ice_on[4] = { 0x25, 0x62, 0x10, 0x18 };
	const u64 *u = (const u64 *)(LK_VA + LK_UTIL);
	rst_fn rst = (rst_fn)u[0];
	dly_fn dly = (dly_fn)u[4];
	cmd_fn cmd = (cmd_fn)u[10];
	u32 i, n = 0;
	snprintf(msg, 96, "panel helpers %lx %lx %lx", (unsigned long)(u[0] - LK_VA), (unsigned long)(u[4] - LK_VA),
		 (unsigned long)(u[10] - LK_VA));
	tinfo(z, msg);
	if (!okfn(u[0]) || !okfn(u[4]) || !okfn(u[10])) {
		snprintf(msg, 96, "panel helpers not set: not tried");
		return 1;
	}
	rst(0, 0); dly(5);
	rst(1, 0); dly(5);
	rst(0, 0); dly(5);
	rst(1, 0); dly(10);
	tp_reset();
	ice_write(z, ice_on, 4);
	udelay(5000);
	for (i = 0; i < 0x13f; i++) {
		const u8 *e = (const u8 *)(LK_VA + LK_PANEL + i * 0xa8);
		u32 c = e[0] | e[1] << 8 | e[2] << 16 | (u32)e[3] << 24;
		if (c == 0xfffd)
			continue;
		if (c == 0xfffc)
			dly(e[4]);
		else {
			cmd(c, e[4], e + 5, 1);
			n++;
		}
		wdt_kick();
	}
	snprintf(msg, 96, "panel init: %u commands sent", n);
	tinfo(z, msg);
	return 0;
}

static int touch_load(const char *arg, char *msg)
{
	struct spi_st z = { 0 };
	struct blk b[8];
	u8 *text = 0, *fw, pk[72];
	u32 size, secs = 0, t0, n = 0, bad = 0, last = 0, prev = 0, shown = 0, f;
	const char *r;
	/* load [d<sck>] [c<bytes>] | read [secs] [d<sck>] [c<bytes>] (research knobs: SPI speed, upload piece size) */
	const char *p = arg + 4;
	z.div = TP_DIV;
	if (!neq(arg, "read", 4))
		secs = 5;
	while (*p) {
		char c = *p++;
		if (c == ' ')
			continue;
		if (c >= '0' && c <= '9' && secs) {
			p--;
			secs = num(&p, 10);
		} else if (c == 'd')
			z.div = num(&p, 10);
		else if (c == 'c')
			z.chunk = num(&p, 10);
		else if (c == 'p')
			z.pio = 1;
		else if (c == 'f')
			z.force = 1;                         /* start the firmware although the chip's CRC reads back wrong */
		else if (c == 'n')
			z.norst = 1;
		else if (c == 'i')
			z.pinit = 1;                         /* touch reset inside lk's panel init, as Android does */                         /* no reset: keep the chip as lk's display left it (awake) */
		else {
			z.div = 0;                           /* unknown option: usage below */
			break;
		}
	}
	if ((!neq(arg, "read", 4) && (secs < 1 || secs > 30)) || z.div < 4 || z.div > 256 || (z.chunk & 3) || z.chunk > 2048) {
		snprintf(msg, 96, "usage: oem sd touch load|read [1..30] [d4..256] [c4..2048, x4] [p] [n] [i] [f]");
		return 1;
	}
	r = fw_read(&text, &size);
	if (r) {
		snprintf(msg, 96, "%s", r);
		return 1;
	}
	fw = malloc(FW_MAX);
	if (!fw) {
		free(text);
		snprintf(msg, 96, "out of memory");
		return 1;
	}
	r = hex_parse(text, size, fw, b);
	free(text);
	if (r) {
		free(fw);
		snprintf(msg, 96, "%s", r);
		return 1;
	}
	snprintf(msg, 96, "firmware %u bytes: AP %x DATA %x@%05x TUNING %x@%05x, crcs ok", size,
		 b[1].end - b[1].start + 1, b[2].end - b[2].start + 1, b[2].mem, b[3].end - b[3].start + 1, b[3].mem);
	fastboot_info(msg);
	spi_on(&z);
	if (z.pinit) {
		if (panel_init(&z, msg)) {
			spi_off(&z);
			free(fw);
			return 1;
		}
	} else if (!z.norst) {
		tp_reset();
		udelay(10000);
	}
	t0 = cur_ms();
	r = fw_upload(&z, fw, b, msg);
	free(fw);
	if (r) {
		spi_off(&z);
		snprintf(msg, 96, "%s", r);
		return 1;
	}
	snprintf(msg, 96, "firmware running (%u ms)", cur_ms() - t0);
	fastboot_info(msg);
	/* reports: IRQ line GPIO9 goes low when one is ready (input, DIN 0x10005200 bit 9). Format not decoded yet:
	 * print the first 20 bytes of every report that differs from the last one (up to 60 lines) */
	for (t0 = cur_ms(); secs && cur_ms() - t0 < secs * 1000; ) {
		wdt_kick();
		if (IO(GPIO + 0x200) & (1u << 9)) {
			udelay(500);
			continue;
		}
		int e = report(&z, pk);
		n++;
		if (e) {
			bad++;
			udelay(2000);
			continue;
		}
		for (f = 0, last = 0; f < 72; f++)
			last = last * 31 + pk[f];
		if (last != prev && shown < 60) {
			u32 o = 0;
			prev = last;
			shown++;
			for (f = 0; f < 20; f++)
				o += snprintf(msg + o, 96 - o, "%02x", pk[f]);
			fastboot_info(msg);
		}
	}
	if (secs && !n) {                                    /* no IRQ at all: one read anyway, to see what the chip says */
		u32 o;
		int e = report(&z, pk);
		o = snprintf(msg, 96, "no irq; read %d: ", e);
		for (f = 0; !e && f < 20; f++)
			o += snprintf(msg + o, 96 - o, "%02x", pk[f]);
		fastboot_info(msg);
	}
	spi_off(&z);
	snprintf(msg, 96, "%u reports, %u bad", n, bad);
	fastboot_info(msg);
	return 0;
}

/* research: peek <hexaddr> <hexlen> (words, 0x10000000..0x1fffffff only) / poke <hexaddr> <hexval> */
static int touch_peek(const char *p, int poke, char *msg)
{
	u32 a, n, i;
	while (*p == ' ')
		p++;
	a = num(&p, 16);
	while (*p == ' ')
		p++;
	n = num(&p, 16);
	if (a < 0x10000000u || a >= 0x20000000u || (a & 3) || (!poke && (!n || n > 0x1000))) {
		snprintf(msg, 96, "usage: oem sd touch peek <hexaddr> <hexlen> | poke <hexaddr> <hexval>");
		return 1;
	}
	if (poke) {
		u32 old = IO(a);
		IO(a) = n;
		snprintf(msg, 96, "%08x: %08x -> %08x (now %08x)", a, old, n, IO(a));
		fastboot_info(msg);
		return 0;
	}
	for (i = 0; i < n; i += 16) {
		snprintf(msg, 96, "%08x: %08x %08x %08x %08x", a + i, IO(a + i), IO(a + i + 4), IO(a + i + 8), IO(a + i + 12));
		fastboot_info(msg);
	}
	return 0;
}

#ifdef MORPHEUS_DEV
/* ======== touch for the menu (dev.c / ui2.c) ======== */
#define FW_INFO 0x13fb0u                /* firmware info block: +16 report range x, y (u16) = screen pixels x 8 */
_Static_assert(sizeof(struct spi_st) <= sizeof(((struct tpst *)0)->spi), "tpst.spi too small");

/* A report is announced by a pulse on GPIO 9 (Android: "mtk-eint 9 Edge", falling; driver: int_pulse). Looking at the pin now and
 * then misses most of them, so the interrupt controller remembers the edge: pin 9 of the EINT block (generic MediaTek layout),
 * as Android sets it up. Its output goes to a GIC line that lk never enables: nothing is interrupted, lk only reads the bit. */
#define EINT 0x1000b000
#define EINT9 (1u << 9)
static void tp_edge_on(void)
{
	IO(EINT + 0x380) = EINT9;                       /* polarity: falling */
	IO(EINT + 0x1c0) = EINT9;                       /* edge, not level */
	IO(EINT + 0x100) = EINT9;                       /* unmask */
	IO(EINT + 0x040) = EINT9;                       /* forget what was before */
}
static int tp_edge(void) { return !!(IO(EINT) & EINT9); }
static int tp_low(void) { return !(IO(GPIO + 0x200) & (1u << 9)); }
/* An edge can get lost; the pin then stays low and no new edge ever comes. So a pin that stays low for 40 ms counts too (a pulse is much
 * shorter), but not any more after 5 such reads in a row that gave nothing (until the next edge): then the level means nothing. */
int tp_irq(struct tpst *t)
{
	u32 now;
	if (tp_edge()) {
		t->lowt = t->lowbad = 0;
		return 1;
	}
	if (!tp_low()) {
		t->lowt = t->lowbad = 0;
		return 0;
	}
	if (t->lowbad >= 5)                             /* also before the first edge: a pin that is always low is no broken chip */
		return 0;
	if (!t->edges)
		return 1;
	now = cur_ms();
	if (!t->lowt) {
		t->lowt = now | 1;
		return 0;
	}
	return now - t->lowt >= 40;
}

/* the firmware sends one report by itself soon after it starts (Android's trace: 32 ms). Only for the log: a chip that stays
 * quiet until the first finger is fine too, the right CRC of block 3 (fw_upload) already says that the upload landed */
static int tp_first(struct tpst *t, u8 *pk)
{
	u32 i;
	for (i = 0; i < 20; i++) {
		if (tp_irq(t)) {
			t->edges += (u32)tp_edge();
			IO(EINT + 0x040) = EINT9;
			return !report((struct spi_st *)t->spi, pk) && pk[0] == 0xa3 && !pk[1];
		}
		udelay(5000);
	}
	return 0;
}

/* tries try .. end - 1: 0 = touch reset, 1 = reset inside the panel init. 0 = touch runs, else why not (SPI is off again then) */
static const char *tp_up(struct tpst *t, u32 try, u32 end)
{
	struct spi_st *z = (struct spi_st *)t->spi;
	const u8 *fw = t->fw;
	const struct blk *b = (const struct blk *)(fw + FW_MAX);
	u8 pk[72];
	char msg[96];
	const char *r = 0;
	for (; try < end && !r; try++) {              /* second try: reset inside the panel init, as Android does */
		memset(z, 0, sizeof(*z));
		z->div = TP_DIV;
		z->force = z->quiet = 1;
		spi_on(z);
		tp_edge_on();
		if (!try) {
			tp_reset();
			udelay(10000);
#ifdef TOUCH_PORT
		} else {
			spi_off(z);
			r = "firmware did not start";
			break;
		}
#else
		} else if (panel_init(z, msg))
			r = "display helpers not found";
#endif
		if (!r)
			r = fw_upload(z, fw, b, msg);
		if (r && !try) {                      /* phone 2026-12-26: "spi error (upload)", 1 start of 14, and no touch until a restart. Once more, without DMA */
			lk_printf("[Morpheus] touch: %s, status %x %x: again without DMA\n", r, z->st0, z->st1);
			spi_off(z);
			memset(z, 0, sizeof(*z));
			z->div = TP_DIV;
			z->force = z->quiet = z->pio = 1;
			spi_on(z);
			tp_edge_on();
			tp_reset();
			udelay(10000);
			r = fw_upload(z, fw, b, msg);
		}
		if (!r) {
			t->pinit = try;
			t->edges = t->lows = t->lowt = t->lowbad = 0;
			t->first = tp_first(t, pk);
			return 0;
		}
		spi_off(z);
		if (try + 1 < end)
			r = 0;
	}
	return r;
}

/* load + start the firmware (MORPHEUS/TOUCH/ILITEK*.BIN; the card must be started). 0 = touch runs, else why not */
const char *tp_start(struct tpst *t)
{
#ifdef TOUCH_PORT
	struct spi_st *z = (struct spi_st *)t->spi;
#endif
	struct blk *b;
	u8 *text = 0, *fw;
	u32 size;
	const char *r = fw_read(&text, &size);
	if (r)
		return r;
	fw = malloc(FW_MAX + 8 * sizeof(struct blk));          /* + the block table; kept: tp_again() needs no card */
	if (!fw) {
		free(text);
		return "out of memory";
	}
	b = (struct blk *)(fw + FW_MAX);
	r = hex_parse(text, size, fw, b);
	free(text);
#ifdef TOUCH_PORT
	t->rw = fw[FW_INFO + 16] | (u32)fw[FW_INFO + 17] << 8;
	t->rh = fw[FW_INFO + 18] | (u32)fw[FW_INFO + 19] << 8;
	if (!r && (t->rw < 480 * 8 || t->rh < 480 * 8))
		r = "firmware is for another screen";
#else
	if (!r && ((fw[FW_INFO + 16] | fw[FW_INFO + 17] << 8) != 1080 * 8 || (fw[FW_INFO + 18] | fw[FW_INFO + 19] << 8) != 2460 * 8))
		r = "firmware is for another screen";
#endif
#ifdef TOUCH_PORT                       /* another phone: nothing is changed unless lk left the pins as SPI1 and an ILI7807 answers, twice */
	if (!r && (IO(GPIO + 0x340) & 0x00ffff00u) != 0x00111100u)
		r = "another touch chip (pins)";
	if (!r) {
		u32 id = 0, id2 = 1, k;
		u8 rx[5];
		static const u8 ion[4] = { 0x25, 0x62, 0x10, 0x18 }, ioff[4] = { 0x1b, 0x62, 0x10, 0x18 };
		memset(z, 0, sizeof(*z));
		z->div = TP_DIV;
		z->force = z->quiet = 1;
		spi_on(z);
		for (k = 0; k < 3 && (id >> 16 != 0x7807 || id != id2); k++) {
			if (ice_write(z, ion, 4))
				break;
			udelay(2000);
			if (ice_read32(z, 0x4009c, &id, rx) || ice_read32(z, 0x4009c, &id2, rx))
				id = 0;
			ice_write(z, ioff, 4);
		}
		spi_off(z);
		lk_printf("[Morpheus] touch chip id: %08x %08x\n", id, id2);
		if (id >> 16 != 0x7807 || id != id2)
			r = "another touch chip";
	}
#endif
	if (r) {
		free(fw);
		return r;
	}
	t->fw = fw;
	return tp_up(t, 0, 2);                  /* failed: the firmware stays in memory for tp_again() */
}

/* Touch stopped while Morpheus runs: only the chip starts again, the way that worked at the first start. The phone and the picture stay as they are */
const char *tp_again(struct tpst *t)
{
	if (!t->fw)
		return "no firmware in memory";
	spi_off((struct spi_st *)t->spi);
	return tp_up(t, (u32)t->pinit, (u32)t->pinit + 1);
}

/* does the chip answer? As ILITEK's Android driver asks (esd check: 82 00 00 00, the 2nd byte must be the ACK a3) */
int tp_ok(struct tpst *t)
{
	static const u8 tx[4] = { 0x82 };
	u8 rx[4] = { 0 };
	return !spi_xfer((struct spi_st *)t->spi, tx, rx, 4) && rx[1] == 0xa3;
}

void tp_stop(struct tpst *t)
{
	IO(EINT + 0x0c0) = EINT9;                       /* masked again: Android sets the pin up itself */
	IO(EINT + 0x040) = EINT9;
	spi_off((struct spi_st *)t->spi);
	free(t->fw);
	t->fw = 0;
}

/* 1 = finger at *x, *y (pixels), 0 = finger lifted, -1 = nothing new.
 * Report (phone 2026-12-17 + transsion_touch.ko): a3 00 | 5b . . . | per finger: x u16 BE, y u16 BE, pressure; all ff = none */
int tp_read(struct tpst *t, int *x, int *y)
{
	u8 pk[72];
	u32 rx, ry;
	int low;
	if (!tp_irq(t))
		return -1;
	low = !tp_edge();
	t->lowt = 0;
	if (tp_edge())
		t->edges++;
	else
		t->lows++;
	IO(EINT + 0x040) = EINT9;                       /* before the read: a new pulse during it must stay */
	if (report((struct spi_st *)t->spi, pk) || pk[0] != 0xa3 || (pk[2] != 0x5b && pk[2] != 0xff)) {
		if (low)
			t->lowbad++;                    /* nothing there: the level was no sign of a report */
		else
			t->bad++;
		return -1;
	}
	t->lowbad = 0;
	t->n++;
	memcpy(t->last, pk, sizeof(t->last));
	rx = pk[6] << 8 | pk[7];
	ry = pk[8] << 8 | pk[9];
	if (pk[2] == 0xff || (rx & ry) == 0xffff)
		return 0;
#ifdef TOUCH_PORT
	if (rx >= t->rw || ry >= t->rh) {
#else
	if (rx >= 1080 * 8 || ry >= 2460 * 8) {
#endif
		t->bad++;
		return -1;
	}
#ifdef PANEL_W
	*x = ((int)(rx * PANEL_W / t->rw) - (PANEL_W - SCR_W * 32 / 41) / 2) * 41 / 32;
	*y = (int)(ry * SCR_H / t->rh);
	if (*x < 0)
		*x = 0;
	if (*x >= SCR_W)
		*x = SCR_W - 1;
#elif defined(TOUCH_PORT)
	*x = (int)(rx * SCR_W / t->rw);
	*y = (int)(ry * SCR_H / t->rh);
#else
	*x = (int)(rx / 8);
	*y = (int)(ry / 8);
#endif
	return 1;
}
#endif

int touch_fb(const char *arg, char *msg)
{
	struct spi_st z = { 0 };
	int r;
	if (arg[0] == 'x' && (arg[1] == ' ' || !arg[1]))
		return touch_x(arg + 1, msg);
	if (!neq(arg, "peek ", 5) || !neq(arg, "poke ", 5))
		return touch_peek(arg + 5, arg[1] == 'o' && arg[2] == 'k', msg);
	if (!neq(arg, "load", 4) || !neq(arg, "read", 4))
		return touch_load(arg, msg);
	if (*arg && !streq(arg, "rst")) {
		snprintf(msg, 96, "usage: oem sd touch [rst | x ... | load | read [s]]");
		return 1;
	}
	snprintf(msg, 96, "pins 0x%08x, spi_sel 0x%08x, spi1 gate 0x%08x", IO(GPIO + 0x340), IO(TOPCK + 0x70),
		 IO(INFRA_AO + 0xac));
	fastboot_info(msg);
	spi_on(&z);
	r = try_id(&z, "1 plain", streq(arg, "rst"), 0, msg);
	if (r > 0)
		r = try_id(&z, "2 wakeup", 0, 1, msg);
	if (r > 0)
		r = try_id(&z, "3 reset+wakeup", 1, 1, msg);
	spi_off(&z);
	if (r < 0) {
		snprintf(msg, 96, "spi error: cmd %08x cfg1 %08x st0 %08x st1 %08x", IO(SPI1 + SPI_CMD), IO(SPI1 + SPI_CFG1),
			 z.st0, z.st1);
		return 1;
	}
	fastboot_info(r ? "no ILI7807 answer" : "ILI7807 found");
	return 0;
}
