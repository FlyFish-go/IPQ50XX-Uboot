#!/usr/bin/env python3
"""Host tests for NX54 network reliability:
1. QCA8337 GPIO39 post-reset wait + preserved 8 mA MDIO drive & original divider.
2. Bounded PHY ID retry in ipq5018_gmac.c.
3. ethrotate=no vs LAN-first conflict resolved: WAN fallback only on explicit
   physical-button rescue (never unattended/default/RAM-rescue/HW-D).
4. Ready LED (handle_start_led_state) deferred until after network startup.
"""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def extract_function(text: str, signature: str) -> str:
    start = text.index(signature)
    opening = text.index("{", start)
    depth = 0
    for pos in range(opening, len(text)):
        if text[pos] == "{":
            depth += 1
        elif text[pos] == "}":
            depth -= 1
            if depth == 0:
                return text[start : pos + 1]
    raise ValueError(f"unterminated function: {signature}")


def check_dts_and_mdio_divider() -> None:
    dts = (ROOT / "arch/arm/dts/ipq5018-h3c-nx54.dts").read_text()
    assert "ext_mdio_gpio = <36 37>;" in dts
    assert "ext_mdio_drive_ma = <8>;" in dts
    assert "s17c_switch_enable = <1>;" in dts
    assert "switch_gpio = <39>;" in dts

    ipq_mdio = (ROOT / "drivers/net/ipq_common/ipq_mdio.c").read_text()
    assert "#if defined(CONFIG_H3C_MDIO_C22_1502F)" in ipq_mdio
    assert "#define IPQ_MDIO_CTRL0_C22_VALUE 0x1502f" in ipq_mdio
    assert "#define IPQ_MDIO_CTRL0_C45_VALUE 0x1512f" in ipq_mdio

    ipq5018_mdio_h = (ROOT / "drivers/net/ipq5018/ipq5018_mdio.h").read_text()
    assert "0x1500F" in ipq5018_mdio_h


def run_board_reset_and_mdio_test(tmp: Path) -> None:
    ipq5018_c = (ROOT / "board/qca/arm/ipq5018/ipq5018.c").read_text()
    fn_mdio = extract_function(ipq5018_c, "static void set_ext_mdio_gpio(int node)")
    fn_reset = extract_function(ipq5018_c, "static void reset_s17c_switch_gpio(int gpio)")

    src = f"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CONFIG_TARGET_IPQ5018_H3C_HW_A 1
#define CONFIG_H3C_LAYOUT_NX54 1
#define CONFIG_H3C_IPQ5018_COMMON 1

struct mock_gd {{ const void *fdt_blob; }};
static struct mock_gd g_gd;
#define gd (&g_gd)

enum ev_type {{ EV_REFCLK, EV_FORCEMODE, EV_WRITE, EV_DELAY }};
struct ev {{
    enum ev_type type;
    uintptr_t addr;
    unsigned int val;
}};

static struct ev events[32];
static int ev_n;
static unsigned int mock_drv_ma = 8;

#define GPIO_CONFIG_ADDR(g) ((uintptr_t)(0x10000U + (g) * 0x100U))
#define GPIO_IN_OUT_ADDR(g) ((uintptr_t)(0x20000U + (g) * 0x100U))

static void ppe_uniphy_refclk_set(void) {{
    events[ev_n++] = (struct ev){{ EV_REFCLK, 0, 0 }};
}}
static void ppe_uniphy_set_forceMode(void) {{
    events[ev_n++] = (struct ev){{ EV_FORCEMODE, 0, 0 }};
}}
static void writel(unsigned int val, uintptr_t addr) {{
    events[ev_n++] = (struct ev){{ EV_WRITE, addr, val }};
}}
#define writel(v, a) writel((unsigned int)(v), (uintptr_t)(a))
static void mdelay(unsigned int ms) {{
    events[ev_n++] = (struct ev){{ EV_DELAY, 0, ms }};
}}
static unsigned int fdtdec_get_uint(const void *blob, int node,
                                    const char *prop, unsigned int def) {{
    (void)blob; (void)node;
    if (!strcmp(prop, "ext_mdio_drive_ma"))
        return mock_drv_ma;
    return def;
}}
static int fdtdec_get_int_array(const void *blob, int node,
                                const char *prop, unsigned int *arr, int cnt) {{
    (void)blob; (void)node; (void)cnt;
    if (!strcmp(prop, "ext_mdio_gpio")) {{
        arr[0] = 36;
        arr[1] = 37;
        return 0;
    }}
    return -1;
}}

{fn_mdio}

{fn_reset}

int main(void) {{
    /* 1. NX54 8 mA MDIO drive strength preserved (cfg = 0x7 | (3 << 6) = 0xc7). */
    ev_n = 0;
    mock_drv_ma = 8;
    set_ext_mdio_gpio(0);
    assert(ev_n == 2);
    assert(events[0].type == EV_WRITE && events[0].addr == GPIO_CONFIG_ADDR(36) && events[0].val == 0xc7U);
    assert(events[1].type == EV_WRITE && events[1].addr == GPIO_CONFIG_ADDR(37) && events[1].val == 0xc7U);

    /* Default 2 mA remains 0x7. */
    ev_n = 0;
    mock_drv_ma = 2;
    set_ext_mdio_gpio(0);
    assert(ev_n == 2);
    assert(events[0].val == 0x7U && events[1].val == 0x7U);

    /* 2. QCA8337 GPIO39 reset release waits 100 ms even under H3C_IPQ5018_COMMON. */
    ev_n = 0;
    reset_s17c_switch_gpio(39);
    assert(ev_n == 7);
    assert(events[0].type == EV_REFCLK);
    assert(events[1].type == EV_FORCEMODE);
    assert(events[2].type == EV_WRITE && events[2].addr == GPIO_CONFIG_ADDR(39) && events[2].val == 0x203U);
    assert(events[3].type == EV_WRITE && events[3].addr == GPIO_IN_OUT_ADDR(39) && events[3].val == 0x0U);
    assert(events[4].type == EV_DELAY && events[4].val == 500U);
    assert(events[5].type == EV_WRITE && events[5].addr == GPIO_IN_OUT_ADDR(39) && events[5].val == 0x2U);
    assert(events[6].type == EV_DELAY && events[6].val == 100U);

    puts("PASS: board GPIO39 post-reset wait & 8 mA MDIO drive");
    return 0;
}}
"""
    c_file = tmp / "board_reset_test.c"
    exe = tmp / "board_reset_test"
    c_file.write_text(src)
    subprocess.run(
        ["cc", "-std=c99", "-Wall", "-Wextra", "-Werror", str(c_file), "-o", str(exe)],
        check=True,
    )
    subprocess.run([str(exe)], check=True)


def run_phy_id_retry_test(tmp: Path) -> None:
    gmac_c = (ROOT / "drivers/net/ipq5018/ipq5018_gmac.c").read_text()
    start = gmac_c.index("#define IPQ5018_PHY_ID_MAX_ATTEMPTS")
    end = gmac_c.index("\nint ipq_gmac_init(", start)
    phy_helpers = gmac_c[start:end]

    src = f"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <errno.h>

#define QCA_PHY_ID1 2
#define QCA_PHY_ID2 3
#define QCA_8337    0x004DD036U
#define GEPHY       0x004DD0C0U

struct read_step {{ int id1; int id2; }};
static const struct read_step *steps;
static int step_count, step_idx, ext_reads, int_reads, delay_calls, total_delay_ms;

static int read_seq(int reg, int *counter) {{
    int idx = step_idx < step_count ? step_idx : step_count - 1;
    int val = (reg == QCA_PHY_ID1) ? steps[idx].id1 : steps[idx].id2;
    (*counter)++;
    if (reg == QCA_PHY_ID2)
        step_idx++;
    return val;
}}

static int ipq_mdio_read(int addr, int reg, unsigned short *data) {{
    (void)addr; (void)data;
    return read_seq(reg, &ext_reads);
}}
static int ipq5018_mdio_read(int addr, int reg, unsigned short *data) {{
    (void)addr; (void)data;
    return read_seq(reg, &int_reads);
}}
static void mdelay(unsigned int ms) {{
    delay_calls++;
    total_delay_ms += (int)ms;
}}

{phy_helpers}

static void reset_seq(const struct read_step *s, int n) {{
    steps = s; step_count = n; step_idx = 0;
    ext_reads = int_reads = delay_calls = total_delay_ms = 0;
}}

int main(void) {{
    /* 1. Immediate QCA8337 response: 1 attempt, 0 delays. */
    const struct read_step s_ok[] = {{ {{ 0x004d, 0xd036 }} }};
    reset_seq(s_ok, 1);
    assert(ipq5018_read_phy_id(1, 0, 1, IPQ5018_PHY_ID_MAX_ATTEMPTS) == QCA_8337);
    assert(ext_reads == 2 && int_reads == 0 && delay_calls == 0);

    /* 2. Transient 0xffff / 0x0000 / -ETIMEDOUT / partial corrupt -> recovers on 5th try. */
    const struct read_step s_recover[] = {{
        {{ 0xffff, 0xffff }},
        {{ 0x0000, 0x0000 }},
        {{ -ETIMEDOUT, -ETIMEDOUT }},
        {{ 0x004d, 0xffff }},
        {{ 0x004d, 0xd036 }},
    }};
    reset_seq(s_recover, 5);
    assert(ipq5018_read_phy_id(1, 0, 1, IPQ5018_PHY_ID_MAX_ATTEMPTS) == QCA_8337);
    assert(ext_reads == 10 && delay_calls == 4 && total_delay_ms == 4 * IPQ5018_PHY_ID_RETRY_DELAY_MS);

    /* 3. Unresponsive PHY stops deterministically at bounded max_attempts. */
    const struct read_step s_dead[] = {{ {{ 0xffff, 0xffff }} }};
    reset_seq(s_dead, 1);
    assert(ipq5018_read_phy_id(1, 0, 1, IPQ5018_PHY_ID_MAX_ATTEMPTS) == 0xffffffffU);
    assert(ext_reads == 2 * IPQ5018_PHY_ID_MAX_ATTEMPTS);
    assert(delay_calls == IPQ5018_PHY_ID_MAX_ATTEMPTS - 1);
    assert(total_delay_ms == (IPQ5018_PHY_ID_MAX_ATTEMPTS - 1) * IPQ5018_PHY_ID_RETRY_DELAY_MS);

    /* 4. Persistent -ETIMEDOUT is bounded and returns invalid 0xffffffff. */
    const struct read_step s_timeout[] = {{ {{ -ETIMEDOUT, -ETIMEDOUT }} }};
    reset_seq(s_timeout, 1);
    assert(ipq5018_read_phy_id(1, 0, 1, IPQ5018_PHY_ID_MAX_ATTEMPTS) == 0xffffffffU);
    assert(ext_reads == 2 * IPQ5018_PHY_ID_MAX_ATTEMPTS);
    assert(delay_calls == IPQ5018_PHY_ID_MAX_ATTEMPTS - 1);

    /* 5. Internal GEPHY on unit 0 uses ipq5018_mdio_read and retries partial-invalid IDs. */
    const struct read_step s_gephy[] = {{
        {{ 0xffff, 0xffff }},
        {{ 0x004d, 0xffff }},
        {{ 0x004d, 0x0000 }},
        {{ 0xffff, 0xd0c0 }},
        {{ 0x0000, 0xd0c0 }},
        {{ 0x004d, -ETIMEDOUT }},
        {{ 0x004d, 0xd0c0 }},
    }};
    reset_seq(s_gephy, 7);
    assert(ipq5018_read_phy_id(0, 7, 0, IPQ5018_PHY_ID_MAX_ATTEMPTS) == GEPHY);
    assert(int_reads == 14 && ext_reads == 0 && delay_calls == 6);

    /* 5b. Persistent partial-invalid PHY ID (id2=0xffff or 0x0000) retries bounded max_attempts. */
    const struct read_step s_partial_ffff[] = {{ {{ 0x004d, 0xffff }} }};
    reset_seq(s_partial_ffff, 1);
    assert(ipq5018_read_phy_id(0, 7, 0, IPQ5018_PHY_ID_MAX_ATTEMPTS) == 0x004dffffU);
    assert(int_reads == 2 * IPQ5018_PHY_ID_MAX_ATTEMPTS && delay_calls == IPQ5018_PHY_ID_MAX_ATTEMPTS - 1);

    const struct read_step s_partial_0000[] = {{ {{ 0x004d, 0x0000 }} }};
    reset_seq(s_partial_0000, 1);
    assert(ipq5018_read_phy_id(0, 7, 0, IPQ5018_PHY_ID_MAX_ATTEMPTS) == 0x004d0000U);
    assert(int_reads == 2 * IPQ5018_PHY_ID_MAX_ATTEMPTS && delay_calls == IPQ5018_PHY_ID_MAX_ATTEMPTS - 1);

    /* 6. SFP port (max_attempts = 1) does not retry or sleep. */
    reset_seq(s_dead, 1);
    assert(ipq5018_read_phy_id(1, 0, 0, 1) == 0xffffffffU);
    assert(ext_reads == 2 && delay_calls == 0);

    puts("PASS: PHY ID bounded retry");
    return 0;
}}
"""
    c_file = tmp / "phy_retry_test.c"
    exe = tmp / "phy_retry_test"
    c_file.write_text(src)
    subprocess.run(
        ["cc", "-std=c99", "-Wall", "-Wextra", "-Werror", str(c_file), "-o", str(exe)],
        check=True,
    )
    subprocess.run([str(exe)], check=True)


