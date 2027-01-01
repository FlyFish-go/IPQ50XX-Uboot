/* SPDX-License-Identifier: GPL-2.0+ */
/* Release-only boot control: RAM settings and GPIO input configuration only. */
#include <common.h>
#include <command.h>
#include <asm/io.h>
#include <asm/arch-qca-common/gpio.h>
#include <dt-bindings/qcom/gpio-ipq5018.h>
#include <h3c_boot_policy.h>
#ifdef CONFIG_H3C_IPQ5018_COMMON
#include <rt3000_b_layout.h>
#endif
#include <ipq_led.h>
#ifdef CONFIG_H3C_NAND_ECC_COMPAT
#include <h3c_nand_ecc.h>
#endif

static int recovery_active;
static int release_dispatch_active;
static int release_dispatch_recovered;
static int requested_blinks;

#ifdef CONFIG_H3C_LAYOUT_NX54
#define SELECTOR_LABEL "RESET/MESH"
static const char *selector_key = "RESET/MESH";
#else
#define SELECTOR_LABEL "RESET"
#endif

void h3c_boot_request_blinks(int blinks)
{
 requested_blinks = blinks;
}

/* Build the boot command for a RESET blink request. Returns 0 with cmd set,
 * or -1 when the request must end in web recovery. */
static int release_blink_command(int blinks, char *cmd, size_t size)
{
#ifdef CONFIG_H3C_IPQ5018_COMMON
 struct rt3_layout layout;
 const struct rt3_partition *part;
 char name[16];
 int dual = 0, single = 0, r;
 if (!rt3_layout_read(&layout)) {
  dual = layout.mode == RT3_LAYOUT_DUAL;
  single = layout.mode == RT3_LAYOUT_SINGLE;
 }
 switch (h3c_boot_blink_action(blinks, dual, single)) {
 case H3C_BLINK_DEFAULT:
  if (single)
   puts("H3C " SELECTOR_LABEL ": single-rootfs layout; booting the only system\n");
  snprintf(cmd, size, "%s", "bootipq");
  return 0;
 case H3C_BLINK_WEB:
  if (single)
   puts("H3C " SELECTOR_LABEL ": single-rootfs layout has no slot 2; enter web recovery\n");
  else if (!dual)
   puts("H3C " SELECTOR_LABEL ": unsupported rootfs layout; enter web recovery\n");
  return -1;
 default:
  break;
 }
 if (rt3_layout_default_target(&layout, blinks - 1, &part)) {
  puts("H3C " SELECTOR_LABEL ": physical slot not resolvable; enter web recovery\n");
  return -1;
 }
 printf("H3C " SELECTOR_LABEL ": physical slot %d = %s at 0x%llx\n", blinks, part->name,
        (unsigned long long)part->offset);
 r = rt3_boot_default_set_physical(blinks - 1, name);
 if (r < 0) {
  puts("H3C " SELECTOR_LABEL ": BOOTCONFIG write incomplete; enter web recovery\n");
  return -1;
 }
 if (r == 0)
  printf("H3C " SELECTOR_LABEL ": default is now physical slot %d\n", blinks);
 else if (r == 2)
  printf("H3C " SELECTOR_LABEL ": physical slot %d was already the default\n", blinks);
 else
  puts("H3C " SELECTOR_LABEL ": default not changed (refused before any write); booting this slot once\n");
 snprintf(cmd, size, "bootipq %s", part->name);
 return 0;
#else
 (void)blinks; (void)size;
 snprintf(cmd, size, "%s", "bootipq");
 return 0;
#endif
}

/* Overridden by failsafe/failsafe.c when linked into U-Boot. */
__attribute__((weak)) void failsafe_set_wan_fallback(int allow)
{
 (void)allow;
}

static int recovery_lan(int allow_wan_fallback)
{
 return setenv("ethprime", "eth1") || setenv("ethact", "eth1") ||
  setenv("ethrotate", allow_wan_fallback ? "yes" : "no") ||
  setenv("ipaddr", "192.168.10.1") ||
  setenv("netmask", "255.255.255.0") || setenv("serverip", "192.168.10.2");
}

