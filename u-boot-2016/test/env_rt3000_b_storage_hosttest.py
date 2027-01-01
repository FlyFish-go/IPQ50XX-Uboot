#!/usr/bin/env python3
# Production B ENV save helper exercised against a bounded mock NAND partition.
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
src = (ROOT / "common/env_nand.c").read_text()

def c_function(signature):
    start = src.index(signature)
    brace = src.index("{", start)
    depth = 0
    for end in range(brace, len(src)):
        if src[end] == "{": depth += 1
        elif src[end] == "}":
            depth -= 1
            if depth == 0: return src[start:end + 1]
    raise AssertionError("unterminated function " + signature)

functions = "\n".join(c_function(x) for x in [
    "static int rt3_env_target(",
    "static int rt3_env_nand_read(",
    "static int rt3_env_nand_write(",
    "static int rt3_env_erase(",
    "int rt3_nand_env_tail_matches(",
    "static int rt3_nand_saveenv(",
])

c = r'''#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <h3c_ethaddr.h>
typedef unsigned char u_char;
typedef uint32_t u32;
typedef uint64_t u64;
typedef struct mtd_info { const char *name; uint64_t size; uint32_t erasesize, writesize; unsigned flags; } nand_info_t;
typedef struct { uint32_t flash_block_size; } qca_smem_flash_info_t;
#define CONFIG_TARGET_IPQ5018_H3C_RT3000_B 1
#define RT3_ENV_BOARD_LABEL "H3C HW-B"
#define CONFIG_NAND_FLASH_INFO_IDX 0
#define CONFIG_ENV_SIZE_MAX (256U << 10)
#define CONFIG_ENV_SIZE CONFIG_ENV_SIZE_MAX
#define CONFIG_ENV_RANGE board_env_range
#define CONFIG_ENV_OFFSET board_env_offset
#define ENV_SIZE (CONFIG_ENV_RANGE - sizeof(uint32_t))
#define ARCH_DMA_MINALIGN 64
#define MTD_WRITEABLE 0x80
#define SMEM_BOOT_QSPI_NAND_FLASH 9
#define ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
typedef struct { uint32_t crc; unsigned char data[CONFIG_ENV_SIZE_MAX-sizeof(uint32_t)]; } env_t;
typedef struct { loff_t offset, length; } nand_erase_options_t;
static unsigned char flash[0x8000000];
static nand_info_t nand_info[1];
qca_smem_flash_info_t qca_smem_flash_info = { 0x20000 };
static int nand_env_device = 0;
static loff_t board_env_offset = 0x480000, board_env_size = 0x80000, board_env_range = 0x40000;
static int bad_block, fail_alloc_at, alloc_calls, erase_calls, write_calls, read_calls, open_calls, close_calls;
static int fail_erase_call, fail_write_call, fail_read_call, fail_open;
static int window_open;
static unsigned old_flags;
static uint32_t crc32(uint32_t seed, const unsigned char *data, size_t len)
{ uint32_t c = ~seed; size_t i; int b; for(i=0;i<len;i++){ c ^= data[i]; for(b=0;b<8;b++) c=(c>>1)^((uint32_t)-(int)(c&1)&0xedb88320U); } return ~c; }
static void *memalign(size_t a,size_t n)
{ void *p=NULL; (void)a; alloc_calls++; if (fail_alloc_at && alloc_calls==fail_alloc_at) return NULL; if (posix_memalign(&p,64,n)) return NULL; return p; }
static int smem_getpart(const char *name,uint32_t *start,uint32_t *count)
{ if(strcmp(name,"0:APPSBLENV")) return -1; *start=36; *count=4; return 0; }
static int nand_block_isbad(nand_info_t *n,loff_t off)
{ (void)n; return bad_block && off==board_env_offset ? 1:0; }
static int nand_read(nand_info_t *n,loff_t off,size_t *len,u_char *out)
{ read_calls++; if(fail_read_call==read_calls) return -EIO; if(off<0 || (uint64_t)off+*len>n->size) return -EINVAL; memcpy(out,flash+off,*len); return 0; }
static int nand_write(nand_info_t *n,loff_t off,size_t *len,u_char *in)
{ write_calls++; if(off<0 || (uint64_t)off+*len>n->size) return -EINVAL; if(fail_write_call==write_calls){ size_t partial=*len>4096?4096:*len; memcpy(flash+off,in,partial); *len=partial; return -EIO; } memcpy(flash+off,in,*len); return 0; }
static int nand_erase_opts(nand_info_t *n,const nand_erase_options_t *o)
{ (void)n; erase_calls++; if(o->offset!=board_env_offset || o->length!=board_env_size) return -EINVAL; if(fail_erase_call==erase_calls){ memset(flash+o->offset,0xff,4096); return -EIO; } memset(flash+o->offset,0xff,o->length); return 0; }
static const char *export_payload="alpha=two";
static int env_export(env_t *e)
{ size_t n=strlen(export_payload); memset(e,0,CONFIG_ENV_SIZE); memcpy(e->data,export_payload,n); e->data[n]=0; e->data[n+1]=0; e->crc=crc32(0,e->data,ENV_SIZE); return 0; }
static int rt3_metadata_write_window_open(nand_info_t *n,const char *name,uint64_t off,uint64_t size)
{ open_calls++; if(fail_open || strcmp(name,"0:APPSBLENV") || n!=&nand_info[0] || (loff_t)off!=board_env_offset || (loff_t)size!=board_env_size) return -EROFS; old_flags=n->flags; n->flags|=MTD_WRITEABLE; window_open=1; return 0; }
static void rt3_fw_write_window_close(void)
{ close_calls++; if(window_open) nand_info[0].flags=old_flags; window_open=0; }
''' + functions + r'''
static void setup(void)
{ memset(flash,0x5a,sizeof(flash)); nand_info[0]=(nand_info_t){"nand0",sizeof(flash),0x20000,2048,0}; alloc_calls=erase_calls=write_calls=read_calls=open_calls=close_calls=0; fail_alloc_at=fail_erase_call=fail_write_call=fail_read_call=fail_open=bad_block=0; window_open=0; }
static int check_saved(void)
{ env_t *want=malloc(CONFIG_ENV_SIZE); unsigned char *old=malloc(board_env_size); int ok; env_export(want); memset(old,0x5a,board_env_size); ok=!memcmp(flash+board_env_offset,want,CONFIG_ENV_SIZE) && !memcmp(flash+board_env_offset+CONFIG_ENV_SIZE,old+CONFIG_ENV_SIZE,board_env_size-CONFIG_ENV_SIZE); free(old); free(want); return ok; }
int main(void)
{
 unsigned char old[0x80000]; int r;
 setup(); memcpy(old,flash+board_env_offset,sizeof(old));
 if(rt3_nand_env_tail_matches(flash+board_env_offset+CONFIG_ENV_SIZE,CONFIG_ENV_SIZE)) return 12;
 { unsigned char tail[CONFIG_ENV_SIZE]; memset(tail,0,sizeof(tail)); if(rt3_nand_env_tail_matches(tail,sizeof(tail))!=-EINVAL) return 13; if(rt3_nand_env_tail_matches(tail,sizeof(tail)-1)!=-EINVAL) return 14; }
 r=rt3_nand_saveenv(); if(r || !check_saved() || erase_calls!=1 || write_calls!=1 || read_calls!=4 || open_calls!=1 || close_calls!=1 || window_open || nand_info[0].flags) return 1;
 setup(); board_env_size=0x40000; if(!rt3_nand_saveenv() || erase_calls || open_calls) return 2; board_env_size=0x80000;
 setup(); board_env_offset=0x4c0000; if(!rt3_nand_saveenv() || erase_calls || open_calls) return 9; board_env_offset=0x480000;
 setup(); nand_info[0].size-=0x20000; if(!rt3_nand_saveenv() || erase_calls || open_calls) return 10;
 setup(); nand_info[0].writesize=4096; if(!rt3_nand_saveenv() || erase_calls || open_calls) return 11;
 setup(); bad_block=1; if(!rt3_nand_saveenv() || erase_calls || open_calls) return 3;
 setup(); fail_alloc_at=3; if(!rt3_nand_saveenv() || erase_calls || open_calls || memcmp(flash+board_env_offset,old,sizeof(old))) return 4;
 setup(); fail_open=1; if(!rt3_nand_saveenv() || erase_calls || window_open) return 5;
 setup(); memcpy(old,flash+board_env_offset,sizeof(old)); fail_erase_call=1; r=rt3_nand_saveenv(); if(!r || memcmp(flash+board_env_offset,old,sizeof(old)) || erase_calls!=2 || close_calls!=1) return 6;
 setup(); memcpy(old,flash+board_env_offset,sizeof(old)); fail_write_call=1; r=rt3_nand_saveenv(); if(!r || memcmp(flash+board_env_offset,old,sizeof(old)) || write_calls!=2 || erase_calls!=2) return 7;
 setup(); memcpy(old,flash+board_env_offset,sizeof(old)); fail_read_call=2; r=rt3_nand_saveenv(); if(!r || memcmp(flash+board_env_offset,old,sizeof(old)) || write_calls!=2 || erase_calls!=2) return 8;
 setup(); memcpy(old,flash+board_env_offset,sizeof(old)); export_payload="ethaddr=02:4e:58:30:00:01"; r=rt3_nand_saveenv(); if(r!=-EROFS || erase_calls || write_calls || open_calls || memcmp(flash+board_env_offset,old,sizeof(old))) return 15;
 setup(); memcpy(old,flash+board_env_offset,sizeof(old)); export_payload="eth1addr=02:4E:58:30:00:02"; r=rt3_nand_saveenv(); if(r!=-EROFS || erase_calls || write_calls || open_calls || memcmp(flash+board_env_offset,old,sizeof(old))) return 16;
 setup(); memcpy(old,flash+board_env_offset,sizeof(old)); export_payload="ethaddr=2:4e:58:30:0:1"; r=rt3_nand_saveenv(); if(r!=-EROFS || erase_calls || write_calls || open_calls || memcmp(flash+board_env_offset,old,sizeof(old))) return 17;
 setup(); memcpy(old,flash+board_env_offset,sizeof(old)); export_payload="ethaddr=00:11:22:33:44:55"; r=rt3_nand_saveenv(); if(r!=-EROFS || erase_calls || write_calls || open_calls || memcmp(flash+board_env_offset,old,sizeof(old))) return 18;
 setup(); memcpy(old,flash+board_env_offset,sizeof(old)); export_payload="eth1addr=00:11:22:33:44:56"; r=rt3_nand_saveenv(); if(r!=-EROFS || erase_calls || write_calls || open_calls || memcmp(flash+board_env_offset,old,sizeof(old))) return 19;
 export_payload="alpha=two";
 puts("ENV_STORAGE_PASS: OEM 256KiB CRC image + preserved 256KiB tail, exact 512KiB APPSBLENV, tail matcher, fixed geometry/offset, badblock/alloc/open guards, rollback on erase/write/readback failure");
 return 0;
}
'''
with tempfile.TemporaryDirectory(prefix="rt3-env-storage-") as td:
    cfile=pathlib.Path(td)/"test.c"; exe=pathlib.Path(td)/"test"
    cfile.write_text(c)
    subprocess.run(["gcc","-std=gnu99","-Wall","-Wextra","-Werror","-Wno-unused-function","-Wno-sign-compare","-idirafter",str(ROOT/"include"),str(cfile),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)

# Also exercise the non-H3C nand_saveenv()/writeenv()/readenv() path for
# placeholder/rescue MAC persistence blocking and CONFIG_ENV_RANGE boundaries.
gen_functions = "\n".join(c_function(x) for x in [
    "static int writeenv(",
    "static int erase_and_write_env(",
    "int nand_saveenv(",
])
gen_read_start = src.index("#else\nstatic int readenv(") + len("#else\n")
gen_read_brace = src.index("{", gen_read_start)
depth = 0
for gen_read_end in range(gen_read_brace, len(src)):
    if src[gen_read_end] == "{": depth += 1
    elif src[gen_read_end] == "}":
        depth -= 1
        if depth == 0: break
gen_functions += "\n" + src[gen_read_start:gen_read_end + 1]

gen_c = r"""#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <h3c_ethaddr.h>
typedef unsigned char u_char;
typedef uint32_t u32;
typedef uint64_t u64;
typedef struct mtd_info { const char *name; uint64_t size; uint32_t erasesize, writesize; unsigned flags; } nand_info_t;
typedef struct { uint64_t offset, length; } nand_erase_options_t;
#define ARCH_DMA_MINALIGN 64
#define CONFIG_ENV_SIZE_MAX (256U << 10)
#define CONFIG_ENV_SIZE CONFIG_ENV_SIZE_MAX
#define CONFIG_ENV_RANGE board_env_range
#define CONFIG_ENV_OFFSET board_env_offset
#define ENV_HEADER_SIZE sizeof(uint32_t)
#define ENV_SIZE (CONFIG_ENV_RANGE - ENV_HEADER_SIZE)
#define RT3_ENV_BOARD_LABEL "IPQ5018"
#define min(a, b) ((a) < (b) ? (a) : (b))
typedef struct { uint32_t crc; unsigned char data[CONFIG_ENV_SIZE_MAX - ENV_HEADER_SIZE]; } env_t;
struct env_location { const char *name; nand_erase_options_t erase_opts; };
static int nand_env_device = 0;
static loff_t board_env_offset = 0x480000;
static loff_t board_env_size = 0x80000;
static loff_t board_env_range = CONFIG_ENV_SIZE;
static unsigned char flash[0x600000];
static nand_info_t nand_info[1] = { { "nand0", sizeof(flash), 0x20000, 2048, 0 } };
static int erase_calls, write_calls;
static const char *export_payload = "ethaddr=10:9f:4f:ca:a5:10";
static void *memalign(size_t a, size_t n) { void *p = NULL; return posix_memalign(&p, a < sizeof(void *) ? sizeof(void *) : a, n) ? NULL : p; }
static uint32_t crc32(uint32_t c, const unsigned char *p, size_t n)
{ c = ~c; for (size_t i = 0; i < n; i++) { c ^= p[i]; for (int b = 0; b < 8; b++) c = (c >> 1) ^ (0xedb88320U & -(c & 1)); } return ~c; }
static int nand_block_isbad(nand_info_t *n, loff_t o) { (void)n; (void)o; return 0; }
static int nand_erase_opts(nand_info_t *n, const nand_erase_options_t *o)
{ erase_calls++; if (o->offset + o->length > n->size) return -1; memset(flash + o->offset, 0xff, o->length); return 0; }
static int nand_write(nand_info_t *n, loff_t o, size_t *l, u_char *b)
{ write_calls++; if (o + *l > n->size) return -1; memcpy(flash + o, b, *l); return 0; }
static int nand_read_skip_bad(nand_info_t *n, loff_t o, size_t *l, size_t *actual, loff_t lim, u_char *b)
{ (void)actual; (void)lim; if (o + *l > n->size) return -1; memcpy(b, flash + o, *l); return 0; }
static int env_export(env_t *e)
{ size_t n = strlen(export_payload); memset(e, 0, sizeof(*e)); memcpy(e->data, export_payload, n); e->data[n] = 0; e->data[n + 1] = 0; e->crc = crc32(0, e->data, ENV_SIZE); return 0; }
""" + gen_functions + r"""
static void reset_gen(void) { memset(flash, 0x5a, sizeof(flash)); erase_calls = write_calls = 0; board_env_size = 0x80000; board_env_range = CONFIG_ENV_SIZE; export_payload = "ethaddr=10:9f:4f:ca:a5:10"; }
int main(void)
{
    u_char rbuf[CONFIG_ENV_SIZE];
    int r;

    /* 1. Reject placeholder and rescue-temp MACs on generic NAND saveenv. */
    reset_gen(); export_payload = "ethaddr=00:11:22:33:44:55";
    r = nand_saveenv(); if (r != -EROFS || erase_calls || write_calls) return 21;
    reset_gen(); export_payload = "eth1addr=00:11:22:33:44:56";
    r = nand_saveenv(); if (r != -EROFS || erase_calls || write_calls) return 22;
    reset_gen(); export_payload = "ethaddr=02:4e:58:30:00:01";
    r = nand_saveenv(); if (r != -EROFS || erase_calls || write_calls) return 23;
    reset_gen(); export_payload = "eth1addr=02:4E:58:30:00:02";
    r = nand_saveenv(); if (r != -EROFS || erase_calls || write_calls) return 24;

    /* 2. Valid CONFIG_ENV_RANGE sizes: 256 KiB, 64 KiB, and 192 KiB (non-block multiple). */
    reset_gen(); board_env_range = 256U << 10;
    if (nand_saveenv() != 0 || readenv(board_env_offset, rbuf) != 0) return 25;
    if (memcmp(rbuf + ENV_HEADER_SIZE, export_payload, strlen(export_payload))) return 26;

    reset_gen(); board_env_range = 64U << 10;
    if (nand_saveenv() != 0 || readenv(board_env_offset, rbuf) != 0) return 27;
    if (memcmp(rbuf + ENV_HEADER_SIZE, export_payload, strlen(export_payload))) return 28;

    reset_gen(); board_env_range = 192U << 10;
    if (nand_saveenv() != 0 || readenv(board_env_offset, rbuf) != 0) return 29;
    if (memcmp(rbuf + ENV_HEADER_SIZE, export_payload, strlen(export_payload))) return 30;

    /* 3. Invalid CONFIG_ENV_RANGE values fail cleanly with zero flash writes. */
    reset_gen(); board_env_range = 0;
    if (nand_saveenv() == 0 || erase_calls || write_calls || readenv(board_env_offset, rbuf) == 0) return 31;
    reset_gen(); board_env_range = ENV_HEADER_SIZE;
    if (nand_saveenv() == 0 || erase_calls || write_calls || readenv(board_env_offset, rbuf) == 0) return 32;
    reset_gen(); board_env_range = CONFIG_ENV_SIZE + 4096;
    if (nand_saveenv() == 0 || erase_calls || write_calls || readenv(board_env_offset, rbuf) == 0) return 33;
    reset_gen(); board_env_size = 0x20000; board_env_range = 0x40000;
    if (nand_saveenv() == 0 || erase_calls || write_calls || readenv(board_env_offset, rbuf) == 0) return 34;

    puts("ENV_GENERIC_NAND_STORAGE_PASS: placeholder/rescue MAC guards + ENV_RANGE bounds");
    return 0;
}
"""
with tempfile.TemporaryDirectory(prefix="gen-env-storage-") as td:
    cfile = pathlib.Path(td) / "gen_test.c"; exe = pathlib.Path(td) / "gen_test"
    cfile.write_text(gen_c)
    subprocess.run(["gcc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-sign-compare", "-idirafter", str(ROOT / "include"), str(cfile), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

print("ENV_STORAGE_SOURCE_PASS")
