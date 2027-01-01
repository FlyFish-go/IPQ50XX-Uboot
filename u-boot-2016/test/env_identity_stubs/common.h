#ifndef _HOSTTEST_COMMON_H
#define _HOSTTEST_COMMON_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;
typedef unsigned char uchar;
typedef unsigned int uint;
typedef unsigned long ulong;

#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define ARCH_DMA_MINALIGN 64
#define GD_FLG_ENV_READY 1U
#define DECLARE_GLOBAL_DATA_PTR extern struct host_gd *gd

struct host_gd {
	unsigned long flags;
};

#include <sys/types.h>

#define CONFIG_ENV_SIZE (256U << 10)
#define CONFIG_ENV_SIZE_MAX CONFIG_ENV_SIZE
#define ENV_HEADER_SIZE (sizeof(uint32_t))
#ifdef HOSTTEST_DYNAMIC_ENV_RANGE
extern loff_t board_env_range;
#define CONFIG_ENV_RANGE board_env_range
#define ENV_SIZE (CONFIG_ENV_RANGE - ENV_HEADER_SIZE)
#else
#define ENV_SIZE (CONFIG_ENV_SIZE - ENV_HEADER_SIZE)
#endif
#define CONFIG_IPQ_NO_MACS 2

uint32_t crc32(uint32_t seed, const unsigned char *p, size_t n);
void *memalign(size_t alignment, size_t bytes);

char *host_getenv(const char *name);
int host_setenv(const char *name, const char *value);
const char *host_getenv_default(const char *name);
void host_set_default_env(const char *s);

#define getenv host_getenv
#define setenv host_setenv
#define getenv_default host_getenv_default
#define set_default_env host_set_default_env

#ifdef CONFIG_IPQ5018_ENV
extern int (*saveenv)(void);
#else
int saveenv(void);
#endif

#endif
