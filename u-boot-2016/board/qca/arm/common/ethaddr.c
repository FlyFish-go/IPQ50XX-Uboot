/*
 * Copyright (c) 2016-2017, 2020 The Linux Foundation. All rights reserved.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 and
 * only version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

#include <h3c_ethaddr.h>
#if defined(CONFIG_H3C_IPQ5018_COMMON) || defined(CONFIG_FAILSAFE_MAC_ENV_ONLY)
#include <h3c_board_profile.h>
#define RT3_MAC_BOARD_LABEL H3C_BOARD_LABEL
#endif

#include <common.h>
#include <net.h>
#include <asm/errno.h>
#include <nand.h>
#include <part.h>
#include <mmc.h>
#include <asm/arch-qca-common/smem.h>
#include <asm/arch-qca-common/qca_common.h>
#include <sdhci.h>
#ifdef CONFIG_IPQ_TINY_SPI_NOR
#include <spi.h>
#include <spi_flash.h>
#endif
#if defined(CONFIG_ART_COMPRESSED) &&	\
	(defined(CONFIG_GZIP) || defined(CONFIG_LZMA))
#ifndef CONFIG_COMPRESSED_LOAD_ADDR
#define CONFIG_COMPRESSED_LOAD_ADDR CONFIG_SYS_LOAD_ADDR
#endif
#include <mapmem.h>
#include <lzma/LzmaTools.h>
#endif
#ifdef CONFIG_QCA_MMC
#ifndef CONFIG_SDHCI_SUPPORT
extern qca_mmc mmc_host;
#else
extern  struct sdhci_host mmc_host;
#endif
#endif

#if defined(CONFIG_ETHADDR_ASCII) && !defined(CONFIG_H3C_IPQ5018_COMMON) && !defined(CONFIG_FAILSAFE_MAC_ENV_ONLY)
#include <linux/ctype.h>

/*
 * Some vendors leave ART empty and keep the base MAC as text
 * ("88:6E:DD:48:E7:B8") in their own NAND partition. Read it from there;
 * every further interface gets the base plus its index, as the OEM loader does.
 */
static int ethaddr_from_ascii_part(uchar *enetaddr, uint no_of_macs)
{
	char text[18];
	size_t len = sizeof(text) - 1;
	u32 start, size;
	loff_t off;
	uint i;
	int j;

	if (smem_getpart(CONFIG_ETHADDR_ASCII_PART, &start, &size) < 0)
		return -ENOENT;
	off = (loff_t)qca_smem_flash_info.flash_block_size * start +
	      CONFIG_ETHADDR_ASCII_OFFSET;
	j = nand_read(&nand_info[CONFIG_NAND_FLASH_INFO_IDX], off, &len,
		      (u_char *)text);
	/* -EUCLEAN: bit flips were corrected, the data is good */
	if ((j < 0 && j != -EUCLEAN) || len != sizeof(text) - 1)
		return -EIO;
	text[sizeof(text) - 1] = '\0';
	for (i = 0; i < sizeof(text) - 1; i++) {
		if (i % 3 == 2 ? text[i] != ':' : !isxdigit((uchar)text[i]))
			return -EINVAL;
	}
	eth_parse_enetaddr(text, enetaddr);
	if (!is_valid_ethaddr(enetaddr))
		return -EINVAL;
	for (i = 1; i < no_of_macs; i++) {
		uchar *mac = enetaddr + i * 6;

		memcpy(mac, mac - 6, 6);
		for (j = 5; j >= 0; j--)
			if (++mac[j])
				break;
	}
	printf("MAC: base %s from %s\n", text, CONFIG_ETHADDR_ASCII_PART);
	return 0;
}
#endif

/*
 * Gets the ethernet address from the ART partition table and return the value
 */
