#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Public-asset tampering/provenance tests; needs BB_PUBLIC_RELEASE."""
import copy
import json
import hashlib
import io
import lzma
import os
from pathlib import Path
import shutil
import sys
import struct
import tarfile
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from prepare_release import verify_provenance, verify_release


@unittest.skipUnless(os.environ.get('BB_PUBLIC_RELEASE'), 'BB_PUBLIC_RELEASE required')
class Release(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.release = Path(os.environ['BB_PUBLIC_RELEASE'])
        cls.meta = json.loads((cls.release / 'release.json').read_text())
        d = cls.release / 'builds' / 'NX54'
        cls.plan = json.loads((d / 'plan.json').read_text())
        cls.data = (d / 'plan.bin').read_bytes()
        cls.audit = json.loads((d / 'provenance.json').read_text())

    def test_sealed_release(self):
        meta = verify_release(self.release)
        self.assertRegex(meta['rule_set'], r'^BB2-R[1-9][0-9]*$')
        if self.release.name.startswith('BB2-R'):
            self.assertEqual(meta['rule_set'], self.release.name)

    def test_wrong_version_with_updated_checksum(self):
        with tempfile.TemporaryDirectory() as t:
            d = Path(t) / 'release'
            shutil.copytree(self.release, d)
            manifest = d / 'release.json'
            manifest.write_text(json.dumps(dict(self.meta, nx54_uboot='v99.99.99')))
            sums = d / 'SHA256SUMS'
            digest = hashlib.sha256(manifest.read_bytes()).hexdigest()
            sums.write_text(''.join(digest + '  release.json\n' if line.endswith('  release.json\n') else line
                                    for line in sums.read_text().splitlines(True)))
            with self.assertRaisesRegex(ValueError, 'version mismatch'):
                verify_release(d)

    def test_nand_policy(self):
        from prepare_release import verify_pack
        raw = (self.release / 'rules.bbpack').read_bytes()
        rules = (self.release / 'rules.txt').read_bytes()
        for bad in (rules.replace(b'|DS35M1GA ', b' '), rules.replace(b'# held,', b'# omitted,')):
            with self.assertRaisesRegex(ValueError, 'NAND'):
                verify_pack(raw, bad, self.meta, 'rules')

    def test_no_xor(self):
        self.assertEqual({o[0] for o in self.plan['ops']}, {1, 2})

    def test_each_literal_accounted(self):
        verify_provenance(self.plan, self.data, self.audit)
        self.assertEqual(sum(x['bytes'] for x in self.audit['literals']), len(self.data))

    def test_corrupt_data(self):
        with self.assertRaises(ValueError):
            verify_provenance(self.plan, self.data[:-1] + bytes([self.data[-1] ^ 1]), self.audit)

    def test_missing_owner(self):
        audit = copy.deepcopy(self.audit)
        audit['literals'][0]['origin'] = 'official:kernel'
        with self.assertRaises(ValueError): verify_provenance(self.plan, self.data, audit)

    def test_unaccounted_data(self):
        audit = copy.deepcopy(self.audit)
        audit['literals'].pop()
        with self.assertRaises(ValueError): verify_provenance(self.plan, self.data, audit)

    def test_reject_xor(self):
        plan = copy.deepcopy(self.plan)
        plan['ops'][0][0] = 3
        with self.assertRaises(ValueError): verify_provenance(plan, self.data, self.audit)

    def test_target_mapping(self):
        audit = copy.deepcopy(self.audit)
        audit['literals'][0]['target_offset'] += 1
        with self.assertRaises(ValueError): verify_provenance(self.plan, self.data, audit)

    def test_reject_extra_vendor_image(self):
        with tempfile.TemporaryDirectory() as t:
            d = Path(t) / 'release'
            shutil.copytree(self.release, d)
            (d / 'bridge-base.bin').write_bytes(b'forbidden')
            with self.assertRaisesRegex(ValueError, 'unlisted'): verify_release(d)

    def test_checksum_required(self):
        with tempfile.TemporaryDirectory() as t:
            d = Path(t) / 'release'
            shutil.copytree(self.release, d)
            (d / 'builds/NX54/plan.bin').write_bytes(b'corrupt')
            with self.assertRaisesRegex(ValueError, 'checksum'): verify_release(d)

    def test_hidden_pack_has_no_nx54(self):
        raw = (self.release / 'rules.bbpack').read_bytes()
        rules_len, = struct.unpack_from('<I', raw, 8)
        rules = raw[64:64 + rules_len]
        self.assertNotIn(b'board NX54', rules)
        self.assertIn(('set ' + self.meta['rule_set'] + '\n').encode(), rules)
        archive = lzma.decompress(raw[64 + rules_len:], format=lzma.FORMAT_ALONE)
        with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
            self.assertEqual(set(tar.getnames()), {f'candidates/h3c-hw-{g}.mbn' for g in 'abcd'})

    def test_nx54_mdio_fix(self):
        meta = verify_release(self.release)
        raw = (self.release / 'rules-nx54.bbpack').read_bytes()
        rules_len, = struct.unpack_from('<I', raw, 8)
        rules = raw[64:64 + rules_len]
        self.assertEqual(rules, (self.release / 'rules-nx54.txt').read_bytes())
        self.assertIn(f"set {meta['rule_set']}\n".encode(), rules)
        archive = lzma.decompress(raw[64 + rules_len:], format=lzma.FORMAT_ALONE)
        with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
            mbn = tar.extractfile('candidates/h3c-nx54.mbn').read()
        digest = hashlib.sha256(mbn).hexdigest()
        if meta["rule_set"] == "BB2-R9":
            self.assertEqual(digest, '4ebf0e8324bbc3d49ce057d53802c3560b861d24ff49d626484861f948aeb8ee')
        self.assertIn((meta['nx54_uboot'] + '-').encode(), mbn)
        rows = [line for line in rules.decode().splitlines() if line.startswith('candidate NX54-')]
        self.assertEqual(len(rows), 17)
        for row in rows:
            self.assertIn('sha256=' + digest, row.split())

    def test_both_packs_contain_final_release(self):
        expected = dict(a='0e7fdfc682a978e79726da6addb77fb0f157fb4ab79f6e5f1e04b1d0ca8ca926',
                        b='d14601b654ba22dd013e87a3cce2de52f91e5b86d81b48bce574e6976ae40100',
                        c='47a91ed64040b21ef73e80799894ca22b877f5312a5a12bf337f670bfe32faeb',
                        d='2f0b037a35d4504dc2260d7e29be5ac43af7c1fa7b4160a1ed43b36c82393d30')
        actual = {}
        for name in ('rules.bbpack', 'rules-nx54.bbpack'):
            raw = (self.release / name).read_bytes()
            rules_len, = struct.unpack_from('<I', raw, 8)
            archive = lzma.decompress(raw[64 + rules_len:], format=lzma.FORMAT_ALONE)
            with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
                for group, digest in expected.items():
                    mbn = tar.extractfile(f'candidates/h3c-hw-{group}.mbn').read()
                    value = hashlib.sha256(mbn).hexdigest()
                    self.assertEqual(actual.setdefault(group, value), value)
                    if self.meta['rule_set'] == 'BB2-R9':
                        self.assertEqual(value, digest)
                    self.assertIn((self.meta['nx30_uboot'] + '-').encode(), mbn)
                    self.assertNotIn(b'v0.2.0-rc11-', mbn)


if __name__ == '__main__': unittest.main(verbosity=2)
