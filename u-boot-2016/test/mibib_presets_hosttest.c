// SPDX-License-Identifier: GPL-2.0+
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <mibib_presets.h>

#define MAX_MIBIB_SIZE 0x100000U
#define NAND_BLOCKS 1024U

static rt3_mibib_u8 image[MAX_MIBIB_SIZE];
static rt3_mibib_u8 reference[MAX_MIBIB_SIZE];

static void build(unsigned int profile, enum mibib_preset preset)
{
	rt3_mibib_u32 size = mibib_preset_size(profile);
	rt3_mibib_u32 ages[2];

	assert(!mibib_preset_build(profile, preset, image, size));
	assert(!rt3_mibib_check_sized(image, size, ages) && ages[0] == 0 && ages[1] == 1);
	assert(!mibib_nand_check(image, size, NAND_BLOCKS));
}

static void altered_layout(struct mibib_preset_part *parts, unsigned int count)
{
	unsigned int copy;

	memset(image, 0xff, RT3_MIBIB_SIZE);
	for (copy = 0; copy < 2; copy++)
		mibib_build_copy(image + copy * RT3_MIBIB_BLOCK, parts, count, copy);
}

static void swap_smem_pair(rt3_mibib_u8 *table, const char *a, const char *b)
{
	unsigned int count = table[12], i;
	rt3_mibib_u8 *ea = NULL, *eb = NULL, tmp[4];

	for (i = 0; i < count; i++) {
		rt3_mibib_u8 *e = table + 16 + i * 28;

		if (!strcmp((const char *)e, a))
			ea = e;
		else if (!strcmp((const char *)e, b))
			eb = e;
	}
	assert(ea && eb);
	memcpy(tmp, ea + 16, 4);
	memcpy(ea + 16, eb + 16, 4);
	memcpy(eb + 16, tmp, 4);
}

