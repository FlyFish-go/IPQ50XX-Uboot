// SPDX-License-Identifier: GPL-2.0-or-later
#include "profile.h"

#include <stddef.h>

#define N(a) (sizeof(a) / sizeof((a)[0]))

/* CMCC MR3000D-CI: TTL recon 2026-11-12, U-Boot smeminfo == Linux ofpart.
 * Stock fw OpenWrt CC "CMIOT-SR1.0.1", DT config mp03.3-m1. Hangxin
 * HW3000B1 (TTL recon 2026-11-11) has exactly this table; the CDT board ID
 * differs (0x08040802 / 0x08040002). */
static const struct ipqi_layout_part mr3000d_ci_layout[] = {
	{ "0:SBL1",        0x0000000, 0x0080000 },
	{ "0:MIBIB",       0x0080000, 0x0080000 },
	{ "0:BOOTCONFIG",  0x0100000, 0x0040000 },
	{ "0:BOOTCONFIG1", 0x0140000, 0x0040000 },
	{ "0:QSEE",        0x0180000, 0x0100000 },
	{ "0:QSEE_1",      0x0280000, 0x0100000 },
	{ "0:DEVCFG",      0x0380000, 0x0040000 },
	{ "0:DEVCFG_1",    0x03c0000, 0x0040000 },
	{ "0:CDT",         0x0400000, 0x0040000 },
	{ "0:CDT_1",       0x0440000, 0x0040000 },
	{ "0:APPSBLENV",   0x0480000, 0x0080000 },
	{ "0:APPSBL",      0x0500000, 0x0140000 },
	{ "0:APPSBL_1",    0x0640000, 0x0140000 },
	{ "0:ART",         0x0780000, 0x0100000 },
	{ "0:TRAINING",    0x0880000, 0x0080000 },
	{ "rootfs",        0x0900000, 0x3a00000 },
	{ "rootfs_1",      0x4300000, 0x3a00000 },
};

static const char *const boot_area[] = {
	"0:SBL1", "0:MIBIB", "0:BOOTCONFIG", "0:BOOTCONFIG1", "0:QSEE", "0:QSEE_1",
	"0:DEVCFG", "0:DEVCFG_1", "0:CDT", "0:CDT_1", "0:APPSBLENV", "0:APPSBL",
	"0:APPSBL_1", "0:ART", "0:TRAINING", NULL,
};

/* Ruijie RG-MA3063 (CMCC edition, project wuhu-cmcc-main): TTL recon
 * 2026-11-12, U-Boot smeminfo == Linux ofpart. Stock fw MA_2.1(1)B6,
 * DT config mp02.1 (shared with other IPQ5000 boards, so the marker decides).
 * QSEE_1/DEVCFG_1/CDT_1 are erased on this model; only APPSBL is a real pair. */
static const struct ipqi_layout_part ma3063_layout[] = {
	{ "0:SBL1",        0x0000000, 0x0080000 },
	{ "0:MIBIB",       0x0080000, 0x0080000 },
	{ "0:BOOTCONFIG",  0x0100000, 0x0040000 },
	{ "0:BOOTCONFIG1", 0x0140000, 0x0040000 },
	{ "0:QSEE",        0x0180000, 0x0100000 },
	{ "0:QSEE_1",      0x0280000, 0x0100000 },
	{ "0:DEVCFG",      0x0380000, 0x0040000 },
	{ "0:DEVCFG_1",    0x03c0000, 0x0040000 },
	{ "0:CDT",         0x0400000, 0x0040000 },
	{ "0:CDT_1",       0x0440000, 0x0040000 },
	{ "0:APPSBLENV",   0x0480000, 0x0080000 },
	{ "0:APPSBL",      0x0500000, 0x0140000 },
	{ "0:APPSBL_1",    0x0640000, 0x0140000 },
	{ "0:ART",         0x0780000, 0x0100000 },
	{ "0:TRAINING",    0x0880000, 0x0080000 },
	{ "rootfs",        0x0900000, 0x3200000 },
	{ "rootfs_1",      0x3b00000, 0x3200000 },
	{ "ttyMTD",        0x6d00000, 0x0120000 },
	{ "productinfo",   0x6e20000, 0x0080000 },
	{ "data",          0x6ea0000, 0x1040000 },
};

/* productinfo holds this unit's SN and MACs: keep it with the boot area. */
static const char *const ma3063_backup[] = {
	"0:SBL1", "0:MIBIB", "0:BOOTCONFIG", "0:BOOTCONFIG1", "0:QSEE", "0:QSEE_1",
	"0:DEVCFG", "0:DEVCFG_1", "0:CDT", "0:CDT_1", "0:APPSBLENV", "0:APPSBL",
	"0:APPSBL_1", "0:ART", "0:TRAINING", "productinfo", NULL,
};

