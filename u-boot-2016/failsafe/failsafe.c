// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2026 chenxin527. All Rights Reserved.
 *
 * This file is part of the project uboot-qsdk12.5-build
 *
 * Failsafe main entry point
 */

#include <common.h>
#include <asm/errno.h>
#include <command.h>
#include <console.h>
#include <malloc.h>
#include <version.h>
#include <linux/sizes.h>
#include <net/tcp.h>
#include <net/httpd.h>
#include <failsafe/failsafe.h>
#include <ipq_api.h>
#include <u-boot/crc.h>
#ifdef CONFIG_DHCPD
#include <net/dhcpd.h>
#endif /* CONFIG_DHCPD */
#ifdef CONFIG_TELNETD
#include <net/telnetd.h>
#endif /* CONFIG_TELNETD */
#ifdef CONFIG_NET_ABORT
#include <net_abort.h>
#endif /* CONFIG_NET_ABORT */

#include "fs.h"
#include "modules/modules.h"

DECLARE_GLOBAL_DATA_PTR;

#ifdef CONFIG_HTTPD_DEBUG
bool httpd_debug_on;
#endif /* CONFIG_HTTPD_DEBUG */

bool httpd_running = false;
bool tcp_done = false;

extern bool auto_action_pending;
extern const void *upload_data;
extern upgrade_type_t upgrade_type;

typedef void (*register_uri_handlers_func_t)(struct httpd_instance *inst);

register_uri_handlers_func_t register_uri_handlers_funcs[] = {
	index_register_uri_handlers,
	html_register_uri_handlers,
	backup_register_uri_handlers,
	env_register_uri_handlers,
#ifdef CONFIG_FAILSAFE_MAC_MANAGEMENT
	mac_register_uri_handlers,
#endif /* CONFIG_FAILSAFE_MAC_MANAGEMENT */
	mibib_register_uri_handlers,
	misc_register_uri_handlers,
	network_register_uri_handlers,
	sysinfo_register_uri_handlers,
#ifdef CONFIG_H3C_NOR_NAND_AUTOECC
	nor_nand_autoecc_register_uri_handlers,
#endif
#if defined(CONFIG_TARGET_IPQ5018_H3C_RT3000_B) || defined(CONFIG_TARGET_IPQ5018_H3C_HW_D)
	buttons_rt3000_b_register_uri_handlers,
#endif
#ifdef CONFIG_TARGET_IPQ5018_H3C_HW_A
	buttons_h3c_hw_a_register_uri_handlers,
#endif
#ifdef CONFIG_TARGET_IPQ5018_H3C_HW_C
	buttons_h3c_hw_c_register_uri_handlers,
#endif
#ifdef CONFIG_H3C_IPQ5018_COMMON
	firmware_rt3000_b_register_uri_handlers,
	slots_rt3000_b_register_uri_handlers,
	rt3_metadata_register_uri_handlers,
#endif
#ifdef CONFIG_H3C_IPQ5018_COMMON
	boot_default_rt3000_b_register_uri_handlers,
#endif
#ifndef CONFIG_H3C_IPQ5018_COMMON
	slots_generic_register_uri_handlers,
#endif
	syslog_register_uri_handlers,
	upgrade_register_uri_handlers,
	webterm_register_uri_handlers,
};

bool httpd_is_running(void)
{
	return httpd_running;
}

void print_eth_init_halt_skip_hint(int init)
{
	printf("httpd is running, skipping eth_%s(). "
		"If this is not the case, run `httpd stop` first\n",
		init ? "init" : "halt");
}

static void print_greeting_message(void)
{
	u32 ip = ntohl(net_ip.s_addr);

	printf("\nWeb failsafe UI started\n");
	printf("URL: http://%u.%u.%u.%u/\n",
	       (ip >> 24) & 0xFF, (ip >> 16) & 0xFF,
	       (ip >> 8) & 0xFF, ip & 0xFF);
	printf("\nPress Ctrl+C to exit\n\n");
}

static int failsafe_wait_1s(void)
{
	ulong ts = get_timer(0);

	do {
		if (ctrlc())
			return -EINTR;
		udelay(10000);
	} while (get_timer(ts) < 1000);

	return 0;
}

#ifdef CONFIG_FAILSAFE_LAN_FIRST
/*
 * eth0 is the SoC GE PHY (WAN) and eth1 the LAN switch.
 * The WAN PHY links about 1.5 s before the switch ports finish
 * autonegotiation after the switch reset, and eth_init() takes the first
 * device with link, so with both cables plugged the page could land on WAN
 * (seen on HW-A every time, on HW-B at random).
 *
 * On H3C boards, do not expose unauthenticated rescue services on the WAN
 * uplink (eth0) by default (unattended boot/format failure, CLI, etc.): stay
 * pinned to LAN (eth1) unless explicit physical-button rescue enabled a
 * one-shot WAN fallback (and never on HW-D). When WAN fallback is allowed,
 * start on LAN (eth1) and give it a grace period before rotating to WAN.
 */
