#!/usr/bin/env node
// SPDX-License-Identifier: GPL-2.0-or-later
// Host UI regression tests using only sealed public release assets (no private
// official firmware needed). Covers:
//   1. NX30 SN download command copy on BOTH Windows (ps51) and macOS/Linux (sh),
//      plus verifying platform auto-selection and zero console/page errors.
//   2. NX54 step 3 consistency (no-stock-upgrade guidance in zh & en, Next
//      enabled without upgrade checkbox, passwordless login guidance kept) vs
//      NX30-family models still requiring step 3 upgrade confirmation.
// Usage:
//   node web/tests/test_web_ui.js SITE_DIR
'use strict';
const { chromium } = require('playwright');
const http = require('http');
const fs = require('fs');
const path = require('path');

const SITE_DIR = process.argv[2];
if (!SITE_DIR || !fs.existsSync(path.join(SITE_DIR, 'index.html'))) {
  console.error('usage: node test_web_ui.js SITE_DIR');
  process.exit(2);
}

const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'application/javascript; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.json': 'application/json; charset=utf-8',
};

let pass = 0, fail = 0;
const ok = (name, cond, extra) => {
  cond ? pass++ : fail++;
  console.log((cond ? 'PASS ' : 'FAIL ') + name + (extra ? ' — ' + extra : ''));
};

function startServer(root) {
  return new Promise((resolve) => {
    const srv = http.createServer((req, res) => {
      const clean = req.url.split('?')[0].replace(/^\/+/, '') || 'index.html';
      const file = path.resolve(root, clean);
      if (!file.startsWith(path.resolve(root) + path.sep) || !fs.existsSync(file) || fs.statSync(file).isDirectory()) {
        res.writeHead(404); res.end('not found'); return;
      }
      res.writeHead(200, { 'Content-Type': MIME[path.extname(file)] || 'application/octet-stream' });
      fs.createReadStream(file).pipe(res);
    });
    srv.listen(0, '127.0.0.1', () => resolve(srv));
  });
}

