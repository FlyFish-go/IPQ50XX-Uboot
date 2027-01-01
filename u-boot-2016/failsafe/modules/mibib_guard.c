// SPDX-License-Identifier: GPL-2.0+
#include <common.h>
#include <asm/arch-qca-common/smem.h>
#include <bootconfig.h>
#include <malloc.h>
#include <mibib_presets.h>
#include <nand.h>
#include <slot_ops.h>
#ifdef CONFIG_SLOT_BACKEND_XIAOMI
#include <slot_probe.h>
#endif
#ifdef CONFIG_SLOT_BOOT_ONCE
#include <slot_once_core.h>
#endif
#if defined(CONFIG_FAILSAFE_MIBIB_PRESETS) && !defined(CONFIG_TARGET_IPQ6018_ZN_M2)
#include <qpic_nand_model.h>
#endif
#include "modules.h"

static bool reboot_required;

bool mibib_guard_reboot_required(void)
{
	return reboot_required;
}

static bool nand_matches(void)
{
#ifdef CONFIG_TARGET_IPQ6018_ZN_M2
	nand_info_t *nand = &nand_info[CONFIG_NAND_FLASH_INFO_IDX];

	/* The QPIC serial model lookup does not describe parallel NAND. */
	return smem_get_board_platform_type() == 0x08030200 &&
		qca_smem_flash_info.flash_type == SMEM_BOOT_NAND_FLASH &&
		nand->size == 0x08000000 && nand->oobsize == 64 &&
		nand->ecc_strength == 4;
#elif defined(CONFIG_TARGET_IPQ5018_CMCC_MR3000D_CI)
	struct qpic_nand_model_info model;
	nand_info_t *nand = &nand_info[CONFIG_NAND_FLASH_INFO_IDX];

	return smem_get_board_platform_type() == 0x08040802 &&
		qca_smem_flash_info.flash_type == SMEM_BOOT_QSPI_NAND_FLASH &&
		nand->size == 0x08000000 && nand->ecc_strength == 8 &&
		!qpic_nand_get_model_info(&model) &&
		model.id[0] == 0xc8 && model.id[1] == 0x41;
#elif defined(CONFIG_FAILSAFE_MIBIB_PRESETS)
	struct qpic_nand_model_info model;
	nand_info_t *nand = &nand_info[CONFIG_NAND_FLASH_INFO_IDX];
	unsigned int machid = smem_get_board_platform_type();
	bool machid_ok = false;

#if defined(CONFIG_TARGET_IPQ5018_CMCC_RAX3000Q) || \
	defined(CONFIG_TARGET_IPQ5018_RUIJIE_RG_MA3063) || \
	defined(CONFIG_TARGET_IPQ5018_XIAOMI_CR8806) || \
	defined(CONFIG_TARGET_IPQ5018_TCL_T30_PRO) || \
	defined(CONFIG_TARGET_IPQ5018_CUCC_VS010)
	machid_ok = (machid == 0x08040000);
#elif defined(CONFIG_TARGET_IPQ5018_HW3000B1) || \
	defined(CONFIG_TARGET_IPQ5018_LINGYAN_LYW_30M)
	machid_ok = (machid == 0x08040002);
#elif defined(CONFIG_TARGET_IPQ5018_RUIJIE_RG_MA3063_V3)
	machid_ok = (machid == 0x08040004);
#endif
	return machid_ok &&
		qca_smem_flash_info.flash_type == SMEM_BOOT_QSPI_NAND_FLASH &&
		nand->size == 0x08000000 &&
		(nand->ecc_strength == 4 || nand->ecc_strength == 8) &&
		!qpic_nand_get_model_info(&model);
#else
	return true;
#endif
}

/* Detect a single-rootfs candidate after the core validated all rows. */
static bool single_rootfs(const u8 *image)
{
	const u8 *table = image + RT3_MIBIB_PAGE;
	unsigned int count = table[12], i;

	for (i = 0; i < count; i++)
		if (!strcmp((const char *)table + 16 + i * 28, "rootfs_1"))
			return false;
	return true;
}

static bool primary_slot_ready_for_single(void)
{
	int bc_rootfs;

	if (!bootconfig_copies_identical()) {
		printf("mibib: refused single rootfs: 0:BOOTCONFIG and 0:BOOTCONFIG1 differ or are invalid\n");
		return false;
	}
	bc_rootfs = get_bootconfig_readonly("rootfs");
	if (bc_rootfs != 0) {
		printf("mibib: refused single rootfs: BOOTCONFIG rootfs=%d (expected 0)\n",
		       bc_rootfs);
		return false;
	}
#ifdef CONFIG_SLOT_BACKEND_XIAOMI
	if (slot_probe_env_broken() || !xiaomi_primary_slot_ready()) {
		printf("mibib: refused single rootfs: Xiaomi slot env is not cleanly on slot 0\n");
		return false;
	}
#elif defined(CONFIG_SLOT_BOOT_ONCE)
	if (getenv(SLOT_ONCE_ENV)) {
		printf("mibib: refused single rootfs: pending boot-once override in env\n");
		return false;
	}
#endif
	return true;
}

