#include "mm_atcf_anchor.h"
#include <string.h>
#include <stdlib.h>

typedef struct {
	char access_uuid[64];
	char network_uuid[64];
	int held;          /* 0 = active, 1 = held */
	int handed_over;   /* 0 = never; else 1 + direction of the last handover applied (per-direction
	                    * idempotence: a PS->CS then CS->PS sequence is two real handovers) */
	int provisional;   /* 1 = registered pre-answer (alerting-phase), cleared at real answer */
	int used;
	time_t created;
} mm_atcf_anchor_slot_t;

typedef struct {
	mm_atcf_anchor_slot_t slot[2];
	int busy;          /* a handover for this impu is in flight (serializes duplicate STN-SRs) */
} mm_atcf_anchor_ent_t;

static struct {
	switch_hash_t *tbl;
	switch_mutex_t *mx;
	switch_memory_pool_t *pool;
} g;

static volatile uint32_t g_handovers = 0;
static volatile uint32_t g_reverse_handovers = 0;
static volatile uint32_t g_emerg_handovers = 0;
static volatile uint32_t g_vsrvcc = 0;
#define BUMP(c) __sync_fetch_and_add(&(c), 1)

/* Pick the active and held slots. active = a used, held==0 slot (newest wins on a tie);
 * held = the other used slot. Either may be NULL. A lone occupied slot is always promoted
 * to active regardless of its held flag, so single-session transfer is unaffected by hold
 * state -- matches mm_anchor.c's own pick_active_held (mod_mmtel/src/mm_anchor.c:28). */
static void pick_active_held(mm_atcf_anchor_ent_t *e, mm_atcf_anchor_slot_t **act, mm_atcf_anchor_slot_t **held)
{
	int i;
	*act = NULL; *held = NULL;
	for (i = 0; i < 2; i++) {
		mm_atcf_anchor_slot_t *s = &e->slot[i];
		if (!s->used) continue;
		if (!s->held) {
			if (!*act || s->created >= (*act)->created) { if (*act) *held = *act; *act = s; }
			else *held = s;
		} else {
			*held = s;
		}
	}
	if (!*held && e->slot[0].used && e->slot[1].used && *act) {
		mm_atcf_anchor_slot_t *other = (*act == &e->slot[0]) ? &e->slot[1] : &e->slot[0];
		*held = other;
	}
	if (!*act && *held && (e->slot[0].used + e->slot[1].used) == 1) {
		*act = *held; *held = NULL;
	}
}

void mm_atcf_anchor_init(switch_memory_pool_t *pool)
{
	g.pool = pool;
	switch_core_hash_init(&g.tbl);
	switch_mutex_init(&g.mx, SWITCH_MUTEX_NESTED, pool);
}

void mm_atcf_anchor_shutdown(void)
{
	switch_hash_index_t *hi;
	if (!g.tbl) return;
	switch_mutex_lock(g.mx);
	for (hi = switch_core_hash_first(g.tbl); hi; hi = switch_core_hash_next(&hi)) {
		const void *k; void *v;
		switch_core_hash_this(hi, &k, NULL, &v);
		free(v);
	}
	switch_core_hash_destroy(&g.tbl);
	g.tbl = NULL;
	switch_mutex_unlock(g.mx);
}

