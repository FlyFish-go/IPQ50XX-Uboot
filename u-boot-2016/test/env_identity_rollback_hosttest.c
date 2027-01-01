/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Exercises actual production callbacks registered by failsafe/modules/env.c
 * in both H3C (CONFIG_H3C_IPQ5018_COMMON) and generic (non-H3C) builds.
 */
#include <common.h>
#include <environment.h>
#include <search.h>
#include <net/httpd.h>
#include <h3c_ethaddr.h>

#define MAX_VARS 64
struct kv {
	char key[128];
	char val[1024];
};

static struct kv ram_env[MAX_VARS];
static unsigned int ram_n;
static struct kv def_env[MAX_VARS];
static unsigned int def_n;

static struct host_gd gd_storage;
struct host_gd *gd = &gd_storage;
struct hsearch_data env_htab;

static int saveenv_fail;
static int saveenv_calls;
static int env_broken_flag;
static int tail_mismatch_flag;
static int memalign_calls;
static int fail_memalign_at;
/* 0=normal, 1=fail next env_import (return 0), 2=partial himport_r OOM (return 1, drop last key) */
static int env_import_fail_mode;
static int env_import_calls;
static int env_import_fail_on_call;
/* Mirror production net/eth.c on_ethaddr(): delete zeroes dev->enetaddr! */
static unsigned char sim_nic_mac[2][6];
static int sim_eth1_delete_count;
#ifdef HOSTTEST_DYNAMIC_ENV_RANGE
loff_t board_env_range = CONFIG_ENV_SIZE;
#endif

static void sim_on_ethaddr(const char *name, const char *value)
{
	int idx = -1;

	if (!strcmp(name, "ethaddr"))
		idx = 0;
	else if (!strcmp(name, "eth1addr"))
		idx = 1;
	else
		return;
	if (!value || value[0] == '\0') {
		memset(sim_nic_mac[idx], 0, 6);
		if (idx == 1)
			sim_eth1_delete_count++;
	} else {
		unsigned char parsed[6];

		memset(parsed, 0, sizeof(parsed));
		h3c_mac_str_parse(value, parsed);
		memcpy(sim_nic_mac[idx], parsed, 6);
	}
}

static int sim_mac_is_zero(const unsigned char m[6])
{
	static const unsigned char z[6] = { 0 };
	return !memcmp(m, z, 6);
}

static int host_saveenv_impl(void)
{
	saveenv_calls++;
	return saveenv_fail ? -1 : 0;
}

#ifdef CONFIG_IPQ5018_ENV
int (*saveenv)(void) = host_saveenv_impl;
#else
int saveenv(void)
{
	return host_saveenv_impl();
}
#endif

int slot_probe_env_broken(void)
{
	return env_broken_flag;
}

int rt3_nand_env_tail_matches(const void *tail, size_t tail_size)
{
	(void)tail;
	(void)tail_size;
	return tail_mismatch_flag ? -EINVAL : 0;
}

static int kv_find(struct kv *arr, unsigned int n, const char *key)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		if (!strcmp(arr[i].key, key))
			return (int)i;
	return -1;
}

char *host_getenv(const char *name)
{
	int idx;

	if (!name)
		return NULL;
	idx = kv_find(ram_env, ram_n, name);
	return idx < 0 ? NULL : ram_env[idx].val;
}

int host_setenv(const char *name, const char *value)
{
	int idx;

	if (!name)
		return -1;
	idx = kv_find(ram_env, ram_n, name);
	/* Mirror U-Boot 2016 cmd_nvedit.c: NULL or empty string deletes key. */
	if (!value || value[0] == '\0') {
		if (idx < 0)
			return 1;
		ram_env[idx] = ram_env[--ram_n];
		sim_on_ethaddr(name, NULL);
		return 0;
	}
	if (idx < 0) {
		if (ram_n >= MAX_VARS)
			return -1;
		idx = (int)ram_n++;
		snprintf(ram_env[idx].key, sizeof(ram_env[idx].key), "%s", name);
	}
	if (strlen(value) >= sizeof(ram_env[idx].val))
		return -1;
	strcpy(ram_env[idx].val, value);
	sim_on_ethaddr(name, value);
	return 0;
}

const char *host_getenv_default(const char *name)
{
	int idx = kv_find(def_env, def_n, name);

	return idx < 0 ? NULL : def_env[idx].val;
}

void host_set_default_env(const char *s)
{
	(void)s;
	memcpy(ram_env, def_env, sizeof(ram_env));
	ram_n = def_n;
}

uint32_t crc32(uint32_t seed, const unsigned char *p, size_t n)
{
	uint32_t c = ~seed;
	size_t i;
	int b;

	for (i = 0; i < n; i++) {
		c ^= p[i];
		for (b = 0; b < 8; b++)
			c = (c >> 1) ^ ((uint32_t)-(int)(c & 1) & 0xedb88320U);
	}
	return ~c;
}

void *memalign(size_t alignment, size_t bytes)
{
	void *p = NULL;
	extern int posix_memalign(void **, size_t, size_t);

	memalign_calls++;
	if (fail_memalign_at && memalign_calls == fail_memalign_at)
		return NULL;
	if (alignment < sizeof(void *))
		alignment = sizeof(void *);
	if (posix_memalign(&p, alignment, bytes))
		return NULL;
	return p;
}

int env_export(env_t *e)
{
	size_t pos = 0;
	unsigned int i;

	memset(e, 0, sizeof(*e));
	for (i = 0; i < ram_n; i++) {
		size_t kl = strlen(ram_env[i].key);
		size_t vl = strlen(ram_env[i].val);

		if (pos + kl + vl + 2 > (size_t)ENV_SIZE)
			return -1;
		memcpy(e->data + pos, ram_env[i].key, kl);
		pos += kl;
		e->data[pos++] = '=';
		memcpy(e->data + pos, ram_env[i].val, vl);
		pos += vl;
		e->data[pos++] = '\0';
	}
	e->data[pos++] = '\0';
	e->crc = crc32(0, e->data, ENV_SIZE);
	return 0;
}

