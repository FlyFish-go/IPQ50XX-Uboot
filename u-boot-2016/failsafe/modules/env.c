/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2026 Yuzhii0718
 *
 * All rights reserved.
 *
 * This file is part of the project bl-mt798x-dhcpd
 * You may not use, copy, modify or distribute this file except in compliance with the license agreement.
 *
 * Failsafe environment management
 */

/*
 * Modified by: chenxin527
 */

#include <common.h>
#include <environment.h>
#include <errno.h>
#include <malloc.h>
#include <net/httpd.h>
#include <failsafe_env_text.h>
#include <h3c_ethaddr.h>
#include <search.h>
#ifdef CONFIG_H3C_IPQ5018_COMMON
#include <rt3000_b_env.h>
#endif

#include "modules.h"
#include <slot_probe.h>

#include <h3c_board_profile.h>
#define RT3_ENV_BOARD_LABEL H3C_BOARD_LABEL

#define ENV_NAME_MAX_LEN 128

DECLARE_GLOBAL_DATA_PTR;

#ifdef CONFIG_H3C_IPQ5018_COMMON
static struct failsafe_env_text_buffer *failsafe_env_current_text;

static int failsafe_env_append_entry(ENTRY *entry)
{
	if (!entry)
		return -EINVAL;
	return failsafe_env_text_append(failsafe_env_current_text,
			entry->key, entry->data);
}
#endif

static void failsafe_env_free_session(enum httpd_uri_handler_status status,
	struct httpd_response *response)
{
	if (status != HTTP_CB_CLOSED)
		return;

	if (response->session_data) {
		free(response->session_data);
		response->session_data = NULL;
	}
}

static void failsafe_http_reply_text(struct httpd_response *response, int code,
	const char *text)
{
	response->status = HTTP_RESP_STD;
	response->data = text ? text : "";
	response->size = strlen(response->data);
	response->info.code = code;
	response->info.connection_close = 1;
	response->info.content_type = "text/plain";
}

static int failsafe_env_get_form_value(struct httpd_request *request,
	const char *key, char **out, size_t max_len, bool allow_empty)
{
	struct httpd_form_value *v;
	char *buf;
	size_t n;

	if (!request || !key || !out)
		return -EINVAL;

#ifdef CONFIG_H3C_IPQ5018_COMMON
	{
		u32 i, matches = 0;
		if (request->form.count > MAX_HTTP_FORM_VALUE_ITEMS)
			return -EINVAL;
		v = NULL;
		for (i = 0; i < request->form.count; i++) {
			struct httpd_form_value *candidate = &request->form.values[i];
			if (candidate->name && !strcmp(candidate->name, key)) {
				v = candidate;
				matches++;
			}
		}
		if (matches > 1)
			return -EINVAL;
	}
#else
	v = httpd_request_find_value(request, key);
#endif
	if (!v || !v->data) {
		if (allow_empty) {
			buf = strdup("");
			if (!buf)
				return -ENOMEM;
			*out = buf;
			return 0;
		}
		return -EINVAL;
	}

	n = v->size;
	if (!allow_empty && !n)
		return -EINVAL;
	if (n > max_len)
		return -E2BIG;
	if (memchr(v->data, '\0', n))
		return -EINVAL;

	buf = malloc(n + 1);
	if (!buf)
		return -ENOMEM;

	memcpy(buf, v->data, n);
	buf[n] = '\0';
	*out = buf;
	return 0;
}

#ifndef CONFIG_H3C_IPQ5018_COMMON
static char *failsafe_env_export_text(size_t *out_len)
{
	env_t *envbuf;
	char *out;
	size_t out_sz, i, n;

	if (out_len)
		*out_len = 0;
#ifdef CONFIG_ENV_RANGE
	if (CONFIG_ENV_RANGE <= (loff_t)offsetof(env_t, data) ||
	    (size_t)CONFIG_ENV_RANGE > sizeof(*envbuf))
		return NULL;
#endif

	envbuf = malloc(sizeof(*envbuf));
	if (!envbuf)
		return NULL;

	if (env_export(envbuf)) {
		free(envbuf);
		return NULL;
	}

	out_sz = ENV_SIZE + 2;
	out = malloc(out_sz);
	if (!out) {
		free(envbuf);
		return NULL;
	}

	n = 0;
	for (i = 0; i < ENV_SIZE - 1 && n < out_sz - 1; i++) {
		if (envbuf->data[i] == '\0' && envbuf->data[i + 1] == '\0')
			break;

		if (envbuf->data[i] == '\0')
			out[n++] = '\n';
		else
			out[n++] = envbuf->data[i];
	}

	if (n > 0 && out[n - 1] != '\n' && n < out_sz - 1)
		out[n++] = '\n';

	out[n] = '\0';
	if (out_len)
		*out_len = n;

	free(envbuf);
	return out;
}
#endif /* generic fixed-size ENV export */

static bool failsafe_env_ram_ready(void)
{
	return (gd->flags & GD_FLG_ENV_READY) && env_htab.table;
}

#ifdef CONFIG_H3C_IPQ5018_COMMON
static char *failsafe_env_export_ram_text(size_t *out_len)
{
	struct failsafe_env_text_buffer text;
	size_t measured_len;
	char *out;
	int ret;

	if (out_len)
		*out_len = 0;
	if (!failsafe_env_ram_ready())
		return NULL;

	/* Measure first so RAM-only values are not limited by the flash env size. */
	text.data = NULL;
	text.size = 0;
	text.len = 0;
	failsafe_env_current_text = &text;
	ret = hwalk_r(&env_htab, failsafe_env_append_entry);
	failsafe_env_current_text = NULL;
	if (ret || text.len == (size_t)-1)
		return NULL;
	measured_len = text.len;

	out = malloc(measured_len + 1);
	if (!out)
		return NULL;
	text.data = out;
	text.size = measured_len + 1;
	text.len = 0;
	out[0] = '\0';
	failsafe_env_current_text = &text;
	ret = hwalk_r(&env_htab, failsafe_env_append_entry);
	failsafe_env_current_text = NULL;
	if (ret || text.len != measured_len) {
		free(out);
		return NULL;
	}
	if (out_len)
		*out_len = text.len;
	return out;
}
#endif /* H3C shared RAM ENV read path */

/* MAC and device identity variables preserved across reset and protected on delete/import. */
#define FAILSAFE_ENV_MAC_COUNT 6
#define FAILSAFE_ENV_PERSIST_ID_COUNT 9
#define FAILSAFE_ENV_PLATFORM_ID_COUNT 5