static void h3c_boot_recovery_mode(int allow_wan_fallback)
{
 /* One synchronous owner: nested entry cannot start another HTTP service.
  * No ENV marker can claim that a failed load was handled. */
 if (release_dispatch_active)
  release_dispatch_recovered = 1;
 if (recovery_active)
  return;
 recovery_active = 1;
 if (recovery_lan(allow_wan_fallback)) {
  failsafe_set_wan_fallback(0);
  puts("H3C: recovery LAN setup failed; remaining at CLI\n");
 } else {
  failsafe_set_wan_fallback(allow_wan_fallback ? 1 : 0);
  run_command("httpd", 0);
  failsafe_set_wan_fallback(0);
  if (allow_wan_fallback) {
   setenv("ethact", "eth1");
   setenv("ethrotate", "no");
  }
 }
 recovery_active = 0;
}

void h3c_boot_recovery(void)
{
 h3c_boot_recovery_mode(0);
}

static enum h3c_boot_board release_board(void);

void h3c_boot_button_recovery(void)
{
 struct h3c_boot_inputs in = { 1, 0, 1, H3C_RESET_HELD };
#ifdef CONFIG_H3C_RAM_RESCUE
 in.forced_web = 1;
#endif
 requested_blinks = 0;
 h3c_boot_recovery_mode(h3c_boot_allow_wan_fallback(release_board(), &in));
}

static enum h3c_boot_board release_board(void)
{
#if defined(CONFIG_TARGET_IPQ5018_H3C_HW_A)
 return H3C_BOOT_A;
#elif defined(CONFIG_TARGET_IPQ5018_H3C_RT3000_B)
 return H3C_BOOT_B;
#elif defined(CONFIG_TARGET_IPQ5018_H3C_HW_C)
 return H3C_BOOT_C;
#else
 return H3C_BOOT_D;
#endif
}

/* Selector buttons are active-low: 0 while RESET or Mesh is held. */
static int buttons_level(enum h3c_boot_board board)
{
 int reset = h3c_boot_reset_gpio(board), mesh = h3c_boot_mesh_gpio(board);
 int level = gpio_get_value(reset);
#ifdef CONFIG_H3C_LAYOUT_NX54
 /* On NX54 GPIO27 is MESH/WPS and GPIO38 is RESET. Record the key
  * already sampled; do not introduce another GPIO read or alter priority. */
 if (level == 0)
  selector_key = "MESH/WPS";
#endif
 /* Only a clean "released" RESET consults Mesh; an invalid read must
  * reach the sampler unchanged so it fails closed to web rescue. */
 if (mesh >= 0 && level == 1) {
  level = gpio_get_value(mesh);
#ifdef CONFIG_H3C_LAYOUT_NX54
  if (level == 0)
   selector_key = "RESET";
#endif
 }
 return level;
}

static int reset_read(void *context, unsigned int gpio)
{
 (void)gpio;
 return buttons_level(*(const enum h3c_boot_board *)context);
}

static int button_input(int gpio)
{
 const u32 mask = 3U | (15U << 2) | (7U << 6) | (1U << 9);
 const u32 input = GPIO_PULL_UP | (GPIO_INPUT << 2) |
  (GPIO_8MA << 6) | (GPIO_OE_DISABLE << 9);
 void *config = (void *)(uintptr_t)GPIO_CONFIG_ADDR(gpio);
 /* Do not write the GPIO output latch while configuring its input. */
 writel((readl(config) & ~mask) | input, config);
 return (readl(config) & mask) == input ? 0 : -1;
}

static void reset_delay(void *context)
{
 (void)context;
 udelay(10000);
}

static enum h3c_reset_state release_reset(enum h3c_boot_board board)
{
 struct h3c_reset_io io = { &board, reset_read, reset_delay };
 int gpio = h3c_boot_reset_gpio(board), mesh = h3c_boot_mesh_gpio(board);
 if (gpio < 0 || button_input(gpio))
  return H3C_RESET_UNKNOWN;
 if (mesh >= 0 && button_input(mesh))
  return H3C_RESET_UNKNOWN;
 return h3c_boot_sample_reset(board, &io);
}

