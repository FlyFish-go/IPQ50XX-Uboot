#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Pure synthetic IPQI_SIM host regression tests (public CI safe, no dumps).

Builds a minimal synthetic NAND (MIBIB, CDT, BOOTCONFIG, APPSBL pair, ART),
synthetic sysfs/proc/etc files, and a synthetic IPQI_PKG payload archive, then
exercises `ipqi check` and `ipqi serve` over loopback HTTP.
"""
import argparse
import hashlib
import http.client
import json
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zipfile
from pathlib import Path

ERASE = 0x20000
PAGE = 0x800
BOOT_END = 0x900000

BOOT_AREA = [
    ("0:SBL1",        0x0000000, 0x0080000),
    ("0:MIBIB",       0x0080000, 0x0080000),
    ("0:BOOTCONFIG",  0x0100000, 0x0040000),
    ("0:BOOTCONFIG1", 0x0140000, 0x0040000),
    ("0:QSEE",        0x0180000, 0x0100000),
    ("0:QSEE_1",      0x0280000, 0x0100000),
    ("0:DEVCFG",      0x0380000, 0x0040000),
    ("0:DEVCFG_1",    0x03c0000, 0x0040000),
    ("0:CDT",         0x0400000, 0x0040000),
    ("0:CDT_1",       0x0440000, 0x0040000),
    ("0:APPSBLENV",   0x0480000, 0x0080000),
    ("0:APPSBL",      0x0500000, 0x0140000),
    ("0:APPSBL_1",    0x0640000, 0x0140000),
    ("0:ART",         0x0780000, 0x0100000),
    ("0:TRAINING",    0x0880000, 0x0080000),
]

VS010_LAYOUT = BOOT_AREA + [
    ("rootfs",        0x0900000, 0x2840000),
    ("rootfs_1",      0x3140000, 0x2840000),
    ("plugins",       0x5980000, 0x23c0000),
]

MR3000D_LAYOUT = BOOT_AREA + [
    ("rootfs",        0x0900000, 0x3a00000),
    ("rootfs_1",      0x4300000, 0x3a00000),
]

MA3063_LAYOUT = BOOT_AREA + [
    ("rootfs",        0x0900000, 0x3200000),
    ("rootfs_1",      0x3b00000, 0x3200000),
    ("ttyMTD",        0x6d00000, 0x0120000),
    ("productinfo",   0x6e20000, 0x0080000),
    ("data",          0x6ea0000, 0x1040000),
]

BIGMIBIB_LAYOUT = BOOT_AREA + [
    ("rootfs",        0x0900000, 0x7000000),
]

ALL_PROFILES = [
    "cmcc-mr3000d-ci",
    "ruijie-rg-ma3063",
    "ruijie-rg-ma3063-v3",
    "cmcc-rax3000q",
    "hw3000b1",
    "xiaomi-cr8806",
    "tcl-t30-pro",
    "lyw-30m",
    "cucc-vs010",
]

VS010_MAX_DEVICE_INFO = (
    "DEVICE_MANUFACTURER='China unicom'\n"
    "DEVICE_PRODUCT='VS010 MAX'\n"
    "DEVICE_REVISION='v0'\n"
)


def make_mibib_page(layout):
    buf = bytearray(b"\xff" * PAGE)
    struct.pack_into("<IIII", buf, 0, 0x55EE73AA, 0xE35EBDDB, 3, len(layout))
    for i, (name, off, size) in enumerate(layout):
        raw = name.encode("ascii")
        assert len(raw) <= 16
        struct.pack_into(
            "<16sIII",
            buf,
            16 + 28 * i,
            raw.ljust(16, b"\x00"),
            off // ERASE,
            size // ERASE,
            0,
        )
    return bytes(buf)


def make_cdt_page(machid):
    buf = bytearray(b"\xff" * PAGE)
    buf[0:4] = b"CDT\x00"
    off = 0x18
    struct.pack_into("<HH", buf, 0x0e, off, 5)
    buf[off] = 2
    struct.pack_into(">I", buf, off + 1, machid)
    return bytes(buf)


def make_bootconfig(appsbl_sel, rootfs_sel=0, age=1):
    # BB_BC_RECORD_BYTES = 12 + 20 * 16 + 4 = 336
    buf = bytearray(336)
    struct.pack_into("<III", buf, 0, 0xA3A2A1A0, age, 2)
    struct.pack_into("<16sI", buf, 12, b"rootfs".ljust(16, b"\x00"), rootfs_sel)
    struct.pack_into("<16sI", buf, 32, b"0:APPSBL".ljust(16, b"\x00"), appsbl_sel)
    struct.pack_into("<I", buf, 332, 0xB3B2B1B0)
    return bytes(buf)


def build_pkg(path: Path, entries: dict, version="sim-test", corrupt_entry=None):
    data = bytearray()
    table = []
    for name, blob in entries.items():
        off = len(data)
        sha = bytearray(hashlib.sha256(blob).digest())
        if corrupt_entry == name:
            sha[0] ^= 0xff
        data += blob
        table.append((name, off, len(blob), bytes(sha)))
    table_off = len(data)
    for name, off, length, sha in table:
        data += name.encode("ascii").ljust(48, b"\x00")
        data += struct.pack("<II", off, length)
        data += sha
    data += b"IPQIPKG1"
    data += struct.pack("<II", len(table), table_off)
    data += version.encode("ascii").ljust(48, b"\x00")
    path.write_bytes(data)
    return path


def default_payloads():
    return {
        f"uboot/{pid}.mbn": (f"SYNTH-UBOOT-{pid}-".encode("ascii") * 4096)
        for pid in ALL_PROFILES
    }


def make_sim(
    sim_dir: Path,
    *,
    layout=VS010_LAYOUT,
    mibib_layout=None,
    machid=0x08040002,
    cdt1_machid=None,
    sel0=0,
    sel1=0,
    dt_model="Qualcomm Technologies, Inc. IPQ5018/AP-MP03.3",
    compat=None,
    authenticate="0\n",
    files=None,
    ro_parts=(),
    bad_offsets=(),
):
    sim_dir.mkdir(parents=True, exist_ok=True)
    nand = bytearray(b"\xff" * BOOT_END)
    # MIBIB at 0x80000 + PAGE
    mibib = make_mibib_page(layout if mibib_layout is None else mibib_layout)
    nand[0x80000 + PAGE : 0x80000 + 2 * PAGE] = mibib
    # BOOTCONFIG / BOOTCONFIG1
    if sel0 is not None:
        bc0 = make_bootconfig(sel0)
        nand[0x100000 : 0x100000 + len(bc0)] = bc0
    if sel1 is not None:
        bc1 = make_bootconfig(sel1)
        nand[0x140000 : 0x140000 + len(bc1)] = bc1
    # CDT / CDT_1
    if machid is not None:
        c0 = make_cdt_page(machid)
        nand[0x400000 : 0x400000 + len(c0)] = c0
    if cdt1_machid is not None:
        c1 = make_cdt_page(cdt1_machid)
        nand[0x440000 : 0x440000 + len(c1)] = c1
    # Distinct synthetic old APPSBL / APPSBL_1 / ART bytes
    old0 = b"OLD-APPSBL-0" * 1024
    old1 = b"OLD-APPSBL-1" * 1024
    art = b"SYNTH-ART-DATA!!" * 512
    nand[0x500000 : 0x500000 + len(old0)] = old0
    nand[0x640000 : 0x640000 + len(old1)] = old1
    nand[0x780000 : 0x780000 + len(art)] = art

    nand_path = sim_dir / "nand.bin"
    with nand_path.open("wb") as f:
        f.write(nand)
        end = max(off + sz for _, off, sz in layout)
        if end > len(nand):
            f.truncate(end)

    ro_set = set(ro_parts)
    lines = []
    for name, off, sz in layout:
        ro = 1 if name in ro_set else 0
        lines.append(f"{name} 0x{off:x} 0x{sz:x} 0x{ERASE:x} 0x{PAGE:x} {ro}\n")
    (sim_dir / "parts.txt").write_text("".join(lines), encoding="utf-8")

    if bad_offsets:
        (sim_dir / "bad.txt").write_text(
            "".join(f"0x{o:x}\n" for o in bad_offsets), encoding="utf-8"
        )

    def write_fs(rel, content):
        p = sim_dir / "fs" / rel.lstrip("/")
        p.parent.mkdir(parents=True, exist_ok=True)
        if isinstance(content, bytes):
            p.write_bytes(content)
        else:
            p.write_text(content, encoding="utf-8")

    if dt_model is not None:
        write_fs("/proc/device-tree/model", dt_model)
    if compat is not None:
        write_fs("/proc/device-tree/compatible", b"\x00".join(c.encode() for c in compat) + b"\x00")
    if authenticate is not None:
        write_fs("/sys/devices/system/qfprom/qfprom0/authenticate", authenticate)
    if files:
        for rel, content in files.items():
            write_fs(rel, content)
    return sim_dir


def run_check(bin_path: Path, pkg_path: Path, sim_dir: Path):
    env = os.environ.copy()
    env["IPQI_SIM"] = str(sim_dir)
    env["IPQI_PKG"] = str(pkg_path)
    r = subprocess.run([str(bin_path), "check"], env=env, capture_output=True, text=True, check=False)
    data = json.loads(r.stdout)
    assert (r.returncode == 0) == data["ready"], (r.returncode, data)
    return data


def check_by_label(state, label):
    for c in state["checks"]:
        if c["label"] == label:
            return c
    raise AssertionError(f"missing check label {label!r}")


def pick_free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class SimServer:
    def __init__(self, bin_path: Path, pkg_path: Path, sim_dir: Path, work_dir: Path):
        self.bin_path = bin_path
        self.pkg_path = pkg_path
        self.sim_dir = sim_dir
        self.work_dir = work_dir
        self.port = pick_free_port()
        self.proc = None

    def __enter__(self):
        env = os.environ.copy()
        env["IPQI_SIM"] = str(self.sim_dir)
        env["IPQI_PKG"] = str(self.pkg_path)
        self.proc = subprocess.Popen(
            [str(self.bin_path), "serve", "-p", str(self.port), "-d", str(self.work_dir)],
            env=env,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
            text=True,
        )
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            if self.proc.poll() is not None:
                err = self.proc.stderr.read()
                raise RuntimeError(f"ipqi serve exited early ({self.proc.returncode}): {err}")
            try:
                self.get_json("/api/state")
                return self
            except OSError:
                time.sleep(0.05)
        raise RuntimeError("ipqi serve did not become ready in time")

    def __exit__(self, exc_type, exc, tb):
        if self.proc and self.proc.poll() is None:
            try:
                self.post_json("/api/quit")
                self.proc.wait(timeout=3)
            except Exception:
                self.proc.kill()
                self.proc.wait(timeout=3)

    def raw_request(self, method, path, headers=None):
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        try:
            conn.request(method, path, headers=headers or {})
            resp = conn.getresponse()
            body = resp.read()
            return resp.status, body
        finally:
            conn.close()

    def get_json(self, path):
        status, body = self.raw_request("GET", path)
        assert status == 200, (status, body)
        return json.loads(body.decode("utf-8"))

    def post_json(self, path):
        status, body = self.raw_request("POST", path, headers={"X-IPQI": "1"})
        assert status == 200, (status, body)
        return json.loads(body.decode("utf-8"))

    def backup_and_download(self):
        st = self.post_json("/api/backup")
        assert st["result"]["code"] == "ok", st["result"]
        assert st["backup"]["ready"] is True
        status, zbytes = self.raw_request("GET", "/backup.zip")
        assert status == 200 and len(zbytes) == st["backup"]["bytes"]
        assert hashlib.sha256(zbytes).hexdigest() == st["backup"]["sha256"]
        st2 = self.get_json("/api/state")
        assert st2["backup"]["downloaded"] is True
        return zbytes


def write_log_parts(sim_dir: Path):
    p = sim_dir / "write.log"
    if not p.exists():
        return []
    seq = []
    for line in p.read_text(encoding="utf-8").splitlines():
        tok = line.split()
        if not tok:
            continue
        tag = tok[0] + ("!" if len(tok) >= 3 and tok[2] == "fail" else "")
        if not seq or seq[-1] != tag:
            seq.append(tag)
    return seq


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True, help="host-built ipqi binary")
    args = ap.parse_args()
    bin_path = Path(args.bin).resolve()
    assert bin_path.is_file(), f"missing binary: {bin_path}"

    passed = 0

    def ok(msg):
        nonlocal passed
        passed += 1
        print(f"PASS {msg}")

    with tempfile.TemporaryDirectory(prefix="ipqi-sim-ci-") as td:
        root = Path(td)
        payloads = default_payloads()
        pkg = build_pkg(root / "pkg.bin", payloads)

        # ---- 1. VS010 MAX global deny (machid 0x08040002: same as lyw-30m & hw3000b1)
        sim1 = make_sim(
            root / "s1-vs010max-mp033",
            layout=VS010_LAYOUT,
            machid=0x08040002,
            files={"/etc/device_info": VS010_MAX_DEVICE_INFO},
        )
        st = run_check(bin_path, pkg, sim1)
        assert not st["ready"] and st["model"] is None
        c0 = check_by_label(st, "机型")
        assert not c0["ok"] and "VS010 MAX" in c0["detail"], c0
        ok("1a: VS010 MAX (0x08040002) refused on auto check")

        # Even if DT compatible claims hw3000b1 or lyw-30m, global deny wins.
        for bad_compat in (["hangxin,hw3000b1", "qcom,ipq5018"], ["lingyan,lyw-30m", "qcom,ipq5018"]):
            sim_c = make_sim(
                root / f"s1-compat-{bad_compat[0].replace(',', '_')}",
                layout=MR3000D_LAYOUT,
                machid=0x08040002,
                compat=bad_compat,
                files={"/etc/device_info": VS010_MAX_DEVICE_INFO},
            )
            st_c = run_check(bin_path, pkg, sim_c)
            assert not st_c["ready"] and "VS010 MAX" in check_by_label(st_c, "机型")["detail"]
        ok("1b: VS010 MAX refused even with hw3000b1/lyw-30m compatible and MR3000D/HW3000B1 layout")

        # Manual selection of EVERY profile (including hw3000b1 with matching machid 0x08040002)
        # must be globally refused and leave zero writes.
        with SimServer(bin_path, pkg, sim1, root / "w1") as srv:
            st0 = srv.get_json("/api/state")
            model_ids = [m["id"] for m in st0["models"]]
            assert "hw3000b1" in model_ids and "lyw-30m" in model_ids and "cucc-vs010" in model_ids
            for pid in model_ids:
                r = srv.post_json(f"/api/force/{pid}?confirm={pid}")
                assert r["result"]["code"] == "refused", (pid, r["result"])
                assert "VS010 MAX" in r["result"]["message"], (pid, r["result"])
                assert r["forced"] is False and r["ready"] is False and r["model"] is None
            assert srv.post_json("/api/backup")["result"]["code"] == "not_ready"
            assert srv.post_json("/api/install")["result"]["code"] == "not_ready"
        assert not (sim1 / "write.log").exists()
        ok(f"1c: VS010 MAX (0x08040002) refuses manual pick for all {len(model_ids)} profiles incl. hw3000b1")

        # ---- 2. VS010 MAX global deny (machid 0x08040000: same as cucc-vs010/tcl-t30-pro/rax/cr8806/ma3063)
        sim2 = make_sim(
            root / "s2-vs010max-mp021",
            layout=VS010_LAYOUT,
            machid=0x08040000,
            dt_model="Qualcomm Technologies, Inc. IPQ5018/AP-MP02.1",
            files={"/etc/device_info": VS010_MAX_DEVICE_INFO},
        )
        with SimServer(bin_path, pkg, sim2, root / "w2") as srv:
            for pid in ALL_PROFILES:
                r = srv.post_json(f"/api/force/{pid}?confirm={pid}")
                assert r["result"]["code"] == "refused", (pid, r["result"])
                assert "VS010 MAX" in r["result"]["message"], (pid, r["result"])
                assert r["forced"] is False and r["ready"] is False and r["model"] is None
            assert srv.post_json("/api/install")["result"]["code"] == "not_ready"
        assert not (sim2 / "write.log").exists()
        ok("2: VS010 MAX (0x08040000) refuses manual pick for all profiles incl. tcl-t30-pro/cucc-vs010")

        # ---- 3. Positive controls: regular VS010, LYW-30M, HW3000B1, and valid manual pick
        sim_vs = make_sim(
            root / "s3-vs010-ok",
            layout=VS010_LAYOUT,
            machid=0x08040000,
            dt_model="Qualcomm Technologies, Inc. IPQ5018/AP-MP02.1",
            files={"/etc/device_info": "DEVICE_PRODUCT='VS010'\n"},
        )
        st = run_check(bin_path, pkg, sim_vs)
        assert st["ready"] and st["model"]["id"] == "cucc-vs010", st
        ok("3a: supported VS010 (non-MAX) still auto-recognised")

        sim_hw = make_sim(
            root / "s3-hw3000b1-ok",
            layout=MR3000D_LAYOUT,
            machid=0x08040002,
            dt_model="Qualcomm Technologies, Inc. IPQ5018/AP-MP03.3",
        )
        st = run_check(bin_path, pkg, sim_hw)
        assert st["ready"] and st["model"]["id"] == "hw3000b1", st
        ok("3b: supported hw3000b1 without deny marker auto-recognised")

        sim_force = make_sim(
            root / "s3-force-hw3000b1",
            layout=BIGMIBIB_LAYOUT,
            machid=0x08040002,
            authenticate=None,
        )
        st = run_check(bin_path, pkg, sim_force)
        assert not st["ready"] and "不认识" in check_by_label(st, "机型")["detail"]
        with SimServer(bin_path, pkg, sim_force, root / "w3") as srv:
            # Missing X-IPQI header rejected
            status, _ = srv.raw_request("POST", "/api/recheck")
            assert status == 403
            # Wrong machid refused
            r = srv.post_json("/api/force/cucc-vs010?confirm=cucc-vs010")
            assert r["result"]["code"] == "refused" and "CDT 板号" in r["result"]["message"]
            # Right model passes
            r = srv.post_json("/api/force/hw3000b1?confirm=hw3000b1")
            assert r["result"]["code"] == "ok" and r["forced"] is True and r["ready"] is True
            # Install blocked before backup download
            r = srv.post_json("/api/install")
            assert r["result"]["code"] == "no_backup"
            assert not (sim_force / "write.log").exists()
            # Backup, download, install
            zbytes = srv.backup_and_download()
            with zipfile.ZipFile(root / "w3" / "backup.zip") as zf:
                names = set(zf.namelist())
                assert any(n.endswith("_0_ART.bin") for n in names), names
            r = srv.post_json("/api/install")
            assert r["result"]["code"] == "ok" and r["installed"] is True
        assert write_log_parts(sim_force) == ["0:APPSBL_1", "0:APPSBL"]
        nand_after = (sim_force / "nand.bin").read_bytes()
        want = payloads["uboot/hw3000b1.mbn"].ljust(0x140000, b"\xff")
        assert nand_after[0x500000 : 0x640000] == want
        assert nand_after[0x640000 : 0x780000] == want
        ok("3c: legitimate bigmibib manual pick (hw3000b1) backups and flashes spare-first")

        # ---- 4. Pre-write checks: secure boot, writable, bad blocks, bootconfig, CDT, MIBIB, payload
        # 4a. Secure boot: 1, 01, empty, missing on non-any_firmware
        for val, tag in [("1\n", "authenticate=1"), ("01\n", "authenticate=01"), ("", "authenticate=empty")]:
            s = make_sim(root / f"s4-sec-{tag}", layout=VS010_LAYOUT, machid=0x08040000, authenticate=val)
            st = run_check(bin_path, pkg, s)
            c = check_by_label(st, "安全启动")
            assert not st["ready"] and not c["ok"] and "已开启" in c["detail"], (tag, c)
        s_ma = make_sim(
            root / "s4-sec-ma3063-missing",
            layout=MA3063_LAYOUT,
            machid=0x08040000,
            dt_model="Qualcomm Technologies, Inc. IPQ5018/AP-MP02.1",
            authenticate=None,
            files={"/etc/rj_issus": "RG-MA3063-test\n"},
        )
        st = run_check(bin_path, pkg, s_ma)
        assert not st["ready"] and "读不到" in check_by_label(st, "安全启动")["detail"]
        ok("4a: secure boot refusals (1, 01, empty, missing on strict profile)")

        # 4b. Read-only APPSBL, bad block in APPSBL, mismatched/corrupt BOOTCONFIG
        s_ro = make_sim(root / "s4-ro", layout=VS010_LAYOUT, machid=0x08040000, ro_parts=("0:APPSBL_1",))
        st = run_check(bin_path, pkg, s_ro)
        assert not st["ready"] and "只读" in check_by_label(st, "U-Boot 分区可写")["detail"]

        s_bad = make_sim(root / "s4-bad", layout=VS010_LAYOUT, machid=0x08040000, bad_offsets=(0x640000 + ERASE,))
        st = run_check(bin_path, pkg, s_bad)
        assert not st["ready"] and "坏块" in check_by_label(st, "U-Boot 分区没有坏块")["detail"]

        s_bc = make_sim(root / "s4-bc-diff", layout=VS010_LAYOUT, machid=0x08040000, sel0=0, sel1=1)
        st = run_check(bin_path, pkg, s_bc)
        assert not st["ready"] and "说法不一" in check_by_label(st, "启动选择记录")["detail"]

        s_bc_bad = make_sim(root / "s4-bc-bad", layout=VS010_LAYOUT, machid=0x08040000, sel0=None, sel1=0)
        st = run_check(bin_path, pkg, s_bc_bad)
        assert not st["ready"] and "无法解析" in check_by_label(st, "启动选择记录")["detail"]
        ok("4b: read-only, bad block, mismatched/corrupt BOOTCONFIG refused")

        # 4c. CDT mismatch, missing CDT, altered MIBIB boot area, corrupt MIBIB count overflow
        s_cdt_diff = make_sim(
            root / "s4-cdt-diff", layout=VS010_LAYOUT, machid=0x08040000, cdt1_machid=0x08040002
        )
        st = run_check(bin_path, pkg, s_cdt_diff)
        assert not st["ready"] and "两份 CDT" in check_by_label(st, "机型")["detail"]

        s_cdt_none = make_sim(root / "s4-cdt-none", layout=BIGMIBIB_LAYOUT, machid=None)
        with SimServer(bin_path, pkg, s_cdt_none, root / "w4c-none") as srv:
            r = srv.post_json("/api/force/hw3000b1?confirm=hw3000b1")
            assert r["result"]["code"] == "refused" and "读不到 CDT" in r["result"]["message"]

        bad_boot = list(BIGMIBIB_LAYOUT)
        bad_boot[14] = ("0:TRAINING", 0x0880000, 0x00a0000)
        s_bootflip = make_sim(
            root / "s4-bootflip", layout=BIGMIBIB_LAYOUT, mibib_layout=bad_boot, machid=0x08040002
        )
        with SimServer(bin_path, pkg, s_bootflip, root / "w4c-boot") as srv:
            r = srv.post_json("/api/force/hw3000b1?confirm=hw3000b1")
            assert r["result"]["code"] == "refused" and "启动区" in r["result"]["message"]

        # Corrupt MIBIB entry count (0x10000000 would overflow 16 + 28 * count in 32-bit math)
        s_ovf = make_sim(root / "s4-mibib-ovf", layout=BIGMIBIB_LAYOUT, machid=0x08040002)
        with (s_ovf / "nand.bin").open("r+b") as f:
            f.seek(0x80000 + PAGE + 12)
            f.write(struct.pack("<I", 0x10000000))
        with SimServer(bin_path, pkg, s_ovf, root / "w4c-ovf") as srv:
            r = srv.post_json("/api/force/hw3000b1?confirm=hw3000b1")
            assert r["result"]["code"] == "refused" and "启动区" in r["result"]["message"]
        ok("4c: CDT mismatch/missing, boot-area mismatch, and MIBIB count overflow refused")

        # 4d. Payload checks: empty, oversized, bad SHA-256
        s_ok = make_sim(root / "s4-pay", layout=VS010_LAYOUT, machid=0x08040000)
        pkg_empty = build_pkg(root / "pkg-empty.bin", {"uboot/cucc-vs010.mbn": b""})
        st = run_check(bin_path, pkg_empty, s_ok)
        assert not st["ready"] and not check_by_label(st, "安装包里的 U-Boot")["ok"]

        pkg_big = build_pkg(root / "pkg-big.bin", {"uboot/cucc-vs010.mbn": b"A" * (0x140000 + 1)})
        st = run_check(bin_path, pkg_big, s_ok)
        assert not st["ready"] and "比分区还大" in check_by_label(st, "安装包里的 U-Boot")["detail"]

        pkg_sha = build_pkg(
            root / "pkg-sha.bin",
            {"uboot/cucc-vs010.mbn": b"VALID" * 512},
            corrupt_entry="uboot/cucc-vs010.mbn",
        )
        st = run_check(bin_path, pkg_sha, s_ok)
        assert not st["ready"] and "校验不对" in check_by_label(st, "安装包里的 U-Boot")["detail"]
        ok("4d: empty, oversized, and bad-SHA256 payloads refused")

        # ---- 5. Write order (selector 1) and failure/retry safety
        s_sel1 = make_sim(root / "s5-sel1", layout=VS010_LAYOUT, machid=0x08040000, sel0=1, sel1=1)
        with SimServer(bin_path, pkg, s_sel1, root / "w5-sel1") as srv:
            srv.backup_and_download()
            # Fail spare (0:APPSBL when sel=1): active (0:APPSBL_1) must never be touched
            (s_sel1 / "fail.txt").write_text("0:APPSBL\n", encoding="utf-8")
            r = srv.post_json("/api/install")
            assert r["result"]["code"] == "write_first", r["result"]
            assert write_log_parts(s_sel1) == ["0:APPSBL!"]
            # Now fail active (0:APPSBL_1): spare succeeds, active fails
            (s_sel1 / "write.log").unlink()
            (s_sel1 / "fail.txt").write_text("0:APPSBL_1\n", encoding="utf-8")
            r = srv.post_json("/api/install")
            assert r["result"]["code"] == "write_second", r["result"]
            assert write_log_parts(s_sel1) == ["0:APPSBL", "0:APPSBL_1!"]
            # Retry with fault cleared: spare skipped, only active written
            (s_sel1 / "write.log").unlink()
            (s_sel1 / "fail.txt").unlink()
            r = srv.post_json("/api/install")
            assert r["result"]["code"] == "ok" and r["installed"] is True
            assert write_log_parts(s_sel1) == ["0:APPSBL_1"]
        ok("5: selector-1 write order, spare-fail protection, and active-fail retry")

        # ---- 6. Belt-and-suspenders: deny marker appearing before do_install() still blocks write
        s_late = make_sim(root / "s6-late-deny", layout=VS010_LAYOUT, machid=0x08040002)
        with SimServer(bin_path, pkg, s_late, root / "w6") as srv:
            srv.backup_and_download()
            p_info = s_late / "fs" / "etc" / "device_info"
            p_info.parent.mkdir(parents=True, exist_ok=True)
            p_info.write_text(VS010_MAX_DEVICE_INFO, encoding="utf-8")
            r = srv.post_json("/api/install")
            assert r["result"]["code"] == "not_ready" and r["ready"] is False
        assert not (s_late / "write.log").exists()
        ok("6: do_install re-checks global deny marker and writes nothing")

    print(f"test_ipqi_sim: ALL {passed} PASS")


if __name__ == "__main__":
    main()
