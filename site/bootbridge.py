"""Small guide-site hook; all tool-specific generation lives in bootbridge2."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

SITE = Path(__file__).resolve().parent
WEB = SITE.parent / 'tools' / 'bootbridge2' / 'web'


def release_dir():
    return Path(os.environ.get('BB_PUBLIC_RELEASE', WEB / 'release' / 'BB2-R12'))


def release_meta():
    meta = json.loads((release_dir() / 'release.json').read_text(encoding='utf-8'))
    if meta['rule_set'] in ('BB2-R5', 'BB2-R6', 'BB2-R7', 'BB2-R8'):
        meta.setdefault('nx54_uboot', meta['nx30_uboot'])
    return meta


def build_bootbridge(out, layout, fix_links, lang='zh'):
    # Use the same frame as every guide page. The web builder inserts its own
    # body/assets before calculating SHA256SUMS (also for the standalone ZIP).
    page = 'bootbridge/index.html'
    shell = layout(page, 'BootBridge', '__BOOTBRIDGE_BODY__',
                   'Build a BootBridge package from the official H3C firmware locally in the browser; nothing is uploaded.'
                   if lang == 'en' else '在浏览器本地用 H3C 官方固件生成 BootBridge 桥接包，不上传文件。')
    shell = shell.replace('</head>', '__BOOTBRIDGE_HEAD__\n</head>')
    with tempfile.TemporaryDirectory(prefix='bootbridge-frame-') as tmp:
        frame = Path(tmp) / 'frame.html'
        frame.write_text(fix_links(page, shell), encoding='utf-8')
        subprocess.run([sys.executable, str(WEB / 'build_site.py'),
                        '--release-dir', str(release_dir()),
                        '--config', str(SITE / 'data' / 'bootbridge.json'),
                        '--repo-url', 'https://github.com/FlyFish-go/IPQ50XX-Uboot',
                        '--guide-frame', str(frame),
                        '--out', str(out)] + (['--nx54', os.environ['BB_NX54_MODE']] if os.environ.get('BB_NX54_MODE') else []), check=True)
