/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Exercises actual production get_eth_mac_address() and set_ethmac_addr() from
 * board/qca/arm/common/ethaddr.c across H3C HW-A, NX54, HW-B, HW-C, and HW-D.
 */
#include <common.h>
#include <net.h>
#include <h3c_ethaddr.h>

struct kv {
	char key[32];
	char val[64];
};
static struct kv env_store[8];
static unsigned int env_n;
static unsigned int setenv_calls;

static int find_key(const char *k)
{
	unsigned int i;

	for (i = 0; i < env_n; i++)
		if (!strcmp(env_store[i].key, k))
			return (int)i;
	return -1;
}

char *host_getenv(const char *name)
{
	int idx = name ? find_key(name) : -1;
	return idx < 0 ? NULL : env_store[idx].val;
}

int host_setenv(const char *name, const char *value)
{
	int idx;

	setenv_calls++;
	if (!name)
		return -1;
	idx = find_key(name);
	if (!value || !value[0]) {
		if (idx < 0)
			return 0;
		env_store[idx] = env_store[--env_n];
		return 0;
	}
	if (idx < 0) {
		if (env_n >= ARRAY_SIZE(env_store))
			return -1;
		idx = (int)env_n++;
		snprintf(env_store[idx].key, sizeof(env_store[idx].key), "%s", name);
	}
	snprintf(env_store[idx].val, sizeof(env_store[idx].val), "%s", value);
	return 0;
}

int is_valid_ethaddr(const uchar *addr)
{
	return h3c_mac_is_valid_unicast(addr);
}

void eth_parse_enetaddr(const char *addr, uchar *enetaddr)
{
	char *end;
	int i;

	for (i = 0; i < 6; i++) {
		enetaddr[i] = addr ? (uchar)strtoul(addr, &end, 16) : 0;
		if (addr)
			addr = (*end) ? end + 1 : end;
	}
}

int eth_getenv_enetaddr(const char *name, uchar *enetaddr)
{
	eth_parse_enetaddr(host_getenv(name), enetaddr);
	return is_valid_ethaddr(enetaddr);
}

int eth_setenv_enetaddr(const char *name, const uchar *enetaddr)
{
	char buf[20];

	snprintf(buf, sizeof(buf), "%02x:%02x:%02x:%02x:%02x:%02x",
		 enetaddr[0], enetaddr[1], enetaddr[2],
		 enetaddr[3], enetaddr[4], enetaddr[5]);
	return host_setenv(name, buf);
}

int eth_getenv_enetaddr_by_index(const char *base_name, int index, uchar *enetaddr)
{
	char var[32];

	snprintf(var, sizeof(var), index ? "%s%daddr" : "%saddr", base_name, index);
	return eth_getenv_enetaddr(var, enetaddr);
}

#include "../board/qca/arm/common/ethaddr.c"

static void reset_env(void)
{
	env_n = 0;
	setenv_calls = 0;
}

#define T(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL [%s] line %d: %s\n", RT3_MAC_BOARD_LABEL, __LINE__, #cond); \
		return __LINE__; \
	} \
} while (0)

