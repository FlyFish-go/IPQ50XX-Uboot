/* Host test for include/oemdata_restore.h (NX30 default and NX54 profile) */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <oemdata_restore.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static const struct oemdata_smem none = { 0, 0, 0 };

int main(void)
{
	const struct oemdata_part *p;
	struct oemdata_window w;
	struct oemdata_smem named, root;
	size_t i;

	/* file names: the backup page's smem_<name>.bin and plain <name>.bin */
	CHECK((p = oemdata_find("smem_pdt_data.bin")) && !strcmp(p->name, "pdt_data"));
	CHECK((p = oemdata_find("smem_pdt_data_1.bin")) && !strcmp(p->name, "pdt_data_1"));
	CHECK((p = oemdata_find("exp.bin")) && !strcmp(p->name, "exp"));
	CHECK((p = oemdata_find("/tmp/x/pdt_data.2.bin")) && !strcmp(p->name, "pdt_data"));
#ifdef CONFIG_H3C_LAYOUT_NX54
	CHECK(OEMDATA_NPARTS == 3U);
	CHECK(!oemdata_find("C:\\backup\\plugin.bin"));
	CHECK(!oemdata_find("smem_plugin.bin"));
	CHECK(!oemdata_find_name("plugin"));
#else
	CHECK(OEMDATA_NPARTS == 4U);
	CHECK((p = oemdata_find("C:\\backup\\plugin.bin")) && !strcmp(p->name, "plugin"));
	CHECK((p = oemdata_find_name("plugin")) && p->off == 0x06600000ULL && p->size == 0x01700000ULL);
#endif
	CHECK(!oemdata_find(NULL));
	CHECK(!oemdata_find(""));
	CHECK(!oemdata_find("pdt_data"));		/* no extension */
	CHECK(!oemdata_find("pdt_data.img"));
	CHECK(!oemdata_find("pdt_data.bin.exe"));
	CHECK(!oemdata_find("pdt.bin"));
	CHECK(!oemdata_find("pdt_data_2.bin"));
	CHECK(!oemdata_find("pdt_data1.bin"));
	CHECK(!oemdata_find("raw_pdt_data.bin"));	/* raw: backups are not partitions */
	CHECK(!oemdata_find("smem_rootfs.bin"));
	CHECK(!oemdata_find("smem_exp_old.bin"));
	CHECK(!oemdata_find("smem_.bin"));
	CHECK(!oemdata_find(".bin"));
	CHECK(!oemdata_find("smem_exp/.bin"));

	/* exact partition name lookup used by QPIC OEM write window */
	CHECK(!oemdata_find_name(NULL));
	CHECK(!oemdata_find_name(""));
	CHECK(!oemdata_find_name("rootfs"));
	CHECK(!oemdata_find_name("rootfs_1"));
	CHECK(!oemdata_find_name("0:SBL1"));
	CHECK(!oemdata_find_name("0:ART"));
	CHECK(!oemdata_find_name("smem_pdt_data.bin"));
	CHECK(!oemdata_find_name("pdt_data.bin"));
	for (i = 0; i < OEMDATA_NPARTS; i++) {
		char f[64];
		snprintf(f, sizeof(f), "smem_%s.bin", oemdata_parts[i].name);
		CHECK(oemdata_find(f) == &oemdata_parts[i]);
		CHECK(oemdata_find_name(oemdata_parts[i].name) == &oemdata_parts[i]);
	}

	/* contiguous OEM data extents */
	for (i = 0; i + 1 < OEMDATA_NPARTS; i++)
		CHECK(oemdata_parts[i].off + oemdata_parts[i].size == oemdata_parts[i + 1].off);

#ifdef CONFIG_H3C_LAYOUT_NX54
	CHECK(OEMDATA_XL_ROOTFS_SIZE == 0ULL);
	/* NX54 named partitions: dual and merged single layouts */
	named = (struct oemdata_smem){ 1, 0x06380000ULL, 0x00900000ULL };
	root = (struct oemdata_smem){ 1, 0x00900000ULL, 0x02d40000ULL };
	CHECK(oemdata_window(&oemdata_parts[0], &named, &root, 0, &w) == OEMDATA_OK);
	CHECK(!strcmp(w.name, "pdt_data") && w.off == 0x06380000ULL &&
	      w.size == 0x00900000ULL && w.xl == 0);
	root = (struct oemdata_smem){ 1, 0x00900000ULL, 0x05a80000ULL };
	CHECK(oemdata_window(&oemdata_parts[0], &named, &root, 1, &w) == OEMDATA_OK);
	CHECK(!strcmp(w.name, "pdt_data") && w.off == 0x06380000ULL &&
	      w.size == 0x00900000ULL && w.xl == 0);
	/* NX54 has no XL layout */
	root = (struct oemdata_smem){ 1, 0x00900000ULL, 0x07400000ULL };
	CHECK(oemdata_window(&oemdata_parts[0], &none, &root, 1, &w) == OEMDATA_EXDEV);
	/* NX30 offset rejected on NX54 */
	named = (struct oemdata_smem){ 1, 0x05900000ULL, 0x00600000ULL };
	CHECK(oemdata_window(&oemdata_parts[0], &named, &root, 0, &w) == OEMDATA_EXDEV);
#else
	CHECK(oemdata_parts[3].off + oemdata_parts[3].size ==
	      OEMDATA_XL_ROOTFS_OFF + OEMDATA_XL_ROOTFS_SIZE);

	/* named partitions (OEM dual or 80 MiB layout): exact extent only */
	named = (struct oemdata_smem){ 1, 0x05900000ULL, 0x00600000ULL };
	root = (struct oemdata_smem){ 1, 0x900000ULL, 0x2800000ULL };
	CHECK(oemdata_window(&oemdata_parts[0], &named, &root, 0, &w) == OEMDATA_OK);
	CHECK(!strcmp(w.name, "pdt_data") && w.off == 0x5900000ULL &&
	      w.size == 0x600000ULL && w.xl == 0);
	named.size = 0x00500000ULL;
	CHECK(oemdata_window(&oemdata_parts[0], &named, &root, 0, &w) == OEMDATA_EXDEV);
	/* wrong named extent must not fall back to XL even when XL rootfs is present */
	root = (struct oemdata_smem){ 1, 0x900000ULL, 0x7400000ULL };
	CHECK(oemdata_window(&oemdata_parts[0], &named, &root, 1, &w) == OEMDATA_EXDEV);
	named = (struct oemdata_smem){ 1, 0x05f00000ULL, 0x00600000ULL };
	root = (struct oemdata_smem){ 1, 0x900000ULL, 0x2800000ULL };
	CHECK(oemdata_window(&oemdata_parts[0], &named, &root, 0, &w) == OEMDATA_EXDEV);	/* wrong place */
	CHECK(oemdata_window(&oemdata_parts[1], &named, &root, 0, &w) == OEMDATA_OK && w.xl == 0);
	/* a named entry wins even in a single layout (80 MiB with the OEM parts) */
	root = (struct oemdata_smem){ 1, 0x900000ULL, 0x5000000ULL };
	CHECK(oemdata_window(&oemdata_parts[1], &named, &root, 1, &w) == OEMDATA_OK &&
	      !strcmp(w.name, "pdt_data_1") && w.off == 0x05f00000ULL &&
	      w.size == 0x00600000ULL && w.xl == 0);

	/* XL layout: no named entry; window stays strictly bounded to p's own OEM extent */
	root = (struct oemdata_smem){ 1, 0x900000ULL, 0x7400000ULL };
	for (i = 0; i < OEMDATA_NPARTS; i++) {
		CHECK(oemdata_window(&oemdata_parts[i], &none, &root, 1, &w) == OEMDATA_OK);
		CHECK(!strcmp(w.name, oemdata_parts[i].name) &&
		      w.off == oemdata_parts[i].off &&
		      w.size == oemdata_parts[i].size && w.xl == 1);
		CHECK(w.off >= root.off && w.off + w.size <= root.off + root.size);
	}
	/* anything else is refused: dual without the entries, other rootfs sizes, no rootfs */
	root = (struct oemdata_smem){ 1, 0x900000ULL, 0x2800000ULL };
	CHECK(oemdata_window(&oemdata_parts[0], &none, &root, 0, &w) == OEMDATA_EXDEV);
	CHECK(oemdata_window(&oemdata_parts[0], &none, &root, 1, &w) == OEMDATA_EXDEV);
	root = (struct oemdata_smem){ 1, 0x900000ULL, 0x5000000ULL };
	CHECK(oemdata_window(&oemdata_parts[3], &none, &root, 1, &w) == OEMDATA_EXDEV);
	root = (struct oemdata_smem){ 1, 0x980000ULL, 0x7400000ULL };
	CHECK(oemdata_window(&oemdata_parts[3], &none, &root, 1, &w) == OEMDATA_EXDEV);
	CHECK(oemdata_window(&oemdata_parts[3], &none, &none, 1, &w) == OEMDATA_EXDEV);
	root = (struct oemdata_smem){ 1, 0x900000ULL, 0x7400000ULL };
	CHECK(oemdata_window(&oemdata_parts[3], &none, &root, 0, &w) == OEMDATA_EXDEV);	/* dual flag */
	CHECK(oemdata_window(NULL, &none, &root, 1, &w) == OEMDATA_EXDEV);
#endif

	/* only whole-partition backups: the restore erases the whole extent */
	for (i = 0; i < OEMDATA_NPARTS; i++) {
		p = &oemdata_parts[i];
		CHECK(oemdata_size_ok(p, p->size, p->size));
		CHECK(!oemdata_size_ok(p, p->size - 1, p->size));
		CHECK(!oemdata_size_ok(p, 0x20000, p->size));
		CHECK(!oemdata_size_ok(p, p->size + 0x20000, p->size));
		CHECK(!oemdata_size_ok(p, p->size + 0x20000, p->size + 0x20000));
		CHECK(!oemdata_size_ok(p, 0, p->size));
		/* one bad block: the backup page saves the good blocks only */
		CHECK(oemdata_size_ok(p, p->size - 0x20000, p->size - 0x20000));
		CHECK(oemdata_size_ok(p, p->size, p->size - 0x20000));	/* raw dump */
		CHECK(!oemdata_size_ok(p, p->size - 0x40000, p->size - 0x20000));
	}
	CHECK(!oemdata_size_ok(NULL, 0x600000, 0x600000));
	puts("OEMDATA_RESTORE_HOSTTEST_PASS");
	return 0;
}
