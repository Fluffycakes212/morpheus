#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int64_t s64;
typedef u16 __le16; typedef u32 __le32; typedef u64 __le64; typedef u64 sector_t; typedef u16 wchar_k;
#define __packed __attribute__((packed))
#define __init
#define __setup(a,b) int (*setup_##b)(char*)=b;
typedef struct { u8 b[16]; } efi_guid_t;
#define EFI_GUID(a,b,c,d0,d1,d2,d3,d4,d5,d6,d7) ((efi_guid_t){{(a)&255,((a)>>8)&255,((a)>>16)&255,((a)>>24)&255,(b)&255,((b)>>8)&255,(c)&255,((c)>>8)&255,d0,d1,d2,d3,d4,d5,d6,d7}})
static int efi_guidcmp(efi_guid_t a, efi_guid_t b){return memcmp(&a,&b,16);}
static char *efi_guid_to_str(efi_guid_t *g,char *o){o[0]=0;return o;}
#define NULL_GUID EFI_GUID(0,0,0,0,0,0,0,0,0,0,0)
#define le16_to_cpu(x) (x)
#define le32_to_cpu(x) (x)
#define le64_to_cpu(x) (x)
#define cpu_to_le32(x) (x)
#define pr_debug(...) do{}while(0)
#define pr_warn(...) printf("  kernel: " __VA_ARGS__)
#define GFP_KERNEL 0
#define kmalloc(n,f) malloc(n)
#define kzalloc(n,f) calloc(1,n)
#define kfree free
#define KMALLOC_MAX_SIZE (4096UL*1024)
#define PAGE_SIZE 4096
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define min(a,b) ((a)<(b)?(a):(b))
#define min_t(t,a,b) ((t)(a)<(t)(b)?(t)(a):(t)(b))
#define ADDPART_FLAG_RAID 1
static size_t strlcat_(char*d,const char*s,size_t n){return 0;}
#define strlcat strlcat_
static int isprint_(int c){return c>=32&&c<127;}
#define isprint isprint_
struct inode{u64 i_size;};
static u64 div_u64(u64 a,u32 b){return a/b;} struct block_device{struct inode*bd_inode;};
static u64 i_size_read(struct inode*i){return i->i_size;}
static unsigned bdev_logical_block_size(struct block_device*b){return 4096;}
struct partition_meta_info{char uuid[37];char volname[64];};
struct parsed_partitions{struct block_device*bdev;int limit;char*pp_buf;struct{sector_t from,size;int flags;int has_info;struct partition_meta_info info;}parts[256];};
typedef struct{void*v;}Sector;
static u8 *P,*K; static u64 NB;           /* head = first 34 blocks, tail = last 9 blocks */
static void*read_part_sector(struct parsed_partitions*s,sector_t n,Sector*p){
  u64 b=n/8; static u8 z[512]; if(b<34)return P+n*512; if(b>=NB-9&&b<NB)return K+(n-(NB-9)*8)*512; return b<NB?z:NULL;}
static void put_dev_sector(Sector s){}
static void put_partition(struct parsed_partitions*s,int n,sector_t f,sector_t z){s->parts[n].from=f;s->parts[n].size=z;}
static u32 crc32(u32 c,const void*v,size_t n){const u8*p=v;while(n--){c^=*p++;for(int i=0;i<8;i++)c=(c>>1)^(0xEDB88320&-(c&1));}return c;}