/* CMCC RAX3000Q / RAX3000QY: TTL bench unit 2026-11-14, MIBIB table ==
 * stock Linux "Creating 19 MTD partitions" (QSDK 4.4.60). DT config mp02.1
 * (shared with RG-MA3063 1.00, so the marker decides). TZPARAM / TZBAK are
 * UBI with the unit's settings and IDs; the installer never writes them and
 * leaves them out of the backup (21 MiB in /tmp on a 256 MiB unit). The
 * table is also the identity on firmware that names nothing: no other
 * IPQ5018 board we know has TZPARAM/TZBAK. */
static const struct ipqi_layout_part rax3000q_layout[] = {
	{ "0:SBL1",        0x0000000, 0x0080000 },
	{ "0:MIBIB",       0x0080000, 0x0080000 },
	{ "0:BOOTCONFIG",  0x0100000, 0x0040000 },
	{ "0:BOOTCONFIG1", 0x0140000, 0x0040000 },
	{ "0:QSEE",        0x0180000, 0x0100000 },
	{ "0:QSEE_1",      0x0280000, 0x0100000 },
	{ "0:DEVCFG",      0x0380000, 0x0040000 },
	{ "0:DEVCFG_1",    0x03c0000, 0x0040000 },
	{ "0:CDT",         0x0400000, 0x0040000 },
	{ "0:CDT_1",       0x0440000, 0x0040000 },
	{ "0:APPSBLENV",   0x0480000, 0x0080000 },
	{ "0:APPSBL",      0x0500000, 0x0140000 },
	{ "0:APPSBL_1",    0x0640000, 0x0140000 },
	{ "0:ART",         0x0780000, 0x0100000 },
	{ "0:TRAINING",    0x0880000, 0x0080000 },
	{ "rootfs",        0x0900000, 0x3000000 },
	{ "rootfs_1",      0x3900000, 0x3000000 },
	{ "TZPARAM",       0x6900000, 0x0a40000 },
	{ "TZBAK",         0x7340000, 0x0a40000 },
};

/* Mainline OpenWrt / ImmortalWrt name the board cmcc,rax3000q; QSDK-based
 * builds (NWRT and others) name it cmcc,rax3000qy. */
static const char *const rax3000q_compat[] = { "cmcc,rax3000q", "cmcc,rax3000qy", NULL };

/* SBL1 .. TRAINING: the same on every IPQ5018 NAND board we know (start
 * of every table below; also what a forced install compares). */
#define QCA_BOOT_AREA \
	{ "0:SBL1",        0x0000000, 0x0080000 }, \
	{ "0:MIBIB",       0x0080000, 0x0080000 }, \
	{ "0:BOOTCONFIG",  0x0100000, 0x0040000 }, \
	{ "0:BOOTCONFIG1", 0x0140000, 0x0040000 }, \
	{ "0:QSEE",        0x0180000, 0x0100000 }, \
	{ "0:QSEE_1",      0x0280000, 0x0100000 }, \
	{ "0:DEVCFG",      0x0380000, 0x0040000 }, \
	{ "0:DEVCFG_1",    0x03c0000, 0x0040000 }, \
	{ "0:CDT",         0x0400000, 0x0040000 }, \
	{ "0:CDT_1",       0x0440000, 0x0040000 }, \
	{ "0:APPSBLENV",   0x0480000, 0x0080000 }, \
	{ "0:APPSBL",      0x0500000, 0x0140000 }, \
	{ "0:APPSBL_1",    0x0640000, 0x0140000 }, \
	{ "0:ART",         0x0780000, 0x0100000 }, \
	{ "0:TRAINING",    0x0880000, 0x0080000 }

/* Lingyan LYW-30M (MP03.3, 0x08040002) and CUCC VS010 / CMLYQ706X (MP02.1,
 * 0x08040000): byte-identical MIBIB (LYW programmer dump 2026-11-09, VS010
 * in-system dump), so only the CDT board ID tells them apart. VS010 MAX
 * has this table and LYW's board ID too; its stock firmware is refused by
 * the deny marker, on other firmware nothing can tell it from an LYW-30M. */
static const struct ipqi_layout_part vs010_layout[] = {
	QCA_BOOT_AREA,
	{ "rootfs",        0x0900000, 0x2840000 },
	{ "rootfs_1",      0x3140000, 0x2840000 },
	{ "plugins",       0x5980000, 0x23c0000 },
};

/* Xiaomi CR8806: TTL bench unit 2026-11-12 (MIBIB == Linux /proc/mtd).
 * bdata holds the unit's SN, MACs and country code. */
