/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * mod_atcf - IMS ATCF (Access Transfer Control Function) module for FreeSWITCH
 *
 * Copyright (C) 2026 Protocol Hermit <protocolhermit@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "mm_atcf_policy.h"
#include "mm_atcf_redis.h"
#include <string.h>
#include <stdlib.h>

/* mod_atcf's own key namespace, distinct from mod_mmtel's "mmtel:*" prefix -- safe even if
 * both modules happen to point at the same Redis instance. */
static void policy_key(const char *impu, char *buf, size_t len)
{
	switch_snprintf(buf, len, "atcf:srvccdeny:%s", impu);
}

int mm_atcf_policy_eligible(const char *impu)
{
	char key[384], *val = NULL;
	switch_status_t st;
	if (zstr(impu) || !mm_atcf_redis_configured()) return 1;
	policy_key(impu, key, sizeof(key));
	st = mm_atcf_redis_get(key, &val);
	switch_safe_free(val);
	return st == SWITCH_STATUS_SUCCESS ? 0 : 1;   /* miss OR redis-down: fail-open */
}

switch_status_t mm_atcf_policy_deny(const char *impu)
{
	char key[384];
	if (zstr(impu)) return SWITCH_STATUS_FALSE;
	policy_key(impu, key, sizeof(key));
	return mm_atcf_redis_set(key, "1");   /* existence alone is the signal, no payload needed */
}

switch_status_t mm_atcf_policy_allow(const char *impu)
{
	char key[384];
	if (zstr(impu)) return SWITCH_STATUS_FALSE;
	policy_key(impu, key, sizeof(key));
	return mm_atcf_redis_del(key);
}

void mm_atcf_policy_list(switch_stream_handle_t *stream)
{
	enum { MAXK = 256 };
	char (*keys)[256] = malloc(MAXK * 256);
	int n, i;
	if (!keys) { stream->write_function(stream, "-ERR out of memory\n"); return; }
	size_t skip = strlen("atcf:srvccdeny:");
	n = mm_atcf_redis_scan("atcf:srvccdeny:*", keys, MAXK);
	if (n < 0) { free(keys); stream->write_function(stream, "-ERR redis unavailable\n"); return; }
	int shown = 0;
	for (i = 0; i < n; i++) {
		int j, dup = 0;
		const char *impu = keys[i] + (strlen(keys[i]) > skip ? skip : 0);
		for (j = 0; j < i && !dup; j++) dup = !strcmp(keys[i], keys[j]);   /* SCAN may repeat keys */
		if (dup) continue;
		stream->write_function(stream, "policy impu=%s denied\n", impu);
		shown++;
	}
	free(keys);
	stream->write_function(stream, "policy: %d denied%s\n", shown, n >= MAXK ? " (list truncated)" : "");
}
