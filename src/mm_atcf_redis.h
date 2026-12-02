#ifndef MM_ATCF_REDIS_H
#define MM_ATCF_REDIS_H
#include <switch.h>

/* host empty -> feature not configured; every call below is then a fast, no-op miss/failure
 * with zero sockets touched. Single-endpoint only (no cluster/DR -- that's mod_mmtel SP12
 * scope, ha_note()/CLUSTER-SLOTS machinery not needed for a boolean deny-list). */
void mm_atcf_redis_init(switch_memory_pool_t *pool, const char *host, int port);
void mm_atcf_redis_reconfigure(const char *host, int port);   /* after "atcf reload" */
void mm_atcf_redis_shutdown(void);
int  mm_atcf_redis_configured(void);

switch_status_t mm_atcf_redis_get(const char *key, char **out_val);
switch_status_t mm_atcf_redis_set(const char *key, const char *val);
switch_status_t mm_atcf_redis_del(const char *key);
/* Enumerate keys matching pattern into keys[] (bounded by max). Returns count, or -1 on error. */
int mm_atcf_redis_scan(const char *pattern, char keys[][256], int max);

#endif
