// SPDX-License-Identifier: GPL-2.0-or-later
/* Standalone host regression tests for HW-A / NX54-EU board disambiguation
 * (issue #6), older rule-set coverage, A/B/C/D compatibility, and pre-install
 * recheck. Needs no private fixtures. */
#include "../runtime/rules.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;

#define CHECK(cond, ...) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		printf("FAIL %s:%d: ", __FILE__, __LINE__); \
		printf(__VA_ARGS__); \
		printf("\n"); \
	} \
} while (0)

#define HASH_A "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define HASH_P "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
#define NX54_SBL1 "36e919527fb80dd70607ebfd965172b40b880845d02dc581b8444c4c7b3f88cf"
#define NX54_EU_R005_SBL1 "2d57de118e3cc34e6721d1f58f1f379b83778cb1c996055e6e98f9e3ce867dbf"

/* Historical BB2-R9 style: board A has NO product= condition. */
static const char rules_old[] =
	"bbrules 1\n"
	"set BB2-R9\n"
	"board A layout=nx30 route=mp03.1 machid=0x08040001\n"
	"board C layout=nx30 route=mp03.1-c2 machid=0x08040101\n"
	"board D layout=nx30 route=mp02.1 machid=0x08040000 art5g@0=01000404 art5g@3a=60 art5g@45=09\n"
	"board B layout=nx30 route=mp02.1 machid=0x08040000 art5g@0=01000404 art5g@3a=50 art5g@45=01\n"
	"board NX54 layout=nx54 route=mp03.1 machid=0x08040001 product=NX54 sbl1.sha256=" NX54_SBL1 "\n"
	"nand h3c-oem-c811-128m-2k-sp64 nand.id=c8:11 nand.model=F50D1G41LB(2M) nand.mib=128 nand.page=2048 nand.erase_kib=128 nand.oob=64\n"
	"nand h3c-oem-efba-128m-2k-sp64 nand.id=ef:ba nand.model=W25N01GWZEIG nand.mib=128 nand.page=2048 nand.erase_kib=128 nand.oob=64\n"
	"nand h3c-oem-c841-128m-2k-sp128 nand.id=c8:41 nand.model=GD5F1GQ5REYIG nand.mib=128 nand.page=2048 nand.erase_kib=128 nand.oob=128\n"
	"candidate HW-A-auto-c811 board=A nand=h3c-oem-c811-128m-2k-sp64 ecc=4 bytes=512 sha256=" HASH_A " part_bytes=1310720 part_sha256=" HASH_P " file=candidates/h3c-hw-a.mbn\n"
	"candidate HW-A-auto-efba board=A nand=h3c-oem-efba-128m-2k-sp64 ecc=4 bytes=512 sha256=" HASH_A " part_bytes=1310720 part_sha256=" HASH_P " file=candidates/h3c-hw-a.mbn\n"
	"candidate HW-B-auto-c841 board=B nand=h3c-oem-c841-128m-2k-sp128 ecc=8 bytes=512 sha256=" HASH_A " part_bytes=1310720 part_sha256=" HASH_P " file=candidates/h3c-hw-b.mbn\n"
	"candidate HW-C-auto-efba board=C nand=h3c-oem-efba-128m-2k-sp64 ecc=4 bytes=512 sha256=" HASH_A " part_bytes=1310720 part_sha256=" HASH_P " file=candidates/h3c-hw-c.mbn\n"
	"candidate HW-D-auto-efba board=D nand=h3c-oem-efba-128m-2k-sp64 ecc=4 bytes=512 sha256=" HASH_A " part_bytes=1310720 part_sha256=" HASH_P " file=candidates/h3c-hw-d.mbn\n"
	"candidate NX54-auto-c811 board=NX54 nand=h3c-oem-c811-128m-2k-sp64 ecc=4 bytes=512 sha256=" HASH_A " part_bytes=1310720 part_sha256=" HASH_P " file=candidates/h3c-nx54.mbn\n";

