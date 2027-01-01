#ifndef _HOSTTEST_NET_H
#define _HOSTTEST_NET_H
#include <common.h>
int is_valid_ethaddr(const uchar *addr);
void eth_parse_enetaddr(const char *addr, uchar *enetaddr);
int eth_getenv_enetaddr(const char *name, uchar *enetaddr);
int eth_setenv_enetaddr(const char *name, const uchar *enetaddr);
int eth_getenv_enetaddr_by_index(const char *base_name, int index, uchar *enetaddr);
#endif
