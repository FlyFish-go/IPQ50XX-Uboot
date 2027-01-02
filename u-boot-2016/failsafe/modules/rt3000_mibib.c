// SPDX-License-Identifier: GPL-2.0+
/* MIBIB (SBL partition table) image format. Each copy is one erase block:
 *   page 0  header  FE569FAC CD7F127A, version 4, age
 *   page 1  SMEM partition table 55EE73AA E35EBDDB, version 4, count,
 *           32 slots of {name[16], start, size, attr} blocks; unused slots zero
 *   page 2  user table AA7D1B9A 1F7D48BC, version 4, count, same names
 *   page 3  trailer 9D41BEA1 F1DED2EA, version 1, CRC-32 (MSB first, poly
 *           04C11DB7, init 0) over pages 0..2
 * Everything else in the block, and blocks 2 and 3, is 0xff.
 */
#include <rt3000_mibib.h>
#ifdef RT3_MIBIB_HOST_TEST
#include <string.h>
#else
#include <common.h>
#endif

#define HDR_MAGIC1 0xfe569facU
#define HDR_MAGIC2 0xcd7f127aU
#define SYS_MAGIC1 0x55ee73aaU
#define SYS_MAGIC2 0xe35ebddbU
#define USR_MAGIC1 0xaa7d1b9aU
#define USR_MAGIC2 0x1f7d48bcU
#define END_MAGIC1 0x9d41bea1U
#define END_MAGIC2 0xf1ded2eaU
#define TABLE_VERSION 4U
#define END_VERSION 1U
#define HDR_BYTES 16U
#define ENTRY_BYTES 28U
#define TABLE_SLOTS 32U
#define TABLE_BYTES (HDR_BYTES + TABLE_SLOTS * ENTRY_BYTES)
#define CRC_SPAN (3U * RT3_MIBIB_PAGE)

static rt3_mibib_u32 le32(const rt3_mibib_u8 *p)
{
	return (rt3_mibib_u32)p[0] | ((rt3_mibib_u32)p[1] << 8) |
	       ((rt3_mibib_u32)p[2] << 16) | ((rt3_mibib_u32)p[3] << 24);
}

static int all_bytes(const rt3_mibib_u8 *p, rt3_mibib_u32 n, rt3_mibib_u8 v)
{
	rt3_mibib_u32 i;

	for (i = 0; i < n; i++)
		if (p[i] != v)
			return 0;
	return 1;
}

static rt3_mibib_u32 crc32_msb(const rt3_mibib_u8 *p, rt3_mibib_u32 n)
{
	rt3_mibib_u32 crc = 0, i;
	int bit;

	for (i = 0; i < n; i++) {
		crc ^= (rt3_mibib_u32)p[i] << 24;
		for (bit = 0; bit < 8; bit++)
			crc = crc & 0x80000000U ? (crc << 1) ^ 0x04c11db7U : crc << 1;
	}
	return crc;
}

/* A table page: magics, version, 1..32 named entries, zeroed spare slots and
 * 0xff padding. Returns the entry count or 0. */
static rt3_mibib_u32 table_page(const rt3_mibib_u8 *p, rt3_mibib_u32 magic1,
				rt3_mibib_u32 magic2)
{
	rt3_mibib_u32 n, i;

	if (le32(p) != magic1 || le32(p + 4) != magic2 ||
	    le32(p + 8) != TABLE_VERSION)
		return 0;
	n = le32(p + 12);
	if (!n || n > TABLE_SLOTS)
		return 0;
	for (i = 0; i < n; i++) {
		const rt3_mibib_u8 *name = p + HDR_BYTES + i * ENTRY_BYTES;

		if (!name[0] || !memchr(name, 0, 16))
			return 0;
	}
	if (!all_bytes(p + HDR_BYTES + n * ENTRY_BYTES,
		       (TABLE_SLOTS - n) * ENTRY_BYTES, 0) ||
	    !all_bytes(p + TABLE_BYTES, RT3_MIBIB_PAGE - TABLE_BYTES, 0xff))
		return 0;
	return n;
}

