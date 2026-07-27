#ifndef MM_ATCF_CONFIG_H
#define MM_ATCF_CONFIG_H
#include <switch.h>

typedef struct mm_atcf_settings {
	char local_stn_sr[128];     /* e.g. "sip:+99ATCFSR@atcf.test" */
	char network_gateway[64];   /* sofia gateway name toward the fixed network leg */
	int  enabled;                /* 0 = pass-through only, no anchoring */
} mm_atcf_settings_t;

void mm_atcf_config_init(switch_memory_pool_t *pool);
switch_status_t mm_atcf_config_load(char *err, size_t err_len);
void mm_atcf_config_get(mm_atcf_settings_t *out);
const char *mm_atcf_config_source(void);

#endif
