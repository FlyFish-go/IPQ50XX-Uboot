// SPDX-License-Identifier: GPL-2.0+
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const src = fs.readFileSync('failsafe/fsdata/main.js', 'utf8');
const links = {mac:{style:{}}, oemdata:{style:{}}};
const ctx = {APP_STATE:{}, document:{querySelector(s) { return links[s.split('"')[1]]; }}};
vm.runInNewContext(src.slice(src.indexOf('function applyRescueFeatures('),
    src.indexOf('function appInit(')), ctx);
for (const mac of [false, true]) for (const oemdata of [false, true]) {
    ctx.applyRescueFeatures({features:{mac,oemdata}});
    assert.equal(links.mac.style.display, mac ? '' : 'none');
    assert.equal(links.oemdata.style.display, oemdata ? '' : 'none');
}
ctx.applyRescueFeatures({});
assert.equal(links.mac.style.display, 'none');
console.log('Rescue menu capabilities PASS');