/* Current rule style: board A explicitly binds reviewed NX30-family productnames. */
static const char rules_new[] =
	"bbrules 1\n"
	"set BB2-TEST\n"
	"board A layout=nx30 route=mp03.1 machid=0x08040001 product=NX30|NX30_2i5x|RX3000|RT3000|RC3000|RW3000|RW3010\n"
	"board C layout=nx30 route=mp03.1-c2 machid=0x08040101\n"
	"board D layout=nx30 route=mp02.1 machid=0x08040000 art5g@0=01000404 art5g@3a=60 art5g@45=09\n"
	"board B layout=nx30 route=mp02.1 machid=0x08040000 art5g@0=01000404 art5g@3a=50 art5g@45=01\n"
	"board NX54 layout=nx54 route=mp03.1 machid=0x08040001 product=NX54 sbl1.sha256=" NX54_SBL1 "\n"
	"nand h3c-oem-c811-128m-2k-sp64 nand.id=c8:11 nand.model=F50D1G41LB(2M) nand.mib=128 nand.page=2048 nand.erase_kib=128 nand.oob=64\n"
	"nand h3c-oem-efba-128m-2k-sp64 nand.id=ef:ba nand.model=W25N01GWZEIG nand.mib=128 nand.page=2048 nand.erase_kib=128 nand.oob=64\n"
	"nand h3c-oem-c841-128m-2k-sp128 nand.id=c8:41 nand.model=GD5F1GQ5REYIG nand.mib=128 nand.page=2048 nand.erase_kib=128 nand.oob=128\n"
	"candidate HW-A-auto-c811 board=A nand=h3c-oem-c811-128m-2k-sp64 ecc=4 bytes=512 sha256=" HASH_A " part_bytes=1310720 part_sha256=" HASH_P " file=candidates/h3c-hw-a.mbn\n"
	"candidate HW-A-auto-efba board=A nand=h3c-oem-efba-128m-2k-sp64 ecc=4 bytes=512 sha256=" HASH_A " part_bytes=1310720 part_sha256=" HASH_P " file=candidates/h3c-hw-a.mbn\n"
	"candidate HW-B-auto-c841 board=B nand=h3c-oem-c841-128m-2k-sp128 ecc=8 bytes=512 sha256=" HASH_A " part_bytes=1310720 part_sha256=" HASH_P " file=candidates/h3c-hw-b.mbn\n"
	"candidate HW-C-auto-efba board=C nand=h3c-oem-efba-128m-2k-sp64 ecc=4 bytes=512 sha256=" HASH_A " part_bytes=1310720 part_sha256=" HASH_P " file=candidates/h3c-hw-c.mbn\n"
	"candidate HW-D-auto-efba board=D nand=h3c-oem-efba-128m-2k-sp64 ecc=4 bytes=512 sha256=" HASH_A " part_bytes=1310720 part_sha256=" HASH_P " file=candidates/h3c-hw-d.mbn\n"
	"candidate NX54-auto-c811 board=NX54 nand=h3c-oem-c811-128m-2k-sp64 ecc=4 bytes=512 sha256=" HASH_A " part_bytes=1310720 part_sha256=" HASH_P " file=candidates/h3c-nx54.mbn\n";

static struct bb_facts make_mp03_1(const char *layout, const char *product, int env_ok,
				   const char *sbl1)
{
	struct bb_facts f;

	memset(&f, 0, sizeof(f));
	snprintf(f.layout, sizeof(f.layout), "%s", layout);
	bb_facts_parse_dt_model(&f, "Qualcomm Technologies, Inc. IPQ5018/AP-MP03.1");
	f.have_machid = 1;
	f.machid = 0x08040001;
	bb_facts_parse_kmsg(&f,
		"nand: device found, Manufacturer ID: 0xc8, Chip ID: 0x11\n"
		"nand: GigaDevice F50D1G41LB(2M) SPI NAND 1G 1.8V\n"
		"nand: 128 MiB, SLC, erase size: 128 KiB, page size: 2048, OOB size: 64\n");
	f.mtd_ecc_strength = 4;
	f.mtd_oob = 64;
	f.env_crc_ok = env_ok;
	if (product)
		snprintf(f.productname, sizeof(f.productname), "%s", product);
	if (sbl1)
		snprintf(f.sbl1_sha256, sizeof(f.sbl1_sha256), "%s", sbl1);
	return f;
}