static const struct ipqi_layout_part cr8806_layout[] = {
	QCA_BOOT_AREA,
	{ "bdata",         0x0900000, 0x0080000 },
	{ "crash",         0x0980000, 0x0080000 },
	{ "crash_log",     0x0a00000, 0x0080000 },
	{ "rootfs",        0x0a80000, 0x2400000 },
	{ "rootfs_1",      0x2e80000, 0x2400000 },
	{ "overlay",       0x5280000, 0x1f00000 },
	{ "data",          0x7180000, 0x0d80000 },
};

static const char *const cr8806_backup[] = {
	"0:SBL1", "0:MIBIB", "0:BOOTCONFIG", "0:BOOTCONFIG1", "0:QSEE", "0:QSEE_1",
	"0:DEVCFG", "0:DEVCFG_1", "0:CDT", "0:CDT_1", "0:APPSBLENV", "0:APPSBL",
	"0:APPSBL_1", "0:ART", "0:TRAINING", "bdata", NULL,
};

/* TCL T30 Pro (1A and 1.5A, one U-Boot): programmer dumps 2026-11-09.
 * factory holds the MACs (ASCII) and the model string. */
static const struct ipqi_layout_part t30_pro_layout[] = {
	QCA_BOOT_AREA,
	{ "factory",       0x0900000, 0x0080000 },
	{ "rootfs",        0x0980000, 0x39c0000 },
	{ "rootfs_1",      0x4340000, 0x39c0000 },
};

static const char *const t30_pro_backup[] = {
	"0:SBL1", "0:MIBIB", "0:BOOTCONFIG", "0:BOOTCONFIG1", "0:QSEE", "0:QSEE_1",
	"0:DEVCFG", "0:DEVCFG_1", "0:CDT", "0:CDT_1", "0:APPSBLENV", "0:APPSBL",
	"0:APPSBL_1", "0:ART", "0:TRAINING", "factory", NULL,
};

static const char *const mr3000d_ci_compat[] = { "cmcc,mr3000d-ci", NULL };
static const char *const hw3000b1_compat[] = { "hangxin,hw3000b1", NULL };
static const char *const cr8806_compat[] = { "xiaomi,cr8806", NULL };
static const char *const t30_pro_compat[] = { "tcl,t30-pro", NULL };
static const char *const lyw_30m_compat[] = { "lingyan,lyw-30m", NULL };
static const char *const vs010_compat[] = { "cucc,vs010", NULL };

