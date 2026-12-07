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
