/* SD card facts for the screens: CID product name (CMD10), FAT32 volume + free space. */
#include "ovl.h"

/* lk's mmc command: struct as stage 2 builds it (0x26938, 0x26b5c); type = index into lk's reply table 0x9e90c
 * (0 none, 2 R2, 8 R1b) */
struct mcmd { u32 op, arg, type, resp[4], tmo, retry; };
static int cmd(u32 op, u32 arg, u32 type, u32 *resp)
{
	struct mcmd c;
	int r;
	memset(&c, 0, sizeof(c));
	c.op = op; c.arg = arg; c.type = type; c.tmo = 0x64; c.retry = 5;
	r = mmc_cmd(emmc_host, &c);
	if (resp)
		memcpy(resp, c.resp, 16);
	return r;
}

/* CID product name (5 chars) into name[6]: deselect (CMD7 0), CMD10, select again. 0 ok. */
int card_name(char *name)
{
	u32 rca = *(u32 *)(emmc_card + 0x1c) << 16, r[4];
	int e, i;
	cmd(7, 0, 0, 0);
	e = cmd(10, rca, 2, r);
	cmd(7, rca, 8, 0);
	if (e)
		return e;
	name[0] = r[0] & 0xff;
	for (i = 1; i < 5; i++)
		name[i] = (r[1] >> (32 - 8 * i)) & 0xff;
	name[5] = 0;
	for (i = 0; i < 5; i++)
		if (name[i] < 32 || name[i] > 126)
			name[i] = '?';
	return 0;
}

static u32 le32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static u32 le16(const u8 *p) { return p[0] | p[1] << 8; }

/* FAT32 volume of partition 1 (or a whole-card FAT32). 0 ok, else a reason. */
const char *fat_open(struct fat *f, void *dev, u8 *sec)
{
	u32 lba = 0;
	memset(f, 0, sizeof(*f));
	if (bio_read(dev, sec, 0, 512) != 512)
		return "card read failed";
	if (le16(sec + 510) != 0xaa55)
		return "no partition table";
	if (sec[0x1c2] == 0x0b || sec[0x1c2] == 0x0c)
		lba = le32(sec + 0x1c6);
	else if (!(sec[0] == 0xeb && !neq(sec + 0x52, "FAT32", 5)))
		return "not FAT32";
	if (lba && bio_read(dev, sec, (u64)lba * 512, 512) != 512)
		return "card read failed";
	if (le16(sec + 11) != 512 || !sec[13] || neq(sec + 0x52, "FAT32", 5))
		return "not FAT32";
	f->lba = lba;
	f->spc = sec[13];
	f->fat = lba + le16(sec + 14);
	f->nfat = sec[16];
	f->fatsz = le32(sec + 0x24);
	f->data = f->fat + f->nfat * f->fatsz;
	f->root = le32(sec + 0x2c);
	f->nclus = (le32(sec + 0x20) - (f->data - lba)) / f->spc;
	f->fsinfo = lba + le16(sec + 0x30);
	memcpy(f->label, sec + 0x47, 11);
	return 0;
}

/* free clusters: FSInfo hint if valid, else count the FAT (~4 MB for 32 GB, under a second) */
u32 fat_free(struct fat *f, void *dev, u8 *buf, u32 bufsz)
{
	if (bio_read(dev, buf, (u64)f->fsinfo * 512, 512) == 512 && le32(buf) == 0x41615252 &&
	    le32(buf + 0x1e4) == 0x61417272 && le32(buf + 0x1e8) <= f->nclus)
		return le32(buf + 0x1e8);
	return fat_count(f, dev, buf, bufsz);
}

/* free clusters by counting the FAT */
u32 fat_count(struct fat *f, void *dev, u8 *buf, u32 bufsz)
{
	u32 n = 0, i, k, per = bufsz / 4, left = f->nclus + 2;
	u64 off = (u64)f->fat * 512;
	for (i = 0; left; i++) {
		k = left < per ? left : per;
		if (bio_read(dev, buf, off, (k * 4 + 511) & ~511u) <= 0)
			return 0xffffffffu;
		for (u32 j = (i == 0 ? 2 : 0); j < k; j++)
			n += (le32(buf + 4 * j) & 0x0fffffff) == 0;
		left -= k;
		off += (u64)k * 4;
	}
	return n;
}
