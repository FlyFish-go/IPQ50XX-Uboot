// SPDX-License-Identifier: GPL-2.0
/* Run the real RAX environment and MAC handlers against the same RAM store. */
#define main env_suite
#include "env_identity_rollback_hosttest.c"
#undef main
#include "../failsafe/modules/mac_rt3000_b.c"

int eth_getenv_enetaddr(const char *name, uchar *mac)
{
	const char *s = host_getenv(name);
	return s && !h3c_mac_str_parse(s, mac);
}

int main(void)
{
	struct httpd_instance inst = { 0 };
	struct httpd_request req = { .method = HTTP_GET };
	struct httpd_response response = { 0 };
	struct httpd_form_value value;
	httpd_uri_handler_cb info, set;

	seed_env();
	mac_register_uri_handlers(&inst);
	info = find_cb("/mac/info");
	set = find_cb("/mac/set");
	T(info && set);
	host_setenv("ethaddr", H3C_RESCUE_TEMP_ETHADDR_STR);
	info(HTTP_CB_NEW, &req, &response);
	T(response.info.code == 200 && strstr(response.data, "\"macs\":[]"));
	value = fv("mac_data", H3C_RESCUE_TEMP_ETHADDR_STR, 17);
	T(post_form(set, &value, 1).info.code == 400 && !saveenv_calls);
	value = fv("mac_data", "02:AB:CD:00:11:22", 17);
	T(post_form(set, &value, 1).info.code == 200 && saveenv_calls == 1);
	info(HTTP_CB_NEW, &req, &response);
	T(response.info.code == 200 && strstr(response.data, "02:AB:CD:00:11:22"));
	info(HTTP_CB_CLOSED, &req, &response);
	saveenv_fail = 1;
	value = fv("mac_data", "02:AB:CD:00:11:23", 17);
	T(post_form(set, &value, 1).info.code == 500);
	T(!strcmp(host_getenv("ethaddr"), "02:AB:CD:00:11:22"));
	T(failsafe_env_set_persistent("bootcmd", "bad") == -EINVAL);

	/* Empty-ART 00:11:22:33:44:55/56 placeholders: hidden, blocked on unrelated save,
	 * cleaned via derived eth1addr when setting real ethaddr, never zeroing eth1 NIC. */
	seed_env();
	host_setenv("ethaddr", "00:11:22:33:44:55");
	host_setenv("eth1addr", "00:11:22:33:44:56");
	host_setenv("eth2addr", "00:11:22:33:44:55");
	sim_eth1_delete_count = 0;
	saveenv_calls = 0;
	info(HTTP_CB_NEW, &req, &response);
	T(response.info.code == 200 && strstr(response.data, "\"macs\":[]"));
	value = fv("mac_data", "00:11:22:33:44:55", 17);
	T(post_form(set, &value, 1).info.code == 400 && !saveenv_calls);
	{
		struct httpd_form_value env_v[2] = {
			fv("name", "foo", 3), fv("value", "blocked", 7)
		};
		httpd_uri_handler_cb env_set;

		env_register_uri_handlers(&inst);
		env_set = find_cb("/env/set");
		T(env_set != NULL);
		T(post_form(env_set, env_v, 2).info.code == 403 && !saveenv_calls);
	}
	value = fv("mac_data", "02:AB:CD:00:11:22", 17);
	T(post_form(set, &value, 1).info.code == 200 && saveenv_calls == 1);
	T(!strcmp(host_getenv("ethaddr"), "02:AB:CD:00:11:22"));
	T(!strcmp(host_getenv("eth1addr"), "02:ab:cd:00:11:23"));
	T(host_getenv("eth2addr") == NULL);
	T(sim_eth1_delete_count == 0 && !sim_mac_is_zero(sim_nic_mac[1]));

	/* Existing real factory eth1addr is preserved when updating ethaddr. */
	seed_env();
	host_setenv("ethaddr", "02:4e:58:30:00:01");
	host_setenv("eth1addr", "10:9f:4f:ca:a5:20");
	host_setenv("eth2addr", NULL);
	saveenv_calls = 0;
	value = fv("mac_data", "10:9F:4F:CA:A5:10", 17);
	T(post_form(set, &value, 1).info.code == 200 && saveenv_calls == 1);
	T(!strcmp(host_getenv("ethaddr"), "10:9F:4F:CA:A5:10"));
	T(!strcmp(host_getenv("eth1addr"), "10:9f:4f:ca:a5:20"));

	puts("RAX ENV-only MAC callbacks and rollback passed");
	return 0;
}
