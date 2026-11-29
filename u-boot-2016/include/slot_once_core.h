/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Boot a system slot once on Qualcomm BOOTCONFIG boards: the decisions only,
 * so the host test can check them without flash or environment.
 *
 * U-Boot cannot boot the other slot by itself here: SBL names the slot it
 * booted "rootfs" and the other "rootfs_1" before U-Boot runs, so a kernel
 * started from the other slot would see the names swapped. Instead the page
 *
 *   1. saves SLOT_ONCE_ENV = the stored default (0 or 1) in the environment,
 *   2. points BOOTCONFIG rootfs at the target slot,
 *   3. resets; SBL now boots the target with the right names,
 *
 * and early in the next boot U-Boot points BOOTCONFIG back at the saved
 * default, then deletes SLOT_ONCE_ENV. Only that next boot uses the target.
 *
 * The order makes every power cut safe: the variable is saved before
 * BOOTCONFIG changes and deleted only after BOOTCONFIG is back, and putting
 * back a value that is already there changes nothing.
 */
#ifndef __SLOT_ONCE_CORE_H__
#define __SLOT_ONCE_CORE_H__

#define SLOT_ONCE_ENV	"slot_once_revert"

enum slot_once_plan {
	SLOT_ONCE_INVALID,	/* target or stored default not 0/1: refuse */
	SLOT_ONCE_RESET_ONLY,	/* the target already is the default: just reset */
	SLOT_ONCE_ARM,		/* save SLOT_ONCE_ENV, set BOOTCONFIG, reset */
};

/* @stored: BOOTCONFIG rootfs now (negative = unreadable), @target: 0 or 1. */
static inline enum slot_once_plan slot_once_plan(int stored, unsigned int target)
{
	if (target > 1 || (stored != 0 && stored != 1))
		return SLOT_ONCE_INVALID;
	return stored == (int)target ? SLOT_ONCE_RESET_ONLY : SLOT_ONCE_ARM;
}

enum slot_once_boot {
	SLOT_ONCE_NOTHING,	/* no SLOT_ONCE_ENV */
	SLOT_ONCE_KEEP,		/* BOOTCONFIG unreadable: keep the variable, retry next boot */
	SLOT_ONCE_RESTORE,	/* point BOOTCONFIG at *restore, then delete the variable */
	SLOT_ONCE_DELETE,	/* already restored, or a value we never write: delete it */
};

/* @flag: the SLOT_ONCE_ENV text or NULL, @stored: BOOTCONFIG rootfs now. */
static inline enum slot_once_boot slot_once_at_boot(const char *flag, int stored,
						    unsigned int *restore)
{
	if (!flag)
		return SLOT_ONCE_NOTHING;
	if ((flag[0] != '0' && flag[0] != '1') || flag[1])
		return SLOT_ONCE_DELETE;
	*restore = (unsigned int)(flag[0] - '0');
	if (stored != 0 && stored != 1)
		return SLOT_ONCE_KEEP;
	return stored == (int)*restore ? SLOT_ONCE_DELETE : SLOT_ONCE_RESTORE;
}

#endif /* __SLOT_ONCE_CORE_H__ */
