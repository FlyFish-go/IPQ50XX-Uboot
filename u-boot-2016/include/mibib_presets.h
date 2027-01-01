/* SPDX-License-Identifier: GPL-2.0+ */
#ifndef __MIBIB_PRESETS_H__
#define __MIBIB_PRESETS_H__

#include <rt3000_mibib.h>

#define MIBIB_COPY_BYTES (4U * RT3_MIBIB_PAGE)

enum mibib_preset {
	MIBIB_PRESET_INVALID,
	MIBIB_PRESET_DUAL,
	MIBIB_PRESET_BIG,
	MIBIB_PRESET_XL,
};

/* Keep these IDs aligned with FAILSAFE_MIBIB_PROFILE in Kconfig. */
#define MIBIB_PROFILE_NX30 1
#define MIBIB_PROFILE_NX54 2
#define MIBIB_PROFILE_MR3000D 3
#define MIBIB_PROFILE_HW3000B1 4
#define MIBIB_PROFILE_MA3063 5
#define MIBIB_PROFILE_CR8806 6
#define MIBIB_PROFILE_ZN_M2 7
#define MIBIB_PROFILE_RAX3000Q 8
#define MIBIB_PROFILE_LYW_30M 9
#define MIBIB_PROFILE_TCL_T30_PRO 10
#define MIBIB_PROFILE_VS010 11

struct mibib_preset_part {
	char name[16];
	rt3_mibib_u32 start, blocks;
	rt3_mibib_u32 user_kib, spare_kib;
};

const struct mibib_preset_part *mibib_preset_parts(unsigned int profile, enum mibib_preset preset,
						  unsigned int *count);
void mibib_build_copy(rt3_mibib_u8 *out, const struct mibib_preset_part *parts,
		     unsigned int count, rt3_mibib_u32 age);
int mibib_preset_build(unsigned int profile, enum mibib_preset preset, rt3_mibib_u8 *out,
		       rt3_mibib_u32 size);
rt3_mibib_u32 mibib_preset_size(unsigned int profile);
int mibib_preset_first_copy(unsigned int valid, const rt3_mibib_u32 ages[2]);

int mibib_nand_check(const rt3_mibib_u8 *image, rt3_mibib_u32 size,
		    rt3_mibib_u32 nand_blocks);
int mibib_nand_check_layout(const rt3_mibib_u8 *image, rt3_mibib_u32 size,
			   const rt3_mibib_u8 *live, rt3_mibib_u32 nand_blocks);
int mibib_live_matches_parts(const struct mibib_preset_part *parts,
			     unsigned int count, const rt3_mibib_u8 *live,
			     rt3_mibib_u32 nand_blocks);
int mibib_live_matches_profile(unsigned int profile, const rt3_mibib_u8 *live,
			       rt3_mibib_u32 nand_blocks);

struct httpd_instance;
void mibib_preset_register(struct httpd_instance *inst);

#ifndef CONFIG_H3C_IPQ5018_COMMON
#include <stdbool.h>
bool mibib_guard_reboot_required(void);
const char *mibib_guard_preflight(const void *data, unsigned long size);
const char *mibib_guard_write(const void *data, unsigned long size);
#endif

#endif