static void check_board_pair(unsigned int profile, enum mibib_preset merged,
			     rt3_mibib_u32 dual_blocks, rt3_mibib_u32 merged_blocks,
			     unsigned int tail_idx, const char *tail_name,
			     unsigned int head_idx, const char *head_name)
{
	const struct mibib_preset_part *dual_p, *merged_p;
	struct mibib_preset_part bad[32];
	rt3_mibib_u8 swapped[RT3_MIBIB_PAGE];
	rt3_mibib_u8 live_big[RT3_MIBIB_SIZE];
	unsigned int dual_n, merged_n, i, r_idx = 0;
	const rt3_mibib_u8 *live_dual = reference + RT3_MIBIB_PAGE;

	assert(mibib_preset_size(profile) == RT3_MIBIB_SIZE);
	dual_p = mibib_preset_parts(profile, MIBIB_PRESET_DUAL, &dual_n);
	merged_p = mibib_preset_parts(profile, merged, &merged_n);
	assert(dual_p && merged_p && dual_n == merged_n + 1);
	for (i = 0; i < merged_n; i++)
		if (!strcmp(merged_p[i].name, "rootfs"))
			r_idx = i;
	assert(!strcmp(dual_p[r_idx].name, "rootfs") && dual_p[r_idx].blocks == dual_blocks);
	assert(!strcmp(dual_p[r_idx + 1].name, "rootfs_1") && dual_p[r_idx + 1].blocks == dual_blocks);
	assert(!strcmp(merged_p[r_idx].name, "rootfs") && merged_p[r_idx].blocks == merged_blocks);
	assert(merged_p[r_idx].start == dual_p[r_idx].start);
	assert(merged_blocks == dual_blocks * 2);
	if (tail_name)
		assert(!strcmp(merged_p[tail_idx].name, tail_name) &&
		       merged_p[tail_idx].start == dual_p[tail_idx + 1].start &&
		       merged_p[tail_idx].blocks == dual_p[tail_idx + 1].blocks);
	if (head_name)
		assert(!strcmp(merged_p[head_idx].name, head_name) &&
		       merged_p[head_idx].start == dual_p[head_idx].start &&
		       merged_p[head_idx].blocks == dual_p[head_idx].blocks);

	assert(!mibib_preset_build(profile, MIBIB_PRESET_DUAL, reference, RT3_MIBIB_SIZE));
	assert(!mibib_live_matches_profile(profile, live_dual, NAND_BLOCKS));

	/* Forward switch: dual -> merged. */
	build(profile, merged);
	memcpy(live_big, image, RT3_MIBIB_SIZE);
	assert(!mibib_nand_check_layout(live_big, RT3_MIBIB_SIZE, live_dual, NAND_BLOCKS));
	assert(!mibib_live_matches_profile(profile, live_big + RT3_MIBIB_PAGE, NAND_BLOCKS));

	/* Rollback (switch-back): merged -> dual. */
	assert(!mibib_nand_check_layout(reference, RT3_MIBIB_SIZE,
					live_big + RT3_MIBIB_PAGE, NAND_BLOCKS));

	/* SBL-swapped rootfs/rootfs_1 and boot pairs in live SMEM. */
	memcpy(swapped, live_dual, RT3_MIBIB_PAGE);
	swap_smem_pair(swapped, "rootfs", "rootfs_1");
	swap_smem_pair(swapped, "0:APPSBL", "0:APPSBL_1");
	swap_smem_pair(swapped, "0:QSEE", "0:QSEE_1");
	assert(!mibib_live_matches_profile(profile, swapped, NAND_BLOCKS));
	assert(!mibib_nand_check_layout(live_big, RT3_MIBIB_SIZE, swapped, NAND_BLOCKS));
	assert(!mibib_nand_check_layout(reference, RT3_MIBIB_SIZE, swapped, NAND_BLOCKS));

	/* Candidate that swaps 0:APPSBL / 0:APPSBL_1 on flash must be rejected. */
	memcpy(bad, merged_p, merged_n * sizeof(*merged_p));
	bad[11].start = merged_p[12].start;
	bad[12].start = merged_p[11].start;
	altered_layout(bad, merged_n);
	assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE, live_dual, NAND_BLOCKS));
	assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE, swapped, NAND_BLOCKS));

	/* Deleting or moving OEM tail/head partitions must be rejected. */
	if (tail_name) {
		memcpy(bad, merged_p, merged_n * sizeof(*merged_p));
		altered_layout(bad, merged_n - 1);
		assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE, live_dual, NAND_BLOCKS));
		memcpy(bad, merged_p, merged_n * sizeof(*merged_p));
		bad[tail_idx].start++;
		bad[tail_idx].blocks--;
		bad[tail_idx].user_kib -= 128;
		altered_layout(bad, merged_n);
		assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE, live_dual, NAND_BLOCKS));
	} else {
		/* No trailing partition: still must not grow rootfs into NAND end reserve. */
		memcpy(bad, merged_p, merged_n * sizeof(*merged_p));
		bad[r_idx].blocks += 4;
		bad[r_idx].user_kib += 512;
		altered_layout(bad, merged_n);
		assert(!mibib_nand_check(image, RT3_MIBIB_SIZE, NAND_BLOCKS));
		assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE, live_dual, NAND_BLOCKS));
	}
	if (head_name) {
		memcpy(bad, merged_p, merged_n * sizeof(*merged_p));
		bad[head_idx].name[0] = 'x';
		altered_layout(bad, merged_n);
		assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE, live_dual, NAND_BLOCKS));
	}
}

static void check_non_h3c_profiles(void)
{
	static const unsigned int profiles[] = {
		MIBIB_PROFILE_MR3000D, MIBIB_PROFILE_HW3000B1, MIBIB_PROFILE_MA3063,
		MIBIB_PROFILE_CR8806, MIBIB_PROFILE_RAX3000Q, MIBIB_PROFILE_LYW_30M,
		MIBIB_PROFILE_TCL_T30_PRO,
	};
	unsigned int i, j;

	check_board_pair(MIBIB_PROFILE_RAX3000Q, MIBIB_PRESET_BIG,
			 384, 768, 16, "TZPARAM", 0, NULL);
	check_board_pair(MIBIB_PROFILE_MA3063, MIBIB_PRESET_BIG,
			 400, 800, 16, "ttyMTD", 0, NULL);
	check_board_pair(MIBIB_PROFILE_HW3000B1, MIBIB_PRESET_XL,
			 464, 928, 0, NULL, 0, NULL);
	check_board_pair(MIBIB_PROFILE_MR3000D, MIBIB_PRESET_XL,
			 464, 928, 0, NULL, 0, NULL);
	check_board_pair(MIBIB_PROFILE_LYW_30M, MIBIB_PRESET_BIG,
			 322, 644, 16, "plugins", 0, NULL);
	check_board_pair(MIBIB_PROFILE_TCL_T30_PRO, MIBIB_PRESET_BIG,
			 462, 924, 0, NULL, 15, "factory");
	check_board_pair(MIBIB_PROFILE_CR8806, MIBIB_PRESET_BIG,
			 288, 576, 19, "overlay", 15, "bdata");

	/* Cross-board live-table rejection (except MR3000D/HW3000B1 which share a table). */
	for (i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
		assert(!mibib_preset_build(profiles[i], MIBIB_PRESET_DUAL,
					   reference, RT3_MIBIB_SIZE));
		for (j = 0; j < sizeof(profiles) / sizeof(profiles[0]); j++) {
			int same = (i == j) ||
				(profiles[i] == MIBIB_PROFILE_MR3000D && profiles[j] == MIBIB_PROFILE_HW3000B1) ||
				(profiles[i] == MIBIB_PROFILE_HW3000B1 && profiles[j] == MIBIB_PROFILE_MR3000D);
			int rc = mibib_live_matches_profile(profiles[j],
							    reference + RT3_MIBIB_PAGE,
							    NAND_BLOCKS);
			assert(same ? rc == 0 : rc != 0);
		}
	}

	/* Tables missing rootfs entirely must always be rejected. */
	{
		const struct mibib_preset_part *parts;
		struct mibib_preset_part no_root[32];
		unsigned int count;

		parts = mibib_preset_parts(MIBIB_PROFILE_MR3000D, MIBIB_PRESET_DUAL, &count);
		memcpy(no_root, parts, 15 * sizeof(*parts));
		altered_layout(no_root, 15);
		memcpy(reference, image, RT3_MIBIB_SIZE);
		assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE,
					       reference + RT3_MIBIB_PAGE, NAND_BLOCKS));
	}
}

