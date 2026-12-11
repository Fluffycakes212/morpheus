#include <linux/module.h>
#include <linux/io.h>
/* read-only dump of msdc1 + its pads/clocks; refuses unless msdc1's clocks are on; always fails to load (no rmmod needed) */
static void dump(const char *tag, phys_addr_t pa, unsigned int len)
{
	void __iomem *b = ioremap(pa, len);
	unsigned int i;
	if (!b) return;
	for (i = 0; i < len; i += 16)
		pr_info("MSDCDUMP %s %08llx: %08x %08x %08x %08x\n", tag, (unsigned long long)(pa + i),
			readl(b + i), readl(b + i + 4), readl(b + i + 8), readl(b + i + 12));
	iounmap(b);
}
static int __init md_init(void)
{
	void __iomem *cg = ioremap(0x10001000, 0x100);
	u32 sta;
	if (!cg) return -ENOMEM;
	sta = readl(cg + 0x94);
	iounmap(cg);
	pr_info("MSDCDUMP infra cg sta %08x\n", sta);
	dump("topck", 0x10000080, 0x10);
	dump("gpio", 0x10005380, 0x20);
	dump("iocfg_rt", 0x11ea0000, 0x200);
	if (sta & ((1u << 4) | (1u << 16))) {
		pr_info("MSDCDUMP msdc1 clock gated, not reading it\n");
		return -EAGAIN;
	}
	dump("msdc", 0x11240000, 0x300);
	dump("top", 0x11ef0000, 0x80);
	return -EAGAIN;
}
module_init(md_init);
MODULE_LICENSE("GPL");
