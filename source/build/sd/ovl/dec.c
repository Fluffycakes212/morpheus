/* Decompressors for ROM zips (developer build, Update from a ROM zip): deflate (zip entries), xz / bzip2 / zstd
 * (payload.bin operations), zstd streams (*.img.zst in recovery zips). The code is the Linux kernel's (lib/zlib_inflate,
 * lib/xz, lib/decompress_bunzip2.c, lib/zstd 1.5), copied to build/sd/dec/ unchanged except the zstd memory helpers;
 * build/sd/dec/inc/ stands in for the kernel headers. Its own unit: nothing here sees ovl.h. Every buffer is bounded. */
#pragma clang diagnostic ignored "-Weverything"
#pragma clang diagnostic error "-Wimplicit-function-declaration"
#pragma clang diagnostic error "-Wimplicit-int"
#pragma clang diagnostic error "-Wincompatible-pointer-types"
#pragma clang diagnostic error "-Wint-conversion"
#define __KERNEL__ 1
#define XZ_DEC_SINGLE
#define XZ_DEC_ANY_CHECK
#define ZSTD_NO_INTRINSICS
#define STATIC static
#define PREBOOT
#include "../dec/inc/shim.h"
#include "../dec/crc32_tab.h"

/* the watchdog (about 30 s) is fed inside the unpackers: once per LZMA2 chunk, bzip2 piece, zstd block. One payload operation can be 64 MB */
#ifdef __x86_64__                       /* test_decoders.py counts them */
int dec_kicks;
void wdt_kick(void) { dec_kicks++; }
#else
void wdt_kick(void);
#endif
void *malloc(size_t n);
void free(void *p);
void *dec_alloc(size_t n) { return malloc(n); }
void dec_free(void *p) { if (p) free(p); }
void *dec_memmove(void *d, const void *s, size_t n)
{
	unsigned char *a = d;
	const unsigned char *b = s;
	if (a < b)
		while (n--)
			*a++ = *b++;
	else
		while (n--)
			a[n] = b[n];
	return d;
}
int dec_memcmp(const void *a, const void *b, size_t n)
{
	const unsigned char *x = a, *y = b;
	for (; n; n--, x++, y++)
		if (*x != *y)
			return *x - *y;
	return 0;
}
u32 crc32_le(u32 crc, const unsigned char *p, size_t n)
{
	while (n--)
		crc = crc_tab[(crc ^ *p++) & 0xff] ^ (crc >> 8);
	return crc;
}
/* zip / gzip CRC-32 of a piece, start with 0 */
u32 dec_crc32(u32 crc, const void *p, size_t n) { return ~crc32_le(~crc, p, n); }

/* ---- xz (one piece, all in memory) ---- */
#include "../dec/xz/xz_dec_stream.c"
#include "../dec/xz/xz_dec_lzma2.c"
long dec_xz(const void *in, size_t n, void *out, size_t cap)
{
	struct xz_dec *s = xz_dec_init(XZ_SINGLE, 0);
	struct xz_buf b = { in, 0, n, out, 0, cap };
	enum xz_ret r;
	if (!s)
		return -2;
	r = xz_dec_run(s, &b);
	if (r == XZ_UNSUPPORTED_CHECK)          /* CRC64 / SHA-256 check: not verified here (the payload has its own SHA-256) */
		r = xz_dec_run(s, &b);
	xz_dec_end(s);
	return r == XZ_STREAM_END ? (long)b.out_pos : -1;
}

/* ---- bzip2 (one piece) ---- */
static void bz_err(char *x) { (void)x; }
#define error bz_err
#include "../dec/decompress_bunzip2.c"
#undef error
long dec_bz2(const void *in, size_t n, void *out, size_t cap)
{
	struct bunzip_data *bd = 0;
	long got = 0;
	int i = start_bunzip(&bd, (unsigned char *)in, n, 0);
	while (!i) {
		wdt_kick();
		if ((size_t)got == cap) {               /* full: only the end may follow */
			unsigned char x;
			i = read_bunzip(bd, (char *)&x, 1);
			if (i > 0)
				i = -10;
			break;
		}
		i = read_bunzip(bd, (char *)out + got, cap - got < 0x10000 ? cap - got : 0x10000);
		if (i > 0) {
			got += i;
			i = 0;
		}
	}
	if (i == RETVAL_LAST_BLOCK && bd->headerCRC == bd->totalCRC)
		i = 0;
	else if (!i)
		i = -1;
	if (bd) {
		if (bd->dbuf)
			large_free(bd->dbuf);
		free(bd);
	}
	return i ? -1 : got;
}