static const char * const failsafe_env_mac_names[FAILSAFE_ENV_MAC_COUNT] = {
	"ethaddr", "eth1addr", "eth2addr", "eth3addr", "eth4addr", "eth5addr",
};

static const char * const failsafe_env_persist_id_names[FAILSAFE_ENV_PERSIST_ID_COUNT] = {
	"serial#", "sn", "SN", "board_id", "hw_ver", "device_id", "product_id", "model", "productname",
};

static const char * const failsafe_env_platform_id_names[FAILSAFE_ENV_PLATFORM_ID_COUNT] = {
	"machid", "flash_type", "soc_hw_version", "soc_version_major", "soc_version_minor",
};

struct failsafe_env_identity_snapshot {
	char *mac[FAILSAFE_ENV_MAC_COUNT];
	char *persist_id[FAILSAFE_ENV_PERSIST_ID_COUNT];
	char *platform_id[FAILSAFE_ENV_PLATFORM_ID_COUNT];
};

static int failsafe_env_name_identity(const char *name)
{
	unsigned int i;

	if (!name)
		return 0;
	for (i = 0; i < FAILSAFE_ENV_PERSIST_ID_COUNT; i++)
		if (!strcmp(name, failsafe_env_persist_id_names[i]))
			return 1;
	for (i = 0; i < FAILSAFE_ENV_PLATFORM_ID_COUNT; i++)
		if (!strcmp(name, failsafe_env_platform_id_names[i]))
			return 1;
	return 0;
}

static int failsafe_env_name_mac_or_identity(const char *name)
{
	return h3c_env_is_ethaddr_name(name) || failsafe_env_name_identity(name);
}

static int failsafe_env_set_value_allowed(const char *name, const char *value)
{
	if (!name || !value)
		return 0;
	if (h3c_env_is_ethaddr_name(name))
		return h3c_mac_str_is_valid_factory_write(value);
	/* In U-Boot, setenv(name, "") deletes the variable; block backdoor deletes. */
	if (failsafe_env_name_identity(name) && value[0] == '\0')
		return 0;
	return 1;
}

static int failsafe_env_has_rescue_temp_mac(void)
{
	unsigned int i;

	for (i = 0; i < FAILSAFE_ENV_MAC_COUNT; i++) {
		const char *value = getenv(failsafe_env_mac_names[i]);

		if (value && h3c_mac_str_is_nonpersistent(value))
			return 1;
	}
	return 0;
}

static int failsafe_env_identity_capture(struct failsafe_env_identity_snapshot *snap)
{
	unsigned int i;

	memset(snap, 0, sizeof(*snap));
	for (i = 0; i < FAILSAFE_ENV_MAC_COUNT; i++) {
		const char *value = getenv(failsafe_env_mac_names[i]);
		if (value) {
			snap->mac[i] = strdup(value);
			if (!snap->mac[i])
				goto fail;
		}
	}
	for (i = 0; i < FAILSAFE_ENV_PERSIST_ID_COUNT; i++) {
		const char *value = getenv(failsafe_env_persist_id_names[i]);
		if (value) {
			snap->persist_id[i] = strdup(value);
			if (!snap->persist_id[i])
				goto fail;
		}
	}
	for (i = 0; i < FAILSAFE_ENV_PLATFORM_ID_COUNT; i++) {
		const char *value = getenv(failsafe_env_platform_id_names[i]);
		if (value) {
			snap->platform_id[i] = strdup(value);
			if (!snap->platform_id[i])
				goto fail;
		}
	}
	return 0;
fail:
	for (i = 0; i < FAILSAFE_ENV_MAC_COUNT; i++) {
		free(snap->mac[i]);
		snap->mac[i] = NULL;
	}
	for (i = 0; i < FAILSAFE_ENV_PERSIST_ID_COUNT; i++) {
		free(snap->persist_id[i]);
		snap->persist_id[i] = NULL;
	}
	for (i = 0; i < FAILSAFE_ENV_PLATFORM_ID_COUNT; i++) {
		free(snap->platform_id[i]);
		snap->platform_id[i] = NULL;
	}
	return -ENOMEM;
}

static void failsafe_env_identity_free(struct failsafe_env_identity_snapshot *snap)
{
	unsigned int i;

	for (i = 0; i < FAILSAFE_ENV_MAC_COUNT; i++)
		free(snap->mac[i]);
	for (i = 0; i < FAILSAFE_ENV_PERSIST_ID_COUNT; i++)
		free(snap->persist_id[i]);
	for (i = 0; i < FAILSAFE_ENV_PLATFORM_ID_COUNT; i++)
		free(snap->platform_id[i]);
}

static int failsafe_env_restore_one(const char *name, const char *saved)
{
	const char *current = getenv(name);

	/* Deleting an already absent key reports failure in this U-Boot.
	 * A preserved absent key needs no mutation. */
	if ((!current && !saved) ||
	    (current && saved && !strcmp(current, saved)))
		return 0;
	return setenv(name, saved) ? -EIO : 0;
}

static int failsafe_env_identity_restore(const struct failsafe_env_identity_snapshot *snap)
{
	unsigned int i;
	unsigned char base_mac[6], derived_mac[6];
	char derived_str[18];
	int base_factory = snap->mac[0] &&
			   h3c_mac_str_parse(snap->mac[0], base_mac) == 0 &&
			   h3c_mac_is_factory(base_mac);

	for (i = 0; i < FAILSAFE_ENV_MAC_COUNT; i++) {
		const char *target = snap->mac[i];

		if (base_factory && i > 0 && target &&
		    h3c_mac_str_is_nonpersistent(target)) {
			if (i == 1) {
				if (h3c_mac_derive_secondary(base_mac, derived_mac) != 0)
					return -EIO;
				h3c_mac_format_lower(derived_mac, derived_str);
				target = derived_str;
			} else {
				target = NULL;
			}
		}
		if (failsafe_env_restore_one(failsafe_env_mac_names[i], target))
			return -EIO;
	}
	for (i = 0; i < FAILSAFE_ENV_PERSIST_ID_COUNT; i++)
		if (failsafe_env_restore_one(failsafe_env_persist_id_names[i], snap->persist_id[i]))
			return -EIO;
	for (i = 0; i < FAILSAFE_ENV_PLATFORM_ID_COUNT; i++)
		if (failsafe_env_restore_one(failsafe_env_platform_id_names[i], snap->platform_id[i]))
			return -EIO;
	return 0;
}

