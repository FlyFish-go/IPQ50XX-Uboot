/*
 * Host test for include/slot_once_core.h: the decisions of boot-once on
 * BOOTCONFIG boards, and a simulation that cuts the power after every flash
 * write of a request and of the boot that follows it.
 */
#include <stdio.h>
#include <string.h>
#include <slot_once_core.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)

/* Flash state: BOOTCONFIG rootfs value and the saved SLOT_ONCE_ENV. */
struct flash { int bootcfg; char env[4]; int has_env; };

/* The steps of lib/slot_once.c, each one flash write; stop after @cut writes. */
static void request(struct flash *f, unsigned int target, int cut)
{
	int n = 0;

	switch (slot_once_plan(f->bootcfg, target)) {
	case SLOT_ONCE_ARM:
		snprintf(f->env, sizeof(f->env), "%d", f->bootcfg);
		f->has_env = 1;
		if (++n == cut) return;
		f->bootcfg = (int)target;
		break;
	default:
		break;
	}
}

/* One boot: SBL picks BOOTCONFIG, then U-Boot runs the boot check. */
static int boot(struct flash *f, int cut)
{
	unsigned int restore = 9;
	int booted = f->bootcfg, n = 0;

	switch (slot_once_at_boot(f->has_env ? f->env : NULL, f->bootcfg, &restore)) {
	case SLOT_ONCE_RESTORE:
		f->bootcfg = (int)restore;
		if (++n == cut) return booted;
		/* fall through */
	case SLOT_ONCE_DELETE:
		f->has_env = 0;
		break;
	default:
		break;
	}
	return booted;
}

int main(void)
{
	unsigned int r = 7;
	int def, target, cut, cut2;

	CHECK(slot_once_plan(0, 1) == SLOT_ONCE_ARM);
	CHECK(slot_once_plan(1, 0) == SLOT_ONCE_ARM);
	CHECK(slot_once_plan(1, 1) == SLOT_ONCE_RESET_ONLY);
	CHECK(slot_once_plan(-5, 1) == SLOT_ONCE_INVALID);
	CHECK(slot_once_plan(2, 1) == SLOT_ONCE_INVALID);
	CHECK(slot_once_plan(0, 2) == SLOT_ONCE_INVALID);

	CHECK(slot_once_at_boot(NULL, 0, &r) == SLOT_ONCE_NOTHING && r == 7);
	CHECK(slot_once_at_boot("0", 1, &r) == SLOT_ONCE_RESTORE && r == 0);
	CHECK(slot_once_at_boot("1", 0, &r) == SLOT_ONCE_RESTORE && r == 1);
	CHECK(slot_once_at_boot("1", 1, &r) == SLOT_ONCE_DELETE);
	CHECK(slot_once_at_boot("0", -5, &r) == SLOT_ONCE_KEEP);
	CHECK(slot_once_at_boot("", 0, &r) == SLOT_ONCE_DELETE);
	CHECK(slot_once_at_boot("2", 0, &r) == SLOT_ONCE_DELETE);
	CHECK(slot_once_at_boot("01", 0, &r) == SLOT_ONCE_DELETE);
	CHECK(slot_once_at_boot("1x", 0, &r) == SLOT_ONCE_DELETE);

	for (def = 0; def < 2; def++)
		for (target = 0; target < 2; target++) {
			/* No power cut: the target boots once, then the default for good. */
			struct flash f = { def, "", 0 };
			request(&f, (unsigned int)target, 0);
			CHECK(boot(&f, 0) == target);
			CHECK(f.bootcfg == def && !f.has_env);
			CHECK(boot(&f, 0) == def && boot(&f, 0) == def);

			/* Power cut inside the request or the first boot: within two
			 * boots the default is back and the variable is gone. */
			for (cut = 1; cut <= 2; cut++)
				for (cut2 = 0; cut2 <= 2; cut2++) {
					struct flash g = { def, "", 0 };
					int b1;
					request(&g, (unsigned int)target, cut);
					b1 = boot(&g, cut2);
					CHECK(b1 == def || b1 == target);
					boot(&g, 0);
					CHECK(g.bootcfg == def && !g.has_env);
					CHECK(boot(&g, 0) == def);
				}
		}

	puts("PASS slot_once_core");
	return 0;
}