int env_import(const char *raw, int check)
{
	const env_t *e = (const env_t *)raw;
	size_t pos = 0;
	const unsigned char *d = e->data;

	env_import_calls++;
	if (env_import_fail_mode == 1 &&
	    (!env_import_fail_on_call || env_import_calls == env_import_fail_on_call)) {
		host_set_default_env("!import failed");
		return 0;
	}
	if (check && crc32(0, e->data, ENV_SIZE) != e->crc) {
		host_set_default_env("!bad CRC");
		return 0;
	}
	ram_n = 0;
	while (pos < (size_t)ENV_SIZE && d[pos]) {
		size_t elen = strlen((const char *)d + pos);
		const char *eq = memchr(d + pos, '=', elen);
		size_t kl, vl;

		if (!eq) {
			host_set_default_env("!import failed");
			return 0;
		}
		kl = (size_t)(eq - (const char *)(d + pos));
		vl = elen - kl - 1;
		if (!kl || kl >= sizeof(ram_env[0].key) ||
		    vl >= sizeof(ram_env[0].val) || ram_n >= MAX_VARS)
			return 0;
		memcpy(ram_env[ram_n].key, d + pos, kl);
		ram_env[ram_n].key[kl] = '\0';
		memcpy(ram_env[ram_n].val, eq + 1, vl);
		ram_env[ram_n].val[vl] = '\0';
		sim_on_ethaddr(ram_env[ram_n].key, ram_env[ram_n].val);
		ram_n++;
		pos += elen + 1;
	}
	if (env_import_fail_mode == 2 &&
	    (!env_import_fail_on_call || env_import_calls == env_import_fail_on_call) &&
	    ram_n > 0) {
		/* Mirror hashtable.c:925 partial OOM: key dropped but himport_r returns 1. */
		ram_n--;
	}
	return 1;
}

int hwalk_r(struct hsearch_data *htab, int (*callback)(ENTRY *))
{
	unsigned int i;

	(void)htab;
	for (i = 0; i < ram_n; i++) {
		ENTRY ent = { ram_env[i].key, ram_env[i].val };
		int r = callback(&ent);

		if (r)
			return r;
	}
	return 0;
}

struct registered_route {
	const char *uri;
	httpd_uri_handler_cb cb;
};
static struct registered_route routes[16];
static unsigned int route_n;

int httpd_register_uri_handler(struct httpd_instance *inst, const char *uri,
	httpd_uri_handler_cb cb, void *reserved)
{
	(void)inst;
	(void)reserved;
	if (route_n >= ARRAY_SIZE(routes))
		return -1;
	routes[route_n].uri = uri;
	routes[route_n].cb = cb;
	route_n++;
	return 0;
}

struct httpd_form_value *httpd_request_find_value(struct httpd_request *request,
	const char *name)
{
	u32 i;

	for (i = 0; i < request->form.count; i++)
		if (request->form.values[i].name &&
		    !strcmp(request->form.values[i].name, name))
			return &request->form.values[i];
	return NULL;
}

#include "../failsafe/modules/env.c"

static httpd_uri_handler_cb find_cb(const char *uri)
{
	unsigned int i;

	for (i = 0; i < route_n; i++)
		if (!strcmp(routes[i].uri, uri))
			return routes[i].cb;
	return NULL;
}

static void add_def(const char *k, const char *v)
{
	unsigned int i = def_n++;

	snprintf(def_env[i].key, sizeof(def_env[i].key), "%s", k);
	snprintf(def_env[i].val, sizeof(def_env[i].val), "%s", v);
}

static void seed_env(void)
{
	ram_n = 0;
	def_n = 0;
	saveenv_fail = 0;
	saveenv_calls = 0;
	env_broken_flag = 0;
	tail_mismatch_flag = 0;
	memalign_calls = 0;
	fail_memalign_at = 0;
	env_import_fail_mode = 0;
	env_import_calls = 0;
	env_import_fail_on_call = 0;
	memset(sim_nic_mac, 0, sizeof(sim_nic_mac));
	sim_eth1_delete_count = 0;
#ifdef HOSTTEST_DYNAMIC_ENV_RANGE
	board_env_range = CONFIG_ENV_SIZE;
#endif
	gd->flags = GD_FLG_ENV_READY;
	env_htab.table = ram_env;

	add_def("bootcmd", "default-boot");
	add_def("bootargs", "default-args");
	add_def("bootdelay", "3");
	add_def("ethact", "eth0");
	add_def("mtdparts", "default-parts");
	add_def("mtdids", "nand0=nand0");
	add_def("foo", "default-foo");

	host_setenv("bootcmd", "current-boot");
	host_setenv("bootargs", "current-args");
	host_setenv("bootdelay", "5");
	host_setenv("ethact", "eth1");
	host_setenv("mtdparts", "current-parts");
	host_setenv("mtdids", "nand0=nand0");
	host_setenv("ethaddr", "10:9f:4f:ca:a5:10");
	host_setenv("eth1addr", "10:9f:4f:ca:a5:11");
	host_setenv("eth2addr", "10:9f:4f:ca:a5:12");
	host_setenv("serial#", "SN-UNIT-001");
	host_setenv("sn", "H3C20260001");
	host_setenv("machid", "8040001");
	host_setenv("flash_type", "9");
	host_setenv("soc_hw_version", "100");
	host_setenv("soc_version_major", "1");
	host_setenv("soc_version_minor", "0");
	host_setenv("board_id", "H3C-A");
	host_setenv("model", "NX54");
	host_setenv("productname", "H3C-NX54");
	host_setenv("foo", "modified-foo");
	host_setenv("custom", "user-extra");
}

