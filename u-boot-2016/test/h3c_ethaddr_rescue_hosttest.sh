#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out="$(mktemp)"
trap 'rm -f "$out"' EXIT

run_board() {
	label="$1"
	shift
	gcc -std=gnu99 -Wall -Wextra -Werror \
	    -DCONFIG_H3C_IPQ5018_COMMON=1 \
	    -DEXPECTED_BOARD_LABEL="\"$label\"" \
	    "$@" \
	    -Itest/env_identity_stubs -idirafter include \
	    test/h3c_ethaddr_rescue_hosttest.c -o "$out"
	"$out"
}

run_board "H3C HW-A" -DCONFIG_TARGET_IPQ5018_H3C_HW_A=1
run_board "H3C NX54" -DCONFIG_TARGET_IPQ5018_H3C_HW_A=1 -DCONFIG_H3C_LAYOUT_NX54=1
run_board "H3C HW-B" -DCONFIG_TARGET_IPQ5018_H3C_RT3000_B=1
run_board "H3C HW-C" -DCONFIG_TARGET_IPQ5018_H3C_HW_C=1
run_board "H3C HW-D / NX30" -DCONFIG_TARGET_IPQ5018_H3C_HW_D=1

gcc -std=gnu99 -Wall -Wextra -Werror     -DCONFIG_TARGET_IPQ5018_CMCC_RAX3000Q=1     -DCONFIG_FAILSAFE_MAC_ENV_ONLY=1     -DEXPECTED_BOARD_LABEL="\"IPQ5018\""     -Itest/env_identity_stubs -idirafter include     test/h3c_ethaddr_rescue_hosttest.c -o "$out"
"$out"
