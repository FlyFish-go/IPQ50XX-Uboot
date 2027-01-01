#!/bin/sh
# SPDX-License-Identifier: GPL-2.0+
set -eu
cd "$(dirname "$0")/.."
node --check failsafe/fsdata/main.js
node test/rescue_features.js
node test/mac_rt3000_b_ui_test.js
node test/env_protected_ui_test.js
node test/env_text_ui_test.js