#define FAILSAFE_LAN_GRACE_MS	6000

static int failsafe_wan_fallback_allowed;

void failsafe_set_wan_fallback(int allow)
{
	failsafe_wan_fallback_allowed = allow ? 1 : 0;
}

static int failsafe_consume_wan_fallback(void)
{
	int allow = failsafe_wan_fallback_allowed;
	const char *ethrotate = getenv("ethrotate");

	failsafe_wan_fallback_allowed = 0;

#ifdef CONFIG_TARGET_IPQ5018_H3C_HW_D
	(void)allow;
	(void)ethrotate;
	return 0;
#else
	if (ethrotate && !strcmp(ethrotate, "no"))
		return 0;
#ifdef CONFIG_H3C_IPQ5018_COMMON
	return allow;
#else
	(void)allow;
	return 1;
#endif
#endif
}

static int failsafe_select_lan(int allow_wan)
{
	if (eth_get_dev_by_name("eth1")) {
		setenv("ethact", "eth1");
		return 0;
	}
	if (allow_wan && eth_get_dev_by_name("eth0")) {
		setenv("ethact", "eth0");
		return 0;
	}
	return -ENODEV;
}

static int failsafe_init_single_dev(struct eth_device *dev)
{
	int ret;

	if (!dev)
		return -ENODEV;
	ret = dev->init(dev, gd->bd);
	if (ret >= 0) {
		dev->state = ETH_STATE_ACTIVE;
		return 0;
	}
	return ret == -ENODEV ? -ENODEV : -ETIMEDOUT;
}

static int failsafe_eth_init(int allow_wan)
{
	struct eth_device *dev = eth_get_dev();
	ulong ts = get_timer(0);

	if (!dev)
		return -ENODEV;

	if (!allow_wan)
		return failsafe_init_single_dev(dev);

	while (dev && !strcmp(dev->name, "eth1") &&
	       get_timer(ts) < FAILSAFE_LAN_GRACE_MS) {
		int ret = failsafe_init_single_dev(dev);

		if (ret == 0)
			return 0;
		if (ret == -ENODEV) {
			if (!eth_get_dev_by_name("eth0"))
				return -ENODEV;
			break;
		}
		if (failsafe_wait_1s() == -EINTR)
			return -EINTR;
	}

	return eth_init();
}

static int failsafe_eth_retry(int allow_wan)
{
	if (!allow_wan)
		return failsafe_init_single_dev(eth_get_dev());
	return eth_init();
}
#else
static int failsafe_eth_init(int allow_wan)
{
	(void)allow_wan;
	return eth_init();
}

static int failsafe_eth_retry(int allow_wan)
{
	(void)allow_wan;
	return eth_init();
}
#endif

static int failsafe_loop(void)
{
	int ret;
	int allow_wan = 0;

#ifdef CONFIG_FAILSAFE_LAN_FIRST
	allow_wan = failsafe_consume_wan_fallback();
#endif
#ifdef CONFIG_TARGET_IPQ5018_H3C_HW_D
	if (!eth_get_dev_by_name("eth1") || setenv("ethprime", "eth1") ||
	    setenv("ethact", "eth1") || setenv("ethrotate", "no")) {
		puts("NX30 D: verified LAN unavailable; stay at recovery CLI\n");
		return -ENODEV;
	}
#endif

#ifdef CONFIG_FAILSAFE_LAN_FIRST
	if (failsafe_select_lan(allow_wan) < 0) {
		puts(allow_wan ?
		     "Failsafe: no rescue Ethernet interface available\n" :
		     "Failsafe: LAN interface unavailable; refusing WAN exposure\n");
		return -ENODEV;
	}
	/* Select the requested device before net_init copies its MAC to ARP. */
	eth_set_current();
#endif
	net_init();
	if (eth_is_on_demand_init()) {
		eth_halt();
		eth_set_current();
		ret = failsafe_eth_init(allow_wan);
		if (ret == -EINTR || ret == -ENODEV) {
			eth_halt();
			return ret;
		}
		while (ret < 0) {
			if (failsafe_wait_1s() == -EINTR) {
				eth_halt();
				return -EINTR;
			}
			ret = failsafe_eth_retry(allow_wan);
			if (ret == -ENODEV) {
				eth_halt();
				return ret;
			}
		}
#ifdef CONFIG_H3C_IPQ5018_COMMON
		/* eth_init() may have rotated to the other port: use its MAC. */
		net_init();
#endif
	} else {
		eth_init_state_only();
	}

#ifdef CONFIG_NET_ABORT
	if (net_abort_detected()) {
		/* 多发送几次回复消息，确保客户端能收到 */
		for (int i = 0; i < 5; i++) {
			net_abort_reply();
			mdelay(200);
		}
		net_abort_state_reset();
	}
#endif

	httpd_running = true;
	tcp_done = false;
	auto_action_pending = false;

	tcp_reset_all_conn();

	tcp_start();

#if defined(CONFIG_ARCH_IPQ5332) || defined(CONFIG_ARCH_IPQ9574)
	ppe_kick_start();
#endif /* CONFIG_ARCH_IPQ5332 || CONFIG_ARCH_IPQ9574 */

#ifdef CONFIG_DHCPD
	dhcpd_start();
#endif
#ifdef CONFIG_TELNETD
	if (get_enable_state("telnet_en", true))
		telnetd_start(telnetd_get_port_from_env());
#endif

	/* Signal ready only after the Ethernet link and rescue services are up. */
	handle_start_led_state();

	while (!tcp_done && !auto_action_pending) {
		eth_rx();
		if (tcp_periodic_check())
			tcp_done = true;

#if defined(CONFIG_ARCH_IPQ5332) || defined(CONFIG_ARCH_IPQ9574)
		ppe_keep_alive();
#endif /* CONFIG_ARCH_IPQ5332 || CONFIG_ARCH_IPQ9574 */

		if (ctrlc()) {
			puts("\nAbort\n");
			break;
		}
	}

#ifdef CONFIG_DHCPD
	if (dhcpd_is_running())
		dhcpd_stop();
#endif
#ifdef CONFIG_TELNETD
	if (telnetd_is_running())
		telnetd_stop();
#endif

	httpd_running = false;
	tcp_reset_all_conn();
	eth_halt();

	return 0;
}

