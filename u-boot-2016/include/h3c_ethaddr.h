/* SPDX-License-Identifier: GPL-2.0+ */
#ifndef __H3C_ETHADDR_H__
#define __H3C_ETHADDR_H__

#ifdef __UBOOT__
#include <linux/types.h>
#include <linux/string.h>
#else
#include <stddef.h>
#include <string.h>
#endif

#define H3C_RESCUE_TEMP_ETHADDR_STR	"02:4e:58:30:00:01"
#define H3C_RESCUE_TEMP_ETH1ADDR_STR	"02:4e:58:30:00:02"

static inline int h3c_mac_hex_nibble(unsigned char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static inline void h3c_mac_get_rescue_temp(unsigned int index,
					   unsigned char out[6])
{
	static const unsigned char temp0[6] = { 0x02, 0x4e, 0x58, 0x30, 0x00, 0x01 };
	static const unsigned char temp1[6] = { 0x02, 0x4e, 0x58, 0x30, 0x00, 0x02 };

	memcpy(out, index ? temp1 : temp0, 6);
}

static inline int h3c_mac_is_placeholder(const unsigned char mac[6])
{
	static const unsigned char generic0[6] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55 };
	static const unsigned char generic1[6] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x56 };

	if (!mac)
		return 0;
	return !memcmp(mac, generic0, 6) || !memcmp(mac, generic1, 6);
}

static inline int h3c_mac_is_rescue_temp(const unsigned char mac[6])
{
	static const unsigned char temp0[6] = { 0x02, 0x4e, 0x58, 0x30, 0x00, 0x01 };
	static const unsigned char temp1[6] = { 0x02, 0x4e, 0x58, 0x30, 0x00, 0x02 };

	if (!mac)
		return 0;
	return !memcmp(mac, temp0, 6) || !memcmp(mac, temp1, 6);
}

static inline int h3c_mac_is_valid_unicast(const unsigned char mac[6])
{
	unsigned int i;
	unsigned char any = 0;

	if (!mac || (mac[0] & 0x01))
		return 0;
	for (i = 0; i < 6; i++)
		any |= mac[i];
	return any != 0;
}

static inline int h3c_mac_is_nonpersistent(const unsigned char mac[6])
{
	return h3c_mac_is_rescue_temp(mac) || h3c_mac_is_placeholder(mac);
}

static inline int h3c_mac_is_factory(const unsigned char mac[6])
{
	return h3c_mac_is_valid_unicast(mac) &&
	       !h3c_mac_is_nonpersistent(mac);
}

static inline void h3c_mac_next(const unsigned char base[6],
				unsigned char out[6])
{
	int j;

	memcpy(out, base, 6);
	for (j = 5; j >= 0; j--) {
		if (++out[j])
			break;
	}
}

/*
 * Derive a persistent unicast factory secondary MAC from a valid factory base.
 * Prefers base + 1, stepping past placeholder/rescue addresses and clearing the
 * multicast bit on octet-0 carry (e.g. 00:ff:ff:ff:ff:ff -> 02:00:00:00:00:00).
 */
static inline int h3c_mac_derive_secondary(const unsigned char base[6],
					   unsigned char out[6])
{
	unsigned int attempt;

	if (!base || !out || !h3c_mac_is_factory(base))
		return -1;
	memcpy(out, base, 6);
	for (attempt = 0; attempt < 8; attempt++) {
		h3c_mac_next(out, out);
		if (out[0] & 0x01)
			out[0] = (unsigned char)((out[0] & ~0x01U) | 0x02U);
		if (h3c_mac_is_factory(out) && memcmp(out, base, 6) != 0)
			return 0;
	}
	return -1;
}

static inline void h3c_mac_format_lower(const unsigned char mac[6],
					char out[18])
{
	static const char hex[] = "0123456789abcdef";
	unsigned int i;

	for (i = 0; i < 6; i++) {
		out[i * 3] = hex[(mac[i] >> 4) & 0x0f];
		out[i * 3 + 1] = hex[mac[i] & 0x0f];
		if (i < 5)
			out[i * 3 + 2] = ':';
	}
	out[17] = '\0';
}

