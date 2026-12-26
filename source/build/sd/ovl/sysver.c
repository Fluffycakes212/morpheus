/* The Android version of an installed ROM: ro.build.version.release in /system/build.prop, read out of its super (2.2, 2026-12-26).
 * The boot image's header can't be trusted: a generic kernel says 12 whatever ROM it belongs to (phone, ROM 2), and vbmeta_system of an extra ROM
 * can be a copy of Main's. Read only. Knows erofs (plain, or LZ4: the first piece of the file is enough) and ext4 (extents without a tree).
 * Anything it does not know = 0. Included by ui2.c. */
struct sv {
	void *dev;
	u32 nx;
	struct { u64 n, at; } x[32];            /* system_<slot>: pieces of super, in bytes */
	u8 b[8192], o[4096 + 64], ino[256];
};
#define SV_BS 4096u

static u32 sv16(const u8 *p) { return p[0] | (u32)p[1] << 8; }
static u32 sv32(const u8 *p) { return sv16(p) | sv16(p + 2) << 16; }
static u64 sv64(const u8 *p) { return sv32(p) | (u64)sv32(p + 4) << 32; }

static int sv_rd(struct sv *s, u64 off, void *o, u32 n)         /* n bytes of the system partition; 0 = right */
{
	u8 *d = o;
	u32 i;
	for (i = 0; i < s->nx && n; i++) {
		u32 k;
		if (off >= s->x[i].n) {
			off -= s->x[i].n;
			continue;
		}
		k = s->x[i].n - off < n ? (u32)(s->x[i].n - off) : n;
		if (bio_read(s->dev, d, s->x[i].at + off, k) != (long)k)
			return -1;
		d += k;
		n -= k;
		off = 0;
	}
	return n ? -1 : 0;
}

static int sv_super(struct sv *s, char slot)    /* LP metadata: where system_<slot> is */
{
	const u8 *m = s->b;
	u32 hs, po, pn, pe, xo, xn, xe, i, k;
	if (bio_read(s->dev, s->b, 12288, sizeof(s->b)) != (long)sizeof(s->b) || sv32(m) != 0x414c5030)
		return -1;
	hs = sv32(m + 8);
	po = sv32(m + 80), pn = sv32(m + 84), pe = sv32(m + 88);
	xo = sv32(m + 92), xn = sv32(m + 96), xe = sv32(m + 100);
	if (hs > 1024 || pe < 52 || pe > 256 || xe < 24 || xe > 256 || pn > 128 || xn > 1024 || po > sizeof(s->b) || xo > sizeof(s->b) ||
	    hs + po + pn * pe > sizeof(s->b) || hs + xo + xn * xe > sizeof(s->b))
		return -1;
	for (i = 0; i < pn; i++) {
		const u8 *p = m + hs + po + i * pe;
		u32 f, n;
		if (neq(p, "system_", 7) || p[7] != (u8)slot || p[8])
			continue;
		f = sv32(p + 40);
		n = sv32(p + 44);
		if (!n || n > 32 || f > xn || n > xn - f)
			return -1;
		for (k = 0; k < n; k++) {
			const u8 *x = m + hs + xo + (f + k) * xe;
			if (sv32(x + 8) || sv32(x + 20))        /* zeros, or another block device */
				return -1;
			s->x[k].n = sv64(x) * 512;
			s->x[k].at = sv64(x + 12) * 512;
		}
		s->nx = n;
		return 0;
	}
	return -1;
}

/* LZ4 block: up to cap bytes of output; a stream cut off by the end of the input is fine */
static u32 sv_lz4(const u8 *i, u32 n, u8 *o, u32 cap)
{
	const u8 *e = i + n;
	u32 q = 0;
	while (i < e) {
		u32 t = *i++, l = t >> 4, d, c;
		if (l == 15)
			do {
				if (i == e)
					return q;
				c = *i++;
				l += c;
			} while (c == 255);
		while (l && i < e && q < cap)
			o[q++] = *i++, l--;
		if (l || e - i < 2)
			return q;
		d = sv16(i);
		i += 2;
		if (!d || d > q)
			return q;
		l = (t & 15) + 4;
		if ((t & 15) == 15)
			do {
				if (i == e)
					return q;
				c = *i++;
				l += c;
			} while (c == 255);
		for (; l && q < cap; l--, q++)
			o[q] = o[q - d];
		if (l)
			return q;
	}
	return q;
}