/* ---- zstd ---- */
#include "../dec/xxhash.c"
#include "../dec/zstd/common/entropy_common.c"
#include "../dec/zstd/common/error_private.c"
#include "../dec/zstd/common/fse_decompress.c"
#include "../dec/zstd/common/zstd_common.c"
#include "../dec/zstd/decompress/huf_decompress.c"
#include "../dec/zstd/decompress/zstd_ddict.c"
#include "../dec/zstd/decompress/zstd_decompress.c"
#include "../dec/zstd/decompress/zstd_decompress_block.c"

#define ZWIN_MAX (1u << 27)             /* biggest window taken: 128 MB (zstd --long=27) */
struct zs { ZSTD_DStream *d; void *ws; };
static struct zs *zs_new(size_t win)
{
	struct zs *z = dec_alloc(sizeof(*z));
	size_t n = ZSTD_estimateDStreamSize(win);
	if (!z)
		return 0;
	z->ws = dec_alloc(n);
	z->d = z->ws ? ZSTD_initStaticDStream(z->ws, n) : 0;
	if (!z->d || ZSTD_isError(ZSTD_DCtx_setParameter(z->d, ZSTD_d_windowLogMax, 27))) {
		dec_free(z->ws);
		dec_free(z);
		return 0;
	}
	return z;
}
static void zs_end(struct zs *z)
{
	if (z) {
		dec_free(z->ws);
		dec_free(z);
	}
}
/* window size a zstd stream needs, from its first bytes (0 = not zstd / too big) */
static size_t zs_win(const void *p, size_t n)
{
	ZSTD_frameHeader h;
	if (ZSTD_getFrameHeader(&h, p, n) || h.windowSize > ZWIN_MAX)
		return 0;
	return h.windowSize < 1024 ? 1024 : (size_t)h.windowSize;
}
long dec_zstd(const void *in, size_t n, void *out, size_t cap)
{
	struct zs *z;
	ZSTD_inBuffer i = { in, n, 0 };
	ZSTD_outBuffer o = { out, cap, 0 };
	size_t w = zs_win(in, n), r = 1;
	if (!w || !(z = zs_new(w)))
		return -2;
	while (i.pos < i.size) {                /* stops on an error or when a call gets no further (output full) */
		size_t ip = i.pos, op = o.pos;
		r = ZSTD_decompressStream(z->d, &o, &i);
		if (ZSTD_isError(r) || (i.pos == ip && o.pos == op))
			break;
	}
	zs_end(z);
	return !ZSTD_isError(r) && !r && i.pos == i.size ? (long)o.pos : -1;
}

/* ---- deflate (zip entries) ---- */
#undef STATIC
#include "../dec/zlib/inftrees.c"
#include "../dec/zlib/inffast.c"
#include "../dec/zlib/inflate.c"

/* streams: kind 1 = raw deflate, 2 = zstd. ds_run: 0 = more, 1 = end of the stream, < 0 = damaged */
struct ds { int kind; z_stream z; struct zs *zs; };
void *ds_open(int kind, const void *head, size_t n)
{
	struct ds *s = dec_alloc(sizeof(*s));
	if (!s)
		return 0;
	memset(s, 0, sizeof(*s));
	s->kind = kind;
	if (kind == 1) {
		s->z.workspace = dec_alloc(zlib_inflate_workspacesize());
		if (!s->z.workspace || zlib_inflateInit2(&s->z, -MAX_WBITS) != Z_OK) {
			dec_free(s->z.workspace);
			dec_free(s);
			return 0;
		}
	} else {
		size_t w = zs_win(head, n);
		if (!w || !(s->zs = zs_new(w))) {
			dec_free(s);
			return 0;
		}
	}
	return s;
}
int ds_run(void *p, const unsigned char **in, size_t *inlen, unsigned char **out, size_t *outlen)
{
	struct ds *s = p;
	if (s->kind == 1) {
		int r;
		s->z.next_in = *in;
		s->z.avail_in = *inlen;
		s->z.next_out = *out;
		s->z.avail_out = *outlen;
		r = zlib_inflate(&s->z, Z_SYNC_FLUSH);
		*in = s->z.next_in;
		*inlen = s->z.avail_in;
		*out = s->z.next_out;
		*outlen = s->z.avail_out;
		return r == Z_STREAM_END ? 1 : r == Z_OK || r == Z_BUF_ERROR ? 0 : -1;
	} else {
		ZSTD_inBuffer i = { *in, *inlen, 0 };
		ZSTD_outBuffer o = { *out, *outlen, 0 };
		size_t r = ZSTD_decompressStream(s->zs->d, &o, &i);
		*in += i.pos;
		*inlen -= i.pos;
		*out += o.pos;
		*outlen -= o.pos;
		return ZSTD_isError(r) ? -1 : !r;
	}
}
void ds_close(void *p)
{
	struct ds *s = p;
	if (!s)
		return;
	if (s->kind == 1)
		dec_free(s->z.workspace);
	zs_end(s->zs);
	dec_free(s);
}
