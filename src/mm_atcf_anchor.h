#ifndef MM_ATCF_ANCHOR_H
#define MM_ATCF_ANCHOR_H
#include <switch.h>

void mm_atcf_anchor_init(switch_memory_pool_t *pool);
void mm_atcf_anchor_shutdown(void);

/* Register a freshly-anchored call: access_uuid is the served UE's leg (swappable at
 * handover), network_uuid is the fixed network-facing leg (never re-bridged). */
void mm_atcf_anchor_register(const char *impu, const char *access_uuid, const char *network_uuid);

void mm_atcf_anchor_on_hangup(switch_event_t *event);
void mm_atcf_anchor_status(switch_stream_handle_t *stream);

/* SRVCC handover: re-bridge the anchored network leg onto `session` (the just-arrived CS
 * leg), BYE the old access leg. Returns SUCCESS when swapped, when the IMPU was already
 * handed over (idempotent no-op, no second swap), or FALSE when no anchor for impu, the
 * anchor's access leg is already gone, or the uuid_bridge leg-swap itself failed (in which
 * case the still-good original access leg is left untouched). Implemented in Task 5. */
switch_status_t mm_atcf_anchor_handover(switch_core_session_t *session, const char *impu);
uint32_t mm_atcf_anchor_handover_count(void);

#endif
