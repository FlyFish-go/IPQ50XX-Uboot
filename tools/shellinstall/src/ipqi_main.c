// SPDX-License-Identifier: GPL-2.0-or-later
/* IPQ50XX-Uboot system installer, stage 2: a small web page served from the
 * stock firmware. Checks the unit against a model profile, makes a backup the
 * user must download, then writes both APPSBL copies and reads them back.
 *
 *   ipqi serve [-p port] [-d workdir]
 *   ipqi check            print the checks as JSON and exit */
#include "ipqi_flash.h"
#include "payload.h"
#include "profile.h"
#include "../../bootbridge2/runtime/backup.h"
#include "../../bootbridge2/runtime/bootconfig.h"
#include "../../bootbridge2/runtime/sha256.h"
#include "www_index.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

enum { C_MODEL, C_LAYOUT, C_SECURE, C_WRITABLE, C_BAD, C_READ, C_SLOT, C_PAYLOAD, C_COUNT };

static const char *const check_label[C_COUNT] = {
	"机型", "分区表", "安全启动", "U-Boot 分区可写", "U-Boot 分区没有坏块",
	"现有 U-Boot 能完整读出", "启动选择记录", "安装包里的 U-Boot",
};

struct check {
	int ok;
	char detail[384];
};

static struct {
	const char *dir;
	const struct ipqi_profile *prof;
	struct check c[C_COUNT];
	int idx_appsbl[2];		/* [0] lower offset, [1] higher */
	int active;			/* 0/1 = lower/higher copy boots */
	uint8_t *payload;
	size_t payload_len;
	const struct ipqi_profile *payload_for;	/* profile the payload was loaded for */
	int backup_ready, backup_downloaded;
	struct bb_backup_result backup;
	int installed;
	/* Model the user picked by hand after automatic recognition failed. */
	const struct ipqi_profile *forced;
	char action[16], code[32], message[512];
} S = { .dir = "/tmp/ipqi", .idx_appsbl = { -1, -1 }, .active = -1 };

static void set_result(const char *action, const char *code, const char *fmt, ...)
{
	va_list ap;

	snprintf(S.action, sizeof(S.action), "%s", action);
	snprintf(S.code, sizeof(S.code), "%s", code);
	va_start(ap, fmt);
	vsnprintf(S.message, sizeof(S.message), fmt, ap);
	va_end(ap);
}

static void fail(int k, const char *fmt, ...)
{
	va_list ap;

	S.c[k].ok = 0;
	va_start(ap, fmt);
	vsnprintf(S.c[k].detail, sizeof(S.c[k].detail), fmt, ap);
	va_end(ap);
}

static void pass(int k, const char *fmt, ...)
{
	va_list ap;

	S.c[k].ok = 1;
	va_start(ap, fmt);
	vsnprintf(S.c[k].detail, sizeof(S.c[k].detail), fmt, ap);
	va_end(ap);
}

static int read_file(const char *path, char *buf, size_t len)
{
	char p[512];
	FILE *f = fopen(ipqi_path(path, p, sizeof(p)), "rb");
	size_t n;

	if (!f)
		return -1;
	n = fread(buf, 1, len - 1, f);
	fclose(f);
	buf[n] = 0;
	return 0;
}

static void hex(const uint8_t *s, size_t n, char *out)
{
	for (size_t i = 0; i < n; i++)
		sprintf(out + 2 * i, "%02x", s[i]);
}

static const struct ipqi_part_info *find_off(const struct ipqi_part_info *p, int n, uint32_t off)
{
	for (int i = 0; i < n; i++)
		if (p[i].offset == off)
			return &p[i];
	return NULL;
}

static int ready(void)
{
	for (int k = 0; k < C_COUNT; k++)
		if (!S.c[k].ok)
			return 0;
	return 1;
}

/* Padded image the APPSBL copies must hold after installing. */
static uint8_t *image_for(uint32_t size)
{
	uint8_t *img;

	if (!S.payload || !S.payload_len || S.payload_len > size)
		return NULL;
	img = malloc(size);
	if (!img)
		return NULL;
	memset(img, 0xff, size);
	memcpy(img, S.payload, S.payload_len);
	return img;
}

/* One of @want (NULL-terminated) among the NUL-separated strings of
 * /proc/device-tree/compatible. */
static int compat_has(const char *const *want)
{
	char p[512], buf[1024];
	FILE *f = fopen(ipqi_path("/proc/device-tree/compatible", p, sizeof(p)), "rb");
	size_t n, i = 0;

	if (!f)
		return 0;
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = 0;
	for (; i < n; i += strlen(buf + i) + 1)
		for (const char *const *w = want; *w; w++)
			if (!strcmp(buf + i, *w))
				return 1;
	return 0;
}

#define MIBIB_OFF 0x80000
#define MIBIB_MAGIC1 0x55EE73AAu
#define MIBIB_MAGIC2 0xE35EBDDBu

static uint32_t le32(const uint8_t *b)
{
	return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24;
}

