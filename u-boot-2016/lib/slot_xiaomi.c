// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Xiaomi dual-system slot backend (CR8806 and other miwifi IPQ50xx units).
 *
 * The SBL never swaps rootfs/rootfs_1 here. The stock U-Boot command
 * bootmiwifi picks the slot from flags in the U-Boot environment, which
 * stock Linux edits with /usr/sbin/nvram. These rules copy it, so stock
 * OTA, boot_check and rollback keep working:
 *
 *   L = flag_last_success, T0/T1 = flag_try_sys1/2_failed (slot 0/1),
 *   O = flag_ota_reboot, S = flag_boot_success, R = flag_boot_rootfs.
 *
 * Any of L, T0, T1, O above 1 selects slot 0. O=1 tries the new slot 1-L,
 * unless S is explicitly 0: then L, and O is dropped. Otherwise L, or 1-L
 * when T[L] is set. R is an output, saved when it differs from the slot
 * being booted: stock Linux reads it to pick the OTA target and the slot to
 * blame on failure, and sets L, S and T itself after a good boot.
 *
 * Deliberate differences from stock: a failed boot marks the slot that
 * really failed (stock blames slot 0 for UBI errors and can reset forever),
 * and once both slots are marked failed U-Boot stays in web recovery
 * instead of resetting.
 */
#include <common.h>
#include <command.h>
#include <errno.h>
#include <slot_ops.h>
#include <slot_xiaomi_core.h>
#include <asm/io.h>
#include <asm/arch-qca-common/smem.h>

#define XM_ROOTARGS "root=mtd:ubi_rootfs rootfstype=squashfs"

static unsigned long xm_flag(const char *name)
{
	const char *v = getenv(name);

	return v ? simple_strtoul(v, NULL, 10) : 0;
}

static void xm_set_flag(const char *name, unsigned int val)
{
	char buf[12];

	snprintf(buf, sizeof(buf), "%u", val);
	setenv(name, buf);
}

/*
 * Saves U-Boot makes on its own while booting. A RAM trial run must leave the
 * flash as it was, so they stay in RAM there; an upgrade the user started on
 * the web page still saves.
 */
static int xm_boot_saveenv(void)
{
#ifdef CONFIG_RAM_TRIAL_BUILD
	puts("Xiaomi slots: RAM trial, environment not saved\n");
	return 0;
#else
	return env_save_blocked() ? -EIO : saveenv();
#endif
}

/* The slot slot_prepare_boot() chose: a failure must blame this one. */
static int xm_tried_slot = -1;

static void xm_read_flags(struct xiaomi_flags *f)
{
	const char *bs = getenv("flag_boot_success");

	f->t0 = xm_flag("flag_try_sys1_failed");
	f->t1 = xm_flag("flag_try_sys2_failed");
	f->ota = xm_flag("flag_ota_reboot");
	f->last = xm_flag("flag_last_success");
	f->success_set = bs != NULL;
	f->success = bs ? simple_strtoul(bs, NULL, 10) : 0;
}

bool xiaomi_primary_slot_ready(void)
{
	struct xiaomi_flags f;

	xm_read_flags(&f);
	return xiaomi_primary_slot_clean(&f) != 0;
}

unsigned int xiaomi_slot_select(void)
{
	struct xiaomi_flags f;
	struct xiaomi_select r;

	xm_read_flags(&f);
	r = xiaomi_select_core(&f);
	if (r.drop_ota) {
		puts("Xiaomi slots: OTA boot failed, back to the old system\n");
		setenv("flag_ota_reboot", NULL);
		setenv("flag_upgrade_push", NULL);
	}
	return r.slot;
}