int get_eth_mac_address(uchar *enetaddr, uint no_of_macs)
{
#if defined(CONFIG_H3C_IPQ5018_COMMON) || defined(CONFIG_FAILSAFE_MAC_ENV_ONLY)
	uchar base_mac[6], mac[6];
	uint i;
	int using_temp_base = 0;

	if (!enetaddr || no_of_macs > 2)
		return -EINVAL;
	if (!no_of_macs)
		return 0;

	/*
	 * H3C factory MAC lives in APPSBLENV, not ART. Fall back to a RAM-only
	 * rescue address when missing/invalid so GMAC and web recovery stay
	 * reachable; persistence of temporary rescue MACs is blocked elsewhere.
	 */
	if (!eth_getenv_enetaddr("ethaddr", base_mac) ||
	    !h3c_mac_is_factory(base_mac)) {
		h3c_mac_get_rescue_temp(0, base_mac);
		if (eth_setenv_enetaddr("ethaddr", base_mac))
			return -EINVAL;
		using_temp_base = 1;
		printf("%s temporary ethaddr=%s (RAM only; do not save)\n",
		       RT3_MAC_BOARD_LABEL, H3C_RESCUE_TEMP_ETHADDR_STR);
	}
	memcpy(enetaddr, base_mac, sizeof(base_mac));

	for (i = 1; i < no_of_macs; i++) {
		if (eth_getenv_enetaddr("eth1addr", mac) &&
		    h3c_mac_is_factory(mac)) {
			memcpy(enetaddr + i * 6, mac, sizeof(mac));
			continue;
		}
		if (using_temp_base) {
			h3c_mac_get_rescue_temp(1, mac);
		} else {
			h3c_mac_next(base_mac, mac);
			if (!h3c_mac_is_factory(mac))
				h3c_mac_get_rescue_temp(1, mac);
		}
		/* The generic Ethernet layer otherwise reimports an OEM placeholder. */
		if (eth_setenv_enetaddr("eth1addr", mac))
			return -EINVAL;
		memcpy(enetaddr + i * 6, mac, sizeof(mac));
		if (h3c_mac_is_rescue_temp(mac))
			printf("%s temporary eth1addr=%s (RAM only; do not save)\n",
			       RT3_MAC_BOARD_LABEL, H3C_RESCUE_TEMP_ETH1ADDR_STR);
	}
	return 0;
#else

	s32 ret = 0 ;
	u32 start_blocks;
	u32 size_blocks;
	u32 length = (6 * no_of_macs);
	u32 flash_type;
	loff_t art_offset;
	qca_smem_flash_info_t *sfi = &qca_smem_flash_info;
#ifdef CONFIG_QCA_MMC
	block_dev_desc_t *blk_dev;
	disk_partition_t disk_info;
	struct mmc *mmc;
	char mmc_blks[512];
#endif
#ifdef CONFIG_IPQ_TINY_SPI_NOR
	struct spi_flash *flash = NULL;
#if defined(CONFIG_ART_COMPRESSED) && (defined(CONFIG_GZIP) || defined(CONFIG_LZMA))
	void *load_buf, *image_buf;
	unsigned long img_size;
	unsigned long desMaxSize;
#endif
#endif

	if (sfi->flash_type != SMEM_BOOT_MMC_FLASH) {
		if (qca_smem_flash_info.flash_type == SMEM_BOOT_SPI_FLASH)
			flash_type = CONFIG_SPI_FLASH_INFO_IDX;
		else if (qca_smem_flash_info.flash_type == SMEM_BOOT_NAND_FLASH)
			flash_type = CONFIG_NAND_FLASH_INFO_IDX;
		else if (qca_smem_flash_info.flash_type == SMEM_BOOT_QSPI_NAND_FLASH)
			flash_type = CONFIG_NAND_FLASH_INFO_IDX;
		else {
			printf("Unknown flash type\n");
			return -EINVAL;
		}

		ret = smem_getpart("0:ART", &start_blocks, &size_blocks);
		if (ret < 0) {
			printf("No ART partition found\n");
			return ret;
		}

		/*
		 * ART partition 0th position will contain Mac address.
		 */
		art_offset =
		((loff_t) qca_smem_flash_info.flash_block_size * start_blocks);

#ifdef CONFIG_IPQ_TINY_SPI_NOR
		flash = spi_flash_probe(CONFIG_SF_DEFAULT_BUS, CONFIG_SF_DEFAULT_CS,
				CONFIG_SF_DEFAULT_SPEED, CONFIG_SF_DEFAULT_MODE);
		if (flash == NULL){
			printf("No SPI flash device found\n");
			ret = -1;
		} else {
#if defined(CONFIG_ART_COMPRESSED) && (defined(CONFIG_GZIP) || defined(CONFIG_LZMA))
		image_buf = map_sysmem(CONFIG_COMPRESSED_LOAD_ADDR, 0);
		load_buf = map_sysmem(CONFIG_COMPRESSED_LOAD_ADDR + 0x100000, 0);
		img_size = qca_smem_flash_info.flash_block_size * size_blocks;
		desMaxSize = 0x100000;
		ret = spi_flash_read(flash, art_offset, img_size, image_buf);
		if (ret == 0) {
			ret = -1;
#ifdef CONFIG_GZIP
			ret = gunzip(load_buf, desMaxSize, image_buf, &img_size);
#endif
#ifdef CONFIG_LZMA
			if (ret != 0)
				ret = lzmaBuffToBuffDecompress(load_buf,
					(SizeT *)&desMaxSize,
					image_buf,
					(SizeT)img_size);
#endif
			if (ret == 0) {
				memcpy(enetaddr, load_buf, length);
			} else {
				printf("Invalid compression type..\n");
				ret = -1;
			}
		}
#else
		ret = spi_flash_read(flash, art_offset, length, enetaddr);
#endif
		}
		/*
		 * Avoid unused warning
		 */
		(void)flash_type;
#else
		ret = nand_read(&nand_info[flash_type],
				art_offset, &length, enetaddr);
#endif
		if (ret < 0)
			printf("ART partition read failed..\n");
#ifdef CONFIG_ETHADDR_ASCII
		if ((ret < 0 || !is_valid_ethaddr(enetaddr)) &&
		    ethaddr_from_ascii_part(enetaddr, no_of_macs) == 0)
			ret = 0;
#endif
#ifdef CONFIG_QCA_MMC
	} else {
		blk_dev = mmc_get_dev(mmc_host.dev_num);
		ret = get_partition_info_efi_by_name(blk_dev, "0:ART", &disk_info);
		/*
		 * ART partition 0th position will contain MAC address.
		 * Read 1 block.
		 */
		if (ret == 0) {
			mmc = mmc_host.mmc;
			ret = mmc->block_dev.block_read
				(mmc_host.dev_num, disk_info.start,
						1, mmc_blks);
			memcpy(enetaddr, mmc_blks, length);
                }
		if (ret < 0)
			printf("ART partition read failed..\n");
#endif
	}
	return ret;
#endif
}