void mm_atcf_anchor_register(const char *impu, const char *access_uuid, const char *network_uuid,
                             int provisional)
{
	mm_atcf_anchor_ent_t *e;
	mm_atcf_anchor_slot_t *s = NULL;
	int i, idx;
	if (zstr(impu)) return;
	switch_mutex_lock(g.mx);
	if (!(e = switch_core_hash_find(g.tbl, impu))) {
		/* heap, not the module pool: pool memory is never reclaimed, so one entry per
		 * distinct impu would leak for the life of the process. Freed on last-slot eviction. */
		if (!(e = calloc(1, sizeof(*e)))) { switch_mutex_unlock(g.mx); return; }
		switch_core_hash_insert(g.tbl, impu, e);
	}
	for (i = 0; i < 2; i++)
		if (e->slot[i].used &&
		    !strcmp(e->slot[i].access_uuid, switch_str_nil(access_uuid)) &&
		    !strcmp(e->slot[i].network_uuid, switch_str_nil(network_uuid))) { s = &e->slot[i]; break; }
	if (s) {
		/* Same {access,network} pair already registered: idempotent. A late provisional
		 * (progress) event must not clobber state set by the real answer-time register or
		 * by a hold; the answer-time register just clears the provisional flag. */
		if (!provisional) s->provisional = 0;
		idx = (int)(s - e->slot);
		switch_mutex_unlock(g.mx);
		switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_DEBUG,
		    "MM_ATCF_ANCHOR register impu=%s slot%d already-present provisional=%d\n", impu, idx, provisional);
		return;
	}
	for (i = 0; i < 2; i++) if (!e->slot[i].used) { s = &e->slot[i]; break; }
	if (!s) {
		/* Oldest-wins eviction is provisional-agnostic on purpose: a provisional slot only
		 * exists while its own call is still ringing, before that call could ever be held,
		 * so a provisional third registration can't happen with today's single-call
		 * alerting-phase flow. If a future feature registers provisional slots alongside
		 * an already-held call, revisit whether the provisional slot should be preferred
		 * for eviction instead of strict age. */
		s = (e->slot[0].created <= e->slot[1].created) ? &e->slot[0] : &e->slot[1];
		switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_WARNING,
		    "MM_ATCF_ANCHOR cap impu=%s dropping-oldest\n", impu);
	}
	switch_set_string(s->access_uuid, switch_str_nil(access_uuid));
	switch_set_string(s->network_uuid, switch_str_nil(network_uuid));
	s->held = 0;
	s->handed_over = 0;
	s->provisional = provisional;
	s->used = 1;
	s->created = switch_epoch_time_now(NULL);
	idx = (int)(s - e->slot);
	switch_mutex_unlock(g.mx);
	switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_NOTICE,
	    "MM_ATCF_ANCHOR register impu=%s slot%d access=%s network=%s provisional=%d\n",
	    impu, idx, switch_str_nil(access_uuid), switch_str_nil(network_uuid), provisional);
}

void mm_atcf_anchor_on_hangup(switch_event_t *event)
{
	const char *impu = switch_event_get_header(event, "variable_atcf_served_impu");
	const char *uuid = switch_event_get_header(event, "Unique-ID");
	mm_atcf_anchor_ent_t *e;
	int i, remaining = 0, evicted_slot = -1;
	if (!switch_true(switch_event_get_header(event, "variable_atcf_anchor")) || zstr(impu)) return;
	switch_mutex_lock(g.mx);
	if ((e = switch_core_hash_find(g.tbl, impu))) {
		for (i = 0; i < 2; i++) {
			mm_atcf_anchor_slot_t *s = &e->slot[i];
			if (!s->used) continue;
			if (!zstr(uuid) && (!strcmp(s->access_uuid, uuid) || !strcmp(s->network_uuid, uuid))) {
				s->used = 0;
				evicted_slot = i;
			} else {
				remaining++;
			}
		}
		if (!remaining) {
			void *old = switch_core_hash_delete(g.tbl, impu);
			free(old);
		}
	}
	switch_mutex_unlock(g.mx);
	if (evicted_slot >= 0)
		switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_NOTICE,
		    "MM_ATCF_ANCHOR evict impu=%s slot%d remaining=%d\n", impu, evicted_slot, remaining);
}

void mm_atcf_anchor_status(switch_stream_handle_t *stream)
{
	switch_hash_index_t *hi;
	int n = 0;
	switch_mutex_lock(g.mx);
	for (hi = switch_core_hash_first(g.tbl); hi; hi = switch_core_hash_next(&hi)) {
		const void *k; void *v; mm_atcf_anchor_ent_t *e; int i;
		switch_core_hash_this(hi, &k, NULL, &v);
		e = (mm_atcf_anchor_ent_t *)v;
		for (i = 0; i < 2; i++) {
			mm_atcf_anchor_slot_t *s = &e->slot[i];
			if (!s->used) continue;
			stream->write_function(stream, "anchor impu=%s slot%d access=%s network=%s held=%d provisional=%d\n",
			    (const char *)k, i, s->access_uuid, s->network_uuid, s->held, s->provisional);
			n++;
		}
	}
	switch_mutex_unlock(g.mx);
	stream->write_function(stream, "anchors: %d\n", n);
}

