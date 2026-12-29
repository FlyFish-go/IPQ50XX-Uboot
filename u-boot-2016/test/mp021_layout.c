/* SPDX-License-Identifier: GPL-2.0+ */
#include <assert.h>
#include <stdio.h>
#include <mibib_presets.h>

static unsigned char image[4][RT3_MIBIB_SIZE];
int main(void)
{
	unsigned int a, b, n;
	const unsigned int blocks[] = { 0, 322, 644, 928 };
	const struct mibib_preset_part *p;
	unsigned char *live;

	for (a = 1; a <= 3; a++) {
		p = mibib_preset_parts(MIBIB_PROFILE_VS010, a, &n);
		assert(p && n == 19 - a && p[15].start == 72 && p[15].blocks == blocks[a]);
		assert(!mibib_preset_build(MIBIB_PROFILE_VS010, a, image[a], RT3_MIBIB_SIZE));
	}
	for (a = 1; a <= 3; a++) {
		live = image[a] + RT3_MIBIB_PAGE;
		for (b = 1; b <= 3; b++)
			assert(!mibib_nand_check_layout(image[b], RT3_MIBIB_SIZE, live, 1024));
		assert(mibib_nand_check_layout(image[1], RT3_MIBIB_SIZE, live, 2048));
	}
	live = image[1] + RT3_MIBIB_PAGE;
	assert(!mibib_preset_build(MIBIB_PROFILE_MR3000D, 1, image[0], RT3_MIBIB_SIZE));
	assert(mibib_nand_check_layout(image[0], RT3_MIBIB_SIZE, live, 1024));
	assert(mibib_nand_check_layout(image[3], RT3_MIBIB_SIZE, image[0]+RT3_MIBIB_PAGE, 1024));
	image[3][500] ^= 1;
	assert(mibib_nand_check_layout(image[3], RT3_MIBIB_SIZE, live, 1024));
	assert(fwrite(image[1], 1, RT3_MIBIB_SIZE, stdout) == RT3_MIBIB_SIZE);
	return 0;
}
