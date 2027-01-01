#define NX30_D_WINDOW_HOST_TEST
#include <assert.h>
#include <nx30_d_qpic_window_core.h>
int main(void)
{
 struct nx30_d_qpic_window_core w={0}; int mtd_a, mtd_b;
 assert(nx30_d_qpic_extent_allowed(0x00900000,0x02800000));
 assert(nx30_d_qpic_extent_allowed(0x03100000,0x02800000));
 assert(nx30_d_qpic_extent_allowed(0x00900000,0x05000000));
 assert(!nx30_d_qpic_extent_allowed(0x03100000,0x05000000));
 assert(!nx30_d_qpic_extent_allowed(0x00900000,0x05020000));
 assert(nx30_d_qpic_extent_allowed(0x00480000,0x00040000));
 assert(nx30_d_qpic_extent_allowed(0x00100000,0x00040000));
 assert(nx30_d_qpic_extent_allowed(0x00140000,0x00040000));
 assert(nx30_d_qpic_extent_allowed(0x00640000,0x00140000));
#ifdef CONFIG_TARGET_IPQ5018_H3C_HW_D
 assert(nx30_d_qpic_extent_allowed(0x00500000,0x00140000));
 assert(nx30_d_qpic_extent_allowed(0x00780000,0x00100000));
#else
 assert(!nx30_d_qpic_extent_allowed(0x00500000,0x00140000));
 assert(!nx30_d_qpic_extent_allowed(0x00780000,0x00100000));
#endif
 assert(nx30_d_qpic_window_core_open(&w,&mtd_a,0,4,0x00900000,0x02800000)!=0);
 assert(!w.open);
 assert(nx30_d_qpic_window_core_open(&w,&mtd_a,1,6,0x00900000,0x02800000)!=0);
 assert(!w.open);
 /* ECC8 units (C8:41 after R005): the window binds to the ECC it was opened with. */
 assert(nx30_d_qpic_window_core_open(&w,&mtd_a,1,8,0x00900000,0x02800000)==0);
 assert(nx30_d_qpic_window_core_allows(&w,&mtd_a,0x00900000,0x800,8));
 assert(!nx30_d_qpic_window_core_allows(&w,&mtd_a,0x00900000,0x800,4));
 nx30_d_qpic_window_core_close(&w);
 assert(!nx30_d_qpic_window_core_allows(&w,&mtd_a,0x00900000,0x800,8));
 assert(nx30_d_qpic_window_core_open(&w,&mtd_a,1,4,0x00900000,0x02800000)==0);
 /* A data page write and a block erase inside the opened A-slot aperture pass. */
 assert(nx30_d_qpic_window_core_allows(&w,&mtd_a,0x00900000,0x800,4));
 assert(nx30_d_qpic_window_core_allows(&w,&mtd_a,0x00920000,0x20000,4));
 assert(!nx30_d_qpic_window_core_allows(&w,&mtd_b,0x00900000,0x800,4));
 assert(!nx30_d_qpic_window_core_allows(&w,&mtd_a,0x008ff800,0x800,4));
 assert(!nx30_d_qpic_window_core_allows(&w,&mtd_a,0x00900000,0x800,8));
 assert(nx30_d_qpic_window_core_open(&w,&mtd_a,1,4,0x00640000,0x00140000)!=0);
 nx30_d_qpic_window_core_close(&w);
 assert(!nx30_d_qpic_window_core_allows(&w,&mtd_a,0x00900000,0x800,4));
 assert(nx30_d_qpic_window_core_open(&w,&mtd_a,1,4,0x00640000,0x00140000)==0);
 assert(nx30_d_qpic_window_core_allows(&w,&mtd_a,0x00640000,0x20000,4));
 nx30_d_qpic_window_core_close(&w);
 /* XL 0x00900000+0x07400000 is never unconditionally allowed, and only opens
  * on HW-D when xl_rootfs_valid=1 with strict [0x00900000, 0x07d00000) bounds. */
 assert(!nx30_d_qpic_extent_allowed(0x00900000,0x07400000));
 assert(nx30_d_qpic_window_core_open(&w,&mtd_a,1,4,0x00900000,0x07400000)!=0);
 assert(nx30_d_qpic_window_core_open_ex(&w,&mtd_a,1,0,4,0x00900000,0x07400000)!=0);
 assert(!w.open);
#ifdef CONFIG_TARGET_IPQ5018_H3C_HW_D
 assert(nx30_d_qpic_xl_extent(0x00900000,0x07400000));
 assert(!nx30_d_qpic_xl_extent(0x00900000,0x07420000));
 assert(!nx30_d_qpic_xl_extent(0x00920000,0x07400000));
 assert(!nx30_d_qpic_xl_extent(0x00900000,0x073e0000));
 assert(nx30_d_qpic_window_core_open_ex(&w,&mtd_a,1,1,4,0x00900000,0x07420000)!=0);
 assert(nx30_d_qpic_window_core_open_ex(&w,&mtd_a,1,1,4,0x00900000,0x07400000)==0);
 assert(nx30_d_qpic_window_core_allows(&w,&mtd_a,0x00900000,0x800,4));
 assert(nx30_d_qpic_window_core_allows(&w,&mtd_a,0x07cff800,0x800,4));
 assert(!nx30_d_qpic_window_core_allows(&w,&mtd_a,0x008ff800,0x800,4));
 assert(!nx30_d_qpic_window_core_allows(&w,&mtd_a,0x07d00000,0x800,4));
 assert(!nx30_d_qpic_window_core_allows(&w,&mtd_a,0x07cff800,0x1000,4));
 assert(!nx30_d_qpic_window_core_allows(&w,&mtd_a,0x00900000,0x800,8));
 nx30_d_qpic_window_core_close(&w);
#else
 assert(!nx30_d_qpic_xl_extent(0x00900000,0x07400000));
 assert(nx30_d_qpic_window_core_open_ex(&w,&mtd_a,1,1,4,0x00900000,0x07400000)!=0);
 assert(!w.open);
#endif
 return 0;
}