static int failsafe_env_identity_import_check(const struct failsafe_env_identity_snapshot *snap)
{
	unsigned int i;
	unsigned char cur_base[6], old_mac[6], new_mac[6], derived[6];
	char derived_str[18];
#if defined(CONFIG_H3C_IPQ5018_COMMON) || defined(CONFIG_FAILSAFE_MAC_ENV_ONLY)
	unsigned char old_base[6];
	int old_base_factory = 0;

	if (snap->mac[0] && h3c_mac_str_parse(snap->mac[0], old_base) == 0 &&
	    h3c_mac_is_factory(old_base))
		old_base_factory = 1;
#endif

	for (i = 0; i < FAILSAFE_ENV_MAC_COUNT; i++) {
		const char *old_val = snap->mac[i];
		const char *new_val = getenv(failsafe_env_mac_names[i]);
		const char *cur_base_val = getenv("ethaddr");
		int cur_base_factory = cur_base_val &&
				       h3c_mac_str_parse(cur_base_val, cur_base) == 0 &&
				       h3c_mac_is_factory(cur_base);
		int old_is_nonpersist = old_val && h3c_mac_str_is_nonpersistent(old_val);
		int old_is_factory = old_val &&
				     h3c_mac_str_parse(old_val, old_mac) == 0 &&
				     h3c_mac_is_factory(old_mac);

		if (new_val) {
			if (h3c_mac_str_is_rescue_temp(new_val))
				return -EACCES;
			if (h3c_mac_str_parse(new_val, new_mac) != 0)
				return -EPERM;
			if (h3c_mac_is_placeholder(new_mac)) {
				/*
				 * Never accept placeholder primary ethaddr. Stock OEM backups
				 * may carry placeholder eth1addr=00:11:22:33:44:56 alongside a
				 * real factory ethaddr: preserve an existing real address or
				 * derive a safe factory secondary MAC without zeroing the NIC.
				 */
				if (i == 0 || !cur_base_factory)
					return -EPERM;
				if (old_is_factory) {
					if (setenv(failsafe_env_mac_names[i], old_val))
						return -EIO;
					continue;
				}
				if (i == 1) {
					if (h3c_mac_derive_secondary(cur_base, derived) != 0)
						return -EPERM;
					h3c_mac_format_lower(derived, derived_str);
					if (setenv("eth1addr", derived_str))
						return -EIO;
					continue;
				}
				if (setenv(failsafe_env_mac_names[i], NULL))
					return -EIO;
				continue;
			}
			if (!h3c_mac_is_factory(new_mac))
				return -EPERM;
			if (old_is_factory && memcmp(old_mac, new_mac, 6))
				return -EPERM;
		} else {
			if (i == 0) {
#if defined(CONFIG_H3C_IPQ5018_COMMON) || defined(CONFIG_FAILSAFE_MAC_ENV_ONLY)
				if (old_is_nonpersist || old_is_factory)
					return -EPERM;
#else
				if (old_val && h3c_mac_str_is_rescue_temp(old_val))
					return -EPERM;
				if (old_is_factory) {
					/* Non-H3C ART injects RAM MACs while OEM ENV backups omit them. */
					if (setenv("ethaddr", old_val))
						return -EIO;
					continue;
				}
#endif
				continue;
			}
			if (old_is_factory) {
#if !defined(CONFIG_H3C_IPQ5018_COMMON) && !defined(CONFIG_FAILSAFE_MAC_ENV_ONLY)
				/* Non-H3C ART injects RAM MACs while OEM ENV backups omit them. */
				if (setenv(failsafe_env_mac_names[i], old_val))
					return -EIO;
				continue;
#else
				/* Allow restoring an OEM backup that stores only ethaddr when
				 * eth1addr in RAM was auto-derived from ethaddr. Keep eth1addr
				 * alive in RAM for the active network interface. */
				if (i == 1 && old_base_factory && cur_base_factory &&
				    !memcmp(cur_base, old_base, 6)) {
					unsigned char next_mac[6];

					h3c_mac_next(old_base, next_mac);
					if (!memcmp(old_mac, next_mac, 6) ||
					    (h3c_mac_derive_secondary(old_base, derived) == 0 &&
					     !memcmp(old_mac, derived, 6))) {
						if (setenv("eth1addr", old_val))
							return -EIO;
						continue;
					}
				}
				return -EPERM;
#endif
			}
			/* Exiting rescue/placeholder eth1addr with a restored factory ethaddr:
			 * derive a safe factory eth1addr so the active NIC does not stay stale. */
			if (i == 1 && old_is_nonpersist && cur_base_factory) {
				if (h3c_mac_derive_secondary(cur_base, derived) != 0)
					return -EPERM;
				h3c_mac_format_lower(derived, derived_str);
				if (setenv("eth1addr", derived_str))
					return -EIO;
			}
		}
	}

	for (i = 0; i < FAILSAFE_ENV_PERSIST_ID_COUNT; i++) {
		const char *old_val = snap->persist_id[i];
		const char *new_val = getenv(failsafe_env_persist_id_names[i]);

		if (old_val && (!new_val || strcmp(old_val, new_val)))
			return -EPERM;
	}

	for (i = 0; i < FAILSAFE_ENV_PLATFORM_ID_COUNT; i++) {
		const char *old_val = snap->platform_id[i];
		const char *new_val = getenv(failsafe_env_platform_id_names[i]);

		if (!old_val)
			continue;
		if (new_val) {
			if (strcmp(old_val, new_val))
				return -EPERM;
		} else {
			/* Runtime platform identity omitted by a stock backup: keep current. */
			if (setenv(failsafe_env_platform_id_names[i], old_val))
				return -EIO;
		}
	}

	return 0;
}

typedef int (*rt3_env_mutator_fn)(void *arg);

struct rt3_env_pair {
	const char *name;
	const char *value;
};

#ifdef CONFIG_H3C_IPQ5018_COMMON
#define RT3_ENV_PROTECTED_COUNT 6

static const char * const rt3_env_protected_names[RT3_ENV_PROTECTED_COUNT] = {
	"bootcmd", "bootargs", "bootdelay", "ethact", "mtdparts", "mtdids",
};

struct rt3_env_protected_snapshot {
	char *value[RT3_ENV_PROTECTED_COUNT];
};

