#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
bin=$(mktemp)
trap 'rm -f "$bin"' EXIT
gcc -std=gnu99 -Wall -Wextra -Werror -DCONFIG_FAILSAFE_MAC_ENV_ONLY=1 \
    -DCONFIG_IPQ5018_ENV=1 -DCONFIG_FAILSAFE_MAC_MANAGEMENT=1 \
    -Itest/env_identity_stubs -Ifailsafe/modules -idirafter include \
    test/rax_mac_hosttest.c -o "$bin"
"$bin"
