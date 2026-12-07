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
#ifndef MM_ATCF_ANCHOR_H
#define MM_ATCF_ANCHOR_H
#include <switch.h>

void mm_atcf_anchor_init(switch_memory_pool_t *pool);
void mm_atcf_anchor_shutdown(void);

/* Register a freshly-anchored call: access_uuid is the served UE's leg (swappable at
 * handover), network_uuid is the fixed network-facing leg (never re-bridged except at
 * handover, and even then only the active slot's is). Fills the first free slot for this
 * impu, or updates in place if this exact {access,network} pair is already registered
 * (idempotent). Up to two concurrent slots per impu (active + held); a third registration
 * reuses the oldest slot and logs "MM_ATCF_ANCHOR cap ... dropping-oldest". */
/* provisional: 1 for a pre-answer (alerting-phase) registration made from a CHANNEL_PROGRESS
 * event; the later post-answer registration for the same {access,network} pair updates the
 * same slot in place (idempotent match) and passes 0, clearing the flag. */
void mm_atcf_anchor_register(const char *impu, const char *access_uuid, const char *network_uuid,
                             int provisional);
void mm_atcf_anchor_on_progress(switch_event_t *event);

void mm_atcf_anchor_on_hangup(switch_event_t *event);

/* CHANNEL_HOLD / CHANNEL_UNHOLD: flip the held flag on the slot whose access or network leg
 * matches this event's Unique-ID. Post-handover (both slots share one access uuid), an
 * UNHOLD is instead treated as a call swap: the held slot's network leg re-bridges onto the
 * shared access leg and the previously-active slot's network leg is left parked. */
void mm_atcf_anchor_on_hold(switch_event_t *event);

void mm_atcf_anchor_status(switch_stream_handle_t *stream);

typedef enum { ATCF_XFER_PS_TO_CS, ATCF_XFER_CS_TO_PS } mm_atcf_xfer_dir_t;

/* dir: which way this handover moves the served leg. emergency: 1 for an e-stn-sr-triggered
 * (EATF) swap -- drives only a log marker and the emerg_handovers counter, since mod_atcf's
 * anchoring is already unconditional for every call (no per-call classifier exists). */
typedef struct {
	mm_atcf_xfer_dir_t dir;
	int emergency;
} mm_atcf_xfer_t;

/* SRVCC handover: re-bridge the anchored network leg(s) onto `session` (the just-arrived CS
 * leg), BYE the old access leg(s). With two occupied slots, the active slot's network leg is
 * re-bridged onto the CS leg and the held slot's network leg is left parked (no re-bridge --
 * the CS leg carries only the active call). Returns SUCCESS when swapped, BREAK when the impu was
 * already handed over (duplicate: caller hangs up its leg), or FALSE when there is no anchor for impu, the
 * anchor's access leg is already gone, or the uuid_bridge leg-swap itself failed (in which
 * case the still-good original access leg is left untouched). */
switch_status_t mm_atcf_anchor_handover(switch_core_session_t *session, const char *impu,
                                         const mm_atcf_xfer_t *xfer);
uint32_t mm_atcf_anchor_handover_count(void);
uint32_t mm_atcf_anchor_reverse_count(void);
uint32_t mm_atcf_anchor_emerg_count(void);
uint32_t mm_atcf_anchor_vsrvcc_count(void);

#endif