static int rt3_env_name_valid(const char *name)
{
	size_t i, len;
	unsigned char c;

	if (!name)
		return 0;
	len = strnlen(name, ENV_NAME_MAX_LEN + 1);
	if (!len || len > ENV_NAME_MAX_LEN)
		return 0;
	for (i = 0; i < len; i++) {
		c = (unsigned char)name[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		      (c >= '0' && c <= '9') || c == '_'))
			return 0;
		if (!i && c >= '0' && c <= '9')
			return 0;
	}
	return 1;
}

static int rt3_env_name_protected(const char *name)
{
	unsigned int i;

	for (i = 0; i < RT3_ENV_PROTECTED_COUNT; i++)
		if (!strcmp(name, rt3_env_protected_names[i]))
			return 1;
	return 0;
}

static int rt3_env_value_valid(const char *value)
{
	size_t i, len;
	unsigned char c;

	if (!value)
		return 0;
	len = strnlen(value, ENV_SIZE);
	if (len >= ENV_SIZE)
		return 0;
	for (i = 0; i < len; i++) {
		c = (unsigned char)value[i];
		if (c < 0x20 || c == 0x7f)
			return 0;
	}
	return 1;
}

static int rt3_env_protected_capture(struct rt3_env_protected_snapshot *snap)
{
	unsigned int i;

	memset(snap, 0, sizeof(*snap));
	for (i = 0; i < RT3_ENV_PROTECTED_COUNT; i++) {
		const char *value = getenv(rt3_env_protected_names[i]);
		if (value) {
			snap->value[i] = strdup(value);
			if (!snap->value[i])
				goto fail;
		}
	}
	return 0;
fail:
	while (i)
		free(snap->value[--i]);
	return -ENOMEM;
}

static void rt3_env_protected_free(struct rt3_env_protected_snapshot *snap)
{
	unsigned int i;

	for (i = 0; i < RT3_ENV_PROTECTED_COUNT; i++)
		free(snap->value[i]);
}

static int rt3_env_protected_equal(const struct rt3_env_protected_snapshot *snap)
{
	unsigned int i;

	for (i = 0; i < RT3_ENV_PROTECTED_COUNT; i++) {
		const char *value = getenv(rt3_env_protected_names[i]);
		if ((!value) != (!snap->value[i]) ||
		    (value && strcmp(value, snap->value[i])))
			return 0;
	}
	return 1;
}

static int rt3_env_protected_restore(const struct rt3_env_protected_snapshot *snap)
{
	unsigned int i;

	for (i = 0; i < RT3_ENV_PROTECTED_COUNT; i++) {
		const char *current = getenv(rt3_env_protected_names[i]);
		/* Deleting an already absent key reports failure in this U-Boot.
		 * A preserved absent key needs no mutation. */
		if ((!current && !snap->value[i]) ||
		    (current && snap->value[i] && !strcmp(current, snap->value[i])))
			continue;
		if (setenv(rt3_env_protected_names[i], snap->value[i]))
			return -EIO;
	}
	return 0;
}
#endif /* CONFIG_H3C_IPQ5018_COMMON */

static env_t *rt3_env_snapshot(void)
{
	env_t *snapshot;

	if (!failsafe_env_ram_ready())
		return NULL;
#ifdef CONFIG_ENV_RANGE
	if (CONFIG_ENV_RANGE <= (loff_t)offsetof(env_t, data) ||
	    (size_t)CONFIG_ENV_RANGE > sizeof(*snapshot))
		return NULL;
#endif
	snapshot = (env_t *)memalign(ARCH_DMA_MINALIGN, sizeof(*snapshot));
	if (!snapshot)
		return NULL;
	memset(snapshot, 0, sizeof(*snapshot));
	if (env_export(snapshot) ||
	    crc32(0, snapshot->data, ENV_SIZE) != snapshot->crc) {
		free(snapshot);
		return NULL;
	}
	return snapshot;
}

static int rt3_env_rollback_ram(env_t *snapshot)
{
	size_t pos = 0;

	/* env_import returns one on a complete import, zero on CRC/import failure. */
	if (env_import((const char *)snapshot, 1) != 1 ||
	    !failsafe_env_ram_ready()) {
		printf("%s ENV RAM rollback failed\n", RT3_ENV_BOARD_LABEL);
		return -EFAULT;
	}
	/* Verify every exported key survived import (catches partial himport_r OOM). */
	while (pos < (size_t)ENV_SIZE && snapshot->data[pos] != '\0') {
		size_t end = pos;
		size_t eq;

		while (end < (size_t)ENV_SIZE && snapshot->data[end] != '\0')
			end++;
		if (end == (size_t)ENV_SIZE)
			break;
		eq = pos;
		while (eq < end && snapshot->data[eq] != '=')
			eq++;
		if (eq > pos && eq + 1 < end && eq - pos <= ENV_NAME_MAX_LEN) {
			char key[ENV_NAME_MAX_LEN + 1];
			const char *val = (const char *)(snapshot->data + eq + 1);
			const char *cur;

			memcpy(key, snapshot->data + pos, eq - pos);
			key[eq - pos] = '\0';
			cur = getenv(key);
			if (!cur || (!memchr(val, '\\', end - eq - 1) &&
				     strcmp(cur, val) != 0)) {
				printf("%s ENV RAM rollback incomplete for %s\n",
				       RT3_ENV_BOARD_LABEL, key);
				return -EFAULT;
			}
		}
		pos = end + 1;
	}
	return 0;
}

