#ifndef MM_ATCF_POLICY_H
#define MM_ATCF_POLICY_H
#include <switch.h>

/* 1 = anchor this subscriber (default, opt-out policy), 0 = deny (denylisted).
 * Fail-open: feature not configured, redis miss, or redis down all return 1 -- a
 * policy-store outage degrades to today's always-anchor behavior, never to a stuck
 * unreachable subscriber. */
int mm_atcf_policy_eligible(const char *impu);
switch_status_t mm_atcf_policy_deny(const char *impu);
switch_status_t mm_atcf_policy_allow(const char *impu);
void mm_atcf_policy_list(switch_stream_handle_t *stream);

#endif
