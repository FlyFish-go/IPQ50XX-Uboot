// SPDX-License-Identifier: GPL-2.0+
/*
 * Host test compiling the real failsafe/modules/mibib_guard.c and
 * failsafe/modules/slots_generic.c against minimal stubs to verify:
 * - board machid, NAND model/geometry and live SMEM table validation,
 * - boot slot safety before switching to single-rootfs (BOOTCONFIG + slot_once
 *   and Xiaomi env flags),
 * - copy-by-copy write order (older copy first), readback, and rollback,
 * - slots_generic.c lock after MIBIB write and single-rootfs behavior.
 */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef unsigned long ulong;

#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define IS_ENABLED(x) 1
#define ARCH_DMA_MINALIGN 64
#define MTD_WRITEABLE 0x400
#define CONFIG_NAND_FLASH_INFO_IDX 0
#define SMEM_BOOT_NAND_FLASH 2
#define SMEM_BOOT_QSPI_NAND_FLASH 11

#ifndef EUCLEAN
#define EUCLEAN 117
#endif

static inline size_t strlcpy(char *dst, const char *src, size_t size)
{
	size_t len = strlen(src);
	if (size) {
		size_t n = len >= size ? size - 1 : len;
		memcpy(dst, src, n);
		dst[n] = '\0';
	}
	return len;
}

static const void *memchr_inv(const void *s, int c, size_t n)
{
	const u8 *p = s;
	size_t i;

	for (i = 0; i < n; i++)
		if (p[i] != (u8)c)
			return p + i;
	return NULL;
}

static void *memalign(size_t align, size_t size)
{
	(void)align;
	return malloc(size);
}

/* Stub NAND/MTD types and flash image (1 MiB covers 0x80000..0x100000). */
typedef struct {
	uint64_t size;
	u32 erasesize;
	u32 writesize;
	u32 oobsize;
	u32 ecc_strength;
	u32 flags;
} nand_info_t;

struct erase_info {
	nand_info_t *mtd;
	u32 addr;
	u32 len;
};

static nand_info_t nand_info[1];
static u8 fake_nand[0x200000];
static u32 erase_log[16];
static unsigned int erase_count;
static int fake_bad_block = -1;
static int fake_9008;
static unsigned int fake_machid;
static int fake_model_ok = 1;
static u8 fake_model_id[3] = { 0xe5, 0x71, 0x00 };
static bool fake_bc_identical = true;
static int fake_bc_rootfs = 0;
static int fake_bc_info_rc = 0;
static unsigned int fake_active_rootfs = 0;
static int fake_env_broken = 0;
static const char *fake_once_env = NULL;
static bool fake_xiaomi_primary = true;
static unsigned int fake_xiaomi_selected = 0;
static int fake_set_bc_calls = 0;
static int fake_set_bc_ret = 0;
static int fake_set_bc_leave_mismatch = 0;
static u8 fake_live_ptable[2048];

typedef struct {
	u32 flash_type;
	u32 flash_block_size;
} qca_smem_flash_info_t;

static qca_smem_flash_info_t qca_smem_flash_info;

static bool is_9008_mode(void) { return fake_9008 != 0; }
static unsigned int smem_get_board_platform_type(void) { return fake_machid; }
static const void *get_smem_ptable_addr(void) { return fake_live_ptable; }