/*
 * Upload and commit tokens come from rand(), which is never seeded and so
 * repeated the same values on every boot. Mix the timer (boot jitter plus
 * how long RESET was held) with the board MAC.
 */
static void failsafe_seed_rand(void)
{
	struct eth_device *dev = eth_get_dev_by_index(0);
	u64 ticks = get_ticks();
	u32 seed = (u32)ticks ^ (u32)(ticks >> 32);

	if (dev)
		seed ^= crc32(0, dev->enetaddr, sizeof(dev->enetaddr));
	srand(seed);
}

int start_web_failsafe(void)
{
	struct httpd_instance *inst;
	int ret;

	inst = httpd_find_instance(80);
	if (inst)
		httpd_free_instance(inst);

	inst = httpd_create_instance(80);
	if (!inst) {
		printf("Error: failed to create HTTP instance on port 80\n");
		return -1;
	}

	failsafe_seed_rand();
#ifndef CONFIG_H3C_IPQ5018_COMMON
	/* Commands may have rewritten the upload RAM since the last session:
	 * nothing validated before is trusted now. */
	failsafe_upload_invalidate();
#endif
	print_greeting_message();

	for (int i = 0; i < ARRAY_SIZE(register_uri_handlers_funcs); i++)
		(register_uri_handlers_funcs[i])(inst);

	ret = failsafe_loop();

	inst = httpd_find_instance(80);
	if (inst)
		httpd_free_instance(inst);

	return ret ? CMD_RET_FAILURE : CMD_RET_SUCCESS;
}

static int do_httpd(cmd_tbl_t *cmdtp, int flag, int argc, char * const argv[])
{
	int ret;

	if (argc > 1) {
		if (!strcmp(argv[1], "stop")) {
			httpd_running = false;
			puts("httpd stopped.\n");
			return CMD_RET_SUCCESS;
		} else if (strcmp(argv[1], "start")) {
			printf("Error: unknown argument: %s\n", argv[1]);
			return CMD_RET_USAGE;
		}
	}

#ifdef CONFIG_HTTPD_DEBUG
	httpd_debug_on = get_enable_state("httpd_debug", true);
#endif

#ifdef CONFIG_NET_FORCE_IPADDR
	net_ip = string_to_ip(__stringify(CONFIG_IPADDR));
	net_netmask = string_to_ip(__stringify(CONFIG_NETMASK));
#endif

	ret = start_web_failsafe();

#ifndef CONFIG_H3C_IPQ5018_COMMON
	/* A queued RAM boot uses the validated bytes only. */
	if (auto_action_pending && upgrade_type == WEBFAILSAFE_UPGRADE_TYPE_INITRAMFS &&
	    !failsafe_upload_unchanged()) {
		puts("INITRAMFS changed after validation: not booting it\n");
		auto_action_pending = false;
	}
#endif
	if (auto_action_pending) {
		handle_success_led_state();
		mdelay(1000);
		if (upgrade_type == WEBFAILSAFE_UPGRADE_TYPE_INITRAMFS)
			boot_from_mem((ulong)upload_data);
		else
			do_reset(NULL, 0, 0, NULL);
	} else {
		handle_fail_led_state();
	}

	return ret;
}

U_BOOT_CMD(httpd, 2, 0, do_httpd,
	"Failsafe HTTP Server\n"
	"httpd [start]     - start http server\n"
	"httpd stop        - stop http server (only set httpd_running flag to false)\n",
	""
);