def run_failsafe_and_policy_integration(tmp: Path) -> None:
    inc = tmp / "stub_inc"
    (inc / "asm").mkdir(parents=True)
    (inc / "asm/arch-qca-common").mkdir(parents=True)
    (inc / "dt-bindings/qcom").mkdir(parents=True)
    (inc / "linux").mkdir(parents=True)
    (inc / "net").mkdir(parents=True)
    (inc / "u-boot").mkdir(parents=True)
    (inc / "failsafe").mkdir(parents=True)

    (inc / "common.h").write_text(r"""
#ifndef _STUB_COMMON_H
#define _STUB_COMMON_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#define EINTR 4
#define ENODEV 19
#define ETIMEDOUT 110

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef unsigned long ulong;
typedef int cmd_tbl_t;
typedef int bd_t;

#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define CMD_RET_SUCCESS 0
#define CMD_RET_FAILURE 1
#define CMD_RET_USAGE   2
#define U_BOOT_CMD(name, maxargs, rep, cmd, usage, help)

struct global_data { bd_t *bd; };
extern struct global_data *gd;
#define DECLARE_GLOBAL_DATA_PTR extern struct global_data *gd

enum eth_state_t { ETH_STATE_INIT = 0, ETH_STATE_PASSIVE, ETH_STATE_ACTIVE };
struct eth_device {
    char name[16];
    unsigned char enetaddr[6];
    enum eth_state_t state;
    struct eth_device *next;
    int (*init)(struct eth_device *, bd_t *);
    void (*halt)(struct eth_device *);
    int (*recv)(struct eth_device *);
};

struct in_addr { u32 s_addr; };
extern struct in_addr net_ip;

static inline u32 ntohl(u32 v) {
    return ((v & 0xffU) << 24) | ((v & 0xff00U) << 8) |
           ((v & 0xff0000U) >> 8) | ((v & 0xff000000U) >> 24);
}

#define getenv ub_getenv
#define setenv ub_setenv
const char *ub_getenv(const char *k);
int ub_setenv(const char *k, const char *v);
int run_command(const char *cmd, int flags);
int ctrlc(void);
void udelay(unsigned long us);
void mdelay(unsigned long ms);
ulong get_timer(ulong base);
u64 get_ticks(void);
u32 readl(const void *p);
void writel(u32 v, void *p);
int gpio_get_value(unsigned int gpio);
int h3c_nand_ecc_ready(void);
int do_reset(cmd_tbl_t *c, int f, int argc, char *const argv[]);

struct eth_device *eth_get_dev(void);
struct eth_device *eth_get_dev_by_name(const char *name);
struct eth_device *eth_get_dev_by_index(int idx);
void eth_set_current(void);
int eth_is_on_demand_init(void);
int eth_init(void);
void eth_init_state_only(void);
void eth_halt(void);
int eth_rx(void);
void net_init(void);
#endif
""")

    (inc / "asm/errno.h").write_text("#include <common.h>\n")
    (inc / "asm/io.h").write_text("#include <common.h>\n")
    (inc / "asm/arch-qca-common/gpio.h").write_text(
        "#include <common.h>\n#define GPIO_CONFIG_ADDR(g) ((uintptr_t)(g) * 0x1000U)\n"
    )
    (inc / "dt-bindings/qcom/gpio-ipq5018.h").write_text(
        "#define GPIO_PULL_UP 3U\n#define GPIO_INPUT 0U\n#define GPIO_8MA 3U\n#define GPIO_OE_DISABLE 0U\n"
    )
    (inc / "command.h").write_text("#include <common.h>\n")
    (inc / "console.h").write_text("#include <common.h>\n")
    (inc / "malloc.h").write_text("#include <stdlib.h>\n")
    (inc / "version.h").write_text("\n")
    (inc / "linux/sizes.h").write_text("\n")
    (inc / "u-boot/crc.h").write_text("static inline u32 crc32(u32 c, const void *p, u32 l) { (void)p; (void)l; return c; }\n")
    (inc / "ipq_api.h").write_text("bool get_enable_state(const char *k, bool def);\n")
    (inc / "ipq_led.h").write_text("void led_on(const char *l);\nvoid led_off(const char *l);\nvoid led_all_off(void);\n")
    (inc / "h3c_nand_ecc.h").write_text("int h3c_nand_ecc_ready(void);\n")
    (inc / "rt3000_b_layout.h").write_text("""
#ifndef _STUB_RT3_LAYOUT_H
#define _STUB_RT3_LAYOUT_H
enum { RT3_LAYOUT_UNKNOWN = 0, RT3_LAYOUT_DUAL = 1, RT3_LAYOUT_SINGLE = 2 };
struct rt3_partition { const char *name; unsigned long long offset; };
struct rt3_layout { int mode; };
static inline int rt3_layout_read(struct rt3_layout *l) { l->mode = RT3_LAYOUT_DUAL; return 0; }
static inline int rt3_layout_default_target(const struct rt3_layout *l, int idx, const struct rt3_partition **p) {
    static const struct rt3_partition p0 = { "rootfs", 0 };
    (void)l; (void)idx; *p = &p0; return 0;
}
#endif
""")
    (inc / "rt3000_b_metadata.h").write_text("#ifndef _STUB_RT3_MD_H\n#define _STUB_RT3_MD_H\nenum rt3_md_target { RT3_MD_NONE = 0 };\n#endif\n")
    (inc / "net/tcp.h").write_text(
        "void tcp_reset_all_conn(void);\nvoid tcp_start(void);\nint tcp_periodic_check(void);\n"
    )
    (inc / "net/httpd.h").write_text("""
#ifndef _STUB_HTTPD_H
#define _STUB_HTTPD_H
struct httpd_instance { int port; };
struct httpd_response { int dummy; };
struct httpd_instance *httpd_find_instance(int port);
void httpd_free_instance(struct httpd_instance *inst);
struct httpd_instance *httpd_create_instance(int port);
#endif
""")
    (inc / "net/dhcpd.h").write_text(
        "void dhcpd_start(void);\nbool dhcpd_is_running(void);\nvoid dhcpd_stop(void);\n"
    )
    (inc / "net/telnetd.h").write_text(
        "void telnetd_start(u16 port);\nu16 telnetd_get_port_from_env(void);\n"
        "bool telnetd_is_running(void);\nvoid telnetd_stop(void);\n"
    )

    # Copy real failsafe.h into stub_inc/failsafe/ so failsafe.c uses the real header
    (inc / "failsafe/failsafe.h").write_text((ROOT / "include/failsafe/failsafe.h").read_text())
    (inc / "h3c_boot_policy.h").write_text((ROOT / "include/h3c_boot_policy.h").read_text())
    (inc / "fs.h").write_text("\n")
    (inc / "modules").mkdir()
    (inc / "modules/modules.h").write_text("""
void index_register_uri_handlers(struct httpd_instance *i);
void html_register_uri_handlers(struct httpd_instance *i);
void backup_register_uri_handlers(struct httpd_instance *i);
void env_register_uri_handlers(struct httpd_instance *i);
void mibib_register_uri_handlers(struct httpd_instance *i);
void misc_register_uri_handlers(struct httpd_instance *i);
void network_register_uri_handlers(struct httpd_instance *i);
void sysinfo_register_uri_handlers(struct httpd_instance *i);
void buttons_h3c_hw_a_register_uri_handlers(struct httpd_instance *i);
void buttons_rt3000_b_register_uri_handlers(struct httpd_instance *i);
void firmware_rt3000_b_register_uri_handlers(struct httpd_instance *i);
void slots_rt3000_b_register_uri_handlers(struct httpd_instance *i);
void rt3_metadata_register_uri_handlers(struct httpd_instance *i);
void boot_default_rt3000_b_register_uri_handlers(struct httpd_instance *i);
void syslog_register_uri_handlers(struct httpd_instance *i);
void upgrade_register_uri_handlers(struct httpd_instance *i);
void webterm_register_uri_handlers(struct httpd_instance *i);
""")

    driver_c = r"""
#include <common.h>
#include <failsafe/failsafe.h>
#include <h3c_boot_policy.h>
#include <net/tcp.h>
#include <net/httpd.h>
#include <net/dhcpd.h>
#include <net/telnetd.h>
#include <modules/modules.h>

static struct global_data g_gd;
struct global_data *gd = &g_gd;
struct in_addr net_ip = { 0x010aa8c0U };

bool auto_action_pending;
const void *upload_data;
upgrade_type_t upgrade_type = WEBFAILSAFE_UPGRADE_TYPE_UNKNOWN;
extern int start_web_failsafe(void);

/* Stub URI handlers */
#define STUB_HANDLER(fn) void fn(struct httpd_instance *i) { (void)i; }
STUB_HANDLER(index_register_uri_handlers)
STUB_HANDLER(html_register_uri_handlers)
STUB_HANDLER(backup_register_uri_handlers)
STUB_HANDLER(env_register_uri_handlers)
STUB_HANDLER(mibib_register_uri_handlers)
STUB_HANDLER(misc_register_uri_handlers)
STUB_HANDLER(network_register_uri_handlers)
STUB_HANDLER(sysinfo_register_uri_handlers)
STUB_HANDLER(buttons_h3c_hw_a_register_uri_handlers)
STUB_HANDLER(buttons_rt3000_b_register_uri_handlers)
STUB_HANDLER(firmware_rt3000_b_register_uri_handlers)
STUB_HANDLER(slots_rt3000_b_register_uri_handlers)
STUB_HANDLER(rt3_metadata_register_uri_handlers)
STUB_HANDLER(boot_default_rt3000_b_register_uri_handlers)
STUB_HANDLER(syslog_register_uri_handlers)
STUB_HANDLER(upgrade_register_uri_handlers)
STUB_HANDLER(webterm_register_uri_handlers)

/* Simple key-value ENV */
static struct { char k[32]; char v[64]; int used; } env_tbl[16];

const char *getenv(const char *k) {
    for (int i = 0; i < 16; i++)
        if (env_tbl[i].used && !strcmp(env_tbl[i].k, k))
            return env_tbl[i].v;
    return NULL;
}

int setenv(const char *k, const char *v) {
    for (int i = 0; i < 16; i++) {
        if (env_tbl[i].used && !strcmp(env_tbl[i].k, k)) {
            if (!v) { env_tbl[i].used = 0; return 0; }
            snprintf(env_tbl[i].v, sizeof(env_tbl[i].v), "%s", v);
            return 0;
        }
    }
    if (!v) return 0;
    for (int i = 0; i < 16; i++) {
        if (!env_tbl[i].used) {
            env_tbl[i].used = 1;
            snprintf(env_tbl[i].k, sizeof(env_tbl[i].k), "%s", k);
            snprintf(env_tbl[i].v, sizeof(env_tbl[i].v), "%s", v);
            return 0;
        }
    }
    return -1;
}

/* Event log for strict ordering assertions */
static char ev_log[128][32];
static int ev_cnt;
static void log_ev(const char *s) {
    if (ev_cnt < 128)
        snprintf(ev_log[ev_cnt++], sizeof(ev_log[0]), "%s", s);
}
static int find_ev(const char *s) {
    for (int i = 0; i < ev_cnt; i++)
        if (!strcmp(ev_log[i], s))
            return i;
    return -1;
}
static int count_ev(const char *s) {
    int c = 0;
    for (int i = 0; i < ev_cnt; i++)
        if (!strcmp(ev_log[i], s))
            c++;
    return c;
}

/* Clock & Ctrl+C */
static ulong now_ms;
static ulong abort_after_ms;
static ulong failsafe_start_ms;
static int httpd_calls;

ulong get_timer(ulong base) { return now_ms - base; }
u64 get_ticks(void) { return (u64)now_ms * 1000ULL; }
void udelay(unsigned long us) { now_ms += (us + 999UL) / 1000UL; }
void mdelay(unsigned long ms) { now_ms += ms; }
int ctrlc(void) { return abort_after_ms && (now_ms - failsafe_start_ms) >= abort_after_ms; }

/* GPIO mock for h3c_boot_policy.c */
static u32 gpio_cfg;
static int reset_levels[20], reset_reads, nand_ready = 1;
static ulong reset_hold_ms, mesh_hold_ms;
u32 readl(const void *p) { (void)p; return gpio_cfg; }
void writel(u32 v, void *p) { (void)p; gpio_cfg = v; }
int h3c_nand_ecc_ready(void) { return nand_ready; }
int gpio_get_value(unsigned int gpio) {
    if (gpio == 38)
        return now_ms < mesh_hold_ms ? 0 : 1;
    if (reset_reads < 20)
        return reset_levels[reset_reads++];
    reset_reads++;
    return now_ms < reset_hold_ms ? 0 : 1;
}

/* LEDs */
static int blink_led_on_cnt;
void led_all_off(void) { log_ev("led_all_off"); }
void led_on(const char *l) {
    char buf[32];
    snprintf(buf, sizeof(buf), "led_on:%s", l);
    log_ev(buf);
    if (!strcmp(l, "blink_led"))
        blink_led_on_cnt++;
}
void led_off(const char *l) { (void)l; }

/* Ethernet mock matching real net/eth.c ethrotate/ethact semantics */
static struct eth_device dev_eth0, dev_eth1;
static struct eth_device *eth_cur;
static int have_eth0, have_eth1;
static int eth0_init_calls, eth1_init_calls;
static ulong eth0_link_at_ms, eth1_link_at_ms;
static int eth0_can_link, eth1_can_link;
static char active_at_tcp_start[16];
static int net_init_calls;

static int mock_eth0_init(struct eth_device *d, bd_t *b) {
    (void)d; (void)b;
    eth0_init_calls++;
    if (eth0_can_link && (now_ms - failsafe_start_ms) >= eth0_link_at_ms) {
        log_ev("eth0_init_ok");
        return 0;
    }
    return -1;
}
static int mock_eth1_init(struct eth_device *d, bd_t *b) {
    (void)d; (void)b;
    eth1_init_calls++;
    if (eth1_can_link && (now_ms - failsafe_start_ms) >= eth1_link_at_ms) {
        log_ev("eth1_init_ok");
        return 0;
    }
    return -1;
}
static void mock_eth_halt(struct eth_device *d) { (void)d; }
static int mock_eth_recv(struct eth_device *d) { (void)d; return 0; }

struct eth_device *eth_get_dev(void) { return eth_cur; }
struct eth_device *eth_get_dev_by_name(const char *name) {
    if (!name) return NULL;
    if (have_eth0 && !strcmp(name, "eth0")) return &dev_eth0;
    if (have_eth1 && !strcmp(name, "eth1")) return &dev_eth1;
    return NULL;
}
struct eth_device *eth_get_dev_by_index(int idx) {
    if (idx == 0 && have_eth0) return &dev_eth0;
    if (idx == 1 && have_eth1) return &dev_eth1;
    return NULL;
}
void eth_set_current(void) {
    const char *act = getenv("ethact");
    const char *rot = getenv("ethrotate");
    if (!act) {
        const char *prime = getenv("ethprime");
        eth_cur = prime ? eth_get_dev_by_name(prime) : (have_eth0 ? &dev_eth0 : (have_eth1 ? &dev_eth1 : NULL));
    } else {
        eth_cur = eth_get_dev_by_name(act);
    }
    if (!rot || strcmp(rot, "no") != 0) {
        if (eth_cur) setenv("ethact", eth_cur->name);
        else if (act) setenv("ethact", NULL);
    }
}
static void eth_try_another_mock(void) {
    const char *rot = getenv("ethrotate");
    if (rot && !strcmp(rot, "no"))
        return;
    if (!eth_cur) return;
    eth_cur = eth_cur->next;
    setenv("ethact", eth_cur->name);
}
int eth_is_on_demand_init(void) { return 1; }
int eth_init(void) {
    struct eth_device *old = eth_cur;
    if (!eth_cur) return -ENODEV;
    do {
        if (eth_cur->init(eth_cur, gd->bd) >= 0) {
            eth_cur->state = ETH_STATE_ACTIVE;
            return 0;
        }
        eth_try_another_mock();
    } while (old != eth_cur);
    return -ETIMEDOUT;
}
void eth_init_state_only(void) {}
void eth_halt(void) {
    if (eth_cur) eth_cur->state = ETH_STATE_PASSIVE;
}
int eth_rx(void) { return 0; }
void net_init(void) {
    net_init_calls++;
    log_ev("net_init");
}

/* HTTP / TCP / DHCPD / TELNETD mocks */
static struct httpd_instance g_inst;
static int g_inst_alive;
static bool g_dhcpd, g_telnetd;
struct httpd_instance *httpd_find_instance(int port) { (void)port; return g_inst_alive ? &g_inst : NULL; }
void httpd_free_instance(struct httpd_instance *inst) { (void)inst; g_inst_alive = 0; }
struct httpd_instance *httpd_create_instance(int port) { g_inst.port = port; g_inst_alive = 1; return &g_inst; }
void tcp_reset_all_conn(void) {}
void tcp_start(void) {
    log_ev("tcp_start");
    snprintf(active_at_tcp_start, sizeof(active_at_tcp_start), "%s", eth_cur ? eth_cur->name : "");
}
int tcp_periodic_check(void) { return 1; } /* Exit main loop immediately once started */
void dhcpd_start(void) { g_dhcpd = true; log_ev("dhcpd_start"); }
bool dhcpd_is_running(void) { return g_dhcpd; }
void dhcpd_stop(void) { g_dhcpd = false; }
bool get_enable_state(const char *k, bool def) { (void)k; return def; }
u16 telnetd_get_port_from_env(void) { return 23; }
void telnetd_start(u16 port) { (void)port; g_telnetd = true; log_ev("telnetd_start"); }
bool telnetd_is_running(void) { return g_telnetd; }
void telnetd_stop(void) { g_telnetd = false; }
int do_reset(cmd_tbl_t *c, int f, int argc, char *const argv[]) { (void)c;(void)f;(void)argc;(void)argv; return 0; }
int boot_from_mem(ulong addr) { (void)addr; return 0; }
int rt3_boot_default_set_physical(int selector, char name[16]) { (void)selector; snprintf(name, 16, "rootfs"); return 2; }

static int bootipq_fail;
int run_command(const char *cmd, int flags) {
    (void)flags;
    if (!strcmp(cmd, "httpd")) {
        httpd_calls++;
        failsafe_start_ms = now_ms;
        return start_web_failsafe();
    }
    if (!strcmp(cmd, "bootipq"))
        return bootipq_fail ? CMD_RET_FAILURE : CMD_RET_SUCCESS;
    return CMD_RET_FAILURE;
}

static void reset_world(int with_eth0, int with_eth1) {
    memset(env_tbl, 0, sizeof(env_tbl));
    memset(&dev_eth0, 0, sizeof(dev_eth0));
    memset(&dev_eth1, 0, sizeof(dev_eth1));
    strcpy(dev_eth0.name, "eth0");
    strcpy(dev_eth1.name, "eth1");
    dev_eth0.init = mock_eth0_init; dev_eth0.halt = mock_eth_halt; dev_eth0.recv = mock_eth_recv;
    dev_eth1.init = mock_eth1_init; dev_eth1.halt = mock_eth_halt; dev_eth1.recv = mock_eth_recv;
    have_eth0 = with_eth0;
    have_eth1 = with_eth1;
    if (with_eth0 && with_eth1) {
        dev_eth0.next = &dev_eth1;
        dev_eth1.next = &dev_eth0;
        eth_cur = &dev_eth0;
    } else if (with_eth0) {
        dev_eth0.next = &dev_eth0;
        eth_cur = &dev_eth0;
    } else if (with_eth1) {
        dev_eth1.next = &dev_eth1;
        eth_cur = &dev_eth1;
    } else {
        eth_cur = NULL;
    }
    now_ms = 0; failsafe_start_ms = 0; abort_after_ms = 0;
    ev_cnt = 0; blink_led_on_cnt = 0; httpd_calls = 0;
    eth0_init_calls = eth1_init_calls = 0;
    eth0_can_link = eth1_can_link = 0;
    eth0_link_at_ms = eth1_link_at_ms = 0;
    active_at_tcp_start[0] = 0;
    net_init_calls = 0;
    bootipq_fail = 0;
    nand_ready = 1;
    reset_reads = 0; reset_hold_ms = 0; mesh_hold_ms = 0;
    for (int i = 0; i < 20; i++) reset_levels[i] = 1;
    failsafe_set_wan_fallback(0);
}

int main(void) {
#if defined(TEST_FORCED_WEB)
    /* RAM rescue (forced_web): NEVER opens WAN even if WAN is up and LAN is down. */
    reset_world(1, 1);
    eth0_can_link = 1; eth0_link_at_ms = 0;
    eth1_can_link = 0;
    abort_after_ms = 8000;
    h3c_release_autoboot();
    assert(httpd_calls == 1);
    assert(eth0_init_calls == 0);
    assert(eth1_init_calls > 0);
    assert(blink_led_on_cnt == 0);
    assert(find_ev("tcp_start") < 0);
    puts("PASS: RAM rescue forced_web stays LAN-only and keeps ready LED off");
#elif defined(CONFIG_TARGET_IPQ5018_H3C_HW_D)
    /* HW-D: even explicit 3-flash physical button rescue NEVER opens WAN. */
    reset_world(1, 1);
    for (int i = 0; i < 20; i++) reset_levels[i] = 0;
    reset_hold_ms = 100000;
    eth0_can_link = 1; eth0_link_at_ms = 0;
    eth1_can_link = 0;
    abort_after_ms = 8000;
    h3c_release_autoboot();
    assert(httpd_calls == 1);
    assert(eth0_init_calls == 0);
    assert(eth1_init_calls > 0);
    assert(blink_led_on_cnt == 0);
    assert(!strcmp(getenv("ethrotate"), "no"));
    puts("PASS: HW-D explicit button rescue stays strictly LAN-only");
#else
    /* 1. Unattended bootipq failure: WAN up, LAN down -> MUST NOT open WAN, ready LED off. */
    reset_world(1, 1);
    bootipq_fail = 1;
    eth0_can_link = 1; eth0_link_at_ms = 0;
    eth1_can_link = 0;
    abort_after_ms = 8000;
    h3c_release_autoboot();
    assert(httpd_calls == 1);
    assert(eth0_init_calls == 0);
    assert(eth1_init_calls > 0);
    assert(blink_led_on_cnt == 0);
    assert(find_ev("tcp_start") < 0);
    assert(!strcmp(getenv("ethrotate"), "no"));

    /* 2. Unconfirmed NAND ECC (unattended): WAN up, LAN down -> MUST NOT open WAN. */
    reset_world(1, 1);
    nand_ready = 0;
    eth0_can_link = 1; eth0_link_at_ms = 0;
    eth1_can_link = 0;
    abort_after_ms = 8000;
    h3c_release_autoboot();
    assert(httpd_calls == 1 && eth0_init_calls == 0 && blink_led_on_cnt == 0);

    /* 3. GPIO bounce (H3C_RESET_UNKNOWN): WAN up, LAN down -> fails closed to LAN-only. */
    reset_world(1, 1);
    for (int i = 0; i < 20; i++) reset_levels[i] = i % 2;
    eth0_can_link = 1; eth0_link_at_ms = 0;
    eth1_can_link = 0;
    abort_after_ms = 8000;
    h3c_release_autoboot();
    assert(httpd_calls == 1 && eth0_init_calls == 0 && blink_led_on_cnt == 0);

    /* 4. Direct httpd call with ethrotate UNSET in ENV: MUST NOT open WAN by default! */
    reset_world(1, 1);
    assert(getenv("ethrotate") == NULL);
    eth0_can_link = 1; eth0_link_at_ms = 0;
    eth1_can_link = 0;
    abort_after_ms = 8000;
    failsafe_start_ms = now_ms;
    assert(start_web_failsafe() == CMD_RET_FAILURE);
    assert(eth0_init_calls == 0);
    assert(eth1_init_calls > 0);
    assert(blink_led_on_cnt == 0);

    /* 5. Explicit 3-flash physical button rescue (MESH/WPS on NX54):
     *    BOTH cables plugged (WAN up at 0 s, LAN links at 3 s) -> LAN wins!
     *    Ready LED turns on ONLY AFTER eth1 + tcp + dhcpd + telnetd start. */
    reset_world(1, 1);
    for (int i = 0; i < 20; i++) reset_levels[i] = 0;
    reset_hold_ms = 100000;
    eth0_can_link = 1; eth0_link_at_ms = 0;
    eth1_can_link = 1; eth1_link_at_ms = 3000;
    h3c_release_autoboot();
    assert(httpd_calls == 1);
    assert(eth0_init_calls == 0);
    assert(!strcmp(active_at_tcp_start, "eth1"));
    assert(blink_led_on_cnt == 1);
    {
        int i_eth = find_ev("eth1_init_ok");
        int i_tcp = find_ev("tcp_start");
        int i_dhcp = find_ev("dhcpd_start");
        int i_tel = find_ev("telnetd_start");
        int i_led = find_ev("led_on:blink_led");
        assert(i_eth >= 0 && i_tcp > i_eth && i_dhcp > i_tcp && i_tel > i_dhcp && i_led > i_tel);
    }
    /* ethrotate restored to "no" after exit. */
    assert(!strcmp(getenv("ethrotate"), "no"));
    assert(!strcmp(getenv("ethact"), "eth1"));

    /* 6. Explicit 3-flash physical button rescue (RESET on GPIO38 / NX54):
     *    LAN dead/unplugged, WAN up -> waits 6 s LAN grace, then falls back to eth0!
     *    Ready LED lights ONLY AFTER eth0 + tcp + dhcpd + telnetd start. */
    reset_world(1, 1);
    mesh_hold_ms = 100000;
    eth0_can_link = 1; eth0_link_at_ms = 0;
    eth1_can_link = 0;
    h3c_release_autoboot();
    assert(httpd_calls == 1);
    assert(eth1_init_calls >= 6);
    assert(eth0_init_calls == 1);
    assert(!strcmp(active_at_tcp_start, "eth0"));
    assert(net_init_calls >= 2); /* refreshed MAC after rotating to eth0 */
    assert(blink_led_on_cnt == 1);
    {
        int i_eth = find_ev("eth0_init_ok");
        int i_tcp = find_ev("tcp_start");
        int i_led = find_ev("led_on:blink_led");
        assert(i_eth >= 0 && i_tcp > i_eth && i_led > i_tcp);
    }
    /* One-shot: subsequent direct httpd call CANNOT fall back to WAN. */
    assert(!strcmp(getenv("ethrotate"), "no"));
    eth0_init_calls = 0; eth1_init_calls = 0; blink_led_on_cnt = 0;
    abort_after_ms = 8000;
    failsafe_start_ms = now_ms;
    assert(start_web_failsafe() == CMD_RET_FAILURE);
    assert(eth0_init_calls == 0 && blink_led_on_cnt == 0);

    /* 7. Missing eth1 device (only eth0 registered):
     *    Default/unattended MUST refuse eth0 (-ENODEV) and keep ready LED off. */
    reset_world(1, 0);
    eth0_can_link = 1; eth0_link_at_ms = 0;
    failsafe_start_ms = now_ms;
    assert(start_web_failsafe() == CMD_RET_FAILURE);
    assert(eth0_init_calls == 0 && blink_led_on_cnt == 0);

    /*    Explicit 3-flash button rescue CAN fall back to eth0 when eth1 is absent. */
    reset_world(1, 0);
    for (int i = 0; i < 20; i++) reset_levels[i] = 0;
    reset_hold_ms = 100000;
    eth0_can_link = 1; eth0_link_at_ms = 0;
    h3c_release_autoboot();
    assert(httpd_calls == 1);
    assert(eth0_init_calls == 1);
    assert(!strcmp(active_at_tcp_start, "eth0"));
    assert(blink_led_on_cnt == 1);

    /* 8. Unattended recovery where LAN links up later (at 3 s):
     *    Ready LED stays OFF until LAN actually links up and services start. */
    reset_world(1, 1);
    bootipq_fail = 1;
    eth0_can_link = 1; eth0_link_at_ms = 0;
    eth1_can_link = 1; eth1_link_at_ms = 3000;
    h3c_release_autoboot();
    assert(eth0_init_calls == 0);
    assert(!strcmp(active_at_tcp_start, "eth1"));
    assert(count_ev("led_on:blink_led") == 1);
    assert(find_ev("led_on:blink_led") > find_ev("telnetd_start"));

    puts("PASS: NX54 failsafe/policy WAN exposure guard, LAN-first grace, and deferred ready LED");
#endif
    return 0;
}
"""
    drv = tmp / "failsafe_policy_driver.c"
    drv.write_text(driver_c)

    configs = [
        ("NX54", [
            "-DCONFIG_TARGET_IPQ5018_H3C_HW_A",
            "-DCONFIG_H3C_LAYOUT_NX54",
            "-DCONFIG_H3C_IPQ5018_COMMON",
            "-DCONFIG_FAILSAFE_LAN_FIRST",
            "-DCONFIG_H3C_RELEASE_SYSTEM_DEFAULT",
            "-DCONFIG_H3C_NAND_ECC_COMPAT",
            "-DCONFIG_DHCPD",
            "-DCONFIG_TELNETD",
        ]),
        ("NX54_RAM_RESCUE", [
            "-DCONFIG_TARGET_IPQ5018_H3C_HW_A",
            "-DCONFIG_H3C_LAYOUT_NX54",
            "-DCONFIG_H3C_IPQ5018_COMMON",
            "-DCONFIG_FAILSAFE_LAN_FIRST",
            "-DCONFIG_H3C_RELEASE_SYSTEM_DEFAULT",
            "-DCONFIG_H3C_NAND_ECC_COMPAT",
            "-DCONFIG_H3C_RAM_RESCUE",
            "-DTEST_FORCED_WEB",
            "-DCONFIG_DHCPD",
            "-DCONFIG_TELNETD",
        ]),
        ("HW_D", [
            "-DCONFIG_TARGET_IPQ5018_H3C_HW_D",
            "-DCONFIG_H3C_IPQ5018_COMMON",
            "-DCONFIG_FAILSAFE_LAN_FIRST",
            "-DCONFIG_H3C_RELEASE_SYSTEM_DEFAULT",
            "-DCONFIG_H3C_NAND_ECC_COMPAT",
            "-DCONFIG_DHCPD",
            "-DCONFIG_TELNETD",
        ]),
    ]

    for name, defs in configs:
        exe = tmp / f"failsafe_policy_{name}"
        cmd = [
            "cc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", "-Wno-sign-compare", "-Wno-unused-parameter", "-Wno-unused-function",
            *defs,
            f"-I{inc}",
            str(ROOT / "failsafe/failsafe.c"),
            str(ROOT / "lib/h3c_boot_policy.c"),
            str(ROOT / "lib/h3c_boot_policy_core.c"),
            str(drv),
            "-o", str(exe),
        ]
        subprocess.run(cmd, check=True)
        subprocess.run([str(exe)], check=True)