static void check_zn_m2(void)
{
	const struct mibib_preset_part *parts;
	const rt3_mibib_u8 *live = reference + RT3_MIBIB_PAGE;
	unsigned int count, i;

	assert(mibib_preset_size(MIBIB_PROFILE_ZN_M2) == MAX_MIBIB_SIZE);
	assert(!mibib_preset_build(MIBIB_PROFILE_ZN_M2, MIBIB_PRESET_DUAL,
				   reference, MAX_MIBIB_SIZE));
	parts = mibib_preset_parts(MIBIB_PROFILE_ZN_M2, MIBIB_PRESET_BIG, &count);
	assert(parts && count == 19);
	assert(!strcmp(parts[16].name, "rootfs") && parts[16].start == 140 &&
	       parts[16].blocks == 772 && parts[16].user_kib == 0x17e00 &&
	       parts[16].spare_kib == 0x400);
	assert(!strcmp(parts[17].name, "0:ETHPHYFW") && parts[17].start == 912 &&
	       parts[17].blocks == 4);
	assert(!strcmp(parts[18].name, "0:CTCCFW") && parts[18].start == 916 &&
	       parts[18].blocks == 82);
	build(MIBIB_PROFILE_ZN_M2, MIBIB_PRESET_BIG);
	assert(!mibib_nand_check_layout(image, MAX_MIBIB_SIZE, live, NAND_BLOCKS));
	assert(!mibib_nand_check_layout(reference, MAX_MIBIB_SIZE,
				       image + RT3_MIBIB_PAGE, NAND_BLOCKS));
	assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE, live, NAND_BLOCKS));
	for (i = RT3_MIBIB_SIZE; i < MAX_MIBIB_SIZE; i += RT3_MIBIB_BLOCK) {
		image[i] = 0;
		assert(mibib_nand_check_layout(image, MAX_MIBIB_SIZE, live, NAND_BLOCKS));
		image[i] = 0xff;
	}
}