(async () => {
  const guide = fs.existsSync(path.join(SITE_DIR, '../en/bootbridge/index.html'));
  const srv = await startServer(guide ? path.resolve(SITE_DIR, '..') : SITE_DIR);
  const base = 'http://127.0.0.1:' + srv.address().port;
  const browser = await chromium.launch(process.env.CHROMIUM ? { executablePath: process.env.CHROMIUM } : {});
  try {
    // 1. NX30 copy command regression on BOTH Windows (ps51) and macOS/Linux (sh)
    const testSn = '219801A2W31234567890';
    for (const plat of [
      { name: 'Windows', ua: 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/120.0.0.0', defaultTab: 'ps51', marker: 'Invoke-RestMethod', otherTab: 'sh', otherMarker: 'curl' },
      { name: 'Linux/macOS', ua: 'Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 Chrome/120.0.0.0', defaultTab: 'sh', marker: 'curl', otherTab: 'ps51', otherMarker: 'Invoke-RestMethod' },
    ]) {
      const ctx = await browser.newContext({ viewport: { width: 1280, height: 900 }, userAgent: plat.ua });
      const page = await ctx.newPage();
      const problems = [];
      page.on('console', (m) => { if (m.type() === 'error') problems.push(m.text()); });
      page.on('pageerror', (e) => problems.push('pageerror: ' + e.message));
      await page.addInitScript(() => {
        window.__copied = [];
        Object.defineProperty(navigator, 'clipboard', {
          configurable: true,
          value: { writeText: (t) => { window.__copied.push(String(t)); return Promise.resolve(); } },
        });
      });
      await page.route('https://magic.h3c.com/smarthomeback/rest/ihomers/getGwBestVerNew', (route) =>
        route.fulfill({ status: 200, contentType: 'application/json',
          body: JSON.stringify({ retCode: 0, gwBestVer: 'NX30V100R012' }) }));

      await page.goto(base + (guide ? '/bootbridge/index.html' : '/index.html'));
      ok('NX30/' + plat.name + ': page boots', await page.isHidden('#boot-fail'));
      await page.click('[data-model="NX30"]');
      await page.click('[data-act="next"]');
      await page.fill('#sn', testSn);
      await page.click('[data-act="sn-check"]');
      await page.waitForSelector('#cmdtext', { timeout: 10000 });

      const activeTab = await page.getAttribute('[role="tab"][aria-selected="true"]', 'data-tab');
      ok('NX30/' + plat.name + ': auto-selects ' + plat.defaultTab, activeTab === plat.defaultTab, 'got ' + activeTab);

      for (const [tab, marker] of [[plat.defaultTab, plat.marker], [plat.otherTab, plat.otherMarker]]) {
        if ((await page.getAttribute('[data-tab="' + tab + '"]', 'aria-selected')) !== 'true') {
          await page.click('[data-tab="' + tab + '"]');
        }
        const shown = await page.textContent('#cmdtext');
        await page.evaluate(() => { window.__copied = []; });
        await page.click('[data-copy="cmd"]');
        await page.waitForSelector('.toast', { timeout: 5000 });
        const copied = await page.evaluate(() => window.__copied[window.__copied.length - 1] || '');
        ok('NX30/' + plat.name + ' [' + tab + ']: copy button copies exact command',
          copied === shown && copied.includes(testSn) && copied.includes('NX30V100R012') && copied.includes(marker));
      }
      ok('NX30/' + plat.name + ': no console/page errors', problems.length === 0, problems.join(' | '));
      await ctx.close();
    }

    // 2. NX54 step 3 consistency (zh & en) vs NX30-family models
    for (const lang of ['zh', 'en']) {
      const ctx = await browser.newContext({ viewport: { width: 1280, height: 900 } });
      const page = await ctx.newPage();
      const problems = [];
      page.on('console', (m) => { if (m.type() === 'error') problems.push(m.text()); });
      page.on('pageerror', (e) => problems.push('pageerror: ' + e.message));
      await page.goto(base + (guide ? (lang === 'en' ? '/en' : '') + '/bootbridge/index.html' : '/index.html'));
      if (!guide) await page.click('[data-set="lang"][data-val="' + lang + '"]');

      // Select NX54
      await page.click('[data-model="NX54"]');
      const s1 = await page.textContent('.bb-current');
      const statusText = await page.textContent('.bb-status');
      ok('NX54/' + lang + ': step 1 & status show no-upgrade-needed',
        lang === 'zh' ? (s1.includes('不用先升级') && statusText.includes('不用先升级'))
                      : (s1.includes('no upgrade needed') && statusText.includes('Not required')));

      // Step 2
      await page.click('[data-act="next"]');
      const s2 = await page.textContent('.bb-current');
      ok('NX54/' + lang + ': step 2 does not require upgrading stock first',
        lang === 'zh' ? (s2.includes('不用先升级') && !s2.includes('需要先升级到'))
                      : (s2.includes('does not need upgrading first') && !s2.includes('must first be upgraded')));

      // Step 3
      await page.click('[data-act="next"]');
      const s3 = await page.textContent('.bb-current');
      ok('NX54/' + lang + ': step 3 consistent (no upgrade warning/checkbox, Next enabled)',
        await page.locator('[data-act="toggle-up"]').count() === 0 &&
        !(await page.locator('[data-act="next"]').isDisabled()) &&
        (lang === 'zh' ? (s3.includes('不用先升级') && !s3.includes('必须先升级') && s3.includes('原厂登录页只有'))
                       : (s3.includes('No stock upgrade needed') && !s3.includes('Upgrade to NX54V100R014 first') && s3.includes('Click Login'))));

      // Step 5 also keeps passwordless login note; Step 6 FAQ matches oemAny
      await page.click('[data-go="5"]');
      const s5 = await page.textContent('.bb-current');
      ok('NX54/' + lang + ': step 5 shows passwordless login note',
        lang === 'zh' ? s5.includes('原厂登录页只有') : s5.includes('Click Login'));

      await page.click('[data-go="6"]');
      const s6 = await page.textContent('.bb-current');
      ok('NX54/' + lang + ': step 6 FAQ does not blame missing R014 upgrade',
        lang === 'zh' ? (s6.includes('不需要先升级') && s6.includes('NX54-EU'))
                      : (s6.includes('does not require a stock upgrade') && s6.includes('NX54-EU')));

      // Switch to NX30 and confirm step 3 STILL requires upgrade checkbox
      await page.click('[data-go="1"]');
      await page.click('[data-model="NX30"]');
      await page.click('[data-go="3"]');
      const nx30s3 = await page.textContent('.bb-current');
      ok('NX30/' + lang + ': step 3 still requires upgrade warning and checkbox',
        await page.locator('[data-act="toggle-up"]').count() === 1 &&
        await page.locator('[data-act="next"]').isDisabled() &&
        (lang === 'zh' ? nx30s3.includes('必须先升级到 NX30V100R012') : nx30s3.includes('Upgrade to NX30V100R012 first')));

      ok('UI/' + lang + ': no console/page errors', problems.length === 0, problems.join(' | '));
      await ctx.close();
    }
  } finally {
    await browser.close();
    srv.close();
  }
  console.log(pass + ' passed, ' + fail + ' failed');
  process.exit(fail ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