/* Parse colon/dash-separated MAC with 1-2 hex digits per octet (matches U-Boot). */
static inline int h3c_mac_str_parse(const char *s, unsigned char out[6])
{
	unsigned int i;
	const unsigned char *p = (const unsigned char *)s;

	if (!s || !out)
		return -1;
	for (i = 0; i < 6; i++) {
		int hi, lo;

		hi = h3c_mac_hex_nibble(*p);
		if (hi < 0)
			return -1;
		p++;
		lo = h3c_mac_hex_nibble(*p);
		if (lo >= 0) {
			out[i] = (unsigned char)((hi << 4) | lo);
			p++;
		} else {
			out[i] = (unsigned char)hi;
		}
		if (i < 5) {
			if (*p != ':' && *p != '-')
				return -1;
			p++;
		}
	}
	return *p == '\0' ? 0 : -1;
}

/* Strict 17-character HH:HH:HH:HH:HH:HH parser for user-submitted writes. */
static inline int h3c_mac_str_parse_strict(const char *s, unsigned char out[6])
{
	unsigned int i;

	if (!s || !out)
		return -1;
	for (i = 0; i < 6; i++) {
		int hi = h3c_mac_hex_nibble((unsigned char)s[i * 3]);
		int lo = h3c_mac_hex_nibble((unsigned char)s[i * 3 + 1]);

		if (hi < 0 || lo < 0)
			return -1;
		if (i < 5 && s[i * 3 + 2] != ':')
			return -1;
		out[i] = (unsigned char)((hi << 4) | lo);
	}
	return s[17] == '\0' ? 0 : -1;
}

static inline int h3c_mac_str_is_rescue_temp(const char *s)
{
	unsigned char mac[6];

	return h3c_mac_str_parse(s, mac) == 0 && h3c_mac_is_rescue_temp(mac);
}

static inline int h3c_mac_str_is_placeholder(const char *s)
{
	unsigned char mac[6];

	return h3c_mac_str_parse(s, mac) == 0 && h3c_mac_is_placeholder(mac);
}

static inline int h3c_mac_str_is_nonpersistent(const char *s)
{
	unsigned char mac[6];

	return h3c_mac_str_parse(s, mac) == 0 && h3c_mac_is_nonpersistent(mac);
}

static inline int h3c_mac_str_is_factory(const char *s)
{
	unsigned char mac[6];

	return h3c_mac_str_parse(s, mac) == 0 && h3c_mac_is_factory(mac);
}

static inline int h3c_mac_str_is_valid_factory_write(const char *s)
{
	unsigned char mac[6];

	return h3c_mac_str_parse_strict(s, mac) == 0 && h3c_mac_is_factory(mac);
}

static inline int h3c_env_is_ethaddr_key(const char *key, size_t key_len)
{
	size_t i;

	if (!key || key_len < 7)
		return 0;
	if (memcmp(key, "eth", 3) || memcmp(key + key_len - 4, "addr", 4))
		return 0;
	for (i = 3; i < key_len - 4; i++) {
		if (key[i] < '0' || key[i] > '9')
			return 0;
	}
	return 1;
}

static inline int h3c_env_is_ethaddr_name(const char *name)
{
	if (!name)
		return 0;
	return h3c_env_is_ethaddr_key(name, strlen(name));
}

static inline int h3c_env_blob_has_rescue_temp_mac(const unsigned char *data,
						   size_t data_size)
{
	size_t pos = 0;

	if (!data || !data_size)
		return 0;
	while (pos < data_size && data[pos] != '\0') {
		size_t end = pos;
		size_t eq;

		while (end < data_size && data[end] != '\0')
			end++;
		if (end == data_size)
			break;
		eq = pos;
		while (eq < end && data[eq] != '=')
			eq++;
		if (eq > pos && eq < end) {
			if (h3c_env_is_ethaddr_key((const char *)(data + pos),
						   eq - pos) &&
			    h3c_mac_str_is_rescue_temp((const char *)(data + eq + 1)))
				return 1;
		}
		pos = end + 1;
	}
	return 0;
}

static inline int h3c_env_blob_has_nonpersistent_mac(const unsigned char *data,
						     size_t data_size)
{
	size_t pos = 0;

	if (!data || !data_size)
		return 0;
	while (pos < data_size && data[pos] != '\0') {
		size_t end = pos;
		size_t eq;

		while (end < data_size && data[end] != '\0')
			end++;
		if (end == data_size)
			break;
		eq = pos;
		while (eq < end && data[eq] != '=')
			eq++;
		if (eq > pos && eq < end) {
			if (h3c_env_is_ethaddr_key((const char *)(data + pos),
						   eq - pos) &&
			    h3c_mac_str_is_nonpersistent((const char *)(data + eq + 1)))
				return 1;
		}
		pos = end + 1;
	}
	return 0;
}

#endif /* __H3C_ETHADDR_H__ */
