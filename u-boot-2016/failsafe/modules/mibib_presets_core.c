// SPDX-License-Identifier: GPL-2.0+
#include <mibib_presets.h>
#ifdef RT3_MIBIB_HOST_TEST
#include <string.h>
#else
#include <common.h>
#endif

/* CMCC MR3000D-CI. System-table units are 128 KiB erase blocks. */
#define BOOT_PARTITIONS \
	{ "0:SBL1",        0,   4, 0x100, 0x100 }, \
	{ "0:MIBIB",       4,   4, 0x100, 0x100 }, \
	{ "0:BOOTCONFIG",  8,   2, 0x080, 0x080 }, \
	{ "0:BOOTCONFIG1", 10,  2, 0x080, 0x080 }, \
	{ "0:QSEE",        12,  8, 0x200, 0x200 }, \
	{ "0:QSEE_1",      20,  8, 0x200, 0x200 }, \
	{ "0:DEVCFG",      28,  2, 0x080, 0x080 }, \
	{ "0:DEVCFG_1",    30,  2, 0x080, 0x080 }, \
	{ "0:CDT",         32,  2, 0x080, 0x080 }, \
	{ "0:CDT_1",       34,  2, 0x080, 0x080 }, \
	{ "0:APPSBLENV",   36,  4, 0x100, 0x100 }, \
	{ "0:APPSBL",      40, 10, 0x400, 0x100 }, \
	{ "0:APPSBL_1",    50, 10, 0x400, 0x100 }, \
	{ "0:ART",         60,  8, 0x200, 0x200 }, \
	{ "0:TRAINING",    68,  4, 0x100, 0x100 }

#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_VS010
/* Both MP02.1 dumps use 322 + 322 + 286 erase blocks after TRAINING. */
static const struct mibib_preset_part vs_dual[] = {
	BOOT_PARTITIONS,
	{ "rootfs",    72, 322, 0xa000, 0x100 },
	{ "rootfs_1", 394, 322, 0xa000, 0x100 },
	{ "plugins",  716, 286, 0x8e00, 0x100 },
};
static const struct mibib_preset_part vs_big[] = {
	BOOT_PARTITIONS,
	{ "rootfs",    72, 644, 0x14100, 0x100 },
	{ "plugins",  716, 286, 0x8e00, 0x100 },
};
#endif

#define ROOT_58_DUAL \
	{ "rootfs",    72, 464, 0xe700, 0x100 }, \
	{ "rootfs_1", 536, 464, 0xe700, 0x100 }

#define ROOT_XL { "rootfs", 72, 928, 0x1cf00, 0x100 }

#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_NX30
#define NX30_TAIL \
	{ "pdt_data",   712,  48, 0x1400, 0x400 }, \
	{ "pdt_data_1", 760,  48, 0x1400, 0x400 }, \
	{ "exp",        808,   8,  0x200, 0x200 }, \
	{ "plugin",     816, 184, 0x5800, 0x400 }
static const struct mibib_preset_part nx30_dual[] = {
	BOOT_PARTITIONS,
	{ "rootfs",    72, 320, 0x9f00, 0x100 },
	{ "rootfs_1", 392, 320, 0x9f00, 0x100 },
	NX30_TAIL,
};

static const struct mibib_preset_part nx30_big[] = {
	BOOT_PARTITIONS,
	{ "rootfs", 72, 640, 0x13f00, 0x100 },
	NX30_TAIL,
};
#endif

#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_NX54
static const struct mibib_preset_part nx54_dual[] = {
	BOOT_PARTITIONS,
	{ "rootfs",      72, 362, 0xb400, 0x100 },
	{ "rootfs_1",   434, 362, 0xb400, 0x100 },
	{ "pdt_data",   796,  72, 0x1fc0, 0x400 },
	{ "pdt_data_1", 868,  72, 0x1fc0, 0x400 },
	{ "exp",        940,   8,  0x200, 0x200 },
};
static const struct mibib_preset_part nx54_big[] = {
	BOOT_PARTITIONS,
	{ "rootfs",      72, 724, 0x16900, 0x100 },
	{ "pdt_data",   796,  72, 0x1fc0, 0x400 },
	{ "pdt_data_1", 868,  72, 0x1fc0, 0x400 },
	{ "exp",        940,   8,  0x200, 0x200 },
};
#endif