static int rt3_env_transaction(rt3_env_mutator_fn mutate, void *arg,
			       int preserve_protected)
{
#ifdef CONFIG_H3C_IPQ5018_COMMON
	struct rt3_env_protected_snapshot protected;
	int protected_freed = 0;
#endif
	struct failsafe_env_identity_snapshot identity;
	int identity_freed = 0;
	env_t *snapshot;
	int ret, rollback_ret;

#if defined(CONFIG_IPQ40XX_ENV) || defined(CONFIG_IPQ807X_ENV) ||	\
	defined(CONFIG_IPQ806X_ENV) || defined(CONFIG_IPQ5018_ENV) ||	\
	defined(CONFIG_IPQ5332_ENV) || defined(CONFIG_IPQ6018_ENV) ||	\
	defined(CONFIG_IPQ9574_ENV)
	/* The IPQ backend is a runtime function pointer, including diagnostics. */
	if (!saveenv)
		return -EROFS;
#endif
	snapshot = rt3_env_snapshot();
	if (!snapshot)
		return -ENOMEM;
#ifdef CONFIG_H3C_IPQ5018_COMMON
	ret = rt3_env_protected_capture(&protected);
	if (ret) {
		free(snapshot);
		return ret;
	}
#endif
	ret = failsafe_env_identity_capture(&identity);
	if (ret) {
#ifdef CONFIG_H3C_IPQ5018_COMMON
		rt3_env_protected_free(&protected);
#endif
		free(snapshot);
		return ret;
	}
	ret = mutate(arg);
	if (ret >= 0 && preserve_protected) {
#ifdef CONFIG_H3C_IPQ5018_COMMON
		if (rt3_env_protected_restore(&protected))
			ret = -EIO;
#endif
		if (ret >= 0 && failsafe_env_identity_restore(&identity))
			ret = -EIO;
	}
	if (ret == 2) {
#ifdef CONFIG_H3C_IPQ5018_COMMON
		unsigned int i;

		/*
		 * Never allow an import to overwrite or inject protected boot
		 * commands or partition mappings. If an OEM backup omits a
		 * runtime-only protected variable (such as ethact), preserve
		 * the current runtime value.
		 */
		for (i = 0; i < RT3_ENV_PROTECTED_COUNT; i++) {
			const char *old_val = protected.value[i];
			const char *new_val = getenv(rt3_env_protected_names[i]);

			if (new_val) {
				if (!old_val || strcmp(old_val, new_val)) {
					ret = -EPERM;
					break;
				}
			} else if (old_val) {
				if (setenv(rt3_env_protected_names[i], old_val)) {
					ret = -EIO;
					break;
				}
			}
		}
#endif
		if (ret == 2)
			ret = failsafe_env_identity_import_check(&identity);
	} else {
#ifdef CONFIG_H3C_IPQ5018_COMMON
		if (ret >= 0 && !preserve_protected &&
		    !rt3_env_protected_equal(&protected))
			ret = -EPERM;
#endif
	}
	if (ret == 1) {
		ret = 0; /* Unchanged request: no flash write is necessary. */
		goto done;
	}
	if (!ret) {
		/*
		 * If ethaddr is already a real factory address, clean any legacy
		 * placeholder (00:11:22:33:44:55/56) in secondary MAC variables
		 * before persistence while preserving real factory addresses.
		 */
		const char *base_val = getenv("ethaddr");
		unsigned char base_mac[6], derived_mac[6];

		if (base_val && h3c_mac_str_parse(base_val, base_mac) == 0 &&
		    h3c_mac_is_factory(base_mac)) {
			unsigned int i;

			for (i = 1; i < FAILSAFE_ENV_MAC_COUNT; i++) {
				const char *v = getenv(failsafe_env_mac_names[i]);

				if (!v || !h3c_mac_str_is_placeholder(v))
					continue;
				if (i == 1) {
					char derived_str[18];

					if (h3c_mac_derive_secondary(base_mac, derived_mac) != 0) {
						ret = -EIO;
						break;
					}
					h3c_mac_format_lower(derived_mac, derived_str);
					if (setenv("eth1addr", derived_str)) {
						ret = -EIO;
						break;
					}
				} else if (setenv(failsafe_env_mac_names[i], NULL)) {
					ret = -EIO;
					break;
				}
			}
		}
	}
	if (!ret && failsafe_env_has_rescue_temp_mac())
		ret = -EACCES;
	if (!ret) {
		ret = slot_probe_env_broken() ? 1 : saveenv();
		if (!ret)
			goto done;
		ret = -EIO;
	}
	/* Release snapshot metadata before RAM rollback to relieve heap pressure. */
	failsafe_env_identity_free(&identity);
	identity_freed = 1;
#ifdef CONFIG_H3C_IPQ5018_COMMON
	rt3_env_protected_free(&protected);
	protected_freed = 1;
#endif
	rollback_ret = rt3_env_rollback_ram(snapshot);
	if (rollback_ret)
		ret = rollback_ret;
done:
	if (!identity_freed)
		failsafe_env_identity_free(&identity);
#ifdef CONFIG_H3C_IPQ5018_COMMON
	if (!protected_freed)
		rt3_env_protected_free(&protected);
#endif
	free(snapshot);
	return ret;
}

static int rt3_env_mutate_set(void *arg)
{
	struct rt3_env_pair *pair = arg;
	const char *current = getenv(pair->name);
	int is_ethaddr = !strcmp(pair->name, "ethaddr");
	int replace_eth1 = is_ethaddr &&
			   h3c_mac_str_is_nonpersistent(getenv("eth1addr"));
	int clean_extra = 0;
	unsigned int i;

	if (is_ethaddr) {
		for (i = 2; i < FAILSAFE_ENV_MAC_COUNT; i++) {
			if (h3c_mac_str_is_nonpersistent(getenv(failsafe_env_mac_names[i]))) {
				clean_extra = 1;
				break;
			}
		}
	}
	if (current && !strcmp(current, pair->value) && !replace_eth1 && !clean_extra)
		return 1;
	if (setenv(pair->name, pair->value))
		return -EIO;
	if (replace_eth1) {
		unsigned char base_mac[6], derived_mac[6];
		char derived_str[18];

		/*
		 * Never delete eth1addr on ethaddr recovery: U-Boot's on_ethaddr
		 * callback zeroes dev->enetaddr on env_op_delete. Overwrite it
		 * with a derived safe factory MAC instead.
		 */
		if (h3c_mac_str_parse(pair->value, base_mac) != 0 ||
		    h3c_mac_derive_secondary(base_mac, derived_mac) != 0)
			return -EINVAL;
		h3c_mac_format_lower(derived_mac, derived_str);
		if (setenv("eth1addr", derived_str))
			return -EIO;
	}
	if (clean_extra) {
		for (i = 2; i < FAILSAFE_ENV_MAC_COUNT; i++) {
			const char *v = getenv(failsafe_env_mac_names[i]);

			if (v && h3c_mac_str_is_nonpersistent(v) &&
			    setenv(failsafe_env_mac_names[i], NULL))
				return -EIO;
		}
	}
	return 0;
}

static int rt3_env_mutate_unset(void *arg)
{
	const char *name = arg;

	if (!getenv(name))
		return 1;
	return setenv(name, NULL) ? -EIO : 0;
}

static int rt3_env_mutate_reset_single(void *arg)
{
	const char *name = arg;
	const char *current = getenv(name);
	const char *default_value = getenv_default(name);

	if (!default_value)
		return -ENOENT;
	if (current && !strcmp(current, default_value))
		return 1;
	return setenv(name, default_value) ? -EIO : 0;
}