const char *mibib_guard_preflight(const void *data, unsigned long size)
{
	nand_info_t *nand = &nand_info[CONFIG_NAND_FLASH_INFO_IDX];
	u32 flash = qca_smem_flash_info.flash_type;
	const void *live = get_smem_ptable_addr();
	u32 base, extent, off, nand_blocks;

	if (reboot_required)
		return "mibib_reboot_required";
	if (is_9008_mode() ||
	    (flash != SMEM_BOOT_QSPI_NAND_FLASH && flash != SMEM_BOOT_NAND_FLASH) ||
	    nand->erasesize != RT3_MIBIB_BLOCK || nand->writesize != RT3_MIBIB_PAGE ||
	    qca_smem_flash_info.flash_block_size != RT3_MIBIB_BLOCK ||
	    !nand_matches())
		return "mibib_wrong_board_or_layout";
	nand_blocks = nand->size / RT3_MIBIB_BLOCK;
	if (getpart_offset_size("0:MIBIB", &base, &extent))
		return "mibib_wrong_board_or_layout";
#ifdef CONFIG_TARGET_IPQ6018_ZN_M2
	if (base != 0x180000 || extent != mibib_preset_size(MIBIB_PROFILE_ZN_M2))
		return "mibib_wrong_board_or_layout";
#elif defined(CONFIG_FAILSAFE_MIBIB_PROFILE) && CONFIG_FAILSAFE_MIBIB_PROFILE != 0
	if (base != RT3_MIBIB_OFFSET ||
	    extent != mibib_preset_size(CONFIG_FAILSAFE_MIBIB_PROFILE))
		return "mibib_wrong_board_or_layout";
#endif
#if defined(CONFIG_FAILSAFE_MIBIB_PROFILE) && CONFIG_FAILSAFE_MIBIB_PROFILE != 0
	if (mibib_live_matches_profile(CONFIG_FAILSAFE_MIBIB_PROFILE, live, nand_blocks))
		return "mibib_wrong_board_or_layout";
#endif
	if (size != extent || size > nand->size ||
	    mibib_nand_check_layout(data, size, live, nand_blocks))
		return "mibib_invalid_preset";
	if (single_rootfs(data) && (smem_part_exists("rootfs_1") ||
	    IS_ENABLED(CONFIG_FAILSAFE_MIBIB_PRESETS)) &&
	    !primary_slot_ready_for_single())
		return "mibib_primary_slot_required";
	if (!(nand->flags & MTD_WRITEABLE))
		return "mibib_write_unavailable";
	for (off = 0; off < extent; off += RT3_MIBIB_BLOCK)
		if (nand_block_isbad(nand, base + off))
			return "mibib_bad_block";
	return NULL;
}

static int read_page(nand_info_t *nand, u32 offset, u8 *page)
{
	size_t done = 0;
	int ret = mtd_read(nand, offset, RT3_MIBIB_PAGE, &done, page);

	return (ret && ret != -EUCLEAN) || done != RT3_MIBIB_PAGE ? -EIO : 0;
}

static int write_block(nand_info_t *nand, u32 offset, const u8 *data, u8 *page)
{
	struct erase_info erase = {
		.mtd = nand,
		.addr = offset,
		.len = RT3_MIBIB_BLOCK,
	};
	u32 pos;

	if (mtd_erase(nand, &erase))
		return -EIO;
	for (pos = 0; pos < RT3_MIBIB_BLOCK; pos += RT3_MIBIB_PAGE) {
		size_t done = 0;

		if (!memchr_inv(data + pos, 0xff, RT3_MIBIB_PAGE))
			continue;
		memcpy(page, data + pos, RT3_MIBIB_PAGE);
		if (mtd_write(nand, offset + pos, RT3_MIBIB_PAGE, &done, page) ||
		    done != RT3_MIBIB_PAGE)
			return -EIO;
	}
	for (pos = 0; pos < RT3_MIBIB_BLOCK; pos += RT3_MIBIB_PAGE)
		if (read_page(nand, offset + pos, page) ||
		    memcmp(page, data + pos, RT3_MIBIB_PAGE))
			return -EIO;
	return 0;
}

const char *mibib_guard_write(const void *data, unsigned long size)
{
	nand_info_t *nand = &nand_info[CONFIG_NAND_FLASH_INFO_IDX];
	const u8 *image = data;
	const char *error = mibib_guard_preflight(data, size);
	u32 ages[2] = { 0, 0 }, base, extent;
	unsigned int valid = 0, copy, pos, i;
	u8 *block;
	int first;

	if (error)
		return error;
	if (getpart_offset_size("0:MIBIB", &base, &extent) || size != extent)
		return "mibib_wrong_board_or_layout";

	block = memalign(ARCH_DMA_MINALIGN, RT3_MIBIB_BLOCK);
	if (!block)
		return "mibib_write_unavailable";
	for (copy = 0; copy < RT3_MIBIB_COPIES; copy++) {
		u32 offset = base + copy * RT3_MIBIB_BLOCK;

		for (pos = 0; pos < RT3_MIBIB_BLOCK; pos += RT3_MIBIB_PAGE)
			if (read_page(nand, offset + pos, block + pos))
				break;
		if (pos == RT3_MIBIB_BLOCK &&
		    !rt3_mibib_block_age(block, RT3_MIBIB_BLOCK, &ages[copy]))
			valid |= 1U << copy;
	}
	first = mibib_preset_first_copy(valid, ages);
	if (first < 0) {
		error = "mibib_no_valid_copy";
		goto out;
	}

	/* Until reset, SMEM can describe a different layout than the NAND. */
	reboot_required = true;
	slots_generic_invalidate_cache();
	for (i = 0; i < extent / RT3_MIBIB_BLOCK; i++) {
		copy = i < 2 ? first ^ i : i;
		pos = copy * RT3_MIBIB_BLOCK;
		if (write_block(nand, base + pos, image + pos, block)) {
			error = "mibib_write_or_readback_failed";
			break;
		}
	}
	nand->flags &= ~MTD_WRITEABLE;
out:
	free(block);
	return error;
}