/* Leading entries of the flash MIBIB table: @count first entries equal the
 * profile's (names, offsets, sizes). count = layout_len and an equal entry
 * count = the whole table. */
static int mibib_prefix(const struct ipqi_profile *pr, const struct ipqi_part_info *parts, int n,
			unsigned count, int whole)
{
	const struct ipqi_part_info *p = find_off(parts, n, MIBIB_OFF);
	uint8_t buf[0x1000];
	const uint8_t *t;
	struct bb_flash f;
	int r;

	if (!p || !count || p->page_size != pr->page_size || p->erase_size != pr->erase_size ||
	    p->page_size < 16 || 2 * p->page_size > sizeof(buf) || count > pr->layout_len ||
	    ipqi_open(p->idx, 0, &f))
		return 0;
	r = bb_flash_read(&f, 0, buf, 2 * p->page_size);
	f.close(f.ctx);
	t = buf + p->page_size;
	if (r || le32(t) != MIBIB_MAGIC1 || le32(t + 4) != MIBIB_MAGIC2 || le32(t + 12) < count ||
	    (whole && le32(t + 12) != count) || le32(t + 12) > (p->page_size - 16) / 28)
		return 0;
	for (unsigned i = 0; i < count; i++) {
		const uint8_t *e = t + 16 + 28 * i;
		const struct ipqi_layout_part *l = &pr->layout[i];
		char name[17];

		memcpy(name, e, 16);
		name[16] = 0;
		if (strcmp(name, l->name) || (uint64_t)le32(e + 16) * pr->erase_size != l->offset ||
		    (uint64_t)le32(e + 20) * pr->erase_size != l->size)
			return 0;
	}
	return 1;
}

/* Number of boot-chain entries (SBL1 .. TRAINING) at the start of a layout. */
static unsigned boot_area_len(const struct ipqi_profile *pr)
{
	for (unsigned i = 0; i < pr->layout_len; i++)
		if (!strcmp(pr->layout[i].name, "0:TRAINING"))
			return i + 1;
	return 0;
}

#define CDT_OFF 0x400000
#define CDT1_OFF 0x440000

/* Board ID (machid) from one CDT copy: "CDT\0" header, platform record of
 * 5 bytes (version 2, platform, major, minor, subtype). Same parser as
 * bootbridge2/runtime/facts.c. */
static int cdt_machid(const struct ipqi_part_info *parts, int n, uint32_t off, uint32_t *id)
{
	const struct ipqi_part_info *p = find_off(parts, n, off);
	uint8_t c[0x800];
	struct bb_flash f;
	unsigned o, sz;
	int r;

	if (!p || ipqi_open(p->idx, 0, &f))
		return -1;
	r = bb_flash_read(&f, 0, c, sizeof(c));
	f.close(f.ctx);
	if (r || memcmp(c, "CDT", 4))
		return -1;
	o = c[0x0e] | c[0x0f] << 8;
	sz = c[0x10] | c[0x11] << 8;
	if (sz != 5 || o + sz > sizeof(c) || c[o] != 2)
		return -1;
	*id = (uint32_t)c[o + 1] << 24 | c[o + 2] << 16 | c[o + 3] << 8 | c[o + 4];
	return 0;
}

/* The unit's board ID: every readable CDT copy must agree (CDT_1 is erased
 * on most boards). 0 = got it, -1 = none readable, -2 = copies differ. */
static int unit_machid(const struct ipqi_part_info *parts, int n, uint32_t *id)
{
	uint32_t a, b;
	int ra = cdt_machid(parts, n, CDT_OFF, &a), rb = cdt_machid(parts, n, CDT1_OFF, &b);

	if (ra && rb)
		return -1;
	if (!ra && !rb && a != b)
		return -2;
	*id = ra ? b : a;
	return 0;
}

/* Any global deny marker matches: this unit is explicitly unsupported,
 * regardless of which profile is checked or manually picked. */
static const char *denied_unit(void)
{
	char buf[4096];

	for (unsigned i = 0; i < ipqi_deny_markers_len; i++) {
		const struct ipqi_deny_marker *d = &ipqi_deny_markers[i];

		if (d->file && d->text && !read_file(d->file, buf, sizeof(buf)) && strstr(buf, d->text))
			return d->text;
	}
	return NULL;
}

/* Checks a profile may relax: any-firmware profiles and a hand-picked model. */
static int relaxed(void)
{
	return S.prof->any_firmware || S.forced;
}

/* Partitions an any-firmware profile cannot do without. */
static int needed(const char *name)
{
	return !strcmp(name, "0:APPSBL") || !strcmp(name, "0:APPSBL_1") ||
	       !strcmp(name, "0:BOOTCONFIG") || !strcmp(name, "0:BOOTCONFIG1") ||
	       !strcmp(name, "0:ART");
}

static uint32_t layout_off(const char *name)
{
	for (unsigned i = 0; i < S.prof->layout_len; i++)
		if (!strcmp(S.prof->layout[i].name, name))
			return S.prof->layout[i].offset;
	return 0xffffffffu;
}

