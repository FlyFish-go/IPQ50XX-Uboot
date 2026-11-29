// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Boot a system slot once on Qualcomm BOOTCONFIG boards. The rules and the
 * reasons are in include/slot_once_core.h.
 */
#include <common.h>
#include <errno.h>
#include <slot_ops.h>
#include <slot_once_core.h>

static int once_saveenv(void)
{
	return env_save_blocked() ? -EIO : saveenv();
}

int slot_once_arm(unsigned int target, int *bootconfig_touched)
{
	int stored = slot_stored_default();
	char v[2];
	int ret;

	*bootconfig_touched = 0;
	switch (slot_once_plan(stored, target)) {
	case SLOT_ONCE_RESET_ONLY:
		return 0;
	case SLOT_ONCE_ARM:
		break;
	default:
		return -EINVAL;
	}
	if (!slot_default_writable())
		return -EBUSY;

	v[0] = (char)('0' + stored);
	v[1] = '\0';
	if (setenv(SLOT_ONCE_ENV, v))
		return -EIO;
	if (once_saveenv()) {
		setenv(SLOT_ONCE_ENV, NULL);
		return -EIO;
	}

	/* From here SLOT_ONCE_ENV stays saved even on failure: the next boot
	 * then puts the old default back, whatever this write left behind. */
	*bootconfig_touched = 1;
	ret = slot_set_default(target);
	if (ret)
		return ret;
	if (slot_stored_default() != (int)target)
		return -EIO;
	printf("Boot once: slot %u at the next boot only, then slot %d again\n",
	       target, stored);
	return 0;
}

void slot_once_boot_check(void)
{
	const char *flag = getenv(SLOT_ONCE_ENV);
	unsigned int restore = 0;

	if (!flag)
		return;
	switch (slot_once_at_boot(flag, slot_stored_default(), &restore)) {
	case SLOT_ONCE_RESTORE:
		/* SBL already chose this boot's slot: this only changes the next one. */
		printf("Boot once: this boot only; restoring default slot %u\n", restore);
		if (!slot_default_writable()) {
			puts("Boot once: BOOTCONFIG copies differ, default not restored\n");
			return;
		}
		if (slot_set_default(restore) || slot_stored_default() != (int)restore) {
			puts("Boot once: default not restored, will retry at the next boot\n");
			return;
		}
		break;
	case SLOT_ONCE_DELETE:
		break;
	case SLOT_ONCE_KEEP:
		puts("Boot once: BOOTCONFIG unreadable, default not restored yet\n");
		return;
	default:
		return;
	}
	setenv(SLOT_ONCE_ENV, NULL);
	if (once_saveenv())
		puts("Boot once: could not save the environment\n");
}
