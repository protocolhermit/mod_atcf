#include "mm_atcf_anchor.h"
#include <string.h>

typedef struct {
	char access_uuid[64];
	char network_uuid[64];
	int used;
	time_t created;
} mm_atcf_anchor_ent_t;

static struct {
	switch_hash_t *tbl;
	switch_mutex_t *mx;
	switch_memory_pool_t *pool;
} g;

static volatile uint32_t g_handovers = 0;

void mm_atcf_anchor_init(switch_memory_pool_t *pool)
{
	g.pool = pool;
	switch_core_hash_init(&g.tbl);
	switch_mutex_init(&g.mx, SWITCH_MUTEX_NESTED, pool);
}

void mm_atcf_anchor_shutdown(void)
{
	if (g.tbl) { switch_core_hash_destroy(&g.tbl); g.tbl = NULL; }
}

void mm_atcf_anchor_register(const char *impu, const char *access_uuid, const char *network_uuid)
{
	mm_atcf_anchor_ent_t *e;
	if (zstr(impu)) return;
	switch_mutex_lock(g.mx);
	if (!(e = switch_core_hash_find(g.tbl, impu))) {
		e = switch_core_alloc(g.pool, sizeof(*e));
		switch_core_hash_insert(g.tbl, impu, e);
	}
	switch_set_string(e->access_uuid, switch_str_nil(access_uuid));
	switch_set_string(e->network_uuid, switch_str_nil(network_uuid));
	e->used = 1;
	e->created = switch_epoch_time_now(NULL);
	switch_mutex_unlock(g.mx);
	switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_NOTICE,
	    "MM_ATCF_ANCHOR register impu=%s access=%s network=%s\n",
	    impu, switch_str_nil(access_uuid), switch_str_nil(network_uuid));
}

void mm_atcf_anchor_on_hangup(switch_event_t *event)
{
	const char *impu = switch_event_get_header(event, "variable_atcf_served_impu");
	const char *uuid = switch_event_get_header(event, "Unique-ID");
	mm_atcf_anchor_ent_t *e;
	int evicted = 0;
	if (!switch_true(switch_event_get_header(event, "variable_atcf_anchor")) || zstr(impu)) return;
	switch_mutex_lock(g.mx);
	if ((e = switch_core_hash_find(g.tbl, impu)) && e->used && !zstr(uuid) &&
	    (!strcmp(e->access_uuid, uuid) || !strcmp(e->network_uuid, uuid))) {
		switch_core_hash_delete(g.tbl, impu);
		evicted = 1;
	}
	switch_mutex_unlock(g.mx);
	if (evicted)
		switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_NOTICE, "MM_ATCF_ANCHOR evict impu=%s\n", impu);
}

void mm_atcf_anchor_status(switch_stream_handle_t *stream)
{
	switch_hash_index_t *hi;
	int n = 0;
	switch_mutex_lock(g.mx);
	for (hi = switch_core_hash_first(g.tbl); hi; hi = switch_core_hash_next(&hi)) {
		const void *k; void *v; mm_atcf_anchor_ent_t *e;
		switch_core_hash_this(hi, &k, NULL, &v);
		e = (mm_atcf_anchor_ent_t *)v;
		if (!e->used) continue;
		stream->write_function(stream, "anchor impu=%s access=%s network=%s\n",
		    (const char *)k, e->access_uuid, e->network_uuid);
		n++;
	}
	switch_mutex_unlock(g.mx);
	stream->write_function(stream, "anchors: %d\n", n);
}

switch_status_t mm_atcf_anchor_handover(switch_core_session_t *session, const char *impu)
{
	(void)session; (void)impu;
	return SWITCH_STATUS_FALSE;   /* implemented in Task 5 */
}

uint32_t mm_atcf_anchor_handover_count(void) { return g_handovers; }