def run_link_and_gephy_mdio_test(tmp: Path) -> None:
    """Test real ipq_gephy.c and ipq5018_s17c_Link_Update / ipq5018_phy_link_update
    against MDIO -ETIMEDOUT (-110) and 0xffff floating-bus reads."""
    gmac_c = (ROOT / "drivers/net/ipq5018/ipq5018_gmac.c").read_text()
    fn_s17c_link = extract_function(
        gmac_c, "static int ipq5018_s17c_Link_Update(struct ipq_eth_dev *priv)"
    )
    fn_phy_link = extract_function(
        gmac_c, "static int ipq5018_phy_link_update(struct eth_device *dev)"
    )

    inc = tmp / "gephy_inc"
    (inc / "asm").mkdir(parents=True)
    (inc / "asm-generic").mkdir(parents=True)
    (inc / "common.h").write_text("""
#ifndef _STUB_GEPHY_COMMON_H
#define _STUB_GEPHY_COMMON_H
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef unsigned short ushort;
#endif
""")
    (inc / "net.h").write_text("\n")
    (inc / "asm-generic/errno.h").write_text("""
#define EIO 5
#define ENOMEM 12
#define ENODEV 19
#define EINVAL 22
#define ETIMEDOUT 110
""")
    (inc / "asm/io.h").write_text("\n")
    (inc / "malloc.h").write_text("#include <stdlib.h>\n")
    (inc / "phy.h").write_text("\n")

    driver = f"""
#include <common.h>
#include <asm-generic/errno.h>
#include "ipq_gephy.h"
#include "ipq_phy.h"

#define LINK_UP 0x400
#define LINK(_data) ((_data) & LINK_UP ? "Up" : "Down")
#define SPEED(_data) (((_data) >> 14) & 0x3)
#define SPEED_1000M 2
#define SPEED_100M 1
#define DUPLEX(_data) (((_data) & 0x2000) ? "Full" : "Half")
#define PORT_WRAPPER_SGMII0_RGMII4 0
#define PORT_WRAPPER_SGMII_PLUS 1
#define UNIPHY_MISC2_REG_SGMII_MODE 0x70
#define SGMII_PORT_SELECT 1
#define MII_PORT_SELECT 2
#define FES_PORT_SPEED 4

typedef struct {{
    int rtl8367s_switch_enable;
    int switch_port_count;
    char switch_port_phy_address[8];
}} ipq_gmac_board_cfg_t;

struct eth_device {{
    void *priv;
}};

struct ipq_eth_dev {{
    int mac_unit;
    int phy_address;
    int ipq_swith;
    int sfp_tx_gpio;
    int sfp_rx_gpio;
    int sfp_mode;
    u32 speed;
    struct phy_ops *ops;
    ipq_gmac_board_cfg_t *gmac_board_cfg;
}};

extern int ipq_gephy_phy_init(struct phy_ops **ops, u32 phy_id);
extern u8 gephy_phy_get_link_status(u32 dev_id, u32 phy_id);
extern u32 gephy_phy_get_duplex(u32 dev_id, u32 phy_id, fal_port_duplex_t *duplex);
extern u32 gephy_phy_get_speed(u32 dev_id, u32 phy_id, fal_port_speed_t *speed);

static int s17c_port_vals[8];
static int gephy_seq[16];
static int gephy_seq_len, gephy_seq_idx;
static int gephy_write_calls, gephy_write_ret;
static int gephy_enable_calls, speed_clk_calls, uniphy_calls;

int ipq_mdio_read(int mii_id, int regnum, ushort *data) {{
    (void)regnum;
    int v = s17c_port_vals[mii_id & 7];
    if (v >= 0 && data)
        *data = (ushort)v;
    return v;
}}

int ipq5018_mdio_read(int mii_id, int regnum, ushort *data) {{
    (void)mii_id; (void)regnum;
    int idx = gephy_seq_idx < gephy_seq_len ? gephy_seq_idx++ : gephy_seq_len - 1;
    int v = gephy_seq[idx];
    if (v >= 0 && data)
        *data = (ushort)v;
    return v;
}}

int ipq5018_mdio_write(int mii_id, int regnum, u16 data) {{
    (void)mii_id; (void)regnum; (void)data;
    gephy_write_calls++;
    return gephy_write_ret;
}}

static void ipq5018_enable_gephy(void) {{ gephy_enable_calls++; }}
static void ipq5018_gmac0_speed_clock_set(int c1, int c2, int u) {{
    (void)c1; (void)c2; (void)u;
    speed_clk_calls++;
}}
static void ppe_uniphy_mode_set(u32 mode, u32 phy_mode) {{
    (void)mode; (void)phy_mode;
    uniphy_calls++;
}}
static void uniphy_channel0_input_output_6_get(int mode, u32 gpio, u8 *status,
                                               fal_port_speed_t *speed,
                                               fal_port_duplex_t *duplex) {{
    (void)mode; (void)gpio; *status = 1; *speed = FAL_SPEED_10; *duplex = FAL_HALF_DUPLEX;
}}

{fn_s17c_link}

{fn_phy_link}

static void set_gephy_seq(const int *vals, int n) {{
    memcpy(gephy_seq, vals, (size_t)n * sizeof(int));
    gephy_seq_len = n;
    gephy_seq_idx = 0;
    gephy_write_calls = 0;
    gephy_write_ret = 0;
}}

int main(void) {{
    ipq_gmac_board_cfg_t cfg = {{ 0, 4, {{ 0, 1, 2, 3 }} }};
    struct ipq_eth_dev priv;
    struct eth_device dev = {{ &priv }};
    struct phy_ops *ops = NULL;
    fal_port_speed_t spd;
    fal_port_duplex_t dup;

    /* 1. ipq5018_s17c_Link_Update: MDIO -110 / 0xffff / >0xffff MUST NOT report link up. */
    memset(&priv, 0, sizeof(priv));
    priv.gmac_board_cfg = &cfg;
    priv.ipq_swith = 1;

    s17c_port_vals[0] = -ETIMEDOUT;
    s17c_port_vals[1] = -ETIMEDOUT;
    s17c_port_vals[2] = -ETIMEDOUT;
    s17c_port_vals[3] = -ETIMEDOUT;
    assert(ipq5018_s17c_Link_Update(&priv) == 1);

    s17c_port_vals[0] = 0xffff;
    s17c_port_vals[1] = 0xffff;
    s17c_port_vals[2] = 0x1ffff;
    s17c_port_vals[3] = 0x0050;
    assert(ipq5018_s17c_Link_Update(&priv) == 1);

    /* Mixed errors + one valid link-up port -> returns 0 (link up). */
    s17c_port_vals[0] = -ETIMEDOUT;
    s17c_port_vals[1] = 0xffff;
    s17c_port_vals[2] = 0xac00; /* 1000M Full Link Up */
    s17c_port_vals[3] = 0x0000;
    assert(ipq5018_s17c_Link_Update(&priv) == 0);

    /* 2. ipq_gephy.c: MDIO -110 / 0xffff MUST NOT report link up, speed, or duplex. */
    const int err_timeout[] = {{ -ETIMEDOUT }};
    set_gephy_seq(err_timeout, 1);
    assert(gephy_phy_get_link_status(0, 7) == 1);
    set_gephy_seq(err_timeout, 1);
    assert(gephy_phy_get_speed(0, 7, &spd) != 0 && spd == FAL_SPEED_BUTT);
    set_gephy_seq(err_timeout, 1);
    assert(gephy_phy_get_duplex(0, 7, &dup) != 0 && dup == FAL_HALF_DUPLEX);

    const int err_ffff[] = {{ 0xffff }};
    set_gephy_seq(err_ffff, 1);
    assert(gephy_phy_get_link_status(0, 7) == 1);
    set_gephy_seq(err_ffff, 1);
    assert(gephy_phy_get_speed(0, 7, &spd) != 0 && spd == FAL_SPEED_BUTT);
    set_gephy_seq(err_ffff, 1);
    assert(gephy_phy_get_duplex(0, 7, &dup) != 0 && dup == FAL_HALF_DUPLEX);

    /* Valid GEPHY link up: 1000M (0x100) + Full (0x2000) + Link Pass (0x0400) = 0x2500. */
    const int valid_1g[] = {{ 0x2500, 0x2500, 0x2500 }};
    set_gephy_seq(valid_1g, 3);
    assert(gephy_phy_get_link_status(0, 7) == 0);
    assert(gephy_phy_get_speed(0, 7, &spd) == 0 && spd == FAL_SPEED_1000);
    assert(gephy_phy_get_duplex(0, 7, &dup) == 0 && dup == FAL_FULL_DUPLEX);

    /* ipq_gephy_phy_init: MDIO -110 / 0xffff on ENABLE_VGA fails without writing corrupt value. */
    const int init_err[] = {{ 0x004d, 0xd0c0, -ETIMEDOUT }};
    set_gephy_seq(init_err, 3);
    assert(ipq_gephy_phy_init(&ops, 7) < 0);
    assert(ops != NULL && gephy_write_calls == 0);
    free(ops); ops = NULL;

    const int init_ok[] = {{ 0x004d, 0xd0c0, 0x0000 }};
    set_gephy_seq(init_ok, 3);
    assert(ipq_gephy_phy_init(&ops, 7) == 0);
    assert(ops != NULL && gephy_write_calls == 2);

    /* 3. ipq5018_phy_link_update with GEPHY: link-up then MDIO -110 on speed fails safely. */
    memset(&priv, 0, sizeof(priv));
    priv.mac_unit = 0;
    priv.phy_address = 7;
    priv.ops = ops;
    priv.gmac_board_cfg = &cfg;
    gephy_enable_calls = speed_clk_calls = 0;

    const int flaky_seq[] = {{ 0x2500, -ETIMEDOUT }};
    set_gephy_seq(flaky_seq, 2);
    assert(ipq5018_phy_link_update(&dev) == -1);
    assert(gephy_enable_calls == 0 && speed_clk_calls == 0);

    set_gephy_seq(valid_1g, 3);
    assert(ipq5018_phy_link_update(&dev) == 0);
    assert(gephy_enable_calls == 1 && speed_clk_calls == 1);

    /* 4. Unmapped interface (ipq_swith == 0 && ops == NULL) returns -ENODEV. */
    priv.mac_unit = 1;
    priv.ops = NULL;
    priv.ipq_swith = 0;
    assert(ipq5018_phy_link_update(&dev) == -ENODEV);

    free(ops);
    puts("PASS: ipq5018_s17c_Link_Update and ipq_gephy.c MDIO -110/0xffff handling");
    return 0;
}}
"""
    drv = tmp / "gephy_link_driver.c"
    exe = tmp / "gephy_link_test"
    drv.write_text(driver)
    subprocess.run(
        [
            "cc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
            f"-I{inc}",
            f"-I{ROOT / 'drivers/net/ipq_common'}",
            str(ROOT / "drivers/net/ipq_common/ipq_gephy.c"),
            str(drv),
            "-o", str(exe),
        ],
        check=True,
    )
    subprocess.run([str(exe)], check=True)