int rt3_mibib_block_age(const rt3_mibib_u8 *b, rt3_mibib_u32 size,
			rt3_mibib_u32 *age)
{
	rt3_mibib_u32 n, i;

	if (!b || size < RT3_MIBIB_BLOCK || le32(b) != HDR_MAGIC1 ||
	    le32(b + 4) != HDR_MAGIC2 || le32(b + 8) != TABLE_VERSION ||
	    !all_bytes(b + HDR_BYTES, RT3_MIBIB_PAGE - HDR_BYTES, 0xff))
		return -1;
	n = table_page(b + RT3_MIBIB_PAGE, SYS_MAGIC1, SYS_MAGIC2);
	if (!n || table_page(b + 2 * RT3_MIBIB_PAGE, USR_MAGIC1, USR_MAGIC2) != n)
		return -1;
	for (i = 0; i < n; i++)
		if (memcmp(b + RT3_MIBIB_PAGE + HDR_BYTES + i * ENTRY_BYTES,
			   b + 2 * RT3_MIBIB_PAGE + HDR_BYTES + i * ENTRY_BYTES, 16))
			return -1;
	if (le32(b + CRC_SPAN) != END_MAGIC1 || le32(b + CRC_SPAN + 4) != END_MAGIC2 ||
	    le32(b + CRC_SPAN + 8) != END_VERSION ||
	    le32(b + CRC_SPAN + 12) != crc32_msb(b, CRC_SPAN) ||
	    !all_bytes(b + CRC_SPAN + HDR_BYTES, RT3_MIBIB_PAGE - HDR_BYTES, 0xff) ||
	    !all_bytes(b + 4 * RT3_MIBIB_PAGE, RT3_MIBIB_BLOCK - 4 * RT3_MIBIB_PAGE, 0xff))
		return -1;
	if (age)
		*age = le32(b + 12);
	return 0;
}

int rt3_mibib_check_sized(const rt3_mibib_u8 *image, rt3_mibib_u32 size,
		    rt3_mibib_u32 ages[RT3_MIBIB_COPIES])
{
	rt3_mibib_u32 age[RT3_MIBIB_COPIES], c;

	if (!image || size < RT3_MIBIB_SIZE ||
	    size % RT3_MIBIB_BLOCK)
		return -1;
	for (c = 0; c < RT3_MIBIB_COPIES; c++)
		if (rt3_mibib_block_age(image + c * RT3_MIBIB_BLOCK,
					RT3_MIBIB_BLOCK, &age[c]))
			return -1;
	/* Both copies describe the same layout; only the age differs. */
	if (age[0] == age[1] ||
	    memcmp(image + RT3_MIBIB_PAGE, image + RT3_MIBIB_BLOCK + RT3_MIBIB_PAGE,
		   2 * RT3_MIBIB_PAGE) ||
	    !all_bytes(image + RT3_MIBIB_COPIES * RT3_MIBIB_BLOCK,
		       size - RT3_MIBIB_COPIES * RT3_MIBIB_BLOCK, 0xff))
		return -1;
	if (ages)
		for (c = 0; c < RT3_MIBIB_COPIES; c++)
			ages[c] = age[c];
	return 0;
}

int rt3_mibib_check(const rt3_mibib_u8 *image, rt3_mibib_u32 size,
		   rt3_mibib_u32 ages[RT3_MIBIB_COPIES])
{
	return size == RT3_MIBIB_SIZE ? rt3_mibib_check_sized(image, size, ages) : -1;
}

#include <mibib_presets.h>

static void put_le32(rt3_mibib_u8 *p, rt3_mibib_u32 value)
{
	unsigned int i;

	for (i = 0; i < 4; i++)
		p[i] = value >> (8 * i);
}

static void write_header(rt3_mibib_u8 *out, rt3_mibib_u32 magic1,
			 rt3_mibib_u32 magic2, rt3_mibib_u32 version,
			 rt3_mibib_u32 value)
{
	put_le32(out, magic1);
	put_le32(out + 4, magic2);
	put_le32(out + 8, version);
	put_le32(out + 12, value);
}

