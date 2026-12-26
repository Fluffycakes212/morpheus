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
	r = mmc_cmd(sd_host(), &c);
	if (resp)
		memcpy(resp, c.resp, 16);
	return r;
}

/* CID product name (5 chars) into name[6]: deselect (CMD7 0), CMD10, select again. 0 ok. */
int card_name(char *name)
{
	u32 rca = *(u32 *)(sd_card() + 0x1c) << 16, r[4];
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

#ifdef MORPHEUS_DEV
#define NOFS "not FAT32 or exFAT"
static u64 le64(const u8 *p) { return le32(p) | (u64)le32(p + 4) << 32; }

/* exFAT volume whose first sector (at lba) is in sec */
static const char *ex_open(struct fat *f, void *dev, u8 *sec, u32 lba)
{
	u32 c, k, i, j, n, bc = 0, bn = 0, steps;
	u64 len = le64(sec + 72);
	if (sec[108] != 9 || sec[109] > 16 || sec[110] != 1 || le16(sec + 510) != 0xaa55)
		return "exFAT type not supported";
	f->ex = 1;
	f->lba = lba;
	f->spc = 1u << sec[109];
	f->nfat = 1;
	f->fat = lba + le32(sec + 80);
	f->fatsz = le32(sec + 84);
	f->data = lba + le32(sec + 88);
	f->nclus = le32(sec + 92);
	f->root = le32(sec + 96);
	/* 32-bit LBAs, cluster numbers below 2^28, and everything inside the volume */
	if (!f->nclus || f->nclus >= 0x0ffffff0 || f->root < 2 || f->root >= f->nclus + 2 || lba + len > 0xffffffffull ||
	    le32(sec + 80) < 24 || f->fatsz < (f->nclus + 2 + 127) / 128 || (u64)le32(sec + 80) + f->fatsz > le32(sec + 88) ||
	    le32(sec + 88) + (u64)f->nclus * f->spc > len)
		return "exFAT: wrong sizes";
	for (c = f->root, steps = 0; c >= 2 && c < f->nclus + 2 && steps < 4096; steps++) {     /* root folder: bitmap, label */
		for (k = 0; k < f->spc; k++) {
			if (sd_io(dev, 0, sec, ((u64)f->data + (u64)(c - 2) * f->spc + k) * 512, 512) != 512)
				return "card read failed";
			for (i = 0; i < 512; i += 32) {
				if (sec[i] == 0)
					goto end;
				if (sec[i] == 0x81 && !(sec[i + 1] & 1)) {
					bc = le32(sec + i + 20);
					if (le64(sec + i + 24) < (f->nclus + 7) / 8)
						return "exFAT: wrong sizes";
				} else if (sec[i] == 0x83)
					for (j = 0; j < 11 && j < sec[i + 1]; j++)
						f->label[j] = le16(sec + i + 2 + 2 * j) < 0x7f ? (char)sec[i + 2 + 2 * j] : '?';
			}
		}
		if (sd_io(dev, 0, sec, ((u64)f->fat + c / 128) * 512, 512) != 512)
			return "card read failed";
		c = le32(sec + 4 * (c % 128));
	}
end:
	bn = ((f->nclus + 7) / 8 + f->spc * 512 - 1) / (f->spc * 512);
	if (bc < 2 || bc + bn > f->nclus + 2)
		return "exFAT: no cluster map";
	for (i = 0, n = 0xffffffffu; i + 1 < bn; i++) {         /* the map is read as one piece: is it one? */
		c = bc + i;
		if (c / 128 != n) {
			n = c / 128;
			if (sd_io(dev, 0, sec, ((u64)f->fat + n) * 512, 512) != 512)
				return "card read failed";
		}
		if (le32(sec + 4 * (c % 128)) != c + 1)
			return "exFAT type not supported";
	}
	f->bmp = f->data + (bc - 2) * f->spc;
	return 0;
}

static const char *fat_at(struct fat *f, void *dev, u8 *sec, u32 lba)
{
	memset(f, 0, sizeof(*f));
	if (sd_io(dev, 0, sec, (u64)lba * 512, 512) != 512)
		return "card read failed";
	if (!neq(sec + 3, "EXFAT   ", 8))
		return ex_open(f, dev, sec, lba);
	if (le16(sec + 11) != 512 || !sec[13] || neq(sec + 0x52, "FAT32", 5) || le16(sec + 510) != 0xaa55)
		return NOFS;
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

/* The card's first FAT32 or exFAT volume: the whole card, or a partition of either kind of table (MBR: 4, GPT: the first
 * 16). What is in the partition counts, not the type the table gives it. 0 ok, else why the first one was not taken. */
const char *fat_open(struct fat *f, void *dev, u8 *sec)
{
	u32 at[16], n = 0, i, k;
	const char *e, *why = 0;
	e = fat_at(f, dev, sec, 0);
	if (!e || f->ex || !streq(e, NOFS))
		return e;
	if (le16(sec + 510) != 0xaa55)
		return "no partition table";
	if (sec[0x1c2] == 0xee) {
		if (sd_io(dev, 0, sec, 512, 512) != 512)
			return "card read failed";
		if (neq(sec, "EFI PART", 8) || le64(sec + 72) != 2 || le32(sec + 84) != 128)
			return "no partition table";
		for (k = 0; k < 4; k++) {
			if (sd_io(dev, 0, sec, (2 + k) * 512, 512) != 512)
				return "card read failed";
			for (i = 0; i < 512; i += 128)
				if (le32(sec + i) && le64(sec + i + 32) && le64(sec + i + 32) <= 0xffffffffull)
					at[n++] = le32(sec + i + 32);
		}
	} else
		for (i = 0; i < 4; i++)
			if (sec[0x1be + 16 * i + 4] && le32(sec + 0x1be + 16 * i + 8))
				at[n++] = le32(sec + 0x1be + 16 * i + 8);
	for (i = 0; i < n; i++) {
		e = fat_at(f, dev, sec, at[i]);
		if (!e)
			return 0;
		if (!why || streq(why, NOFS))
			why = e;
	}
	return why ? why : NOFS;
}
#else
/* FAT32 volume of partition 1 (or a whole-card FAT32). 0 ok, else a reason. */
const char *fat_open(struct fat *f, void *dev, u8 *sec)
{
	u32 lba = 0;
	memset(f, 0, sizeof(*f));
	if (sd_io(dev, 0, sec, 0, 512) != 512)
		return "card read failed";
	if (le16(sec + 510) != 0xaa55)
		return "no partition table";
	if (sec[0x1c2] == 0x0b || sec[0x1c2] == 0x0c)
		lba = le32(sec + 0x1c6);
	else if (!(sec[0] == 0xeb && !neq(sec + 0x52, "FAT32", 5)))
		return "not FAT32";
	if (lba && sd_io(dev, 0, sec, (u64)lba * 512, 512) != 512)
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
#endif

/* free clusters: FSInfo hint if valid, else count the FAT (~4 MB for 32 GB, under a second) */
u32 fat_free(struct fat *f, void *dev, u8 *buf, u32 bufsz)
{
#ifdef MORPHEUS_DEV
	if (f->ex)
		return fat_count(f, dev, buf, bufsz);
#endif
	if (sd_io(dev, 0, buf, (u64)f->fsinfo * 512, 512) == 512 && le32(buf) == 0x41615252 &&
	    le32(buf + 0x1e4) == 0x61417272 && le32(buf + 0x1e8) <= f->nclus)
		return le32(buf + 0x1e8);
	return fat_count(f, dev, buf, bufsz);
}

/* free clusters by counting the FAT */
u32 fat_count(struct fat *f, void *dev, u8 *buf, u32 bufsz)
{
	u32 n = 0, i, k, per = bufsz / 4, left = f->nclus + 2;
	u64 off = (u64)f->fat * 512;
#ifdef MORPHEUS_DEV
	if (f->ex)
		return ex_count(f, dev, buf, bufsz);
#endif
	for (i = 0; left; i++) {
		k = left < per ? left : per;
		if (sd_io(dev, 0, buf, off, (k * 4 + 511) & ~511u) <= 0)
			return 0xffffffffu;
		for (u32 j = (i == 0 ? 2 : 0); j < k; j++)
			n += (le32(buf + 4 * j) & 0x0fffffff) == 0;
		left -= k;
		off += (u64)k * 4;
	}
	return n;
}
