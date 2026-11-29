#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build the installer package and the paste-in command for the stock shell.

  mkpkg.py --bin out/arm/ipqi --bin64 out/aarch64/ipqi --version v0.2.1-si1 \
           --entry uboot/cmcc-mr3000d-ci.mbn=path/to/u-boot.mbn \
           --url https://... [--url ...] --out out/pkg

Writes <out>/ipqi-<version>.bin, <out>/stub.sh, <out>/command.txt.
Layout of the appended data: see src/payload.h. With --bin64 the aarch64
program is entry bin/aarch64, 4 KiB aligned, so the stub can cut it out with
dd on a 64-bit kernel."""
import argparse, base64, gzip, hashlib, os, struct

HERE = os.path.dirname(os.path.abspath(__file__))
A64_ENTRY = 'bin/aarch64'


def elf_machine(b):
    return struct.unpack_from('<H', b, 18)[0] if b[:4] == b'\x7fELF' and len(b) > 20 else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--bin', required=True)
    ap.add_argument('--bin64', help='static aarch64 build of the same program')
    ap.add_argument('--version', required=True)
    ap.add_argument('--entry', action='append', default=[], help='name=path')
    ap.add_argument('--url', action='append', default=[])
    ap.add_argument('--out', required=True)
    a = ap.parse_args()
    if len(a.version.encode()) > 47:
        raise SystemExit('version too long')

    data = bytearray(open(a.bin, 'rb').read())
    if elf_machine(data) != 0x28:
        raise SystemExit('--bin is not an ARM ELF')
    table = []
    a64 = ('', '', '')
    if a.bin64:
        blob = open(a.bin64, 'rb').read()
        if elf_machine(blob) != 0xb7:
            raise SystemExit('--bin64 is not an aarch64 ELF')
        data += b'\0' * (-len(data) % 4096)
        table.append((A64_ENTRY, len(data), len(blob), hashlib.sha256(blob).digest()))
        a64 = (str(len(data) // 4096), str(len(blob)), hashlib.sha256(blob).hexdigest())
        data += blob
    for e in a.entry:
        name, path = e.split('=', 1)
        if len(name.encode()) > 47:
            raise SystemExit('entry name too long: ' + name)
        blob = open(path, 'rb').read()
        table.append((name, len(data), len(blob), hashlib.sha256(blob).digest()))
        data += blob
    table_off = len(data)
    for name, off, n, sha in table:
        data += name.encode().ljust(48, b'\0') + struct.pack('<II', off, n) + sha
    data += b'IPQIPKG1' + struct.pack('<II', len(table), table_off) + a.version.encode().ljust(48, b'\0')

    os.makedirs(a.out, exist_ok=True)
    pkg = os.path.join(a.out, 'ipqi-%s.bin' % a.version)
    open(pkg, 'wb').write(data)
    sha = hashlib.sha256(data).hexdigest()

    stub = open(os.path.join(HERE, 'stub', 'stub.sh.in')).read()
    html = open(os.path.join(HERE, 'stub', 'upload.html')).read().strip()
    for k, v in (('@UPLOAD_HTML@', html), ('@VERSION@', a.version), ('@SHA256@', sha),
                 ('@SIZE@', str(len(data))), ('@URLS@', ' '.join(a.url)),
                 ('@A64_BLK@', a64[0]), ('@A64_SIZE@', a64[1]), ('@A64_SHA@', a64[2])):
        stub = stub.replace(k, v)
    if "'" in ' '.join(a.url):
        raise SystemExit('quote in url')
    open(os.path.join(a.out, 'stub.sh'), 'w').write(stub)
    b64 = base64.b64encode(gzip.compress(stub.encode(), 9, mtime=0)).decode()
    # Busybox ash line editing keeps at most 1023 bytes per line (MA3063 stock
    # shell cut a 3.6 KB single line and sat at the "> " prompt), so the base64
    # is split over short lines inside the quotes; busybox base64 -d skips the
    # newlines. Still one paste.
    cmd = "echo '%s' | base64 -d | gunzip | sh\n" % '\n'.join(
        b64[i:i + 76] for i in range(0, len(b64), 76))
    open(os.path.join(a.out, 'command.txt'), 'w').write(cmd)
    # OpenWrt-style firmware has no busybox base64 (off by default) but has
    # wget (uclient-fetch) and sha256sum: fetch stub.sh itself, published
    # next to the package, check it and run it. One line per mirror.
    ssha = hashlib.sha256(stub.encode()).hexdigest()
    lines = ["cd /tmp && rm -f ipqi-stub.sh && wget -O ipqi-stub.sh %s/stub.sh && "
             "echo '%s  ipqi-stub.sh' | sha256sum -c && sh ipqi-stub.sh\n" % (u.rsplit('/', 1)[0], ssha)
             for u in a.url]
    open(os.path.join(a.out, 'command-openwrt.txt'), 'w').write(''.join(lines))
    print('package %s  %d bytes  sha256 %s' % (pkg, len(data), sha))
    print('command %d bytes' % len(cmd))


if __name__ == '__main__':
    main()
