#!/bin/bash
# End-to-end test of the system installer under qemu-user, against a stock
# firmware rootfs and a simulated NAND built from a real unit's dump.
# Nothing touches a device. Private inputs come from the environment:
#   ROOTFS        extracted stock rootfs (squashfs-root) of the model
#   ROOTFS_WGET   optional: a stock rootfs without curl (busybox wget only),
#                 to test the wget download path and an older busybox/uhttpd
#   DUMP          directory of partition dumps named mtd<N>-<name>.a.bin
#   UBOOT         our U-Boot .mbn for the model
#   MODEL         /proc/device-tree/model string of the unit
#   ARM_CC        static ARM musl compiler
#   A64_CC        static aarch64 musl compiler
# Optional, for models other than the MR3000D-CI:
#   ENTRY         package path of the U-Boot (profile .payload)
#   MARKER_FILE   OEM marker file the profile reads, copied from ROOTFS
#   MARKER_TEXT   text the profile looks for in it
#   LAYOUT        file of "name offset size" lines = the unit's MTD table, in
#                 its current naming (failsafe pairs may be swapped); dumps
#                 are matched by name, everything else stays 0xff
#   BAD_MODELS    newline-separated device tree models that must be refused
#   EXTRA_ENTRY   one more "path=file" for the package (another model's
#                 U-Boot), to prove the unit gets its own one
#   TP_COMPAT     for an any-firmware profile: its compatible string; adds
#                 section 6, the unit running third-party firmware
#   TP_MODEL      the model string such firmware reports (default "CMCC RAX3000Q")
#   TP_COMPAT_ALT optional: another compatible the profile accepts, with
#                 TP_MODEL_ALT the model such firmware reports (6h)
#   SECOND_COMPAT optional: compatible of another of our boards with the SAME
#                 board ID as this one (8c: both claiming the unit = refused)
#   DENY_INFO     optional: /etc/device_info of the sibling the profile's deny
#                 marker excludes (8f)
#   MARKER_FILE   may be set empty for a board with no stock marker (then
#                 TP_COMPAT is required)
#   ROOTFS64      optional: a 64-bit OpenWrt rootfs (aarch64 busybox, uhttpd,
#                 uclient-fetch); adds section 7, the stub on an arm64 kernel
# The stub, uhttpd and the upload CGI run chrooted into a copy of the stock
# rootfs (user + mount namespace, no root needed), so /bin/sh is the OEM
# busybox. Needs binfmt_misc qemu-arm with flags F (works inside a chroot),
# unprivileged user namespaces, and python3, curl, unzip on the host.
set -euo pipefail
echo "qemu-sim: start"
: "${ROOTFS:?}" "${DUMP:?}" "${UBOOT:?}" "${MODEL:?}" "${ARM_CC:?}" "${A64_CC:?}"
ENTRY=${ENTRY:-uboot/cmcc-mr3000d-ci.mbn}
MARKER_FILE=${MARKER_FILE-/etc/openwrt_release}
MARKER_TEXT=${MARKER_TEXT-CMIOT-SR}
TP_MODEL=${TP_MODEL:-CMCC RAX3000Q}
if [ -n "$MARKER_FILE" ]; then
	grep -qF -- "$MARKER_TEXT" "$ROOTFS$MARKER_FILE" || { echo "FAIL $ROOTFS$MARKER_FILE has no $MARKER_TEXT"; exit 1; }
else
	[ -n "${TP_COMPAT:-}" ] || { echo "FAIL no marker needs TP_COMPAT"; exit 1; }