def run_qca8337_init_and_gmac_probe_test(tmp: Path) -> None:
    """Test real athrs17_phy.c, QCA8337_switch_init, and ipq_gmac_init failure paths:
    failed QCA8337 init must not falsely report available or register zombie eth1,
    must avoid infinite retry spam, and must allow WAN fallback only on explicit button."""
    gmac_c = (ROOT / "drivers/net/ipq5018/ipq5018_gmac.c").read_text()
    fn_s17_init = extract_function(
        gmac_c, "static int QCA8337_switch_init(ipq_gmac_board_cfg_t *gmac_cfg)"
    )
    phy_id_start = gmac_c.index("#define IPQ5018_PHY_ID_MAX_ATTEMPTS")
    phy_id_end = gmac_c.index("\nint ipq_gmac_init(", phy_id_start)
    phy_id_helpers = gmac_c[phy_id_start:phy_id_end]
    fn_gmac_init = extract_function(
        gmac_c, "int ipq_gmac_init(ipq_gmac_board_cfg_t *gmac_cfg)"
    )

    inc = tmp / "qca_inc"
    (inc / "asm/arch-ipq5018").mkdir(parents=True)
    (inc / "asm").mkdir(parents=True, exist_ok=True)
    (inc / "asm/arch-qca-common").mkdir(parents=True)
    (inc / "dt-bindings/qcom").mkdir(parents=True)
    (inc / "linux").mkdir(parents=True)
    (inc / "net").mkdir(parents=True)
    (inc / "u-boot").mkdir(parents=True)
    (inc / "failsafe").mkdir(parents=True)

    (inc / "common.h").write_text("""
#ifndef _STUB_QCA_COMMON_H
#define _STUB_QCA_COMMON_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#define EINTR 4
#define EIO 5
#define ENOMEM 12
#define ENODEV 19
#define EINVAL 22
#define ETIMEDOUT 110
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef unsigned char uchar;
typedef unsigned short ushort;
typedef unsigned long ulong;
typedef unsigned int uint;
typedef int cmd_tbl_t;
typedef int bd_t;
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define CMD_RET_SUCCESS 0
#define CMD_RET_FAILURE 1
#define CMD_RET_USAGE   2
#define U_BOOT_CMD(name, maxargs, rep, cmd, usage, help)
struct global_data { bd_t *bd; };
extern struct global_data *gd;
#define DECLARE_GLOBAL_DATA_PTR extern struct global_data *gd
enum eth_state_t { ETH_STATE_INIT = 0, ETH_STATE_PASSIVE, ETH_STATE_ACTIVE };
struct eth_device {
    char name[16];
    unsigned char enetaddr[6];
    int iobase;
    int index;
    enum eth_state_t state;
    struct eth_device *next;
    int (*init)(struct eth_device *, bd_t *);
    void (*halt)(struct eth_device *);
    int (*send)(struct eth_device *, void *, int);
    int (*recv)(struct eth_device *);
    int (*write_hwaddr)(struct eth_device *);
    void *priv;
};
struct in_addr { u32 s_addr; };
extern struct in_addr net_ip;
static inline u32 ntohl(u32 v) {
    return ((v & 0xffU) << 24) | ((v & 0xff00U) << 8) |
           ((v & 0xff0000U) >> 8) | ((v & 0xff000000U) >> 24);
}
#define getenv ub_getenv
#define setenv ub_setenv
const char *ub_getenv(const char *k);
int ub_setenv(const char *k, const char *v);
int run_command(const char *cmd, int flags);
int ctrlc(void);
void udelay(unsigned long us);
void mdelay(unsigned long ms);
ulong get_timer(ulong base);
u64 get_ticks(void);
u32 readl(const void *p);
void writel(u32 v, void *p);
int gpio_get_value(unsigned int gpio);
int h3c_nand_ecc_ready(void);
int do_reset(cmd_tbl_t *c, int f, int argc, char *const argv[]);
struct eth_device *eth_get_dev(void);
struct eth_device *eth_get_dev_by_name(const char *name);
struct eth_device *eth_get_dev_by_index(int idx);
int eth_register(struct eth_device *dev);
int eth_unregister(struct eth_device *dev);
void eth_set_current(void);
int eth_is_on_demand_init(void);
int eth_init(void);
void eth_init_state_only(void);
void eth_halt(void);
int eth_rx(void);
void net_init(void);
#endif
""")
    (inc / "asm/errno.h").write_text("#include <common.h>\n")
    (inc / "asm/io.h").write_text("#include <common.h>\n")
    (inc / "asm/arch-qca-common/gpio.h").write_text(
        "#include <common.h>\n#define GPIO_CONFIG_ADDR(g) ((uintptr_t)(g) * 0x1000U)\n"
    )
    (inc / "dt-bindings/qcom/gpio-ipq5018.h").write_text(
        "#define GPIO_PULL_UP 3U\n#define GPIO_INPUT 0U\n#define GPIO_8MA 3U\n#define GPIO_OE_DISABLE 0U\n"
    )
    (inc / "command.h").write_text("#include <common.h>\n")
    (inc / "console.h").write_text("#include <common.h>\n")
    (inc / "malloc.h").write_text("#include <stdlib.h>\n")
    (inc / "version.h").write_text("\n")
    (inc / "linux/sizes.h").write_text("\n")
    (inc / "u-boot/crc.h").write_text("static inline u32 crc32(u32 c, const void *p, u32 l) { (void)p; (void)l; return c; }\n")
    (inc / "ipq_api.h").write_text("bool get_enable_state(const char *k, bool def);\n")
    (inc / "ipq_led.h").write_text("void led_on(const char *l);\nvoid led_off(const char *l);\nvoid led_all_off(void);\n")
    (inc / "h3c_nand_ecc.h").write_text("int h3c_nand_ecc_ready(void);\n")
    (inc / "rt3000_b_layout.h").write_text("""
#ifndef _STUB_Q_RT3_LAYOUT_H
#define _STUB_Q_RT3_LAYOUT_H
enum { RT3_LAYOUT_UNKNOWN = 0, RT3_LAYOUT_DUAL = 1, RT3_LAYOUT_SINGLE = 2 };
struct rt3_partition { const char *name; unsigned long long offset; };
struct rt3_layout { int mode; };
static inline int rt3_layout_read(struct rt3_layout *l) { l->mode = RT3_LAYOUT_DUAL; return 0; }
static inline int rt3_layout_default_target(const struct rt3_layout *l, int idx, const struct rt3_partition **p) {
    static const struct rt3_partition p0 = { "rootfs", 0 };
    (void)l; (void)idx; *p = &p0; return 0;
}
#endif
""")
    (inc / "rt3000_b_metadata.h").write_text("#ifndef _STUB_Q_RT3_MD_H\n#define _STUB_Q_RT3_MD_H\nenum rt3_md_target { RT3_MD_NONE = 0 };\n#endif\n")
    (inc / "net/tcp.h").write_text("void tcp_reset_all_conn(void);\nvoid tcp_start(void);\nint tcp_periodic_check(void);\n")
    (inc / "net/httpd.h").write_text("""
#ifndef _STUB_Q_HTTPD_H
#define _STUB_Q_HTTPD_H
struct httpd_instance { int port; };
struct httpd_instance *httpd_find_instance(int port);
void httpd_free_instance(struct httpd_instance *inst);
struct httpd_instance *httpd_create_instance(int port);
#endif
""")
    (inc / "net/dhcpd.h").write_text("void dhcpd_start(void);\nbool dhcpd_is_running(void);\nvoid dhcpd_stop(void);\n")
    (inc / "net/telnetd.h").write_text("void telnetd_start(int p);\nbool telnetd_is_running(void);\nvoid telnetd_stop(void);\nint telnetd_get_port_from_env(void);\n")
    (inc / "failsafe/failsafe.h").write_text("""
#ifndef _STUB_Q_FS_H
#define _STUB_Q_FS_H
#include <common.h>
typedef int upgrade_type_t;
#define WEBFAILSAFE_UPGRADE_TYPE_INITRAMFS 1
void failsafe_set_wan_fallback(int allow);
int start_web_failsafe(void);
void handle_start_led_state(void);
void handle_success_led_state(void);
void handle_fail_led_state(void);
int boot_from_mem(ulong data_addr);
#endif
""")
    (inc / "fs.h").write_text("\n")
    (inc / "modules").mkdir(parents=True)
    (inc / "modules/modules.h").write_text("""
struct httpd_instance;
void index_register_uri_handlers(struct httpd_instance *);
void html_register_uri_handlers(struct httpd_instance *);
void backup_register_uri_handlers(struct httpd_instance *);
void env_register_uri_handlers(struct httpd_instance *);
void mibib_register_uri_handlers(struct httpd_instance *);
void misc_register_uri_handlers(struct httpd_instance *);
void network_register_uri_handlers(struct httpd_instance *);
void sysinfo_register_uri_handlers(struct httpd_instance *);
void buttons_h3c_hw_a_register_uri_handlers(struct httpd_instance *);
void firmware_rt3000_b_register_uri_handlers(struct httpd_instance *);
void slots_rt3000_b_register_uri_handlers(struct httpd_instance *);
void rt3_metadata_register_uri_handlers(struct httpd_instance *);
void boot_default_rt3000_b_register_uri_handlers(struct httpd_instance *);
void syslog_register_uri_handlers(struct httpd_instance *);
void upgrade_register_uri_handlers(struct httpd_instance *);
void webterm_register_uri_handlers(struct httpd_instance *);
""")
    (inc / "asm/arch-ipq5018/athrs17_phy.h").write_text(f"""
#ifndef _STUB_ATHRS17_H
#define _STUB_ATHRS17_H
typedef struct {{
    int unit;
    uintptr_t base;
    int phy_addr;
    int phy_interface_mode;
    int phy_type;
    int phy_external_link;
    int sfp_tx_gpio;
    int sfp_rx_gpio;
    int sfp_mode;
    int rtl8367s_switch_enable;
    int ipq_swith;
    uint32_t mac_pwr;
    int switch_port_count;
    int switch_port_phy_address[8];
}} ipq_gmac_board_cfg_t;
#define S17_MASK_CTRL_REG 0x0000
#define S17_P0PAD_MODE_REG 0x0004
#define S17_P5PAD_MODE_REG 0x0008
#define S17_P6PAD_MODE_REG 0x000c
#define S17_PWS_REG 0x0010
#define S17_GLOBAL_INT0_REG 0x0020
#define S17_MODULE_EN_REG 0x0030
#define S17_P0STATUS_REG 0x007c
#define S17_P6STATUS_REG 0x0094
#define S17_MAC_PWR_REG 0x00e4
#define S17_P0VLAN_CTRL0_REG 0x0420
#define S17_GLOFW_CTRL1_REG 0x0624
#define S17_P0LOOKUP_CTRL_REG 0x0660
#define S17_SGMII_CTRL_REG 0x00e0
#define S17_MASK_CTRL_SOFT_RET (1U << 31)
#define S17_GLOBAL_INITIALIZED_STATUS 0x3f000000U
#define S17_SPEED_1000M 2
#define S17_TXMAC_EN (1U << 2)
#define S17_RXMAC_EN (1U << 3)
#define S17_DUPLEX_FULL (1U << 6)
#define S17_IGMP_JOIN_LEAVE_DPALL 1
#define S17_BROAD_DPALL 2
#define S17_MULTI_FLOOD_DPALL 4
#define S17_UNI_FLOOD_DPALL 8
#define S17_MAC0_RGMII_EN 1
#define S17_MAC0_RGMII_TXCLK_DELAY 2
#define S17_MAC0_RGMII_RXCLK_DELAY 4
#define S17_MAC0_RGMII_TXCLK_SHIFT 20
#define S17_MAC0_RGMII_RXCLK_SHIFT 22
#define S17_MAC6_SGMII_EN 1
#define S17c_SGMII_EN_PLL 1
#define S17c_SGMII_EN_RX 2
#define S17c_SGMII_EN_TX 4
#define S17c_SGMII_EN_SD 8
#define S17c_SGMII_BW_HIGH 16
#define S17c_SGMII_SEL_CLK125M 32
#define S17c_SGMII_TXDR_CTRL_600mV 64
#define S17c_SGMII_CDR_BW_8 128
#define S17c_SGMII_DIS_AUTO_LPI_25M 256
#define S17c_SGMII_MODE_CTRL_SGMII_PHY 512
#define S17c_SGMII_PAUSE_SG_TX_EN_25M 1024
#define S17c_SGMII_ASYM_PAUSE_25M 2048
#define S17c_SGMII_PAUSE_25M 4096
#define S17c_SGMII_HALF_DUPLEX_25M 8192
#define S17c_SGMII_FULL_DUPLEX_25M 16384
#define S17_MIB_COUNTER_ENABLE 1
int athrs17_init_switch(void);
void athrs17_reg_init(ipq_gmac_board_cfg_t *gmac_cfg);
void athrs17_reg_init_lan(ipq_gmac_board_cfg_t *gmac_cfg);
void athrs17_vlan_config(ipq_gmac_board_cfg_t *gmac_cfg);
int ipq_athrs17_init(ipq_gmac_board_cfg_t *gmac_cfg);
#endif
""")

    driver = f"""
#include <common.h>
#include <net/httpd.h>
#include <asm/arch-ipq5018/athrs17_phy.h>
#include <h3c_boot_policy.h>
#include <failsafe/failsafe.h>

#define CONFIG_IPQ_NO_MACS 2
#define IPQ5018_GMAC_PORT 2
#define DW_DMA_BASE_OFFSET 0x1000
#define PORT_WRAPPER_SGMII_PLUS 1
#define PORT_WRAPPER_SGMII_FIBER 2
#define QCA_PHY_ID1 2
#define QCA_PHY_ID2 3
#define GEPHY 0x004DD0C0U
#define QCA_8337 0x004DD036U
#define MII_ADVERTISE 0x04
#define MII_CTRL1000 0x09
#define MII_BMCR 0x00
#define ADVERTISE_ALL 0x01e0
#define ADVERTISE_PAUSE_CAP 0x0400
#define ADVERTISE_PAUSE_ASYM 0x0800
#define ADVERTISE_1000FULL 0x0200
#define BMCR_RESET 0x8000
#define BMCR_ANENABLE 0x1000
#define ipq_info(...) do {{ }} while (0)

struct eth_mac_regs {{ u32 dummy; }};
struct eth_dma_regs {{ u32 dummy; }};
struct phy_ops {{ int dummy; }};
struct ipq_eth_dev {{
    struct eth_device *dev;
    int mac_unit;
    struct eth_mac_regs *mac_regs_p;
    struct eth_dma_regs *dma_regs_p;
    int phy_address;
    ipq_gmac_board_cfg_t *gmac_board_cfg;
    int interface;
    int phy_type;
    int phy_external_link;
    int sfp_tx_gpio;
    int sfp_rx_gpio;
    int sfp_mode;
    int ipq_swith;
    struct phy_ops *ops;
    char phy_name[16];
}};

static struct ipq_eth_dev *ipq_gmac_macs[IPQ5018_GMAC_PORT];
static uchar ipq_def_enetaddr[6] = {{ 0x00, 0x11, 0x22, 0x33, 0x44, 0x55 }};
static struct phy_ops fake_gephy_ops;

static struct global_data g_gd;
struct global_data *gd = &g_gd;
struct in_addr net_ip;
bool auto_action_pending;
const void *upload_data;
upgrade_type_t upgrade_type;

/* Mock env + clock + GPIO + net */
static struct {{ char k[32]; char v[64]; int used; }} envs[16];
const char *ub_getenv(const char *k) {{
    for (int i = 0; i < 16; i++)
        if (envs[i].used && !strcmp(envs[i].k, k)) return envs[i].v;
    return NULL;
}}
int ub_setenv(const char *k, const char *v) {{
    for (int i = 0; i < 16; i++) {{
        if (envs[i].used && !strcmp(envs[i].k, k)) {{
            if (!v) {{ envs[i].used = 0; return 0; }}
            snprintf(envs[i].v, sizeof(envs[i].v), "%s", v);
            return 0;
        }}
    }}
    if (!v) return 0;
    for (int i = 0; i < 16; i++) {{
        if (!envs[i].used) {{
            envs[i].used = 1;
            snprintf(envs[i].k, sizeof(envs[i].k), "%s", k);
            snprintf(envs[i].v, sizeof(envs[i].v), "%s", v);
            return 0;
        }}
    }}
    return -1;
}}

static ulong now_ms;
void udelay(unsigned long us) {{ now_ms += (us + 999) / 1000; }}
void mdelay(unsigned long ms) {{ now_ms += ms; }}
ulong get_timer(ulong base) {{ return now_ms - base; }}
u64 get_ticks(void) {{ return (u64)now_ms; }}
static u32 gpio_cfg[64];
u32 readl(const void *p) {{ return gpio_cfg[((uintptr_t)p / 0x1000U) & 63]; }}
void writel(u32 v, void *p) {{ gpio_cfg[((uintptr_t)p / 0x1000U) & 63] = v; }}
static int reset_held;
int gpio_get_value(unsigned int gpio) {{
    if (gpio == 27) return reset_held ? 0 : 1;
    return 1;
}}
int h3c_nand_ecc_ready(void) {{ return 1; }}
int rt3_boot_default_set_physical(int selector, char name[16]) {{ snprintf(name, 16, "%s", selector == 0 ? "rootfs" : "rootfs_1"); return 2; }}
int do_reset(cmd_tbl_t *c, int f, int argc, char *const argv[]) {{ (void)c;(void)f;(void)argc;(void)argv; return 0; }}
bool get_enable_state(const char *k, bool def) {{ (void)k; return def; }}
void led_on(const char *l) {{ (void)l; }}
void led_off(const char *l) {{ (void)l; }}
void led_all_off(void) {{}}
void handle_start_led_state(void) {{}}
void handle_success_led_state(void) {{}}
void handle_fail_led_state(void) {{}}
int boot_from_mem(ulong a) {{ (void)a; return 0; }}

static struct httpd_instance g_inst;
static int g_inst_live;
struct httpd_instance *httpd_find_instance(int port) {{ (void)port; return g_inst_live ? &g_inst : NULL; }}
void httpd_free_instance(struct httpd_instance *inst) {{ (void)inst; g_inst_live = 0; }}
struct httpd_instance *httpd_create_instance(int port) {{ g_inst.port = port; g_inst_live = 1; return &g_inst; }}
void index_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void html_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void backup_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void env_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void mibib_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void misc_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void network_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void sysinfo_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void buttons_h3c_hw_a_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void firmware_rt3000_b_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void slots_rt3000_b_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void rt3_metadata_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void boot_default_rt3000_b_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void syslog_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void upgrade_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void webterm_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}

static struct eth_device *reg_devs[4];
static int reg_count;
static struct eth_device *eth_cur;
static char active_at_tcp[16];
static int eth_init_calls[2];
static int eth0_link_up, eth1_ret_override;

static void reset_eth_table(void) {{
    reg_count = 0;
    memset(reg_devs, 0, sizeof(reg_devs));
    eth_cur = NULL;
    active_at_tcp[0] = 0;
    eth_init_calls[0] = eth_init_calls[1] = 0;
    eth1_ret_override = 0;
}}
int eth_register(struct eth_device *dev) {{
    dev->index = reg_count;
    reg_devs[reg_count++] = dev;
    if (!eth_cur) eth_cur = dev;
    return 0;
}}
int eth_unregister(struct eth_device *dev) {{
    for (int i = 0; i < reg_count; i++) {{
        if (reg_devs[i] == dev) {{
            for (int j = i; j + 1 < reg_count; j++) reg_devs[j] = reg_devs[j + 1];
            reg_count--;
            if (eth_cur == dev) eth_cur = reg_count ? reg_devs[0] : NULL;
            return 0;
        }}
    }}
    return -ENODEV;
}}
struct eth_device *eth_get_dev(void) {{ return eth_cur; }}
struct eth_device *eth_get_dev_by_name(const char *name) {{
    for (int i = 0; i < reg_count; i++)
        if (!strcmp(reg_devs[i]->name, name)) return reg_devs[i];
    return NULL;
}}
struct eth_device *eth_get_dev_by_index(int idx) {{ return (idx >= 0 && idx < reg_count) ? reg_devs[idx] : NULL; }}
void eth_set_current(void) {{
    const char *a = ub_getenv("ethact");
    if (a) {{
        struct eth_device *d = eth_get_dev_by_name(a);
        if (d) eth_cur = d;
    }}
}}
int eth_is_on_demand_init(void) {{ return 1; }}
int eth_init(void) {{
    if (!eth_cur) return -ENODEV;
    int start = 0;
    for (int i = 0; i < reg_count; i++) if (reg_devs[i] == eth_cur) start = i;
    const char *rot = ub_getenv("ethrotate");
    int can_rot = !(rot && !strcmp(rot, "no"));
    for (int k = 0; k < reg_count; k++) {{
        struct eth_device *d = reg_devs[(start + k) % reg_count];
        eth_cur = d;
        ub_setenv("ethact", d->name);
        if (d->init(d, gd->bd) >= 0) {{
            d->state = ETH_STATE_ACTIVE;
            return 0;
        }}
        if (!can_rot) break;
    }}
    return -ETIMEDOUT;
}}
void eth_init_state_only(void) {{}}
void eth_halt(void) {{ if (eth_cur) eth_cur->state = ETH_STATE_PASSIVE; }}
int eth_rx(void) {{ return 0; }}
void net_init(void) {{}}
void tcp_reset_all_conn(void) {{}}
void tcp_start(void) {{ snprintf(active_at_tcp, sizeof(active_at_tcp), "%s", eth_cur ? eth_cur->name : ""); }}
int tcp_periodic_check(void) {{ return 1; }}
void dhcpd_start(void) {{}}
bool dhcpd_is_running(void) {{ return false; }}
void dhcpd_stop(void) {{}}
void telnetd_start(int p) {{ (void)p; }}
bool telnetd_is_running(void) {{ return false; }}
void telnetd_stop(void) {{}}
int telnetd_get_port_from_env(void) {{ return 23; }}
int ctrlc(void) {{ return 0; }}

static int httpd_rc;
int run_command(const char *cmd, int flags) {{
    (void)flags;
    if (!strcmp(cmd, "httpd")) {{
        httpd_rc = start_web_failsafe();
        return httpd_rc;
    }}
    return -1; /* bootipq fails */
}}

/* Mock MDIO for athrs17_phy.c & ipq_gmac_init */
enum mdio_mode_t {{
    MDIO_OK,
    MDIO_PHY_ID_DEAD,
    MDIO_S17_RESET_TIMEOUT,
    MDIO_S17_GLOBAL_FLOAT_FFFF,
    MDIO_S17_REG_INIT_TIMEOUT,
    MDIO_GEPHY_DEAD,
    MDIO_ALL_DEAD,
}};
static enum mdio_mode_t mdio_mode;
static u16 s17_high_addr;
static u32 s17_reg_addr_from_mdio(int mii_id, int regnum) {{
    u32 word = ((u32)s17_high_addr << 8) | (((u32)mii_id & 0x7U) << 5) | ((u32)regnum & 0x1fU);
    return (word & ~1U) << 1;
}}

int ipq5018_mdio_read(int mii_id, int regnum, ushort *data) {{
    (void)mii_id;
    if (mdio_mode == MDIO_ALL_DEAD || mdio_mode == MDIO_GEPHY_DEAD) return -ETIMEDOUT;
    int val = (regnum == QCA_PHY_ID1) ? 0x004d : (regnum == QCA_PHY_ID2 ? 0xd0c0 : 0);
    if (data) *data = (ushort)val;
    return val;
}}

int ipq_mdio_write(int mii_id, int regnum, u16 value) {{
    if (mdio_mode == MDIO_ALL_DEAD || mdio_mode == MDIO_PHY_ID_DEAD) return 0;
    if (mii_id == 0x18 && regnum == 0) {{
        s17_high_addr = value;
        if (mdio_mode == MDIO_S17_RESET_TIMEOUT) return -ETIMEDOUT;
        return 0;
    }}
    if (mdio_mode == MDIO_S17_REG_INIT_TIMEOUT && (mii_id & 0x10)) {{
        u32 reg = s17_reg_addr_from_mdio(mii_id, regnum);
        if (reg == S17_P0STATUS_REG) return -ETIMEDOUT;
    }}
    return 0;
}}

int ipq_mdio_read(int mii_id, int regnum, ushort *data) {{
    if (mdio_mode == MDIO_ALL_DEAD || mdio_mode == MDIO_PHY_ID_DEAD) {{
        if (data) *data = 0xffff;
        return 0xffff;
    }}
    if (mii_id < 8) {{
        int val = (regnum == QCA_PHY_ID1) ? 0x004d : (regnum == QCA_PHY_ID2 ? 0xd036 : 0);
        if (data) *data = (ushort)val;
        return val;
    }}
    u32 reg = s17_reg_addr_from_mdio(mii_id, regnum);
    int hi_half = (regnum & 1);
    if (reg == S17_MASK_CTRL_REG) {{
        u32 v = 0x00001302U;
        ushort out = hi_half ? (ushort)(v >> 16) : (ushort)(v & 0xffff);
        if (data) *data = out;
        return out;
    }}
    if (reg == S17_GLOBAL_INT0_REG) {{
        if (mdio_mode == MDIO_S17_GLOBAL_FLOAT_FFFF) {{
            if (data) *data = 0xffff;
            return 0xffff;
        }}
        u32 v = S17_GLOBAL_INITIALIZED_STATUS;
        ushort out = hi_half ? (ushort)(v >> 16) : (ushort)(v & 0xffff);
        if (data) *data = out;
        return out;
    }}
    if (data) *data = 0;
    return 0;
}}

static void mdio_init(void) {{}}
static int get_eth_mac_address(uchar *addr, int cnt) {{ (void)addr; (void)cnt; return -1; }}
static int is_valid_ethaddr(const uchar *addr) {{ (void)addr; return 0; }}
static int gmac_cfg_is_valid(ipq_gmac_board_cfg_t *c) {{ return c && c->unit >= 0; }}
static int ipq_gmac_tx_rx_desc_ring(void *priv) {{ (void)priv; return 0; }}
static int ipq_gephy_phy_init(struct phy_ops **ops, u32 phy_id) {{ (void)phy_id; *ops = &fake_gephy_ops; return 0; }}
static void gephy_mdac_edac_config(ipq_gmac_board_cfg_t *c) {{ (void)c; }}
static void ppe_uniphy_mode_set(u32 m, u32 p) {{ (void)m; (void)p; }}
static int ipq_eth_init(struct eth_device *dev, bd_t *this) {{
    (void)this;
    if (!strcmp(dev->name, "eth0")) {{
        eth_init_calls[0]++;
        return eth0_link_up ? 1 : -1;
    }}
    eth_init_calls[1]++;
    return eth1_ret_override ? eth1_ret_override : -1;
}}
static void ipq_eth_halt(struct eth_device *dev) {{ (void)dev; }}
static int ipq_eth_recv(struct eth_device *dev) {{ (void)dev; return 0; }}
static int ipq_eth_send(struct eth_device *dev, void *p, int l) {{ (void)dev;(void)p;(void)l; return 0; }}
static int ipq_eth_wr_macaddr(struct eth_device *dev) {{ (void)dev; return 0; }}

{fn_s17_init}

{phy_id_helpers}

{fn_gmac_init}

static void make_nx54_cfgs(ipq_gmac_board_cfg_t cfgs[3]) {{
    memset(cfgs, 0, 3 * sizeof(*cfgs));
    cfgs[0].unit = 0; cfgs[0].base = 0x39C00000; cfgs[0].phy_addr = 7;
    cfgs[1].unit = 1; cfgs[1].base = 0x39D00000; cfgs[1].phy_addr = 0;
    cfgs[1].ipq_swith = 1; cfgs[1].mac_pwr = 0xaa545;
    cfgs[1].switch_port_count = 4;
    cfgs[1].switch_port_phy_address[0] = 0;
    cfgs[1].switch_port_phy_address[1] = 1;
    cfgs[1].switch_port_phy_address[2] = 2;
    cfgs[1].switch_port_phy_address[3] = 3;
    cfgs[2].unit = -1;
}}

int main(void) {{
    ipq_gmac_board_cfg_t cfgs[3];

    /* 1. athrs17_phy.c direct failure tests. */
    make_nx54_cfgs(cfgs);
    mdio_mode = MDIO_S17_RESET_TIMEOUT;
    assert(ipq_athrs17_init(&cfgs[1]) == -1);

    mdio_mode = MDIO_S17_GLOBAL_FLOAT_FFFF;
    assert(ipq_athrs17_init(&cfgs[1]) == -1);

    mdio_mode = MDIO_S17_REG_INIT_TIMEOUT;
    assert(ipq_athrs17_init(&cfgs[1]) == -1);

    mdio_mode = MDIO_OK;
    assert(ipq_athrs17_init(&cfgs[1]) == 0);

    /* 2. ipq_gmac_init: QCA8337 PHY ID dead -> eth0 registered, eth1 NOT registered! */
    make_nx54_cfgs(cfgs);
    reset_eth_table();
    mdio_mode = MDIO_PHY_ID_DEAD;
    assert(ipq_gmac_init(cfgs) == 0);
    assert(eth_get_dev_by_name("eth0") != NULL);
    assert(eth_get_dev_by_name("eth1") == NULL);

    /* Unattended recovery with missing eth1 MUST refuse eth0 immediately without retry spam. */
    memset(envs, 0, sizeof(envs));
    reset_held = 0; eth0_link_up = 1; httpd_rc = -1;
    h3c_release_autoboot();
    assert(httpd_rc == CMD_RET_FAILURE);
    assert(eth_init_calls[0] == 0 && active_at_tcp[0] == 0);

    /* Explicit 3-flash physical button rescue falls back immediately to eth0! */
    memset(envs, 0, sizeof(envs));
    reset_held = 1; eth0_link_up = 1; httpd_rc = -1;
    h3c_release_autoboot();
    assert(httpd_rc == CMD_RET_SUCCESS);
    assert(eth_init_calls[0] == 1 && !strcmp(active_at_tcp, "eth0"));

    /* 3. ipq_gmac_init: QCA8337 PHY ID OK, but S17 global init floats 0xffff -> eth1 NOT registered! */
    make_nx54_cfgs(cfgs);
    reset_eth_table();
    mdio_mode = MDIO_S17_GLOBAL_FLOAT_FFFF;
    assert(ipq_gmac_init(cfgs) == 0);
    assert(eth_get_dev_by_name("eth0") != NULL);
    assert(eth_get_dev_by_name("eth1") == NULL);

    /* 4. ipq_gmac_init: QCA8337 reg init MDIO timeout -> eth1 NOT registered! */
    make_nx54_cfgs(cfgs);
    reset_eth_table();
    mdio_mode = MDIO_S17_REG_INIT_TIMEOUT;
    assert(ipq_gmac_init(cfgs) == 0);
    assert(eth_get_dev_by_name("eth0") != NULL);
    assert(eth_get_dev_by_name("eth1") == NULL);

    /* 5. ipq_gmac_init: both GEPHY and QCA8337 dead -> 0 devices registered, returns -ENODEV. */
    make_nx54_cfgs(cfgs);
    reset_eth_table();
    mdio_mode = MDIO_ALL_DEAD;
    assert(ipq_gmac_init(cfgs) == -ENODEV);
    assert(reg_count == 0);

    /* Missing WAN must not make LAN use the WAN MAC at eth_initialize(). */
    make_nx54_cfgs(cfgs);
    reset_eth_table();
    mdio_mode = MDIO_GEPHY_DEAD;
    assert(ipq_gmac_init(cfgs) == 0);
    assert(reg_count == 1 && eth_get_dev_by_name("eth0") == NULL);
    assert(eth_get_dev_by_name("eth1")->index == 1);

    /* 6. Healthy probe: both eth0 and eth1 registered. If eth1->init returns -ENODEV,
     *    unattended failsafe stops immediately (no infinite retry spam), and explicit button
     *    breaks out of LAN grace immediately to WAN! */
    make_nx54_cfgs(cfgs);
    reset_eth_table();
    mdio_mode = MDIO_OK;
    assert(ipq_gmac_init(cfgs) == 0);
    assert(eth_get_dev_by_name("eth0") != NULL && eth_get_dev_by_name("eth1") != NULL);

    memset(envs, 0, sizeof(envs));
    eth1_ret_override = -ENODEV;
    eth0_link_up = 1;
    reset_held = 0;
    eth_init_calls[0] = eth_init_calls[1] = 0;
    h3c_release_autoboot();
    assert(httpd_rc == CMD_RET_FAILURE);
    assert(eth_init_calls[1] == 1 && eth_init_calls[0] == 0);

    memset(envs, 0, sizeof(envs));
    reset_held = 1;
    eth_init_calls[0] = eth_init_calls[1] = 0;
    ulong t_before = now_ms;
    h3c_release_autoboot();
    assert(httpd_rc == CMD_RET_SUCCESS);
    assert(eth_init_calls[0] == 1 && !strcmp(active_at_tcp, "eth0"));
    /* Broke out of 6s grace on -ENODEV without waiting 6s (3s button hold + <1s net). */
    assert(now_ms - t_before < 5000);

    puts("PASS: QCA8337 init failure guard, no zombie eth1, no infinite spam, explicit WAN fallback");
    return 0;
}}
"""
    (inc / "h3c_boot_policy.h").write_text((ROOT / "include/h3c_boot_policy.h").read_text())
    (inc / "s17c_vlan_core.h").write_text((ROOT / "include/s17c_vlan_core.h").read_text())
    drv = tmp / "qca8337_probe_driver.c"
    exe = tmp / "qca8337_probe_test"
    drv.write_text(driver)
    subprocess.run(
        [
            "cc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", "-Wno-sign-compare",
            "-Wno-unused-parameter", "-Wno-unused-function", "-Wno-format",
            "-DCONFIG_TARGET_IPQ5018_H3C_HW_A",
            "-DCONFIG_H3C_LAYOUT_NX54",
            "-DCONFIG_H3C_IPQ5018_COMMON",
            "-DCONFIG_FAILSAFE_LAN_FIRST",
            "-DCONFIG_H3C_RELEASE_SYSTEM_DEFAULT",
            "-DCONFIG_H3C_NAND_ECC_COMPAT",
            "-DCONFIG_DHCPD",
            "-DCONFIG_TELNETD",
            f"-I{inc}",
            str(ROOT / "drivers/net/ipq5018/athrs17_phy.c"),
            str(ROOT / "failsafe/failsafe.c"),
            str(ROOT / "lib/h3c_boot_policy.c"),
            str(ROOT / "lib/h3c_boot_policy_core.c"),
            str(drv),
            "-o", str(exe),
        ],
        check=True,
    )
    subprocess.run([str(exe)], check=True)