static void clear_busy(const char *impu)
{
	mm_atcf_anchor_ent_t *e;
	switch_mutex_lock(g.mx);
	if ((e = switch_core_hash_find(g.tbl, impu))) e->busy = 0;   /* ent may be gone: fine */
	switch_mutex_unlock(g.mx);
}

static void kill_leg(const char *uuid)
{
	switch_stream_handle_t s = { 0 };
	SWITCH_STANDARD_STREAM(s);
	switch_api_execute("uuid_kill", uuid, NULL, &s);
	switch_safe_free(s.data);
}

switch_status_t mm_atcf_anchor_handover(switch_core_session_t *session, const char *impu,
                                         const mm_atcf_xfer_t *xfer)
{
	const char *new_leg = switch_core_session_get_uuid(session);
	int want = (int)xfer->dir + 1;
	mm_atcf_anchor_ent_t *e;
	mm_atcf_anchor_slot_t *act, *held_s;
	char act_access[64] = "", act_network[64] = "";
	char held_access[64] = "", held_network[64] = "";
	int have_held = 0, already_handed_over = 0, busy = 0;
	switch_stream_handle_t s1 = { 0 };

	switch_mutex_lock(g.mx);
	if ((e = switch_core_hash_find(g.tbl, impu))) {
		pick_active_held(e, &act, &held_s);
		if (act) {
			switch_copy_string(act_access, act->access_uuid, sizeof(act_access));
			switch_copy_string(act_network, act->network_uuid, sizeof(act_network));
			already_handed_over = (act->handed_over == want);
			if (!already_handed_over) {
				busy = e->busy;
				e->busy = 1;   /* claimed under the same lock as the read: no duplicate bridge */
			}
		}
		if (held_s) {
			have_held = 1;
			switch_copy_string(held_access, held_s->access_uuid, sizeof(held_access));
			switch_copy_string(held_network, held_s->network_uuid, sizeof(held_network));
		}
	}
	switch_mutex_unlock(g.mx);

	if (zstr(act_access)) {
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_WARNING,
		    "MM_ATCF_HANDOVER reject reason=no-anchor impu=%s\n", impu);
		return SWITCH_STATUS_FALSE;   /* caller answers 404 */
	}

	if (already_handed_over) {
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_NOTICE,
		    "MM_ATCF_HANDOVER noop reason=already-handed-over impu=%s\n", impu);
		return SWITCH_STATUS_SUCCESS;
	}

	if (busy) {   /* another STN-SR for this impu is mid-handover; do not claim or clear its flag */
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_WARNING,
		    "MM_ATCF_HANDOVER reject reason=in-progress impu=%s\n", impu);
		return SWITCH_STATUS_FALSE;
	}

	{
		switch_core_session_t *chk = switch_core_session_locate(act_access);
		if (!chk) {
			switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_WARNING,
			    "MM_ATCF_HANDOVER reject reason=stale-anchor impu=%s\n", impu);
			clear_busy(impu);
			return SWITCH_STATUS_FALSE;   /* caller answers 480: old leg already gone */
		}
		switch_core_session_rwunlock(chk);
	}

	SWITCH_STANDARD_STREAM(s1);
	{ char a[160]; switch_snprintf(a, sizeof(a), "%s %s", act_network, new_leg);
	  switch_api_execute("uuid_bridge", a, NULL, &s1); }
	if (!(s1.data && !strncasecmp((char *)s1.data, "+OK", 3))) {
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_WARNING,
		    "MM_ATCF_HANDOVER reject reason=bridge-failed impu=%s\n", impu);
		switch_safe_free(s1.data);
		clear_busy(impu);
		return SWITCH_STATUS_FALSE;
	}
	switch_safe_free(s1.data);

	/* Commit BEFORE killing the old legs. The old legs' HANGUP_COMPLETE events are matched
	 * by on_hangup against slot uuids; if the slots still named them, the hangup could evict
	 * a slot (notably the held one, destroying its retrieve path) before this update ran. */
	switch_mutex_lock(g.mx);
	if ((e = switch_core_hash_find(g.tbl, impu))) {
		int i;
		for (i = 0; i < 2; i++) if (e->slot[i].used) {
			switch_set_string(e->slot[i].access_uuid, new_leg);
			e->slot[i].handed_over = want;
		}
		e->busy = 0;
	}
	switch_mutex_unlock(g.mx);

	/* Tag the CS leg so its own HANGUP_COMPLETE evicts the slots (it took the early-return
	 * path in the app, so it never got these vars). */
	{
		switch_channel_t *nc = switch_core_session_get_channel(session);
		switch_channel_set_variable(nc, "atcf_anchor", "true");
		switch_channel_set_variable(nc, "atcf_served_impu", impu);
	}

	{
		switch_core_session_t *net_sess = switch_core_session_locate(act_network);
		if (net_sess) {
			if (switch_channel_test_flag(switch_core_session_get_channel(net_sess), CF_VIDEO))
				BUMP(g_vsrvcc);
			switch_core_session_rwunlock(net_sess);
		}
	}

	kill_leg(act_access);

	if (have_held) {
		/* No re-bridge: the CS leg only has room for the active call. Just BYE the held
		 * slot's old PS access leg; its network leg is left parked -- same mechanism
		 * mm_anchor.c's held-slot handling already relies on (mod_mmtel/src/mm_anchor.c:463). */
		kill_leg(held_access);
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_NOTICE,
		    "MM_ATCF_HANDOVER held-anchor impu=%s network=%s parked=1\n", impu, held_network);
	}

	BUMP(g_handovers);
	if (xfer->dir == ATCF_XFER_CS_TO_PS) BUMP(g_reverse_handovers);
	if (xfer->emergency) BUMP(g_emerg_handovers);
	switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_NOTICE,
	    "MM_ATCF_HANDOVER swap impu=%s network=%s new_access=%s dir=%s%s sessions=%d\n",
	    impu, act_network, new_leg, xfer->dir == ATCF_XFER_CS_TO_PS ? "cs2ps" : "ps2cs",
	    xfer->emergency ? " eatf=1" : "", have_held ? 2 : 1);
	return SWITCH_STATUS_SUCCESS;
}

