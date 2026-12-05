// SPDX-License-Identifier: GPL-2.0+
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const source = fs.readFileSync(process.argv[2], 'utf8');
const start = source.indexOf('    async bindMibibPresets() {');
const end = source.indexOf('\n    /**', start);
assert(start > 0 && end > start);
assert(!source.includes('RT3_MIBIB_ROWS'));

function element() {
    return {
        isConnected: true,
        hidden: true,
        children: [],
        appendChild(child) { this.children.push(child); },
        addEventListener(event, callback) { this[event] = callback; }
    };
}

async function check(presets, labels) {
    const requests = [];
    const scope = {
        APP_STATE: { lang: 'en' },
        document: { createElement: element },
        File: class { constructor(data, name) { this.name = name; } },
        fetch: async (path) => {
            requests.push(path);
            return { ok: true, json: async () => presets, blob: async () => 'preset' };
        }
    };
    const render = vm.runInNewContext('({' + source.slice(start, end) + '}).bindMibibPresets', scope);
    const controls = element();
    const instance = {
        container: { querySelector: () => controls },
        handleFileSelect(file) { this.file = file; }
    };
    await render.call(instance);
    const buttons = controls.children.filter(x => x.type === 'button');
    assert.deepEqual(buttons.map(x => x.textContent), labels);
    assert.equal(controls.hidden, !labels.length);
    assert.deepEqual(requests, ['/mibib/presets']);
    if (buttons.length > 1) {
        await buttons[1].click();
        assert.deepEqual(requests, ['/mibib/presets', '/mibib/preset/xl']);
        assert.equal(instance.file.name, 'mibib-xl.bin');
    }
}

(async () => {
    await check([], []);
    await check([{ id: 'dual', rootfs_bytes: 60817408 }, { id: 'xl', rootfs_bytes: 121634816 }],
        ['OEM dual system (2 × 58 MiB)', 'Extra-large XL (one 116 MiB rootfs)']);
    console.log('MIBIB preset controls follow the server manifest');
})().catch(error => { console.error(error); process.exitCode = 1; });