static int rt3_env_mutate_reset_all(void *arg)
{
	(void)arg;
	set_default_env(NULL);
	return failsafe_env_ram_ready() ? 0 : -ENOMEM;
}

static int rt3_env_mutate_import(void *arg)
{
	const env_t *staged = (const env_t *)arg;
	size_t pos = 0;

	if (env_import((const char *)staged, 1) != 1 ||
	    !failsafe_env_ram_ready())
		return -EBADMSG;
	/* Verify every imported key exists in RAM (catches partial himport_r OOM). */
	while (pos < (size_t)ENV_SIZE && staged->data[pos] != '\0') {
		size_t end = pos;
		size_t eq;

		while (end < (size_t)ENV_SIZE && staged->data[end] != '\0')
			end++;
		if (end == (size_t)ENV_SIZE)
			break;
		eq = pos;
		while (eq < end && staged->data[eq] != '=')
			eq++;
		if (eq > pos && eq + 1 < end && eq - pos <= ENV_NAME_MAX_LEN &&
		    staged->data[pos] != '#' && staged->data[pos] != ' ' &&
		    staged->data[pos] != '\t') {
			char key[ENV_NAME_MAX_LEN + 1];

			memcpy(key, staged->data + pos, eq - pos);
			key[eq - pos] = '\0';
			if (!getenv(key))
				return -ENOMEM;
		}
		pos = end + 1;
	}
	return 2;
}

#ifdef CONFIG_H3C_IPQ5018_COMMON
static int rt3_env_form_schema(struct httpd_request *request,
			       const char * const *allowed, size_t allowed_count)
{
	unsigned char seen[MAX_HTTP_FORM_VALUE_ITEMS] = {0};
	u32 i, j;

	if (!request || request->form.count > MAX_HTTP_FORM_VALUE_ITEMS ||
	    request->form.count != allowed_count)
		return -EINVAL;
	for (i = 0; i < request->form.count; i++) {
		const char *field = request->form.values[i].name;
		if (!field)
			return -EINVAL;
		for (j = 0; j < allowed_count; j++) {
			if (!strcmp(field, allowed[j]))
				break;
		}
		if (j == allowed_count || seen[j])
			return -EINVAL;
		seen[j] = 1;
	}
	return 0;
}

int failsafe_env_set_persistent(const char *name, const char *value)
{
	struct rt3_env_pair pair;

	if (!rt3_env_name_valid(name) || rt3_env_name_protected(name) ||
	    !rt3_env_value_valid(value) ||
	    !failsafe_env_set_value_allowed(name, value))
		return -EINVAL;
	pair.name = name;
	pair.value = value;
	return rt3_env_transaction(rt3_env_mutate_set, &pair, 0);
}
#elif defined(CONFIG_FAILSAFE_MAC_ENV_ONLY)
int failsafe_env_set_persistent(const char *name, const char *value)
{
	struct rt3_env_pair pair;

	if (!name || strcmp(name, "ethaddr") ||
	    !failsafe_env_set_value_allowed(name, value))
		return -EINVAL;
	pair.name = name;
	pair.value = value;
	return rt3_env_transaction(rt3_env_mutate_set, &pair, 0);
}
#endif /* persistent mutation helpers */

#ifdef CONFIG_H3C_IPQ5018_COMMON
static void env_info_handler(enum httpd_uri_handler_status status,
		struct httpd_request *request,
		struct httpd_response *response)
{
	static const char info[] = "{\"source\":\"current RAM environment\",\"read_only\":false,\"persistent_write_supported\":true,\"persistent_target\":\"0:APPSBLENV\",\"persistent_verify\":\"full 512 KiB readback after explicit save\"}";
	static const char no_backend[] = "{\"source\":\"current RAM environment\",\"read_only\":true,\"persistent_write_supported\":false}";
	static const char unavailable[] = "{\"error\":\"environment unavailable\"}";

	if (status != HTTP_CB_NEW)
		return;
	response->status = HTTP_RESP_STD;
	response->info.code = !request || request->method != HTTP_GET ? 405 :
		(failsafe_env_ram_ready() ? 200 : 503);
	response->info.connection_close = 1;
	response->info.content_type = "application/json";
#ifdef CONFIG_IPQ5018_ENV
	if (response->info.code == 200 && !saveenv) {
		response->data = no_backend;
		response->size = strlen(no_backend);
		return;
	}
#else
	(void)no_backend;
#endif
	response->data = response->info.code == 200 ? info :
		(response->info.code == 405 ? "GET required" : unavailable);
	response->size = strlen(response->data);
}
#endif

static void env_list_handler(enum httpd_uri_handler_status status,
		struct httpd_request *request,
		struct httpd_response *response)
{
	char *out;
	size_t out_len = 0;

	if (status == HTTP_CB_CLOSED) {
		failsafe_env_free_session(status, response);
		return;
	}

	if (status != HTTP_CB_NEW)
		return;

	if (!request || request->method != HTTP_GET) {
		failsafe_http_reply_text(response, 405, "method");
		return;
	}

#ifdef CONFIG_H3C_IPQ5018_COMMON
	if (!failsafe_env_ram_ready()) {
		failsafe_http_reply_text(response, 503, "environment unavailable");
		return;
	}
	out = failsafe_env_export_ram_text(&out_len);
#else
	out = failsafe_env_export_text(&out_len);
#endif
	if (!out) {
		failsafe_http_reply_text(response, 500, "export failed");
		return;
	}

	response->status = HTTP_RESP_STD;
	response->data = out;
	response->size = out_len;
	response->info.code = 200;
	response->info.connection_close = 1;
	response->info.content_type = "text/plain";
	response->session_data = out;
}

static void env_set_handler(enum httpd_uri_handler_status status,
		struct httpd_request *request,
		struct httpd_response *response)
{
	int ret;
	char *name = NULL, *value = NULL;
#ifndef CONFIG_H3C_IPQ5018_COMMON
	struct rt3_env_pair pair;
#endif