uint32_t mm_atcf_anchor_handover_count(void) { return g_handovers; }
uint32_t mm_atcf_anchor_reverse_count(void) { return g_reverse_handovers; }
uint32_t mm_atcf_anchor_emerg_count(void) { return g_emerg_handovers; }

void mm_atcf_anchor_on_hold(switch_event_t *event)
{
	const char *uuid = switch_event_get_header(event, "Unique-ID");
	int held = (event->event_id == SWITCH_EVENT_CHANNEL_HOLD);
	switch_hash_index_t *hi;
	char impu[256] = "", bring_network[64] = "", park_network[64] = "";
	if (zstr(uuid)) return;
	switch_mutex_lock(g.mx);
	for (hi = switch_core_hash_first(g.tbl); hi; hi = switch_core_hash_next(&hi)) {
		const void *k; void *v; mm_atcf_anchor_ent_t *e;
		mm_atcf_anchor_slot_t *act, *held_s;
		int matched = 0;
		switch_core_hash_this(hi, &k, NULL, &v);
		e = (mm_atcf_anchor_ent_t *)v;

		/* Shared-CS-leg retrieve: both slots point their access at this UUID (post-handover).
		 * An UNHOLD there is a call swap, not a plain hold toggle -- bring the held network
		 * leg up, park the active one. Mirrors mm_anchor_on_hold's retrieve branch
		 * (mod_mmtel/src/mm_anchor.c:216-229). */
		if (e->slot[0].used && e->slot[1].used &&
		    !strcmp(e->slot[0].access_uuid, uuid) && !strcmp(e->slot[1].access_uuid, uuid)) {
			pick_active_held(e, &act, &held_s);
			if (!held && act && held_s) {
				switch_copy_string(bring_network, held_s->network_uuid, sizeof(bring_network));
				switch_copy_string(park_network, act->network_uuid, sizeof(park_network));
				act->held = 1; held_s->held = 0;
				switch_copy_string(impu, (const char *)k, sizeof(impu));
				switch_mutex_unlock(g.mx);
				switch_safe_free(hi);
				goto retrieve;
			}
			matched = 1;  /* matched the condition but didn't retrieve; skip per-slot check */
		}

		if (!matched) {
			int i;
			for (i = 0; i < 2; i++) {
				mm_atcf_anchor_slot_t *s = &e->slot[i];
				if (!s->used) continue;
				if (!strcmp(s->access_uuid, uuid) || !strcmp(s->network_uuid, uuid)) {
					s->held = held;
					switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_NOTICE,
					    "MM_ATCF_ANCHOR hold impu=%s slot%d held=%d\n", (const char *)k, i, held);
					switch_mutex_unlock(g.mx);
					switch_safe_free(hi);
					return;
				}
			}
		}
	}
	switch_mutex_unlock(g.mx);
	return;