int slot_prepare_boot(void)
{
	qca_smem_flash_info_t *sfi = &qca_smem_flash_info;
	bool dual = smem_part_exists("rootfs_1");
	unsigned int slot;
	char *name;
	const char *v;
	char args[128];
	uint32_t start, size;

	if (dual) {
		/*
		 * The system that just ran died: like stock, drop a pending OTA so the
		 * old slot boots. Stock resets here; deciding on the cleared flag
		 * directly gives the same slot without depending on the register being
		 * cleared by the reset.
		 */
		if (xiaomi_crash_drops_ota(readl(XIAOMI_RESET_REASON_REG),
					   xm_flag("flag_ota_reboot"))) {
			puts("Xiaomi slots: previous run crashed, dropping the pending OTA\n");
			xm_set_flag("flag_ota_reboot", 0);
			if (xm_boot_saveenv())
				puts("Xiaomi slots: cannot save flag_ota_reboot\n");
		}
		{
			struct xiaomi_flags f;

			xm_read_flags(&f);
			if (xiaomi_ota_confirmed(&f, xm_flag("flag_boot_rootfs"),
						 readl(XIAOMI_RESET_REASON_REG))) {
				printf("Xiaomi slots: slot %lu came back cleanly, OTA confirmed\n",
				       1 - f.last);
				xm_set_flag("flag_last_success", 1 - f.last);
				xm_set_flag("flag_ota_reboot", 0);
				xm_set_flag("flag_boot_success", 1);
				if (xm_boot_saveenv())
					puts("Xiaomi slots: cannot save the OTA confirmation\n");
			}
		}
		slot = xiaomi_slot_select();
	} else {
		slot = 0;
	}
	xm_tried_slot = slot;
	name = slot ? "rootfs_1" : "rootfs";
	if (smem_getpart(name, &start, &size)) {
		printf("Xiaomi slots: no %s partition\n", name);
		return -ENOENT;
	}
	qca_set_part_entry(name, sfi, &sfi->rootfs, start, size);
	printf("Xiaomi slots: booting %s (slot %u)\n", name, slot);

	snprintf(args, sizeof(args), "ubi.mtd=%s " XM_ROOTARGS, name);
	setenv("fsbootargs", args);
	/* Leave the environment as stock does, in case it gets saved. */
	snprintf(args, sizeof(args), "ubi.mtd=%s " XM_ROOTARGS " rootwait", name);
	setenv("bootargs", args);

	v = getenv("flag_boot_rootfs");
	if (!v || simple_strtoul(v, NULL, 10) != slot) {
		xm_set_flag("flag_boot_rootfs", slot);
		if (xm_boot_saveenv())
			puts("Xiaomi slots: cannot save flag_boot_rootfs\n");
	}

	/* The command line is bootargs + fsbootargs: keep only the extras. */
	v = getenv("uart_en");
	if (v && strcmp(v, "0")) {
		snprintf(args, sizeof(args), "uart_en=%s", v);
		setenv("bootargs", args);
	} else {
		setenv("bootargs", NULL);
	}
	return 0;
}

void slot_boot_failed(void)
{
	struct xiaomi_flags f;
	struct xiaomi_failure fail;
	unsigned int slot;
	char name[24];

	if (!smem_part_exists("rootfs_1")) {
		puts("Xiaomi slots: single rootfs failed to boot, staying in recovery\n");
		return;
	}
	/*
	 * Selecting again is not a query: it may drop the OTA flag and then
	 * name the other slot. Blame the slot that was really tried.
	 */
	slot = xm_tried_slot >= 0 ? (unsigned int)xm_tried_slot : xiaomi_slot_select();
	xm_read_flags(&f);
	fail = xiaomi_failure_core(&f, slot);
	snprintf(name, sizeof(name), "flag_try_sys%u_failed", fail.mark_slot + 1);
	xm_set_flag(name, 1);
	xm_set_flag("flag_ota_reboot", 0);
	if (xm_boot_saveenv()) {
		puts("Xiaomi slots: cannot save the failure flag\n");
		return;
	}
	if (fail.both_failed) {
		puts("Xiaomi slots: both systems failed to boot, staying in recovery\n");
		return;
	}
	printf("Xiaomi slots: slot %u failed to boot, trying the other one\n", slot);
	run_command("reset", 0);
}

/*
 * Make slot the one that boots next, robustly: with L = R = slot, both
 * failure flags clear and no OTA pending, the rules above return slot.
 */