#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_MR3000D || \
	CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_HW3000B1
/* The two factory dumps are byte-identical (no trailing OEM partitions). */
static const struct mibib_preset_part cmcc_58_dual[] = {
	BOOT_PARTITIONS,
	ROOT_58_DUAL,
};
#endif

#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_MR3000D || \
	CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_HW3000B1 || \
	CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_NX30 || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_VS010
static const struct mibib_preset_part xl[] = {
	BOOT_PARTITIONS,
	ROOT_XL,
};
#endif

#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_MA3063
#define MA3063_TAIL \
	{ "ttyMTD",      872,   9,  0x400, 0x080 }, \
	{ "productinfo", 881,   4,  0x100, 0x100 }, \
	{ "data",        885, 130, 0x4000, 0x100 }
static const struct mibib_preset_part ma3063_dual[] = {
	BOOT_PARTITIONS,
	{ "rootfs",       72, 400, 0xc700, 0x100 },
	{ "rootfs_1",    472, 400, 0xc700, 0x100 },
	MA3063_TAIL,
};

static const struct mibib_preset_part ma3063_big[] = {
	BOOT_PARTITIONS,
	{ "rootfs",       72, 800, 0x18f00, 0x100 },
	MA3063_TAIL,
};
#endif

#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_CR8806
#define CR8806_HEAD \
	{ "bdata",     72,   4,  0x100, 0x100 }, \
	{ "crash",     76,   4,  0x100, 0x100 }, \
	{ "crash_log", 80,   4,  0x100, 0x100 }
#define CR8806_TAIL \
	{ "overlay",  660, 248, 0x7b00, 0x100 }, \
	{ "data",     908, 108, 0x3500, 0x100 }
static const struct mibib_preset_part cr8806_dual[] = {
	BOOT_PARTITIONS,
	CR8806_HEAD,
	{ "rootfs",    84, 288, 0x8f00, 0x100 },
	{ "rootfs_1", 372, 288, 0x8f00, 0x100 },
	CR8806_TAIL,
};

static const struct mibib_preset_part cr8806_big[] = {
	BOOT_PARTITIONS,
	CR8806_HEAD,
	{ "rootfs",    84, 576, 0x11f00, 0x100 },
	CR8806_TAIL,
};
#endif

#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_RAX3000Q
#define RAX3000Q_TAIL \
	{ "TZPARAM",  840,  82, 0x2800, 0x100 }, \
	{ "TZBAK",    922,  82, 0x2800, 0x100 }
static const struct mibib_preset_part rax3000q_dual[] = {
	BOOT_PARTITIONS,
	{ "rootfs",    72, 384, 0xbf00, 0x100 },
	{ "rootfs_1", 456, 384, 0xbf00, 0x100 },
	RAX3000Q_TAIL,
};

static const struct mibib_preset_part rax3000q_big[] = {
	BOOT_PARTITIONS,
	{ "rootfs",    72, 768, 0x17f00, 0x100 },
	RAX3000Q_TAIL,
};
#endif

#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_LYW_30M
#define LYW_30M_TAIL \
	{ "plugins",  716, 286, 0x8e00, 0x100 }
static const struct mibib_preset_part lyw_30m_dual[] = {
	BOOT_PARTITIONS,
	{ "rootfs",    72, 322, 0xa000, 0x100 },
	{ "rootfs_1", 394, 322, 0xa000, 0x100 },
	LYW_30M_TAIL,
};

static const struct mibib_preset_part lyw_30m_big[] = {
	BOOT_PARTITIONS,
	{ "rootfs",    72, 644, 0x14100, 0x100 },
	LYW_30M_TAIL,
};
#endif

#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_TCL_T30_PRO
#define TCL_T30_PRO_HEAD \
	{ "factory",   72,   4,  0x100, 0x100 }
static const struct mibib_preset_part tcl_t30_pro_dual[] = {
	BOOT_PARTITIONS,
	TCL_T30_PRO_HEAD,
	{ "rootfs",    76, 462, 0xe600, 0x100 },
	{ "rootfs_1", 538, 462, 0xe600, 0x100 },
};