retrieve:
	if (!zstr(bring_network) && !zstr(uuid)) {
		switch_stream_handle_t s1 = { 0 };
		char a[160];
		SWITCH_STANDARD_STREAM(s1);
		switch_snprintf(a, sizeof(a), "%s %s", bring_network, uuid);
		switch_api_execute("uuid_bridge", a, NULL, &s1);
		switch_log_printf(SWITCH_CHANNEL_LOG,
		    (s1.data && !strncasecmp((char *)s1.data, "+OK", 3)) ? SWITCH_LOG_NOTICE : SWITCH_LOG_WARNING,
		    "MM_ATCF_RETRIEVE impu=%s bring=%s park=%s result=%s\n", impu, bring_network, park_network,
		    s1.data ? (char *)s1.data : "(none)");
		switch_safe_free(s1.data);
	}
}

/* CHANNEL_PROGRESS / CHANNEL_PROGRESS_MEDIA: register a provisional slot the first time a
 * pending anchored call reaches early dialog, so an STN-SR arriving before answer can still
 * find an anchor to transfer.
 *
 * Verified empirically (atcf sandbox, blocking switch_ivr_originate flow used by
 * atcf_inbound_function): the served UE's own a-leg does NOT have Other-Leg-Unique-ID
 * populated at CHANNEL_PROGRESS time -- FreeSWITCH only bonds that pointer at bridge/answer.
 * But the ORIGINATED network b-leg's own CHANNEL_PROGRESS DOES carry Other-Leg-Unique-ID
 * pointing back at the a-leg, well before answer. Since atcf_pending/atcf_served_impu are
 * set only on the a-leg's channel (by atcf_inbound_function), the b-leg's event headers never
 * carry them either. So: try the native (single-event) path first; if that misses, locate the
 * OTHER leg via Other-Leg-Unique-ID and read the anchor vars directly off its channel -- this
 * is exactly the b-leg-progress case observed. Mirrors mm_anchor_on_progress's identical
 * fallback in mod_mmtel (mod_mmtel/src/mm_anchor.c:274-313). */
void mm_atcf_anchor_on_progress(switch_event_t *event)
{
	const char *pending = switch_event_get_header(event, "variable_atcf_pending");
	const char *impu = switch_event_get_header(event, "variable_atcf_served_impu");
	const char *access_uuid = switch_event_get_header(event, "Unique-ID");
	const char *network_uuid = switch_event_get_header(event, "Other-Leg-Unique-ID");

	if (switch_true(pending) && !zstr(impu) && !zstr(access_uuid) && !zstr(network_uuid)) {
		mm_atcf_anchor_register(impu, access_uuid, network_uuid, 1);
		return;
	}

	if (!zstr(access_uuid) && !zstr(network_uuid)) {
		switch_core_session_t *a_sess = switch_core_session_locate(network_uuid);
		if (a_sess) {
			switch_channel_t *ac = switch_core_session_get_channel(a_sess);
			if (switch_true(switch_channel_get_variable(ac, "atcf_pending"))) {
				char impu_buf[256];
				switch_set_string(impu_buf, switch_str_nil(switch_channel_get_variable(ac, "atcf_served_impu")));
				switch_core_session_rwunlock(a_sess);
				/* network_uuid held the a-leg's own uuid (Other-Leg-Unique-ID); access_uuid
				 * held this event's own leg, the network b-leg -- register with roles as the
				 * rest of the anchor table expects: access_uuid first, network_uuid second. */
				if (!zstr(impu_buf))
					mm_atcf_anchor_register(impu_buf, network_uuid, access_uuid, 1);
				return;
			}
			switch_core_session_rwunlock(a_sess);
		}
	}
}

uint32_t mm_atcf_anchor_vsrvcc_count(void) { return g_vsrvcc; }
