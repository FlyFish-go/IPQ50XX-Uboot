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
            return { ok: true, json: async () => presets, blob: async () => ({ size: 524288 }) };
        }
    };
    const render = vm.runInNewContext('({' + source.slice(start, end) + '}).bindMibibPresets', scope);
    const controls = element();
    const instance = {
        container: { querySelector: () => controls },
        showElementAndHideOthers() {},
        handleFileSelect(file) { this.file = file; },
        upload(preset) { assert.equal(preset.id, 'xl'); }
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

// Exercise the production preset, upload and retry paths as one transaction.
async function scenario(kind) {
    const controls = element();
    const requests = [];
    const writes = [];
    const primary = kind === 'generic' ? 'rootfs' : 'rootfs_1';
    const secondary = primary === 'rootfs' ? 'rootfs_1' : 'rootfs';
    const id = kind === 'dual' ? 'dual' : kind === 'generic' ? 'xl' : 'big';
    const slots = [
        { name: secondary, physical_index: 2, offset: '0x3640000' },
        { name: primary, physical_index: 1, offset: '0x900000' }
    ];
    if (kind === 'generic') slots[1].slot = 0;
    if (kind === 'ambiguous') slots[1].physical_index = 2;
    const scope = {
        APP_STATE: { lang: 'zh-cn' },
        document: { createElement: element, getElementById: () => null },
        File, FormData, confirm: () => kind !== 'cancel',
        XMLHttpRequest: class {
            constructor() { this.upload = { addEventListener() {} }; }
            open(method, url) { this.url = url; }
            send(form) { this.form = form; requests.push(this); }
            finish(status, info) {
                this.status = 200;
                this.readyState = 4;
                this.responseText = JSON.stringify({ status, info });
                return this.onreadystatechange();
            }
        },
        async fetch(path, options) {
            let data;
            if (path === '/mibib/presets') data = [{ id, rootfs_bytes: 94896128 }];
            else if (path === '/mibib/preset/' + id)
                return { ok: true, blob: async () => new Blob([new Uint8Array(kind === 'short' ? 5 : 524288)]) };
            else if (path === '/boot/slots') data = { mode: 'dual', read_only: false, slots };
            else if (path === '/boot/default' && options.method === 'POST') {
                writes.push(options.body.get('target'));
                data = { status: kind === 'partial' ? 'partial' : 'ok', default: primary };
            } else if (path === '/boot/default') {
                data = { can_change: true, locked: kind === 'locked',
                    default: writes.length && kind !== 'stale' ? primary : secondary };
            } else throw Error(path);
            return { ok: true, json: async () => data };
        }
    };
    const Component = vm.runInNewContext('(' + source.slice(source.indexOf('class FileUploadComponent {'),
        source.indexOf('let unifiedUploadManager = null;')) + '\n)', scope);
    controls.querySelector = () => controls;
    const c = new Component(controls, { pageName: 'ptable' });
    c.showSuccess = (_, info) => { c.isUploading = false; c.success = info; };
    c.showError = (_, info) => { c.isUploading = false; c.error = info; };
    c.showProgress = c.updateProgress = c.setTitleAndHint = () => {};
    await c.bindMibibPresets();
    const button = controls.children.at(-1);
    if (kind === 'manual') {
        c.handleFileSelect(new File([], 'mibib-big.bin'));
        c.upload();
    } else {
        const pending = button.click();
        c.upload();
        await button.click();
        assert.equal(requests.length, 0);
        await pending;
    }
    if (kind === 'short') {
        assert.equal(c.error.type, 'mibib_preset_unavailable');
        assert.equal(requests.length, 0);
        return;
    }
    assert.equal(requests.length, 1);
    const failure = { type: kind === 'generic' ? 'mibib_primary_slot_required' :
        kind === 'bad' ? 'mibib_bad_block' : 'single_layout_needs_rootfs_selector_0' };
    const success = { target: '0:MIBIB', commit_token: 'a'.repeat(64) };
    if (kind === 'ready') await requests[0].finish('success', success);
    else await requests[0].finish('fail', failure);
    const retry = ['nx54', 'generic', 'repeat'].includes(kind);
    assert.deepEqual(writes, retry || ['partial', 'stale'].includes(kind) ? [primary] : []);
    assert.equal(requests.length, retry ? 2 : 1);
    if (retry) {
        assert.equal(requests[0].form.get('file'), requests[1].form.get('file'));
        if (kind === 'repeat') await requests[1].finish('fail', failure);
        else await requests[1].finish('success', success);
        assert.equal(writes.length, 1);
        assert.equal(requests.length, 2);
    }
    assert(requests.every(r => r.url === '/upload'));
    if (['nx54', 'generic', 'ready'].includes(kind)) {
        assert.equal(c.success.name, button.textContent);
        c.continue(false);
        assert.equal(requests.at(-1).url, '/write');
        assert.equal(requests.at(-1).form.get('commit_token'), success.commit_token);
    } else assert.equal(c.commitToken, null);
}
(async () => {
    for (const kind of ['nx54', 'generic', 'ready', 'dual', 'manual', 'short', 'bad',
        'ambiguous', 'locked', 'cancel', 'partial', 'stale', 'repeat']) await scenario(kind);
    console.log('MIBIB preset loading and primary slot retry PASS');
})().catch(error => { console.error(error); process.exitCode = 1; });
