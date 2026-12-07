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
#include "mm_atcf_redis.h"
#include <hiredis/hiredis.h>
#include <string.h>
#include <stdlib.h>

/* ponytail: fixed small pool -- mod_atcf issues one GET per inbound call, not a
 * high-throughput profile fetch like mod_mmtel's mm_redis.c. Raise if a real deployment's
 * concurrent-call volume ever saturates it. */
#define MM_ATCF_REDIS_POOL 4
#define MM_ATCF_REDIS_TIMEOUT_MS 100
#define MM_ATCF_REDIS_BACKOFF_S 5   /* after a failed connect, don't retry for this long */

static struct {
	char host[64];
	int port;
	int configured;
	redisContext *conns[MM_ATCF_REDIS_POOL];
	int in_use[MM_ATCF_REDIS_POOL];
	int stale[MM_ATCF_REDIS_POOL];   /* host/port changed while in use: free on release */
	switch_time_t down_until;        /* epoch seconds; connects suppressed until then */
	switch_mutex_t *mx;
} R;

/* host/port are snapshotted under R.mx by the caller: reconfigure rewrites them concurrently */
static redisContext *rconnect(const char *host, int port)
{
	struct timeval tv = { MM_ATCF_REDIS_TIMEOUT_MS / 1000, (MM_ATCF_REDIS_TIMEOUT_MS % 1000) * 1000 };
	redisContext *c = redisConnectWithTimeout(host, port, tv);
	if (!c || c->err) { if (c) redisFree(c); return NULL; }
	redisSetTimeout(c, tv);
	return c;
}

/* slot index or -1; on success *out holds a live connection */
static int acquire(redisContext **out)
{
	int i;
	char host[sizeof(R.host)];
	int port;
	switch_mutex_lock(R.mx);
	switch_copy_string(host, R.host, sizeof(host));
	port = R.port;
	for (i = 0; i < MM_ATCF_REDIS_POOL; i++) {
		int need_connect;
		if (R.in_use[i]) continue;
		need_connect = !R.conns[i];
		if (need_connect && switch_epoch_time_now(NULL) < R.down_until) continue;
		R.in_use[i] = 1;
		switch_mutex_unlock(R.mx);
		if (need_connect) {
			R.conns[i] = rconnect(host, port);
			if (!R.conns[i]) {
				switch_mutex_lock(R.mx);
				R.down_until = switch_epoch_time_now(NULL) + MM_ATCF_REDIS_BACKOFF_S;
				R.in_use[i] = 0;
				break;   /* mx held; the rest of the pool would fail the same way */
			}
		}
		*out = R.conns[i];
		return i;
	}
	switch_mutex_unlock(R.mx);
	return -1;
}

static void release(int slot, int broken)
{
	switch_mutex_lock(R.mx);
	if ((broken || R.stale[slot]) && R.conns[slot]) { redisFree(R.conns[slot]); R.conns[slot] = NULL; }
	R.stale[slot] = 0;
	R.in_use[slot] = 0;
	switch_mutex_unlock(R.mx);
}

static void ping_log(void)
{
	redisContext *c = NULL;
	int slot = acquire(&c);
	if (slot >= 0) {
		redisReply *rep = redisCommand(c, "PING");
		switch_log_printf(SWITCH_CHANNEL_LOG, rep ? SWITCH_LOG_NOTICE : SWITCH_LOG_WARNING,
		    "atcf: redis %s (%s:%d)\n", rep ? "connected" : "DOWN", R.host, R.port);
		if (rep) freeReplyObject(rep);
		release(slot, rep == NULL);
	} else {
		switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_WARNING,
		    "atcf: redis DOWN (%s:%d)\n", R.host, R.port);
	}
}

void mm_atcf_redis_init(switch_memory_pool_t *pool, const char *host, int port)
{
	memset(&R, 0, sizeof(R));
	switch_mutex_init(&R.mx, SWITCH_MUTEX_NESTED, pool);
	if (zstr(host)) return;
	switch_snprintf(R.host, sizeof(R.host), "%s", host);
	R.port = port > 0 ? port : 6379;
	R.configured = 1;
	ping_log();
}

/* Apply a (possibly changed) redis target after "atcf reload". Idle connections are
 * dropped now; in-flight ones are marked stale and dropped when released. */
void mm_atcf_redis_reconfigure(const char *host, int port)
{
	int i, same;
	switch_mutex_lock(R.mx);
	same = (zstr(host) ? !R.configured
	                   : (R.configured && !strcmp(host, R.host) && (port > 0 ? port : 6379) == R.port));
	if (same) { switch_mutex_unlock(R.mx); return; }
	for (i = 0; i < MM_ATCF_REDIS_POOL; i++) {
		if (R.in_use[i]) R.stale[i] = 1;
		else if (R.conns[i]) { redisFree(R.conns[i]); R.conns[i] = NULL; }
	}
	R.down_until = 0;
	if (zstr(host)) { R.configured = 0; R.host[0] = '\0'; switch_mutex_unlock(R.mx); return; }
	switch_snprintf(R.host, sizeof(R.host), "%s", host);
	R.port = port > 0 ? port : 6379;
	R.configured = 1;
	switch_mutex_unlock(R.mx);
	ping_log();
}