static int xiaomi_slot_set_next(unsigned int slot)
{
	xm_set_flag("flag_last_success", slot);
	xm_set_flag("flag_boot_rootfs", slot);
	xm_set_flag("flag_try_sys1_failed", 0);
	xm_set_flag("flag_try_sys2_failed", 0);
	xm_set_flag("flag_ota_reboot", 0);
	xm_set_flag("flag_boot_success", 1);
	return env_save_blocked() ? -EIO : saveenv();
}

/*
 * Boot slot next as a pending OTA, the way stock OTA leaves the flags: the
 * slot that runs now stays flag_last_success, so a new system that loads but
 * then panics is dropped by the crash rule and the old one boots again. The
 * new system confirms itself (stock boot_check sets L, S and T).
 */
int xiaomi_slot_choose(unsigned int slot)
{
	return slot > 1 ? -EINVAL : xiaomi_slot_set_next(slot);
}

static int xiaomi_slot_set_ota(unsigned int slot)
{
	struct xiaomi_flags f;

	xm_read_flags(&f);
	xiaomi_pending_ota(&f, slot);
	xm_set_flag("flag_last_success", f.last);
	xm_set_flag(slot ? "flag_try_sys2_failed" : "flag_try_sys1_failed", 0);
	xm_set_flag("flag_ota_reboot", f.ota);
	xm_set_flag("flag_boot_success", f.success);
	/* the first boot of slot writes R = slot; a clean boot after that confirms */
	xm_set_flag("flag_boot_rootfs", 1 - slot);
	return env_save_blocked() ? -EIO : saveenv();
}

static int do_xiaomi_slot(cmd_tbl_t *cmdtp, int flag, int argc,
			  char *const argv[])
{
	unsigned long slot;

	if (argc == 1) {
		printf("next boot: slot %u (%s)\n", xiaomi_slot_select(),
		       xiaomi_slot_select() ? "rootfs_1" : "rootfs");
		return CMD_RET_SUCCESS;
	}
	if (argc != 3 || (strcmp(argv[1], "select") && strcmp(argv[1], "ota")))
		return CMD_RET_USAGE;
	slot = simple_strtoul(argv[2], NULL, 10);
	if (slot > 1 || strlen(argv[2]) != 1)
		return CMD_RET_USAGE;
	if (!strcmp(argv[1], "ota")) {
		if (xiaomi_slot_set_ota(slot)) {
			puts("xiaomi_slot: cannot save the environment\n");
			return CMD_RET_FAILURE;
		}
		printf("next boot: slot %lu (%s) on trial: kept after a clean reboot, "
		       "the current slot again if it crashes first\n",
		       slot, slot ? "rootfs_1" : "rootfs");
		return CMD_RET_SUCCESS;
	}
	if (xiaomi_slot_set_next(slot)) {
		puts("xiaomi_slot: cannot save the environment\n");
		return CMD_RET_FAILURE;
	}
	printf("next boot: slot %lu (%s)\n", slot, slot ? "rootfs_1" : "rootfs");
	return CMD_RET_SUCCESS;
}

U_BOOT_CMD(xiaomi_slot, 3, 0, do_xiaomi_slot,
	   "show or choose the Xiaomi system slot for the next boot",
	   "\n    - show the slot the flags select\n"
	   "xiaomi_slot select <0|1>\n"
	   "    - boot rootfs (0) or rootfs_1 (1) from now on; saves the environment\n"
	   "xiaomi_slot ota <0|1>\n"
	   "    - boot that slot on trial (pending OTA): back to the current one if it crashes\n"
	   "      before a clean reboot");

/* The stock environment says bootcmd=bootmiwifi; keep it working. */
static int do_bootmiwifi(cmd_tbl_t *cmdtp, int flag, int argc,
			 char *const argv[])
{
	return run_command("bootipq", 0) ? CMD_RET_FAILURE : CMD_RET_SUCCESS;
}

U_BOOT_CMD(bootmiwifi, 1, 0, do_bootmiwifi,
	   "boot the selected Xiaomi system slot (same as bootipq)", "");
