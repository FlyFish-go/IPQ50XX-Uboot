#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# 1. Pure header logic: NX30 family (A/B/C/D) and NX54 profile
cc -std=c11 -Wall -Wextra -Werror -idirafter include \
	test/oemdata_restore_hosttest.c -o "$tmp/oemdata-nx30"
"$tmp/oemdata-nx30"

cc -std=c11 -Wall -Wextra -Werror -DCONFIG_H3C_LAYOUT_NX54 -idirafter include \
	test/oemdata_restore_hosttest.c -o "$tmp/oemdata-nx54"
"$tmp/oemdata-nx54"
cc -std=c99 -Wall -Wextra -Werror -idirafter include \
	test/nx30_d_qpic_window_hosttest.c -o "$tmp/qpic-win-non-d"
"$tmp/qpic-win-non-d"
cc -std=c99 -Wall -Wextra -Werror -DCONFIG_TARGET_IPQ5018_H3C_HW_D=1 -idirafter include \
	test/nx30_d_qpic_window_hosttest.c -o "$tmp/qpic-win-d"
"$tmp/qpic-win-d"

# 2. Real QPIC OEM write window + real failsafe OEM restore flow across A/B/C/D/NX54
python3 - "$PWD" "$tmp" <<'PYEOF'
import subprocess
import sys
from pathlib import Path

root = Path(sys.argv[1])
out = Path(sys.argv[2])

qpic_src = (root / "drivers/mtd/nand/qpic_nand.c").read_text()
failsafe_src = (root / "board/qca/arm/common/failsafe.c").read_text()

def extract_ifdef_block(src: str, marker: str) -> str:
    start = src.index(marker)
    depth = 0
    pos = start
    while True:
        eol = src.index("\n", pos)
        line = src[pos:eol].lstrip()
        if line.startswith(("#if", "#ifdef", "#ifndef")):
            depth += 1
        elif line.startswith("#endif"):
            depth -= 1
            if depth == 0:
                return src[start:eol + 1]
        pos = eol + 1

def extract_func(src: str, sig: str) -> str:
    a = src.index(sig)
    b = src.index("{", a)
    d = 0
    for e in range(b, len(src)):
        if src[e] == "{":
            d += 1
        elif src[e] == "}":
            d -= 1
            if d == 0:
                return src[a:e + 1]
    raise RuntimeError(f"unclosed function {sig}")

qpic_window_block = extract_ifdef_block(
    qpic_src,
    "#ifdef CONFIG_H3C_IPQ5018_COMMON\n/* Closed by default"
)
qpic_d_open = extract_func(qpic_src, "int nx30_d_qpic_write_window_open(")
qpic_d_close = extract_func(qpic_src, "void nx30_d_qpic_write_window_close(")
qpic_d_close_err = extract_func(qpic_src, "int nx30_d_qpic_write_window_close_error(")
qpic_d_allows = extract_func(qpic_src, "int nx30_d_qpic_write_window_allows(")
qpic_close_status = extract_func(qpic_src, "int rt3_fw_write_window_close_status(")

fs_start = failsafe_src.index("static struct {\n\tint valid;\n\tconst struct oemdata_part *part;")
fs_end = failsafe_src.index("\n#endif\n\n#ifndef CONFIG_H3C_IPQ5018_COMMON", fs_start)
failsafe_oemdata_block = failsafe_src[fs_start:fs_end]

