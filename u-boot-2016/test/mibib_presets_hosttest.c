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

	for (copy = 0; copy < 2; copy++)
		mibib_build_copy(image + copy * RT3_MIBIB_BLOCK, parts, count, copy);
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
	assert(mibib_preset_build(MIBIB_PROFILE_HW3000B1, MIBIB_PRESET_XL,
				  image, RT3_MIBIB_SIZE));
	assert(mibib_preset_first_copy(0, ages) == -1);
	assert(mibib_preset_first_copy(1, ages) == 1);
	assert(mibib_preset_first_copy(2, ages) == 0);
	assert(mibib_preset_first_copy(3, ages) == 0);
	ages[0] = 10;
	assert(mibib_preset_first_copy(3, ages) == 1);
	check_guard();
	check_zn_m2();
	puts("MIBIB presets and upload guard: OK");
	return 0;
}