static void check_guard(void)
{
	const struct mibib_preset_part *parts;
	struct mibib_preset_part bad[32];
	const rt3_mibib_u8 *live = reference + RT3_MIBIB_PAGE;
	unsigned int count;

	parts = mibib_preset_parts(MIBIB_PROFILE_MR3000D, MIBIB_PRESET_DUAL, &count);
	assert(parts && count == 17 && parts[15].start == 72 && parts[16].start == 536);
	assert(!mibib_preset_build(MIBIB_PROFILE_MR3000D, MIBIB_PRESET_DUAL,
				   reference, RT3_MIBIB_SIZE));
	build(MIBIB_PROFILE_MR3000D, MIBIB_PRESET_XL);
	assert(!mibib_nand_check_layout(image, RT3_MIBIB_SIZE, live, NAND_BLOCKS));
	assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE, live, 999));
	assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE - 1, live, NAND_BLOCKS));
	image[RT3_MIBIB_PAGE + 20] ^= 1; /* CRC mismatch. */
	assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE, live, NAND_BLOCKS));
	image[RT3_MIBIB_PAGE + 20] ^= 1;
	image[RT3_MIBIB_SIZE - 1] = 0;
	assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE, live, NAND_BLOCKS));
	image[RT3_MIBIB_SIZE - 1] = 0xff;

	/* Rejected even with valid copy CRCs and internally consistent rows. */
	memcpy(bad, parts, count * sizeof(*parts));
	bad[0].blocks--;
	bad[0].user_kib -= 128;
	altered_layout(bad, count);
	assert(!mibib_nand_check(image, RT3_MIBIB_SIZE, NAND_BLOCKS));
	assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE, live, NAND_BLOCKS));
	build(MIBIB_PROFILE_NX30, MIBIB_PRESET_DUAL);
	assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE, live, NAND_BLOCKS));

	/* Before-rootfs bdata and after-rootfs overlay/data must both survive. */
	assert(!mibib_preset_build(MIBIB_PROFILE_CR8806, MIBIB_PRESET_DUAL,
				   reference, RT3_MIBIB_SIZE));
	build(MIBIB_PROFILE_CR8806, MIBIB_PRESET_DUAL);
	assert(!mibib_nand_check_layout(image, RT3_MIBIB_SIZE, live, NAND_BLOCKS));
	parts = mibib_preset_parts(MIBIB_PROFILE_CR8806, MIBIB_PRESET_DUAL, &count);
	memcpy(bad, parts, count * sizeof(*parts));
	bad[15].name[0] = 'x';
	altered_layout(bad, count);
	assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE, live, NAND_BLOCKS));
	altered_layout(bad, count - 1);
	assert(mibib_nand_check_layout(image, RT3_MIBIB_SIZE, live, NAND_BLOCKS));
	memcpy(bad, parts, count * sizeof(*parts));
	bad[19].blocks++;
	altered_layout(bad, count);
	assert(mibib_nand_check(image, RT3_MIBIB_SIZE, NAND_BLOCKS));
}

int main(int argc, char **argv)
{
	rt3_mibib_u32 ages[2] = { 0, 1 };
	FILE *file;

	if (argc == 5) {
		unsigned int profile = strtoul(argv[2], NULL, 10);
		enum mibib_preset preset = strtoul(argv[3], NULL, 10);
		rt3_mibib_u32 size = mibib_preset_size(profile);

		build(profile, preset);
		if (!strcmp(argv[1], "--generate")) {
			file = fopen(argv[4], "wb");
			assert(file && fwrite(image, 1, size, file) == size);
		} else {
			assert(!strcmp(argv[1], "--compare"));
			file = fopen(argv[4], "rb");
			assert(file && fread(reference, 1, size, file) == size);
			assert(fgetc(file) == EOF && !ferror(file));
			assert(!memcmp(reference, image, size));
			printf("OEM MIBIB profile %u: all %u bytes match\n", profile, size);
		}
		assert(!fclose(file));
		return 0;
	}

	assert(argc == 1);
	assert(mibib_preset_build(0, MIBIB_PRESET_DUAL, image, RT3_MIBIB_SIZE));
	assert(mibib_preset_build(MIBIB_PROFILE_NX54, MIBIB_PRESET_XL,
				  image, RT3_MIBIB_SIZE));
	assert(!mibib_preset_build(MIBIB_PROFILE_HW3000B1, MIBIB_PRESET_XL,
				   image, RT3_MIBIB_SIZE));
	assert(mibib_preset_build(MIBIB_PROFILE_HW3000B1, MIBIB_PRESET_BIG,
				  image, RT3_MIBIB_SIZE));
	assert(mibib_preset_build(MIBIB_PROFILE_RAX3000Q, MIBIB_PRESET_XL,
				  image, RT3_MIBIB_SIZE));
	assert(mibib_preset_build(MIBIB_PROFILE_MA3063, MIBIB_PRESET_XL,
				  image, RT3_MIBIB_SIZE));
	assert(mibib_preset_build(MIBIB_PROFILE_LYW_30M, MIBIB_PRESET_XL,
				  image, RT3_MIBIB_SIZE));
	assert(mibib_preset_build(MIBIB_PROFILE_TCL_T30_PRO, MIBIB_PRESET_XL,
				  image, RT3_MIBIB_SIZE));
	assert(mibib_preset_build(MIBIB_PROFILE_CR8806, MIBIB_PRESET_XL,
				  image, RT3_MIBIB_SIZE));
	assert(mibib_preset_first_copy(0, ages) == -1);
	assert(mibib_preset_first_copy(1, ages) == 1);
	assert(mibib_preset_first_copy(2, ages) == 0);
	assert(mibib_preset_first_copy(3, ages) == 0);
	ages[0] = 10;
	assert(mibib_preset_first_copy(3, ages) == 1);
	check_guard();
	check_zn_m2();
	check_non_h3c_profiles();
	puts("MIBIB presets and upload guard: OK");
	return 0;
}