static void write_table(rt3_mibib_u8 *out, const struct mibib_preset_part *parts,
			unsigned int count, int user)
{
	unsigned int i;

	write_header(out, user ? USR_MAGIC1 : SYS_MAGIC1,
		     user ? USR_MAGIC2 : SYS_MAGIC2, TABLE_VERSION, count);
	memset(out + HDR_BYTES, 0, TABLE_BYTES - HDR_BYTES);
	for (i = 0; i < count; i++) {
		rt3_mibib_u8 *entry = out + HDR_BYTES + i * ENTRY_BYTES;

		memcpy(entry, parts[i].name, sizeof(parts[i].name));
		put_le32(entry + 16, user ? parts[i].user_kib : parts[i].start);
		put_le32(entry + 20, user ? parts[i].spare_kib : parts[i].blocks);
		put_le32(entry + 24, user ? 0xff00ffffU : 0x0000ffffU);
	}
}

void mibib_build_copy(rt3_mibib_u8 *out, const struct mibib_preset_part *parts,
		     unsigned int count, rt3_mibib_u32 age)
{
	memset(out, 0xff, MIBIB_COPY_BYTES);
	write_header(out, HDR_MAGIC1, HDR_MAGIC2, TABLE_VERSION, age);
	write_table(out + RT3_MIBIB_PAGE, parts, count, 0);
	write_table(out + 2 * RT3_MIBIB_PAGE, parts, count, 1);
	write_header(out + CRC_SPAN, END_MAGIC1, END_MAGIC2, END_VERSION,
		     crc32_msb(out, CRC_SPAN));
}

static const rt3_mibib_u8 *entry_at(const rt3_mibib_u8 *table, unsigned int i)
{
	return table + HDR_BYTES + i * ENTRY_BYTES;
}

static const rt3_mibib_u8 *find_entry(const rt3_mibib_u8 *table, const char *name)
{
	unsigned int i;

	for (i = 0; i < le32(table + 12); i++) {
		const rt3_mibib_u8 *entry = entry_at(table, i);

		if (!strncmp((const char *)entry, name, 16))
			return entry;
	}
	return NULL;
}

static int is_rootfs(const rt3_mibib_u8 *entry)
{
	const char *name = (const char *)entry;

	return !strcmp(name, "rootfs") || !strcmp(name, "rootfs_1");
}

static int extents_ok(const rt3_mibib_u8 *table, rt3_mibib_u32 limit)
{
	unsigned int i, j;
	rt3_mibib_u32 count = le32(table + 12);

	if (le32(table) != SYS_MAGIC1 || le32(table + 4) != SYS_MAGIC2 ||
	    le32(table + 8) != TABLE_VERSION || !count || count > TABLE_SLOTS)
		return 0;

	for (i = 0; i < count; i++) {
		const rt3_mibib_u8 *entry = entry_at(table, i);
		rt3_mibib_u32 start = le32(entry + 16), blocks = le32(entry + 20);

		if (!entry[0] || !memchr(entry, 0, 16) ||
		    !blocks || start >= limit || blocks > limit - start)
			return 0;
		for (j = 0; j < i; j++) {
			const rt3_mibib_u8 *other = entry_at(table, j);
			rt3_mibib_u32 other_start = le32(other + 16);

			if (!strncmp((const char *)entry, (const char *)other, 16) ||
			    (start < other_start + le32(other + 20) && other_start < start + blocks))
				return 0;
		}
	}
	return 1;
}

int mibib_nand_check(const rt3_mibib_u8 *image, rt3_mibib_u32 size,
		    rt3_mibib_u32 nand_blocks)
{
	const rt3_mibib_u8 *system, *user;
	unsigned int i;

	if (rt3_mibib_check_sized(image, size, NULL))
		return -1;
	system = image + RT3_MIBIB_PAGE;
	user = system + RT3_MIBIB_PAGE;
	if (!extents_ok(system, nand_blocks))
		return -1;
	for (i = 0; i < le32(system + 12); i++) {
		const rt3_mibib_u8 *entry = entry_at(user, i);
		unsigned long long total = (unsigned long long)le32(entry + 16) + le32(entry + 20);
		unsigned long long span = (unsigned long long)le32(entry_at(system, i) + 20) *
					  (RT3_MIBIB_BLOCK / 1024);

		if (!le32(entry + 16) || total > span)
			return -1;
	}
	return 0;
}

static rt3_mibib_u32 rootfs_base(const rt3_mibib_u8 *table)
{
	const rt3_mibib_u8 *primary = find_entry(table, "rootfs");
	const rt3_mibib_u8 *secondary = find_entry(table, "rootfs_1");
	rt3_mibib_u32 start;

	if (!primary)
		return ~(rt3_mibib_u32)0;
	start = le32(primary + 16);
	if (secondary && le32(secondary + 16) < start)
		start = le32(secondary + 16);
	return start;
}

