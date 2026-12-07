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
#include "mm_atcf_config.h"
#include "mm_atcf_util.h"
#include <string.h>

static struct {
	switch_mutex_t *mx;
	mm_atcf_settings_t cur;
	int loaded;
} g;

void mm_atcf_config_init(switch_memory_pool_t *pool)
{
	switch_mutex_init(&g.mx, SWITCH_MUTEX_NESTED, pool);
}

static switch_status_t parse(mm_atcf_settings_t *out, char *err, size_t err_len)
{
	switch_xml_t xml, cfg, settings, param;

	memset(out, 0, sizeof(*out));
	out->enabled = 1;
	out->redis_port = 6379;

	if (!(xml = switch_xml_open_cfg("atcf.conf", &cfg, NULL))) {
		switch_snprintf(err, err_len, "atcf.conf not found");
		return SWITCH_STATUS_FALSE;
	}
	if ((settings = switch_xml_child(cfg, "settings"))) {
		for (param = switch_xml_child(settings, "param"); param; param = param->next) {
			const char *name = switch_xml_attr_soft(param, "name");
			const char *val = switch_xml_attr_soft(param, "value");
			if (!strcasecmp(name, "local-stn-sr"))
				switch_snprintf(out->local_stn_sr, sizeof(out->local_stn_sr), "%s", val);
			else if (!strcasecmp(name, "network-gateway"))
				switch_snprintf(out->network_gateway, sizeof(out->network_gateway), "%s", val);
			else if (!strcasecmp(name, "enabled"))
				out->enabled = switch_true(val);
			else if (!strcasecmp(name, "reverse-stn-sr"))
				switch_snprintf(out->reverse_stn_sr, sizeof(out->reverse_stn_sr), "%s", val);
			else if (!strcasecmp(name, "e-stn-sr"))
				switch_snprintf(out->e_stn_sr, sizeof(out->e_stn_sr), "%s", val);
			else if (!strcasecmp(name, "eatf"))
				out->eatf = switch_true(val);
			else if (!strcasecmp(name, "redis-host"))
				switch_snprintf(out->redis_host, sizeof(out->redis_host), "%s", val);
			else if (!strcasecmp(name, "redis-port"))
				out->redis_port = atoi(val);
			else if (!strcasecmp(name, "handover-acl"))
				switch_snprintf(out->handover_acl, sizeof(out->handover_acl), "%s", val);
		}
	}
	switch_xml_free(xml);

	if (zstr(out->local_stn_sr)) {
		switch_snprintf(err, err_len, "local-stn-sr is required");
		return SWITCH_STATUS_FALSE;
	}
	if (zstr(out->network_gateway)) {
		switch_snprintf(err, err_len, "network-gateway is required");
		return SWITCH_STATUS_FALSE;
	}
	{   /* gateway is spliced into dial strings; STN-SR users are matched against destination_number */
		const char *sr[] = { out->local_stn_sr, out->reverse_stn_sr, out->e_stn_sr };
		int i, ok = mm_atcf_dial_safe(out->network_gateway);
		for (i = 0; i < 3 && ok; i++) {
			char u[128], *semi;
			mm_atcf_uri_user(sr[i], u, sizeof(u));
			if ((semi = strchr(u, ';'))) *semi = '\0';
			ok = mm_atcf_dial_safe(u);
		}
		if (!ok) {
			switch_snprintf(err, err_len, "unsafe characters in gateway/stn-sr config value");
			return SWITCH_STATUS_FALSE;
		}
	}
	if (out->redis_port < 1 || out->redis_port > 65535) {
		switch_snprintf(err, err_len, "redis-port out of range");
		return SWITCH_STATUS_FALSE;
	}
	return SWITCH_STATUS_SUCCESS;
}

switch_status_t mm_atcf_config_load(char *err, size_t err_len)
{
	mm_atcf_settings_t next;
	switch_status_t st = parse(&next, err, err_len);
	if (st != SWITCH_STATUS_SUCCESS) return st;
	switch_mutex_lock(g.mx);
	g.cur = next;
	g.loaded = 1;
	switch_mutex_unlock(g.mx);
	return SWITCH_STATUS_SUCCESS;
}

void mm_atcf_config_get(mm_atcf_settings_t *out)
{
	switch_mutex_lock(g.mx);
	*out = g.cur;
	switch_mutex_unlock(g.mx);
}

const char *mm_atcf_config_source(void)
{
	return g.loaded ? "xml" : "none";
}
