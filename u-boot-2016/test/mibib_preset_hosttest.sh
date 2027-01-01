#!/bin/sh
# Server presets against legacy rescue-page bytes and H3C layout validation.
set -eu
cd "$(dirname "$0")/.."
dir="$(mktemp -d)"
trap 'rm -rf "$dir"' EXIT
test/mibib_presets_hosttest.sh --generate 1 1 "$dir/dual.bin"
test/mibib_presets_hosttest.sh --generate 1 2 "$dir/single.bin"
test/mibib_presets_hosttest.sh --generate 1 3 "$dir/xl.bin"
test/mibib_presets_hosttest.sh --generate 2 1 "$dir/nx54-dual.bin"
test/mibib_presets_hosttest.sh --generate 2 2 "$dir/nx54-big.bin"
# SHA-256 of the previous rt3BuildMibib() outputs, including both copies and padding.
(
    cd "$dir"
    sha256sum -c <<'HASHES'
0b403b917823b51560a52a8b84cc8922e774dbd4530c47989b935dadfbe2e44a  dual.bin
dfb165f5477f82d4a343b8a9fbbc0e9fc5d487e68b0389688a1c7abbf52c30ae  single.bin
176b9516755b3961e91672fb77f14d97adfb656121011bfd8fb463fc9a3f6e54  xl.bin
008d80a52106da6f05d485167067a6404baa06e7eaf2b212478cf3d6040d001f  nx54-dual.bin
HASHES
)
# Also allow a direct byte comparison with a checkout of the older JavaScript.
if [ "${MIBIB_LEGACY_JS:-}" ]; then
    mkdir "$dir/legacy"
    node test/mibib_preset_gen.js "$MIBIB_LEGACY_JS" "$dir/legacy"
    for image in dual single xl nx54-dual; do
        cmp "$dir/$image.bin" "$dir/legacy/$image.bin"
    done
fi
gcc -std=gnu99 -Wall -Wextra -DRT3_MIBIB_HOST_TEST -Itest/rt3000_b_layout_stubs -Iinclude -Itest \
  -o "$dir/t" test/mibib_preset_hosttest.c failsafe/modules/rt3000_mibib.c
"$dir/t" "$dir/dual.bin" "$dir/single.bin" "$dir/xl.bin"
gcc -std=gnu99 -Wall -Wextra -DRT3_MIBIB_HOST_TEST -DCONFIG_H3C_LAYOUT_NX54 -Itest/rt3000_b_layout_stubs -Iinclude -Itest \
  -o "$dir/t54" test/mibib_preset_hosttest.c failsafe/modules/rt3000_mibib.c
"$dir/t54" "$dir/nx54-dual.bin" "$dir/dual.bin" "$dir/nx54-big.bin" "$dir/single.bin"
node test/mibib_preset_ui_test.js failsafe/fsdata/main.js