static u32 rd32(const u8 *p)
{
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static bool smem_part_exists(const char *part_name)
{
	u32 count = rd32(fake_live_ptable + 12), i;

	for (i = 0; i < count && i < 32; i++)
		if (!strncmp((const char *)fake_live_ptable + 16 + i * 28, part_name, 16))
			return true;
	return false;
}

static int getpart_offset_size(const char *part_name, u32 *off, u32 *sz)
{
	u32 count = rd32(fake_live_ptable + 12), i;

	for (i = 0; i < count && i < 32; i++) {
		const u8 *e = fake_live_ptable + 16 + i * 28;
		if (!strncmp((const char *)e, part_name, 16)) {
			*off = rd32(e + 16) * 0x20000U;
			*sz = rd32(e + 20) * 0x20000U;
			return 0;
		}
	}
	return -ENOENT;
}

struct qpic_nand_model_info {
	const char *name;
	unsigned char id[3];
};

static int qpic_nand_get_model_info(struct qpic_nand_model_info *info)
{
	if (!fake_model_ok)
		return -1;
	info->name = "stub";
	memcpy(info->id, fake_model_id, 3);
	return 0;
}

static int get_bootconfig_readonly(const char *name) { (void)name; return fake_bc_rootfs; }
static bool bootconfig_copies_identical(void) { return fake_bc_identical; }
static int slot_probe_env_broken(void) { return fake_env_broken; }
static __attribute__((unused)) int set_bootconfig(const char *name, unsigned int slot)
{
	(void)name;
	fake_set_bc_calls++;
	if (fake_set_bc_ret)
		return fake_set_bc_ret;
	fake_bc_rootfs = (int)slot;
	if (fake_set_bc_leave_mismatch)
		fake_bc_identical = false;
	return 0;
}
#ifdef CONFIG_SLOT_BACKEND_XIAOMI
bool xiaomi_primary_slot_ready(void) { return fake_xiaomi_primary; }
unsigned int xiaomi_slot_select(void) { return fake_xiaomi_selected; }
int xiaomi_slot_choose(unsigned int slot) { fake_xiaomi_selected = slot; fake_xiaomi_primary = (slot == 0); return 0; }
#else
static int smem_bootconfig_info(void) { return fake_bc_info_rc; }
static unsigned int get_rootfs_active_partition(void) { return fake_active_rootfs; }
static int get_bootconfig(const char *name) { (void)name; return fake_bc_rootfs; }
#ifdef CONFIG_SLOT_BOOT_ONCE
static const char *stub_getenv(const char *name)
{
	if (!strcmp(name, "slot_once_revert"))
		return fake_once_env;
	return NULL;
}
#endif
#endif

static int nand_block_isbad(nand_info_t *nand, loff_t off)
{
	(void)nand;
	return (fake_bad_block >= 0 && off == (loff_t)fake_bad_block) ? 1 : 0;
}

static int mtd_read(nand_info_t *mtd, loff_t from, size_t len, size_t *retlen, u8 *buf)
{
	(void)mtd;
	if (from < 0 || (size_t)from + len > sizeof(fake_nand))
		return -EIO;
	memcpy(buf, fake_nand + from, len);
	*retlen = len;
	return 0;
}

static int mtd_erase(nand_info_t *mtd, struct erase_info *instr)
{
	(void)mtd;
	if (instr->addr + instr->len > sizeof(fake_nand))
		return -EIO;
	if (erase_count < ARRAY_SIZE(erase_log))
		erase_log[erase_count++] = instr->addr;
	memset(fake_nand + instr->addr, 0xff, instr->len);
	return 0;
}

static int mtd_write(nand_info_t *mtd, loff_t to, size_t len, size_t *retlen, const u8 *buf)
{
	(void)mtd;
	if (to < 0 || (size_t)to + len > sizeof(fake_nand))
		return -EIO;
	memcpy(fake_nand + to, buf, len);
	*retlen = len;
	return 0;
}

/* Minimal httpd/slots_generic stubs. */
enum httpd_uri_handler_status { HTTP_CB_NEW, HTTP_CB_CLOSED };
enum httpd_request_method { HTTP_GET, HTTP_POST };
struct httpd_form_value { const char *name; const char *data; size_t size; };
struct httpd_form { unsigned int count; struct httpd_form_value values[4]; };
struct httpd_uri_handler { const char *uri; };
struct httpd_request {
	enum httpd_request_method method;
	struct httpd_uri_handler *urih;
	struct httpd_form form;
};
enum { HTTP_RESP_STD = 0 };
struct httpd_response_info {
	int code;
	int connection_close;
	const char *content_type;
};
struct httpd_response {
	int status;
	struct httpd_response_info info;
	const char *data;
	size_t size;
	void *session_data;
};
struct httpd_instance { int dummy; };
typedef void (*httpd_uri_cb)(enum httpd_uri_handler_status,
			     struct httpd_request *, struct httpd_response *);

static httpd_uri_cb h_slots, h_default, h_once;
static void httpd_register_uri_handler(struct httpd_instance *inst, const char *uri,
				       httpd_uri_cb cb, void *priv)
{
	(void)inst; (void)priv;
	if (!strcmp(uri, "/boot/slots")) h_slots = cb;
	else if (!strcmp(uri, "/boot/default")) h_default = cb;
	else if (!strcmp(uri, "/boot/once")) h_once = cb;
}

#ifdef CONFIG_SLOT_BOOT_ONCE
static void tcp_close_all_conn(void) {}
static int do_reset(void *c, int f, int a, char *const v[]) { (void)c; (void)f; (void)a; (void)v; return 0; }
int slot_once_arm(unsigned int target, int *touched) { *touched = 0; (void)target; return 0; }
#endif

struct slot_probe {
	char system[97];
	char kernel[33];
	char error[48];
	int env_lost;
};

static int slot_probe_read(const char *part_name, unsigned long long off,
			   unsigned long long sz, struct slot_probe *p)
{
	(void)part_name; (void)off; (void)sz;
	memset(p, 0, sizeof(*p));
	strlcpy(p->system, "OpenWrt 24.10.0", sizeof(p->system));
	strlcpy(p->kernel, "6.6.73", sizeof(p->kernel));
	return 0;
}

static void json_escape(const char *src, char *dst, size_t n) { strlcpy(dst, src ? src : "", n); }

/* Provide stub header guards so production files use the types above. */
#define __COMMON_H_
#define __ASM_ARCH_SMEM_H
#define _BOOTCONFIG_H_
#define __MALLOC_H__
#define _NAND_H_
#define _QPIC_NAND_MODEL_H
#define __SLOT_PROBE_H__
#define _FAILSAFE_MODULES_H_
#define __COMMAND_H
#define __NET_TCP_H__
#define __NET_HTTPD_H__
#define __IPQ_API_H__

#define getenv stub_getenv
#include <mibib_presets.h>
#include <slot_ops.h>
#ifdef CONFIG_SLOT_BOOT_ONCE
#include <slot_once_core.h>
#endif
static void __attribute__((unused)) keep_unused_stubs(void)
{
	(void)h_once;
	(void)fake_bc_info_rc;
	(void)fake_active_rootfs;
	(void)fake_once_env;
	(void)fake_xiaomi_primary;
	(void)fake_xiaomi_selected;
}

void slots_generic_invalidate_cache(void);

#include "../failsafe/modules/mibib_guard.c"
#include "../failsafe/modules/slots_generic.c"

static void setup_board(unsigned int profile, enum mibib_preset live_preset,
			unsigned int machid)
{
	u8 buf[0x80000];

	reboot_required = false;
	gdefault_locked = 0;
	gslots_ready = 0;
	erase_count = 0;
	fake_bad_block = -1;
	fake_9008 = 0;
	fake_machid = machid;
	fake_model_ok = 1;
	fake_bc_identical = true;
	fake_bc_rootfs = 0;
	fake_set_bc_calls = 0;
	fake_set_bc_ret = 0;
	fake_set_bc_leave_mismatch = 0;
	fake_bc_info_rc = 0;
	fake_active_rootfs = 0;
	fake_env_broken = 0;
	fake_once_env = NULL;
	fake_xiaomi_primary = true;
	fake_xiaomi_selected = 0;

	qca_smem_flash_info.flash_type = SMEM_BOOT_QSPI_NAND_FLASH;
	qca_smem_flash_info.flash_block_size = RT3_MIBIB_BLOCK;
	nand_info[0].size = 0x08000000;
	nand_info[0].erasesize = RT3_MIBIB_BLOCK;
	nand_info[0].writesize = RT3_MIBIB_PAGE;
	nand_info[0].oobsize = 64;
	nand_info[0].ecc_strength = 4;
	nand_info[0].flags = MTD_WRITEABLE;

	assert(!mibib_preset_build(profile, live_preset, buf, sizeof(buf)));
	memcpy(fake_live_ptable, buf + RT3_MIBIB_PAGE, RT3_MIBIB_PAGE);
	memset(fake_nand, 0xff, sizeof(fake_nand));
	memcpy(fake_nand + RT3_MIBIB_OFFSET, buf, sizeof(buf));
}

static void call_get(httpd_uri_cb cb, struct httpd_response *resp)
{
	struct httpd_request req;

	memset(&req, 0, sizeof(req));
	memset(resp, 0, sizeof(*resp));
	req.method = HTTP_GET;
	cb(HTTP_CB_NEW, &req, resp);
}

static void call_post_target(httpd_uri_cb cb, const char *target,
			     struct httpd_response *resp)
{
	struct httpd_request req;

	memset(&req, 0, sizeof(req));
	memset(resp, 0, sizeof(*resp));
	req.method = HTTP_POST;
	req.form.count = 1;
	req.form.values[0].name = "target";
	req.form.values[0].data = target;
	req.form.values[0].size = strlen(target);
	cb(HTTP_CB_NEW, &req, resp);
}

int main(void)
{
	struct httpd_instance inst = { 0 };
	struct httpd_response resp;
	u8 dual[RT3_MIBIB_SIZE], big[RT3_MIBIB_SIZE], other[RT3_MIBIB_SIZE];
	enum mibib_preset merged =
#ifdef TEST_MERGED_XL
		MIBIB_PRESET_XL;
#else
		MIBIB_PRESET_BIG;
#endif

	slots_generic_register_uri_handlers(&inst);
	assert(!mibib_preset_build(CONFIG_FAILSAFE_MIBIB_PROFILE, MIBIB_PRESET_DUAL,
				   dual, sizeof(dual)));
	assert(!mibib_preset_build(CONFIG_FAILSAFE_MIBIB_PROFILE, merged,
				   big, sizeof(big)));
	assert(!mibib_preset_build(TEST_OTHER_PROFILE, MIBIB_PRESET_DUAL,
				   other, sizeof(other)));

	/* 1. Happy path dual -> merged preflight & machid/model/live checks. */
	setup_board(CONFIG_FAILSAFE_MIBIB_PROFILE, MIBIB_PRESET_DUAL, TEST_GOOD_MACHID);
	assert(mibib_guard_preflight(big, sizeof(big)) == NULL);

	/* Wrong machid refused. */
	fake_machid = TEST_BAD_MACHID;
	assert(!strcmp(mibib_guard_preflight(big, sizeof(big)), "mibib_wrong_board_or_layout"));
	fake_machid = TEST_GOOD_MACHID;

	/* Unidentified NAND model refused. */
	fake_model_ok = 0;
	assert(!strcmp(mibib_guard_preflight(big, sizeof(big)), "mibib_wrong_board_or_layout"));
	fake_model_ok = 1;

	/* Wrong live SMEM table (another board's table) refused. */
	memcpy(fake_live_ptable, other + RT3_MIBIB_PAGE, RT3_MIBIB_PAGE);
	assert(!strcmp(mibib_guard_preflight(other, sizeof(other)), "mibib_wrong_board_or_layout"));
	memcpy(fake_live_ptable, dual + RT3_MIBIB_PAGE, RT3_MIBIB_PAGE);

	/* Wrong candidate MIBIB (another board's table) refused. */
	assert(!strcmp(mibib_guard_preflight(other, sizeof(other)), "mibib_invalid_preset"));

	/* 2. Boot slot safety before entering single-rootfs. */
	fake_bc_rootfs = 1;
	assert(!strcmp(mibib_guard_preflight(big, sizeof(big)), "mibib_primary_slot_required"));
	fake_bc_rootfs = 0;
	fake_bc_identical = false;
	assert(!strcmp(mibib_guard_preflight(big, sizeof(big)), "mibib_primary_slot_required"));
	fake_bc_identical = true;

#ifdef CONFIG_SLOT_BACKEND_XIAOMI
	fake_xiaomi_primary = false;
	assert(!strcmp(mibib_guard_preflight(big, sizeof(big)), "mibib_primary_slot_required"));
	fake_xiaomi_primary = true;
	fake_env_broken = 1;
	assert(!strcmp(mibib_guard_preflight(big, sizeof(big)), "mibib_primary_slot_required"));
	fake_env_broken = 0;
#elif defined(CONFIG_SLOT_BOOT_ONCE)
	fake_once_env = "1";
	assert(!strcmp(mibib_guard_preflight(big, sizeof(big)), "mibib_primary_slot_required"));
	fake_once_env = NULL;
#endif

	/* Bad block and read-only NAND checks. */
	fake_bad_block = RT3_MIBIB_OFFSET + RT3_MIBIB_BLOCK;
	assert(!strcmp(mibib_guard_preflight(big, sizeof(big)), "mibib_bad_block"));
	fake_bad_block = -1;
	nand_info[0].flags &= ~MTD_WRITEABLE;
	assert(!strcmp(mibib_guard_preflight(big, sizeof(big)), "mibib_write_unavailable"));
	nand_info[0].flags |= MTD_WRITEABLE;

	/* 3. slots_generic before write: dual mode, unlocked. */
	call_get(h_slots, &resp);
	assert(resp.info.code == 200 && strstr(resp.data, "\"mode\":\"dual\"") &&
	       strstr(resp.data, "\"count\":2"));
	call_get(h_default, &resp);
	assert(resp.info.code == 200 && strstr(resp.data, "\"can_change\":true") &&
	       strstr(resp.data, "\"locked\":false"));

#ifdef CONFIG_SLOT_BACKEND_XIAOMI
	/* 3b. CR8806 BOOTCONFIG alignment + protection tests via POST /boot/default. */
	/* Stock state (BC identical, rootfs=0): switching slot 0/1 does not touch BC. */
	fake_set_bc_calls = 0;
	call_post_target(h_default, "rootfs_1", &resp);
	assert(resp.info.code == 200 && fake_xiaomi_selected == 1 && fake_set_bc_calls == 0);
	assert(!strcmp(mibib_guard_preflight(big, sizeof(big)), "mibib_primary_slot_required"));
	call_post_target(h_default, "rootfs", &resp);
	assert(resp.info.code == 200 && fake_xiaomi_selected == 0 && fake_set_bc_calls == 0);
	assert(mibib_guard_preflight(big, sizeof(big)) == NULL);

	/* Identical BC copies with rootfs=1: big switch blocked until slot 0 chosen. */
	fake_bc_rootfs = 1;
	fake_bc_identical = true;
	fake_set_bc_calls = 0;
	assert(!strcmp(mibib_guard_preflight(big, sizeof(big)), "mibib_primary_slot_required"));
	/* Switching to rootfs_1 never writes BC. */
	call_post_target(h_default, "rootfs_1", &resp);
	assert(resp.info.code == 200 && fake_set_bc_calls == 0 && fake_bc_rootfs == 1);
	/* Switching to rootfs aligns identical BC 1 -> 0 (unless RAM trial) and unblocks big. */
	call_post_target(h_default, "rootfs", &resp);
	assert(resp.info.code == 200 && fake_xiaomi_selected == 0);
#ifdef CONFIG_RAM_TRIAL_BUILD
	assert(fake_set_bc_calls == 0 && fake_bc_rootfs == 1);
	assert(!strcmp(mibib_guard_preflight(big, sizeof(big)), "mibib_primary_slot_required"));
	fake_bc_rootfs = 0;
#else
	assert(fake_set_bc_calls == 1 && fake_bc_rootfs == 0);
	assert(mibib_guard_preflight(big, sizeof(big)) == NULL);
#endif

	/* Differing BC copies: NEVER auto-repaired by ENV backend, underlying protection kept! */
	fake_bc_identical = false;
	fake_bc_rootfs = 1;
	fake_set_bc_calls = 0;
	assert(!strcmp(mibib_guard_preflight(big, sizeof(big)), "mibib_primary_slot_required"));
	call_post_target(h_default, "rootfs", &resp);
	assert(resp.info.code == 200 && fake_set_bc_calls == 0 && !fake_bc_identical);
	assert(!strcmp(mibib_guard_preflight(big, sizeof(big)), "mibib_primary_slot_required"));
	fake_bc_identical = true;
	fake_bc_rootfs = 0;

#ifndef CONFIG_RAM_TRIAL_BUILD
	/* Failed set_bootconfig locks default changes and does not falsely succeed. */
	fake_bc_rootfs = 1;
	fake_set_bc_ret = -EIO;
	call_post_target(h_default, "rootfs", &resp);
	assert(resp.info.code == 409 && strstr(resp.data, "partial") &&
	       strstr(resp.data, "default_not_saved") && gdefault_locked);
	fake_set_bc_ret = 0;
	gdefault_locked = 0;
	fake_bc_rootfs = 1;
	fake_set_bc_leave_mismatch = 1;
	call_post_target(h_default, "rootfs", &resp);
	assert(resp.info.code == 409 && strstr(resp.data, "partial") &&
	       strstr(resp.data, "default_not_confirmed") && gdefault_locked);
	fake_set_bc_leave_mismatch = 0;
	gdefault_locked = 0;
	fake_bc_identical = true;
	fake_bc_rootfs = 0;
#endif
#endif

	/* 4. Write merged MIBIB: copy 0 (age 0) written before copy 1 (age 1). */
	assert(mibib_guard_write(big, sizeof(big)) == NULL);
	assert(erase_count == 4);
	assert(erase_log[0] == RT3_MIBIB_OFFSET);
	assert(erase_log[1] == RT3_MIBIB_OFFSET + RT3_MIBIB_BLOCK);
	assert(!memcmp(fake_nand + RT3_MIBIB_OFFSET, big, sizeof(big)));
	assert(mibib_guard_reboot_required());
	assert(!(nand_info[0].flags & MTD_WRITEABLE));
	assert(!strcmp(mibib_guard_preflight(dual, sizeof(dual)), "mibib_reboot_required"));

	/* 5. slots_generic after MIBIB write: locked until reboot! */
	call_get(h_slots, &resp);
	assert(resp.info.code == 200 && strstr(resp.data, "\"boot_supported\":false"));
	call_get(h_default, &resp);
	assert(resp.info.code == 200 && strstr(resp.data, "\"can_change\":false") &&
	       strstr(resp.data, "\"locked\":true"));
	call_post_target(h_default, "rootfs_1", &resp);
	assert(resp.info.code == 409 && strstr(resp.data, "mibib_reboot_required"));
#ifdef CONFIG_SLOT_BOOT_ONCE
	call_post_target(h_once, "rootfs_1", &resp);
	assert(resp.info.code == 409 && strstr(resp.data, "mibib_reboot_required"));
#endif

	/* 6. After reboot into merged single-rootfs: slots_generic reports single,
	 *    cannot change default, and rollback merged -> dual succeeds! */
	setup_board(CONFIG_FAILSAFE_MIBIB_PROFILE, merged, TEST_GOOD_MACHID);
	call_get(h_slots, &resp);
	assert(resp.info.code == 200 && strstr(resp.data, "\"mode\":\"single\"") &&
	       strstr(resp.data, "\"count\":1") &&
	       strstr(resp.data, "\"boot_supported\":false") &&
	       strstr(resp.data, "\"default_supported\":false"));
	call_get(h_default, &resp);
	assert(resp.info.code == 200 && strstr(resp.data, "\"default\":\"rootfs\"") &&
	       strstr(resp.data, "\"can_change\":false"));
	call_post_target(h_default, "rootfs_1", &resp);
	assert(resp.info.code == 400);

	/* Rollback (switch-back) merged -> dual! */
	assert(mibib_guard_write(dual, sizeof(dual)) == NULL);
	assert(!memcmp(fake_nand + RT3_MIBIB_OFFSET, dual, sizeof(dual)));
	assert(mibib_guard_reboot_required());

	printf("MIBIB guard + slots_generic host test (profile %d): OK\n",
	       CONFIG_FAILSAFE_MIBIB_PROFILE);
	return 0;
}