int main(void)
{
	static const uchar temp0[6] = { 0x02, 0x4e, 0x58, 0x30, 0x00, 0x01 };
	static const uchar temp1[6] = { 0x02, 0x4e, 0x58, 0x30, 0x00, 0x02 };
	static const uchar fac0[6] = { 0x10, 0x9f, 0x4f, 0xca, 0xa5, 0x10 };
	static const uchar fac1[6] = { 0x10, 0x9f, 0x4f, 0xca, 0xa5, 0x11 };
	static const uchar fac_other[6] = { 0x10, 0x9f, 0x4f, 0xca, 0xa5, 0x20 };
	uchar out[12];

	/* Check board label matches the expected build target. */
	T(!strcmp(RT3_MAC_BOARD_LABEL, EXPECTED_BOARD_LABEL));

	/* 1. Missing factory ethaddr -> RAM-only rescue temporary addresses (return 0!). */
	reset_env();
	memset(out, 0, sizeof(out));
	T(get_eth_mac_address(out, 2) == 0);
	T(!memcmp(out, temp0, 6));
	T(!memcmp(out + 6, temp1, 6));
	T(!strcmp(host_getenv("ethaddr"), H3C_RESCUE_TEMP_ETHADDR_STR));
	T(!strcmp(host_getenv("eth1addr"), H3C_RESCUE_TEMP_ETH1ADDR_STR));
	T(h3c_mac_is_rescue_temp(out) && h3c_mac_is_rescue_temp(out + 6));

	/* 2. OEM placeholder ethaddr -> replaced in RAM with temporary rescue MAC. */
	reset_env();
	host_setenv("ethaddr", "00:11:22:33:44:55");
	host_setenv("eth1addr", "00:11:22:33:44:56");
	T(get_eth_mac_address(out, 2) == 0);
	T(!memcmp(out, temp0, 6));
	T(!memcmp(out + 6, temp1, 6));
	T(!strcmp(host_getenv("ethaddr"), H3C_RESCUE_TEMP_ETHADDR_STR));
	T(!strcmp(host_getenv("eth1addr"), H3C_RESCUE_TEMP_ETH1ADDR_STR));

	/* 3. Multicast / zero / malformed ethaddr -> RAM-only rescue temp MAC. */
	reset_env();
	host_setenv("ethaddr", "01:aa:bb:cc:dd:ee");
	T(get_eth_mac_address(out, 2) == 0);
	T(!memcmp(out, temp0, 6));
	T(!memcmp(out + 6, temp1, 6));

	reset_env();
	host_setenv("ethaddr", "00:00:00:00:00:00");
	T(get_eth_mac_address(out, 2) == 0);
	T(!memcmp(out, temp0, 6));

	/* 4. Valid factory ethaddr with absent eth1addr -> keeps base, derives base+1. */
	reset_env();
	host_setenv("ethaddr", "10:9f:4f:ca:a5:10");
	T(get_eth_mac_address(out, 2) == 0);
	T(!memcmp(out, fac0, 6));
	T(!memcmp(out + 6, fac1, 6));
	T(!strcmp(host_getenv("ethaddr"), "10:9f:4f:ca:a5:10"));
	T(!strcmp(host_getenv("eth1addr"), "10:9f:4f:ca:a5:11"));
	T(!h3c_mac_is_rescue_temp(out) && !h3c_mac_is_rescue_temp(out + 6));

	/* 5. Valid factory ethaddr with placeholder eth1addr -> overrides placeholder. */
	reset_env();
	host_setenv("ethaddr", "10:9f:4f:ca:a5:10");
	host_setenv("eth1addr", "00:11:22:33:44:56");
	T(get_eth_mac_address(out, 2) == 0);
	T(!memcmp(out, fac0, 6));
	T(!memcmp(out + 6, fac1, 6));
	T(!strcmp(host_getenv("eth1addr"), "10:9f:4f:ca:a5:11"));

	/* 6. Valid factory ethaddr and distinct valid factory eth1addr -> keeps both. */
	reset_env();
	host_setenv("ethaddr", "10:9f:4f:ca:a5:10");
	host_setenv("eth1addr", "10:9f:4f:ca:a5:20");
	setenv_calls = 0;
	T(get_eth_mac_address(out, 2) == 0);
	T(!memcmp(out, fac0, 6));
	T(!memcmp(out + 6, fac_other, 6));
	T(setenv_calls == 0);

	/* 7. Missing ethaddr with surviving factory eth1addr -> temp eth0, keeps eth1. */
	reset_env();
	host_setenv("eth1addr", "10:9f:4f:ca:a5:11");
	T(get_eth_mac_address(out, 2) == 0);
	T(!memcmp(out, temp0, 6));
	T(!memcmp(out + 6, fac1, 6));
	T(!strcmp(host_getenv("ethaddr"), H3C_RESCUE_TEMP_ETHADDR_STR));
	T(!strcmp(host_getenv("eth1addr"), "10:9f:4f:ca:a5:11"));

	/* 8. Overflow into multicast on ethaddr+1 -> eth1 safely uses rescue temp. */
	reset_env();
	host_setenv("ethaddr", "00:ff:ff:ff:ff:ff");
	T(get_eth_mac_address(out, 2) == 0);
	T(out[0] == 0x00 && out[5] == 0xff);
	T(!memcmp(out + 6, temp1, 6));

	/* 9. Argument checks. */
	T(get_eth_mac_address(NULL, 2) == -EINVAL);
	T(get_eth_mac_address(out, 3) == -EINVAL);

	/* 10. set_ethmac_addr() is a no-op on all H3C targets (does not pollute env). */
	reset_env();
	set_ethmac_addr();
	T(setenv_calls == 0 && host_getenv("ethaddr") == NULL);

	/* 11. Blob scanner detects rescue temp MAC across case/padding variants. */
	{
		unsigned char blob[128];

		memset(blob, 0, sizeof(blob));
		memcpy(blob, "foo=1\0ethaddr=02:4E:58:30:00:01\0", 33);
		T(h3c_env_blob_has_rescue_temp_mac(blob, sizeof(blob)) == 1);

		memset(blob, 0, sizeof(blob));
		memcpy(blob, "foo=1\0eth1addr=2:4e:58:30:0:2\0", 31);
		T(h3c_env_blob_has_rescue_temp_mac(blob, sizeof(blob)) == 1);

		memset(blob, 0, sizeof(blob));
		memcpy(blob, "ethaddr=10:9f:4f:ca:a5:10\0eth1addr=10:9f:4f:ca:a5:11\0", 54);
		T(h3c_env_blob_has_rescue_temp_mac(blob, sizeof(blob)) == 0);
		T(h3c_env_blob_has_nonpersistent_mac(blob, sizeof(blob)) == 0);

		memset(blob, 0, sizeof(blob));
		memcpy(blob, "ethaddr=00:11:22:33:44:55\0", 27);
		T(h3c_env_blob_has_nonpersistent_mac(blob, sizeof(blob)) == 1);

		memset(blob, 0, sizeof(blob));
		memcpy(blob, "eth1addr=0:11:22:33:44:56\0", 27);
		T(h3c_env_blob_has_nonpersistent_mac(blob, sizeof(blob)) == 1);
	}

	/* 12. Safe secondary MAC derivation skips placeholders, rescue temps, and multicast carry. */
	{
		uchar base[6], derived[6];
		char s[18];

		T(h3c_mac_str_parse("10:9f:4f:ca:a5:10", base) == 0);
		T(h3c_mac_derive_secondary(base, derived) == 0);
		h3c_mac_format_lower(derived, s);
		T(!strcmp(s, "10:9f:4f:ca:a5:11"));

		T(h3c_mac_str_parse("00:11:22:33:44:54", base) == 0);
		T(h3c_mac_derive_secondary(base, derived) == 0);
		h3c_mac_format_lower(derived, s);
		T(!strcmp(s, "00:11:22:33:44:57") && h3c_mac_is_factory(derived));

		T(h3c_mac_str_parse("02:4e:58:30:00:00", base) == 0);
		T(h3c_mac_derive_secondary(base, derived) == 0);
		h3c_mac_format_lower(derived, s);
		T(!strcmp(s, "02:4e:58:30:00:03") && h3c_mac_is_factory(derived));

		T(h3c_mac_str_parse("00:ff:ff:ff:ff:ff", base) == 0);
		T(h3c_mac_derive_secondary(base, derived) == 0);
		h3c_mac_format_lower(derived, s);
		T(!strcmp(s, "02:00:00:00:00:00") && h3c_mac_is_factory(derived));
	}

	printf("H3C_ETHADDR_RESCUE_PASS [%s]\n", RT3_MAC_BOARD_LABEL);
	return 0;
}