fi
HERE=$(cd "$(dirname "$0")/.." && pwd)
W=$(realpath "${WORK:-$(mktemp -d)}")
PORT=${PORT:-18088}
PORT2=$((PORT + 1))
PASS=0
ok() { echo "PASS $*"; PASS=$((PASS + 1)); }
die() { echo "FAIL $*"; exit 1; }
killpids() { for f in "$@"; do [ -f "$f" ] && kill "$(cat "$f")" 2>/dev/null || true; rm -f "$f"; done; }
cleanup() { killpids "$W"/run/*.pid "$W"/*.pid; }
trap cleanup EXIT

grep -q '^flags:.*F' /proc/sys/fs/binfmt_misc/qemu-arm || die "binfmt qemu-arm needs flag F for chroot"
for p in $PORT $PORT2; do ss -ltn | grep -q "127.0.0.1:$p \|\*:$p \|0.0.0.0:$p " && die "port $p already in use (stale run?)"; done
make -C "$HERE" -s ARM_CC="$ARM_CC" A64_CC="$A64_CC"
python3 "$HERE/mkpkg.py" --bin "$HERE/out/arm/ipqi" --bin64 "$HERE/out/aarch64/ipqi" --version test \
	--entry "$ENTRY=$UBOOT" ${EXTRA_ENTRY:+--entry "$EXTRA_ENTRY"} \
	--url "http://127.0.0.1:9/dead.bin" --url "http://127.0.0.1:$PORT2/ipqi.bin" --out "$W/pkg"
PKG=$W/pkg/ipqi-test.bin
chmod +x "$PKG"
cp "$PKG" "$W/bad.bin"; printf 'x' | dd of="$W/bad.bin" bs=1 seek=100 conv=notrunc 2>/dev/null

# ---- chroot into a copy of a stock rootfs; $W has the same path inside.
mkroot() { # src dst
	rm -rf "$2"; cp -a "$1" "$2"
	rm -f "$2/tmp" "$2/dev" "$2/proc" 2>/dev/null || true
	mkdir -p "$2$W" "$2/dev" "$2/proc" "$2/tmp"
}
inroot() { # root cmd...
	unshare -rm --propagation private sh -c '
		r=$1; w=$2; shift 2
		mount --bind "$w" "$r$w" && mount --rbind /dev "$r/dev" && mount --rbind /proc "$r/proc" &&
		exec chroot "$r" /bin/busybox env PATH=/usr/sbin:/usr/bin:/sbin:/bin "$@"' sh "$1" "$W" "${@:2}"
}
is_arm() { [ "$(od -An -tx1 -j18 -N2 "$1" | tr -d ' ')" = 2800 ]; }
is_a64() { [ "$(od -An -tx1 -j18 -N2 "$1" | tr -d ' ')" = b700 ]; }
R1=$W/root1
mkroot "$ROOTFS" "$R1"

# Simulated unit: partitions back to back, as in the recon table.
mksim() {
	local s=$1 off=0
	rm -rf "$s"; mkdir -p "$s/fs/proc/device-tree" "$s/fs/etc" "$s/fs/sys/devices/system/qfprom/qfprom0"
	: > "$s/parts.txt"
	if [ -n "${LAYOUT:-}" ]; then
		while read -r n o z; do
			[ -n "$n" ] && echo "$n $o $z 0x20000 0x800 0" >> "$s/parts.txt"
		done < "$LAYOUT"
	else
		for f in $(ls "$DUMP"/mtd*-0_*.a.bin | sort -V); do
			n=$(basename "$f" .a.bin); n=${n#mtd*-}; n=0:${n#0_}; sz=$(stat -c %s "$f")
			echo "$n $(printf 0x%x $off) $(printf 0x%x $sz) 0x20000 0x800 0" >> "$s/parts.txt"
			off=$((off + sz))
		done
		for r in rootfs rootfs_1; do
			echo "$r $(printf 0x%x $off) 0x3a00000 0x20000 0x800 0" >> "$s/parts.txt"; off=$((off + 0x3a00000))
		done
	fi
	python3 - "$s" "$DUMP" <<'PY'
import sys, glob, os
s, d = sys.argv[1:]
parts = [l.split() for l in open(s + '/parts.txt')]
size = max(int(p[1], 16) + int(p[2], 16) for p in parts)
nand = bytearray(b'\xff' * size)
for p in parts:
    g = glob.glob(os.path.join(d, 'mtd*-%s.a.bin' % p[0].replace(':', '_')))
    if g:
        b = open(g[0], 'rb').read(); o = int(p[1], 16)
        assert len(b) == int(p[2], 16), (p[0], len(b))
        nand[o:o + len(b)] = b
open(s + '/nand.bin', 'wb').write(nand)
PY
	printf '%s' "$MODEL" > "$s/fs/proc/device-tree/model"
	if [ -n "$MARKER_FILE" ]; then
		mkdir -p "$(dirname "$s/fs$MARKER_FILE")"
		cp "$ROOTFS$MARKER_FILE" "$s/fs$MARKER_FILE"
	fi
	echo 0 > "$s/fs/sys/devices/system/qfprom/qfprom0/authenticate"
}

SIM=$W/sim
mksim "$SIM"
cp "$SIM/nand.bin" "$W/nand.orig"
grep -q '0:APPSBL ' "$SIM/parts.txt" || die "sim has no APPSBL"

run_stub() { # root [VAR=value...]
	local r=$1; shift
	inroot "$r" IPQI_SIM="$SIM" IPQI_DIR="$W/run" IPQI_PORT=$PORT "$@" /bin/sh "${STUB:-$W/pkg/stub.sh}"
}
wait_page() { for _ in $(seq 30); do curl -fs "http://127.0.0.1:$PORT/" | grep -q 上传安装包 && return 0; sleep 1; done; return 1; }
wait_api() {
	for _ in $(seq 60); do curl -fs "http://127.0.0.1:$PORT/api/state" >"$W/state.json" 2>/dev/null && grep -q '"checks"' "$W/state.json" && return 0; sleep 1; done
	return 1
}
jget() { python3 -c "import json,sys;d=json.load(open('$W/state.json'));print(eval(sys.argv[1]))" "$1"; }
post() { curl -fs -X POST -H 'X-IPQI: 1' "http://127.0.0.1:$PORT/api/$1" >"$W/state.json"; }
stop() { killpids "$W"/run/*.pid; sleep 2; }
upload() { curl -fs --data-binary @"$1" "http://127.0.0.1:$PORT/cgi-bin/up"; }
get_backup() {
	post backup; [ "$(jget 'd["backup"]["ready"]')" = True ] || die "backup not ready: $(jget 'd["result"]')"
	curl -fs "http://127.0.0.1:$PORT/backup.zip" -o "$W/backup.zip"
	curl -fs "http://127.0.0.1:$PORT/api/state" >"$W/state.json"
}
serve_sim() { # installer straight on the sim, without the stub
	rm -rf "$W/run5"
	IPQI_SIM="$SIM" "$PKG" serve -p "$PORT" -d "$W/run5" >"$W/serve.log" 2>&1 &
	echo $! > "$W/serve.pid"
	wait_api || die "installer did not start"
}
serve_stop() { post quit || true; killpids "$W/serve.pid"; sleep 1; }
# NAND == base, except the APPSBL copies: <0:APPSBL> <0:APPSBL_1>, each new|old.
nandis() { # base a b
	python3 - "$SIM" "$UBOOT" "$@" <<'PY'
import sys
s, ub, base, a, b = sys.argv[1:]
nand = open(s + '/nand.bin', 'rb').read(); want = bytearray(open(base, 'rb').read()); u = open(ub, 'rb').read()
for l in open(s + '/parts.txt'):
    n, o, z = l.split()[:3]; o, z = int(o, 16), int(z, 16)
    if {'0:APPSBL': a, '0:APPSBL_1': b}.get(n.upper()) == 'new':
        want[o:o + z] = u + b'\xff' * (z - len(u))
assert nand == bytes(want), 'NAND differs from expected'
PY
}
# write.log == every erase block of each named partition in turn, ascending;
# "<name>!" = one failed erase at block 0.
order() {
	python3 - "$SIM" "$@" <<'PY'
import sys, os
s, *want = sys.argv[1:]
parts = {l.split()[0]: (int(l.split()[2], 16), int(l.split()[3], 16)) for l in open(s + '/parts.txt')}
p = s + '/write.log'
log = [l.split() for l in open(p)] if os.path.exists(p) else []
exp = []
for w in want:
    if w.endswith('!'):
        exp.append([w[:-1], '0x0', 'fail'])
    else:
        z, e = parts[w]; exp += [[w, hex(o)] for o in range(0, z, e)]
assert log == exp, (len(log), len(exp), log[:3], exp[:3])
PY
}
set_selector() { # 1 = only BOOTCONFIG1 says 1, 2 = both say 1
	python3 - "$SIM" "$1" <<'PY'
import sys, struct
s, which = sys.argv[1], sys.argv[2]
parts = {l.split()[0].upper(): int(l.split()[1], 16) for l in open(s + '/parts.txt')}
n = bytearray(open(s + '/nand.bin', 'rb').read())
names = ['0:BOOTCONFIG1'] if which == '1' else ['0:BOOTCONFIG', '0:BOOTCONFIG1']
for name in names:
    o = parts[name]
    for i in range(16):
        e = o + 12 + i * 20
        if n[e:e + 16].rstrip(b'\0') == b'0:APPSBL':
            n[e + 16:e + 20] = struct.pack('<I', 1)
open(s + '/nand.bin', 'wb').write(n)
PY
}

# ---- 1. Command size and stub syntax, in the stock rootfs
is_arm "$R1/bin/busybox" && [ "$(readlink "$R1/bin/sh")" = busybox ] && ok "chroot /bin/sh is the OEM ARM busybox" || die "chroot /bin/sh is the OEM ARM busybox"
[ "$(wc -c < "$W/pkg/command.txt")" -lt 8192 ] && ok "command $(wc -c < "$W/pkg/command.txt") bytes" || die "command too long"
# busybox ash line editing drops everything past 1023 bytes of one line
[ "$(awk '{ if (length($0) > m) m = length($0) } END { print m }' "$W/pkg/command.txt")" -le 200 ] &&
	ok "every command line <= 200 bytes" || die "a command line is longer than 200 bytes"
inroot "$R1" /bin/sh -n "$W/pkg/stub.sh" && ok "stub parses in OEM busybox sh" || die "stub parses in OEM busybox sh"
sed "\$s#| sh\$#| cmp - $W/pkg/stub.sh \&\& echo SAME#" "$W/pkg/command.txt" > "$W/pkg/decode.sh"
inroot "$R1" /bin/sh "$W/pkg/decode.sh" | grep -qx SAME && ok "command decodes to stub.sh in OEM busybox" || die "command decodes to stub.sh in OEM busybox"

# ---- 2. Upload path (no download), CGI under the OEM busybox
run_stub "$R1" IPQI_NO_FETCH=1 | tee "$W/stub-upload.log"
wait_page || die "no upload page"
ok "upload page served by OEM uhttpd"
upload "$W/bad.bin" | grep -q 校验不对 && ok "tampered package rejected (OEM sh CGI)" || die "tampered package rejected (OEM sh CGI)"
upload /etc/hostname | grep -q 大小不对 && ok "wrong-size upload rejected (OEM sh CGI)" || die "wrong-size upload rejected (OEM sh CGI)"
[ "$(upload "$PKG")" = ok ] && ok "package uploaded" || die "package uploaded"
wait_api || die "installer did not take over the port"
ok "installer took over port $PORT"
[ ! -e "$W/run/pkg64" ] && ok "32-bit system runs the ARM program itself" || die "32-bit system runs the ARM program itself"
[ "$(jget 'd["ready"]')" = True ] || { cat "$W/state.json"; die "checks not all passed"; }
ok "all checks pass: $(jget 'd["model"]["title"]')"
jget 'd["checks"][6]["detail"]' | grep -q 偏移较低 && ok "selector 0 detected (lower copy active)" || die "selector 0 detected (lower copy active)"
post install; [ "$(jget 'd["result"]["code"]')" = no_backup ] && ok "install refused before backup download" || die "install refused before backup download"
curl -fs -X POST "http://127.0.0.1:$PORT/api/backup" -o /dev/null && die "POST without X-IPQI accepted" || ok "POST without header refused"
get_backup
[ "$(sha256sum < "$W/backup.zip" | cut -d' ' -f1)" = "$(jget 'd["backup"]["sha256"]')" ] && ok "backup zip sha256 matches" || die "backup zip sha256 matches"
[ "$(jget 'd["backup"]["downloaded"]')" = True ] && ok "backup marked downloaded" || die "backup marked downloaded"
rm -rf "$W/bk"; mkdir "$W/bk"; (cd "$W/bk" && unzip -q ../backup.zip)
for f in "$DUMP"/mtd*-0_ART.a.bin "$DUMP"/mtd*-0_APPSBL.a.bin "$DUMP"/mtd*-0_SBL1.a.bin; do
	n=$(basename "$f" .a.bin); n=${n#mtd*-}
	cmp -s "$f" "$W"/bk/*_"$n".bin && ok "backup $n == dump" || die "backup $n differs"
done
[ -e "$SIM/write.log" ] && die "something was erased before install"
post install; [ "$(jget 'd["result"]["code"]')" = ok ] || die "install: $(jget 'd["result"]')"
ok "install: $(jget 'd["result"]["message"]')"
nandis "$W/nand.orig" new new && ok "both APPSBL == U-Boot + 0xff, every other byte unchanged" || die "both APPSBL == U-Boot + 0xff, every other byte unchanged"
order 0:APPSBL_1 0:APPSBL && ok "write order: spare APPSBL_1 fully, then active APPSBL" || die "write order: spare APPSBL_1 fully, then active APPSBL"
post install; jget 'd["result"]["message"]' | grep -q 没有写入 && ok "second install is a no-op" || die "second install is a no-op"
order 0:APPSBL_1 0:APPSBL && ok "no-op install erased nothing" || die "no-op install erased nothing"
post quit; sleep 2; curl -fs "http://127.0.0.1:$PORT/api/state" >/dev/null 2>&1 && die "still running after quit" || ok "quit stops the installer"
stop

# ---- 3. Download path with the OEM curl, first URL dead
srv_start() { # file to serve as ipqi.bin
	rm -rf "$W/srv"; mkdir "$W/srv"; cp "$1" "$W/srv/ipqi.bin"
	python3 -m http.server "$PORT2" --bind 127.0.0.1 --directory "$W/srv" >/dev/null 2>&1 &
	echo $! > "$W/srv.pid"
	for _ in $(seq 10); do curl -fs "http://127.0.0.1:$PORT2/ipqi.bin" | cmp -s - "$1" && return 0; sleep 1; done
	die "test server on $PORT2 does not serve $1"
}
cp "$W/nand.orig" "$SIM/nand.bin"; rm -f "$SIM/write.log"
srv_start "$PKG"
rm -rf "$W/run"
run_stub "$R1" | tee "$W/stub-fetch.log"
grep -q 安装包已就绪 "$W/stub-fetch.log" && ok "stub downloaded the package with OEM curl (dead mirror skipped)" || die "stub downloaded the package with OEM curl (dead mirror skipped)"
wait_api && [ "$(jget 'd["ready"]')" = True ] && ok "installer up after download" || die "installer up after download"
post quit; stop
killpids "$W/srv.pid"

# ---- 3b. A model without curl: busybox wget download, and upload under its uhttpd
if [ -n "${ROOTFS_WGET:-}" ]; then
	R2=$W/root2
	mkroot "$ROOTFS_WGET" "$R2"
	[ ! -e "$R2/usr/bin/curl" ] && [ "$(readlink "$R2/usr/bin/wget")" = ../../bin/busybox ] &&
		is_arm "$R2/bin/busybox" && ok "second rootfs: no curl, wget is OEM busybox" || die "second rootfs: no curl, wget is OEM busybox"
	rm -rf "$W/run"
	run_stub "$R2" IPQI_NO_FETCH=1 | tee "$W/stub-upload2.log"
	wait_page || die "no upload page (second rootfs)"
	upload "$W/bad.bin" | grep -q 校验不对 && ok "second rootfs: tampered package rejected" || die "second rootfs: tampered package rejected"
	[ "$(upload "$PKG")" = ok ] && wait_api && [ "$(jget 'd["ready"]')" = True ] && ok "second rootfs: upload, installer took over" || die "second rootfs: upload, installer took over"
	post quit; stop
	srv_start "$PKG"
	rm -rf "$W/run"
	run_stub "$R2" | tee "$W/stub-fetch2.log"
	grep -q 安装包已就绪 "$W/stub-fetch2.log" && ok "stub downloaded the package with busybox wget (dead mirror skipped)" || die "stub downloaded the package with busybox wget (dead mirror skipped)"
	cmp -s "$W/run/pkg" "$PKG" && ok "wget copy is byte-identical" || die "wget copy is byte-identical"
	wait_api && [ "$(jget 'd["ready"]')" = True ] && ok "installer up after wget download" || die "installer up after wget download"
	post quit; stop
	killpids "$W/srv.pid"
	# Server that answers with the wrong file: must not start it.
	srv_start "$W/bad.bin"
	rm -rf "$W/run"
	run_stub "$R2" | tee "$W/stub-fetch3.log"
	grep -q 改用上传 "$W/stub-fetch3.log" && [ ! -e "$W/run/pkg" ] && wait_page && ok "bad download refused, fell back to upload page" || die "bad download refused, fell back to upload page"
	stop; killpids "$W/srv.pid"
else
	echo "SKIP 3b: ROOTFS_WGET not set"
fi

# ---- 3c. Download failures seen in the field. Every one must end on the
# upload page (never a started package, never a stuck stub), and a working
# mirror after them must still be used. Run with OEM curl and busybox wget.
cat > "$W/fsrv.py" <<'PY'
import sys, time, http.server
port, pkg = int(sys.argv[1]), open(sys.argv[2], 'rb').read()
B = 'http://127.0.0.1:%d' % port
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def go(self, loc):
        self.send_response(302); self.send_header('Location', loc); self.send_header('Content-Length', '0'); self.end_headers()
    def do_GET(self):
        p = self.path
        if p == '/ipqi.bin':
            self.send_response(200); self.send_header('Content-Length', str(len(pkg))); self.end_headers(); self.wfile.write(pkg)
        elif p == '/r302':        # GitHub style: release URL -> other host
            self.go('http://127.0.0.2:%d/ipqi.bin' % port)
        elif p == '/r2https':     # redirect to an HTTPS host the client cannot talk to
            self.go('https://127.0.0.1:%d/ipqi.bin' % port)
        elif p == '/loop':
            self.go(B + '/loop')
        elif p == '/hang':        # connection accepted, nothing ever sent
            time.sleep(600)
        elif p == '/short':       # full length announced, half sent
            self.send_response(200); self.send_header('Content-Length', str(len(pkg))); self.end_headers()
            self.wfile.write(pkg[:len(pkg) // 2]); self.wfile.flush(); self.close_connection = True
        else:
            self.send_error(404)
import threading
http.server.ThreadingHTTPServer.daemon_threads = True
for a in ('127.0.0.2', '127.0.0.1'):   # .2 plays the other host
    s = http.server.ThreadingHTTPServer((a, port), H)
    threading.Thread(target=s.serve_forever, daemon=True).start()
threading.Event().wait()
PY
python3 "$W/fsrv.py" "$PORT2" "$PKG" >"$W/fsrv.log" 2>&1 &
echo $! > "$W/fsrv.pid"
for _ in $(seq 10); do curl -fs "http://127.0.0.1:$PORT2/ipqi.bin" | cmp -s - "$PKG" && break; sleep 1; done
curl -fs "http://127.0.0.1:$PORT2/ipqi.bin" | cmp -s - "$PKG" || die "failure server on $PORT2 not up"
F=http://127.0.0.1:$PORT2
# https:// on a plain HTTP port: the TLS handshake fails in any client, the way
# it does when the OEM build has no TLS or only old TLS versions.
BADS="https://127.0.0.1:$PORT2/ipqi.bin $F/r2https $F/loop $F/hang $F/short"
stub_urls() { sed "s|URLS='[^']*'|URLS='$1'|" "$W/pkg/stub.sh" > "$W/stub-urls.sh"; grep -qF "URLS='$1'" "$W/stub-urls.sh" || die "cannot set URLS"; }
fails_to_upload() { # root tag url
	local r=$1 tag=$2 t0 dt
	stub_urls "$3"; rm -rf "$W/run"; t0=$(date +%s)
	STUB=$W/stub-urls.sh run_stub "$r" > "$W/stub-f.log" 2>&1
	dt=$(( $(date +%s) - t0 ))
	grep -q 改用上传 "$W/stub-f.log" && [ ! -e "$W/run/pkg" ] && wait_page && [ "$dt" -le 60 ] &&
		ok "$tag: ${3#$F} -> upload page after ${dt}s" || { cat "$W/stub-f.log"; die "$tag: ${3#$F} -> upload page (took ${dt}s)"; }
	stop
}
downloads() { # root tag urls
	stub_urls "$3"; rm -rf "$W/run"
	STUB=$W/stub-urls.sh run_stub "$1" > "$W/stub-f.log" 2>&1
	grep -q 安装包已就绪 "$W/stub-f.log" && cmp -s "$W/run/pkg" "$PKG" && wait_api && [ "$(jget 'd["ready"]')" = True ] &&
		ok "$2: $4" || { cat "$W/stub-f.log"; die "$2: $4"; }
	post quit; stop
}
fail_matrix() { # root tag
	for u in $BADS; do fails_to_upload "$1" "$2" "$u"; done
	downloads "$1" "$2" "$F/r302" "cross-host 302 followed, package byte-identical"
	downloads "$1" "$2" "$BADS $F/r302" "all failures skipped, last mirror used"
}
fail_matrix "$R1" curl
# OEM curl too old for the server (exit 35, TLS error) while busybox wget works.
R1C=$W/root1c
mkroot "$ROOTFS" "$R1C"
printf '#!/bin/sh\nexit 35\n' > "$R1C/usr/bin/curl"; chmod 755 "$R1C/usr/bin/curl"
[ "$(readlink "$R1C/usr/bin/wget")" = ../../bin/busybox ] || die "first rootfs wget is not busybox"
downloads "$R1C" "curl broken" "$F/ipqi.bin" "curl fails -> busybox wget used"
if [ -n "${ROOTFS_WGET:-}" ]; then
	fail_matrix "$R2" wget
fi
killpids "$W/fsrv.pid"

# ---- 4. Refusals, via `ipqi check` on altered units
check() { IPQI_SIM="$SIM" "$PKG" check >"$W/state.json" || true; }
expect_fail() { # label substring
	check
	python3 - "$W/state.json" "$1" "$2" <<'PY' && ok "refused: $1 -> $2" || die "refused: $1 -> $2"
import json, sys
d = json.load(open(sys.argv[1])); lab, sub = sys.argv[2:]
assert not d['ready']
c = [c for c in d['checks'] if c['label'] == lab][0]
assert not c['ok'] and sub in c['detail'], c
PY
}
reset() { mksim "$SIM" >/dev/null; }
reset
check; [ "$(jget 'd["ready"]')" = True ] && ok "check passes on clean unit" || die "check passes on clean unit"
echo 1 > "$SIM/fs/sys/devices/system/qfprom/qfprom0/authenticate"; expect_fail 安全启动 已开启; reset
rm "$SIM/fs/sys/devices/system/qfprom/qfprom0/authenticate"
if [ -z "${TP_COMPAT:-}" ]; then expect_fail 安全启动 读不到
else check; [ "$(jget 'd["ready"]')" = True ] && jget 'd["checks"][2]["detail"]' | grep -q 读不到 &&
	ok "any-firmware profile: unreadable secure boot is not a refusal" || die "any-firmware profile: unreadable secure boot is not a refusal"
fi
reset
# An any-firmware profile is recognised by the flash table whatever the
# system says; section 6 shows a foreign table is still refused.
by_table() { check; jget 'd["checks"][0]["detail"]' | grep -q 按闪存分区表识别 && ok "$1 -> recognised by the flash table" || die "$1 -> recognised by the flash table"; }
if [ -z "${TP_COMPAT:-}" ]; then
	printf 'Qualcomm IPQ5018/AP-MP03.1' > "$SIM/fs/proc/device-tree/model"; expect_fail 机型 不认识; reset
	sed -i "s/$MARKER_TEXT/OTHER/" "$SIM/fs$MARKER_FILE"; expect_fail 机型 不认识; reset
	while IFS= read -r m; do
		[ -n "$m" ] || continue
		printf '%s' "$m" > "$SIM/fs/proc/device-tree/model"; expect_fail 机型 不认识; reset
	done <<< "${BAD_MODELS:-}"
else
	printf 'Qualcomm IPQ5018/AP-MP03.1' > "$SIM/fs/proc/device-tree/model"; by_table "other model"; reset
	if [ -n "$MARKER_FILE" ]; then sed -i "s/$MARKER_TEXT/OTHER/" "$SIM/fs$MARKER_FILE"; by_table "no OEM marker"; reset; fi
fi
sed -i '/^0:APPSBL_1 /s/ 0$/ 1/' "$SIM/parts.txt"; expect_fail "U-Boot 分区可写" 只读; reset
sed -i '/^0:ART /s/0x100000/0x80000/' "$SIM/parts.txt"; expect_fail 分区表 0:ART; reset
off=$(awk '$1=="0:APPSBL_1"{print $2}' "$SIM/parts.txt"); echo $((off + 0x40000)) > "$SIM/bad.txt"
expect_fail "U-Boot 分区没有坏块" 坏块; rm "$SIM/bad.txt"
set_selector 1; expect_fail 启动选择记录 说法不一; reset
[ -e "$SIM/write.log" ] && die "check erased something"
ok "check never erases"

# ---- 5. Write order and failures during install
# 5a. Spare copy fails: the active copy must not be touched.
reset
serve_sim; get_backup
echo 0:APPSBL_1 > "$SIM/fail.txt"
post install; [ "$(jget 'd["result"]["code"]')" = write_first ] && ok "spare copy fails -> write_first" || die "spare copy fails -> write_first"
order 0:APPSBL_1! && nandis "$W/nand.orig" old old && ok "after write_first: active APPSBL never erased, NAND unchanged" || die "after write_first: active APPSBL never erased, NAND unchanged"
# 5b. Active copy fails after the spare is done: spare is new, active intact.
rm -f "$SIM/write.log"; echo 0:APPSBL > "$SIM/fail.txt"
post install; [ "$(jget 'd["result"]["code"]')" = write_second ] && ok "active copy fails -> write_second" || die "active copy fails -> write_second"
order 0:APPSBL_1 0:APPSBL! && nandis "$W/nand.orig" old new && ok "after write_second: spare is new U-Boot, active still old" || die "after write_second: spare is new U-Boot, active still old"
# 5c. Retry once the fault is gone: spare is skipped, only the active one is written.
rm -f "$SIM/write.log" "$SIM/fail.txt"
post install; [ "$(jget 'd["result"]["code"]')" = ok ] && ok "retry after write_second -> ok" || die "retry after write_second -> ok"
order 0:APPSBL && nandis "$W/nand.orig" new new && ok "retry wrote only the active copy, both new now" || die "retry wrote only the active copy, both new now"
serve_stop

# 5d. Higher copy active (both BOOTCONFIG say 1): lower copy is written first.
reset; set_selector 2; cp "$SIM/nand.bin" "$W/nand.sel1"
serve_sim
jget 'd["checks"][6]["detail"]' | grep -q 偏移较高 && ok "selector 1 detected (higher copy active)" || die "selector 1 detected (higher copy active)"
get_backup
post install; [ "$(jget 'd["result"]["code"]')" = ok ] || die "install (selector 1): $(jget 'd["result"]')"
order 0:APPSBL 0:APPSBL_1 && nandis "$W/nand.sel1" new new && ok "write order with selector 1: spare APPSBL fully, then active APPSBL_1" || die "write order with selector 1: spare APPSBL fully, then active APPSBL_1"
serve_stop

# ---- 6. Any-firmware profile: the unit runs third-party firmware (no OEM
# marker, no qfprom node), maybe with other partition names.
if [ -n "${TP_COMPAT:-}" ]; then
	tp() { # model compat(or "") names(lower|keep)
		reset
		[ -z "$MARKER_FILE" ] || rm -f "$SIM/fs$MARKER_FILE"
		rm -f "$SIM/fs/sys/devices/system/qfprom/qfprom0/authenticate"
		printf '%s' "$1" > "$SIM/fs/proc/device-tree/model"
		[ -z "$2" ] || printf '%s\0qcom,ipq5018\0' "$2" > "$SIM/fs/proc/device-tree/compatible"
		[ "$3" != lower ] || { awk '{ $1 = tolower($1); print }' "$SIM/parts.txt" > "$SIM/p" && mv "$SIM/p" "$SIM/parts.txt"; }
	}
	ready_by() { # how
		check
		[ "$(jget 'd["ready"]')" = True ] && jget 'd["checks"][0]["detail"]' | grep -q "按$1识别" ||
			{ cat "$W/state.json"; return 1; }
	}
	# 6a. Mainline-style firmware: compatible names the board, lower-case names.
	tp "$TP_MODEL" "$TP_COMPAT" lower
	ready_by 系统设备树 && ok "third-party fw (compatible, lower-case names, no qfprom): all checks pass" || die "third-party fw: all checks pass"
	serve_sim; get_backup
	rm -rf "$W/bk"; mkdir "$W/bk"; (cd "$W/bk" && unzip -q ../backup.zip)
	f=$(ls "$DUMP"/mtd*-0_ART.a.bin); cmp -s "$f" "$W"/bk/*_0_ART.bin && ok "third-party fw: backup has ART == dump" || die "third-party fw: backup has ART"
	post install; [ "$(jget 'd["result"]["code"]')" = ok ] || die "third-party fw install: $(jget 'd["result"]')"
	nandis "$W/nand.orig" new new && order 0:appsbl_1 0:appsbl && ok "third-party fw: both APPSBL written, spare first, nothing else changed" || die "third-party fw: both APPSBL written"
	serve_stop
	# 6b. Firmware that names nothing (generic model, no compatible): the flash table decides.
	tp "$MODEL" "" keep
	ready_by 闪存分区表 && ok "generic fw: recognised by the MIBIB table" || die "generic fw: recognised by the MIBIB table"
	# 6c. Same, but the flash table is another board's: refused.
	tp "$MODEL" "" keep
	python3 - "$SIM" <<'PY'
import sys
s = sys.argv[1]; o = [int(l.split()[1], 16) for l in open(s + '/parts.txt') if l.split()[0].upper() == '0:MIBIB'][0]
n = bytearray(open(s + '/nand.bin', 'rb').read()); e = o + 0x800 + 16 + 28 * 15 + 20
n[e] ^= 1                       # rootfs size of entry 15
open(s + '/nand.bin', 'wb').write(n)
PY
	expect_fail 机型 不认识
	# 6d. Compatible says so, but U-Boot partition is not where the table says: refused.
	tp "$TP_MODEL" "$TP_COMPAT" lower
	sed -i '/^0:appsbl_1 /s/0x140000/0x100000/' "$SIM/parts.txt"; expect_fail 分区表 0:APPSBL_1
	# 6e. A readable secure-boot fuse still counts.
	tp "$TP_MODEL" "$TP_COMPAT" lower
	echo 1 > "$SIM/fs/sys/devices/system/qfprom/qfprom0/authenticate"; expect_fail 安全启动 已开启
	# 6f. Kernel hides a partition we only back up: fine; hides ART: refused.
	tp "$TP_MODEL" "$TP_COMPAT" lower
	sed -i '/^0:training /d' "$SIM/parts.txt"
	check; [ "$(jget 'd["ready"]')" = True ] && ok "partition missing from the kernel but not needed: still ready" || die "partition missing but not needed"
	tp "$TP_MODEL" "$TP_COMPAT" lower
	sed -i '/^0:art /d' "$SIM/parts.txt"; expect_fail 分区表 0:ART
	# 6g. The OEM marker of another model plus a matching compatible elsewhere is irrelevant:
	# a unit of another board (its own table, no compatible) stays refused.
	tp "Qualcomm Technologies, Inc. IPQ5018/AP-MP02.1" "cmcc,other" keep
	python3 - "$SIM" <<'PY'
import sys
s = sys.argv[1]; o = [int(l.split()[1], 16) for l in open(s + '/parts.txt') if l.split()[0].upper() == '0:MIBIB'][0]
n = bytearray(open(s + '/nand.bin', 'rb').read()); n[o + 0x800] ^= 0xff
open(s + '/nand.bin', 'wb').write(n)
PY
	expect_fail 机型 不认识
	# 6h. Firmware that uses the other board name (QSDK builds: cmcc,rax3000qy),
	# OEM-style upper-case partition names; a similar but unknown name is refused.
	if [ -n "${TP_COMPAT_ALT:-}" ]; then
		tp "${TP_MODEL_ALT:-$MODEL}" "$TP_COMPAT_ALT" keep
		ready_by 系统设备树 && ok "firmware naming the board $TP_COMPAT_ALT: all checks pass" || die "firmware naming the board $TP_COMPAT_ALT"
		tp "${TP_MODEL_ALT:-$MODEL}" "${TP_COMPAT_ALT}x" keep
		python3 - "$SIM" <<'PY'
import sys
s = sys.argv[1]; o = [int(l.split()[1], 16) for l in open(s + '/parts.txt') if l.split()[0].upper() == '0:MIBIB'][0]
n = bytearray(open(s + '/nand.bin', 'rb').read()); n[o + 0x800] ^= 0xff
open(s + '/nand.bin', 'wb').write(n)
PY
		expect_fail 机型 不认识
	fi
	[ -e "$SIM/write.log" ] && grep -qv appsbl "$SIM/write.log" && die "section 6 erased something besides APPSBL"
	ok "section 6 erased nothing but APPSBL"
else
	echo "SKIP 6: TP_COMPAT not set"
fi

# ---- 7. 64-bit OpenWrt (arm64 kernel without 32-bit support, e.g. our NSS
# builds): the stub must run the aarch64 copy stored in the package.
if [ -n "${ROOTFS64:-}" ]; then
	grep -q '^flags:.*F' /proc/sys/fs/binfmt_misc/qemu-aarch64 || die "binfmt qemu-aarch64 needs flag F for chroot"
	R3=$W/root64
	mkroot "$ROOTFS64" "$R3"
	is_a64 "$R3/bin/busybox" && [ "$(readlink "$R3/bin/sh")" = busybox ] && ok "64-bit rootfs: /bin/sh is aarch64 busybox" || die "64-bit rootfs: /bin/sh is aarch64 busybox"
	if [ -n "${TP_COMPAT:-}" ]; then
		tp "$TP_MODEL" "$TP_COMPAT" lower; A1=0:appsbl_1; A0=0:appsbl
	else
		reset; A1=0:APPSBL_1; A0=0:APPSBL
	fi
	cp "$SIM/nand.bin" "$W/nand.64"
	# 7a. Upload under OpenWrt uhttpd, then the full install.
	rm -rf "$W/run"
	run_stub "$R3" IPQI_NO_FETCH=1 | tee "$W/stub-upload64.log"
	wait_page || die "no upload page (64-bit rootfs)"
	upload "$W/bad.bin" | grep -q 校验不对 && ok "64-bit rootfs: tampered package rejected" || die "64-bit rootfs: tampered package rejected"
	[ "$(upload "$PKG")" = ok ] && wait_api && [ "$(jget 'd["ready"]')" = True ] ||
		{ cat "$W/run/pkg.log" "$W/state.json" 2>/dev/null; die "64-bit rootfs: upload, installer took over, all checks pass"; }
	ok "64-bit rootfs: upload, installer took over, all checks pass"
	is_a64 "$W/run/pkg64" && ! grep -q 'Exec format' "$W/run/pkg.log" && ok "64-bit rootfs: aarch64 copy cut out of the package and running" || die "64-bit rootfs: aarch64 copy running"
	get_backup
	post install; [ "$(jget 'd["result"]["code"]')" = ok ] || die "64-bit install: $(jget 'd["result"]')"
	nandis "$W/nand.64" new new && order $A1 $A0 && ok "64-bit rootfs: both APPSBL written, spare first, nothing else changed" || die "64-bit rootfs: both APPSBL written"
	post quit; stop
	# 7b. Download with OpenWrt wget (uclient-fetch), first mirror dead.
	cp "$W/nand.64" "$SIM/nand.bin"; rm -f "$SIM/write.log"
	srv_start "$PKG"
	rm -rf "$W/run"
	run_stub "$R3" | tee "$W/stub-fetch64.log"
	grep -q 安装包已就绪 "$W/stub-fetch64.log" && cmp -s "$W/run/pkg" "$PKG" && ok "64-bit rootfs: uclient-fetch download (dead mirror skipped), byte-identical" || die "64-bit rootfs: uclient-fetch download"
	wait_api && [ "$(jget 'd["ready"]')" = True ] && is_a64 "$W/run/pkg64" && ok "64-bit rootfs: installer up after download" || die "64-bit rootfs: installer up after download"
	post quit; stop
	killpids "$W/srv.pid"
	# 7c. A corrupted aarch64 copy (package edited after the stub checked it) is not run.
	off=$(. "$W/run/conf"; echo $((A64_BLK * 4096 + 100)))
	inroot "$R3" /bin/sh -c "cd $W/run && printf x | dd of=pkg bs=1 seek=$off conv=notrunc 2>/dev/null; ./run check" > "$W/run64bad.log" 2>&1 || true
	grep -q '64 位程序校验不对' "$W/run64bad.log" && ok "64-bit rootfs: corrupted aarch64 copy refused" || { cat "$W/run64bad.log"; die "64-bit rootfs: corrupted aarch64 copy refused"; }
	[ -e "$SIM/write.log" ] && die "section 7b/7c erased something"
	ok "section 7b/7c erased nothing"
else
	echo "SKIP 7: ROOTFS64 not set"
fi

# ---- 8. Board ID from 0:CDT, two boards at once, manual pick, deny marker.
# OWN is the profile id of the unit under test (the package entry name).
OWN=$(basename "$ENTRY" .mbn)
OTHER=cmcc-mr3000d-ci; [ "$OWN" != "$OTHER" ] || OTHER=ruijie-rg-ma3063   # another board ID than OWN's
nedit() { # op: cdt_flip | cdt1_flip | cdt1_copy | cdt1_erase | bigmibib | bootflip
	python3 - "$SIM" "$@" <<'PY'
import sys
s, op = sys.argv[1:3]
parts = {l.split()[0].upper(): (int(l.split()[1], 16), int(l.split()[2], 16)) for l in open(s + '/parts.txt')}
n = bytearray(open(s + '/nand.bin', 'rb').read())
def sub(o):  # index of the board ID's last byte, None if not a CDT
    if n[o:o + 4] != b'CDT\0': return None
    r = n[o + 14] | n[o + 15] << 8
    assert (n[o + 16] | n[o + 17] << 8) == 5 and n[o + r] == 2
    return o + r + 4
c0, z = parts['0:CDT']; c1 = parts['0:CDT_1'][0]
if op == 'cdt_flip':
    for o in (c0, c1):
        if sub(o) is not None: n[sub(o)] ^= 1
elif op in ('cdt1_flip', 'cdt1_copy'):
    n[c1:c1 + z] = n[c0:c0 + z]
    if op == 'cdt1_flip': n[sub(c1)] ^= 1
elif op == 'cdt1_erase':
    n[c1:c1 + z] = b'\xff' * z
elif op == 'cdt_mp033':
    for o in (c0, c1):
        s0 = sub(o)
        if s0 is not None: n[s0 - 3:s0 + 1] = (0x08040002).to_bytes(4, 'big')
else:
    t = parts['0:MIBIB'][0] + 0x800; cnt = n[t + 12] | n[t + 13] << 8
    assert cnt >= 16
    if op == 'bigmibib':   # keep SBL1..TRAINING, one big rootfs after them
        e = t + 16 + 28 * 15; attr = bytes(n[e + 24:e + 28])
        n[e:t + 16 + 28 * cnt] = b'\xff' * (t + 16 + 28 * cnt - e)
        n[e:e + 28] = b'rootfs'.ljust(16, b'\0') + (0x900000 // 0x20000).to_bytes(4, 'little') + \
            ((len(n) - 0x900000) // 0x20000).to_bytes(4, 'little') + attr
        n[t + 12:t + 16] = (16).to_bytes(4, 'little')
    elif op == 'bootflip':  # TRAINING entry one block too big
        n[t + 16 + 28 * 14 + 20] ^= 1
    else:
        raise SystemExit('nedit: ' + op)
open(s + '/nand.bin', 'wb').write(n)
PY
}
ready_via() { # how
	check
	[ "$(jget 'd["ready"]')" = True ] && jget 'd["checks"][0]["detail"]' | grep -q "按$1识别" || { cat "$W/state.json"; return 1; }
}
no_marker() { [ -z "$MARKER_FILE" ] || rm -f "$SIM/fs$MARKER_FILE"; }
set_compat() { printf '%s\0' "$@" > "$SIM/fs/proc/device-tree/compatible"; }
model_detail() { jget '[c["detail"] for c in d["checks"] if c["label"] == "机型"][0]'; }
rm -f "$SIM/write.log"

# 8a. A board ID in 0:CDT that is not the profile's refuses on every way of recognising.
if [ -n "$MARKER_FILE" ]; then
	reset; ready_via 原厂系统 && ok "8a control: stock firmware marker recognises the unit" || die "8a control: stock firmware marker"
	nedit cdt_flip; expect_fail 机型 "CDT 板号"
fi
if [ -n "${TP_COMPAT:-}" ]; then
	reset; no_marker; set_compat "$TP_COMPAT" qcom,ipq5018
	ready_via 系统设备树 && ok "8a control: compatible recognises the unit" || die "8a control: compatible"
	nedit cdt_flip; expect_fail 机型 "CDT 板号"
	reset; no_marker
	ready_via 闪存分区表 && ok "8a control: flash table recognises the unit" || die "8a control: flash table"
	nedit cdt_flip; expect_fail 机型 "CDT 板号"
fi

# 8b. Two readable CDT copies must agree; an erased CDT_1 is normal.
reset; nedit cdt1_flip; expect_fail 机型 "两份 CDT"
reset; nedit cdt1_erase; check; [ "$(jget 'd["ready"]')" = True ] && ok "CDT_1 erased: still ready" || die "CDT_1 erased: still ready"
reset; nedit cdt1_copy; check; [ "$(jget 'd["ready"]')" = True ] && ok "CDT_1 valid and equal: still ready" || die "CDT_1 valid and equal: still ready"

# 8c. Two of our boards with the same board ID both claiming the unit: refused.
if [ -n "${SECOND_COMPAT:-}" ]; then
	reset; set_compat "$SECOND_COMPAT" qcom,ipq5018; expect_fail 机型 同时像
	if [ -n "${TP_COMPAT:-}" ]; then
		reset; no_marker; set_compat "$TP_COMPAT" "$SECOND_COMPAT" qcom,ipq5018; expect_fail 机型 同时像
	fi
else
	echo "SKIP 8c: SECOND_COMPAT not set"
fi

# 8d. Manual pick: a unit that names nothing and has a flash table of its own.
force_unit() { reset; no_marker; rm -f "$SIM/fs/sys/devices/system/qfprom/qfprom0/authenticate"; nedit bigmibib; }
force_unit
expect_fail 机型 不认识
cp "$SIM/nand.bin" "$W/nand.force"
serve_sim
[ "$(jget 'd["forced"]')" = False ] && [ "$(jget 'd["ready"]')" = False ] && ok "8d: big-partition table, no marker, no compatible: not recognised" || die "8d: not recognised"
post "force/$OWN"; [ "$(jget 'd["result"]["code"]')" = confirm ] && [ "$(jget 'd["forced"]')" = False ] && ok "8d: pick without confirm refused" || die "8d: pick without confirm refused"
post "force/$OWN?confirm=$OTHER"; [ "$(jget 'd["result"]["code"]')" = confirm ] && [ "$(jget 'd["forced"]')" = False ] && ok "8d: pick with wrong confirm refused" || die "8d: pick with wrong confirm refused"
post "force/nosuch?confirm=nosuch"; [ "$(jget 'd["result"]["code"]')" = unknown ] && ok "8d: unknown model id refused" || die "8d: unknown model id refused"
[ "$(jget '[m for m in d["models"]] and 1')" = 1 ] && ok "8d: state lists the models" || die "8d: state lists the models"
post "force/$OWN?confirm=$OWN"
[ "$(jget 'd["result"]["code"]')" = ok ] && [ "$(jget 'd["forced"]')" = True ] && [ "$(jget 'd["ready"]')" = True ] || { cat "$W/state.json"; die "8d: correct confirm -> all checks pass"; }
model_detail | grep -q 手动选择 && ok "8d: correct confirm -> all checks pass, marked as manual pick" || die "8d: marked as manual pick"
get_backup
post install; [ "$(jget 'd["result"]["code"]')" = ok ] || die "8d forced install: $(jget 'd["result"]')"
if jget 'd["checks"][6]["detail"]' | grep -q 偏移较高; then A_FIRST=0:APPSBL; A_SECOND=0:APPSBL_1; else A_FIRST=0:APPSBL_1; A_SECOND=0:APPSBL; fi
nandis "$W/nand.force" new new && order $A_FIRST $A_SECOND && ok "8d: forced install: both APPSBL new, spare first, everything else unchanged" || die "8d: forced install"
post auto; [ "$(jget 'd["forced"]')" = False ] && [ "$(jget 'd["ready"]')" = False ] && model_detail | grep -q 不认识 && ok "8d: /api/auto back to unrecognised" || die "8d: /api/auto back to unrecognised"
post "force/$OWN?confirm=$OWN"; [ "$(jget 'd["result"]["code"]')" = installed ] && ok "8d: no pick after the install" || die "8d: no pick after the install"
serve_stop

# 8e. A pick must agree with the unit: board ID, and the boot area of the flash table.
force_unit; serve_sim
post "force/$OTHER?confirm=$OTHER"
[ "$(jget 'd["result"]["code"]')" = refused ] && [ "$(jget 'd["ready"]')" = False ] && [ "$(jget 'd["forced"]')" = False ] && jget 'd["result"]["message"]' | grep -q "CDT 板号" && ok "8e: pick of a board with another board ID refused (CDT)" || { cat "$W/state.json"; die "8e: pick of another board ID refused"; }
post install; [ "$(jget 'd["result"]["code"]')" != ok ] && ok "8e: no install after a refused pick" || die "8e: no install after a refused pick"
post "force/$OWN?confirm=$OWN"; [ "$(jget 'd["result"]["code"]')" = ok ] && [ "$(jget 'd["ready"]')" = True ] && ok "8e: the right pick after a refused one works" || die "8e: the right pick after a refused one works"
serve_stop
force_unit; nedit bootflip; serve_sim
post "force/$OWN?confirm=$OWN"
[ "$(jget 'd["result"]["code"]')" = refused ] && [ "$(jget 'd["ready"]')" = False ] && [ "$(jget 'd["forced"]')" = False ] && jget 'd["result"]["message"]' | grep -q 启动区 && ok "8e: boot-area entry altered in the flash table: pick refused" || { cat "$W/state.json"; die "8e: boot-area entry altered"; }
serve_stop
[ -e "$SIM/write.log" ] && die "8e erased something"
ok "8d/8e: refusals erased nothing"

# 8f. Deny marker: a sibling we do not cover, on its own stock firmware.
if [ -n "${DENY_INFO:-}" ]; then
	reset; mkdir -p "$SIM/fs/etc"; cp "$DENY_INFO" "$SIM/fs/etc/device_info"
	expect_fail 机型 "VS010 MAX"
	set_compat hangxin,hw3000b1 qcom,ipq5018
	expect_fail 机型 "VS010 MAX"
	serve_sim
	for pick in "$OWN" tcl-t30-pro hw3000b1 lyw-30m; do
		post "force/$pick?confirm=$pick"
		[ "$(jget 'd["result"]["code"]')" = refused ] && [ "$(jget 'd["ready"]')" = False ] && [ "$(jget 'd["forced"]')" = False ] &&
			jget 'd["result"]["message"]' | grep -q "VS010 MAX" && [ ! -e "$SIM/write.log" ] &&
			ok "8f: manual selection ($pick) globally denied" || { cat "$W/state.json"; die "8f: forced sibling ($pick)"; }
	done
	post install; [ "$(jget 'd["result"]["code"]')" != ok ] && [ ! -e "$SIM/write.log" ] &&
		ok "8f: install stays refused on denied sibling" || die "8f: install on denied sibling"
	serve_stop
	# Also with MP03.3 CDT (0x08040002, matching real VS010 MAX, hw3000b1, lyw-30m).
	reset; mkdir -p "$SIM/fs/etc"; cp "$DENY_INFO" "$SIM/fs/etc/device_info"; nedit cdt_mp033
	expect_fail 机型 "VS010 MAX"
	serve_sim
	for pick in hw3000b1 lyw-30m; do
		post "force/$pick?confirm=$pick"
		[ "$(jget 'd["result"]["code"]')" = refused ] && [ "$(jget 'd["ready"]')" = False ] && [ "$(jget 'd["forced"]')" = False ] &&
			jget 'd["result"]["message"]' | grep -q "VS010 MAX" && [ ! -e "$SIM/write.log" ] &&
			ok "8f: MP03.3 CDT + deny marker refuses manual pick ($pick)" || { cat "$W/state.json"; die "8f: MP03.3 forced ($pick)"; }
	done
	serve_stop
	# Third-party firmware names nothing: such a unit is NOT told apart from this board.
	reset; rm -f "$SIM/fs/etc/device_info"
	ready_via 闪存分区表 && ok "8f: documented limitation: same unit on third-party firmware is recognised" || die "8f limitation"
else
	echo "SKIP 8f: DENY_INFO not set"
fi

echo "qemu-sim: ALL $PASS PASS"
