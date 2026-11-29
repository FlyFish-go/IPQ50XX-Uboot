/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * QCA8337 VLAN table of the U-Boot rescue network (drivers/net/ipq5018/
 * athrs17_phy.c), kept apart so a host test can check it.
 *
 * Every front port and CPU port 6 share VLAN 1. Switch port n is PHY n-1.
 * Ports 1-4 are always in (the H3C table this replaces); port 5 only when
 * the board lists PHY4, as the CMCC RAX3000Q does for LAN3. Otherwise
 * port 5 stays with MAC0 in VLAN 2, exactly as before.
 */
#ifndef __S17C_VLAN_CORE_H__
#define __S17C_VLAN_CORE_H__

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif

static inline void s17c_vlan_table(const int *phys, int n,
				   uint32_t lookup[7], uint32_t vlan[7])
{
	uint32_t lan = (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 6);
	int i, port;

	for (i = 0; i < n; i++)
		if (phys[i] == 4)
			lan |= 1u << 5;

	lookup[0] = 0x00140000 | (lan & (1u << 5) ? 0 : 1u << 5);
	vlan[0] = 0x20001;
	for (port = 1; port <= 6; port++) {
		if (lan & (1u << port)) {
			lookup[port] = 0x00140000 | (lan & ~(1u << port));
			vlan[port] = 0x10001;
		} else {
			lookup[port] = 0x00140001;
			vlan[port] = 0x20001;
		}
	}
}

#endif /* __S17C_VLAN_CORE_H__ */