static void run_checks_body(void)
{
	struct ipqi_part_info parts[IPQI_MAX_PARTS];
	char model[256] = "", marker[4096] = "", buf[64];
	const struct ipqi_layout_part *ap[2] = { NULL, NULL };
	const char *deny;
	int n, k;

	memset(S.c, 0, sizeof(S.c));
	for (k = 0; k < C_COUNT; k++)
		fail(k, "前面的检查没有通过，未检查");
	S.prof = NULL;
	S.active = -1;
	S.idx_appsbl[0] = S.idx_appsbl[1] = -1;

	/* Global deny: an explicitly unsupported sibling (e.g. VS010 MAX) is
	 * refused before automatic recognition AND before any manual pick. */
	if ((deny = denied_unit())) {
		fail(C_MODEL, "检测到不支持的原厂机型标记（%s），拒绝", deny);
		return;
	}

	/* 1. Which model: device tree model plus an OEM firmware marker, or
	 * for an any-firmware profile the firmware's compatible or the flash
	 * partition table; on every path the CDT board ID must match too. Two
	 * models matching at once is a refusal, not a guess. Or the model the
	 * user picked: then the board ID and the boot area of the flash table
	 * must match it. */
	const char *how = "";
	uint32_t machid = 0;
	int mr;
	read_file("/proc/device-tree/model", model, sizeof(model));
	n = ipqi_parts(parts, IPQI_MAX_PARTS);
	mr = unit_machid(parts, n, &machid);
	if (mr == -2) {
		fail(C_MODEL, "两份 CDT 的板号不一致，不确定这是哪块板子");
		return;
	}
	if (S.forced) {
		const struct ipqi_profile *p = S.forced;

		if (mr) {
			fail(C_MODEL, "读不到 CDT 里的板号，无法核对所选机型 %s", p->title);
			return;
		}
		if (machid != p->machid) {
			fail(C_MODEL, "CDT 板号 0x%08x 和所选机型 %s（0x%08x）不一致，拒绝", machid, p->title,
			     p->machid);
			return;
		}
		if (!mibib_prefix(p, parts, n, boot_area_len(p), 0)) {
			fail(C_MODEL, "闪存分区表的启动区（SBL1 到 TRAINING）和所选机型 %s 不一致，拒绝", p->title);
			return;
		}
		S.prof = p;
		how = "手动选择，CDT 板号和启动区分区表一致";
	}
	const struct ipqi_profile *other = NULL;
	char wrong_id[160] = "";
	for (unsigned i = 0; i < ipqi_profiles_len && !S.forced; i++) {
		const struct ipqi_profile *p = &ipqi_profiles[i];
		const char *h = NULL;

		if (p->marker_file && strstr(model, p->dt_model) &&
		    !read_file(p->marker_file, marker, sizeof(marker)) && strstr(marker, p->marker_text))
			h = "原厂系统";
		else if (p->compat && compat_has(p->compat))
			h = "系统设备树";
		else if (p->any_firmware && mibib_prefix(p, parts, n, p->layout_len, 1))
			h = "闪存分区表";
		if (!h)
			continue;
		if (mr || machid != p->machid) {
			if (mr)
				snprintf(wrong_id, sizeof(wrong_id), "像是 %s，但读不到 CDT 里的板号", p->title);
			else
				snprintf(wrong_id, sizeof(wrong_id), "像是 %s，但 CDT 板号是 0x%08x，不是 0x%08x",
					 p->title, machid, p->machid);
			continue;
		}
		if (S.prof && strcmp(S.prof->payload, p->payload)) {
			other = p;
			break;
		}
		if (!S.prof) {
			S.prof = p;
			how = h;
		}
	}
	if (other) {
		fail(C_MODEL, "同时像 %s 和 %s，不能确定是哪一款，拒绝", S.prof->title, other->title);
		S.prof = NULL;
		return;
	}
	if (!S.prof) {
		fail(C_MODEL, "不认识这台机器（设备树：%s%s%s）。本安装包只支持已验证的机型。",
		     model[0] ? model : "读不到", wrong_id[0] ? "；" : "", wrong_id);
		return;
	}
	pass(C_MODEL, "%s（按%s识别；板号 0x%08x；%s）%s", S.prof->title, how, machid,
	     model[0] ? model : "设备树型号读不到", S.forced ? "。强制安装，后果自负" : "");

	/* 2. Partition table: every entry of the profile, exact name/offset/size;
	 * an any-firmware profile only the partitions it needs, by offset. */
	for (unsigned i = 0; i < S.prof->layout_len; i++) {
		const struct ipqi_layout_part *l = &S.prof->layout[i];
		const struct ipqi_part_info *p = find_off(parts, n, l->offset);

		if (!strcmp(l->name, "0:APPSBL"))
			ap[0] = l;
		if (!strcmp(l->name, "0:APPSBL_1"))
			ap[1] = l;
		if (relaxed() && !needed(l->name))
			continue;
		/* SBL swaps the names of a failsafe pair (X <-> X_1) when its
		 * selector is 1, so the pair partner's name is accepted too. */
		if (!p || p->size != l->size || p->erase_size != S.prof->erase_size ||
		    p->page_size != S.prof->page_size) {
			fail(C_LAYOUT, "分区 %s（偏移 0x%x，大小 0x%x）和机型资料对不上", l->name,
			     l->offset, l->size);
			return;
		}
		size_t ln = strlen(l->name), pn = strlen(p->name);
		int same = !strcmp(p->name, l->name) ||
			   (pn == ln + 2 && !strncmp(p->name, l->name, ln) && !strcmp(p->name + ln, "_1")) ||
			   (ln == pn + 2 && !strncmp(l->name, p->name, pn) && !strcmp(l->name + pn, "_1"));
		if (!same && !relaxed()) {
			fail(C_LAYOUT, "偏移 0x%x 处的分区叫 %s，应为 %s", l->offset, p->name, l->name);
			return;
		}
	}
	if (!ap[0] || !ap[0]->size || ap[0]->size % S.prof->erase_size ||
	    (S.prof->slots == IPQI_SLOTS_BOOTCONFIG && (!ap[1] || ap[1]->size != ap[0]->size))) {
		fail(C_LAYOUT, "机型资料里没有 U-Boot 分区");
		return;
	}
	if (relaxed())
		pass(C_LAYOUT, "U-Boot、BOOTCONFIG、ART 分区的偏移和大小都和机型资料一致");
	else
		pass(C_LAYOUT, "%u 个分区的名字、偏移、大小都和机型资料一致", S.prof->layout_len);

	/* 3. Secure boot must be off, or our unsigned U-Boot will not start. */
	if (read_file("/sys/devices/system/qfprom/qfprom0/authenticate", buf, sizeof(buf))) {
		if (!relaxed()) {
			fail(C_SECURE, "读不到 /sys/devices/system/qfprom/qfprom0/authenticate，无法确认");
			return;
		}
		/* Third-party kernels have no qfprom node. */
		pass(C_SECURE, "当前系统读不到，按本机型已知情况（未开启）继续");
	} else if (buf[0] != '0' || (buf[1] && buf[1] != '\n' && buf[1] != '\r')) {
		buf[strcspn(buf, "\r\n")] = 0;
		fail(C_SECURE, "安全启动已开启（authenticate=%s），装了也启动不了", buf[0] ? buf : "空");
		return;
	} else {
		pass(C_SECURE, "未开启（authenticate=0）");
	}

	/* 4-6. Both copies: writable, no bad blocks, fully readable. */
	char sums[2][65] = { "", "" };
	int copies = ap[1] ? 2 : 1;
	for (int j = 0; j < copies; j++) {
		const struct ipqi_part_info *p = find_off(parts, n, ap[j]->offset);
		struct bb_flash f;
		uint8_t *data, sum[32];
		int r;

		S.idx_appsbl[j] = p->idx;
		if (!p->writable) {
			fail(C_WRITABLE, "原厂内核把 %s 设成了只读，不能从系统里安装，请用 TTL", p->name);
			return;
		}
		if ((r = ipqi_open(p->idx, 0, &f))) {
			fail(C_WRITABLE, "打不开 %s（%s）", p->name, strerror(-r));
			return;
		}
		for (uint32_t b = 0; b < f.size; b += f.erase_size) {
			if ((r = f.is_bad(f.ctx, b))) {
				f.close(f.ctx);
				fail(C_BAD, "%s 在 0x%x 处有坏块，拒绝写入", p->name, b);
				return;
			}
		}
		data = malloc(f.size);
		r = data ? bb_flash_read(&f, 0, data, f.size) : -ENOMEM;
		f.close(f.ctx);
		if (r) {
			free(data);
			fail(C_READ, "%s 读不出来（%s），可能有 ECC 错误", p->name, strerror(-r));
			return;
		}
		ipqi_sha256(data, p->size, sum);
		hex(sum, 32, sums[j]);
		free(data);
	}
	pass(C_WRITABLE, "可写");
	pass(C_BAD, "没有");
	pass(C_READ, copies == 2 ? "两份都读出来了，SHA-256 %.16s… / %.16s…%s" : "读出来了，SHA-256 %.16s…%s",
	     sums[0], copies == 2 ? sums[1] : "",
	     copies == 2 && strcmp(sums[0], sums[1]) ? "（两份不一样）" : "");

	/* 7. Which copy boots. Both BOOTCONFIG records must agree. */
	if (S.prof->slots == IPQI_SLOTS_SINGLE) {
		S.active = 0;
		pass(C_SLOT, "单 U-Boot 机型，不涉及");
	} else {
		const char *names[2] = { "0:BOOTCONFIG", "0:BOOTCONFIG1" };
		uint32_t sel[2];

		for (int j = 0; j < 2; j++) {
			/* By offset: the name differs between kernels. */
			const struct ipqi_part_info *p = find_off(parts, n, layout_off(names[j]));
			uint8_t rec[BB_BC_RECORD_BYTES];
			struct bb_flash f;
			struct bb_bc bc;
			enum bb_bc_status st;

			if (!p || ipqi_open(p->idx, 0, &f)) {
				fail(C_SLOT, "打不开 %s", names[j]);
				return;
			}
			int r = bb_flash_read(&f, 0, rec, sizeof(rec));
			f.close(f.ctx);
			if (r || (st = bb_bc_parse(rec, sizeof(rec), &bc)) != BB_BC_OK || !bc.have_appsbl ||
			    bc.appsbl_selector > 1) {
				fail(C_SLOT, "%s 无法解析，不确定哪份 U-Boot 在用", names[j]);
				return;
			}
			sel[j] = bc.appsbl_selector;
		}
		if (sel[0] != sel[1]) {
			fail(C_SLOT, "两份 BOOTCONFIG 说法不一（%u / %u），不确定哪份 U-Boot 在用",
			     sel[0], sel[1]);
			return;
		}
		S.active = sel[0];
		pass(C_SLOT, "正在用%s的那份 U-Boot，会先写另一份", S.active ? "偏移较高" : "偏移较低");
	}

	/* 8. Our U-Boot for this model, from the package. */
	if (S.payload && S.payload_for != S.prof) {
		free(S.payload);
		S.payload = NULL;
	}
	if (!S.payload) {
		char err[128];

		S.payload = ipqi_payload(S.prof->payload, &S.payload_len, err, sizeof(err));
		S.payload_for = S.prof;
		if (!S.payload) {
			fail(C_PAYLOAD, "%s", err);
			return;
		}
	}
	if (!S.payload_len || S.payload_len > ap[0]->size) {
		fail(C_PAYLOAD, !S.payload_len ? "安装包里的 U-Boot 是空的" : "U-Boot 比分区还大");
		return;
	}
	uint8_t sum[32];
	char sh[65];
	ipqi_sha256(S.payload, S.payload_len, sum);
	hex(sum, 32, sh);
	pass(C_PAYLOAD, "%s，%zu 字节，SHA-256 %.16s…", ipqi_pkg_version(), S.payload_len, sh);
}