/* ---- erofs: 4 KB blocks ---- */
struct sv_in { u64 at, size; u32 mode, lay, blk, body; };        /* body: header + xattrs */
static int ef_inode(struct sv *s, u32 meta, u64 nid, struct sv_in *n)
{
	u8 *h = s->ino;
	u32 f, x;
	n->at = (u64)meta * SV_BS + nid * 32;
	if (sv_rd(s, n->at, h, 64))
		return -1;
	f = sv16(h);
	n->lay = f >> 1 & 7;
	n->mode = sv16(h + 4) >> 12;
	n->size = f & 1 ? sv64(h + 8) : sv32(h + 8);
	n->blk = sv32(h + 16);
	x = sv16(h + 2);
	n->body = (f & 1 ? 64 : 32) + (x ? 12 + (x - 1) * 4 : 0);
	return 0;
}
static int ef_block(struct sv *s, const struct sv_in *n, u32 k, u32 *len)       /* block k of a file that is not packed -> s->b */
{
	u64 last = (n->size - 1) / SV_BS;
	*len = k < last ? SV_BS : (u32)(n->size - last * SV_BS);
	if (n->lay == 2 && k == last)
		return sv_rd(s, n->at + n->body, s->b, *len);
	return n->lay == 0 || n->lay == 2 ? sv_rd(s, ((u64)n->blk + k) * SV_BS, s->b, *len) : -1;
}
static int ef_find(struct sv *s, u32 meta, struct sv_in *n, const char *name)   /* n: a directory -> the entry */
{
	u32 k, i, len, cnt, l = slen(name);
	if (n->mode != 4 || !n->size || n->size > 1u << 20)
		return -1;
	for (k = 0; k <= (n->size - 1) / SV_BS; k++) {
		if (ef_block(s, n, k, &len))
			return -1;
		cnt = len < 12 ? 0 : sv16(s->b + 8) / 12;
		for (i = 0; i < cnt && i * 12 + 12 <= len; i++) {
			const u8 *d = s->b + i * 12;
			u32 a = sv16(d + 8), e = i + 1 < cnt && i * 12 + 24 <= len ? sv16(d + 20) : len;
			if (a + l <= e && e <= len && !neq(s->b + a, name, l) && (a + l == e || !s->b[a + l]))
				return ef_inode(s, meta, sv64(d), n);
		}
	}
	return -1;
}
static u32 ef_head(struct sv *s, const struct sv_in *n)         /* the first bytes of a file -> s->o */
{
	u32 len, adv, ini, tot, v, type, pblk, i;
	u64 at;
	u8 h[48];
	if (!n->size)
		return 0;
	if (n->lay == 0 || n->lay == 2) {
		if (ef_block(s, n, 0, &len))
			return 0;
		memcpy(s->o, s->b, len);
		return len;
	}
	if (n->lay != 1 && n->lay != 3)
		return 0;
	at = (n->at + n->body + 7) & ~7ull;
	if (sv_rd(s, at, h, 48) || (h[6] & 15) || h[7])         /* LZ4 and 4 KB pieces only; bit 7 = whole file in the packed inode */
		return 0;
	adv = sv16(h + 4);
	tot = (u32)((n->size + SV_BS - 1) / SV_BS);
	if (n->lay == 1) {
		type = sv16(h + 16) & 3;
		pblk = sv32(h + 20);
	} else {
		ini = ((32 - (u32)((at + 8) % 32)) / 4) & 7;
		v = sv16(h + 8);
		type = v >> 12 & 3;
		pblk = sv32(h + 8 + (!ini && (adv & 1) && tot >= 16 ? 28 : 4)) + !(adv & 2);
	}
	if (type == 2 || ((adv & 8) && tot == 1))               /* the only piece is behind the inode: not handled */
		return 0;
	if (sv_rd(s, (u64)pblk * SV_BS, s->b, sizeof(s->b)))
		return 0;
	if (!type) {
		len = n->size < SV_BS ? (u32)n->size : SV_BS;
		memcpy(s->o, s->b, len);
		return len;
	}
	for (i = 0; i < SV_BS && !s->b[i]; i++)                 /* the zeros are in front */
		;
	return sv_lz4(s->b + i, (adv & 2 ? (u32)sizeof(s->b) : SV_BS) - i, s->o, n->size < SV_BS ? (u32)n->size : SV_BS);
}

