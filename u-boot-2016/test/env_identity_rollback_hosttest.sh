#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out_h3c="$(mktemp)"
out_gen="$(mktemp)"
out_rax="$(mktemp)"
out_rng="$(mktemp)"
trap 'rm -f "$out_h3c" "$out_gen" "$out_rax" "$out_rng"' EXIT

gcc -std=gnu99 -Wall -Wextra -Werror \
    -DCONFIG_H3C_IPQ5018_COMMON=1 -DCONFIG_TARGET_IPQ5018_H3C_HW_A=1 \
    -DCONFIG_IPQ5018_ENV=1 \
    -Itest/env_identity_stubs -Ifailsafe/modules -idirafter include \
    test/env_identity_rollback_hosttest.c -o "$out_h3c"
"$out_h3c"

gcc -std=gnu99 -Wall -Wextra -Werror \
    -Itest/env_identity_stubs -Ifailsafe/modules -idirafter include \
    test/env_identity_rollback_hosttest.c -o "$out_gen"
"$out_gen"

gcc -std=gnu99 -Wall -Wextra -Werror \
    -DCONFIG_FAILSAFE_MAC_ENV_ONLY=1 -DCONFIG_IPQ5018_ENV=1 \
    -Itest/env_identity_stubs -Ifailsafe/modules -idirafter include \
    test/env_identity_rollback_hosttest.c -o "$out_rax"
"$out_rax"

gcc -std=gnu99 -Wall -Wextra -Werror \
    -DHOSTTEST_DYNAMIC_ENV_RANGE=1 -DCONFIG_IPQ5018_ENV=1 \
    -Itest/env_identity_stubs -Ifailsafe/modules -idirafter include \
    test/env_identity_rollback_hosttest.c -o "$out_rng"
"$out_rng"
