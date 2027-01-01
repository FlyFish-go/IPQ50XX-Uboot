#!/bin/sh
# SPDX-License-Identifier: GPL-2.0+
set -eu
cd "$(dirname "$0")/.."
temp="$(mktemp -d)"
trap 'rm -rf "$temp"' EXIT
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -DRT3_MIBIB_HOST_TEST \
	-idirafter include -o "$temp/test" \
	test/mibib_presets_hosttest.c failsafe/modules/mibib_presets_core.c \
	failsafe/modules/rt3000_mibib.c
"$temp/test" "$@"

if [ "$#" -eq 0 ]; then
	mkdir -p "$temp/stubs/asm/arch-qca-common" "$temp/stubs/net"
	for h in common.h bootconfig.h malloc.h nand.h qpic_nand_model.h \
		slot_probe.h command.h ipq_api.h asm/arch-qca-common/smem.h \
		net/tcp.h net/httpd.h; do
		: > "$temp/stubs/$h"
	done
	run_guard() {
		name="$1"; shift
		"${CC:-cc}" -std=gnu99 -Wall -Wextra -Werror -DRT3_MIBIB_HOST_TEST \
			-DCONFIG_FAILSAFE_MIBIB_PRESETS=1 \
			"$@" -I"$temp/stubs" -idirafter include -Ifailsafe/modules \
			-o "$temp/guard_$name" \
			test/mibib_guard_slots_hosttest.c \
			failsafe/modules/mibib_presets_core.c \
			failsafe/modules/rt3000_mibib.c
		"$temp/guard_$name"
	}
	run_guard rax3000q -DCONFIG_TARGET_IPQ5018_CMCC_RAX3000Q=1 \
		-DCONFIG_FAILSAFE_MIBIB_PROFILE=8 -DCONFIG_SLOT_BOOT_ONCE=1 \
		-DTEST_GOOD_MACHID=0x08040000 -DTEST_BAD_MACHID=0x08040002 \
		-DTEST_OTHER_PROFILE=5
	run_guard ma3063v1 -DCONFIG_TARGET_IPQ5018_RUIJIE_RG_MA3063=1 \
		-DCONFIG_FAILSAFE_MIBIB_PROFILE=5 -DCONFIG_SLOT_BOOT_ONCE=1 \
		-DTEST_GOOD_MACHID=0x08040000 -DTEST_BAD_MACHID=0x08040004 \
		-DTEST_OTHER_PROFILE=8
	run_guard ma3063v3 -DCONFIG_TARGET_IPQ5018_RUIJIE_RG_MA3063_V3=1 \
		-DCONFIG_FAILSAFE_MIBIB_PROFILE=5 -DCONFIG_SLOT_BOOT_ONCE=1 \
		-DTEST_GOOD_MACHID=0x08040004 -DTEST_BAD_MACHID=0x08040000 \
		-DTEST_OTHER_PROFILE=8
	run_guard hw3000b1 -DCONFIG_TARGET_IPQ5018_HW3000B1=1 \
		-DCONFIG_FAILSAFE_MIBIB_PROFILE=4 -DCONFIG_SLOT_BOOT_ONCE=1 \
		-DTEST_MERGED_XL=1 \
		-DTEST_GOOD_MACHID=0x08040002 -DTEST_BAD_MACHID=0x08040802 \
		-DTEST_OTHER_PROFILE=9
	run_guard lyw30m -DCONFIG_TARGET_IPQ5018_LINGYAN_LYW_30M=1 \
		-DCONFIG_FAILSAFE_MIBIB_PROFILE=9 -DCONFIG_SLOT_BOOT_ONCE=1 \
		-DTEST_GOOD_MACHID=0x08040002 -DTEST_BAD_MACHID=0x08040000 \
		-DTEST_OTHER_PROFILE=4
	run_guard vs010 -DCONFIG_TARGET_IPQ5018_CUCC_VS010=1 \
		-DCONFIG_FAILSAFE_MIBIB_PROFILE=9 -DCONFIG_SLOT_BOOT_ONCE=1 \
		-DTEST_GOOD_MACHID=0x08040000 -DTEST_BAD_MACHID=0x08040002 \
		-DTEST_OTHER_PROFILE=8
	run_guard tcl -DCONFIG_TARGET_IPQ5018_TCL_T30_PRO=1 \
		-DCONFIG_FAILSAFE_MIBIB_PROFILE=10 -DCONFIG_SLOT_BOOT_ONCE=1 \
		-DTEST_GOOD_MACHID=0x08040000 -DTEST_BAD_MACHID=0x08040002 \
		-DTEST_OTHER_PROFILE=6
	run_guard cr8806 -DCONFIG_TARGET_IPQ5018_XIAOMI_CR8806=1 \
		-DCONFIG_FAILSAFE_MIBIB_PROFILE=6 -DCONFIG_SLOT_BACKEND_XIAOMI=1 \
		-DTEST_GOOD_MACHID=0x08040000 -DTEST_BAD_MACHID=0x08040002 \
		-DTEST_OTHER_PROFILE=10
	run_guard cr8806_ram_trial -DCONFIG_TARGET_IPQ5018_XIAOMI_CR8806=1 \
		-DCONFIG_FAILSAFE_MIBIB_PROFILE=6 -DCONFIG_SLOT_BACKEND_XIAOMI=1 \
		-DCONFIG_RAM_TRIAL_BUILD=1 \
		-DTEST_GOOD_MACHID=0x08040000 -DTEST_BAD_MACHID=0x08040002 \
		-DTEST_OTHER_PROFILE=10
fi