	if (status != HTTP_CB_NEW)
		return;
	if (!request || request->method != HTTP_POST) {
		failsafe_http_reply_text(response, 405, "method");
		return;
	}
#ifdef CONFIG_ENV_RANGE
	if (CONFIG_ENV_RANGE <= (loff_t)offsetof(env_t, data) ||
	    (size_t)CONFIG_ENV_RANGE > sizeof(env_t)) {
		failsafe_http_reply_text(response, 500, "invalid env size");
		return;
	}
#endif
#ifdef CONFIG_H3C_IPQ5018_COMMON
	{
		static const char * const fields[] = { "name", "value" };
		if (rt3_env_form_schema(request, fields, ARRAY_SIZE(fields)) ||
		    failsafe_env_get_form_value(request, "name", &name,
						ENV_NAME_MAX_LEN, false)) {
			failsafe_http_reply_text(response, 400, "bad name or fields");
			return;
		}
		if (failsafe_env_get_form_value(request, "value", &value,
					ENV_SIZE - 1, true)) {
			free(name);
			failsafe_http_reply_text(response, 400, "bad value");
			return;
		}
		if (!rt3_env_name_valid(name) || rt3_env_name_protected(name) ||
		    !rt3_env_value_valid(value) ||
		    !failsafe_env_set_value_allowed(name, value)) {
			free(value);
			free(name);
			failsafe_http_reply_text(response, 403, "protected or invalid variable");
			return;
		}
		ret = failsafe_env_set_persistent(name, value);
		free(value);
		free(name);
	}
#else
	ret = failsafe_env_get_form_value(request, "name", &name,
		ENV_NAME_MAX_LEN, false);
	if (ret) {
		failsafe_http_reply_text(response, 400, "bad name");
		return;
	}
	ret = failsafe_env_get_form_value(request, "value", &value,
		ENV_SIZE - 1, true);
	if (ret) {
		free(name);
		failsafe_http_reply_text(response, 400, "bad value");
		return;
	}
	if (!failsafe_env_set_value_allowed(name, value)) {
		free(value);
		free(name);
		failsafe_http_reply_text(response, 403, "protected or invalid variable");
		return;
	}
	pair.name = name;
	pair.value = value;
	ret = rt3_env_transaction(rt3_env_mutate_set, &pair, 0);
	free(value);
	free(name);
#endif
	if (!ret)
		failsafe_http_reply_text(response, 200, "ok");
	else if (ret == -EACCES)
		failsafe_http_reply_text(response, 403,
			"temporary rescue MAC cannot be persisted; set or restore factory ethaddr first");
	else if (ret == -EFAULT)
		failsafe_http_reply_text(response, 500, "save or verification failed; RAM rollback failed");
	else if (ret == -ENOMEM)
		failsafe_http_reply_text(response, 500, "no memory");
	else
		failsafe_http_reply_text(response, 500, "save or verification failed; RAM restored");
}

static void env_unset_handler(enum httpd_uri_handler_status status,
		struct httpd_request *request,
		struct httpd_response *response)
{
	int ret;
	char *name = NULL;

	if (status != HTTP_CB_NEW)
		return;
	if (!request || request->method != HTTP_POST) {
		failsafe_http_reply_text(response, 405, "method");
		return;
	}
#ifdef CONFIG_H3C_IPQ5018_COMMON
	{
		static const char * const fields[] = { "name" };
		if (rt3_env_form_schema(request, fields, ARRAY_SIZE(fields)) ||
		    failsafe_env_get_form_value(request, "name", &name,
						ENV_NAME_MAX_LEN, false)) {
			failsafe_http_reply_text(response, 400, "bad name or fields");
			return;
		}
		if (!rt3_env_name_valid(name) || rt3_env_name_protected(name) ||
		    failsafe_env_name_mac_or_identity(name)) {
			free(name);
			failsafe_http_reply_text(response, 403, "protected or invalid variable");
			return;
		}
	}
#else
	ret = failsafe_env_get_form_value(request, "name", &name,
		ENV_NAME_MAX_LEN, false);
	if (ret) {
		failsafe_http_reply_text(response, 400, "bad name");
		return;
	}
	if (failsafe_env_name_mac_or_identity(name)) {
		free(name);
		failsafe_http_reply_text(response, 403, "protected or invalid variable");
		return;
	}
#endif
	ret = rt3_env_transaction(rt3_env_mutate_unset, name, 0);
	free(name);
	if (!ret)
		failsafe_http_reply_text(response, 200, "ok");
	else if (ret == -EACCES)
		failsafe_http_reply_text(response, 403,
			"temporary rescue MAC cannot be persisted; set or restore factory ethaddr first");
	else if (ret == -EFAULT)
		failsafe_http_reply_text(response, 500, "save or verification failed; RAM rollback failed");
	else if (ret == -ENOMEM)
		failsafe_http_reply_text(response, 500, "no memory");
	else
		failsafe_http_reply_text(response, 500, "save or verification failed; RAM restored");
}

static void env_reset_all_handler(enum httpd_uri_handler_status status,
		struct httpd_request *request,
		struct httpd_response *response)
{
	int ret;

	if (status != HTTP_CB_NEW)
		return;
	if (!request || request->method != HTTP_POST) {
		failsafe_http_reply_text(response, 405, "method");
		return;
	}
#ifdef CONFIG_H3C_IPQ5018_COMMON
	if (rt3_env_form_schema(request, NULL, 0)) {
		failsafe_http_reply_text(response, 400, "unexpected fields");
		return;
	}
#endif
	ret = rt3_env_transaction(rt3_env_mutate_reset_all, NULL, 1);
	if (!ret)
		failsafe_http_reply_text(response, 200, "ok");
	else if (ret == -EACCES)
		failsafe_http_reply_text(response, 403,
			"temporary rescue MAC cannot be persisted; set or restore factory ethaddr first");
	else if (ret == -EFAULT)
		failsafe_http_reply_text(response, 500, "save or verification failed; RAM rollback failed");
	else if (ret == -ENOMEM)
		failsafe_http_reply_text(response, 500, "no memory");
	else
		failsafe_http_reply_text(response, 500, "save or verification failed; RAM restored");
}

static void env_reset_single_handler(enum httpd_uri_handler_status status,
		struct httpd_request *request,
		struct httpd_response *response)
{
	int ret;
	char *name = NULL;

