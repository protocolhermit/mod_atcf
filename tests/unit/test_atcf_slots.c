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
#include <assert.h>
#include <stdio.h>
#include "../../src/mm_atcf_slots.h"

static void slot(mm_atcf_anchor_slot_t *s, const char *a, int held, time_t created)
{
	memset(s, 0, sizeof(*s));
	snprintf(s->access_uuid, sizeof(s->access_uuid), "%s", a);
	s->used = 1; s->held = held; s->created = created;
}

int main(void)
{
	mm_atcf_anchor_ent_t e;
	mm_atcf_anchor_slot_t *act, *held;

	memset(&e, 0, sizeof(e));
	pick_active_held(&e, &act, &held);
	assert(!act && !held);                         /* empty */

	slot(&e.slot[0], "a", 0, 10);
	pick_active_held(&e, &act, &held);
	assert(act == &e.slot[0] && !held);            /* lone active */

	slot(&e.slot[0], "a", 1, 10);
	pick_active_held(&e, &act, &held);
	assert(act == &e.slot[0] && !held);            /* lone held is promoted to active */

	slot(&e.slot[0], "a", 0, 10); slot(&e.slot[1], "b", 1, 20);
	pick_active_held(&e, &act, &held);
	assert(act == &e.slot[0] && held == &e.slot[1]);

	slot(&e.slot[0], "a", 1, 10); slot(&e.slot[1], "b", 0, 20);
	pick_active_held(&e, &act, &held);
	assert(act == &e.slot[1] && held == &e.slot[0]);

	slot(&e.slot[0], "a", 0, 10); slot(&e.slot[1], "b", 0, 20);
	pick_active_held(&e, &act, &held);             /* both active: newest wins */
	assert(act == &e.slot[1] && held == &e.slot[0]);

	slot(&e.slot[0], "a", 1, 10); slot(&e.slot[1], "b", 1, 20);
	pick_active_held(&e, &act, &held);             /* both held: no active, both reported held */
	assert(!act && held);

	e.slot[0].used = 0;
	pick_active_held(&e, &act, &held);
	assert(act == &e.slot[1] && !held);            /* survivor promoted after eviction */

	printf("test_atcf_slots: all assertions passed\n");
	return 0;
}
