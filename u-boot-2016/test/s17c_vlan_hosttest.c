/*
 * Host test for include/s17c_vlan_core.h: boards without PHY4 get exactly
 * the old fixed table; boards with PHY4 (RAX3000Q LAN3) get port 5 in VLAN 1.
 */
#include <stdio.h>
#include <s17c_vlan_core.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)

/* The table athrs17_vlan_config() wrote before, ports 0..6. */
static const uint32_t old_lookup[7] = { 0x00140020, 0x0014005c, 0x0014005a,
	0x00140056, 0x0014004e, 0x00140001, 0x0014001e };
static const uint32_t old_vlan[7] = { 0x20001, 0x10001, 0x10001, 0x10001,
	0x10001, 0x20001, 0x10001 };

static int same_as_old(const int *phys, int n)
{
	uint32_t l[7], v[7];
	int p;

	s17c_vlan_table(phys, n, l, v);
	for (p = 0; p < 7; p++)
		if (l[p] != old_lookup[p] || v[p] != old_vlan[p])
			return 0;
	return 1;
}

int main(void)
{
	static const int h3c[] = { 0, 1, 2, 3 }, rt3b[] = { 1, 2, 3 };
	static const int rax[] = { 0, 1, 3, 4 }, five[] = { 0, 1, 2, 3, 4 };
	uint32_t l[7], v[7];
	int p;

	CHECK(same_as_old(h3c, 4));
	CHECK(same_as_old(rt3b, 3));
	CHECK(same_as_old(h3c, 0));

	s17c_vlan_table(rax, 4, l, v);
	CHECK(l[0] == 0x00140000 && v[0] == 0x20001);	/* MAC0 alone */
	CHECK(l[1] == 0x0014007c && l[2] == 0x0014007a && l[3] == 0x00140076);
	CHECK(l[4] == 0x0014006e && l[5] == 0x0014005e && l[6] == 0x0014003e);
	for (p = 1; p <= 6; p++)
		CHECK(v[p] == 0x10001);
	/* port 5 reaches the CPU port and the CPU port reaches port 5 */
	CHECK((l[5] & (1u << 6)) && (l[6] & (1u << 5)));

	s17c_vlan_table(five, 5, l, v);
	CHECK(l[5] == 0x0014005e && v[5] == 0x10001);

	puts("PASS s17c_vlan_core");
	return 0;
}