void set_ethmac_addr(void)
{
#if defined(CONFIG_H3C_IPQ5018_COMMON) || defined(CONFIG_FAILSAFE_MAC_ENV_ONLY)
	/* Keep the ENV-managed ethaddr unchanged; GMAC reads it directly. */
	return;
#else
	int i, ret;
	uchar enetaddr[CONFIG_IPQ_NO_MACS * 6];
	uchar *mac_addr;
	char ethaddr[16] = "ethaddr";
	char mac[64];
	/* Get the MAC address from ART partition */
	ret = get_eth_mac_address(enetaddr, CONFIG_IPQ_NO_MACS);
	for (i = 0; (ret >= 0) && (i < CONFIG_IPQ_NO_MACS); i++) {
		mac_addr = &enetaddr[i * 6];
		if (!is_valid_ethaddr(mac_addr) || !h3c_mac_is_factory(mac_addr)) {
			printf("eth%d MAC Address from ART is not valid\n", i);
		} else {
			/*
			 * U-Boot uses these to patch the 'local-mac-address'
			 * dts entry for the ethernet entries, which in turn
			 * will be picked up by the HLOS driver
			 */
			snprintf(mac, sizeof(mac), "%x:%x:%x:%x:%x:%x",
					mac_addr[0], mac_addr[1],
					mac_addr[2], mac_addr[3],
					mac_addr[4], mac_addr[5]);
			setenv(ethaddr, mac);
		}
		snprintf(ethaddr, sizeof(ethaddr), "eth%daddr", (i + 1));
	}
#endif
}