/*
 * RESET flash selector in the release boot path, for every board. HW-A has no
 * /keys node and HW-D compiles out do_httpd_check, so neither runs the early
 * countdown; on B/C it also catches a key pressed after that early check.
 * One short red flash per second while RESET stays held; release after 1 or
 * 2 flashes selects that physical slot, holding through the third flash
 * enters web rescue, releasing before the first flash boots the default.
 */
static int release_reset_blinks(enum h3c_boot_board board)
{
 int gpio = h3c_boot_reset_gpio(board), blinks = 0, released = 0, i;
 ulong t0, t;
 if (gpio < 0)
  return 3;
 led_all_off();
 puts("RESET/Mesh held: release after 1 flash = slot 1, 2 flashes = slot 2, hold for 3 = web failsafe\n");
 t0 = get_timer(0);
 /* A release counts only after 200 ms of released samples, so a slipping
  * finger on the pinhole RESET does not end the hold early. */
 while (released < H3C_BOOT_RELEASE_SAMPLES) {
  t = get_timer(t0);
  if (t >= (ulong)(blinks + 1) * 1000UL) {
   blinks++;
   led_on("power_led");
#ifdef CONFIG_H3C_LAYOUT_NX54
   printf("%s flash %d\n", selector_key, blinks);
#else
   printf(SELECTOR_LABEL " flash %d\n", blinks);
#endif
   if (blinks >= 3) {
    /* Show the third flash in full: web rescue lights green at once
     * and would hide a red that stays on. */
    mdelay(250);
    led_off("power_led");
    break;
   }
  } else if (blinks && t >= (ulong)blinks * 1000UL + 250UL) {
   led_off("power_led");
  }
  released = buttons_level(board) ? released + 1 : 0;
  udelay(10000);
 }
 if (blinks >= 3)
  return 3;
 led_all_off();
 led_on("system_led");
 for (i = 0; i < blinks; i++) {
  led_off("system_led"); mdelay(200);
  led_on("system_led"); mdelay(200);
 }
 if (blinks) {
#ifdef CONFIG_H3C_LAYOUT_NX54
  printf("%s released after %d flash(es): physical slot %d requested\n",
         selector_key, blinks, blinks);
#else
  printf(SELECTOR_LABEL " released after %d flash(es): physical slot %d requested\n",
         blinks, blinks);
#endif
 }
 return blinks;
}

/* RESET held right now: the caller skips the UART stop window so the flash
 * selector starts without a 3 s delay. Sampling only; no state changes. */
int h3c_release_reset_held(void)
{
 return release_reset(release_board()) == H3C_RESET_HELD;
}

void h3c_release_autoboot(void)
{
 struct h3c_boot_inputs in = { 1, 0, 1, H3C_RESET_UNKNOWN };
#ifdef CONFIG_H3C_RAM_RESCUE
 in.forced_web = 1;
#endif
#ifdef CONFIG_H3C_NAND_ECC_COMPAT
 in.format_ready = h3c_nand_ecc_ready();
#endif
 if (!in.forced_web)
  in.reset = release_reset(release_board());
 if (in.reset == H3C_RESET_HELD) {
  int blinks = release_reset_blinks(release_board());
  if (blinks < 3) {
   in.reset = H3C_RESET_RELEASED;
   requested_blinks = blinks;
  }
 }
 if (h3c_boot_decide(&in) == H3C_BOOT_SELECTED) {
  /* Exact audited default-slot command; never imported bootcmd/altbootcmd.
   * do_bootipq owns errors and recovery. Do not retry or enter HTTP twice. */
  int result;
  char cmd[32] = "bootipq";
  int blinks = requested_blinks;
  requested_blinks = 0;
  if (blinks && release_blink_command(blinks, cmd, sizeof(cmd))) {
   h3c_boot_recovery();
   return;
  }
  release_dispatch_active = 1;
  release_dispatch_recovered = 0;
  result = run_command(cmd, 0);
  if (h3c_boot_load_failed(result) && !release_dispatch_recovered)
   h3c_boot_recovery();
  release_dispatch_active = 0;
  release_dispatch_recovered = 0;
 } else {
  h3c_boot_recovery_mode(h3c_boot_allow_wan_fallback(release_board(), &in));
 }
}