static struct bb_facts make_board_bcd(char group, int with_env, const char *product)
{
	struct bb_facts f;

	memset(&f, 0, sizeof(f));
	snprintf(f.layout, sizeof(f.layout), "nx30");
	if (group == 'C') {
		bb_facts_parse_dt_model(&f, "Qualcomm Technologies, Inc. IPQ5018/AP-MP03.1-C2");
		f.have_machid = 1;
		f.machid = 0x08040101;
		bb_facts_parse_kmsg(&f,
			"nand: device found, Manufacturer ID: 0xef, Chip ID: 0xba\n"
			"nand: Winbond W25N01GWZEIG SPI NAND 1.8V 1G-BIT\n"
			"nand: 128 MiB, SLC, erase size: 128 KiB, page size: 2048, OOB size: 64\n");
		f.mtd_ecc_strength = 4;
	} else {
		bb_facts_parse_dt_model(&f, "Qualcomm Technologies, Inc. IPQ5018/AP-MP02.1");
		f.have_machid = 1;
		f.machid = 0x08040000;
		f.have_art5g = 1;
		f.art5g[0] = 0x01; f.art5g[1] = 0x00; f.art5g[2] = 0x04; f.art5g[3] = 0x04;
		if (group == 'B') {
			f.art5g[0x3a] = 0x50; f.art5g[0x45] = 0x01;
			bb_facts_parse_kmsg(&f,
				"nand: device found, Manufacturer ID: 0xc8, Chip ID: 0x41\n"
				"nand: ESMT GD5F1GQ5REYIG SPI NAND 1G\n"
				"nand: 128 MiB, SLC, erase size: 128 KiB, page size: 2048, OOB size: 128\n");
			f.mtd_ecc_strength = 8;
		} else {
			f.art5g[0x3a] = 0x60; f.art5g[0x45] = 0x09;
			bb_facts_parse_kmsg(&f,
				"nand: device found, Manufacturer ID: 0xef, Chip ID: 0xba\n"
				"nand: Winbond W25N01GWZEIG SPI NAND 1.8V 1G-BIT\n"
				"nand: 128 MiB, SLC, erase size: 128 KiB, page size: 2048, OOB size: 64\n");
			f.mtd_ecc_strength = 4;
		}
	}
	f.env_crc_ok = with_env;
	if (product)
		snprintf(f.productname, sizeof(f.productname), "%s", product);
	return f;
}