static void run_checks(void)
{
	const struct ipqi_profile *prev = S.prof;

	run_checks_body();
	if (S.prof != prev)
		S.backup_ready = S.backup_downloaded = 0;
}

/* ---- backup ---- */

static void backup_path(char *buf, size_t len)
{
	snprintf(buf, len, "%s/backup.zip", S.dir);
}

static void do_backup(void)
{
	struct ipqi_part_info parts[IPQI_MAX_PARTS];
	struct bb_flash fl[BB_BACKUP_MAX];
	struct bb_backup_entry e[BB_BACKUP_MAX];
	char path[512];
	unsigned m = 0;
	int n = ipqi_parts(parts, IPQI_MAX_PARTS), ret;
	FILE *out;

	S.backup_ready = S.backup_downloaded = 0;
	if (!S.prof || !S.c[C_LAYOUT].ok) {
		set_result("backup", "not_ready", "机型或分区表检查没有通过，不能备份");
		return;
	}
	for (const char *const *b = S.prof->backup; *b && m < BB_BACKUP_MAX; b++) {
		const struct ipqi_part_info *p = NULL;

		/* By the profile's physical offset: names of failsafe pairs may be swapped. */
		for (unsigned i = 0; i < S.prof->layout_len; i++)
			if (!strcmp(S.prof->layout[i].name, *b))
				p = find_off(parts, n, S.prof->layout[i].offset);
		/* A third-party kernel may not show every partition: back up
		 * what it shows, but never without the ones that matter. */
		if (!p && relaxed() && !needed(*b))
			continue;
		if (!p || ipqi_open(p->idx, 0, &fl[m])) {
			set_result("backup", "missing", "打不开分区 %s，无法备份", *b);
			goto close;
		}
		e[m].part = &fl[m];
		e[m].role = "startup";
		snprintf(e[m].file, sizeof(e[m].file), "%06x_%s.bin", p->offset, *b);
		for (char *c = e[m].file; *c; c++)
			if (*c == ':')
				*c = '_';
		m++;
	}
	backup_path(path, sizeof(path));
	out = fopen(path, "wb");
	if (!out) {
		set_result("backup", "io", "无法创建备份文件");
		goto close;
	}
	ret = bb_backup_write(out, e, m, &S.backup);
	if (fclose(out) || ret) {
		unlink(path);
		set_result("backup", "io", "备份失败（读取出错或内存不足）");
		goto close;
	}
	out = fopen(path, "rb");
	ret = out ? bb_backup_verify(out, &S.backup) : -EIO;
	if (out)
		fclose(out);
	if (ret) {
		unlink(path);
		set_result("backup", "verify", "备份读回校验失败，请重试");
		goto close;
	}
	S.backup_ready = 1;
	set_result("backup", "ok", S.backup.unreadable_blocks ?
		   "备份已生成，但有读不出的块已用 0xFF 代替，详见其中的 manifest.json" :
		   "备份已生成，请下载保存");
close:
	for (unsigned i = 0; i < m; i++)
		fl[i].close(fl[i].ctx);
}

