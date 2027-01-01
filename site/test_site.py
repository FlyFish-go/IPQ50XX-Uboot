#!/usr/bin/env python3
"""Site build and device-catalog regression tests."""

import json
import re
import sys
import tempfile
import unittest
from pathlib import Path

SITE_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SITE_DIR))
import build as site_build  # noqa: E402


def js_norm(s):
    """Mirror site/static/site.js norm()."""
    return re.sub(r'[\s\-_./·（）()【】\[\]，,、!！]+', '', s.lower())


def parse_device_rows(html_text):
    """Return list of (section_id, href, data_k, row_html) from devices/index.html."""
    rows = []
    for sec in re.finditer(r'<section data-group><h2 id="([^"]+)">(.*?)</section>', html_text, re.S):
        sec_id, sec_body = sec.group(1), sec.group(2)
        for tr in re.finditer(r'<tr[^>]*data-k="([^"]+)"[^>]*>(.*?)</tr>', sec_body, re.S):
            data_k, row_html = tr.group(1), tr.group(2)
            m = re.search(r'<a href="([^"]+)"', row_html)
            rows.append((sec_id, m.group(1) if m else '', data_k, row_html))
    return rows


class SiteBuildTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls._tmp = tempfile.TemporaryDirectory(prefix='site-test-')
        cls.out = Path(cls._tmp.name)
        cls.page_count = site_build.build(cls.out)

    @classmethod
    def tearDownClass(cls):
        cls._tmp.cleanup()

    def test_bootbridge_release_matches_guides(self):
        from bootbridge import release_meta
        release = release_meta()
        nx30, nx54 = release['nx30_uboot'], release['nx54_uboot']
        for root in (self.out, self.out / 'en'):
            assets = root / 'bootbridge/assets'
            catalog = (assets / 'catalog.js').read_text(encoding='utf-8')
            meta = json.JSONDecoder().raw_decode(catalog.split(' = ', 1)[1])[0]['meta']
            self.assertEqual(meta['release'], release['rule_set'])
            self.assertEqual((meta['nx30Uboot'], meta['nx54Uboot']), (nx30, nx54))
            self.assertEqual(meta['label'], f'NX30 {nx30} · NX54 {nx54}')
            self.assertNotIn('{uboot}', (assets / 'strings.js').read_text(encoding='utf-8'))
            guide = (root / 'install/bootbridge.html').read_text(encoding='utf-8')
            self.assertNotIn('{{bb.', guide)
            for model in release['models']:
                version = nx54 if model == 'NX54' else nx30
                page = root / f'devices/h3c-{model.lower()}.html'
                self.assertIn(version, page.read_text(encoding='utf-8'))
                self.assertIn(version, guide)

    def test_build_produced_zh_and_en_pages(self):
        self.assertGreater(self.page_count, 30)
        for rel in (
            'devices/index.html',
            'devices/cucc-vs010.html',
            'devices/lyw-30m.html',
            'install/shell.html',
            'install/ram-trial.html',
            'use/rescue.html',
            'tools/fwunpack.html',
            'en/devices/index.html',
            'en/devices/cucc-vs010.html',
            'en/devices/lyw-30m.html',
            'en/install/shell.html',
            'en/install/ram-trial.html',
            'en/use/rescue.html',
            'en/tools/fwunpack.html',
        ):
            self.assertTrue((self.out / rel).is_file(), f'missing generated page {rel}')

    def test_cmlyq706x_is_independent_searchable_untested_entry(self):
        for lang_prefix in ('', 'en/'):
            idx = (self.out / f'{lang_prefix}devices/index.html').read_text(encoding='utf-8')
            rows = parse_device_rows(idx)

            cucc_rows = [r for r in rows if r[1].endswith('cucc-vs010.html')]
            lyw_rows = [r for r in rows if r[1].endswith('lyw-30m.html')]
            self.assertEqual(len(cucc_rows), 1, f'{lang_prefix}: expected one cucc-vs010 row')
            self.assertEqual(len(lyw_rows), 1, f'{lang_prefix}: expected one lyw-30m row')

            # cucc-vs010 must be under untested, NOT under ok ("Can be installed")
            self.assertEqual(cucc_rows[0][0], 'untested')
            self.assertEqual(lyw_rows[0][0], 'ok')

            # Search queries that must find cucc-vs010 and must NOT match lyw-30m
            for q in ('CMLYQ706X', 'cmlyq706x', '706X', 'MP02.1', 'AX3000_Q03'):
                nq = js_norm(q)
                hits = [r[1] for r in rows if nq in r[2]]
                self.assertIn('cucc-vs010.html', hits, f'{lang_prefix}: query {q!r} missed cucc-vs010')
                self.assertNotIn('lyw-30m.html', hits, f'{lang_prefix}: query {q!r} wrongly matched lyw-30m')

            # Searching VS010 must surface BOTH MP03.3 (lyw-30m) and MP02.1 (cucc-vs010)
            vs010_hits = [r[1] for r in rows if js_norm('VS010') in r[2]]
            self.assertIn('cucc-vs010.html', vs010_hits)
            self.assertIn('lyw-30m.html', vs010_hits)

            # lyw-30m alias display in the verified table must not advertise VS010 MAX
            self.assertNotIn('VS010 MAX', re.sub(r'<[^>]+>', '', lyw_rows[0][3].split('</td>')[0]))

    def test_cucc_vs010_pages_keep_trial_route_and_prevent_misflash(self):
        zh = (self.out / 'devices/cucc-vs010.html').read_text(encoding='utf-8')
        en = (self.out / 'en/devices/cucc-vs010.html').read_text(encoding='utf-8')

        for label, html_text in (('zh', zh), ('en', en)):
            self.assertIn('https://github.com/FlyFish-go/IPQ50XX-Uboot/issues/2', html_text, label)
            self.assertIn('0x8040000', html_text, label)
            self.assertIn('0x8040002', html_text, label)
            self.assertIn('VS010 MAX', html_text, label)
            self.assertIn('lyw-30m.html', html_text, label)
            self.assertIn('ipq5018_cucc_vs010-ram.uimg', html_text, label)
            # Must not reference nonexistent -untested filename or fabricated release tags
            self.assertNotIn('ipq5018_cucc_vs010-untested', html_text, label)
            self.assertRegex(html_text, r'releases/tag/v0[.]4[.]1[^<]+</a>.{0,15}ipq5018_cucc_vs010-ram[.]uimg', label)
            self.assertNotIn('v0.4.0-dev', html_text, label)
            self.assertNotIn('v0.4.1-dev', html_text, label)
            # Must not tell users to expect UNTESTED BOARD banner in serial output
            self.assertNotIn('UNTESTED BOARD: not verified on hardware', html_text, label)
            # Must stay on RAM-trial route, not offer flash-write step
            self.assertNotIn('id="step-flash"', html_text, label)

        self.assertNotRegex(zh, '未实测|未验证|还没测|未完整验证')
        self.assertNotIn('not tested', en.lower())

        # Must not appear in verified rescue_table
        for rel in ('use/rescue.html', 'en/use/rescue.html'):
            rescue_html = (self.out / rel).read_text(encoding='utf-8')
            self.assertNotIn('cucc-vs010.html', rescue_html)

    def test_navigation_links_and_lyw_cross_reference(self):
        for rel in (
            'devices/lyw-30m.html',
            'en/devices/lyw-30m.html',
            'install/shell.html',
            'en/install/shell.html',
            'install/ram-trial.html',
            'en/install/ram-trial.html',
        ):
            text = (self.out / rel).read_text(encoding='utf-8')
            self.assertIn('cucc-vs010.html', text, f'{rel} missing link to cucc-vs010.html')

        for rel in ('devices/lyw-30m.html', 'en/devices/lyw-30m.html'):
            text = (self.out / rel).read_text(encoding='utf-8')
            self.assertIn('VS010 MAX', text)
            self.assertIn('0x8040002', text)
            self.assertIn('0x8040000', text)

    def test_fwunpack_target_includes_cucc_vs010_mp02_1(self):
        for rel in ('tools/fwunpack.html', 'en/tools/fwunpack.html'):
            text = (self.out / rel).read_text(encoding='utf-8')
            m = re.search(r'<script id="fw-target-data" type="application/json">(.*?)</script>', text, re.S)
            self.assertIsNotNone(m, f'{rel}: missing fw-target-data')
            targets = {t['id']: t for t in json.loads(m.group(1))}
            self.assertIn('cucc-vs010', targets)
            self.assertIn('config@mp02.1', targets['cucc-vs010']['configs'])

    def test_untested_banner_matches_artifact_suffix(self):
        for rel in ('devices/cmcc-pz-l8.html', 'en/devices/cmcc-pz-l8.html',
                    'devices/ruijie-rg-ma3063-v3.html', 'en/devices/ruijie-rg-ma3063-v3.html'):
            self.assertIn('UNTESTED BOARD: not verified on hardware',
                          (self.out / rel).read_text(encoding='utf-8'), rel)

    def test_no_private_paths_in_site_sources_or_output(self):
        pat = re.compile(r'/home/[A-Za-z0-9._-]+/')
        for p in SITE_DIR.rglob('*'):
            if not p.is_file() or 'dist' in p.parts or '__pycache__' in p.parts:
                continue
            if p.suffix in ('.yaml', '.md', '.py', '.json', '.js', '.css'):
                content = p.read_text(encoding='utf-8')
                self.assertIsNone(pat.search(content), f'private path in {p}')
        for p in self.out.rglob('*.html'):
            self.assertIsNone(pat.search(p.read_text(encoding='utf-8')), f'private path in {p}')


if __name__ == '__main__':
    unittest.main()