harness = r'''
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/types.h>
#define RT3_TEST_NAND_H 1

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef unsigned long ulong;

#define CONFIG_H3C_IPQ5018_COMMON 1
#define CONFIG_NAND_FLASH_INFO_IDX 0
#define CONFIG_QPIC_NAND_NAND_INFO_IDX 0
#define MTD_NANDFLASH 4
#define MTD_WRITEABLE 0x400U
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define FLASH_SPI_NAND_BLK_PROCT_ENABLE 0x7c

#define EUCLEAN 117
#define EBADMSG 74

#define RET_SUCCESS 0
#define RET_FAILURE (-1)
#define RET_WRONG_FW_TYPE (-2)
#define RET_FILE_TOO_BIG (-3)
#define RET_PART_NOT_FOUND (-4)
#define RET_UPLOAD_ID_MISMATCH (-5)
#define RETURN_IF_NAND_FLASH_NOT_FOUND do {} while (0)

#define ERASE 0x20000U
#define PAGE 0x800U
#define NAND_SIZE 0x08000000ULL
#define NBLOCKS (NAND_SIZE / ERASE)

struct mtd_info {
	u64 size;
	u32 erasesize, writesize, oobsize, flags, type;
	unsigned int ecc_strength;
};
typedef struct mtd_info nand_info_t;

struct erase_info {
	struct mtd_info *mtd;
	loff_t addr;
	uint64_t len;
};

#include <asm/arch-qca-common/smem.h>

nand_info_t nand_info[2];
qca_smem_flash_info_t qca_smem_flash_info;
loff_t board_env_offset = 0x480000, board_env_size = 0x80000;
static int rt3_flash_reboot_lock;
static char info[512];
static unsigned int spi_nand_id;
static unsigned char raw_smem[sizeof(u32) * 4 + 32 * 28];

static size_t strlcpy(char *dst, const char *src, size_t size)
{
	size_t n = strlen(src);
	if (size) {
		size_t c = n >= size ? size - 1 : n;
		memcpy(dst, src, c);
		dst[c] = '\0';
	}
	return n;
}

uint32_t crc32(uint32_t c, const unsigned char *d, size_t n)
{
	size_t i;
	c = ~c;
	for (i = 0; i < n; i++) {
		int b;
		c ^= d[i];
		for (b = 0; b < 8; b++)
			c = (c >> 1) ^ (0xedb88320U & -(int)(c & 1));
	}
	return ~c;
}

unsigned int is_spi_nand_available(void) { return spi_nand_id; }
uint32_t get_nand_block_size(uint8_t id) { return nand_info[id].erasesize; }
const void *get_smem_ptable_addr(void) { return raw_smem; }

static int rt3_flash_reboot_required(void) { return rt3_flash_reboot_lock; }

static void handle_wrong_fw_type(const char *s) { snprintf(info, sizeof(info), "wrong:%s", s); }
static void handle_file_too_big(const char *t, ulong sz, const char *n, u64 max)
{ snprintf(info, sizeof(info), "big:%s:%s:%lu>%llu", t, n, sz, (unsigned long long)max); }
static void handle_part_not_found(const char *n) { snprintf(info, sizeof(info), "nopart:%s", n); }

#include <rt3000_b_layout.h>
#include <rt3000_b_fw_core.h>
#include <ubi_trimffs.h>
#include <h3c_layout_profile.h>

#define RT3_FW_HOST_TEST 1

#include "../lib/rt3000_b_layout.c"
#include "../failsafe/modules/firmware_rt3000_b_core.c"

static struct rt3_smem_table *T(void) { return (struct rt3_smem_table *)raw_smem; }

static const char *smem_override_name;
static int smem_override_mode; /* 0=off, 1=override values, 2=force absent, 3=force present */
static u32 smem_override_start, smem_override_size;
static int smem_mutate_on_getpart;

int smem_getpart(char *name, u32 *start, u32 *count)
{
	unsigned int i;
	if (smem_override_name && !strcmp(name, smem_override_name)) {
		if (smem_override_mode == 2)
			return -1;
		if (smem_override_mode == 3) {
			*start = smem_override_start;
			*count = smem_override_size;
			return 0;
		}
	}
	for (i = 0; i < T()->len; i++) {
		if (!strcmp(T()->parts[i].name, name)) {
			*start = T()->parts[i].start;
			*count = T()->parts[i].size;
			if (smem_override_name && !strcmp(name, smem_override_name) &&
			    smem_override_mode == 1) {
				*start = smem_override_start;
				*count = smem_override_size;
			}
			if (smem_mutate_on_getpart) {
				T()->parts[0].attr ^= 0x01000000U;
				smem_mutate_on_getpart = 0;
			}
			return 0;
		}
	}
	return -1;
}

static int getpart_offset_size(char *name, u32 *off, u32 *size)
{
	u32 s = 0, c = 0;
	if (smem_getpart(name, &s, &c))
		return -1;
	*off = s * ERASE;
	*size = c * ERASE;
	return 0;
}

#ifdef CONFIG_H3C_QPIC_EXACT_WRITE_WINDOW
#define NX30_D_WINDOW_HOST_TEST 1
#include <nx30_d_qpic_window_core.h>
#include <nx30_d_protect_core.h>

static unsigned int mock_ecc_allowed = 1;
static unsigned int mock_ecc_select_ok = 1;
static unsigned int mock_protect_val = 0x7c;
static unsigned int mock_protect_gets, mock_protect_sets;
static int mock_protect_set_fail_next;
static int mock_protect_restore_fail;

static int h3c_nand_ecc_select_mode(unsigned int bits)
{
	if (!mock_ecc_select_ok)
		return -EIO;
	nand_info[0].ecc_strength = bits;
	return 0;
}

static int h3c_nand_ecc_write_allowed(struct mtd_info *mtd, u64 off, u64 size)
{
	(void)mtd; (void)off; (void)size;
	return mock_ecc_allowed ? 1 : 0;
}

static unsigned int h3c_hyb_window_ecc(struct mtd_info *mtd)
{
	return mtd->ecc_strength;
}

static struct {
	struct mtd_info *mtd;
	u32 old_flags;
	struct nx30_d_qpic_window_core core;
	struct nx30_d_protect_state protection;
} nx30_d_nand_window;
static int nx30_d_window_close_error;

static int nx30_d_protect_get(void *context, unsigned int *value)
{
	(void)context;
	mock_protect_gets++;
	*value = mock_protect_val;
	return 0;
}

static int nx30_d_protect_set(void *context, unsigned int value)
{
	(void)context;
	mock_protect_sets++;
	if (mock_protect_set_fail_next) {
		mock_protect_set_fail_next = 0;
		return -EIO;
	}
	if (mock_protect_restore_fail && value == 0x7c)
		return -EIO;
	mock_protect_val = value;
	return 0;
}

int nx30_d_qpic_write_window_open(struct mtd_info *mtd, u64 offset, u64 size,
				  unsigned int ecc_bits);
void nx30_d_qpic_write_window_close(void);
int nx30_d_qpic_write_window_close_error(void);
int nx30_d_qpic_write_window_allows(struct mtd_info *mtd, u64 offset, u64 size);
#endif

''' + qpic_window_block + r'''

#ifdef CONFIG_H3C_QPIC_EXACT_WRITE_WINDOW
''' + qpic_d_open + "\n" + qpic_d_close + "\n" + qpic_d_close_err + "\n" + qpic_d_allows + r'''
#endif

''' + qpic_close_status + r'''

static uint8_t *sim_nand;
static int8_t sim_bad[NBLOCKS]; /* 0=good, 1=bad, <0=errno */
static int sim_bad_err_after_calls;
static int sim_bad_err_code;
static int sim_erase_calls;
static int sim_write_calls;
static int sim_read_calls;
static loff_t sim_tamper_read_off = -1;

static int sim_active_window_check(struct mtd_info *mtd, u64 off, u64 len)
{
#ifdef CONFIG_H3C_QPIC_EXACT_WRITE_WINDOW
	return nx30_d_qpic_write_window_allows(mtd, off, len);
#else
	return rt3_fw_write_window_allows(mtd, off, len);
#endif
}

static int nand_block_isbad(struct mtd_info *mtd, loff_t ofs)
{
	u64 blk;
	(void)mtd;
	if (ofs < 0 || (u64)ofs >= NAND_SIZE || ((u64)ofs % ERASE))
		return -EINVAL;
	if (sim_bad_err_after_calls > 0) {
		sim_bad_err_after_calls--;
		if (sim_bad_err_after_calls == 0)
			return sim_bad_err_code;
	}
	blk = (u64)ofs / ERASE;
	return sim_bad[blk];
}

static int mtd_erase(struct mtd_info *mtd, struct erase_info *ei)
{
	u64 blk;
	if (!ei || !sim_active_window_check(mtd, (u64)ei->addr, ei->len))
		return -EROFS;
	if (!(mtd->flags & MTD_WRITEABLE))
		return -EROFS;
	if ((u64)ei->addr >= NAND_SIZE || ei->len != ERASE || ((u64)ei->addr % ERASE))
		return -EINVAL;
	blk = (u64)ei->addr / ERASE;
	if (sim_bad[blk] > 0)
		return -EIO;
	memset(sim_nand + ei->addr, 0xff, ei->len);
	sim_erase_calls++;
	return 0;
}

static int mtd_write(struct mtd_info *mtd, loff_t to, size_t len, size_t *retlen,
		     const u8 *buf)
{
	size_t i;
	*retlen = 0;
	if (!sim_active_window_check(mtd, (u64)to, len))
		return -EROFS;
	if (!(mtd->flags & MTD_WRITEABLE))
		return -EROFS;
	if (to < 0 || (u64)to + len > NAND_SIZE)
		return -EINVAL;
	for (i = 0; i < len; i++)
		sim_nand[to + i] &= buf[i];
	*retlen = len;
	sim_write_calls++;
	return 0;
}

static int mtd_read(struct mtd_info *mtd, loff_t from, size_t len, size_t *retlen,
		    u8 *buf)
{
	(void)mtd;
	*retlen = 0;
	if (from < 0 || (u64)from + len > NAND_SIZE)
		return -EINVAL;
	memcpy(buf, sim_nand + from, len);
	if (sim_tamper_read_off >= 0 &&
	    (u64)sim_tamper_read_off >= (u64)from &&
	    (u64)sim_tamper_read_off < (u64)from + len)
		buf[sim_tamper_read_off - from] ^= 0x01;
	*retlen = len;
	sim_read_calls++;
	return 0;
}

''' + failsafe_oemdata_block + r'''

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s line %d: %s\n", TEST_PROFILE, __LINE__, #x); return 1; } } while (0)

static const char * const pfx_names[15] = {
	"0:SBL1","0:MIBIB","0:BOOTCONFIG","0:BOOTCONFIG1","0:QSEE","0:QSEE_1",
	"0:DEVCFG","0:DEVCFG_1","0:CDT","0:CDT_1","0:APPSBLENV","0:APPSBL",
	"0:APPSBL_1","0:ART","0:TRAINING"
};
static const u32 pfx_offs[15] = {
	0,0x80000,0x100000,0x140000,0x180000,0x280000,0x380000,0x3c0000,
	0x400000,0x440000,0x480000,0x500000,0x640000,0x780000,0x880000
};
static const u32 pfx_szs[15] = {
	0x80000,0x80000,0x40000,0x40000,0x100000,0x100000,0x40000,0x40000,
	0x40000,0x40000,0x80000,0x140000,0x140000,0x100000,0x80000
};

static void set_part(unsigned int idx, const char *name, u64 off, u64 sz)
{
	struct rt3_smem_part *p = &T()->parts[idx];
	memset(p, 0, sizeof(*p));
	strlcpy(p->name, name, sizeof(p->name));
	p->start = (u32)(off / ERASE);
	p->size = (u32)(sz / ERASE);
	p->attr = 0x0000ffffU;
}

/* mode: 0=dual, 1=normal single (80M or NX54 90.5M), 2=XL single (NX30 only) */
static void setup_table(int mode)
{
	unsigned int i, idx = 0;
	memset(raw_smem, 0, sizeof(raw_smem));
	T()->magic[0] = RT3_SMEM_MAGIC1;
	T()->magic[1] = RT3_SMEM_MAGIC2;
	T()->version = 4;
	for (i = 0; i < 15; i++)
		set_part(idx++, pfx_names[i], pfx_offs[i], pfx_szs[i]);
	if (mode == 0) {
		set_part(idx++, "rootfs", 0x900000ULL, H3C_LAYOUT_DUAL_SIZE);
		set_part(idx++, "rootfs_1", 0x900000ULL + H3C_LAYOUT_DUAL_SIZE, H3C_LAYOUT_DUAL_SIZE);
		for (i = 0; i < OEMDATA_NPARTS; i++)
			set_part(idx++, oemdata_parts[i].name, oemdata_parts[i].off, oemdata_parts[i].size);
	} else if (mode == 1) {
		set_part(idx++, "rootfs", 0x900000ULL, H3C_LAYOUT_SINGLE_SIZE);
		for (i = 0; i < OEMDATA_NPARTS; i++)
			set_part(idx++, oemdata_parts[i].name, oemdata_parts[i].off, oemdata_parts[i].size);
	} else {
		set_part(idx++, "rootfs", 0x900000ULL, 0x07400000ULL);
	}
	T()->len = idx;

	memset(&nand_info, 0, sizeof(nand_info));
	nand_info[0].type = MTD_NANDFLASH;
	nand_info[0].size = NAND_SIZE;
	nand_info[0].erasesize = ERASE;
	nand_info[0].writesize = PAGE;
	nand_info[0].oobsize = 64;
	nand_info[0].flags = 0x80;
	nand_info[0].ecc_strength = 4;
	memset(&qca_smem_flash_info, 0, sizeof(qca_smem_flash_info));
	qca_smem_flash_info.flash_type = SMEM_BOOT_QSPI_NAND_FLASH;
	qca_smem_flash_info.flash_block_size = ERASE;
	spi_nand_id = 0;
	rt3_flash_reboot_lock = 0;
	smem_override_name = NULL;
	smem_override_mode = 0;
	smem_mutate_on_getpart = 0;
	memset(sim_bad, 0, sizeof(sim_bad));
	sim_bad_err_after_calls = 0;
	sim_bad_err_code = 0;
	sim_tamper_read_off = -1;
	sim_erase_calls = sim_write_calls = sim_read_calls = 0;
#ifdef CONFIG_H3C_QPIC_EXACT_WRITE_WINDOW
	memset(&nx30_d_nand_window, 0, sizeof(nx30_d_nand_window));
	nx30_d_window_close_error = 0;
	mock_ecc_allowed = 1;
	mock_ecc_select_ok = 1;
	mock_protect_val = 0x7c;
	mock_protect_gets = mock_protect_sets = 0;
	mock_protect_set_fail_next = 0;
	mock_protect_restore_fail = 0;
#endif
	rt3_fw_write_window_close();
}

static void fill_pattern(u8 *buf, size_t len, u8 seed)
{
	size_t off;
	memset(buf, 0xff, len);
	for (off = 0; off < len; off += PAGE) {
		if (((off / PAGE) % 3) == 1)
			continue;
		buf[off] = (u8)(seed ^ (off / PAGE));
		buf[off + 1] = (u8)(off / ERASE);
		buf[off + PAGE - 1] = (u8)(0xa5 ^ seed);
	}
}

int main(void)
{
	struct mtd_info *m = &nand_info[0];
	size_t i;
	const struct oemdata_part *exp_part = oemdata_find_name("exp");
	const struct oemdata_part *pdt_part = oemdata_find_name("pdt_data");

	sim_nand = malloc(NAND_SIZE);
	CHECK(sim_nand != NULL);
	CHECK(exp_part != NULL && pdt_part != NULL);

	/* 1. Verify B-only generic named writer stays locked on A/C/D/NX54 */
	setup_table(0);
#ifdef CONFIG_H3C_BOOTCONFIG_FIXED_EXTENTS
	CHECK(rt3_named_nand_write_window_open(m, "pdt_data", pdt_part->off, pdt_part->size) == -EROFS);
	CHECK(rt3_named_nand_write_window_open(m, "rootfs", 0x900000ULL, H3C_LAYOUT_DUAL_SIZE) == -EROFS);
	CHECK(rt3_named_nand_write_window_open(m, "0:SBL1", 0, 0x80000ULL) == -EROFS);
#else
	CHECK(rt3_named_nand_write_window_open(m, "pdt_data", pdt_part->off, pdt_part->size) == 0);
	rt3_fw_write_window_close();
#endif

	/* 2. Exact OEM write window across dual and normal single tables */
	for (int mode = 0; mode <= 1; mode++) {
		setup_table(mode);
		for (i = 0; i < OEMDATA_NPARTS; i++) {
			const struct oemdata_part *p = &oemdata_parts[i];
			u32 old_flags = m->flags;
			CHECK(rt3_oemdata_write_window_open(m, p->name, p->off, p->size) == 0);
			CHECK(m->flags == (old_flags | MTD_WRITEABLE));
			CHECK(sim_active_window_check(m, p->off, PAGE));
			CHECK(sim_active_window_check(m, p->off + p->size - PAGE, PAGE));
			CHECK(sim_active_window_check(m, p->off, ERASE));
			CHECK(!sim_active_window_check(m, p->off - PAGE, PAGE));
			CHECK(!sim_active_window_check(m, p->off + p->size, PAGE));
			CHECK(!sim_active_window_check(m, p->off - PAGE, 2 * PAGE));
			CHECK(!sim_active_window_check(m, 0x900000ULL, PAGE));
			CHECK(!sim_active_window_check(&nand_info[1], p->off, PAGE));
			CHECK(rt3_oemdata_write_window_open(m, p->name, p->off, p->size) == -EINVAL);
#ifdef CONFIG_H3C_QPIC_EXACT_WRITE_WINDOW
			CHECK(mock_protect_val == 0);
#endif
			rt3_fw_write_window_close();
			CHECK(rt3_fw_write_window_close_status() == 0);
			CHECK(m->flags == old_flags);
			CHECK(!sim_active_window_check(m, p->off, PAGE));
#ifdef CONFIG_H3C_QPIC_EXACT_WRITE_WINDOW
			CHECK(mock_protect_val == 0x7c);
#endif
		}
	}

	/* 3. XL layout handling */
#ifdef CONFIG_H3C_LAYOUT_NX54
	setup_table(2);
	CHECK(rt3_oemdata_write_window_open(m, "pdt_data", pdt_part->off, pdt_part->size) == -EROFS);
	setup_table(0);
	CHECK(rt3_oemdata_write_window_open(m, "plugin", 0x06600000ULL, 0x01700000ULL) == -EROFS);
	CHECK(rt3_oemdata_write_window_open(m, "pdt_data", 0x05900000ULL, 0x00600000ULL) == -EROFS);
#else
	setup_table(2);
#ifdef CONFIG_H3C_QPIC_EXACT_WRITE_WINDOW
	CHECK(!nx30_d_qpic_extent_allowed(0x00900000ULL, 0x07400000ULL));
#endif
	for (i = 0; i < OEMDATA_NPARTS; i++) {
		const struct oemdata_part *p = &oemdata_parts[i];
		u32 old_flags = m->flags;
		CHECK(rt3_oemdata_write_window_open(m, p->name, p->off, p->size) == 0);
		CHECK(sim_active_window_check(m, p->off, PAGE));
		CHECK(sim_active_window_check(m, p->off + p->size - PAGE, PAGE));
		CHECK(!sim_active_window_check(m, 0x00900000ULL, PAGE));
		CHECK(!sim_active_window_check(m, p->off - PAGE, PAGE));
		CHECK(!sim_active_window_check(m, p->off + p->size, PAGE));
		rt3_fw_write_window_close();
		CHECK(m->flags == old_flags);
	}
	CHECK(rt3_oemdata_write_window_open(m, "rootfs", 0x00900000ULL, 0x07400000ULL) == -EROFS);
	CHECK(rt3_oemdata_write_window_open(m, "pdt_data", 0x00900000ULL, 0x07400000ULL) == -EROFS);
	CHECK(rt3_oemdata_write_window_open(m, "pdt_data", 0x06380000ULL, 0x00900000ULL) == -EROFS);
#ifdef CONFIG_H3C_QPIC_EXACT_WRITE_WINDOW
	/* HW-D XL firmware write window: allowed ONLY on live XL rootfs with strict bounds. */
	{
		unsigned int g0, s0;
		/* Dual and 80 MiB single tables must refuse XL before touching A0. */
		for (int mode = 0; mode <= 1; mode++) {
			setup_table(mode);
			g0 = mock_protect_gets; s0 = mock_protect_sets;
			CHECK(rt3_fw_write_window_open(m, 0x00900000ULL, 0x07400000ULL) == -EROFS);
			CHECK(nx30_d_qpic_write_window_open(m, 0x00900000ULL, 0x07400000ULL, 4) == -EROFS);
			CHECK(mock_protect_gets == g0 && mock_protect_sets == s0);
		}
		/* Live XL table: exact 0x00900000+0x07400000 opens in ECC4 and ECC8, strict bounds. */
		setup_table(2);
		g0 = mock_protect_gets; s0 = mock_protect_sets;
		CHECK(nx30_d_qpic_write_window_open(m, 0x00900000ULL, 0x07420000ULL, 4) == -EROFS);
		CHECK(nx30_d_qpic_write_window_open(m, 0x00920000ULL, 0x07400000ULL, 4) == -EROFS);
		CHECK(nx30_d_qpic_write_window_open(m, 0x00900000ULL, 0x073e0000ULL, 4) == -EROFS);
		CHECK(mock_protect_gets == g0 && mock_protect_sets == s0);
		CHECK(rt3_fw_write_window_open(m, 0x00900000ULL, 0x07400000ULL) == 0);
		CHECK(mock_protect_val == 0);
		CHECK(sim_active_window_check(m, 0x00900000ULL, PAGE));
		CHECK(sim_active_window_check(m, 0x07cff800ULL, PAGE));
		CHECK(!sim_active_window_check(m, 0x008ff800ULL, PAGE));
		CHECK(!sim_active_window_check(m, 0x07d00000ULL, PAGE));
		CHECK(!sim_active_window_check(m, 0x07cff800ULL, 2 * PAGE));
		rt3_fw_write_window_close();
		CHECK(rt3_fw_write_window_close_status() == 0 && mock_protect_val == 0x7c);
		m->ecc_strength = 8;
		CHECK(rt3_fw_write_window_open(m, 0x00900000ULL, 0x07400000ULL) == 0);
		CHECK(nx30_d_nand_window.core.ecc_bits == 8 && mock_protect_val == 0);
		CHECK(sim_active_window_check(m, 0x00900000ULL, PAGE));
		CHECK(sim_active_window_check(m, 0x07cff800ULL, PAGE));
		CHECK(!sim_active_window_check(m, 0x07d00000ULL, PAGE));
		rt3_fw_write_window_close();
		m->ecc_strength = 4;
		/* MIBIB write sets reboot lock mid-window: already-open MIBIB keeps all 4 blocks,
		 * then closing locks every new window (including direct nx30_d_qpic_write_window_open). */
		CHECK(rt3_metadata_write_window_open(m, "0:MIBIB", 0x00080000ULL, 0x00080000ULL) == 0);
		rt3_flash_reboot_lock = 1;
		CHECK(sim_active_window_check(m, 0x00080000ULL, ERASE));
		CHECK(sim_active_window_check(m, 0x000a0000ULL, ERASE));
		CHECK(sim_active_window_check(m, 0x000c0000ULL, ERASE));
		CHECK(sim_active_window_check(m, 0x000e0000ULL, ERASE));
		CHECK(!sim_active_window_check(m, 0x00100000ULL, PAGE));
		rt3_fw_write_window_close();
		g0 = mock_protect_gets; s0 = mock_protect_sets;
		CHECK(nx30_d_qpic_write_window_open(m, 0x00900000ULL, 0x07400000ULL, 4) == -EROFS);
		CHECK(nx30_d_qpic_write_window_open(m, 0x00080000ULL, 0x00080000ULL, 4) == -EROFS);
		CHECK(rt3_fw_write_window_open(m, 0x00900000ULL, 0x07400000ULL) == -EROFS);
		CHECK(mock_protect_gets == g0 && mock_protect_sets == s0);
		rt3_flash_reboot_lock = 0;
	}
#endif
#endif

	/* 4. Security protections: reboot lock, bad names, bad extents, geometry, SMEM tampering */
	setup_table(0);
	{
		u32 old_flags = m->flags;
		rt3_flash_reboot_lock = 1;
		CHECK(rt3_oemdata_write_window_open(m, pdt_part->name, pdt_part->off, pdt_part->size) == -EROFS);
#ifndef CONFIG_H3C_BOOTCONFIG_FIXED_EXTENTS
		CHECK(rt3_named_nand_write_window_open(m, "0:BOOTCONFIG", 0x100000ULL, 0x40000ULL) == -EROFS);
		CHECK(rt3_named_nand_write_window_open(m, pdt_part->name, pdt_part->off, pdt_part->size) == -EROFS);
#endif
		rt3_flash_reboot_lock = 0;

		CHECK(rt3_oemdata_write_window_open(m, NULL, pdt_part->off, pdt_part->size) == -EINVAL);
		CHECK(rt3_oemdata_write_window_open(m, "", pdt_part->off, pdt_part->size) == -EINVAL);
		CHECK(rt3_oemdata_write_window_open(m, "0:SBL1", 0, 0x80000ULL) == -EROFS);
		CHECK(rt3_oemdata_write_window_open(m, "0:MIBIB", 0x80000ULL, 0x80000ULL) == -EROFS);
		CHECK(rt3_oemdata_write_window_open(m, "0:BOOTCONFIG", 0x100000ULL, 0x40000ULL) == -EROFS);
		CHECK(rt3_oemdata_write_window_open(m, "0:APPSBL", 0x500000ULL, 0x140000ULL) == -EROFS);
		CHECK(rt3_oemdata_write_window_open(m, "0:ART", 0x780000ULL, 0x100000ULL) == -EROFS);
		CHECK(rt3_oemdata_write_window_open(m, "rootfs", 0x900000ULL, H3C_LAYOUT_DUAL_SIZE) == -EROFS);
		CHECK(rt3_oemdata_write_window_open(m, "pdt_data", pdt_part->off, pdt_part->size - ERASE) == -EROFS);
		CHECK(rt3_oemdata_write_window_open(m, "pdt_data", pdt_part->off + ERASE, pdt_part->size) == -EROFS);
		CHECK(rt3_oemdata_write_window_open(&nand_info[1], pdt_part->name, pdt_part->off, pdt_part->size) == -EINVAL);

		m->type = 0;
		CHECK(rt3_oemdata_write_window_open(m, pdt_part->name, pdt_part->off, pdt_part->size) == -EROFS);
		m->type = MTD_NANDFLASH;
		m->size -= ERASE;
		CHECK(rt3_oemdata_write_window_open(m, pdt_part->name, pdt_part->off, pdt_part->size) == -EROFS);
		m->size = NAND_SIZE;
		m->writesize = 4096;
		CHECK(rt3_oemdata_write_window_open(m, pdt_part->name, pdt_part->off, pdt_part->size) == -EROFS);
		m->writesize = PAGE;

		smem_override_name = "pdt_data";
		smem_override_mode = 1;
		smem_override_start = (u32)(pdt_part->off / ERASE) + 1;
		smem_override_size = (u32)(pdt_part->size / ERASE);
		CHECK(rt3_oemdata_write_window_open(m, pdt_part->name, pdt_part->off, pdt_part->size) == -EROFS);
		smem_override_mode = 2;
		CHECK(rt3_oemdata_write_window_open(m, pdt_part->name, pdt_part->off, pdt_part->size) == -EROFS);
		smem_override_name = NULL;
		smem_override_mode = 0;

		smem_mutate_on_getpart = 1;
		CHECK(rt3_oemdata_write_window_open(m, pdt_part->name, pdt_part->off, pdt_part->size) == -EROFS);

		setup_table(0);
		T()->len--;
		CHECK(rt3_oemdata_write_window_open(m, exp_part->name, exp_part->off, exp_part->size) == -EROFS);

		CHECK(m->flags == old_flags);
	}

#ifdef CONFIG_H3C_QPIC_EXACT_WRITE_WINDOW
	/* 5. HW-D specific: ECC8 support, inconsistent ECC denial before A0 IO, A0 fault */
	setup_table(2);
	m->ecc_strength = 8;
	CHECK(rt3_oemdata_write_window_open(m, "pdt_data", pdt_part->off, pdt_part->size) == 0);
	CHECK(nx30_d_nand_window.core.ecc_bits == 8 && mock_protect_val == 0);
	CHECK(nx30_d_qpic_write_window_allows(m, pdt_part->off, PAGE));
	m->ecc_strength = 4;
	CHECK(!nx30_d_qpic_write_window_allows(m, pdt_part->off, PAGE));
	m->ecc_strength = 8;
	rt3_fw_write_window_close();
	CHECK(rt3_fw_write_window_close_status() == 0 && mock_protect_val == 0x7c);

	setup_table(0);
	mock_ecc_allowed = 0;
	CHECK(rt3_oemdata_write_window_open(m, "pdt_data", pdt_part->off, pdt_part->size) == -EROFS);
	CHECK(mock_protect_gets == 0 && mock_protect_sets == 0 && !nx30_d_nand_window.core.open);

	setup_table(0);
	mock_protect_set_fail_next = 1;
	CHECK(rt3_oemdata_write_window_open(m, "pdt_data", pdt_part->off, pdt_part->size) == -EIO);
	CHECK(!rt3_fw_window.open && !nx30_d_nand_window.core.open);

	setup_table(0);
	mock_protect_restore_fail = 1;
	CHECK(rt3_oemdata_write_window_open(m, "pdt_data", pdt_part->off, pdt_part->size) == 0);
	rt3_fw_write_window_close();
	CHECK(rt3_fw_write_window_close_status() == -EIO);
	mock_protect_restore_fail = 0;
	CHECK(rt3_oemdata_write_window_open(m, "pdt_data", pdt_part->off, pdt_part->size) == -EROFS);
#endif

	/* 6. End-to-end failsafe_validate_oemdata + failsafe_write_oemdata */
	{
		size_t sz = (size_t)exp_part->size;
		u8 *img = malloc(sz);
		CHECK(img != NULL);
		fill_pattern(img, sz, 0x37);

		setup_table(0);
		memset(sim_nand, 0x5a, NAND_SIZE);
		CHECK(failsafe_validate_oemdata("smem_exp.bin", img, sz) == RET_SUCCESS);
		CHECK(failsafe_write_oemdata((ulong)(uintptr_t)img, sz) == RET_SUCCESS);
		CHECK(sim_erase_calls == (int)(sz / ERASE));
		CHECK(!memcmp(sim_nand + exp_part->off, img, sz));
		CHECK(sim_write_calls < (int)(sz / PAGE));
		CHECK(sim_nand[exp_part->off - 1] == 0x5a);
		CHECK(sim_nand[exp_part->off + sz] == 0x5a);
		CHECK(!sim_active_window_check(m, exp_part->off, PAGE));

#ifndef CONFIG_H3C_LAYOUT_NX54
		/* 7. End-to-end XL single layout */
		setup_table(2);
		memset(sim_nand, 0x6b, NAND_SIZE);
		CHECK(failsafe_validate_oemdata("smem_exp.bin", img, sz) == RET_SUCCESS);
		CHECK(failsafe_write_oemdata((ulong)(uintptr_t)img, sz) == RET_SUCCESS);
		CHECK(!memcmp(sim_nand + exp_part->off, img, sz));
		CHECK(sim_nand[0x900000ULL] == 0x6b);
		CHECK(sim_nand[exp_part->off - 1] == 0x6b);
		CHECK(sim_nand[exp_part->off + sz] == 0x6b);
		CHECK(!sim_active_window_check(m, exp_part->off, PAGE));
#else
		/* 7. NX54 merged single layout (90.5 MiB + named OEM partitions) */
		setup_table(1);
		memset(sim_nand, 0x6b, NAND_SIZE);
		CHECK(failsafe_validate_oemdata("smem_exp.bin", img, sz) == RET_SUCCESS);
		CHECK(failsafe_write_oemdata((ulong)(uintptr_t)img, sz) == RET_SUCCESS);
		CHECK(!memcmp(sim_nand + exp_part->off, img, sz));
		CHECK(sim_nand[exp_part->off - 1] == 0x6b);
		CHECK(sim_nand[exp_part->off + sz] == 0x6b);
		CHECK(failsafe_validate_oemdata("smem_plugin.bin", img, sz) == RET_WRONG_FW_TYPE);
#endif

		/* 8. Bad blocks: block 0 and block 3 of exp (8 blocks -> 6 good blocks) */
		setup_table(0);
		memset(sim_nand, 0x42, NAND_SIZE);
		{
			u64 b0 = exp_part->off / ERASE;
			size_t good_sz = 6 * ERASE;
			u8 *good_img = malloc(good_sz);
			CHECK(good_img != NULL);
			fill_pattern(good_img, good_sz, 0x91);
			sim_bad[b0 + 0] = 1;
			sim_bad[b0 + 3] = 1;

			CHECK(failsafe_validate_oemdata("smem_exp.bin", img, sz) == RET_FILE_TOO_BIG);
			CHECK(sim_erase_calls == 0);

			CHECK(failsafe_validate_oemdata("smem_exp.bin", good_img, 5 * ERASE) == RET_FAILURE);
			CHECK(sim_erase_calls == 0);

			CHECK(failsafe_validate_oemdata("smem_exp.bin", good_img, good_sz) == RET_SUCCESS);
			CHECK(failsafe_write_oemdata((ulong)(uintptr_t)good_img, good_sz) == RET_SUCCESS);
			CHECK(sim_erase_calls == 6);
			CHECK(sim_nand[exp_part->off + 0 * ERASE] == 0x42);
			CHECK(sim_nand[exp_part->off + 3 * ERASE] == 0x42);
			CHECK(!memcmp(sim_nand + exp_part->off + 1 * ERASE, good_img + 0 * ERASE, ERASE));
			CHECK(!memcmp(sim_nand + exp_part->off + 2 * ERASE, good_img + 1 * ERASE, ERASE));
			CHECK(!memcmp(sim_nand + exp_part->off + 4 * ERASE, good_img + 2 * ERASE, ERASE));
			CHECK(!memcmp(sim_nand + exp_part->off + 5 * ERASE, good_img + 3 * ERASE, ERASE));
			CHECK(!memcmp(sim_nand + exp_part->off + 6 * ERASE, good_img + 4 * ERASE, ERASE));
			CHECK(!memcmp(sim_nand + exp_part->off + 7 * ERASE, good_img + 5 * ERASE, ERASE));

			sim_erase_calls = 0;
			CHECK(failsafe_validate_oemdata("smem_exp.bin", good_img, good_sz) == RET_SUCCESS);
			sim_bad[b0 + 5] = 1;
			CHECK(failsafe_write_oemdata((ulong)(uintptr_t)good_img, good_sz) == RET_FILE_TOO_BIG);
			CHECK(sim_erase_calls == 0);

			/* nand_block_isbad() I/O error at validate */
			setup_table(0);
			sim_bad[b0 + 2] = -EIO;
			CHECK(failsafe_validate_oemdata("smem_exp.bin", img, sz) == RET_FAILURE);
			CHECK(sim_erase_calls == 0);

			/* nand_block_isbad() I/O error during write plan */
			setup_table(0);
			CHECK(failsafe_validate_oemdata("smem_exp.bin", img, sz) == RET_SUCCESS);
			sim_bad[b0 + 2] = -EIO;
			CHECK(failsafe_write_oemdata((ulong)(uintptr_t)img, sz) == RET_FAILURE);
			CHECK(sim_erase_calls == 0);

			/* nand_block_isbad() I/O error during erase loop */
			setup_table(0);
			CHECK(failsafe_validate_oemdata("smem_exp.bin", img, sz) == RET_SUCCESS);
			sim_bad_err_after_calls = 18;
			sim_bad_err_code = -EIO;
			CHECK(failsafe_write_oemdata((ulong)(uintptr_t)img, sz) == RET_FAILURE);
			CHECK(!sim_active_window_check(m, exp_part->off, PAGE));

			free(good_img);
		}

		/* 9. Readback tamper -> fails and closes window */
		setup_table(0);
		memset(sim_nand, 0x55, NAND_SIZE);
		CHECK(failsafe_validate_oemdata("smem_exp.bin", img, sz) == RET_SUCCESS);
		sim_tamper_read_off = (loff_t)exp_part->off;
		CHECK(failsafe_write_oemdata((ulong)(uintptr_t)img, sz) == RET_FAILURE);
		CHECK(!sim_active_window_check(m, exp_part->off, PAGE));

		/* 10. Reboot lock -> refused before erase */
		setup_table(0);
		rt3_flash_reboot_lock = 1;
		CHECK(failsafe_validate_oemdata("smem_exp.bin", img, sz) == RET_FAILURE);
		CHECK(sim_erase_calls == 0);

#ifdef CONFIG_H3C_QPIC_EXACT_WRITE_WINDOW
		/* 11. HW-D end-to-end close protection-restore failure */
		setup_table(2);
		memset(sim_nand, 0x33, NAND_SIZE);
		CHECK(failsafe_validate_oemdata("smem_exp.bin", img, sz) == RET_SUCCESS);
		mock_protect_restore_fail = 1;
		CHECK(failsafe_write_oemdata((ulong)(uintptr_t)img, sz) == RET_FAILURE);
		CHECK(!sim_active_window_check(m, exp_part->off, PAGE));
#endif
		free(img);
	}

	free(sim_nand);
	printf("OEMDATA_QPIC_FLOW_HOSTTEST_PASS (%s)\n", TEST_PROFILE);
	return 0;
}
'''