/* ---- install ---- */

static int write_copy(int j, const uint8_t *img, uint32_t img_size, int *skipped)
{
	struct bb_flash f;
	uint8_t *cur;
	int r;

	*skipped = 0;
	if ((r = ipqi_open(S.idx_appsbl[j], 1, &f)))
		return r;
	if (f.size != img_size) {
		f.close(f.ctx);
		return -EINVAL;
	}
	cur = malloc(f.size);
	r = cur ? bb_flash_read(&f, 0, cur, f.size) : -ENOMEM;
	if (!r && !memcmp(cur, img, f.size)) {
		*skipped = 1;
	} else if (cur) {
		r = 0;
		for (uint32_t b = 0; !r && b < f.size; b += f.erase_size)
			r = bb_flash_rewrite_boot_block(&f, b, img + b);
		/* Whole-partition read-back after the per-block checks. */
		if (!r)
			r = bb_flash_read(&f, 0, cur, f.size);
		if (!r && memcmp(cur, img, f.size))
			r = -EIO;
	}
	free(cur);
	f.close(f.ctx);
	return r;
}

static void do_install(void)
{
	struct ipqi_part_info parts[IPQI_MAX_PARTS];
	uint32_t img_size = 0, size1 = 0;
	int n, first, second, sk1, sk2, r;
	uint8_t *img;

	if (denied_unit()) {
		run_checks();
		set_result("install", "not_ready", "检测到不支持的原厂机型标记，拒绝写入");
		return;
	}
	if (!ready() || !S.prof || !S.payload || !S.payload_len || S.payload_for != S.prof) {
		set_result("install", "not_ready", "还有检查没通过，不能写入");
		return;
	}
	if (!S.backup_downloaded) {
		set_result("install", "no_backup", "请先下载备份");
		return;
	}
	n = ipqi_parts(parts, IPQI_MAX_PARTS);
	for (int i = 0; i < n; i++) {
		if (parts[i].idx == S.idx_appsbl[0])
			img_size = parts[i].size;
		if (S.idx_appsbl[1] >= 0 && parts[i].idx == S.idx_appsbl[1])
			size1 = parts[i].size;
	}
	if (!img_size || (S.idx_appsbl[1] >= 0 && (size1 != img_size || (S.active != 0 && S.active != 1)))) {
		set_result("install", "not_ready", "U-Boot 分区状态异常，不能写入");
		return;
	}
	img = image_for(img_size);
	if (!img) {
		set_result("install", "no_mem", "内存不足");
		return;
	}
	if (S.idx_appsbl[1] < 0) {
		r = write_copy(0, img, img_size, &sk1);
		free(img);
		if (r)
			set_result("install", "write", "U-Boot 写入失败（%s）。不要重启，先重试；还不行就用备份和 TTL 恢复",
				   strerror(-r));
		else
			set_result("install", "ok", sk1 ? "已经是这个版本，没有写入" : "写入并读回核对完成，可以重启");
		S.installed = !r;
		return;
	}
	first = !S.active;
	second = S.active;
	r = write_copy(first, img, img_size, &sk1);
	if (r) {
		free(img);
		set_result("install", "write_first",
			   "备用的那份 U-Boot 写入失败（%s）。正在用的那份没动，重启没有问题，可以重试",
			   strerror(-r));
		return;
	}
	r = write_copy(second, img, img_size, &sk2);
	free(img);
	if (r) {
		set_result("install", "write_second",
			   "正在用的那份 U-Boot 写入失败（%s）。另一份已是新 U-Boot。先不要重启，点重试",
			   strerror(-r));
		return;
	}
	S.installed = 1;
	set_result("install", "ok", sk1 && sk2 ? "两份都已经是这个版本，没有写入" :
		   "两份 U-Boot 都已写入并读回核对。重启后就是新 U-Boot，原厂系统照常启动");
}