static void check_ruleset(const char *label, const char *text)
{
	static const char *const bad_products[] = {
		"NX54-EU", "nx54-eu", "NX54", "BX54E", "BX54-EU", "UNKNOWN", "",
	};
	static const char *const good_a_products[] = {
		"NX30", "NX30_2i5x", "RX3000", "RT3000", "RC3000", "RW3000", "RW3010", "rt3000",
	};
	struct bb_rules r;
	struct bb_decision d;

	CHECK(!bb_rules_load(&r, text, NULL), "%s: rules load", label);

	/* Issue #6 exact live NX54-EU facts (CN R014 SBL1 and EU R005 SBL1). */
	for (int s = 0; s < 2; s++) {
		struct bb_facts f = make_mp03_1("nx30", "NX54-EU", 1,
						s ? NX54_EU_R005_SBL1 : NX54_SBL1);
		bb_rules_decide(&r, &f, &d);
		CHECK(d.code == BB_DEC_NO_BOARD && !d.cand,
		      "%s: NX54-EU (sbl1 #%d) must not match HW-A (got %s board=%s)",
		      label, s, bb_decide_str(d.code), d.board);
	}

	/* Other non-NX30 MP03.1 products and unreadable/corrupt ENV on layout=nx30. */
	for (size_t i = 0; i < sizeof(bad_products) / sizeof(bad_products[0]); i++) {
		struct bb_facts f = make_mp03_1("nx30", bad_products[i], 1, NX54_SBL1);
		bb_rules_decide(&r, &f, &d);
		CHECK(d.code == BB_DEC_NO_BOARD && !d.cand,
		      "%s: product=%s refused on board A (got %s)",
		      label, bad_products[i], bb_decide_str(d.code));
	}
	{
		struct bb_facts f = make_mp03_1("nx30", "NX30", 0, NULL);
		bb_rules_decide(&r, &f, &d);
		CHECK(d.code == BB_DEC_NO_BOARD && !d.cand,
		      "%s: env_crc_ok=0 refused on board A (got %s)", label, bb_decide_str(d.code));
	}

	/* Legitimate HW-A products still match board A and pass recheck. */
	for (size_t i = 0; i < sizeof(good_a_products) / sizeof(good_a_products[0]); i++) {
		struct bb_facts f = make_mp03_1("nx30", good_a_products[i], 1, NULL);
		bb_rules_decide(&r, &f, &d);
		CHECK(d.code == BB_DEC_OK && !strcmp(d.board, "A") && d.cand,
		      "%s: HW-A product=%s accepted (got %s board=%s)",
		      label, good_a_products[i], bb_decide_str(d.code), d.board);
		CHECK(bb_rules_recheck(&f, &d, &f, &d),
		      "%s: HW-A product=%s passes recheck", label, good_a_products[i]);
	}

	/* Legitimate HW-B, HW-C, HW-D remain compatible with or without ENV. */
	static const char bcd[] = { 'B', 'C', 'D' };
	for (size_t i = 0; i < sizeof(bcd); i++) {
		char want[2] = { bcd[i], 0 };
		for (int with_env = 0; with_env < 2; with_env++) {
			struct bb_facts f = make_board_bcd(bcd[i], with_env, with_env ? "RT3000" : NULL);
			bb_rules_decide(&r, &f, &d);
			CHECK(d.code == BB_DEC_OK && !strcmp(d.board, want) && d.cand,
			      "%s: HW-%c env=%d accepted (got %s board=%s)",
			      label, bcd[i], with_env, bb_decide_str(d.code), d.board);
			CHECK(bb_rules_recheck(&f, &d, &f, &d),
			      "%s: HW-%c env=%d passes recheck", label, bcd[i], with_env);
		}
	}

	/* Legitimate CN NX54 still matches when the rule set contains NX54. */
	if (strstr(text, "board NX54 ")) {
		struct bb_facts f = make_mp03_1("nx54", "NX54", 1, NX54_SBL1);
		bb_rules_decide(&r, &f, &d);
		CHECK(d.code == BB_DEC_OK && !strcmp(d.board, "NX54") && d.cand,
		      "%s: CN NX54 accepted (got %s board=%s)",
		      label, bb_decide_str(d.code), d.board);
		CHECK(bb_rules_recheck(&f, &d, &f, &d), "%s: CN NX54 passes recheck", label);
	}

	/* Pre-install recheck independently blocks forged/stale HW-A on NX54-EU,
	 * missing ENV, product drift, or board/candidate mismatch. */
	{
		struct bb_facts hwa = make_mp03_1("nx30", "RT3000", 1, NULL);
		struct bb_facts hwa2 = make_mp03_1("nx30", "RC3000", 1, NULL);
		struct bb_facts eu = make_mp03_1("nx30", "NX54-EU", 1, NX54_SBL1);
		struct bb_facts bad_env = make_mp03_1("nx30", "RT3000", 0, NULL);
		struct bb_facts hwb = make_board_bcd('B', 0, NULL);
		struct bb_decision da, db, forged;

		bb_rules_decide(&r, &hwa, &da);
		bb_rules_decide(&r, &hwb, &db);
		CHECK(da.code == BB_DEC_OK && db.code == BB_DEC_OK, "%s: setup A/B ok", label);

		forged = da;
		CHECK(!bb_rules_recheck(&eu, &forged, &eu, &forged),
		      "%s: recheck rejects forged HW-A on NX54-EU", label);
		CHECK(!bb_rules_recheck(&hwa, &da, &eu, &forged),
		      "%s: recheck rejects second-pass NX54-EU", label);
		CHECK(!bb_rules_recheck(&bad_env, &forged, &bad_env, &forged),
		      "%s: recheck rejects HW-A with bad ENV CRC", label);
		CHECK(!bb_rules_recheck(&hwa, &da, &hwa2, &da),
		      "%s: recheck rejects HW-A product drift between checks", label);
		CHECK(!bb_rules_recheck(&hwa, &da, &hwb, &db),
		      "%s: recheck rejects board/candidate switch between checks", label);
		forged.cand = NULL;
		CHECK(!bb_rules_recheck(&hwa, &forged, &hwa, &forged),
		      "%s: recheck rejects NULL candidate", label);
	}

	bb_rules_free(&r);
}

