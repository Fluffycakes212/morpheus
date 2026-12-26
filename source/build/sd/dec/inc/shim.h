/* Stand-ins for the kernel headers the decoders were written against (Linux lib/zstd, lib/xz, lib/zlib_inflate,
 * lib/decompress_bunzip2.c). Freestanding: no libc; memcpy / memset come from lk, the rest is here (dec.c). */
#ifndef DEC_SHIM_H
#define DEC_SHIM_H
typedef unsigned long size_t;
typedef long ptrdiff_t;
typedef long intptr_t;
typedef unsigned long uintptr_t;
typedef unsigned char uint8_t, u8, __u8;
typedef unsigned short uint16_t, u16, __u16;
typedef unsigned int uint32_t, u32, __u32;
typedef unsigned long long uint64_t, u64, __u64;
typedef signed char int8_t, s8;
typedef short int16_t, s16;
typedef int int32_t, s32;
typedef long long int64_t, s64;
typedef u16 __le16, __be16;
typedef u32 __le32, __be32;
typedef u64 __le64, __be64;
typedef _Bool bool;
#define true 1
#define false 0
#define NULL ((void *)0)
#define __LITTLE_ENDIAN 1234
#define offsetof(t, m) __builtin_offsetof(t, m)
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define noinline __attribute__((noinline))
#define __always_inline inline __attribute__((always_inline))
#define __maybe_unused __attribute__((unused))
#define __force
#define __pure __attribute__((pure))
#define fallthrough __attribute__((__fallthrough__))
#define EXPORT_SYMBOL(x)
#define EXPORT_SYMBOL_GPL(x)
#define MODULE_LICENSE(x)
#define MODULE_DESCRIPTION(x)
#define INIT
#define STATIC static
#define UINT_MAX 0xffffffffu
#define INT_MAX 0x7fffffff
#define SIZE_MAX (~(size_t)0)
#define CHAR_BIT 8
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define max_t(t, a, b) ((t)(a) > (t)(b) ? (t)(a) : (t)(b))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define BUILD_BUG_ON(c) _Static_assert(!(c), "BUILD_BUG_ON")
#define WARN_ON(x) (0)
#ifndef pr_debug
#define pr_debug(...) do { } while (0)
#endif
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
void *dec_memmove(void *d, const void *s, size_t n);
int dec_memcmp(const void *a, const void *b, size_t n);
void *dec_alloc(size_t n);
void dec_free(void *p);
#define memmove dec_memmove
#define memcmp dec_memcmp
#define kmalloc(n, f) dec_alloc(n)
#define vmalloc(n) dec_alloc(n)
#define kfree(p) dec_free(p)
#define vfree(p) dec_free(p)
#define GFP_KERNEL 0
#define EINVAL 22
#define ENOMEM 12
#define swab16(x) __builtin_bswap16(x)
#define swab32(x) __builtin_bswap32(x)
#define swab64(x) __builtin_bswap64(x)
static inline u16 get_unaligned_le16(const void *p) { const u8 *b = p; return b[0] | b[1] << 8; }
static inline u32 get_unaligned_le32(const void *p) { const u8 *b = p; return b[0] | b[1] << 8 | b[2] << 16 | (u32)b[3] << 24; }
static inline u32 get_unaligned_be32(const void *p) { const u8 *b = p; return (u32)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]; }
static inline u64 get_unaligned_le64(const void *p) { return get_unaligned_le32(p) | (u64)get_unaligned_le32((const u8 *)p + 4) << 32; }
static inline u64 get_unaligned_be64(const void *p) { return (u64)get_unaligned_be32(p) << 32 | get_unaligned_be32((const u8 *)p + 4); }
static inline void put_unaligned_be32(u32 v, void *p) { u8 *b = p; b[0] = v >> 24; b[1] = v >> 16; b[2] = v >> 8; b[3] = v; }
static inline void put_unaligned_be64(u64 v, void *p) { put_unaligned_be32(v >> 32, p); put_unaligned_be32(v, (u8 *)p + 4); }
static inline void put_unaligned_le16(u16 v, void *p) { u8 *b = p; b[0] = v; b[1] = v >> 8; }
static inline void put_unaligned_le32(u32 v, void *p) { u8 *b = p; b[0] = v; b[1] = v >> 8; b[2] = v >> 16; b[3] = v >> 24; }
static inline void put_unaligned_le64(u64 v, void *p) { put_unaligned_le32(v, p); put_unaligned_le32(v >> 32, (u8 *)p + 4); }
#define get_unaligned(p) ({ const struct __attribute__((packed)) { __typeof__(*(p)) v; } *_q = (const void *)(p); _q->v; })
#define put_unaligned(x, p) do { struct __attribute__((packed)) { __typeof__(*(p)) v; } *_q = (void *)(p); _q->v = (x); } while (0)
#define le32_to_cpup(p) get_unaligned_le32(p)
#define cpu_to_le32(x) (x)
#define le32_to_cpu(x) (x)
#endif
