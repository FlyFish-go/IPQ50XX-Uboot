// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2026 chenxin527. All Rights Reserved.
 *
 * This file is part of the project uboot-qsdk12.5-build
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <http://www.gnu.org/licenses/>.
 */

#include <common.h>
#ifdef CONFIG_H3C_IPQ5018_COMMON
#include <exports.h>
#endif
#include <asm/errno.h>
#include <spi.h>
#include <spi_flash.h>
#include <mmc.h>
#include <sdhci.h>
#include <nand.h>
#include <linux/sizes.h>
#include <failsafe/failsafe.h>
#include <failsafe/fw_dec.h>
#include <ipq_api.h>
#include <u-boot/md5.h>
#include <capture.h>
#include <bootconfig.h>
#ifdef CONFIG_H3C_IPQ5018_COMMON
#include <rt3000_b_metadata.h>
#endif
#ifdef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
#include <rt3000_b_initramfs.h>
DECLARE_GLOBAL_DATA_PTR;
#endif

#include "untar.h"

#ifndef CONFIG_SDHCI_SUPPORT
extern qca_mmc mmc_host;
#else
extern struct sdhci_host mmc_host;
#endif

#define FAILSAFE_CAPTURE_OUTPUT_SIZE 0x400

#define MAX_CMD_COUNT       10
#define MAX_CMD_LEN         255
#define MAX_CMD_BUF_SIZE    (MAX_CMD_LEN + 1)

static struct cmd_list {
	char list[MAX_CMD_COUNT][MAX_CMD_BUF_SIZE];
	int count;
} *runcmd;

static char info[666];
static char resp[888];
static fw_type_t fw_type;
#ifdef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
static struct rt3_hw_b_initramfs_validation validated_initramfs;

void failsafe_initramfs_invalidate(void)
{
	rt3_hw_b_initramfs_invalidate(&validated_initramfs);
}

bool failsafe_initramfs_is_validated(ulong data_addr, ulong data_size)
{
	return rt3_hw_b_initramfs_matches(&validated_initramfs, data_addr, data_size);
}
#endif

/* Implemented in: u-boot-2016/board/qca/arm/common/cmd_bootqca.c */
extern int config_select(unsigned int addr, char *rcmd, int rcmd_size);

// =============================================================================
// 错误处理函数
// =============================================================================

#define RETURN_IF_NOR_FLASH_NOT_FOUND \
    do {    \
        if (!has_spi()) {    \
            handle_flash_not_found("SPI-NOR");   \
            return RET_FLASH_NOT_FOUND; \
        }   \
    } while (0)

#define RETURN_IF_NAND_FLASH_NOT_FOUND \
    do {    \
        if (!has_nand()) {    \
            handle_flash_not_found("NAND");   \
            return RET_FLASH_NOT_FOUND; \
        }   \
    } while (0)

#define RETURN_IF_MMC_FLASH_NOT_FOUND \
    do {    \
        if (!has_mmc()) {    \
            handle_flash_not_found("EMMC");   \
            return RET_FLASH_NOT_FOUND; \
        }   \
    } while (0)

#define RETURN_IF_BOTH_NOR_FLASH_AND_MMC_FLASH_NOT_FOUND \
    do {    \
        if (!has_spi() && !has_mmc()) {    \
            handle_flash_not_found("SPI-NOR or EMMC");   \
            return RET_FLASH_NOT_FOUND; \
        }   \
    } while (0)

static void handle_wrong_fw_type(const char *expected_file_type_str)
{
	char *actual_file_type_str = fw_type_to_string(fw_type);

	snprintf(info, sizeof(info),
		"{\"type\":\"wrong_file_type\",\"expected\":\"%s\",\"actual\":\"%s\"}",
		expected_file_type_str, actual_file_type_str);

	printf("Error: wrong file type (expected: %s, actual: %s)\n",
		expected_file_type_str, actual_file_type_str);
}

#ifndef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
static void handle_wrong_upgrade_type(void)
{
	strlcpy(info, "{\"type\":\"wrong_upgrade_type\"}", sizeof(info));
	puts("Error: not supported upgrade type\n");
}
#endif

static void handle_file_too_big(const char *file_name, ulong file_size,
		const char *part_name, unsigned long long part_size)
{
	snprintf(info, sizeof(info),
		"{\"type\":\"file_too_big\","
		"\"filename\":\"%s\",\"filesize\":\"%lu\","
		"\"partname\":\"%s\",\"partsize\":\"%llu\"}",
		file_name, file_size, part_name, part_size);

	printf("Error: %s size (%lu bytes) exceeds %s size (%llu bytes)\n",
		file_name, file_size, part_name, part_size);
}

static void handle_flash_not_found(const char *flash_type_str)
{
	const char *fw_type_str = fw_type_to_string(fw_type);

	snprintf(info, sizeof(info),
		"{\"type\":\"flash_not_found\","
		"\"filetype\":\"%s\",\"flashtype\":\"%s\"}", fw_type_str, flash_type_str);

	printf("Error: upload file is %s, but no %s FLASH found\n",
		fw_type_str, flash_type_str);
}

static void handle_part_not_found(const char *part_name)
{
	snprintf(info, sizeof(info),
		"{\"type\":\"part_not_found\",\"partname\":\"%s\"}", part_name);

	printf("Error: partition %s not found\n", part_name);
}

#ifndef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
static void handle_command_too_long(const char *file, const char *func, int line, int len)
{
	snprintf(info, sizeof(info),
		"{\"type\":\"command_too_long\",\"len\":\"%d\",\"maxlen\":\"%d\","
		"\"file\":\"%s\",\"func\":\"%s\",\"line\":\"%d\"}",
		len, MAX_CMD_LEN, file, func, line);

	printf("\nError at %s:%d/%s()\nCommand too long (len: %d, maxlen: %d), "
		"please increase MAX_CMD_LEN\n", file, line, func, len, MAX_CMD_LEN);
}
#endif

#ifndef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
static void handle_too_many_commands(const char *file, const char *func, int line)
{
	snprintf(info, sizeof(info),
		"{\"type\":\"too_many_commands\",\"max\":\"%d\","
		"\"file\":\"%s\",\"func\":\"%s\",\"line\":\"%d\"}",
		MAX_CMD_COUNT, file, func, line);

	printf("\nError at %s:%d/%s()\nToo many commands (max: %d), "
		"please increase MAX_CMD_COUNT\n", file, line, func, MAX_CMD_COUNT);
}
#endif

#ifndef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
static void handle_run_command_failed(const char *cmd, const char *output)
{
	char esc_cmd[MAX_CMD_LEN * 2];
	char esc_output[FAILSAFE_CAPTURE_OUTPUT_SIZE * 2];

	printf("Failed to run: %s\n", cmd);

	json_escape(cmd, esc_cmd, sizeof(esc_cmd));
	json_escape(output, esc_output, sizeof(esc_output));

	snprintf(info, sizeof(info),
		"{\"type\":\"run_cmd_failed\",\"cmd\":\"%s\",\"output\":\"%s\"}",
		esc_cmd, esc_output);
}
#endif

// =============================================================================
// 帮助函数（验证相关）
// =============================================================================

static int __maybe_unused part_exists(const char *part_name, int flag)
{
	if (smem_part_exists(part_name) || mmc_part_exists(part_name))
		return RET_SUCCESS;

	if (flag)
		handle_part_not_found(part_name);

	return RET_PART_NOT_FOUND;
}

static int validate_file_size(char *file_name, char *part_name, ulong file_size_bytes)
{
	int ret;
    block_dev_desc_t *mmc_dev;
    disk_partition_t disk_info = {0};
    ulong part_size_blocks = 0;
	ulong part_size_bytes = 0;
    ulong file_size_blocks = 0;
	uint32_t offset_bytes, size_bytes;

	if (has_spi() || has_nand()) {
		ret = getpart_offset_size(part_name, &offset_bytes, &size_bytes);
		if (!ret) {
			part_size_bytes = (ulong)size_bytes;
			if (file_size_bytes > part_size_bytes)
				goto file_too_big;
			return RET_SUCCESS;
		}
	}

	if (!has_mmc())
		goto part_not_found;

	mmc_dev = mmc_get_dev(mmc_host.dev_num);
	if (!mmc_dev)
		goto part_not_found;

	ret = get_partition_info_efi_by_name(mmc_dev, part_name, &disk_info);
	if (ret)
		goto part_not_found;

	part_size_blocks = (ulong)disk_info.size;
	part_size_bytes = part_size_blocks * disk_info.blksz;

	if (disk_info.blksz)
		file_size_blocks = file_size_bytes / disk_info.blksz
								+ (file_size_bytes % disk_info.blksz != 0);

	if (file_size_blocks > part_size_blocks)
		goto file_too_big;

	return RET_SUCCESS;

file_too_big:
	handle_file_too_big(file_name, file_size_bytes, part_name, part_size_bytes);
	return RET_FILE_TOO_BIG;

part_not_found:
	handle_part_not_found(part_name);
	return RET_PART_NOT_FOUND;
}