/* ---- picking the model by hand ---- */

/* POST /api/force/<id>?confirm=<id>: only once automatic recognition has
 * failed, and the page makes the user type the model id. Everything after
 * the model check stays as strict as before. */
static void do_force(const char *arg)
{
	const char *q = strchr(arg, '?');
	size_t idlen = q ? (size_t)(q - arg) : strlen(arg);
	const struct ipqi_profile *pick = NULL;

	if (S.prof && !S.forced) {
		set_result("force", "recognised", "已经自动认出了机型，不需要手动选择");
		return;
	}
	if (S.installed) {
		set_result("force", "installed", "已经写入过了");
		return;
	}
	for (unsigned i = 0; i < ipqi_profiles_len; i++)
		if (strlen(ipqi_profiles[i].id) == idlen && !strncmp(ipqi_profiles[i].id, arg, idlen))
			pick = &ipqi_profiles[i];
	if (!pick) {
		set_result("force", "unknown", "没有这个机型");
		return;
	}
	if (!q || strncmp(q, "?confirm=", 9) || strcmp(q + 9, pick->id)) {
		set_result("force", "confirm", "请输入机型代号 %s 确认", pick->id);
		return;
	}
	S.forced = pick;
	S.backup_ready = S.backup_downloaded = 0;
	run_checks();
	if (S.c[C_MODEL].ok) {
		set_result("force", "ok", "已按手动选择的机型重新检查。强制安装，出了问题作者一概不负责");
		return;
	}
	/* Refused: back to the pick list, with the reason. */
	char why[sizeof(S.c[C_MODEL].detail)];

	snprintf(why, sizeof(why), "%s", S.c[C_MODEL].detail);
	S.forced = NULL;
	run_checks();
	set_result("force", "refused", "%s", why);
}