/* ---- ext4 ---- */
static int e4_inode(struct sv *s, const u8 *sb, u32 ino)
{
	u32 bs = 1024u << sv32(sb + 24), per = sv32(sb + 40), isz = sv16(sb + 88), ds = sv32(sb + 96) & 0x80 ? sv16(sb + 254) : 32;
	u8 g[64];
	u64 t;
	if (!per || !ino || isz < 128 || isz > 1024 || ds < 32 || ds > 64)
		return -1;
	if (sv_rd(s, (u64)(bs == 1024 ? 2 : 1) * bs + (u64)((ino - 1) / per) * ds, g, ds))
		return -1;
	t = sv32(g + 8) | (ds >= 64 ? (u64)sv32(g + 40) << 32 : 0);
	return sv_rd(s, t * bs + (u64)((ino - 1) % per) * isz, s->ino, 128);
}
static u32 e4_block(struct sv *s, u32 bs, u32 k)         /* block k of the inode in s->ino -> s->b; its size, 0 = none */
{
	const u8 *x = s->ino + 40;
	u32 i;
	if (!(sv32(s->ino + 32) & 0x80000) || sv16(x) != 0xf30a || sv16(x + 6) || sv16(x + 2) > 4)
		return 0;
	for (i = 0; i < sv16(x + 2); i++) {
		const u8 *e = x + 12 + 12 * i;
		u32 f = sv32(e), n = sv16(e + 4);
		if (k >= f && k < f + n && n <= 32768)
			return sv_rd(s, ((u64)sv16(e + 6) << 32 | sv32(e + 8)) * bs + (u64)(k - f) * bs, s->b, bs) ? 0 : bs;
	}
	return 0;
}
static int e4_find(struct sv *s, const u8 *sb, u32 bs, const char *name)
{
	u32 k, i, l = slen(name), n = sv32(s->ino + 4) / bs;
	for (k = 0; k < n && k < 256 && sv16(s->ino) >> 12 == 4; k++) {
		if (!e4_block(s, bs, k))
			return -1;
		for (i = 0; i + 8 <= bs;) {
			u32 r = sv16(s->b + i + 4);
			if (r < 8 || r > bs - i)
				break;
			if (sv32(s->b + i) && s->b[i + 6] == l && 8 + l <= r && !neq(s->b + i + 8, name, l))
				return e4_inode(s, sb, sv32(s->b + i));
			i += r;
		}
	}
	return -1;
}

/* "name=" at the start of a line of s->o: where its value starts, 0 = not there */
static u32 sv_prop(struct sv *s, u32 n, const char *p)
{
	u32 i, l = slen(p);
	for (i = 0; i + l < n; i++)
		if ((!i || s->o[i - 1] == '\n') && !neq(s->o + i, p, l))
			return i + l;
	return 0;
}
static u32 sv_num(struct sv *s, u32 *i, u32 n)
{
	u32 v = 0;
	for (; *i < n && s->o[*i] >= '0' && s->o[*i] <= '9' && v < 100000; (*i)++)
		v = v * 10 + (u32)(s->o[*i] - '0');
	return v;
}

/* version << 25 | (year - 2000) << 4 | month, as in a boot header; 0 = not known */
static u32 sys_ver(const char *super, char slot)
{
	struct sv *s = malloc(sizeof(*s));
	u32 n = 0, i, v = 0, r = 0;
	u8 sb[256];
	if (!s)
		return 0;
	memset(s, 0, sizeof(*s));
	s->dev = bio_open_by_label(super);
	if (!s->dev)
		goto out;
	if (sv_super(s, slot) || sv_rd(s, 1024, sb, sizeof(sb)))
		goto out;
	if (sv32(sb) == 0xe0f5e1e2 && sb[12] == 12) {
		struct sv_in in;
		u32 meta = sv32(sb + 40);
		if (!ef_inode(s, meta, sv16(sb + 14), &in) && !ef_find(s, meta, &in, "system") && !ef_find(s, meta, &in, "build.prop") && in.mode == 8)
			n = ef_head(s, &in);
	} else if (sv16(sb + 56) == 0xef53 && sv32(sb + 24) <= 2) {
		u32 bs = 1024u << sv32(sb + 24);
		if (!e4_inode(s, sb, 2) && !e4_find(s, sb, bs, "system") && !e4_find(s, sb, bs, "build.prop") && sv16(s->ino) >> 12 == 8) {
			n = sv32(s->ino + 4) < bs ? sv32(s->ino + 4) : bs;
			if (!e4_block(s, bs, 0))
				n = 0;
			memcpy(s->o, s->b, n);
		}
	}
	i = sv_prop(s, n, "ro.build.version.release=");
	if (!i)
		i = sv_prop(s, n, "ro.system.build.version.release=");
	if (i)
		v = sv_num(s, &i, n);
	if (v < 8 || v > 40)
		goto out;
	r = v << 25;
	i = sv_prop(s, n, "ro.build.version.security_patch=");
	if (i) {
		u32 y = sv_num(s, &i, n), m;
		i++;
		m = sv_num(s, &i, n);
		if (y >= 2015 && y < 2100 && m >= 1 && m <= 12)
			r |= (y - 2000) << 4 | m;
	}
out:
	if (s->dev)
		bio_close(s->dev);
	free(s);
	return r;
}
