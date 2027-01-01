#ifndef _HOSTTEST_SEARCH_H
#define _HOSTTEST_SEARCH_H
typedef struct entry {
	const char *key;
	char *data;
} ENTRY;

struct hsearch_data {
	void *table;
};

extern struct hsearch_data env_htab;
int hwalk_r(struct hsearch_data *htab, int (*callback)(ENTRY *));
#endif