static void do_auto(void)
{
	S.forced = NULL;
	S.backup_ready = S.backup_downloaded = 0;
	run_checks();
	set_result("auto", "ok", "已取消手动选择，重新自动识别");
}

/* ---- HTTP ---- */

struct buf {
	char *p;
	size_t len, cap;
};

static void bprintf(struct buf *b, const char *fmt, ...)
{
	va_list ap;
	int n;

	for (;;) {
		va_start(ap, fmt);
		n = vsnprintf(b->p + b->len, b->cap - b->len, fmt, ap);
		va_end(ap);
		if (n < 0)
			return;
		if ((size_t)n < b->cap - b->len) {
			b->len += n;
			return;
		}
		b->cap = b->cap * 2 + n;
		b->p = realloc(b->p, b->cap);
		if (!b->p)
			exit(1);
	}
}

static void bstr(struct buf *b, const char *s)
{
	bprintf(b, "\"");
	for (; s && *s; s++) {
		unsigned char c = *s;

		if (c == '"' || c == '\\')
			bprintf(b, "\\%c", c);
		else if (c < 0x20)
			bprintf(b, "\\u%04x", c);
		else
			bprintf(b, "%c", c);
	}
	bprintf(b, "\"");
}

static int send_all(int fd, const void *p, size_t n)
{
	const char *c = p;

	while (n) {
		ssize_t w = write(fd, c, n);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return -1;
		c += w;
		n -= w;
	}
	return 0;
}

static void respond(int fd, int status, const char *type, const void *body, size_t len)
{
	char head[384];
	int n = snprintf(head, sizeof(head),
			 "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
			 "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
			 "Connection: close\r\n\r\n",
			 status, status == 200 ? "OK" : "Error", type, len);

	send_all(fd, head, n);
	send_all(fd, body, len);
}

static void state_json(struct buf *b)
{
	bprintf(b, "{\"version\":");
	bstr(b, ipqi_pkg_version());
	bprintf(b, ",\"sim\":%s,\"model\":", ipqi_sim() ? "true" : "false");
	if (S.prof) {
		bprintf(b, "{\"id\":");
		bstr(b, S.prof->id);
		bprintf(b, ",\"title\":");
		bstr(b, S.prof->title);
		bprintf(b, "}");
	} else {
		bprintf(b, "null");
	}
	bprintf(b, ",\"forced\":%s,\"models\":[", S.forced ? "true" : "false");
	for (unsigned i = 0; i < ipqi_profiles_len; i++) {
		bprintf(b, "%s{\"id\":", i ? "," : "");
		bstr(b, ipqi_profiles[i].id);
		bprintf(b, ",\"title\":");
		bstr(b, ipqi_profiles[i].title);
		bprintf(b, "}");
	}
	bprintf(b, "]");
	bprintf(b, ",\"checks\":[");
	for (int k = 0; k < C_COUNT; k++) {
		bprintf(b, "%s{\"label\":", k ? "," : "");
		bstr(b, check_label[k]);
		bprintf(b, ",\"ok\":%s,\"detail\":", S.c[k].ok ? "true" : "false");
		bstr(b, S.c[k].detail);
		bprintf(b, "}");
	}
	bprintf(b, "],\"ready\":%s,\"backup\":{\"ready\":%s,\"downloaded\":%s,\"bytes\":%llu,\"sha256\":",
		ready() ? "true" : "false", S.backup_ready ? "true" : "false",
		S.backup_downloaded ? "true" : "false", (unsigned long long)S.backup.bytes);
	bstr(b, S.backup_ready ? S.backup.sha256 : "");
	bprintf(b, "},\"installed\":%s,\"result\":{\"action\":", S.installed ? "true" : "false");
	bstr(b, S.action);
	bprintf(b, ",\"code\":");
	bstr(b, S.code);
	bprintf(b, ",\"message\":");
	bstr(b, S.message);
	bprintf(b, "}}\n");
}

static void serve_backup(int fd)
{
	char head[256], chunk[65536], path[512];
	FILE *f;
	size_t n;
	uint64_t sent = 0;
	int ok;

	backup_path(path, sizeof(path));
	f = S.backup_ready ? fopen(path, "rb") : NULL;
	if (!f) {
		respond(fd, 404, "text/plain", "no backup\n", 10);
		return;
	}
	n = snprintf(head, sizeof(head),
		     "HTTP/1.1 200 OK\r\nContent-Type: application/zip\r\nContent-Length: %llu\r\n"
		     "Content-Disposition: attachment; filename=\"%s-backup.zip\"\r\n"
		     "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
		     (unsigned long long)S.backup.bytes, S.prof ? S.prof->id : "ipqi");
	ok = !send_all(fd, head, n);
	while (ok && (n = fread(chunk, 1, sizeof(chunk), f)) > 0) {
		ok = !send_all(fd, chunk, n);
		if (ok)
			sent += n;
	}
	if (ok && !ferror(f) && sent == S.backup.bytes)
		S.backup_downloaded = 1;
	fclose(f);
}