static rt3_mibib_u32 rootfs_end(const rt3_mibib_u8 *table)
{
	const rt3_mibib_u8 *primary = find_entry(table, "rootfs");
	const rt3_mibib_u8 *secondary = find_entry(table, "rootfs_1");
	rt3_mibib_u32 end;

	if (!primary)
		return 0;
	end = le32(primary + 16) + le32(primary + 20);
	if (secondary) {
		rt3_mibib_u32 alt = le32(secondary + 16) + le32(secondary + 20);

		if (alt > end)
			end = alt;
	}
	return end;
}

/* Expected physical flash start for a non-rootfs entry in live SMEM.
 * When SBL booted a backup copy of a 0:* / 0:*_1 boot pair, SMEM swaps the two
 * names (placing the base name at the higher offset). The MIBIB on flash must
 * always keep the base name at the lower offset and _1 at the higher offset. */
static rt3_mibib_u32 live_physical_start(const rt3_mibib_u8 *live,
					 const rt3_mibib_u8 *entry)
{
	char peer_name[16];
	const rt3_mibib_u8 *peer;
	const char *name = (const char *)entry;
	size_t len = strlen(name);
	rt3_mibib_u32 start = le32(entry + 16), peer_start;
	int is_backup;

	if (strncmp(name, "0:", 2) || len < 3)
		return start;
	is_backup = len > 2 && !strcmp(name + len - 2, "_1");
	if (is_backup) {
		memcpy(peer_name, name, len - 2);
		peer_name[len - 2] = '\0';
	} else {
		if (len + 2 >= sizeof(peer_name))
			return start;
		memcpy(peer_name, name, len);
		peer_name[len] = '_';
		peer_name[len + 1] = '1';
		peer_name[len + 2] = '\0';
	}
	peer = find_entry(live, peer_name);
	if (!peer || le32(peer + 20) != le32(entry + 20) ||
	    le32(peer + 24) != le32(entry + 24))
		return start;
	peer_start = le32(peer + 16);
	if (is_backup)
		return start < peer_start ? peer_start : start;
	return start > peer_start ? peer_start : start;
}

#if CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_VS010
/* Accept only known layouts in BOTH directions. XL reclaims plugins. */
static int vs_known(const rt3_mibib_u8 *sys, const rt3_mibib_u8 *usr)
{
	const struct mibib_preset_part *parts;
	unsigned int preset, n, i;

	for (preset = MIBIB_PRESET_DUAL; preset <= MIBIB_PRESET_XL; preset++) {
		parts = mibib_preset_parts(MIBIB_PROFILE_VS010, preset, &n);
		if (!parts || n != le32(sys + 12))
			continue;
		for (i = 0; i < n; i++) {
			const rt3_mibib_u8 *e = entry_at(sys, i);
			if (memcmp(e, parts[i].name, 16) ||
			    le32(e + 16) != parts[i].start ||
			    le32(e + 20) != parts[i].blocks || le32(e + 24) != 0xffff)
				break;
			if (usr) {
				e = entry_at(usr, i);
				if (le32(e + 16) != parts[i].user_kib ||
				    le32(e + 20) != parts[i].spare_kib ||
				    le32(e + 24) != 0xff00ffffU)
					break;
			}
		}
		if (i == n)
			return 1;
	}
	return 0;
}
#endif