void mm_atcf_redis_shutdown(void)
{
	int i;
	switch_mutex_lock(R.mx);
	R.configured = 0;
	for (i = 0; i < MM_ATCF_REDIS_POOL; i++) {
		if (R.in_use[i]) R.stale[i] = 1;   /* freed by its user's release() */
		else if (R.conns[i]) { redisFree(R.conns[i]); R.conns[i] = NULL; }
	}
	switch_mutex_unlock(R.mx);
}

int mm_atcf_redis_configured(void)
{
	int c;
	switch_mutex_lock(R.mx);
	c = R.configured;
	switch_mutex_unlock(R.mx);
	return c;
}

/* One retry: a pooled connection may have gone stale (redis restart, idle timeout); the
 * failed attempt frees it, so the retry reconnects. A down server costs one backoff window,
 * not one connect timeout per call. */
static redisReply *mm_exec(const char *fmt, ...)
{
	int attempt;
	for (attempt = 0; attempt < 2; attempt++) {
		redisContext *c = NULL;
		int slot = acquire(&c);
		redisReply *rep;
		va_list ap;
		if (slot < 0) return NULL;
		va_start(ap, fmt);
		rep = redisvCommand(c, fmt, ap);
		va_end(ap);
		release(slot, rep == NULL);
		if (rep) return rep;
	}
	return NULL;
}

switch_status_t mm_atcf_redis_get(const char *key, char **out_val)
{
	redisReply *rep;
	switch_status_t st;
	*out_val = NULL;
	if (!mm_atcf_redis_configured()) return SWITCH_STATUS_FALSE;
	rep = mm_exec("GET %s", key);
	if (!rep) return SWITCH_STATUS_FALSE;
	if (rep->type == REDIS_REPLY_STRING) {
		if (!(*out_val = malloc(rep->len + 1))) { freeReplyObject(rep); return SWITCH_STATUS_FALSE; }
		memcpy(*out_val, rep->str, rep->len);
		(*out_val)[rep->len] = '\0';
		st = SWITCH_STATUS_SUCCESS;
	} else if (rep->type == REDIS_REPLY_NIL) {
		st = SWITCH_STATUS_NOTFOUND;
	} else {
		st = SWITCH_STATUS_FALSE;
	}
	freeReplyObject(rep);
	return st;
}

switch_status_t mm_atcf_redis_set(const char *key, const char *val)
{
	redisReply *rep;
	switch_status_t st;
	if (!mm_atcf_redis_configured()) return SWITCH_STATUS_FALSE;
	rep = mm_exec("SET %s %b", key, val, strlen(val));
	if (!rep) return SWITCH_STATUS_FALSE;
	st = (rep->type == REDIS_REPLY_ERROR) ? SWITCH_STATUS_FALSE : SWITCH_STATUS_SUCCESS;
	freeReplyObject(rep);
	return st;
}

switch_status_t mm_atcf_redis_del(const char *key)
{
	redisReply *rep;
	switch_status_t st;
	if (!mm_atcf_redis_configured()) return SWITCH_STATUS_FALSE;
	rep = mm_exec("DEL %s", key);
	if (!rep) return SWITCH_STATUS_FALSE;
	st = (rep->type == REDIS_REPLY_ERROR) ? SWITCH_STATUS_FALSE : SWITCH_STATUS_SUCCESS;
	freeReplyObject(rep);
	return st;
}

int mm_atcf_redis_scan(const char *pattern, char keys[][256], int max)
{
	redisContext *c = NULL;
	int slot, n = 0;
	long long cursor = 0;
	if (!mm_atcf_redis_configured()) return -1;
	slot = acquire(&c);
	if (slot < 0) return -1;
	do {
		redisReply *rep = redisCommand(c, "SCAN %lld MATCH %s COUNT 500", cursor, pattern);
		size_t i;
		if (!rep || rep->type != REDIS_REPLY_ARRAY || rep->elements != 2) {
			if (rep) freeReplyObject(rep);
			release(slot, 1);
			return -1;
		}
		cursor = (rep->element[0]->type == REDIS_REPLY_STRING && rep->element[0]->str)
			? strtoll(rep->element[0]->str, NULL, 10) : 0;
		for (i = 0; i < rep->element[1]->elements && n < max; i++) {
			redisReply *e = rep->element[1]->element[i];
			if (e->type != REDIS_REPLY_STRING || !e->str) continue;
			switch_copy_string(keys[n], e->str, 256);
			n++;
		}
		freeReplyObject(rep);
	} while (cursor != 0 && n < max);
	release(slot, 0);
	return n;
}