cfile = out / "oemdata_qpic_flow.c"
cfile.write_text(harness)

profiles = [
    ("HW-A/C", ["-DCONFIG_H3C_BOOTCONFIG_FIXED_EXTENTS=1", '-DTEST_PROFILE="HW-A/C"']),
    ("NX54",   ["-DCONFIG_H3C_BOOTCONFIG_FIXED_EXTENTS=1", "-DCONFIG_H3C_LAYOUT_NX54=1", '-DTEST_PROFILE="NX54"']),
    ("RT3000-B", ['-DTEST_PROFILE="RT3000-B"']),
    ("HW-D",   ["-DCONFIG_TARGET_IPQ5018_H3C_HW_D=1",
                "-DCONFIG_H3C_BOOTCONFIG_FIXED_EXTENTS=1",
                "-DCONFIG_H3C_QPIC_EXACT_WRITE_WINDOW=1",
                "-DCONFIG_H3C_QPIC_DUAL_ECC=1",
                '-DTEST_PROFILE="HW-D"']),
]

for label, flags in profiles:
    exe = out / ("oemdata-" + label.lower().replace("/", "_"))
    cmd = [
        "cc", "-std=gnu99", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-function", "-Wno-unused-parameter",
        "-I" + str(root / "test/rt3000_b_layout_stubs"),
        "-idirafter", str(root / "include"),
        "-I" + str(root / "test"),
        *flags,
        str(cfile), "-o", str(exe),
    ]
    subprocess.run(cmd, check=True)
    subprocess.run([str(exe)], check=True)
PYEOF
