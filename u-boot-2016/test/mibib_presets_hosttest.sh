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