const struct ipqi_profile ipqi_profiles[] = {
	{
		.id = "cmcc-mr3000d-ci",
		.title = "中国移动 MR3000D-CI",
		.dt_model = "IPQ5018/AP-MP03.3-M1",
		.marker_file = "/etc/openwrt_release",
		.marker_text = "CMIOT-SR",
		.machid = 0x08040802,
		.compat = mr3000d_ci_compat,
		.any_firmware = 1,
		.erase_size = 0x20000,
		.page_size = 0x800,
		.layout = mr3000d_ci_layout,
		.layout_len = N(mr3000d_ci_layout),
		.backup = boot_area,
		.slots = IPQI_SLOTS_BOOTCONFIG,
		.payload = "uboot/cmcc-mr3000d-ci.mbn",
	},
	{
		.id = "ruijie-rg-ma3063",
		.title = "锐捷 RG-MA3063",
		.dt_model = "IPQ5018/AP-MP02.1",
		.marker_file = "/etc/rj_issus",
		.marker_text = "RG-MA3063-",
		.machid = 0x08040000,
		.erase_size = 0x20000,
		.page_size = 0x800,
		.layout = ma3063_layout,
		.layout_len = N(ma3063_layout),
		.backup = ma3063_backup,
		.slots = IPQI_SLOTS_BOOTCONFIG,
		.payload = "uboot/ruijie-rg-ma3063.mbn",
	},
	{
		/* Hardware 3.00 ("wuhu3"): same MIBIB, partition table and
		 * rj_issus marker as 1.00 (checked on a user's full backup), its
		 * own board (AP-MP03.5-C1) and U-Boot. Unlike 1.00, QSEE_1,
		 * DEVCFG_1 and CDT_1 hold real copies. V4 (AP-MP03.5-C2) is
		 * not covered: the device tree model keeps it out. */
		.id = "ruijie-rg-ma3063-v3",
		.title = "锐捷 RG-MA3063 V3",
		.dt_model = "IPQ5018/AP-MP03.5-C1",
		.marker_file = "/etc/rj_issus",
		.marker_text = "RG-MA3063-",
		.machid = 0x08040004,
		.erase_size = 0x20000,
		.page_size = 0x800,
		.layout = ma3063_layout,
		.layout_len = N(ma3063_layout),
		.backup = ma3063_backup,
		.slots = IPQI_SLOTS_BOOTCONFIG,
		.payload = "uboot/ruijie-rg-ma3063-v3.mbn",
	},
	{
		/* Stock firmware /version starts "version:RAX3000Q-QC.ZD.01";
		 * Q and QY are the same hardware. */
		.id = "cmcc-rax3000q",
		.title = "中国移动 RAX3000Q(Y)",
		.dt_model = "IPQ5018/AP-MP02.1",
		.marker_file = "/version",
		.marker_text = "version:RAX3000Q",
		.machid = 0x08040000,
		/* Most units run third-party firmware on third-party U-Boot. */
		.compat = rax3000q_compat,
		.any_firmware = 1,
		.erase_size = 0x20000,
		.page_size = 0x800,
		.layout = rax3000q_layout,
		.layout_len = N(rax3000q_layout),
		.backup = boot_area,
		.slots = IPQI_SLOTS_BOOTCONFIG,
		.payload = "uboot/cmcc-rax3000q.mbn",
	},
	{
		/* Stock fw OpenWrt CC "HW3000B1-ZHJ-V2.1" names nothing stable
		 * (hostname only): recognised by compatible or table + board ID. */
		.id = "hw3000b1",
		.title = "航芯 HW3000B1",
		.dt_model = "IPQ5018/AP-MP03.3",
		.machid = 0x08040002,
		.compat = hw3000b1_compat,
		.any_firmware = 1,
		.erase_size = 0x20000,
		.page_size = 0x800,
		.layout = mr3000d_ci_layout,
		.layout_len = N(mr3000d_ci_layout),
		.backup = boot_area,
		.slots = IPQI_SLOTS_BOOTCONFIG,
		.payload = "uboot/hw3000b1.mbn",
	},
	{
		/* Stock dual system = Xiaomi env flags, U-Boot copies = BOOTCONFIG
		 * pair like every QCA board (both copies identical on the unit). */
		.id = "xiaomi-cr8806",
		.title = "小米 CR8806",
		.dt_model = "IPQ5018/AP-MP02.1",
		.marker_file = "/usr/share/xiaoqiang/xiaoqiang_version",
		.marker_text = "option HARDWARE 'CR8806'",
		.machid = 0x08040000,
		.compat = cr8806_compat,
		.any_firmware = 1,
		.erase_size = 0x20000,
		.page_size = 0x800,
		.layout = cr8806_layout,
		.layout_len = N(cr8806_layout),
		.backup = cr8806_backup,
		.slots = IPQI_SLOTS_BOOTCONFIG,
		.payload = "uboot/xiaomi-cr8806.mbn",
	},
	{
		.id = "tcl-t30-pro",
		.title = "TCL T30 Pro",
		.dt_model = "IPQ5018/AP-MP02.1",
		.machid = 0x08040000,
		.compat = t30_pro_compat,
		.any_firmware = 1,
		.erase_size = 0x20000,
		.page_size = 0x800,
		.layout = t30_pro_layout,
		.layout_len = N(t30_pro_layout),
		.backup = t30_pro_backup,
		.slots = IPQI_SLOTS_BOOTCONFIG,
		.payload = "uboot/tcl-t30-pro.mbn",
	},
	{
		/* Also the same-board VS010 (MP03.3), whose stock firmware is the
		 * VS010 one (same table and board ID). */
		.id = "lyw-30m",
		.title = "岭雁 LYW-30M / 联通 VS010（MP03.3）",
		.dt_model = "IPQ5018/AP-MP03.3",
		.marker_file = "/etc/device_info",
		.marker_text = "DEVICE_PRODUCT='LYW-30M'",
		.machid = 0x08040002,
		.compat = lyw_30m_compat,
		.any_firmware = 1,
		.erase_size = 0x20000,
		.page_size = 0x800,
		.layout = vs010_layout,
		.layout_len = N(vs010_layout),
		.backup = boot_area,
		.slots = IPQI_SLOTS_BOOTCONFIG,
		.payload = "uboot/lyw-30m.mbn",
	},
	{
		.id = "cucc-vs010",
		.title = "联通 VS010 / 电信 CMLYQ706X（MP02.1）",
		.dt_model = "IPQ5018/AP-MP02.1",
		.marker_file = "/etc/device_info",
		.marker_text = "DEVICE_PRODUCT='VS010'",
		.machid = 0x08040000,
		.compat = vs010_compat,
		.any_firmware = 1,
		.erase_size = 0x20000,
		.page_size = 0x800,
		.layout = vs010_layout,
		.layout_len = N(vs010_layout),
		.backup = boot_area,
		.slots = IPQI_SLOTS_BOOTCONFIG,
		.payload = "uboot/cucc-vs010.mbn",
	},
};

const unsigned ipqi_profiles_len = N(ipqi_profiles);

const struct ipqi_deny_marker ipqi_deny_markers[] = {
	{ "/etc/device_info", "VS010 MAX" },
};

const unsigned ipqi_deny_markers_len = N(ipqi_deny_markers);