void get_image_md5_str(const void *data_addr, ulong data_size, char *buf, size_t buf_size)
{
	const char *hexchars = "0123456789abcdef";
	u8 md5_sum[16];

	memset(buf, 0, buf_size);
	if (buf_size < 33)
		return;

	md5((u8 *)data_addr, data_size, md5_sum);
	for (int i = 0; i < 16; i++) {
		u8 hex = (md5_sum[i] >> 4) & 0xf;
		buf[i * 2] = hexchars[hex];
		hex = md5_sum[i] & 0xf;
		buf[i * 2 + 1] = hexchars[hex];
	}
}

// =============================================================================
// 帮助函数（刷写相关）
// =============================================================================

#define ADD_CMD_TO_LIST(fmt, args...)   \
    do {    \
		int ret = _add_cmd_to_list(__FILE__, __func__, __LINE__, fmt, ##args);	\
		if (ret)	\
			return ret;	\
    } while (0)

#ifndef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
static int _add_cmd_to_list(const char *file, const char *func, int line, const char *fmt, ...)
{
	va_list args;
	int len;

	if (runcmd->count < MAX_CMD_COUNT) {
		va_start(args, fmt);
		len = vsnprintf(runcmd->list[runcmd->count++], MAX_CMD_BUF_SIZE, fmt, args);
		va_end(args);
		if (len >= MAX_CMD_BUF_SIZE)	{
			handle_command_too_long(file, func, line, len);
			return RET_COMMAND_TOO_LONG;
		}
	} else {
		handle_too_many_commands(file, func, line);
		return RET_TOO_MANY_COMMANDS;
	}

	return RET_SUCCESS;
}
#endif

#ifndef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
static void print_upgrade_hint(const char *upgrade_type_str)
{
	printf("\n"
		"********************************\n"
		" %s UPGRADING\n"
		" DO NOT POWER OFF DEVICE\n"
		"********************************\n", upgrade_type_str);
}
#endif

#ifndef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
static int make_gpt_write_cmd(ulong data_addr, ulong data_size)
{
	block_dev_desc_t *mmc_dev;
    ulong data_size_blocks;

    mmc_dev = mmc_get_dev(mmc_host.dev_num);
    if (mmc_dev == NULL || mmc_dev->blksz == 0)
        data_size_blocks = 0;
    else
        data_size_blocks = data_size / mmc_dev->blksz
                             + (data_size % mmc_dev->blksz != 0);

	ADD_CMD_TO_LIST("mmc erase 0x0 0x%lx && mmc write 0x%lx 0x0 0x%lx",
		data_size_blocks, data_addr, data_size_blocks);

	return RET_SUCCESS;
}
#endif

#ifndef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
static ulong get_nand_writable_data_size(uint32_t data_size)
{
	uint32_t adj_size, writable_size = data_size;
	nand_info_t *nand = &nand_info[CONFIG_NAND_FLASH_INFO_IDX];

	if (nand->writesize) {
		adj_size = data_size % nand->writesize;
		if (adj_size)
			writable_size += nand->writesize - adj_size;
	}

	return (ulong)writable_size;
}
#endif

#ifndef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
static int failsafe_run_command(void *cmd)
{
	return run_command((const char *)cmd, 0);
}
#endif

#ifndef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
static int failsafe_run_command_capture(const char *cmd)
{
	char output[FAILSAFE_CAPTURE_OUTPUT_SIZE];
	int ret;

	printf("\n### Executing: %s\n", cmd);

	ret = call_func_capture(failsafe_run_command, (void *)cmd,
			output, sizeof(output), NULL);

	if (ret)
		handle_run_command_failed(cmd, output);

	return ret;
}
#endif

#ifndef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
static int failsafe_run_command_list(void)
{
    for (int i = 0; i < runcmd->count; i++)
        if (failsafe_run_command_capture(runcmd->list[i]))
            return RET_FAILURE;

    return RET_SUCCESS;
}
#endif

// =============================================================================
// 文件验证函数
// =============================================================================

/*
 * Firmware = one bare UBI image (an OpenWrt/QSDK .ubi or a full backup of a
 * rootfs partition). Vendor packages carry SBL1/APPSBL and other boot-chain
 * parts and are not unpacked here: the offline unpacker on the guide site
 * takes their UBI out first.
 */
static int __maybe_unused failsafe_validate_firmware(const void *data_addr, ulong data_size)
{
	if (fw_type != FW_TYPE_UBI) {
		handle_wrong_fw_type("UBI");
		return RET_WRONG_FW_TYPE;
	}
	RETURN_IF_NAND_FLASH_NOT_FOUND;
	return validate_file_size("firmware", "rootfs", data_size);
}

static int __maybe_unused failsafe_validate_uboot(const void *data_addr, ulong data_size)
{
    if (fw_type != FW_TYPE_ELF) {
        handle_wrong_fw_type("U-BOOT ELF");
        return RET_WRONG_FW_TYPE;
    }

    return validate_file_size("U-BOOT", "0:APPSBL", data_size);
}

static int __maybe_unused failsafe_validate_art(const void *data_addr, ulong data_size)
{
    /*
     * ART 没有固定的魔数，所以无法识别一个文件是否为 ART。
     * 这里使用排除法，排除一些已知的、非 ART 的文件类型。
     */
    switch (fw_type) {
    case FW_TYPE_ASUSWRT_EMMC:
    case FW_TYPE_CDT:
    case FW_TYPE_ELF:
    case FW_TYPE_FIT:
	case FW_TYPE_GLINET_V3:
	case FW_TYPE_GLINET_V4:
    case FW_TYPE_GPT:
    case FW_TYPE_JDCLOUD:
    case FW_TYPE_LEGACY_IMAGE:
    case FW_TYPE_MIBIB_NAND:
    case FW_TYPE_MIBIB_NOR:
    case FW_TYPE_SIMG_NAND:
    case FW_TYPE_SIMG_NOR:
    case FW_TYPE_SYSUPGRADE:
    case FW_TYPE_UBI:
        handle_wrong_fw_type("ART");
        return RET_WRONG_FW_TYPE;
    default:
        return validate_file_size("ART", "0:ART", data_size);
    }
}

static int __maybe_unused failsafe_validate_cdt(const void *data_addr, ulong data_size)
{
    if (fw_type != FW_TYPE_CDT) {
        handle_wrong_fw_type("CDT");
        return RET_WRONG_FW_TYPE;
    }

    return validate_file_size("CDT", "0:CDT", data_size);
}

static int __maybe_unused failsafe_validate_ptable(const void *data_addr, ulong data_size)
{
	switch(fw_type) {
	case FW_TYPE_GPT:
		RETURN_IF_MMC_FLASH_NOT_FOUND;
		return RET_SUCCESS;
    case FW_TYPE_MIBIB_NAND:
        RETURN_IF_NAND_FLASH_NOT_FOUND;
        return validate_file_size("MIBIB", "0:MIBIB", data_size);
    case FW_TYPE_MIBIB_NOR:
        RETURN_IF_NOR_FLASH_NOT_FOUND;
        return validate_file_size("MIBIB", "0:MIBIB", data_size);
    default:
        handle_wrong_fw_type("Partition Table (GPT or MIBIB)");
        return RET_WRONG_FW_TYPE;
    }
}

static int __maybe_unused failsafe_validate_simg(const void *data_addr, ulong data_size)
{
	struct mmc *mmc;
	struct spi_flash *spi;
	nand_info_t *nand;
	unsigned long long flash_device_size;

    switch(fw_type) {
    case FW_TYPE_SIMG_EMMC:
        RETURN_IF_MMC_FLASH_NOT_FOUND;
		mmc = find_mmc_device(mmc_host.dev_num);
		flash_device_size = mmc->capacity_user;
        break;
    case FW_TYPE_SIMG_NAND:
        RETURN_IF_NAND_FLASH_NOT_FOUND;
		nand = &nand_info[CONFIG_NAND_FLASH_INFO_IDX];
		flash_device_size = nand->size;
        break;
    case FW_TYPE_SIMG_NOR:
		RETURN_IF_NOR_FLASH_NOT_FOUND;
		spi = spi_flash_probe(CONFIG_SF_DEFAULT_BUS, CONFIG_SF_DEFAULT_CS,
					CONFIG_SF_DEFAULT_SPEED, CONFIG_SF_DEFAULT_MODE);
		flash_device_size = spi->size;
		break;
    default:
        handle_wrong_fw_type("Single Image");
        return RET_WRONG_FW_TYPE;
    }

	if ((unsigned long long)data_size > flash_device_size) {
		handle_file_too_big("Single Image", data_size, "Whole Chip", flash_device_size);
		return RET_FILE_TOO_BIG;
	}

	return RET_SUCCESS;
}

static int __maybe_unused failsafe_validate_initramfs(const void *data_addr, ulong data_size)
{
    if (fw_type != FW_TYPE_FIT) {
        handle_wrong_fw_type("FIT INITRAMFS UIMAGE");
        return RET_WRONG_FW_TYPE;
    }

#ifdef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
	/* /upload owns 0x41000000..0x43000000; stage only at 0x44000000. */
	if (!rt3_hw_b_initramfs_range_valid((rt3_hw_b_addr_t)data_addr, data_size,
					   CONFIG_SYS_SDRAM_BASE, gd->ram_size) ||
	    !is_memory_region_available(RT3_HW_B_INITRAMFS_STAGE_START, data_size) ||
	    !rt3_hw_b_fit_extent_valid(data_addr, data_size) ||
	    fit_check_format(data_addr, data_size)) {
		strlcpy(info, "{\"type\":\"invalid_initramfs\"}", sizeof(info));
		return -EINVAL;
	}
	rt3_hw_b_initramfs_record(&validated_initramfs,
				   (rt3_hw_b_addr_t)data_addr, data_size);
#endif
    return RET_SUCCESS;
}

// =============================================================================
// 文件刷写函数
// =============================================================================

#ifndef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
static int failsafe_write_firmware(ulong data_addr, ulong data_size)
{
	FAILSAFE_FIRMWARE_SLOT_HOOK(data_addr, data_size); print_upgrade_hint("FIRMWARE");

	if (fw_type != FW_TYPE_UBI) {
		handle_wrong_fw_type("UBI");
		return RET_WRONG_FW_TYPE;
	}
	RETURN_IF_NAND_FLASH_NOT_FOUND;
	ADD_CMD_TO_LIST("flash rootfs 0x%lx 0x%lx", data_addr, data_size);

	if (validate_bootconfig())
		/* "rootfs" is the slot SBL booted: keep booting the one just
		 * written. Only that entry: the others were not rewritten. */
		ADD_CMD_TO_LIST("bootconfig set rootfs %u", bootconfig_booted_flag("rootfs"));

	return failsafe_run_command_list();
}

static int failsafe_write_uboot(ulong data_addr, ulong data_size)
{
    print_upgrade_hint("U-BOOT");

    if (fw_type != FW_TYPE_ELF) {
		handle_wrong_fw_type("U-BOOT ELF");
        return RET_WRONG_FW_TYPE;
	}

	ADD_CMD_TO_LIST("flash 0:APPSBL 0x%lx 0x%lx", data_addr, data_size);

	if (!IS_ENABLED(CONFIG_FAILSAFE_UBOOT_PRIMARY_ONLY) && !part_exists("0:APPSBL_1", 0))
		ADD_CMD_TO_LIST("flash 0:APPSBL_1 0x%lx 0x%lx", data_addr, data_size);

	return failsafe_run_command_list();
}

static int failsafe_write_art(ulong data_addr, ulong data_size)
{
    print_upgrade_hint("ART");

	ADD_CMD_TO_LIST("flash 0:ART 0x%lx 0x%lx", data_addr, data_size);

	return failsafe_run_command_list();
}

static int failsafe_write_cdt(ulong data_addr, ulong data_size)
{
    print_upgrade_hint("CDT");

    if (fw_type != FW_TYPE_CDT) {
		handle_wrong_fw_type("CDT");
        return RET_WRONG_FW_TYPE;
	}

	ADD_CMD_TO_LIST("flash 0:CDT 0x%lx 0x%lx", data_addr, data_size);

	if (!part_exists("0:CDT_1", 0))
		ADD_CMD_TO_LIST("flash 0:CDT_1 0x%lx 0x%lx", data_addr, data_size);

	return failsafe_run_command_list();
}

static int failsafe_write_ptable(ulong data_addr, ulong data_size)
{
	int ret;

	print_upgrade_hint("PTABLE");

	switch(fw_type) {
	case FW_TYPE_GPT:
		RETURN_IF_MMC_FLASH_NOT_FOUND;
		ret = make_gpt_write_cmd(data_addr, data_size);
		if (ret)
			return ret;
		break;
    case FW_TYPE_MIBIB_NAND:
        RETURN_IF_NAND_FLASH_NOT_FOUND;
		ADD_CMD_TO_LIST("flash 0:MIBIB 0x%lx 0x%lx", data_addr, data_size);
        break;
    case FW_TYPE_MIBIB_NOR:
        RETURN_IF_NOR_FLASH_NOT_FOUND;
		ADD_CMD_TO_LIST("flash 0:MIBIB 0x%lx 0x%lx", data_addr, data_size);
        break;
    default:
        handle_wrong_fw_type("Partition Table (GPT or MIBIB)");
        return RET_WRONG_FW_TYPE;
    }

	return failsafe_run_command_list();
}

static int failsafe_write_simg(ulong data_addr, ulong data_size)
{
	int ret;
	ulong writable_size;

	print_upgrade_hint("SIMG");

	switch (fw_type) {
	case FW_TYPE_SIMG_EMMC:
		RETURN_IF_MMC_FLASH_NOT_FOUND;
		ret = make_gpt_write_cmd(data_addr, data_size);
		if (ret)
			return ret;
		break;
	case FW_TYPE_SIMG_NAND:
		RETURN_IF_NAND_FLASH_NOT_FOUND;
		writable_size = get_nand_writable_data_size(data_size);
		ADD_CMD_TO_LIST("nand device %d && nand erase 0x0 0x%lx && nand write 0x%lx 0x0 0x%lx",
			CONFIG_NAND_FLASH_INFO_IDX, writable_size, data_addr, writable_size);
		break;
	case FW_TYPE_SIMG_NOR:
		RETURN_IF_NOR_FLASH_NOT_FOUND;
		ADD_CMD_TO_LIST("sf probe && sf update 0x%lx 0x0 0x%lx", data_addr, data_size);
		break;
	default:
		handle_wrong_fw_type("Single Image");
		return RET_WRONG_FW_TYPE;
	}

	return failsafe_run_command_list();
}

#endif /* !CONFIG_TARGET_IPQ5018_H3C_RT3000_B */

// =============================================================================
// 暴露给外部的 API
// =============================================================================

#ifdef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
static bool failsafe_initramfs_ram_available(rt3_hw_b_addr_t start, size_t size)
{
	return is_memory_region_available(start, size);
}

static void failsafe_initramfs_copy(rt3_hw_b_addr_t destination, rt3_hw_b_addr_t source,
				    size_t size)
{
	memmove_wd((void *)destination, (void *)source, size, CHUNKSZ);
}
#endif

int boot_from_mem(ulong data_addr)
{
	char rcmd[99];
#ifdef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
	ulong data_size = rt3_hw_b_initramfs_validated_size(
		&validated_initramfs, data_addr);
	rt3_hw_b_addr_t staged_addr;
	char original_bootargs[CONFIG_SYS_CBSIZE];
	char ram_bootargs[CONFIG_SYS_CBSIZE];
	const char *current_bootargs = getenv("bootargs");
	int ret;

	if (!failsafe_initramfs_is_validated(data_addr, data_size)) {
		failsafe_initramfs_invalidate();
		puts("Error: initramfs upload is no longer validated\n");
		return -EINVAL;
	}
	/* Bound and sanitize before staging so overflow cannot copy or boot. */
	if (strlcpy(original_bootargs, current_bootargs ? current_bootargs : "",
		    sizeof(original_bootargs)) >= sizeof(original_bootargs) ||
	    !rt3_hw_b_ram_bootargs(original_bootargs, ram_bootargs,
				   sizeof(ram_bootargs))) {
		failsafe_initramfs_invalidate();
		puts("Error: RAM bootargs exceed the bounded buffer\n");
		return -E2BIG;
	}
	/* Consume validation once before touching the staging window. */
	failsafe_initramfs_invalidate();
	if (!rt3_hw_b_stage_initramfs(data_addr, data_size,
				      CONFIG_SYS_SDRAM_BASE, gd->ram_size,
				      failsafe_initramfs_ram_available,
				      failsafe_initramfs_copy, &staged_addr)) {
		puts("Error: initramfs staging range is unavailable\n");
		return -EINVAL;
	}
	snprintf(rcmd, sizeof(rcmd), "bootm 0x%lx", (ulong)staged_addr);
	if (setenv("bootargs", ram_bootargs)) {
		puts("Error: could not set RAM bootargs\n");
		return -EINVAL;
	}
	puts("RAM initramfs bootargs prepared in volatile environment\n");
	ret = run_command(rcmd, 0);
	if (setenv("bootargs", original_bootargs)) {
		puts("Error: could not restore volatile bootargs\n");
		return -EIO;
	}
	return ret;
#else
	int ret;
	char bootm_arg[66];

	ret = config_select((unsigned int)data_addr, bootm_arg, sizeof(bootm_arg));
	if (!ret)
		snprintf(rcmd, sizeof(rcmd), "bootm %s", bootm_arg);
	else
		snprintf(rcmd, sizeof(rcmd), "bootm 0x%lx", data_addr);
#endif
	puts("\n********************************\n INITRAMFS BOOTING\n********************************\n");
	printf("\n### Executing: %s\n", rcmd);
	return run_command(rcmd, 0);
}

int failsafe_validate_image(upgrade_type_t upgrade_type, const char *filename,
		enum rt3_md_target metadata_target, const void *data_addr,
		ulong data_size, struct httpd_response *response)
{
	int ret;
#ifdef CONFIG_H3C_IPQ5018_COMMON
	enum rt3_md_kind md_kind = 0;
	const char *md_target = NULL;
	char commit_token[65] = { 0 }, digest_hex[65] = { 0 };
	u32 target_offset = 0, target_size = 0, second_target_offset = 0, second_target_size = 0;
	(void)filename;
#endif
#ifdef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
	failsafe_initramfs_invalidate();
	fw_type = data_addr && data_size >= sizeof(u32) ?
		check_fw_type((rt3_hw_b_addr_t)data_addr, data_size) : FW_TYPE_UNKNOWN;
#else
	fw_type = check_fw_type((uintptr_t)data_addr, data_size);
#endif
	memset(info, 0, sizeof(info));
	memset(resp, 0, sizeof(resp));
	httpd_debug("fw_type = %d (%s), data_addr = 0x%lx, data_size = %lu (0x%lx)\n",
		fw_type, fw_type_to_string(fw_type), (ulong)data_addr, data_size, data_size);
#ifdef CONFIG_H3C_IPQ5018_COMMON
#ifdef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
	failsafe_initramfs_invalidate();
#endif
	switch (upgrade_type) {
	case WEBFAILSAFE_UPGRADE_TYPE_UBOOT:
		md_kind=RT3_MD_UBOOT;
		md_target="0:APPSBL + 0:APPSBL_1";
		break;
	case WEBFAILSAFE_UPGRADE_TYPE_PTABLE: md_kind=RT3_MD_MIBIB; md_target="0:MIBIB"; break;
	case WEBFAILSAFE_UPGRADE_TYPE_ART: md_kind=RT3_MD_ART; md_target="0:ART"; break;
	case WEBFAILSAFE_UPGRADE_TYPE_CDT: md_kind=RT3_MD_CDT; md_target="0:CDT + 0:CDT_1"; break;
	case WEBFAILSAFE_UPGRADE_TYPE_OEMDATA:
		ret = failsafe_validate_oemdata(filename, data_addr, data_size);
		break;
#ifdef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
	case WEBFAILSAFE_UPGRADE_TYPE_INITRAMFS:
		rt3_metadata_invalidate();
		ret=failsafe_validate_initramfs(data_addr, data_size);
		break;
#endif
	default:
		rt3_metadata_invalidate();
		strlcpy(info, "{\"type\":\"read_only_stage0\"}", sizeof(info));
		ret=-EROFS; break;
	}
	if (md_kind) {
		if (data_size > 0xffffffffUL) ret=-EFBIG;
		else ret=rt3_metadata_validate_target(md_kind,metadata_target,data_addr,(u32)data_size,commit_token,digest_hex);
		if (!ret && rt3_metadata_pending_target(md_kind,&target_offset,&target_size,
			&second_target_offset,&second_target_size)) {
			rt3_metadata_invalidate();ret=-EINVAL;
		}
		if (ret) snprintf(info, sizeof(info), "{\"type\":\"%s\"}",
			rt3_metadata_validation_error(ret));
	}
#else
	switch (upgrade_type) {
	case WEBFAILSAFE_UPGRADE_TYPE_FIRMWARE: ret=failsafe_validate_firmware(data_addr,data_size); break;
	case WEBFAILSAFE_UPGRADE_TYPE_UBOOT: { int failsafe_uboot_board_check(const void *, ulong), failsafe_pad_tail_ff(const void *, ulong); ret=failsafe_validate_uboot(data_addr,data_size); if (!ret) ret=failsafe_uboot_board_check(data_addr,data_size); if (!ret) ret=failsafe_pad_tail_ff(data_addr,data_size); } break; /* both at the end of the file */
	case WEBFAILSAFE_UPGRADE_TYPE_ART: { int failsafe_pad_tail_ff(const void *, ulong); ret=failsafe_validate_art(data_addr,data_size); if (!ret) ret=failsafe_pad_tail_ff(data_addr,data_size); } break;
	case WEBFAILSAFE_UPGRADE_TYPE_CDT: { int failsafe_pad_tail_ff(const void *, ulong); ret=failsafe_validate_cdt(data_addr,data_size); if (!ret) ret=failsafe_pad_tail_ff(data_addr,data_size); } break;
	case WEBFAILSAFE_UPGRADE_TYPE_PTABLE: { int failsafe_pad_tail_ff(const void *, ulong); ret=failsafe_validate_ptable(data_addr,data_size); if (!ret) ret=failsafe_pad_tail_ff(data_addr,data_size); } break;
	case WEBFAILSAFE_UPGRADE_TYPE_SIMG: { int failsafe_pad_tail_ff(const void *, ulong); ret=failsafe_validate_simg(data_addr,data_size); if (!ret) ret=failsafe_pad_tail_ff(data_addr,data_size); } break;
	case WEBFAILSAFE_UPGRADE_TYPE_INITRAMFS: { int failsafe_initramfs_extent_check(const void *, ulong); ret=failsafe_validate_initramfs(data_addr,data_size); if (!ret) ret=failsafe_initramfs_extent_check(data_addr,data_size); } break;
	default: handle_wrong_upgrade_type(); ret=RET_WRONG_UPGRADE_TYPE; break;
	}
#endif
	if (!ret) {
		char md5_str[33];
#ifdef CONFIG_H3C_IPQ5018_COMMON
		const char *md_name = NULL;
#endif
		get_image_md5_str(data_addr, data_size, md5_str, sizeof(md5_str));
#ifdef CONFIG_H3C_IPQ5018_COMMON
#ifdef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
		if (upgrade_type == WEBFAILSAFE_UPGRADE_TYPE_INITRAMFS) {
			snprintf(info, sizeof(info),
				"{\"type\":\"initramfs\",\"size\":\"%lu\",\"md5\":\"%s\",\"name\":\"H3C HW-B Initramfs\",\"target\":\"RAM 0x44000000\"}",
				data_size, md5_str);
		} else
#endif
		if (upgrade_type == WEBFAILSAFE_UPGRADE_TYPE_OEMDATA)
			failsafe_oemdata_preview(info, sizeof(info), md5_str, data_size);
		else
		{
			md_name = rt3_metadata_preview_name(md_kind, data_addr, (u32)data_size);
			if (!md_name)
				md_name = "H3C U-Boot ELF";
			snprintf(info, sizeof(info),
				"{\"type\":\"%s\",\"size\":\"%lu\",\"md5\":\"%s\",\"name\":\"%s\",\"target\":\"%s\",\"target_offset\":\"0x%08x\",\"target_size\":\"0x%08x\",\"second_target_offset\":\"0x%08x\",\"second_target_size\":\"0x%08x\",\"sha256\":\"%s\",\"commit_token\":\"%s\"}",
				fw_type_to_string(fw_type), data_size, md5_str,
				md_name, md_target,target_offset,target_size,second_target_offset,second_target_size,digest_hex,commit_token);
		}
#else
		char esc_filename[512];
		json_escape(filename, esc_filename, sizeof(esc_filename));
		snprintf(info, sizeof(info),
			"{\"type\":\"%s\",\"size\":\"%lu\",\"md5\":\"%s\",\"name\":\"%s\"}",
			fw_type_to_string(fw_type), data_size, md5_str,
			esc_filename[0] ? esc_filename : "NONE");
#endif
	}
	snprintf(resp, sizeof(resp), "{\"status\":\"%s\",\"info\":%s}",
		 ret ? "fail" : "success", info);
	response->data = resp;
	response->size = strlen(response->data);
	return ret;
}

int failsafe_write_image(upgrade_type_t upgrade_type, ulong data_addr,
		ulong data_size, struct httpd_response *response)
{
    int ret;
	struct cmd_list cmdlist;

	runcmd = &cmdlist;
	runcmd->count = 0;
	#ifdef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
	fw_type = data_addr && data_size >= sizeof(u32) ?
		check_fw_type((rt3_hw_b_addr_t)data_addr, data_size) : FW_TYPE_UNKNOWN;
#else
	fw_type = check_fw_type((uintptr_t)data_addr, data_size);
#endif

	memset(info, 0, sizeof(info));
	memset(resp, 0, sizeof(resp));

#ifdef CONFIG_H3C_RESCUE_INITRAMFS_STAGE
	/* Only the audited OEM data restore writes from the web rescue here. */
	if (upgrade_type == WEBFAILSAFE_UPGRADE_TYPE_OEMDATA) {
		ret = failsafe_write_oemdata(data_addr, data_size);
	} else {
		strlcpy(info, "{\"type\":\"read_only_stage0\"}", sizeof(info));
		ret = -EROFS;
	}
#else
	switch (upgrade_type) {
    case WEBFAILSAFE_UPGRADE_TYPE_FIRMWARE:
        ret = failsafe_write_firmware(data_addr, data_size);
        break;
    case WEBFAILSAFE_UPGRADE_TYPE_UBOOT:
        ret = failsafe_write_uboot(data_addr, data_size);
        break;
    case WEBFAILSAFE_UPGRADE_TYPE_ART:
        ret = failsafe_write_art(data_addr, data_size);
        break;
    case WEBFAILSAFE_UPGRADE_TYPE_CDT:
        ret = failsafe_write_cdt(data_addr, data_size);
        break;
    case WEBFAILSAFE_UPGRADE_TYPE_PTABLE:
        ret = failsafe_write_ptable(data_addr, data_size);
        break;
    case WEBFAILSAFE_UPGRADE_TYPE_SIMG:
        ret = failsafe_write_simg(data_addr, data_size);
        break;
#ifdef CONFIG_H3C_IPQ5018_COMMON
    case WEBFAILSAFE_UPGRADE_TYPE_OEMDATA:
        ret = failsafe_write_oemdata(data_addr, data_size);
        break;
#endif
    default:
		handle_wrong_upgrade_type();
        ret = RET_WRONG_UPGRADE_TYPE;
	}

#endif
	if (ret) {
		snprintf(resp, sizeof(resp),
			"{\"status\":\"fail\",\"info\":%s}", info);
		response->data = resp;
	}

    return ret;
}

#if defined(CONFIG_SLOT_BACKEND_XIAOMI) || !defined(CONFIG_H3C_IPQ5018_COMMON)
#include <ubi_trimffs.h>
/*
 * UBI images on boards that do not use the H3C named writer. Pages that are
 * all 0xff in the image stay erased (programming them makes UBI hit ECC
 * errors on its first real write), bad blocks are skipped forward, and the
 * image must fit the good blocks of the partition before anything is erased.
 * The page decision is ubi_trimffs_plan() (host tested). Kept at the end of
 * the file so no ADD_CMD_TO_LIST above changes its __LINE__.
 */
struct ubi_wr {
	nand_info_t *nand;
	uint32_t base;
	const uint8_t *img;
	uint64_t run_phys;
	size_t run_img, run_len, run_len_req;
	uint8_t *pad;
};

/* Read back one page of the plan: written pages must hold the image (0xff
 * padded), skipped pages must still be erased. */
static int ubi_wr_check(void *c, uint64_t phys, size_t off, uint32_t n, int write)
{
	struct ubi_wr *w = c;
	size_t ws = w->nand->writesize, len = ws;
	loff_t pos = (loff_t)w->base + (loff_t)phys;
	int ret = nand_read(w->nand, pos, &len, w->pad);

	if ((ret && ret != -EUCLEAN) || len != ws) {
		printf("NAND read back failed at 0x%llx (%d)\n",
		       (unsigned long long)pos, ret);
		return ret && ret != -EUCLEAN ? ret : -EIO;
	}
	if (write ? memcmp(w->pad, w->img + off, n) ||
		    !ubi_trimffs_all_ff(w->pad + n, ws - n) :
		    !ubi_trimffs_all_ff(w->pad, ws)) {
		printf("NAND read back differs at 0x%llx\n", (unsigned long long)pos);
		return -EBADMSG;
	}
	return 0;
}

static int ubi_wr_isbad(void *c, uint32_t blk)
{
	struct ubi_wr *w = c;

	return nand_block_isbad(w->nand, (loff_t)w->base +
				(loff_t)blk * w->nand->erasesize);
}

static int ubi_wr_noop(void *c, uint64_t p, size_t o, uint32_t n, int w)
{
	return 0;
}

static int ubi_wr_flush(struct ubi_wr *w)
{
	size_t len = w->run_len;
	int ret;

	if (!len)
		return 0;
	w->run_len_req = len;
	w->run_len = 0;
	ret = nand_write(w->nand, (loff_t)w->base + w->run_phys, &len,
			 (u_char *)w->img + w->run_img);
	if (!ret && len != w->run_len_req)
		ret = -EIO;
	if (ret)
		printf("NAND write failed at 0x%llx (%d)\n",
		       (unsigned long long)(w->base + w->run_phys), ret);
	return ret;
}

static int ubi_wr_emit(void *c, uint64_t phys, size_t off, uint32_t n, int write)
{
	struct ubi_wr *w = c;
	size_t len = w->nand->writesize;
	int ret;

	if (!write)
		return ubi_wr_flush(w);
	if (n < len) {		/* last partial page: pad with 0xff */
		ret = ubi_wr_flush(w);
		if (ret)
			return ret;
		memset(w->pad, 0xff, len);
		memcpy(w->pad, w->img + off, n);
		return nand_write(w->nand, (loff_t)w->base + phys, &len, w->pad);
	}
	if (w->run_len && phys == w->run_phys + w->run_len &&
	    off == w->run_img + w->run_len) {
		w->run_len += n;
		return 0;
	}
	ret = ubi_wr_flush(w);
	w->run_phys = phys;
	w->run_img = off;
	w->run_len = n;
	return ret;
}

/* Erase the partition and write the image into it; the caller appends its
 * own commands (bootconfig / slot select) to the list afterwards. */
void slots_generic_invalidate_cache(void);
static int failsafe_ubi_install(const char *part, ulong data_addr, ulong data_size)
{
	nand_info_t *nand = &nand_info[CONFIG_NAND_FLASH_INFO_IDX];
	struct ubi_trimffs_stats st;
	struct ubi_wr w;
	uint32_t offset, size;
	int ret;

	slots_generic_invalidate_cache();
	if (getpart_offset_size((char *)part, &offset, &size)) {
		handle_part_not_found(part);
		return RET_PART_NOT_FOUND;
	}
	memset(&w, 0, sizeof(w));
	memset(&st, 0, sizeof(st));
	w.nand = nand;
	w.base = offset;
	w.img = (const uint8_t *)data_addr;
	ret = ubi_trimffs_plan(w.img, data_size, nand->writesize, nand->erasesize,
			       size / nand->erasesize, ubi_wr_isbad, &w,
			       ubi_wr_noop, &w, &st);
	if (ret == UBI_TRIMFFS_ENOSPC) {
		handle_file_too_big("firmware", data_size, part,
				    (unsigned long long)st.blocks_good * nand->erasesize);
		return RET_FILE_TOO_BIG;
	}
	if (ret)
		return RET_FAILURE;
	w.pad = malloc(nand->writesize);
	if (!w.pad)
		return RET_FAILURE;
	printf("UBI install into %s: %u pages written, %u all-0xff pages kept erased\n",
	       part, st.pages_written, st.pages_skipped);
	ADD_CMD_TO_LIST("nand device %d", CONFIG_NAND_FLASH_INFO_IDX);
	ADD_CMD_TO_LIST("nand erase 0x%x 0x%x", offset, size);
	ret = failsafe_run_command_list();
	runcmd->count = 0;
	if (!ret) {
		ret = ubi_trimffs_plan(w.img, data_size, nand->writesize,
				       nand->erasesize, size / nand->erasesize,
				       ubi_wr_isbad, &w, ubi_wr_emit, &w, &st);
		if (!ret)
			ret = ubi_wr_flush(&w);
		/* as "nand write" did (WITH_WR_VERIFY): read everything back
		 * before the caller switches the slot to this image */
		if (!ret)
			ret = ubi_trimffs_plan(w.img, data_size, nand->writesize,
					       nand->erasesize, size / nand->erasesize,
					       ubi_wr_isbad, &w, ubi_wr_check, &w, &st);
		if (!ret)
			printf("UBI install into %s: read back OK\n", part);
		if (ret)
			ret = RET_FAILURE;
	}
	free(w.pad);
	return ret;
}
#endif

#ifdef CONFIG_SLOT_BACKEND_XIAOMI
#include <slot_ops.h>
#include <slot_probe.h>
/*
 * Xiaomi slots: like stock OTA, write the slot that is not selected now and
 * boot it as a pending OTA, so the current system stays as the fallback: a
 * new system that fails to load is marked failed, one that loads but crashes
 * is dropped by the crash rule, and U-Boot goes back either way.
 */
int failsafe_write_firmware_xiaomi(ulong data_addr, ulong data_size)
{
	bool dual = smem_part_exists("rootfs_1");
	unsigned int slot = dual ? 1 - xiaomi_slot_select() : 0;
	char *part = slot ? "rootfs_1" : "rootfs";
	int ret;

	print_upgrade_hint("FIRMWARE");
	if (fw_type != FW_TYPE_UBI) {
		handle_wrong_fw_type("UBI");
		return RET_WRONG_FW_TYPE;
	}
	/* The slot flags live in the environment, which a failed probe restore
	 * left incomplete: do not choose a slot from it or save it. */
	if (slot_probe_env_broken()) {
		strlcpy(info, "{\"type\":\"environment_not_restored\"}", sizeof(info));
		return RET_FAILURE;
	}
	RETURN_IF_NAND_FLASH_NOT_FOUND;
	printf("Xiaomi slots: installing into %s (slot %u)\n", part, slot);
	ret = failsafe_ubi_install(part, data_addr, data_size);
	if (ret)
		return ret;
	ADD_CMD_TO_LIST(dual ? "xiaomi_slot ota %u" : "xiaomi_slot select %u", slot);
	return failsafe_run_command_list();
}
#endif

#if !defined(CONFIG_SLOT_BACKEND_XIAOMI) && !defined(CONFIG_H3C_IPQ5018_COMMON)
/* Other non-H3C boards: UBI image into "rootfs" (BOOTCONFIG picks the slot). */
int failsafe_write_firmware_ubi(ulong data_addr, ulong data_size)
{
	int ret;

	if (fw_type != FW_TYPE_UBI || !has_nand())
		return FAILSAFE_NOT_HANDLED;
	print_upgrade_hint("FIRMWARE");
	ret = failsafe_ubi_install("rootfs", data_addr, data_size);
	if (ret)
		return ret;
	if (validate_bootconfig())
		/* "rootfs" is the slot SBL booted: keep booting the one just
		 * written. Only that entry: the others were not rewritten. */
		ADD_CMD_TO_LIST("bootconfig set rootfs %u", bootconfig_booted_flag("rootfs"));
	return failsafe_run_command_list();
}
#endif

#ifdef CONFIG_H3C_IPQ5018_COMMON
#include <linux/mtd/mtd.h>
#include <u-boot/crc.h>
#include <rt3000_b_layout.h>
#include <rt3000_b_fw_write.h>
#include <ubi_trimffs.h>
#include <oemdata_restore.h>
/*
 * Restore of an OEM data partition (pdt_data, pdt_data_1, exp, plugin) from a
 * flash backup, chosen by file name. The target must be the exact OEM extent
 * (named SMEM entry) or, in the extra-large layout, lies inside the exact XL
 * rootfs. Pages that are all 0xff stay erased, bad blocks are skipped
 * forward, the image must fit before anything is erased, and every page is
 * read back. Kept at the end of the file: no ADD_CMD_TO_LIST above moves.
 */
static struct {
	int valid;
	const struct oemdata_part *part;
	ulong addr, size;
	u32 crc;
} oemdata_pending;

struct oemdata_io {
	struct mtd_info *mtd;
	uint64_t base;
	const uint8_t *img;
	uint8_t *want, *got;
	int verify;
	int bad_err;
	int io_err;
	u32 crc;
};

static int oemdata_resolve(const struct oemdata_part *p, struct oemdata_window *w)
{
	struct rt3_layout lay;
	struct oemdata_smem named = { 0 }, root = { 0 };
	u32 off, size;

	rt3_layout_invalidate_cache();
	if (rt3_layout_read(&lay) || lay.mode == RT3_LAYOUT_UNSUPPORTED)
		return OEMDATA_EXDEV;
	if (!getpart_offset_size((char *)p->name, &off, &size)) {
		named.have = 1;
		named.off = off;
		named.size = size;
	}
	if (!getpart_offset_size("rootfs", &off, &size)) {
		root.have = 1;
		root.off = off;
		root.size = size;
	}
	return oemdata_window(p, &named, &root, lay.mode == RT3_LAYOUT_SINGLE, w);
}

static void oemdata_fail(const char *what, const char *name, int err)
{
	snprintf(info, sizeof(info),
		"{\"type\":\"run_cmd_failed\",\"cmd\":\"restore OEM data %s\","
		"\"output\":\"%s (%d)\"}", name, what, err);
	printf("OEM data %s: %s (%d)\n", name, what, err);
}

static int oemdata_good_bytes(const struct oemdata_part *p, uint64_t *good_out)
{
	struct mtd_info *mtd = &nand_info[CONFIG_NAND_FLASH_INFO_IDX];
	uint64_t pos, good = 0;

	if (!p || !good_out || !mtd->erasesize ||
	    p->off > mtd->size || p->size > mtd->size - p->off ||
	    (p->off % mtd->erasesize) || (p->size % mtd->erasesize))
		return -EINVAL;
	for (pos = p->off; pos < p->off + p->size; pos += mtd->erasesize) {
		int bad = nand_block_isbad(mtd, (loff_t)pos);

		if (bad < 0)
			return bad;
		if (!bad)
			good += mtd->erasesize;
	}
	*good_out = good;
	return 0;
}

int failsafe_validate_oemdata(const char *filename, const void *data, ulong size)
{
	const struct oemdata_part *p = oemdata_find(filename);
	struct oemdata_window w;
	uint64_t good = 0;
	int ret;

	memset(&oemdata_pending, 0, sizeof(oemdata_pending));
	RETURN_IF_NAND_FLASH_NOT_FOUND;
	if (!p) {
		handle_wrong_fw_type(H3C_LAYOUT_OEMDATA_NAMES);
		return RET_WRONG_FW_TYPE;
	}
	if (!size || size > p->size) {
		handle_file_too_big("OEM data", size, p->name, p->size);
		return RET_FILE_TOO_BIG;
	}
	ret = oemdata_good_bytes(p, &good);
	if (ret) {
		oemdata_fail("failed to check bad blocks", p->name, ret);
		return RET_FAILURE;
	}
	if (!oemdata_size_ok(p, size, good)) {
		/* the whole extent is erased: a short file would lose the rest */
		oemdata_fail("the file is not a whole-partition backup", p->name, -EINVAL);
		return RET_FAILURE;
	}
	if (size > good) {
		handle_file_too_big("OEM data", size, p->name, good);
		return RET_FILE_TOO_BIG;
	}
	if (rt3_flash_reboot_required()) {
		oemdata_fail("the partition table changed, reboot first", p->name, -EAGAIN);
		return RET_FAILURE;
	}
	if (oemdata_resolve(p, &w)) {
		handle_part_not_found(p->name);
		return RET_PART_NOT_FOUND;
	}
	oemdata_pending.part = p;
	oemdata_pending.addr = (ulong)data;
	oemdata_pending.size = size;
	oemdata_pending.crc = crc32(0, data, size);
	oemdata_pending.valid = 1;
	return RET_SUCCESS;
}

void failsafe_oemdata_preview(char *out, size_t n, const char *md5, ulong size)
{
	const struct oemdata_part *p = oemdata_pending.part;

	snprintf(out, n,
		"{\"type\":\"OEM data\",\"size\":\"%lu\",\"md5\":\"%s\",\"name\":\"%s\"}",
		size, md5, p ? p->name : "");
}

static int oemdata_isbad(void *c, uint32_t blk)
{
	struct oemdata_io *io = c;
	int bad;

	if (io->bad_err)
		return 1;
	bad = nand_block_isbad(io->mtd,
			       (loff_t)io->base + (loff_t)blk * io->mtd->erasesize);
	if (bad < 0) {
		io->bad_err = bad;
		return 1;
	}
	return bad;
}

static int oemdata_emit(void *c, uint64_t phys, size_t off, uint32_t n, int write)
{
	struct oemdata_io *io = c;
	size_t ws = io->mtd->writesize, rl = 0;
	loff_t pos = (loff_t)io->base + (loff_t)phys;
	int ret;

	if (io->bad_err)
		return io->bad_err;
	if (write) {
		memset(io->want, 0xff, ws);
		memcpy(io->want, io->img + off, n);
	}
	if (!io->verify) {
		if (!write)
			return 0;
		ret = mtd_write(io->mtd, pos, ws, &rl, io->want);
		ret = ret ? ret : (rl == ws ? 0 : -EIO);
		if (ret)
			io->io_err = ret;
		return ret;
	}
	ret = mtd_read(io->mtd, pos, ws, &rl, io->got);
	if (ret && ret != -EUCLEAN) {
		io->io_err = ret;
		return ret;
	}
	if (rl != ws) {
		io->io_err = -EIO;
		return -EIO;
	}
	if (write) {
		if (memcmp(io->want, io->got, ws)) {
			io->io_err = -EBADMSG;
			return -EBADMSG;
		}
		io->crc = crc32(io->crc, io->got, ws);
	} else if (!ubi_trimffs_all_ff(io->got, ws)) {
		io->io_err = -EBADMSG;
		return -EBADMSG;
	}
	return 0;
}

static int oemdata_noop(void *c, uint64_t p, size_t o, uint32_t n, int w)
{
	return 0;
}

int failsafe_write_oemdata(ulong data_addr, ulong data_size)
{
	struct mtd_info *mtd = &nand_info[CONFIG_NAND_FLASH_INFO_IDX];
	const struct oemdata_part *p = oemdata_pending.part;
	struct ubi_trimffs_stats st;
	struct oemdata_window w;
	struct oemdata_io io;
	uint64_t pos;
	int ret, opened = 0;

	if (!oemdata_pending.valid || oemdata_pending.addr != data_addr ||
	    oemdata_pending.size != data_size ||
	    crc32(0, (const void *)data_addr, data_size) != oemdata_pending.crc) {
		oemdata_fail("the file changed after validation", p ? p->name : "", -EINVAL);
		return RET_UPLOAD_ID_MISMATCH;
	}
	oemdata_pending.valid = 0;
	RETURN_IF_NAND_FLASH_NOT_FOUND;
	if (!mtd->erasesize || !mtd->writesize ||
	    p->off > mtd->size || p->size > mtd->size - p->off ||
	    (p->off % mtd->erasesize) || (p->size % mtd->erasesize)) {
		oemdata_fail("invalid NAND geometry", p->name, -EINVAL);
		return RET_FAILURE;
	}
	if (rt3_flash_reboot_required() || oemdata_resolve(p, &w)) {
		handle_part_not_found(p->name);
		return RET_PART_NOT_FOUND;
	}
	memset(&io, 0, sizeof(io));
	memset(&st, 0, sizeof(st));
	io.mtd = mtd;
	io.base = p->off;
	io.img = (const uint8_t *)data_addr;
	ret = ubi_trimffs_plan(io.img, data_size, mtd->writesize, mtd->erasesize,
			       p->size / mtd->erasesize, oemdata_isbad, &io,
			       oemdata_noop, &io, &st);
	if (io.bad_err) {
		oemdata_fail("failed to check bad blocks, nothing was erased", p->name, io.bad_err);
		return RET_FAILURE;
	}
	if (ret == UBI_TRIMFFS_ENOSPC) {
		handle_file_too_big("OEM data", data_size, p->name,
				    (unsigned long long)st.blocks_good * mtd->erasesize);
		return RET_FILE_TOO_BIG;
	}
	if (ret)
		return RET_FAILURE;
	if (!oemdata_size_ok(p, data_size, (uint64_t)st.blocks_good * mtd->erasesize)) {
		oemdata_fail("the file is not a whole-partition backup", p->name, -EINVAL);
		return RET_FAILURE;
	}
	io.want = malloc(mtd->writesize);
	io.got = malloc(mtd->writesize);
	if (!io.want || !io.got) {
		oemdata_fail("out of memory", p->name, -ENOMEM);
		ret = RET_FAILURE;
		goto out;
	}
	printf("OEM data %s: window %s (0x%llx+0x%llx%s), %u pages written, %u all-0xff pages kept erased\n",
	       p->name, w.name, (unsigned long long)w.off, (unsigned long long)w.size,
	       w.xl ? ", XL" : "", st.pages_written, st.pages_skipped);
	ret = rt3_oemdata_write_window_open(mtd, w.name, w.off, w.size);
	if (ret) {
		oemdata_fail("write window refused, nothing was erased", p->name, ret);
		ret = RET_FAILURE;
		goto out;
	}
	opened = 1;
	for (pos = p->off; pos < p->off + p->size; pos += mtd->erasesize) {
		struct erase_info ei;
		int bad;

		bad = nand_block_isbad(mtd, (loff_t)pos);
		if (bad < 0) {
			oemdata_fail("failed to check bad blocks, the partition is incomplete", p->name, bad);
			ret = RET_FAILURE;
			goto out;
		}
		if (bad)
			continue;
		memset(&ei, 0, sizeof(ei));
		ei.mtd = mtd;
		ei.addr = (loff_t)pos;
		ei.len = mtd->erasesize;
		ret = mtd_erase(mtd, &ei);
		if (ret) {
			oemdata_fail("erase failed, the partition is incomplete", p->name, ret);
			ret = RET_FAILURE;
			goto out;
		}
	}
	ret = ubi_trimffs_plan(io.img, data_size, mtd->writesize, mtd->erasesize,
			       p->size / mtd->erasesize, oemdata_isbad, &io,
			       oemdata_emit, &io, &st);
	if (io.bad_err || ret) {
		oemdata_fail("write failed, the partition is incomplete", p->name,
			     io.bad_err ? io.bad_err : (io.io_err ? io.io_err : ret));
		ret = RET_FAILURE;
		goto out;
	}
	io.verify = 1;
	io.crc = 0;
	ret = ubi_trimffs_plan(io.img, data_size, mtd->writesize, mtd->erasesize,
			       p->size / mtd->erasesize, oemdata_isbad, &io,
			       oemdata_emit, &io, &st);
	if (io.bad_err || ret) {
		oemdata_fail("read back differs from the file", p->name,
			     io.bad_err ? io.bad_err : (io.io_err ? io.io_err : ret));
		ret = RET_FAILURE;
		goto out;
	}
	printf("OEM data %s: written and read back, crc32 of the written pages 0x%08x\n",
	       p->name, io.crc);
	ret = RET_SUCCESS;
out:
	if (opened) {
		int close_err;

		rt3_fw_write_window_close();
		close_err = rt3_fw_write_window_close_status();
		if (close_err && ret == RET_SUCCESS) {
			oemdata_fail("write protection restore failed, reboot required",
				     p->name, close_err);
			ret = RET_FAILURE;
		}
	}
	free(io.want);
	free(io.got);
	return ret;
}
#endif

#ifndef CONFIG_H3C_IPQ5018_COMMON
/*
 * Non-H3C web U-Boot update: board mark and 0xff page tail. Both are called
 * from the one-line cases of the non-H3C validate switch above, after the
 * upload is parsed and before /result writes it, and live here at the end of
 * the file so no ADD_CMD_TO_LIST above changes its __LINE__ (the H3C builds
 * stay byte-identical).
 */
#include <failsafe_board_mark.h>

/* The only copy of the mark prefix in the image: the check reads the prefix
 * from this object, sizeof() of the literal emits no second copy. */
const char failsafe_board_mark[] __attribute__((used)) =
	FAILSAFE_BOARD_MARK_PREFIX CONFIG_FAILSAFE_BOARD_ID;

int failsafe_uboot_board_check(const void *data_addr, ulong data_size)
{
	const size_t plen = sizeof(FAILSAFE_BOARD_MARK_PREFIX) - 1;
	const char *own = failsafe_board_mark + plen;
	char found[FAILSAFE_BOARD_MARK_ID_MAX + 1];
	const char *actual;
	int r = failsafe_board_mark_check(data_addr, data_size,
			failsafe_board_mark, plen, own, found, sizeof(found));

	if (r == FAILSAFE_BOARD_MARK_OK)
		return RET_SUCCESS;
	switch (r) {
	case FAILSAFE_BOARD_MARK_UNSET:
		actual = "(this U-Boot has no board id: install over TTL)"; break;
	case FAILSAFE_BOARD_MARK_MISSING:
		actual = "U-Boot ELF without board id (older build or other project)"; break;
	case FAILSAFE_BOARD_MARK_MULTIPLE:
		actual = "U-Boot ELF with several board ids"; break;
	case FAILSAFE_BOARD_MARK_BAD:
		actual = "U-Boot ELF with a damaged board id"; break;
	default:
		actual = found; break;	/* [a-z0-9_] only: JSON safe */
	}
	/* own is printed only when the check accepted it as [a-z0-9_]. */
	if (r == FAILSAFE_BOARD_MARK_UNSET)
		own = "(no valid board id)";
	snprintf(info, sizeof(info),
		 "{\"type\":\"wrong_file_type\",\"expected\":\"U-Boot ELF for %s\",\"actual\":\"%s\"}",
		 own, actual);
	printf("Error: U-Boot image is not for this board (expected %s, got %s)\n",
	       own, actual);
	return RET_WRONG_FW_TYPE;
}

/*
 * "nand write" programs whole pages and reads past the end of the file, so
 * the tail of the last page would hold whatever follows the upload in RAM
 * (the multipart boundary). Fill it with 0xff up to the NAND page size, at
 * least 4 KiB (a multiple of the 512 B eMMC block; SPI NOR writes the exact
 * length), so the flash holds the file padded like erased flash.
 */
#define FAILSAFE_PAD_ALIGN	4096UL

int failsafe_pad_tail_ff(const void *data_addr, ulong data_size)
{
	ulong addr = (ulong)data_addr, align = FAILSAFE_PAD_ALIGN, padded;

	if (has_nand() && nand_info[CONFIG_NAND_FLASH_INFO_IDX].writesize > align)
		align = nand_info[CONFIG_NAND_FLASH_INFO_IDX].writesize;
	padded = data_size + (align - data_size % align) % align;
	if (!data_size || padded < data_size || addr + padded < addr ||
	    !is_memory_region_available(addr, padded)) {
		strlcpy(info, "{\"type\":\"pad_failed\"}", sizeof(info));
		puts("Error: no RAM to pad the image to a full flash page\n");
		return RET_FAILURE;
	}
	memset((void *)(addr + data_size), 0xff, padded - data_size);
	return RET_SUCCESS;
}

#include <libfdt.h>

/*
 * INITRAMFS for a RAM boot: bootm reads the FIT by its own header, so the
 * whole device tree (header, structure and strings blocks) must lie inside
 * the uploaded file, which is what validation hashed. This U-Boot has no
 * FIT external data, so every sub-image is inside that tree.
 */
static u32 fs_be32(const u8 *p)
{
	return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

/*
 * Walk the whole structure block with byte reads and explicit bounds (the
 * libfdt walker of this tree can overflow on a huge property length): every
 * tag, node name and property value inside the block, every property name
 * offset inside the strings block and NUL terminated there, nodes balanced,
 * FDT_END last.
 */
static bool fs_fit_struct_ok(const u8 *fit)
{
	const u8 *st = fit + fdt_off_dt_struct(fit);
	const u8 *str = fit + fdt_off_dt_strings(fit);
	u32 ss = fdt_size_dt_struct(fit), strs = fdt_size_dt_strings(fit);
	u32 off = 0, depth = 0, tag, len, nameoff;
	const u8 *end;

	for (;;) {
		if (off > ss || ss - off < 4)
			return false;
		tag = fs_be32(st + off);
		off += 4;
		switch (tag) {
		case FDT_BEGIN_NODE:
			end = memchr(st + off, 0, ss - off);
			if (!end)
				return false;
			off = (u32)(end - st) + 1;
			depth++;
			break;
		case FDT_END_NODE:
			if (!depth)
				return false;
			depth--;
			break;
		case FDT_PROP:
			if (ss - off < 8)
				return false;
			len = fs_be32(st + off);
			nameoff = fs_be32(st + off + 4);
			off += 8;
			if (len > ss - off || nameoff >= strs ||
			    !memchr(str + nameoff, 0, strs - nameoff))
				return false;
			off += len;
			break;
		case FDT_NOP:
			break;
		case FDT_END:
			return depth == 0;
		default:
			return false;
		}
		off = (off + 3) & ~3U;	/* off <= ss here, ss < 4 GiB */
	}
}

/* The memory reserve map must end (an all-zero entry) inside the tree. */
static bool fs_fit_rsvmap_ok(const u8 *fit, u32 total)
{
	u32 off = fdt_off_mem_rsvmap(fit);
	int i;

	while (off <= total && total - off >= 16) {
		for (i = 0; i < 16 && !fit[off + i]; i++)
			;
		if (i == 16)
			return true;
		off += 16;
	}
	return false;
}

int failsafe_initramfs_extent_check(const void *data_addr, ulong data_size)
{
	const void *fit = data_addr;
	u32 total;

	if (data_size < sizeof(struct fdt_header) || fdt_magic(fit) != FDT_MAGIC)
		goto bad;
	total = fdt_totalsize(fit);
	/* v17+: the version whose header carries size_dt_struct, which the
	 * libfdt reads of this tree rely on for their bounds */
	if (total < sizeof(struct fdt_header) || total > data_size ||
	    fdt_version(fit) < 17 ||
	    fdt_off_mem_rsvmap(fit) > total ||
	    fdt_off_dt_struct(fit) > total ||
	    fdt_size_dt_struct(fit) > total - fdt_off_dt_struct(fit) ||
	    fdt_off_dt_strings(fit) > total ||
	    fdt_size_dt_strings(fit) > total - fdt_off_dt_strings(fit) ||
	    fdt_check_header(fit) ||
	    !fs_fit_rsvmap_ok(fit, total) || !fs_fit_struct_ok(fit))
		goto bad;
	return RET_SUCCESS;
bad:
	strlcpy(info, "{\"type\":\"invalid_initramfs\"}", sizeof(info));
	puts("Error: INITRAMFS FIT does not fit inside the uploaded file\n");
	return -EINVAL;
}
#endif
