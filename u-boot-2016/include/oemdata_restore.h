/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Restore of the four H3C OEM data partitions from a flash backup.
 *
 * pdt_data, pdt_data_1, exp and plugin sit at fixed places of the OEM table
 * that every RT3000-family unit shares. In the OEM and the 80 MiB layouts
 * they are named SMEM partitions; in the extra-large single layout they are
 * the tail of the one big rootfs, so a restore (before switching back to
 * the OEM table) writes into that rootfs extent.
 *
 * The file is chosen by name: the flash backup page names its download
 * smem_<partition>.bin. Pure logic; the caller reads the layout and does the
 * flash work.
 */
#ifndef OEMDATA_RESTORE_H
#define OEMDATA_RESTORE_H

#ifdef __UBOOT__
#include <common.h>
#else
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#endif
#include <h3c_layout_profile.h>

struct oemdata_part {
	const char *name;
	uint64_t off, size;
};

/* The model's OEM data extents (h3c_layout_profile.h). */
static const struct oemdata_part oemdata_parts[] = {
	H3C_LAYOUT_SUFFIX_PARTS
};
#define OEMDATA_NPARTS	(sizeof(oemdata_parts) / sizeof(oemdata_parts[0]))

/* rootfs of the extra-large single layout: 0x900000 .. 0x7d00000 (NX30
 * family only; a model without it has size 0, which no rootfs matches). */
#define OEMDATA_XL_ROOTFS_OFF	0x00900000ULL
#define OEMDATA_XL_ROOTFS_SIZE	H3C_LAYOUT_SINGLE_XL_SIZE

/* Exact OEM data partition name ("pdt_data", "pdt_data_1", "exp", ...). */
static inline const struct oemdata_part *oemdata_find_name(const char *name)
{
	size_t i;

	if (!name || !name[0])
		return NULL;
	for (i = 0; i < OEMDATA_NPARTS; i++)
		if (!strcmp(oemdata_parts[i].name, name))
			return &oemdata_parts[i];
	return NULL;
}

/* "<dir>/smem_pdt_data.bin", "pdt_data.2.bin", ...; anything else is NULL. */
static inline const struct oemdata_part *oemdata_find(const char *filename)
{
	const char *b = filename, *p, *dot;
	size_t n, len, i;

	if (!filename)
		return NULL;
	for (p = filename; *p; p++)
		if (*p == '/' || *p == '\\')
			b = p + 1;
	if (!strncmp(b, "smem_", 5))
		b += 5;
	len = strlen(b);
	if (len < 5 || strcmp(b + len - 4, ".bin"))
		return NULL;
	dot = strchr(b, '.');
	n = dot - b;
	for (i = 0; i < OEMDATA_NPARTS; i++)
		if (strlen(oemdata_parts[i].name) == n &&
		    !memcmp(oemdata_parts[i].name, b, n))
			return &oemdata_parts[i];
	return NULL;
}

/*
 * The restore erases the whole extent, so only a backup of the whole
 * partition may be written back: the full extent (a raw dump), or its good
 * blocks (the backup page skips bad blocks). good = the good-block bytes of
 * the extent on this unit now.
 */
static inline int oemdata_size_ok(const struct oemdata_part *p, uint64_t size,
				  uint64_t good)
{
	return p && size && size <= p->size &&
	       (size == p->size || size == good);
}

struct oemdata_smem {
	int have;		/* the SMEM table has this entry */
	uint64_t off, size;
};

struct oemdata_window {
	const char *name;	/* OEM data partition name (exact target) */
	uint64_t off, size;	/* exact OEM data partition byte extent */
	int xl;			/* 1 when matched inside the XL single rootfs */
};

#define OEMDATA_OK	0
#define OEMDATA_EXDEV	(-18)	/* layout does not hold this partition */

/*
 * Where may p be written? named = the SMEM entry called p->name, rootfs =
 * the SMEM entry "rootfs", single = the layout is one rootfs (not dual).
 * A named entry must be exactly the OEM extent. Without it the only
 * accepted place is the exact XL rootfs, which contains the OEM extent.
 * In both cases the returned write window is bounded strictly to p's own
 * OEM extent (never the whole XL rootfs).
 */
static inline int oemdata_window(const struct oemdata_part *p,
				 const struct oemdata_smem *named,
				 const struct oemdata_smem *rootfs, int single,
				 struct oemdata_window *w)
{
	if (!p || !named || !rootfs || !w)
		return OEMDATA_EXDEV;
	if (named->have) {
		if (named->off != p->off || named->size != p->size)
			return OEMDATA_EXDEV;
		w->name = p->name;
		w->off = p->off;
		w->size = p->size;
		w->xl = 0;
		return OEMDATA_OK;
	}
	if (!single || !OEMDATA_XL_ROOTFS_SIZE || !rootfs->have ||
	    rootfs->off != OEMDATA_XL_ROOTFS_OFF ||
	    rootfs->size != OEMDATA_XL_ROOTFS_SIZE ||
	    p->off < rootfs->off || p->size > rootfs->size ||
	    p->off - rootfs->off > rootfs->size - p->size)
		return OEMDATA_EXDEV;
	w->name = p->name;
	w->off = p->off;
	w->size = p->size;
	w->xl = 1;
	return OEMDATA_OK;
}

#endif /* OEMDATA_RESTORE_H */
