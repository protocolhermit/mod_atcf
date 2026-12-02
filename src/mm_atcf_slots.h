#ifndef MM_ATCF_SLOTS_H
#define MM_ATCF_SLOTS_H
/* Anchor-table slot types and active/held selection. No FreeSWITCH dependency, so the
 * state logic is unit-testable (tests/unit/test_atcf_slots.c). */
#include <string.h>
#include <time.h>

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

/* Pick the active and held slots. active = a used, held==0 slot (newest wins on a tie);
 * held = the other used slot. Either may be NULL. A lone occupied slot is always promoted
 * to active regardless of its held flag, so single-session transfer is unaffected by hold
 * state -- matches mm_anchor.c's own pick_active_held (mod_mmtel/src/mm_anchor.c:28). */
static inline void pick_active_held(mm_atcf_anchor_ent_t *e, mm_atcf_anchor_slot_t **act, mm_atcf_anchor_slot_t **held)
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

#endif