static struct httpd_response post_form(httpd_uri_handler_cb cb,
	const struct httpd_form_value *vals, u32 count)
{
	struct httpd_request req;
	struct httpd_response resp;

	memset(&req, 0, sizeof(req));
	memset(&resp, 0, sizeof(resp));
	req.method = HTTP_POST;
	req.form.count = count;
	if (count)
		memcpy(req.form.values, vals, count * sizeof(*vals));
	cb(HTTP_CB_NEW, &req, &resp);
	return resp;
}

static struct httpd_form_value fv(const char *name, const char *data, size_t len)
{
	struct httpd_form_value v = { name, data, NULL, len };
	return v;
}

static void build_blob_from_pairs(env_t *out, const char * const *pairs, size_t n)
{
	size_t i, pos = 0;

	memset(out, 0, sizeof(*out));
	for (i = 0; i < n; i++) {
		size_t l = strlen(pairs[i]);

		memcpy(out->data + pos, pairs[i], l);
		pos += l;
		out->data[pos++] = '\0';
	}
	out->data[pos++] = '\0';
	out->crc = crc32(0, out->data, ENV_SIZE);
}

#define T(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); \
		return __LINE__; \
	} \
} while (0)

int main(void)
{
	struct httpd_instance inst = { 0 };
	httpd_uri_handler_cb cb_set, cb_unset, cb_reset_all, cb_reset_single, cb_restore;
	struct httpd_response resp;
	struct httpd_form_value v[2];
	static env_t blob;

	env_register_uri_handlers(&inst);
	cb_set = find_cb("/env/set");
	cb_unset = find_cb("/env/unset");
	cb_reset_all = find_cb("/env/reset/all");
	cb_reset_single = find_cb("/env/reset/single");
	cb_restore = find_cb("/env/restore");
	T(cb_set && cb_unset && cb_reset_all && cb_reset_single && cb_restore);

	/* 1. Reset All preserves MAC and device identity (and H3C protected vars). */
	seed_env();
	resp = post_form(cb_reset_all, NULL, 0);
	T(resp.info.code == 200);
	T(saveenv_calls == 1);
	T(!strcmp(host_getenv("foo"), "default-foo"));
	T(host_getenv("custom") == NULL);
	T(!strcmp(host_getenv("ethaddr"), "10:9f:4f:ca:a5:10"));
	T(!strcmp(host_getenv("eth1addr"), "10:9f:4f:ca:a5:11"));
	T(!strcmp(host_getenv("eth2addr"), "10:9f:4f:ca:a5:12"));
	T(!strcmp(host_getenv("serial#"), "SN-UNIT-001"));
	T(!strcmp(host_getenv("sn"), "H3C20260001"));
	T(!strcmp(host_getenv("machid"), "8040001"));
	T(!strcmp(host_getenv("flash_type"), "9"));
	T(!strcmp(host_getenv("soc_hw_version"), "100"));
	T(!strcmp(host_getenv("soc_version_major"), "1"));
	T(!strcmp(host_getenv("soc_version_minor"), "0"));
	T(!strcmp(host_getenv("board_id"), "H3C-A"));
	T(!strcmp(host_getenv("model"), "NX54"));
	T(!strcmp(host_getenv("productname"), "H3C-NX54"));
	T(host_getenv("hw_ver") == NULL); /* absent identity stays absent */
#ifdef CONFIG_H3C_IPQ5018_COMMON
	T(!strcmp(host_getenv("bootcmd"), "current-boot"));
	T(!strcmp(host_getenv("bootargs"), "current-args"));
	T(!strcmp(host_getenv("mtdparts"), "current-parts"));
#endif

	/* 2. Save failure and slot_probe_env_broken roll back RAM on all 5 ops. */
	seed_env();
	saveenv_fail = 1;
	v[0] = fv("name", "foo", 3);
	v[1] = fv("value", "should-rollback", 15);
	resp = post_form(cb_set, v, 2);
	T(resp.info.code == 500);
	T(!strcmp(host_getenv("foo"), "modified-foo"));

	saveenv_fail = 0;
	env_broken_flag = 1;
	saveenv_calls = 0;
	resp = post_form(cb_set, v, 2);
	T(resp.info.code == 500);
	T(saveenv_calls == 0);
	T(!strcmp(host_getenv("foo"), "modified-foo"));
	env_broken_flag = 0;

	saveenv_fail = 1;
	v[0] = fv("name", "custom", 6);
	resp = post_form(cb_unset, v, 1);
	T(resp.info.code == 500);
	T(!strcmp(host_getenv("custom"), "user-extra"));

	v[0] = fv("name", "foo", 3);
	resp = post_form(cb_reset_single, v, 1);
	T(resp.info.code == 500);
	T(!strcmp(host_getenv("foo"), "modified-foo"));

	resp = post_form(cb_reset_all, NULL, 0);
	T(resp.info.code == 500);
	T(!strcmp(host_getenv("foo"), "modified-foo"));
	T(!strcmp(host_getenv("custom"), "user-extra"));
	T(!strcmp(host_getenv("ethaddr"), "10:9f:4f:ca:a5:10"));
	saveenv_fail = 0;

	/* 3. Protect delete (/env/unset), /env/reset/single, and backdoor empty /env/set. */
	seed_env();
	{
		static const char * const protected_ids[] = {
			"ethaddr", "eth1addr", "eth2addr", "eth9addr",
			"serial#", "sn", "SN", "machid", "flash_type",
			"soc_hw_version", "soc_version_major", "soc_version_minor",
			"board_id", "hw_ver", "device_id", "product_id", "model", "productname",
		};
		size_t i;

		for (i = 0; i < ARRAY_SIZE(protected_ids); i++) {
			const char *k = protected_ids[i];

			v[0] = fv("name", k, strlen(k));
			resp = post_form(cb_unset, v, 1);
			T(resp.info.code == 403);
			resp = post_form(cb_reset_single, v, 1);
			T(resp.info.code == 403);
			v[1] = fv("value", "", 0);
			resp = post_form(cb_set, v, 2);
			T(resp.info.code == 403);
		}
		T(saveenv_calls == 0);
		T(!strcmp(host_getenv("ethaddr"), "10:9f:4f:ca:a5:10"));
		T(!strcmp(host_getenv("serial#"), "SN-UNIT-001"));
		T(!strcmp(host_getenv("machid"), "8040001"));
	}

	/* Reject invalid, placeholder, and temporary rescue MAC writes via /env/set. */
	{
		static const char * const bad_macs[] = {
			"", "bad", "00:00:00:00:00:00", "ff:ff:ff:ff:ff:ff",
			"01:11:22:33:44:55", "00:11:22:33:44:55", "00:11:22:33:44:56",
			"02:4e:58:30:00:01", "02:4E:58:30:00:02", "2:4e:58:30:0:1",
		};
		size_t i;

		for (i = 0; i < ARRAY_SIZE(bad_macs); i++) {
			v[0] = fv("name", "ethaddr", 7);
			v[1] = fv("value", bad_macs[i], strlen(bad_macs[i]));
			resp = post_form(cb_set, v, 2);
			T(resp.info.code == 403);
#ifdef CONFIG_H3C_IPQ5018_COMMON
			T(failsafe_env_set_persistent("ethaddr", bad_macs[i]) == -EINVAL);
#endif
		}
		T(saveenv_calls == 0);
		T(!strcmp(host_getenv("ethaddr"), "10:9f:4f:ca:a5:10"));
	}

	/* 4. Import (/env/restore) protection and rollback. */
	seed_env();
	/* 4a. Truncated file rejected without touching RAM. */
	T(env_export(&blob) == 0);
	v[0] = fv("envfile", (const char *)&blob, CONFIG_ENV_SIZE - 1);
	resp = post_form(cb_restore, v, 1);
	T(resp.info.code == 400);
	T(saveenv_calls == 0);

	/* 4b. Backup omitting ethaddr: rejected on ENV-MAC boards (H3C/RAX),
	 * allowed & preserves ART-injected RAM MACs on non-H3C ART boards. */
	{
		const char *pairs[] = {
			"bootcmd=current-boot", "bootargs=current-args", "bootdelay=5",
			"ethact=eth1", "mtdparts=current-parts", "mtdids=nand0=nand0",
			"serial#=SN-UNIT-001", "sn=H3C20260001", "machid=8040001",
			"board_id=H3C-A", "model=NX54", "productname=H3C-NX54", "foo=imported"
		};
		build_blob_from_pairs(&blob, pairs, ARRAY_SIZE(pairs));
		v[0] = fv("envfile", (const char *)&blob, CONFIG_ENV_SIZE);
		resp = post_form(cb_restore, v, 1);
#if defined(CONFIG_H3C_IPQ5018_COMMON) || defined(CONFIG_FAILSAFE_MAC_ENV_ONLY)
		T(resp.info.code == 400);
		T(saveenv_calls == 0);
		T(!strcmp(host_getenv("ethaddr"), "10:9f:4f:ca:a5:10"));
		T(!strcmp(host_getenv("foo"), "modified-foo"));
#else
		T(resp.info.code == 200);
		T(saveenv_calls == 1);
		T(!strcmp(host_getenv("ethaddr"), "10:9f:4f:ca:a5:10"));
		T(!strcmp(host_getenv("eth1addr"), "10:9f:4f:ca:a5:11"));
		T(!strcmp(host_getenv("eth2addr"), "10:9f:4f:ca:a5:12"));
		T(!strcmp(host_getenv("foo"), "imported"));
		/* Re-seed for remaining restore conflict tests. */
		seed_env();
#endif
	}
#if !defined(CONFIG_H3C_IPQ5018_COMMON) && !defined(CONFIG_FAILSAFE_MAC_ENV_ONLY)
	/* 4b2. Non-H3C ART backup omitting ethaddr but conflicting on eth1addr is rejected. */
	{
		const char *pairs[] = {
			"bootcmd=current-boot", "bootargs=current-args", "bootdelay=5",
			"ethact=eth1", "mtdparts=current-parts", "mtdids=nand0=nand0",
			"eth1addr=aa:bb:cc:dd:ee:99",
			"serial#=SN-UNIT-001", "sn=H3C20260001", "machid=8040001",
			"board_id=H3C-A", "model=NX54", "productname=H3C-NX54", "foo=conflict"
		};
		build_blob_from_pairs(&blob, pairs, ARRAY_SIZE(pairs));
		v[0] = fv("envfile", (const char *)&blob, CONFIG_ENV_SIZE);
		resp = post_form(cb_restore, v, 1);
		T(resp.info.code == 400);
		T(saveenv_calls == 0);
		T(!strcmp(host_getenv("eth1addr"), "10:9f:4f:ca:a5:11"));
		T(!strcmp(host_getenv("foo"), "modified-foo"));
	}
#endif

	/* 4c. Backup changing ethaddr to another device's MAC is rejected. */
	{
		const char *pairs[] = {
			"bootcmd=current-boot", "bootargs=current-args", "bootdelay=5",
			"ethact=eth1", "mtdparts=current-parts", "mtdids=nand0=nand0",
			"ethaddr=aa:bb:cc:dd:ee:00",
			"eth1addr=10:9f:4f:ca:a5:11", "eth2addr=10:9f:4f:ca:a5:12",
			"serial#=SN-UNIT-001", "sn=H3C20260001", "machid=8040001",
			"board_id=H3C-A", "model=NX54", "productname=H3C-NX54", "foo=imported"
		};
		build_blob_from_pairs(&blob, pairs, ARRAY_SIZE(pairs));
		v[0] = fv("envfile", (const char *)&blob, CONFIG_ENV_SIZE);
		resp = post_form(cb_restore, v, 1);
		T(resp.info.code == 400);
		T(!strcmp(host_getenv("ethaddr"), "10:9f:4f:ca:a5:10"));
		T(!strcmp(host_getenv("foo"), "modified-foo"));
	}

	/* 4d. Backup deleting serial# or changing machid is rejected. */
	{
		const char *no_serial[] = {
			"bootcmd=current-boot", "bootargs=current-args", "bootdelay=5",
			"ethact=eth1", "mtdparts=current-parts", "mtdids=nand0=nand0",
			"ethaddr=10:9f:4f:ca:a5:10", "eth1addr=10:9f:4f:ca:a5:11",
			"eth2addr=10:9f:4f:ca:a5:12", "sn=H3C20260001",
			"machid=8040001", "board_id=H3C-A", "model=NX54", "productname=H3C-NX54", "foo=imported"
		};
		const char *bad_machid[] = {
			"bootcmd=current-boot", "bootargs=current-args", "bootdelay=5",
			"ethact=eth1", "mtdparts=current-parts", "mtdids=nand0=nand0",
			"ethaddr=10:9f:4f:ca:a5:10", "eth1addr=10:9f:4f:ca:a5:11",
			"eth2addr=10:9f:4f:ca:a5:12", "serial#=SN-UNIT-001",
			"sn=H3C20260001", "machid=8040002", "board_id=H3C-A",
			"model=NX54", "productname=H3C-NX54", "foo=imported"
		};
		build_blob_from_pairs(&blob, no_serial, ARRAY_SIZE(no_serial));
		v[0] = fv("envfile", (const char *)&blob, CONFIG_ENV_SIZE);
		resp = post_form(cb_restore, v, 1);
		T(resp.info.code == 400);
		T(!strcmp(host_getenv("serial#"), "SN-UNIT-001"));

		build_blob_from_pairs(&blob, bad_machid, ARRAY_SIZE(bad_machid));
		resp = post_form(cb_restore, v, 1);
		T(resp.info.code == 400);
		T(!strcmp(host_getenv("machid"), "8040001"));
	}

	/* 4e. Backup matching own ethaddr (case-insensitive) while omitting derived
	 * eth1addr (ethaddr + 1) and runtime flash_type succeeds and preserves them. */
	{
		const char *stock_own[] = {
			"bootcmd=current-boot", "bootargs=current-args", "bootdelay=5",
			"ethact=eth1", "mtdparts=current-parts", "mtdids=nand0=nand0",
			"ethaddr=10:9F:4F:CA:A5:10", "eth2addr=10:9f:4f:ca:a5:12",
			"serial#=SN-UNIT-001", "sn=H3C20260001",
			"machid=8040001", "board_id=H3C-A", "model=NX54", "productname=H3C-NX54", "foo=stock-ok"
		};
		build_blob_from_pairs(&blob, stock_own, ARRAY_SIZE(stock_own));
		v[0] = fv("envfile", (const char *)&blob, CONFIG_ENV_SIZE);
		/* First test save failure rolls back import cleanly. */
		saveenv_fail = 1;
		resp = post_form(cb_restore, v, 1);
		T(resp.info.code == 500);
		T(!strcmp(host_getenv("foo"), "modified-foo"));
		saveenv_fail = 0;

		/* Then test save success. */
		resp = post_form(cb_restore, v, 1);
		T(resp.info.code == 200);
		T(!strcmp(host_getenv("foo"), "stock-ok"));
		T(!strcmp(host_getenv("eth1addr"), "10:9f:4f:ca:a5:11"));
		T(!strcmp(host_getenv("flash_type"), "9"));
	}

	/* 4f. Backup containing temporary rescue MAC is rejected before save. */
	{
		const char *temp_blob[] = {
			"bootcmd=current-boot", "bootargs=current-args", "bootdelay=5",
			"ethact=eth1", "mtdparts=current-parts", "mtdids=nand0=nand0",
			"ethaddr=02:4e:58:30:00:01", "serial#=SN-UNIT-001",
			"sn=H3C20260001", "board_id=H3C-A", "model=NX54", "productname=H3C-NX54"
		};
		seed_env();
		build_blob_from_pairs(&blob, temp_blob, ARRAY_SIZE(temp_blob));
		v[0] = fv("envfile", (const char *)&blob, CONFIG_ENV_SIZE);
		resp = post_form(cb_restore, v, 1);
		T(resp.info.code == 400);
		T(saveenv_calls == 0);
		T(!strcmp(host_getenv("ethaddr"), "10:9f:4f:ca:a5:10"));
	}

	/* 5. Rescue temporary MAC active in RAM: block persistence, allow recovery! */
	seed_env();
	host_setenv("ethaddr", "02:4e:58:30:00:01");
	host_setenv("eth1addr", "02:4e:58:30:00:02");
	host_setenv("eth2addr", NULL);
	saveenv_calls = 0;

	/* Unrelated set / unset / reset_single / reset_all must refuse to persist! */
	v[0] = fv("name", "foo", 3);
	v[1] = fv("value", "blocked", 7);
	resp = post_form(cb_set, v, 2);
	T(resp.info.code == 403);
	T(saveenv_calls == 0);
	T(!strcmp(host_getenv("foo"), "modified-foo"));

	v[0] = fv("name", "custom", 6);
	resp = post_form(cb_unset, v, 1);
	T(resp.info.code == 403);
	T(saveenv_calls == 0);
	T(!strcmp(host_getenv("custom"), "user-extra"));

	v[0] = fv("name", "foo", 3);
	resp = post_form(cb_reset_single, v, 1);
	T(resp.info.code == 403);
	T(saveenv_calls == 0);
	T(!strcmp(host_getenv("foo"), "modified-foo"));

	resp = post_form(cb_reset_all, NULL, 0);
	T(resp.info.code == 403);
	T(saveenv_calls == 0);
	T(!strcmp(host_getenv("foo"), "modified-foo"));
	T(!strcmp(host_getenv("ethaddr"), "02:4e:58:30:00:01"));

	/* Restoring a backup WITHOUT ethaddr while in MAC-rescue mode is refused. */
	{
		const char *missing_mac[] = {
			"bootcmd=current-boot", "bootargs=current-args", "bootdelay=5",
			"ethact=eth1", "mtdparts=current-parts", "mtdids=nand0=nand0",
			"serial#=SN-UNIT-001", "sn=H3C20260001",
			"board_id=H3C-A", "model=NX54", "productname=H3C-NX54", "foo=no-mac"
		};
		build_blob_from_pairs(&blob, missing_mac, ARRAY_SIZE(missing_mac));
		v[0] = fv("envfile", (const char *)&blob, CONFIG_ENV_SIZE);
		resp = post_form(cb_restore, v, 1);
		T(resp.info.code == 400);
		T(saveenv_calls == 0);
		T(!strcmp(host_getenv("ethaddr"), "02:4e:58:30:00:01"));
	}

	/* Recovery path 1: setting real factory ethaddr derives safe eth1addr (never
	 * deleting eth1addr, so production on_ethaddr never zeroes eth1 NIC). */
	v[0] = fv("name", "ethaddr", 7);
	v[1] = fv("value", "10:9F:4F:CA:A5:10", 17);
	sim_eth1_delete_count = 0;
	saveenv_fail = 1;
	resp = post_form(cb_set, v, 2);
	T(resp.info.code == 500);
	T(strstr(resp.data, "RAM restored") != NULL);
	T(!strcmp(host_getenv("ethaddr"), "02:4e:58:30:00:01"));
	T(!strcmp(host_getenv("eth1addr"), "02:4e:58:30:00:02"));
	T(sim_eth1_delete_count == 0 && !sim_mac_is_zero(sim_nic_mac[1]));
	saveenv_fail = 0;

	saveenv_calls = 0;
	resp = post_form(cb_set, v, 2);
	T(resp.info.code == 200);
	T(saveenv_calls == 1);
	T(!strcmp(host_getenv("ethaddr"), "10:9F:4F:CA:A5:10"));
	T(!strcmp(host_getenv("eth1addr"), "10:9f:4f:ca:a5:11"));
	T(sim_eth1_delete_count == 0 && !sim_mac_is_zero(sim_nic_mac[1]));
	T(sim_nic_mac[1][0] == 0x10 && sim_nic_mac[1][5] == 0x11);

	/* Edge base MACs: carry into multicast (00:ff:ff:ff:ff:ff) and placeholder-adjacent (00:11:22:33:44:54). */
	seed_env();
	host_setenv("ethaddr", "02:4e:58:30:00:01");
	host_setenv("eth1addr", "02:4e:58:30:00:02");
	host_setenv("eth2addr", NULL);
	sim_eth1_delete_count = 0;
	v[0] = fv("name", "ethaddr", 7);
	v[1] = fv("value", "00:FF:FF:FF:FF:FF", 17);
	resp = post_form(cb_set, v, 2);
	T(resp.info.code == 200);
	T(!strcmp(host_getenv("eth1addr"), "02:00:00:00:00:00"));
	T(sim_eth1_delete_count == 0 && !sim_mac_is_zero(sim_nic_mac[1]));

	/* Recovery path 2: restoring an OEM backup from rescue mode (missing ethact &
	 * mtdparts, carrying placeholder eth1addr=00:11:22:33:44:56, and real ethaddr). */
	seed_env();
	host_setenv("ethaddr", "02:4e:58:30:00:01");
	host_setenv("eth1addr", "02:4e:58:30:00:02");
	host_setenv("eth2addr", NULL);
	sim_eth1_delete_count = 0;
	saveenv_calls = 0;
	{
		const char *oem_rescue_restore[] = {
			"bootcmd=current-boot", "bootdelay=5",
			"ethaddr=10:9f:4f:ca:a5:10", "eth1addr=00:11:22:33:44:56",
			"serial#=SN-UNIT-001", "sn=H3C20260001",
			"board_id=H3C-A", "model=NX54", "productname=H3C-NX54", "foo=recovered-oem"
		};
		build_blob_from_pairs(&blob, oem_rescue_restore, ARRAY_SIZE(oem_rescue_restore));
		v[0] = fv("envfile", (const char *)&blob, CONFIG_ENV_SIZE);
		resp = post_form(cb_restore, v, 1);
		T(resp.info.code == 200);
		T(saveenv_calls == 1);
		T(!strcmp(host_getenv("ethaddr"), "10:9f:4f:ca:a5:10"));
		T(!strcmp(host_getenv("eth1addr"), "10:9f:4f:ca:a5:11"));
		T(sim_eth1_delete_count == 0 && !sim_mac_is_zero(sim_nic_mac[1]));
		T(!strcmp(host_getenv("foo"), "recovered-oem"));
		T(!strcmp(host_getenv("flash_type"), "9"));
#ifdef CONFIG_H3C_IPQ5018_COMMON
		T(!strcmp(host_getenv("ethact"), "eth1"));
		T(!strcmp(host_getenv("mtdparts"), "current-parts"));
		T(!strcmp(host_getenv("mtdids"), "nand0=nand0"));
		T(!strcmp(host_getenv("bootargs"), "current-args"));
		T(!strcmp(host_getenv("bootcmd"), "current-boot"));
#endif
	}

	/* Recovery path 2b: backup omitting eth1addr from rescue mode derives safe eth1addr. */
	seed_env();
	host_setenv("ethaddr", "02:4e:58:30:00:01");
	host_setenv("eth1addr", "02:4e:58:30:00:02");
	host_setenv("eth2addr", NULL);
	sim_eth1_delete_count = 0;
	saveenv_calls = 0;
	{
		const char *rescue_restore[] = {
			"bootcmd=current-boot", "bootargs=current-args", "bootdelay=5",
			"ethact=eth1", "mtdparts=current-parts", "mtdids=nand0=nand0",
			"ethaddr=10:9f:4f:ca:a5:10", "serial#=SN-UNIT-001",
			"sn=H3C20260001", "board_id=H3C-A", "model=NX54", "productname=H3C-NX54", "foo=recovered"
		};
		build_blob_from_pairs(&blob, rescue_restore, ARRAY_SIZE(rescue_restore));
		v[0] = fv("envfile", (const char *)&blob, CONFIG_ENV_SIZE);
		resp = post_form(cb_restore, v, 1);
		T(resp.info.code == 200);
		T(saveenv_calls == 1);
		T(!strcmp(host_getenv("ethaddr"), "10:9f:4f:ca:a5:10"));
		T(!strcmp(host_getenv("eth1addr"), "10:9f:4f:ca:a5:11"));
		T(sim_eth1_delete_count == 0 && !sim_mac_is_zero(sim_nic_mac[1]));
		T(!strcmp(host_getenv("foo"), "recovered"));
	}

#ifdef CONFIG_H3C_IPQ5018_COMMON
	/* Recovery path 2c: H3C rescue-mode backup trying to overwrite bootcmd or mtdparts is rejected! */
	seed_env();
	host_setenv("ethaddr", "02:4e:58:30:00:01");
	host_setenv("eth1addr", "02:4e:58:30:00:02");
	host_setenv("eth2addr", NULL);
	saveenv_calls = 0;
	{
		const char *evil_bootcmd[] = {
			"bootcmd=evil-boot", "ethaddr=10:9f:4f:ca:a5:10",
			"serial#=SN-UNIT-001", "sn=H3C20260001",
			"board_id=H3C-A", "model=NX54", "productname=H3C-NX54"
		};
		const char *evil_mtdparts[] = {
			"mtdparts=evil-parts", "ethaddr=10:9f:4f:ca:a5:10",
			"serial#=SN-UNIT-001", "sn=H3C20260001",
			"board_id=H3C-A", "model=NX54", "productname=H3C-NX54"
		};
		const char *placeholder_primary[] = {
			"ethaddr=00:11:22:33:44:55", "eth1addr=00:11:22:33:44:56",
			"serial#=SN-UNIT-001", "sn=H3C20260001",
			"board_id=H3C-A", "model=NX54", "productname=H3C-NX54"
		};

		build_blob_from_pairs(&blob, evil_bootcmd, ARRAY_SIZE(evil_bootcmd));
		v[0] = fv("envfile", (const char *)&blob, CONFIG_ENV_SIZE);
		resp = post_form(cb_restore, v, 1);
		T(resp.info.code == 400 && saveenv_calls == 0);
		T(!strcmp(host_getenv("bootcmd"), "current-boot"));

		build_blob_from_pairs(&blob, evil_mtdparts, ARRAY_SIZE(evil_mtdparts));
		resp = post_form(cb_restore, v, 1);
		T(resp.info.code == 400 && saveenv_calls == 0);
		T(!strcmp(host_getenv("mtdparts"), "current-parts"));

		build_blob_from_pairs(&blob, placeholder_primary, ARRAY_SIZE(placeholder_primary));
		resp = post_form(cb_restore, v, 1);
		T(resp.info.code == 400 && saveenv_calls == 0);
		T(!strcmp(host_getenv("ethaddr"), "02:4e:58:30:00:01"));
	}
#endif

	/* 6. Empty-ART 00:11:22:33:44:55/56 placeholder cannot be persisted;
	 * legacy secondary placeholders are cleaned while keeping real MACs. */
	seed_env();
	host_setenv("ethaddr", "00:11:22:33:44:55");
	host_setenv("eth1addr", "00:11:22:33:44:56");
	host_setenv("eth2addr", NULL);
	saveenv_calls = 0;
	v[0] = fv("name", "foo", 3);
	v[1] = fv("value", "blocked-ph", 10);
	resp = post_form(cb_set, v, 2);
	T(resp.info.code == 403 && saveenv_calls == 0);
	T(!strcmp(host_getenv("foo"), "modified-foo"));

	/* Legacy secondary placeholders alongside real ethaddr are cleaned on save. */
	seed_env();
	host_setenv("ethaddr", "10:9f:4f:ca:a5:10");
	host_setenv("eth1addr", "00:11:22:33:44:56");
	host_setenv("eth2addr", "00:11:22:33:44:55");
	sim_eth1_delete_count = 0;
	saveenv_calls = 0;
	v[0] = fv("name", "foo", 3);
	v[1] = fv("value", "cleaned-ph", 10);
	resp = post_form(cb_set, v, 2);
	T(resp.info.code == 200 && saveenv_calls == 1);
	T(!strcmp(host_getenv("ethaddr"), "10:9f:4f:ca:a5:10"));
	T(!strcmp(host_getenv("eth1addr"), "10:9f:4f:ca:a5:11"));
	T(host_getenv("eth2addr") == NULL);
	T(sim_eth1_delete_count == 0 && !sim_mac_is_zero(sim_nic_mac[1]));

	/* 7. OOM rollback failures must NEVER report success or falsely claim "RAM restored". */
	seed_env();
	saveenv_fail = 1;
	env_import_fail_mode = 1; /* env_import returns 0 during rollback */
	v[0] = fv("name", "foo", 3);
	v[1] = fv("value", "oom-rb-0", 8);
	resp = post_form(cb_set, v, 2);
	T(resp.info.code == 500);
	T(strstr(resp.data, "RAM rollback failed") != NULL);
	T(strstr(resp.data, "RAM restored") == NULL);

	seed_env();
	saveenv_fail = 1;
	env_import_fail_mode = 2; /* partial himport_r OOM: returns 1 but drops a key */
	v[0] = fv("name", "foo", 3);
	v[1] = fv("value", "oom-rb-partial", 14);
	resp = post_form(cb_set, v, 2);
	T(resp.info.code == 500);
	T(strstr(resp.data, "RAM rollback failed") != NULL);
	T(strstr(resp.data, "RAM restored") == NULL);

	/* Forward import partial himport_r OOM must not report 200; clean rollback restores RAM. */
	seed_env();
	T(env_export(&blob) == 0);
	env_import_fail_mode = 2;
	env_import_fail_on_call = 1; /* fail forward import, allow rollback import */
	v[0] = fv("envfile", (const char *)&blob, CONFIG_ENV_SIZE);
	resp = post_form(cb_restore, v, 1);
	T(resp.info.code == 500 && saveenv_calls == 0);
	T(!strcmp(host_getenv("foo"), "modified-foo"));

	/* Forward import failure + rollback OOM reports rollback failed, not restored. */
	seed_env();
	T(env_export(&blob) == 0);
	env_import_fail_mode = 1;
	env_import_fail_on_call = 0; /* both forward and rollback fail */
	v[0] = fv("envfile", (const char *)&blob, CONFIG_ENV_SIZE);
	resp = post_form(cb_restore, v, 1);
	T(resp.info.code == 500 && saveenv_calls == 0);
	T(strstr(resp.data, "RAM rollback failed") != NULL);

	/* Snapshot allocation OOM returns 500 "no memory" without touching RAM. */
	seed_env();
	fail_memalign_at = 1;
	v[0] = fv("name", "foo", 3);
	v[1] = fv("value", "oom-snap", 8);
	resp = post_form(cb_set, v, 2);
	T(resp.info.code == 500 && saveenv_calls == 0);
	T(!strcmp(resp.data, "no memory"));
	T(!strcmp(host_getenv("foo"), "modified-foo"));

#ifdef HOSTTEST_DYNAMIC_ENV_RANGE
	/* 8. Verify different CONFIG_ENV_RANGE values: 64 KiB (< CONFIG_ENV_SIZE), 0, header-only, > sizeof(env_t). */
	seed_env();
	board_env_range = 64U << 10;
	host_setenv("foo", "from-64k");
	T(env_export(&blob) == 0);
	host_setenv("foo", "before-64k");
	/* Exact 64 KiB backup succeeds when CONFIG_ENV_RANGE == 64 KiB. */
	v[0] = fv("envfile", (const char *)&blob, (size_t)board_env_range);
	resp = post_form(cb_restore, v, 1);
	T(resp.info.code == 200 && saveenv_calls == 1);
	T(!strcmp(host_getenv("foo"), "from-64k"));
	/* 64 KiB - 1 truncated backup is rejected. */
	v[0] = fv("envfile", (const char *)&blob, (size_t)board_env_range - 1);
	resp = post_form(cb_restore, v, 1);
	T(resp.info.code == 400 && saveenv_calls == 1);
	/* Invalid ENV_RANGE values (0, header-only, > sizeof(env_t)) fail safely without overflow. */
	board_env_range = 0;
	v[0] = fv("envfile", (const char *)&blob, CONFIG_ENV_SIZE);
	resp = post_form(cb_restore, v, 1);
	T(resp.info.code == 500 && saveenv_calls == 1);
	v[0] = fv("name", "foo", 3);
	v[1] = fv("value", "bad-range", 9);
	resp = post_form(cb_set, v, 2);
	T(resp.info.code == 500 && saveenv_calls == 1);
	board_env_range = ENV_HEADER_SIZE;
	v[0] = fv("envfile", (const char *)&blob, CONFIG_ENV_SIZE);
	resp = post_form(cb_restore, v, 1);
	T(resp.info.code == 500);
	board_env_range = (loff_t)sizeof(env_t) + 4096;
	resp = post_form(cb_restore, v, 1);
	T(resp.info.code == 500);
	board_env_range = CONFIG_ENV_SIZE;
#endif

#if defined(CONFIG_H3C_IPQ5018_COMMON)
	puts("ENV_IDENTITY_ROLLBACK_PASS (H3C production callbacks)");
#elif defined(CONFIG_FAILSAFE_MAC_ENV_ONLY)
	puts("ENV_IDENTITY_ROLLBACK_PASS (RAX ENV-only production callbacks)");
#elif defined(HOSTTEST_DYNAMIC_ENV_RANGE)
	puts("ENV_IDENTITY_ROLLBACK_PASS (dynamic ENV_RANGE production callbacks)");
#else
	puts("ENV_IDENTITY_ROLLBACK_PASS (generic non-H3C ART production callbacks)");
#endif
	return 0;
}
