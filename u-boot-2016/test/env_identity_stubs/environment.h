#ifndef _HOSTTEST_ENVIRONMENT_H
#define _HOSTTEST_ENVIRONMENT_H
#include <common.h>

typedef struct environment_s {
	uint32_t crc;
	unsigned char data[CONFIG_ENV_SIZE_MAX - ENV_HEADER_SIZE];
} env_t;

int env_export(env_t *env_out);
int env_import(const char *buf, int check);
#endif