def run_ipq_api_httpd_check_integration(tmp: Path) -> None:
    """Compile the REAL do_httpd_check() + early button/9008/env logic from lib/ipq_api.c
    together with REAL lib/h3c_boot_policy.c, lib/h3c_boot_policy_core.c, and failsafe/failsafe.c
    across HW-B, HW-C, HW-B/C RAM-rescue, HW-D, and NX54."""
    api_c = (ROOT / "lib/ipq_api.c").read_text()
    start = api_c.index("#ifndef CONFIG_TARGET_IPQ5018_H3C_HW_D")
    end = api_c.index("// =============================================================================\n// 网络参数检查与修改", start)
    httpd_check_block = api_c[start:end]

    inc = tmp / "api_inc"
    (inc / "asm").mkdir(parents=True)
    (inc / "asm/arch-qca-common").mkdir(parents=True)
    (inc / "dt-bindings/qcom").mkdir(parents=True)
    (inc / "linux").mkdir(parents=True)
    (inc / "net").mkdir(parents=True)
    (inc / "u-boot").mkdir(parents=True)
    (inc / "failsafe").mkdir(parents=True)
    (inc / "modules").mkdir(parents=True)

    (inc / "common.h").write_text("""
#ifndef _STUB_API_COMMON_H
#define _STUB_API_COMMON_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#define EINTR 4
#define ENODEV 19
#define ETIMEDOUT 110
#define GPIO_NOT_FOUND 0xffffffffU
#define GPIO_ACTIVE_LOW 1U
#define GPIO_OUT_LOW 0U
#define GPIO_OUT_HIGH 1U
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef unsigned long ulong;
typedef int cmd_tbl_t;
typedef int bd_t;
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define CMD_RET_SUCCESS 0
#define CMD_RET_FAILURE 1
#define CMD_RET_USAGE   2
#define U_BOOT_CMD(name, maxargs, rep, cmd, usage, help) \
    static const void *const _ub_cmd_##name __attribute__((unused)) = (const void *)(cmd)
struct global_data { bd_t *bd; const void *fdt_blob; };
extern struct global_data *gd;
#define DECLARE_GLOBAL_DATA_PTR extern struct global_data *gd
enum eth_state_t { ETH_STATE_INIT = 0, ETH_STATE_PASSIVE, ETH_STATE_ACTIVE };
struct eth_device {
    char name[16];
    unsigned char enetaddr[6];
    enum eth_state_t state;
    struct eth_device *next;
    int (*init)(struct eth_device *, bd_t *);
    void (*halt)(struct eth_device *);
    int (*recv)(struct eth_device *);
};
struct in_addr { u32 s_addr; };
extern struct in_addr net_ip;
static inline u32 ntohl(u32 v) {
    return ((v & 0xffU) << 24) | ((v & 0xff00U) << 8) |
           ((v & 0xff0000U) >> 8) | ((v & 0xff000000U) >> 24);
}
#define getenv ub_getenv
#define setenv ub_setenv
const char *ub_getenv(const char *k);
int ub_setenv(const char *k, const char *v);
int run_command(const char *cmd, int flags);
int ctrlc(void);
int tstc(void);
#undef getc
#undef putc
#define getc() ub_getc()
#define putc(c) putchar(c)
int ub_getc(void);
void udelay(unsigned long us);
void mdelay(unsigned long ms);
ulong get_timer(ulong base);
u64 get_ticks(void);
u32 readl(const void *p);
void writel(u32 v, void *p);
int gpio_get_value(unsigned int gpio);
int h3c_nand_ecc_ready(void);
int do_reset(cmd_tbl_t *c, int f, int argc, char *const argv[]);
void cli_loop(void);
bool is_9008_mode(void);
struct eth_device *eth_get_dev(void);
struct eth_device *eth_get_dev_by_name(const char *name);
struct eth_device *eth_get_dev_by_index(int idx);
void eth_set_current(void);
int eth_is_on_demand_init(void);
int eth_init(void);
void eth_init_state_only(void);
void eth_halt(void);
int eth_rx(void);
void net_init(void);
#endif
""")
    (inc / "asm/errno.h").write_text("#include <common.h>\n")
    (inc / "asm/io.h").write_text("#include <common.h>\n")
    (inc / "asm/arch-qca-common/gpio.h").write_text(
        "#include <common.h>\n#define GPIO_CONFIG_ADDR(g) ((uintptr_t)(g) * 0x1000U)\n"
    )
    (inc / "dt-bindings/qcom/gpio-ipq5018.h").write_text(
        "#define GPIO_PULL_UP 3U\n#define GPIO_INPUT 0U\n#define GPIO_8MA 3U\n#define GPIO_OE_DISABLE 0U\n"
    )
    (inc / "command.h").write_text("#include <common.h>\n")
    (inc / "console.h").write_text("#include <common.h>\n")
    (inc / "malloc.h").write_text("#include <stdlib.h>\n")
    (inc / "version.h").write_text("\n")
    (inc / "linux/sizes.h").write_text("\n")
    (inc / "u-boot/crc.h").write_text("static inline u32 crc32(u32 c, const void *p, u32 l) { (void)p; (void)l; return c; }\n")
    (inc / "ipq_api.h").write_text("bool get_enable_state(const char *k, bool def);\n")
    (inc / "ipq_led.h").write_text("void led_on(const char *l);\nvoid led_off(const char *l);\nvoid led_all_off(void);\n")
    (inc / "h3c_nand_ecc.h").write_text("int h3c_nand_ecc_ready(void);\n")
    (inc / "rt3000_b_layout.h").write_text("""
#ifndef _STUB_API_RT3_LAYOUT_H
#define _STUB_API_RT3_LAYOUT_H
enum { RT3_LAYOUT_UNKNOWN = 0, RT3_LAYOUT_DUAL = 1, RT3_LAYOUT_SINGLE = 2 };
struct rt3_partition { const char *name; unsigned long long offset; };
struct rt3_layout { int mode; };
static inline int rt3_layout_read(struct rt3_layout *l) { l->mode = RT3_LAYOUT_DUAL; return 0; }
static inline int rt3_layout_default_target(const struct rt3_layout *l, int idx, const struct rt3_partition **p) {
    static const struct rt3_partition p0 = { "rootfs", 0 };
    static const struct rt3_partition p1 = { "rootfs_1", 0x3000000ULL };
    (void)l; *p = idx == 0 ? &p0 : &p1; return 0;
}
#endif
""")
    (inc / "rt3000_b_metadata.h").write_text("#ifndef _STUB_API_RT3_MD_H\n#define _STUB_API_RT3_MD_H\nenum rt3_md_target { RT3_MD_NONE = 0 };\n#endif\n")
    (inc / "net/tcp.h").write_text("void tcp_reset_all_conn(void);\nvoid tcp_start(void);\nint tcp_periodic_check(void);\n")
    (inc / "net/httpd.h").write_text("""
#ifndef _STUB_API_HTTPD_H
#define _STUB_API_HTTPD_H
struct httpd_instance { int port; };
struct httpd_instance *httpd_find_instance(int port);
void httpd_free_instance(struct httpd_instance *inst);
struct httpd_instance *httpd_create_instance(int port);
#endif
""")
    (inc / "net/dhcpd.h").write_text("void dhcpd_start(void);\nbool dhcpd_is_running(void);\nvoid dhcpd_stop(void);\n")
    (inc / "net/telnetd.h").write_text("void telnetd_start(int p);\nbool telnetd_is_running(void);\nvoid telnetd_stop(void);\nint telnetd_get_port_from_env(void);\n")
    (inc / "failsafe/failsafe.h").write_text("""
#ifndef _STUB_API_FS_H
#define _STUB_API_FS_H
#include <common.h>
typedef int upgrade_type_t;
#define WEBFAILSAFE_UPGRADE_TYPE_INITRAMFS 1
void failsafe_set_wan_fallback(int allow);
int start_web_failsafe(void);
void handle_start_led_state(void);
void handle_success_led_state(void);
void handle_fail_led_state(void);
int boot_from_mem(ulong data_addr);
#endif
""")
    (inc / "fs.h").write_text("\n")
    (inc / "modules/modules.h").write_text("""
struct httpd_instance;
void index_register_uri_handlers(struct httpd_instance *);
void html_register_uri_handlers(struct httpd_instance *);
void backup_register_uri_handlers(struct httpd_instance *);
void env_register_uri_handlers(struct httpd_instance *);
void mibib_register_uri_handlers(struct httpd_instance *);
void misc_register_uri_handlers(struct httpd_instance *);
void network_register_uri_handlers(struct httpd_instance *);
void sysinfo_register_uri_handlers(struct httpd_instance *);
void buttons_rt3000_b_register_uri_handlers(struct httpd_instance *);
void buttons_h3c_hw_a_register_uri_handlers(struct httpd_instance *);
void buttons_h3c_hw_c_register_uri_handlers(struct httpd_instance *);
void firmware_rt3000_b_register_uri_handlers(struct httpd_instance *);
void slots_rt3000_b_register_uri_handlers(struct httpd_instance *);
void rt3_metadata_register_uri_handlers(struct httpd_instance *);
void boot_default_rt3000_b_register_uri_handlers(struct httpd_instance *);
void syslog_register_uri_handlers(struct httpd_instance *);
void upgrade_register_uri_handlers(struct httpd_instance *);
void webterm_register_uri_handlers(struct httpd_instance *);
""")

    driver = f"""
#include <common.h>
#include <net/httpd.h>
#include <h3c_boot_policy.h>
#include <failsafe/failsafe.h>

static struct global_data g_gd;
struct global_data *gd = &g_gd;
struct in_addr net_ip;
bool auto_action_pending;
const void *upload_data;
upgrade_type_t upgrade_type;

/* Minimal FDT mock matching /keys on HW-B, HW-C, HW-D; absent on HW-A/NX54. */
struct mock_key {{ const char *name; unsigned int gpio; unsigned int active_level; }};
static struct mock_key mock_keys[2];
static int mock_keys_present, mock_key_count;
static int __attribute__((unused)) fdt_path_offset(const void *blob, const char *path) {{
    (void)blob;
    return (!strcmp(path, "/keys") && mock_keys_present) ? 1 : -1;
}}
#define fdt_for_each_subnode(blob, node, parent) \\
    for ((node) = 0; (parent) >= 0 && (node) < mock_key_count; (node)++)
static __attribute__((unused)) const char *fdt_get_name(const void *blob, int node, int *len) {{
    (void)blob; if (len) *len = (int)strlen(mock_keys[node].name);
    return mock_keys[node].name;
}}
static unsigned int __attribute__((unused)) fdtdec_get_uint(const void *blob, int node, const char *prop, unsigned int def) {{
    (void)blob;
    if (!strcmp(prop, "gpio")) return mock_keys[node].gpio;
    if (!strcmp(prop, "active_level")) return mock_keys[node].active_level;
    return def;
}}

/* Mock env */
static struct {{ char k[32]; char v[64]; int used; }} envs[16];
const char *ub_getenv(const char *k) {{
    for (int i = 0; i < 16; i++)
        if (envs[i].used && !strcmp(envs[i].k, k)) return envs[i].v;
    return NULL;
}}
int ub_setenv(const char *k, const char *v) {{
    for (int i = 0; i < 16; i++) {{
        if (envs[i].used && !strcmp(envs[i].k, k)) {{
            if (!v) {{ envs[i].used = 0; return 0; }}
            snprintf(envs[i].v, sizeof(envs[i].v), "%s", v);
            return 0;
        }}
    }}
    if (!v) return 0;
    for (int i = 0; i < 16; i++) {{
        if (!envs[i].used) {{
            envs[i].used = 1;
            snprintf(envs[i].k, sizeof(envs[i].k), "%s", k);
            snprintf(envs[i].v, sizeof(envs[i].v), "%s", v);
            return 0;
        }}
    }}
    return -1;
}}

static ulong now_ms, failsafe_start_ms, abort_after_ms;
void udelay(unsigned long us) {{ now_ms += (us + 999) / 1000; }}
void mdelay(unsigned long ms) {{ now_ms += ms; }}
ulong get_timer(ulong base) {{ return now_ms - base; }}
u64 get_ticks(void) {{ return (u64)now_ms; }}
static u32 gpio_cfg[64];
u32 readl(const void *p) {{ return gpio_cfg[((uintptr_t)p / 0x1000U) & 63]; }}
void writel(u32 v, void *p) {{ gpio_cfg[((uintptr_t)p / 0x1000U) & 63] = v; }}

static unsigned int active_reset_gpio;
static long reset_release_at_ms = -1;
static int reset_pressed;
int gpio_get_value(unsigned int gpio) {{
    if (gpio == active_reset_gpio && reset_pressed) {{
        if (reset_release_at_ms < 0 || (long)now_ms < reset_release_at_ms)
            return 0;
    }}
    return 1;
}}
int h3c_nand_ecc_ready(void) {{ return 1; }}
int rt3_boot_default_set_physical(int selector, char name[16]) {{
    snprintf(name, 16, "%s", selector == 0 ? "rootfs" : "rootfs_1");
    return 2;
}}
int do_reset(cmd_tbl_t *c, int f, int argc, char *const argv[]) {{ (void)c;(void)f;(void)argc;(void)argv; return 0; }}
bool get_enable_state(const char *k, bool def) {{ (void)k; return def; }}
void led_on(const char *l) {{ (void)l; }}
void led_off(const char *l) {{ (void)l; }}
void led_all_off(void) {{}}
void handle_start_led_state(void) {{}}
void handle_success_led_state(void) {{}}
void handle_fail_led_state(void) {{}}
int boot_from_mem(ulong a) {{ (void)a; return 0; }}
int tstc(void) {{ return 0; }}
int ub_getc(void) {{ return 0; }}
static bool mock_9008;
bool is_9008_mode(void) {{ return mock_9008; }}
static int cli_loop_calls;
void cli_loop(void) {{ cli_loop_calls++; }}

static struct httpd_instance g_inst;
static int g_inst_live;
struct httpd_instance *httpd_find_instance(int port) {{ (void)port; return g_inst_live ? &g_inst : NULL; }}
void httpd_free_instance(struct httpd_instance *inst) {{ (void)inst; g_inst_live = 0; }}
struct httpd_instance *httpd_create_instance(int port) {{ g_inst.port = port; g_inst_live = 1; return &g_inst; }}
void index_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void html_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void backup_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void env_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void mibib_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void misc_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void network_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void sysinfo_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void buttons_rt3000_b_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void buttons_h3c_hw_a_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void buttons_h3c_hw_c_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void firmware_rt3000_b_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void slots_rt3000_b_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void rt3_metadata_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void boot_default_rt3000_b_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void syslog_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void upgrade_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}
void webterm_register_uri_handlers(struct httpd_instance *i) {{ (void)i; }}

static struct eth_device eth0_dev, eth1_dev;
static int has_eth0, has_eth1, eth0_up, eth1_up;
static int eth0_init_cnt, eth1_init_cnt;
static struct eth_device *eth_cur;
static char active_at_tcp[16];
static char last_boot_cmd[64];
static int httpd_calls, last_httpd_rc;

static int eth0_init_fn(struct eth_device *d, bd_t *b) {{ (void)d;(void)b; eth0_init_cnt++; return eth0_up ? 1 : -1; }}
static int eth1_init_fn(struct eth_device *d, bd_t *b) {{ (void)d;(void)b; eth1_init_cnt++; return eth1_up ? 1 : -1; }}
static void eth_halt_fn(struct eth_device *d) {{ (void)d; }}
static int eth_recv_fn(struct eth_device *d) {{ (void)d; return 0; }}

struct eth_device *eth_get_dev(void) {{ return eth_cur; }}
struct eth_device *eth_get_dev_by_name(const char *name) {{
    if (has_eth0 && !strcmp(name, "eth0")) return &eth0_dev;
    if (has_eth1 && !strcmp(name, "eth1")) return &eth1_dev;
    return NULL;
}}
struct eth_device *eth_get_dev_by_index(int idx) {{
    if (idx == 0 && has_eth0) return &eth0_dev;
    if (idx == 1 && has_eth1) return &eth1_dev;
    return NULL;
}}
void eth_set_current(void) {{
    const char *a = ub_getenv("ethact");
    if (a) {{
        struct eth_device *d = eth_get_dev_by_name(a);
        if (d) eth_cur = d;
    }}
}}
int eth_is_on_demand_init(void) {{ return 1; }}
int eth_init(void) {{
    if (!eth_cur) return -ENODEV;
    struct eth_device *start = eth_cur;
    const char *rot = ub_getenv("ethrotate");
    int can_rot = !(rot && !strcmp(rot, "no"));
    do {{
        if (eth_cur->init(eth_cur, gd->bd) >= 0) {{
            eth_cur->state = ETH_STATE_ACTIVE;
            return 0;
        }}
        if (!can_rot) break;
        eth_cur = eth_cur->next;
        ub_setenv("ethact", eth_cur->name);
    }} while (eth_cur != start);
    return -ETIMEDOUT;
}}
void eth_init_state_only(void) {{}}
void eth_halt(void) {{ if (eth_cur) eth_cur->state = ETH_STATE_PASSIVE; }}
int eth_rx(void) {{ return 0; }}
void net_init(void) {{}}
void tcp_reset_all_conn(void) {{}}
void tcp_start(void) {{ snprintf(active_at_tcp, sizeof(active_at_tcp), "%s", eth_cur ? eth_cur->name : ""); }}
int tcp_periodic_check(void) {{ return 1; }}
void dhcpd_start(void) {{}}
bool dhcpd_is_running(void) {{ return false; }}
void dhcpd_stop(void) {{}}
void telnetd_start(int p) {{ (void)p; }}
bool telnetd_is_running(void) {{ return false; }}
void telnetd_stop(void) {{}}
int telnetd_get_port_from_env(void) {{ return 23; }}
int ctrlc(void) {{ return abort_after_ms && (now_ms - failsafe_start_ms) >= abort_after_ms; }}

int run_command(const char *cmd, int flags) {{
    (void)flags;
    if (!strcmp(cmd, "httpd")) {{
        httpd_calls++;
        failsafe_start_ms = now_ms;
        last_httpd_rc = start_web_failsafe();
        return last_httpd_rc;
    }}
    snprintf(last_boot_cmd, sizeof(last_boot_cmd), "%s", cmd);
    return 0;
}}

/* Pull in actual production do_httpd_check + helpers from lib/ipq_api.c. */
{httpd_check_block}

static void reset_world(int e0, int e1) {{
    memset(envs, 0, sizeof(envs));
    memset(gpio_cfg, 0, sizeof(gpio_cfg));
    now_ms = 0;
    failsafe_start_ms = 0;
    abort_after_ms = 0;
    reset_pressed = 0;
    reset_release_at_ms = -1;
    mock_9008 = false;
    cli_loop_calls = 0;
    httpd_calls = 0;
    last_httpd_rc = -1;
    eth0_init_cnt = eth1_init_cnt = 0;
    active_at_tcp[0] = 0;
    last_boot_cmd[0] = 0;
    has_eth0 = e0; has_eth1 = e1;
    eth0_up = 0; eth1_up = 0;
    memset(&eth0_dev, 0, sizeof(eth0_dev));
    memset(&eth1_dev, 0, sizeof(eth1_dev));
    strcpy(eth0_dev.name, "eth0"); eth0_dev.init = eth0_init_fn; eth0_dev.halt = eth_halt_fn; eth0_dev.recv = eth_recv_fn;
    strcpy(eth1_dev.name, "eth1"); eth1_dev.init = eth1_init_fn; eth1_dev.halt = eth_halt_fn; eth1_dev.recv = eth_recv_fn;
    if (e0 && e1) {{ eth0_dev.next = &eth1_dev; eth1_dev.next = &eth0_dev; eth_cur = &eth0_dev; }}
    else if (e0) {{ eth0_dev.next = &eth0_dev; eth_cur = &eth0_dev; }}
    else if (e1) {{ eth1_dev.next = &eth1_dev; eth_cur = &eth1_dev; }}
    else eth_cur = NULL;
    ub_setenv("ipaddr", "192.168.10.1");
    ub_setenv("ethact", "eth1");
}}

int main(void) {{
#if defined(CONFIG_TARGET_IPQ5018_H3C_RT3000_B)
    active_reset_gpio = 34;
    mock_keys_present = 1; mock_key_count = 2;
    mock_keys[0] = (struct mock_key){{ "wps", 38, GPIO_ACTIVE_LOW }};
    mock_keys[1] = (struct mock_key){{ "reset", 34, GPIO_ACTIVE_LOW }};
#elif defined(CONFIG_TARGET_IPQ5018_H3C_HW_C)
    active_reset_gpio = 27;
    mock_keys_present = 1; mock_key_count = 2;
    mock_keys[0] = (struct mock_key){{ "wps", 38, GPIO_ACTIVE_LOW }};
    mock_keys[1] = (struct mock_key){{ "reset", 27, GPIO_ACTIVE_LOW }};
#elif defined(CONFIG_TARGET_IPQ5018_H3C_HW_D)
    active_reset_gpio = 34;
    mock_keys_present = 1; mock_key_count = 2;
    mock_keys[0] = (struct mock_key){{ "reset", 34, GPIO_ACTIVE_LOW }};
    mock_keys[1] = (struct mock_key){{ "wps", 38, GPIO_ACTIVE_LOW }};
#else
    active_reset_gpio = 27;
    mock_keys_present = 0; mock_key_count = 0;
#endif

#if defined(CONFIG_TARGET_IPQ5018_H3C_HW_D)
    /* HW-D: do_httpd_check returns immediately; 3-flash in autoboot stays strictly LAN-only. */
    reset_world(1, 0);
    reset_pressed = 1; mock_9008 = true; eth0_up = 1;
    do_httpd_check();
    assert(httpd_calls == 0 && cli_loop_calls == 0 && eth0_init_cnt == 0);
    h3c_release_autoboot();
    assert(httpd_calls == 1 && last_httpd_rc == CMD_RET_FAILURE);
    assert(eth0_init_cnt == 0 && active_at_tcp[0] == 0);
    puts("PASS: ipq_api do_httpd_check HW-D stays strictly LAN-only");
#elif defined(CONFIG_H3C_RAM_RESCUE)
    /* HW-B/C RAM rescue: RESET held at startup MUST NOT grant WAN fallback! */
    reset_world(1, 0);
    reset_pressed = 1; eth0_up = 1;
    do_httpd_check();
    assert(httpd_calls == 0 && cli_loop_calls == 0 && eth0_init_cnt == 0);
    h3c_release_autoboot();
    assert(httpd_calls == 1 && last_httpd_rc == CMD_RET_FAILURE);
    assert(eth0_init_cnt == 0 && active_at_tcp[0] == 0);

    /* Direct h3c_boot_button_recovery() also stays LAN-only in RAM rescue. */
    reset_world(1, 0);
    eth0_up = 1;
    h3c_boot_button_recovery();
    assert(httpd_calls == 1 && last_httpd_rc == CMD_RET_FAILURE);
    assert(eth0_init_cnt == 0 && active_at_tcp[0] == 0);

    /* 9008 mode in RAM rescue stays LAN-only. */
    reset_world(1, 0);
    mock_9008 = true; eth0_up = 1;
    do_httpd_check();
    assert(httpd_calls == 1 && cli_loop_calls == 1 && last_httpd_rc == CMD_RET_FAILURE);
    assert(eth0_init_cnt == 0 && active_at_tcp[0] == 0);
    puts("PASS: ipq_api do_httpd_check RAM-rescue keeps WAN disabled");
#elif defined(CONFIG_TARGET_IPQ5018_H3C_RT3000_B) || defined(CONFIG_TARGET_IPQ5018_H3C_HW_C)
    /* 1. Startup 3-flash RESET on HW-B/C via do_httpd_check() MUST allow WAN fallback
     *    after LAN grace when eth1 is unlinked, and restore ethrotate=no afterwards. */
    reset_world(1, 1);
    reset_pressed = 1; eth0_up = 1; eth1_up = 0;
    do_httpd_check();
    assert(httpd_calls == 1 && cli_loop_calls == 1 && last_httpd_rc == CMD_RET_SUCCESS);
    assert(eth1_init_cnt >= 2 && eth0_init_cnt == 1);
    assert(!strcmp(active_at_tcp, "eth0"));
    assert(!strcmp(ub_getenv("ethrotate"), "no"));
    /* Subsequent CLI httpd MUST NOT expose WAN. */
    eth0_init_cnt = eth1_init_cnt = 0; active_at_tcp[0] = 0;
    abort_after_ms = 8000; failsafe_start_ms = now_ms;
    assert(start_web_failsafe() == CMD_RET_FAILURE);
    assert(eth0_init_cnt == 0 && active_at_tcp[0] == 0);

    /* 2. Startup 3-flash RESET on HW-B/C with missing eth1 falls back to eth0 immediately. */
    reset_world(1, 0);
    reset_pressed = 1; eth0_up = 1;
    do_httpd_check();
    assert(httpd_calls == 1 && cli_loop_calls == 1 && last_httpd_rc == CMD_RET_SUCCESS);
    assert(eth0_init_cnt == 1 && !strcmp(active_at_tcp, "eth0"));

    /* 3. Startup 1-flash RESET preserved: do_httpd_check does not start httpd; autoboot boots slot 1. */
    reset_world(1, 1);
    reset_pressed = 1; reset_release_at_ms = 1400;
    do_httpd_check();
    assert(httpd_calls == 0 && cli_loop_calls == 0);
    h3c_release_autoboot();
    assert(httpd_calls == 0 && !strcmp(last_boot_cmd, "bootipq rootfs"));

    /* 4. Startup 2-flash RESET preserved: autoboot boots slot 2. */
    reset_world(1, 1);
    reset_pressed = 1; reset_release_at_ms = 2400;
    do_httpd_check();
    assert(httpd_calls == 0 && cli_loop_calls == 0);
    h3c_release_autoboot();
    assert(httpd_calls == 0 && !strcmp(last_boot_cmd, "bootipq rootfs_1"));

    /* 5. 9008 mode (even with RESET held!) MUST NOT allow WAN fallback. */
    reset_world(1, 0);
    mock_9008 = true; reset_pressed = 1; eth0_up = 1;
    do_httpd_check();
    assert(httpd_calls == 1 && cli_loop_calls == 1 && last_httpd_rc == CMD_RET_FAILURE);
    assert(eth0_init_cnt == 0 && active_at_tcp[0] == 0);

    /* 6. failsafe env var MUST NOT allow WAN fallback. */
    reset_world(1, 0);
    ub_setenv("failsafe", "1"); eth0_up = 1;
    do_httpd_check();
    assert(httpd_calls == 1 && cli_loop_calls == 1 && last_httpd_rc == CMD_RET_FAILURE);
    assert(eth0_init_cnt == 0 && active_at_tcp[0] == 0);

    puts("PASS: ipq_api do_httpd_check HW-B/C 3-flash WAN fallback, 1/2-flash slots, and 9008/env guard");
#else
    /* HW-A/NX54: no /keys node -> do_httpd_check skips button; 9008 stays strictly LAN-only. */
    reset_world(1, 0);
    reset_pressed = 1; eth0_up = 1;
    do_httpd_check();
    assert(httpd_calls == 0 && cli_loop_calls == 0);
    mock_9008 = true;
    do_httpd_check();
    assert(httpd_calls == 1 && cli_loop_calls == 1 && last_httpd_rc == CMD_RET_FAILURE);
    assert(eth0_init_cnt == 0 && active_at_tcp[0] == 0);
    puts("PASS: ipq_api do_httpd_check NX54 9008 guard");
#endif
    return 0;
}}
"""
    (inc / "h3c_boot_policy.h").write_text((ROOT / "include/h3c_boot_policy.h").read_text())
    drv = tmp / "ipq_api_httpd_check_driver.c"
    drv.write_text(driver)

    base = [
        "-DCONFIG_H3C_IPQ5018_COMMON",
        "-DCONFIG_FAILSAFE_LAN_FIRST",
        "-DCONFIG_H3C_RELEASE_SYSTEM_DEFAULT",
        "-DCONFIG_H3C_NAND_ECC_COMPAT",
        "-DCONFIG_DHCPD",
        "-DCONFIG_TELNETD",
    ]
    profiles = [
        ("HW_B", ["-DCONFIG_TARGET_IPQ5018_H3C_RT3000_B", *base]),
        ("HW_C", ["-DCONFIG_TARGET_IPQ5018_H3C_HW_C", *base]),
        ("HW_B_RAM", ["-DCONFIG_TARGET_IPQ5018_H3C_RT3000_B", "-DCONFIG_H3C_RAM_RESCUE", *base]),
        ("HW_C_RAM", ["-DCONFIG_TARGET_IPQ5018_H3C_HW_C", "-DCONFIG_H3C_RAM_RESCUE", *base]),
        ("HW_D", ["-DCONFIG_TARGET_IPQ5018_H3C_HW_D", *base]),
        ("NX54", ["-DCONFIG_TARGET_IPQ5018_H3C_HW_A", "-DCONFIG_H3C_LAYOUT_NX54", *base]),
    ]
    for name, defs in profiles:
        exe = tmp / f"ipq_api_httpd_{name}"
        subprocess.run(
            [
                "cc", "-std=gnu99", "-Wall", "-Wextra", "-Werror",
                "-Wno-sign-compare", "-Wno-unused-parameter",
                *defs,
                f"-I{inc}",
                str(ROOT / "failsafe/failsafe.c"),
                str(ROOT / "lib/h3c_boot_policy.c"),
                str(ROOT / "lib/h3c_boot_policy_core.c"),
                str(drv),
                "-o", str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


def main() -> None:
    check_dts_and_mdio_divider()
    with tempfile.TemporaryDirectory(prefix="nx54-net-rel-") as td:
        tmp = Path(td)
        run_board_reset_and_mdio_test(tmp)
        run_phy_id_retry_test(tmp)
        run_link_and_gephy_mdio_test(tmp)
        run_qca8337_init_and_gmac_probe_test(tmp)
        run_ipq_api_httpd_check_integration(tmp)
        run_failsafe_and_policy_integration(tmp)
    print("ALL NX54 NETWORK RELIABILITY HOST TESTS PASSED")


if __name__ == "__main__":
    main()