static int handle(int fd)
{
	char req[8192], method[8], path[128];
	size_t got = 0;
	struct buf b = { malloc(8192), 0, 8192 };
	int post, quit = 0;

	while (got < sizeof(req) - 1) {
		ssize_t r = read(fd, req + got, sizeof(req) - 1 - got);

		if (r <= 0)
			break;
		got += r;
		req[got] = 0;
		if (strstr(req, "\r\n\r\n"))
			break;
	}
	req[got] = 0;
	if (!b.p || sscanf(req, "%7s %127s", method, path) != 2) {
		free(b.p);
		return 0;
	}
	post = !strcmp(method, "POST");
	/* A custom header: other web pages cannot send it without a CORS preflight. */
	if (post && !strcasestr(req, "\r\nX-IPQI: 1\r\n")) {
		respond(fd, 403, "text/plain", "forbidden\n", 10);
	} else if (!post && (!strcmp(path, "/") || !strcmp(path, "/index.html"))) {
		respond(fd, 200, "text/html; charset=utf-8", www_index_html, www_index_html_len);
	} else if (!post && !strcmp(path, "/backup.zip")) {
		serve_backup(fd);
	} else if (!post && !strcmp(path, "/api/state")) {
		state_json(&b);
		respond(fd, 200, "application/json; charset=utf-8", b.p, b.len);
	} else if (post && !strncmp(path, "/api/", 5)) {
		const char *api = path + 5;

		if (!strcmp(api, "backup"))
			do_backup();
		else if (!strncmp(api, "force/", 6))
			do_force(api + 6);
		else if (!strcmp(api, "auto"))
			do_auto();
		else if (!strcmp(api, "install"))
			do_install();
		else if (!strcmp(api, "recheck"))
			run_checks();
		else if (!strcmp(api, "reboot"))
			set_result("reboot", "ok", ipqi_sim() ? "（模拟）正在重启" : "正在重启");
		else if (!strcmp(api, "quit"))
			set_result("quit", "ok", "安装程序已退出，原厂系统没有被改动之外的任何东西");
		else
			api = NULL;
		if (!api) {
			respond(fd, 404, "text/plain", "not found\n", 10);
		} else {
			state_json(&b);
			respond(fd, 200, "application/json; charset=utf-8", b.p, b.len);
			quit = !strcmp(api, "quit") ? 1 : !strcmp(api, "reboot") ? 2 : 0;
		}
	} else {
		respond(fd, 404, "text/plain", "not found\n", 10);
	}
	free(b.p);
	return quit;
}

static int serve(int port)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_ANY) };
	int s, one = 1;

	signal(SIGPIPE, SIG_IGN);
	signal(SIGHUP, SIG_IGN);
	run_checks();
	a.sin_port = htons(port);
	s = socket(AF_INET, SOCK_STREAM, 0);
	/* The upload page's uhttpd may still be releasing the port. */
	for (int tries = 0; s >= 0; tries++) {
		setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
		if (!bind(s, (struct sockaddr *)&a, sizeof(a)) && !listen(s, 8))
			break;
		if (tries == 20) {
			perror("ipqi: listen");
			return 1;
		}
		sleep(1);
	}
	fprintf(stderr, "ipqi %s: listening on %d\n", ipqi_pkg_version(), port);
	for (;;) {
		int c = accept(s, NULL, NULL), q;
		struct timeval tv = { 10, 0 };

		if (c < 0)
			continue;
		setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		q = handle(c);
		close(c);
		if (q == 1)
			return 0;
		if (q == 2) {
			sync();
			sleep(1);
			if (!ipqi_sim())
				reboot(RB_AUTOBOOT);
			return 0;
		}
	}
}

int main(int argc, char **argv)
{
	int port = 8088, opt;

	if (argc < 2) {
		fprintf(stderr, "usage: %s serve [-p port] [-d dir] | check\n", argv[0]);
		return 2;
	}
	optind = 2;
	while ((opt = getopt(argc, argv, "p:d:")) != -1) {
		if (opt == 'p')
			port = atoi(optarg);
		else if (opt == 'd')
			S.dir = optarg;
		else
			return 2;
	}
	if (!strcmp(argv[1], "check")) {
		struct buf b = { malloc(8192), 0, 8192 };

		run_checks();
		state_json(&b);
		fwrite(b.p, 1, b.len, stdout);
		return ready() ? 0 : 1;
	}
	if (!strcmp(argv[1], "serve")) {
		mkdir(S.dir, 0700);
		return serve(port);
	}
	return 2;
}
