// SPDX-License-Identifier: GPL-2.0+
#include <common.h>
#include <malloc.h>
#include <mibib_presets.h>
#include <net/httpd.h>

#define DUAL_URI "/mibib/preset/dual"
#define BIG_URI "/mibib/preset/big"
#define XL_URI "/mibib/preset/xl"

static const struct {
	enum mibib_preset preset;
	const char *uri;
	const char *id;
} presets[] = {
	{ MIBIB_PRESET_DUAL, DUAL_URI, "dual" },
	{ MIBIB_PRESET_BIG, BIG_URI, "big" },
	{ MIBIB_PRESET_XL, XL_URI, "xl" },
};

static void send_presets(enum httpd_uri_handler_status status,
			 struct httpd_request *request,
			 struct httpd_response *response)
{
	const struct mibib_preset_part *parts;
	unsigned int i, j, count;
	char *json, *out;
	u32 size = mibib_preset_size(CONFIG_FAILSAFE_MIBIB_PROFILE);

	if (status != HTTP_CB_NEW)
		return;
	response->status = HTTP_RESP_STD;
	response->info.connection_close = 1;
	response->info.content_length = 0;
	response->info.code = 404;
	if (request->method != HTTP_GET)
		return;

	for (i = 0; i < ARRAY_SIZE(presets); i++) {
		if (strcmp(request->urih->uri, presets[i].uri))
			continue;
		if (!mibib_preset_parts(CONFIG_FAILSAFE_MIBIB_PROFILE, presets[i].preset, &count))
			return;
		out = malloc(size);
		if (!out)
			goto no_memory;
		if (mibib_preset_build(CONFIG_FAILSAFE_MIBIB_PROFILE, presets[i].preset,
				       (u8 *)out, size)) {
			free(out);
			return;
		}
		response->info.content_type = "application/octet-stream";
		goto send;
	}

	json = malloc(256);
	if (!json)
		goto no_memory;
	out = json;
	*out++ = '[';
	for (i = 0; i < ARRAY_SIZE(presets); i++) {
		parts = mibib_preset_parts(CONFIG_FAILSAFE_MIBIB_PROFILE, presets[i].preset, &count);
		for (j = 0; j < count; j++) {
			if (strcmp(parts[j].name, "rootfs"))
				continue;
			out += snprintf(out, json + 256 - out, "%s{\"id\":\"%s\",\"rootfs_bytes\":%u}",
					out == json + 1 ? "" : ",", presets[i].id,
					parts[j].blocks * RT3_MIBIB_BLOCK);
			break;
		}
	}
	*out++ = ']';
	size = out - json;
	out = json;
	response->info.content_type = "application/json";
send:
	response->info.code = 200;
	response->info.content_length = size;
	response->data = out;
	response->size = size;
	response->gunzip_buffer = out; /* Freed by HTTP response cleanup. */
	return;

no_memory:
	response->info.code = 500;
}

void mibib_preset_register(struct httpd_instance *inst)
{
	unsigned int i;

	httpd_register_uri_handler(inst, "/mibib/presets", send_presets, NULL);
	for (i = 0; i < ARRAY_SIZE(presets); i++)
		httpd_register_uri_handler(inst, presets[i].uri, send_presets, NULL);
}