static void check_mixed_future_ruleset(void)
{
	/* An old unconstrained board A line alongside a specific NX54EU line must
	 * not cause BB_DEC_AMBIGUOUS_BOARD for NX54-EU. */
	static const char mixed[] =
		"bbrules 1\nset MIXED\n"
		"board A layout=nx30 route=mp03.1 machid=0x08040001\n"
		"board NX54EU layout=nx30 route=mp03.1 machid=0x08040001 product=NX54-EU\n"
		"nand h3c-oem-c811-128m-2k-sp64 nand.id=c8:11 nand.model=F50D1G41LB(2M) nand.mib=128 nand.page=2048 nand.erase_kib=128 nand.oob=64\n"
		"candidate NX54EU-auto board=NX54EU nand=h3c-oem-c811-128m-2k-sp64 ecc=4 bytes=512 sha256=" HASH_A " part_bytes=1310720 part_sha256=" HASH_P " file=candidates/h3c-nx54-eu.mbn\n";
	struct bb_rules r;
	struct bb_decision d;
	struct bb_facts eu = make_mp03_1("nx30", "NX54-EU", 1, NX54_SBL1);

	CHECK(!bb_rules_load(&r, mixed, NULL), "mixed rules load");
	bb_rules_decide(&r, &eu, &d);
	CHECK(d.code == BB_DEC_OK && !strcmp(d.board, "NX54EU"),
	      "mixed rules: NX54-EU resolves uniquely without colliding with board A (got %s board=%s)",
	      bb_decide_str(d.code), d.board);
	bb_rules_free(&r);
}

static void check_release_file(const char *path)
{
	FILE *fp = fopen(path, "rb");
	long n;
	char *buf;

	if (!fp)
		return;
	fseek(fp, 0, SEEK_END);
	n = ftell(fp);
	rewind(fp);
	buf = n > 0 ? malloc((size_t)n + 1) : NULL;
	if (buf && fread(buf, 1, (size_t)n, fp) == (size_t)n) {
		buf[n] = 0;
		check_ruleset(path, buf);
	}
	free(buf);
	fclose(fp);
}

int main(void)
{
	check_ruleset("inline-old", rules_old);
	check_ruleset("inline-new", rules_new);
	check_mixed_future_ruleset();
	check_release_file("web/release/BB2-R9/rules.txt");
	check_release_file("web/release/BB2-R9/rules-nx54.txt");
	printf("test_rules_guard: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
