/* SPDX-License-Identifier: GPL-2.0+ */
#ifndef __NX30_D_QPIC_WINDOW_CORE_H__
#define __NX30_D_QPIC_WINDOW_CORE_H__
#ifdef NX30_D_WINDOW_HOST_TEST
#include <stdint.h>
typedef uint64_t nx30_d_core_u64;
#else
#include <linux/types.h>
typedef u64 nx30_d_core_u64;
#endif
struct nx30_d_qpic_window_core {
 const void *mtd;
 nx30_d_core_u64 start, end;
 unsigned int ecc_bits;
 int open;
};
/* C8:41 and other parts exist with both QPIC ECC4 and ECC8 on HW-D (H3C
 * moved them to ECC8 from R005); the window follows the running mode. */
static inline int nx30_d_qpic_ecc_supported(unsigned int ecc_bits)
{
 return ecc_bits==4 || ecc_bits==8;
}
static inline int nx30_d_qpic_extent_allowed(nx30_d_core_u64 offset,
                                              nx30_d_core_u64 size)
{
 return (offset==0x00900000ULL && size==0x02800000ULL) ||
        (offset==0x03100000ULL && size==0x02800000ULL) ||
        /* PTABLE single layout: one 80 MiB rootfs replaces both slots. */
        (offset==0x00900000ULL && size==0x05000000ULL) ||
        (offset==0x00480000ULL && size==0x00040000ULL) ||
        (offset==0x00100000ULL && size==0x00040000ULL) ||
        (offset==0x00140000ULL && size==0x00040000ULL) ||
        (offset==0x00640000ULL && size==0x00140000ULL)
#ifdef CONFIG_TARGET_IPQ5018_H3C_HW_D
        || (offset==0x00480000ULL && size==0x00080000ULL)
        || (offset==0x00780000ULL && size==0x00100000ULL)
        || (offset==0x00400000ULL && size==0x00040000ULL)
        || (offset==0x00440000ULL && size==0x00040000ULL)
        || (offset==0x00500000ULL && size==0x00140000ULL)
        || (offset==0x00080000ULL && size==0x00080000ULL)
        || (offset==0x05900000ULL && size==0x00600000ULL)
        || (offset==0x05f00000ULL && size==0x00600000ULL)
        || (offset==0x06500000ULL && size==0x00100000ULL)
        || (offset==0x06600000ULL && size==0x01700000ULL)
#endif
        ;
}
/* XL single rootfs (0x00900000..0x07d00000) spans the OEM data area and is
 * only accepted when the caller has verified a live XL rootfs layout. */
static inline int nx30_d_qpic_xl_extent(nx30_d_core_u64 offset,
                                        nx30_d_core_u64 size)
{
#ifdef CONFIG_TARGET_IPQ5018_H3C_HW_D
 return offset==0x00900000ULL && size==0x07400000ULL;
#else
 (void)offset; (void)size;
 return 0;
#endif
}
static inline int nx30_d_qpic_window_core_open_ex(
 struct nx30_d_qpic_window_core *w, const void *mtd, int profile_valid,
 int xl_rootfs_valid, unsigned int ecc_bits,
 nx30_d_core_u64 offset, nx30_d_core_u64 size)
{
 int ok = nx30_d_qpic_extent_allowed(offset,size) ||
          (xl_rootfs_valid && nx30_d_qpic_xl_extent(offset,size));
 if (!w || w->open || !mtd || !profile_valid ||
     !nx30_d_qpic_ecc_supported(ecc_bits) || !ok ||
     offset>(nx30_d_core_u64)-1-size) return -1;
 w->mtd=mtd; w->start=offset; w->end=offset+size; w->ecc_bits=ecc_bits;
 w->open=1;
 return 0;
}
static inline int nx30_d_qpic_window_core_open(
 struct nx30_d_qpic_window_core *w, const void *mtd, int profile_valid,
 unsigned int ecc_bits, nx30_d_core_u64 offset, nx30_d_core_u64 size)
{
 return nx30_d_qpic_window_core_open_ex(w,mtd,profile_valid,0,ecc_bits,
                                        offset,size);
}
static inline void nx30_d_qpic_window_core_close(
 struct nx30_d_qpic_window_core *w)
{
 if (w) { w->mtd=0; w->start=0; w->end=0; w->ecc_bits=0; w->open=0; }
}
static inline int nx30_d_qpic_window_core_allows(
 const struct nx30_d_qpic_window_core *w, const void *mtd,
 nx30_d_core_u64 offset, nx30_d_core_u64 size, unsigned int ecc_bits)
{
 return w && w->open && w->mtd && w->mtd==mtd && size &&
        ecc_bits==w->ecc_bits &&
        offset>=w->start && offset<=w->end && size<=w->end-offset;
}
#endif