	if (status != HTTP_CB_NEW)
		return;
	if (!request || request->method != HTTP_POST) {
		failsafe_http_reply_text(response, 405, "method");
		return;
	}
#ifdef CONFIG_H3C_IPQ5018_COMMON
	{
		static const char * const fields[] = { "name" };
		if (rt3_env_form_schema(request, fields, ARRAY_SIZE(fields)) ||
		    failsafe_env_get_form_value(request, "name", &name,
						ENV_NAME_MAX_LEN, false)) {
			failsafe_http_reply_text(response, 400, "bad name or fields");
			return;
		}
		if (!rt3_env_name_valid(name) || rt3_env_name_protected(name) ||
		    failsafe_env_name_mac_or_identity(name)) {
			free(name);
			failsafe_http_reply_text(response, 403, "protected or invalid variable");
			return;
		}
	}
#else
	ret = failsafe_env_get_form_value(request, "name", &name,
		ENV_NAME_MAX_LEN, false);
	if (ret) {
		failsafe_http_reply_text(response, 400, "bad name");
		return;
	}
	if (failsafe_env_name_mac_or_identity(name)) {
		free(name);
		failsafe_http_reply_text(response, 403, "protected or invalid variable");
		return;
	}
#endif
	ret = rt3_env_transaction(rt3_env_mutate_reset_single, name, 0);
	free(name);
	if (ret == -ENOENT) {
		failsafe_http_reply_text(response, 406, "no default value");
		return;
	}
	if (!ret)
		failsafe_http_reply_text(response, 200, "ok");
	else if (ret == -EACCES)
		failsafe_http_reply_text(response, 403,
			"temporary rescue MAC cannot be persisted; set or restore factory ethaddr first");
	else if (ret == -EFAULT)
		failsafe_http_reply_text(response, 500, "save or verification failed; RAM rollback failed");
	else if (ret == -ENOMEM)
		failsafe_http_reply_text(response, 500, "no memory");
	else
		failsafe_http_reply_text(response, 500, "save or verification failed; RAM restored");
}

static void env_restore_handler(enum httpd_uri_handler_status status,
		struct httpd_request *request,
		struct httpd_response *response)
{
#ifdef CONFIG_H3C_IPQ5018_COMMON
	static const char * const fields[] = { "envfile" };
#endif
	struct httpd_form_value *envfile;
	env_t *staged;
	size_t env_blob_size;
	uint32_t crc;
	int ret;

	if (status != HTTP_CB_NEW)
		return;
	if (!request || request->method != HTTP_POST) {
		failsafe_http_reply_text(response, 405, "method");
		return;
	}
#ifdef CONFIG_ENV_RANGE
	if (CONFIG_ENV_RANGE <= (loff_t)offsetof(env_t, data) ||
	    (size_t)CONFIG_ENV_RANGE > sizeof(*staged)) {
		failsafe_http_reply_text(response, 500, "invalid env size");
		return;
	}
	env_blob_size = (size_t)CONFIG_ENV_RANGE;
#else
	env_blob_size = CONFIG_ENV_SIZE;
	if (env_blob_size <= offsetof(env_t, data) || env_blob_size > sizeof(*staged)) {
		failsafe_http_reply_text(response, 500, "invalid env size");
		return;
	}
#endif
#ifdef CONFIG_H3C_IPQ5018_COMMON
	if (env_blob_size != CONFIG_ENV_SIZE) {
		failsafe_http_reply_text(response, 500, "invalid env size");
		return;
	}
	if (rt3_env_form_schema(request, fields, ARRAY_SIZE(fields))) {
		failsafe_http_reply_text(response, 400, "bad file fields");
		return;
	}
	envfile = &request->form.values[0];
	if (!envfile->data ||
	    (envfile->size != CONFIG_ENV_SIZE &&
	     envfile->size != 2 * CONFIG_ENV_SIZE)) {
		failsafe_http_reply_text(response, 400, "file must be exact 256 KiB ENV or 512 KiB APPSBLENV");
		return;
	}
#else
	envfile = httpd_request_find_value(request, "envfile");
	if (!envfile || !envfile->data || envfile->size < env_blob_size) {
		failsafe_http_reply_text(response, 400, "bad file");
		return;
	}
#endif
	staged = (env_t *)memalign(ARCH_DMA_MINALIGN, sizeof(*staged));
	if (!staged) {
		failsafe_http_reply_text(response, 500, "no memory");
		return;
	}
	memset(staged, 0, sizeof(*staged));
	memcpy(staged, envfile->data, env_blob_size);
	memcpy(&crc, &staged->crc, sizeof(crc));
	if (crc32(0, staged->data, ENV_SIZE) != crc) {
		free(staged);
		failsafe_http_reply_text(response, 400, "bad crc");
		return;
	}
	if (h3c_env_blob_has_rescue_temp_mac(staged->data, ENV_SIZE)) {
		free(staged);
		failsafe_http_reply_text(response, 400,
			"restore contains temporary rescue MAC; refusing to persist");
		return;
	}
#ifdef CONFIG_H3C_IPQ5018_COMMON
	if (envfile->size == 2 * CONFIG_ENV_SIZE) {
		ret = rt3_nand_env_tail_matches(envfile->data + CONFIG_ENV_SIZE,
					       CONFIG_ENV_SIZE);
		if (ret) {
			free(staged);
			failsafe_http_reply_text(response, ret == -EINVAL ? 400 : 503,
				ret == -EINVAL ? "APPSBLENV protected tail mismatch" :
				"APPSBLENV geometry/read unavailable");
			return;
		}
	}
#endif
	ret = rt3_env_transaction(rt3_env_mutate_import, staged, 0);
	free(staged);
	if (!ret)
		failsafe_http_reply_text(response, 200, "ok");
	else if (ret == -EPERM)
		failsafe_http_reply_text(response, 400,
			"restore changes protected boot, partition, MAC, or device identity variables");
	else if (ret == -EACCES)
		failsafe_http_reply_text(response, 400,
			"restore contains temporary rescue MAC; refusing to persist");
	else if (ret == -EFAULT)
		failsafe_http_reply_text(response, 500, "restore or verification failed; RAM rollback failed");
	else if (ret == -ENOMEM)
		failsafe_http_reply_text(response, 500, "no memory");
	else
		failsafe_http_reply_text(response, 500, "restore or verification failed; RAM restored");
}

void env_register_uri_handlers(struct httpd_instance *inst)
{
	httpd_register_uri_handler(inst, "/env/list", &env_list_handler, NULL);
#ifdef CONFIG_H3C_IPQ5018_COMMON
	httpd_register_uri_handler(inst, "/env/info", &env_info_handler, NULL);
#endif
	httpd_register_uri_handler(inst, "/env/set", &env_set_handler, NULL);
	httpd_register_uri_handler(inst, "/env/unset", &env_unset_handler, NULL);
	httpd_register_uri_handler(inst, "/env/reset/all", &env_reset_all_handler, NULL);
	httpd_register_uri_handler(inst, "/env/reset/single", &env_reset_single_handler, NULL);
	httpd_register_uri_handler(inst, "/env/restore", &env_restore_handler, NULL);
}