int mibib_nand_check_layout(const rt3_mibib_u8 *image, rt3_mibib_u32 size,
			   const rt3_mibib_u8 *live, rt3_mibib_u32 nand_blocks)
{
	const rt3_mibib_u8 *candidate, *active_rootfs, *active_backup;
	const rt3_mibib_u8 *cand_rootfs, *mibib;
	rt3_mibib_u32 start, end;
	unsigned int i, fixed = 0;

	if (mibib_nand_check(image, size, nand_blocks) ||
	    !live || !extents_ok(live, nand_blocks))
		return -1;
	candidate = image + RT3_MIBIB_PAGE;
#if CONFIG_FAILSAFE_MIBIB_PROFILE == MIBIB_PROFILE_VS010
	/* XL alone changes the plugins boundary. Require an exact candidate
	 * and a recognized live table, including SBL-swapped boot pairs. */
	if (size != RT3_MIBIB_SIZE || nand_blocks != 1024 ||
	    mibib_live_matches_profile(MIBIB_PROFILE_VS010, live, nand_blocks) ||
	    !vs_known(candidate, candidate + RT3_MIBIB_PAGE))
		return -1;
	if (!find_entry(live, "plugins") || !find_entry(candidate, "plugins"))
		return 0;
#endif
	active_rootfs = find_entry(live, "rootfs");
	active_backup = find_entry(live, "rootfs_1");
	cand_rootfs = find_entry(candidate, "rootfs");
	mibib = find_entry(live, "0:MIBIB");
	if (!active_rootfs || !cand_rootfs || !mibib ||
	    le32(mibib + 20) != size / RT3_MIBIB_BLOCK)
		return -1;
	start = rootfs_base(live);
	end = rootfs_end(live);
	if (rootfs_base(candidate) != start ||
	    le32(cand_rootfs + 16) != start || end <= start)
		return -1;

	for (i = 0; i < le32(live + 12); i++) {
		const rt3_mibib_u8 *entry = entry_at(live, i);
		const rt3_mibib_u8 *match;
		rt3_mibib_u32 phys_start;

		if (is_rootfs(entry))
			continue;
		match = find_entry(candidate, (const char *)entry);
		phys_start = live_physical_start(live, entry);
		if (!match || le32(match + 16) != phys_start ||
		    memcmp(entry + 20, match + 20, 8))
			return -1;
		if (phys_start > start && phys_start < end)
			end = phys_start;
		fixed++;
	}

	/* The candidate may only add or remove rootfs_1 within the live rootfs
	 * span. Every non-rootfs partition, including OEM data after the slots
	 * and any trailing NAND reserve, must remain untouched. */
	for (i = 0; i < le32(candidate + 12); i++) {
		const rt3_mibib_u8 *entry = entry_at(candidate, i);
		rt3_mibib_u32 attr = le32(entry + 24);

		if (!is_rootfs(entry)) {
			if (!fixed)
				return -1;
			fixed--;
		} else if (le32(entry + 16) + le32(entry + 20) > end ||
			   (attr != le32(active_rootfs + 24) &&
			    (!active_backup || attr != le32(active_backup + 24)))) {
			return -1;
		}
	}
	return fixed ? -1 : 0;
}

int mibib_live_matches_parts(const struct mibib_preset_part *parts,
			     unsigned int count, const rt3_mibib_u8 *live,
			     rt3_mibib_u32 nand_blocks)
{
	const struct mibib_preset_part *p_root = NULL, *p_alt = NULL;
	const rt3_mibib_u8 *l_root, *l_alt;
	unsigned int i;

	if (!parts || !count || !live || !extents_ok(live, nand_blocks) ||
	    le32(live + 12) != count)
		return -1;

	for (i = 0; i < count; i++) {
		const rt3_mibib_u8 *entry;

		if (!strcmp(parts[i].name, "rootfs")) {
			p_root = &parts[i];
			continue;
		}
		if (!strcmp(parts[i].name, "rootfs_1")) {
			p_alt = &parts[i];
			continue;
		}
		entry = find_entry(live, parts[i].name);
		if (!entry || live_physical_start(live, entry) != parts[i].start ||
		    le32(entry + 20) != parts[i].blocks)
			return -1;
	}

	l_root = find_entry(live, "rootfs");
	l_alt = find_entry(live, "rootfs_1");
	if (!p_root || !l_root)
		return -1;
	if (!p_alt) {
		if (l_alt || le32(l_root + 16) != p_root->start ||
		    le32(l_root + 20) != p_root->blocks)
			return -1;
		return 0;
	}
	if (!l_alt)
		return -1;
	if (le32(l_root + 16) == p_root->start && le32(l_root + 20) == p_root->blocks &&
	    le32(l_alt + 16) == p_alt->start && le32(l_alt + 20) == p_alt->blocks)
		return 0;
	/* SBL swaps rootfs and rootfs_1 in SMEM when booted from slot 1. */
	if (le32(l_root + 16) == p_alt->start && le32(l_root + 20) == p_alt->blocks &&
	    le32(l_alt + 16) == p_root->start && le32(l_alt + 20) == p_root->blocks)
		return 0;
	return -1;
}