static const struct mibib_preset_part tcl_t30_pro_big[] = {
	BOOT_PARTITIONS,
	TCL_T30_PRO_HEAD,
	{ "rootfs",    76, 924, 0x1cd00, 0x100 },
};
#endif

#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_ZN_M2
#define ZN_M2_BOOT_PARTITIONS \
	{ "0:SBL1",        0,  12,  0x300, 0x300 }, \
	{ "0:MIBIB",      12,   8,  0x200, 0x200 }, \
	{ "0:BOOTCONFIG", 20,   4,  0x100, 0x100 }, \
	{ "0:BOOTCONFIG1",24,   4,  0x100, 0x100 }, \
	{ "0:QSEE",       28,  28,  0x700, 0x700 }, \
	{ "0:QSEE_1",     56,  28,  0x700, 0x700 }, \
	{ "0:DEVCFG",     84,   4,  0x100, 0x100 }, \
	{ "0:DEVCFG_1",   88,   4,  0x100, 0x100 }, \
	{ "0:RPM",        92,   4,  0x100, 0x100 }, \
	{ "0:RPM_1",      96,   4,  0x100, 0x100 }, \
	{ "0:CDT",       100,   4,  0x100, 0x100 }, \
	{ "0:CDT_1",     104,   4,  0x100, 0x100 }, \
	{ "0:APPSBLENV", 108,   4,  0x100, 0x100 }, \
	{ "0:APPSBL",    112,  12,  0x300, 0x300 }, \
	{ "0:APPSBL_1",  124,  12,  0x300, 0x300 }, \
	{ "0:ART",       136,   4,  0x100, 0x100 }

#define ZN_M2_TAIL \
	{ "0:ETHPHYFW",  912,   4,  0x100, 0x100 }, \
	{ "0:CTCCFW",    916,  82, 0x2800, 0x100 }

static const struct mibib_preset_part zn_m2_dual[] = {
	ZN_M2_BOOT_PARTITIONS,
	{ "rootfs",      140, 386, 0xbd00, 0x400 },
	{ "rootfs_1",    526, 386, 0xbd00, 0x400 },
	ZN_M2_TAIL,
};

static const struct mibib_preset_part zn_m2_big[] = {
	ZN_M2_BOOT_PARTITIONS,
	/* Merge both slots and keep one 1 MiB rootfs spare allowance. */
	{ "rootfs",      140, 772, 0x17e00, 0x400 },
	ZN_M2_TAIL,
};
#endif

#define RETURN_PARTS(rows) do { *count = sizeof(rows) / sizeof((rows)[0]); return rows; } while (0)

const struct mibib_preset_part *mibib_preset_parts(unsigned int profile,
						  enum mibib_preset preset,
						  unsigned int *count)
{
	switch (profile) {
#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_VS010
	case MIBIB_PROFILE_VS010:
		if (preset == MIBIB_PRESET_DUAL)
			RETURN_PARTS(vs_dual);
		if (preset == MIBIB_PRESET_BIG)
			RETURN_PARTS(vs_big);
		if (preset == MIBIB_PRESET_XL)
			RETURN_PARTS(xl);
		break;
#endif
#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_NX30
	case MIBIB_PROFILE_NX30:
		if (preset == MIBIB_PRESET_DUAL)
			RETURN_PARTS(nx30_dual);
		if (preset == MIBIB_PRESET_BIG)
			RETURN_PARTS(nx30_big);
		if (preset == MIBIB_PRESET_XL)
			RETURN_PARTS(xl);
		break;
#endif
#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_NX54
	case MIBIB_PROFILE_NX54:
		if (preset == MIBIB_PRESET_DUAL)
			RETURN_PARTS(nx54_dual);
		if (preset == MIBIB_PRESET_BIG)
			RETURN_PARTS(nx54_big);
		break;
#endif
#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_MR3000D
	case MIBIB_PROFILE_MR3000D:
		if (preset == MIBIB_PRESET_DUAL)
			RETURN_PARTS(cmcc_58_dual);
		if (preset == MIBIB_PRESET_XL)
			RETURN_PARTS(xl);
		break;
#endif
#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_HW3000B1
	case MIBIB_PROFILE_HW3000B1:
		if (preset == MIBIB_PRESET_DUAL)
			RETURN_PARTS(cmcc_58_dual);
		if (preset == MIBIB_PRESET_XL)
			RETURN_PARTS(xl);
		break;
#endif
#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_MA3063
	case MIBIB_PROFILE_MA3063:
		if (preset == MIBIB_PRESET_DUAL)
			RETURN_PARTS(ma3063_dual);
		if (preset == MIBIB_PRESET_BIG)
			RETURN_PARTS(ma3063_big);
		break;
#endif
#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_CR8806
	case MIBIB_PROFILE_CR8806:
		if (preset == MIBIB_PRESET_DUAL)
			RETURN_PARTS(cr8806_dual);
		if (preset == MIBIB_PRESET_BIG)
			RETURN_PARTS(cr8806_big);
		break;
#endif
#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_RAX3000Q
	case MIBIB_PROFILE_RAX3000Q:
		if (preset == MIBIB_PRESET_DUAL)
			RETURN_PARTS(rax3000q_dual);
		if (preset == MIBIB_PRESET_BIG)
			RETURN_PARTS(rax3000q_big);
		break;
#endif
#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_LYW_30M
	case MIBIB_PROFILE_LYW_30M:
		if (preset == MIBIB_PRESET_DUAL)
			RETURN_PARTS(lyw_30m_dual);
		if (preset == MIBIB_PRESET_BIG)
			RETURN_PARTS(lyw_30m_big);
		break;
#endif
#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_TCL_T30_PRO
	case MIBIB_PROFILE_TCL_T30_PRO:
		if (preset == MIBIB_PRESET_DUAL)
			RETURN_PARTS(tcl_t30_pro_dual);
		if (preset == MIBIB_PRESET_BIG)
			RETURN_PARTS(tcl_t30_pro_big);
		break;
#endif
#if defined(RT3_MIBIB_HOST_TEST) || CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_ZN_M2
	case MIBIB_PROFILE_ZN_M2:
		if (preset == MIBIB_PRESET_DUAL)
			RETURN_PARTS(zn_m2_dual);
		if (preset == MIBIB_PRESET_BIG)
			RETURN_PARTS(zn_m2_big);
		break;
#endif
	}
	*count = 0;
	return NULL;
}

rt3_mibib_u32 mibib_preset_size(unsigned int profile)
{
	return profile == MIBIB_PROFILE_ZN_M2 ? 0x100000U : RT3_MIBIB_SIZE;
}

int mibib_preset_build(unsigned int profile, enum mibib_preset preset,
		       rt3_mibib_u8 *out, rt3_mibib_u32 size)
{
	const struct mibib_preset_part *parts;
	unsigned int count, i;

	parts = mibib_preset_parts(profile, preset, &count);
	if (!parts || !out || size != mibib_preset_size(profile))
		return -1;
	memset(out, 0xff, size);
	for (i = 0; i < RT3_MIBIB_COPIES; i++)
		mibib_build_copy(out + i * RT3_MIBIB_BLOCK, parts, count, i);
	return 0;
}

int mibib_preset_first_copy(unsigned int valid, const rt3_mibib_u32 ages[2])
{
	switch (valid) {
	case 1: return 1;
	case 2: return 0;
	case 3: return ages[0] > ages[1] ? 1 : 0;
	default: return -1;
	}
}

int mibib_live_matches_profile(unsigned int profile, const rt3_mibib_u8 *live,
			       rt3_mibib_u32 nand_blocks)
{
	static const enum mibib_preset known[] = {
		MIBIB_PRESET_DUAL, MIBIB_PRESET_BIG, MIBIB_PRESET_XL,
	};
	unsigned int i, count;

	if (!profile)
		return 0;
	for (i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
		const struct mibib_preset_part *parts =
			mibib_preset_parts(profile, known[i], &count);

		if (parts && !mibib_live_matches_parts(parts, count, live, nand_blocks))
			return 0;
	}
	return -1;
}
