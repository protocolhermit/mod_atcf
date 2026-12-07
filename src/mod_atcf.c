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
#include <switch.h>
#include <string.h>
#include "mm_atcf_config.h"
#include "mm_atcf_anchor.h"
#include "mm_atcf_util.h"
#include "mm_atcf_redis.h"
#include "mm_atcf_policy.h"

/* Internal correlation-key domain only; never sent on the wire. */
#define ATCF_KEY_DOMAIN "atcf.test"

SWITCH_MODULE_LOAD_FUNCTION(mod_atcf_load);
SWITCH_MODULE_SHUTDOWN_FUNCTION(mod_atcf_shutdown);
SWITCH_MODULE_DEFINITION(mod_atcf, mod_atcf_load, mod_atcf_shutdown, NULL);

/* A raw "sip_P-Asserted-Identity" channel var carries the header verbatim, e.g.
 * "<sip:+91 11-4044-5001@atcf.test>" — strip the enclosing "<...>" and any ";param"
 * suffix, then reduce the user-part to bare E.164 digits (mm_atcf_e164_normalize)
 * before rebuilding a plain "sip:<e164>@atcf.test" address. The E.164 step matters
 * for the impu correlation key (mm_atcf_wrap_identity_uri downstream): two captures
 * of the same subscriber that differ only in punctuation or an "00" vs "+" prefix
 * must still hash to the same anchor-table entry, or SRVCC correlation 404s on a
 * live call (see mm_atcf_anchor.c). Non-numeric identities (e.g. "anonymous") pass
 * through unchanged. Mirrors mod_mmtel's mm_profile_canonicalize_impu (src/mm_profile.c)
 * for the <>; stripping; that function does not yet E.164-normalize. */
static void clean_identity(const char *raw, char *out, size_t len)
{
	char buf[256], user[128], norm[128];
	char *p;
	switch_snprintf(buf, sizeof(buf), "%s", zstr(raw) ? "anonymous" : raw);
	if ((p = strchr(buf, '<'))) memmove(buf, p + 1, strlen(p + 1) + 1);
	if ((p = strchr(buf, '>'))) *p = '\0';
	if ((p = strchr(buf, ';'))) *p = '\0';
	mm_atcf_uri_user(buf, user, sizeof(user));
	mm_atcf_e164_normalize(user, norm, sizeof(norm));
	/* Anything that could still break out of a dial string / variable block (',', '}', '=',
	 * '/', whitespace ...) is collapsed to "anonymous" rather than propagated into originate. */
	switch_snprintf(out, len, "%s", mm_atcf_dial_safe(norm) ? norm : "anonymous");
}

/* Operator/CLI input -> the same canonical impu the call path derives from a PAI, so
 * "atcf policy deny +91 11 4044 5001" matches what mm_atcf_policy_eligible later looks up. */
static void canon_impu(const char *raw, char *out, size_t len)
{
	char id[256];
	clean_identity(raw, id, sizeof(id));
	mm_atcf_wrap_identity_uri(id, ATCF_KEY_DOMAIN, out, len);
}

/* Hang up with the originate's real cause (486 busy, 480 no answer ...) so the UE sees why;
 * only fall back to NO_ROUTE_DESTINATION when originate gave none. */
static void fail_call(switch_channel_t *channel, switch_call_cause_t cause)
{
	switch_channel_hangup(channel, (cause == SWITCH_CAUSE_NONE || cause == SWITCH_CAUSE_SUCCESS)
	                               ? SWITCH_CAUSE_NO_ROUTE_DESTINATION : cause);
}

/* Handover requests (STN-SR family) must come from the trusted MSC/MSS. Fail-closed: the
 * INVITE's source address must be in the FreeSWITCH ACL list named by "handover-acl"; an
 * unset ACL rejects every handover. "handover-acl=any" is the explicit opt-out. */
static int handover_source_ok(switch_channel_t *channel, const mm_atcf_settings_t *st)
{
	const char *ip;
	if (zstr(st->handover_acl)) return 0;
	if (!strcasecmp(st->handover_acl, "any")) return 1;
	ip = switch_channel_get_variable(channel, "sip_network_ip");
	if (zstr(ip)) ip = switch_channel_get_variable(channel, "sip_received_ip");
	return !zstr(ip) && switch_check_network_list_ip(ip, st->handover_acl);
}

static void pass_through(switch_core_session_t *session, const char *dest_num)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	mm_atcf_settings_t st;
	switch_call_cause_t cause = SWITCH_CAUSE_NONE;
	switch_core_session_t *peer = NULL;
	char dialstr[256];
	mm_atcf_config_get(&st);
	switch_snprintf(dialstr, sizeof(dialstr), "sofia/gateway/%s/%s",
	    st.network_gateway, zstr(dest_num) ? "" : dest_num);
	if (switch_ivr_originate(session, &peer, &cause, dialstr, 60, NULL, NULL, NULL, NULL, NULL,
	                         SOF_NONE, NULL, NULL) == SWITCH_STATUS_SUCCESS && peer) {
		switch_ivr_multi_threaded_bridge(session, peer, NULL, NULL, NULL);
		switch_core_session_rwunlock(peer);
	} else {
		fail_call(channel, cause);
	}
}

SWITCH_STANDARD_APP(atcf_inbound_function)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	mm_atcf_settings_t st;
	const char *pai_raw, *dest_num;
	int have_pai;
	char pai[256], impu[256];

	mm_atcf_config_get(&st);

	pai_raw = switch_channel_get_variable(channel, "sip_P-Asserted-Identity");
	have_pai = !zstr(pai_raw);
	if (!have_pai) pai_raw = switch_channel_get_variable(channel, "caller_id_number");
	clean_identity(pai_raw, pai, sizeof(pai));
	/* destination_number, not sip_req_uri: the latter is the FULL incoming Request-URI
	 * (user@host:port of THIS access leg), and appending a host:port to the gateway's
	 * dial-string destination makes FreeSWITCH target that embedded host:port instead
	 * of the gateway's own configured proxy -- looping the network leg straight back
	 * into this same access profile instead of reaching the network-gateway target. */
	dest_num = switch_channel_get_variable(channel, "destination_number");
	if (!mm_atcf_dial_safe(dest_num)) {   /* ',' / ':_:' / '/' would add or redirect endpoints */
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_WARNING,
		    "MM_ATCF_REJECT unsafe destination_number\n");
		switch_channel_hangup(channel, SWITCH_CAUSE_INVALID_NUMBER_FORMAT);
		return;
	}

	if (!st.enabled) {   /* pass-through: bridge to the network gateway, no anchor */
		pass_through(session, dest_num);
		return;
	}

	/* served IMPU: build "sip:user@domain" from the already-cleaned PAI — a stable
	 * correlation key. No number-analysis here; that stays mod_mmtel's job. */
	mm_atcf_wrap_identity_uri(pai, ATCF_KEY_DOMAIN, impu, sizeof(impu));

	{
		mm_atcf_xfer_t xfer = { ATCF_XFER_PS_TO_CS, 0 };
		int matched = 0;
		if (mm_atcf_stn_sr_match(st.local_stn_sr, zstr(dest_num) ? "" : dest_num)) {
			matched = 1;
		} else if (mm_atcf_stn_sr_match(st.reverse_stn_sr, zstr(dest_num) ? "" : dest_num)) {
			xfer.dir = ATCF_XFER_CS_TO_PS;
			matched = 1;
		} else if (st.eatf && mm_atcf_stn_sr_match(st.e_stn_sr, zstr(dest_num) ? "" : dest_num)) {
			xfer.emergency = 1;
			matched = 1;
		}
		if (matched && !strcmp(pai, "anonymous")) {
			/* all anonymous/unsafe identities share one key: never let them address (or be
			 * addressed by) an anchor */
			switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_WARNING,
			    "MM_ATCF_HANDOVER reject reason=anonymous-identity\n");
			switch_channel_hangup(channel, SWITCH_CAUSE_CALL_REJECTED);
			return;
		}
		if (matched && !have_pai) {
			/* caller_id_number is the unauthenticated From user: never key a handover on it */
			switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_WARNING,
			    "MM_ATCF_HANDOVER reject reason=no-pai\n");
			switch_channel_hangup(channel, SWITCH_CAUSE_CALL_REJECTED);
			return;
		}
		if (matched && !handover_source_ok(channel, &st)) {
			switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_WARNING,
			    "MM_ATCF_HANDOVER reject reason=untrusted-source impu=%s\n", impu);
			switch_channel_hangup(channel, SWITCH_CAUSE_CALL_REJECTED);
			return;
		}
		if (matched) {
			switch_status_t hs = mm_atcf_anchor_handover(session, impu, &xfer);
			if (hs == SWITCH_STATUS_BREAK)   /* duplicate STN-SR: this leg is not bridged */
				switch_channel_hangup(channel, SWITCH_CAUSE_NORMAL_CLEARING);
			else if (hs != SWITCH_STATUS_SUCCESS)
				switch_channel_hangup(channel, SWITCH_CAUSE_NO_ROUTE_DESTINATION);
			return;
		}
	}

	if (!strcmp(pai, "anonymous")) {   /* no usable identity to correlate a later STN-SR with */
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_NOTICE,
		    "MM_ATCF_ANCHOR skip reason=anonymous-identity\n");
		pass_through(session, dest_num);
		return;
	}

	/* SRVCC-eligibility policy gate (design spec 2026-08-02): a denylisted subscriber never
	 * gets anchored, so a later STN-SR handover for them finds no anchor-table entry and
	 * takes the existing "no active anchored call" 404 path above -- no separate handling
	 * needed there. Opt-out default: mm_atcf_policy_eligible fails open to 1 (anchor) when
	 * unconfigured, on a redis miss, or when redis is unreachable. */
	if (!mm_atcf_policy_eligible(impu)) {
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_NOTICE,
		    "MM_ATCF_POLICY deny impu=%s reason=denylist\n", impu);
		pass_through(session, dest_num);
		return;
	}

	/* Normal call: originate the fixed network leg, anchor with real media
	 * (proxy_media=false) — that's the whole point of an ATGW. The X-ATCF-Anchor header
	 * is the I1 mutual-exclusion signal (design spec 2026-07-28): it tells mod_mmtel this
	 * call's access leg is already anchored here, so its own SCC-AS anchor should defer
	 * the SRVCC reason specifically (mod_mmtel narrows mm_anchor_needs() on this header,
	 * not skip its whole anchor gate — ECT/TIR/PRBT/etc. are unaffected). */
	{
		switch_call_cause_t cause = SWITCH_CAUSE_NONE;
		switch_core_session_t *peer = NULL;
		char dialstr[768];
		switch_snprintf(dialstr, sizeof(dialstr),
		    "{proxy_media=false,origination_caller_id_number=%s,sip_h_X-ATCF-Anchor=true}sofia/gateway/%s/%s",
		    pai, st.network_gateway, zstr(dest_num) ? "" : dest_num);
		/* Set before originate (not after success) so a CHANNEL_PROGRESS during ringing can
		 * still find these vars and register a provisional anchor slot -- switch_ivr_originate
		 * blocks until answer, so waiting until it returns would leave a ringing call
		 * untransferable (the alerting-phase gap). */
		switch_channel_set_variable(channel, "atcf_anchor", "true");
		switch_channel_set_variable(channel, "atcf_served_impu", impu);
		switch_channel_set_variable(channel, "atcf_pending", "true");
		if (switch_ivr_originate(session, &peer, &cause, dialstr, 60, NULL, NULL, NULL, NULL, NULL,
		                         SOF_NONE, NULL, NULL) == SWITCH_STATUS_SUCCESS && peer) {
			switch_channel_set_variable(channel, "atcf_pending", NULL);
			mm_atcf_anchor_register(impu, switch_core_session_get_uuid(session),
			                        switch_core_session_get_uuid(peer), 0);
			switch_ivr_multi_threaded_bridge(session, peer, NULL, NULL, NULL);
			switch_core_session_rwunlock(peer);
		} else {
			switch_channel_set_variable(channel, "atcf_pending", NULL);
			fail_call(channel, cause);
		}
	}
}

SWITCH_STANDARD_API(atcf_api_function)
{
	char *mydata, *argv[8] = { 0 };
	int argc;

	mydata = strdup(zstr(cmd) ? "status" : cmd);
	if (!mydata) { stream->write_function(stream, "-ERR out of memory\n"); return SWITCH_STATUS_SUCCESS; }
	argc = switch_separate_string(mydata, ' ', argv, (sizeof(argv) / sizeof(argv[0])));
	if (argc < 1 || zstr(argv[0])) argv[0] = "status";   /* whitespace-only command */

	if (!strcasecmp(argv[0], "status")) {
		mm_atcf_settings_t st;
		mm_atcf_config_get(&st);
		stream->write_function(stream,
		    "mod_atcf: up\nconfig: source=%s local-stn-sr=%s network-gateway=%s enabled=%s reverse-stn-sr=%s e-stn-sr=%s eatf=%s redis=%s handover-acl=%s\n",
		    mm_atcf_config_source(), st.local_stn_sr, st.network_gateway, st.enabled ? "true" : "false",
		    st.reverse_stn_sr, st.e_stn_sr, st.eatf ? "true" : "false",
		    mm_atcf_redis_configured() ? "on" : "off", zstr(st.handover_acl) ? "(none)" : st.handover_acl);
		stream->write_function(stream, "handovers: %u\nreverse_handovers: %u\nemerg_handovers: %u\nvsrvcc: %u\n",
		    mm_atcf_anchor_handover_count(), mm_atcf_anchor_reverse_count(), mm_atcf_anchor_emerg_count(),
		    mm_atcf_anchor_vsrvcc_count());
	} else if (!strcasecmp(argv[0], "anchors")) {
		mm_atcf_anchor_status(stream);
	} else if (!strcasecmp(argv[0], "reload")) {
		char err[256];
		if (mm_atcf_config_load(err, sizeof(err)) == SWITCH_STATUS_SUCCESS) {
			mm_atcf_settings_t st;
			mm_atcf_config_get(&st);
			mm_atcf_redis_reconfigure(st.redis_host, st.redis_port);
			stream->write_function(stream, "+OK reloaded\n");
		}
		else
			stream->write_function(stream, "-ERR %s\n", err);
	} else if (!strcasecmp(argv[0], "policy") && argc >= 2) {
		if (!strcasecmp(argv[1], "deny") && argc >= 3) {
			char impu[256];
			canon_impu(argv[2], impu, sizeof(impu));
			if (mm_atcf_policy_deny(impu) == SWITCH_STATUS_SUCCESS)
				stream->write_function(stream, "+OK denied\n");
			else
				stream->write_function(stream, "-ERR deny failed (redis down?)\n");
		} else if (!strcasecmp(argv[1], "allow") && argc >= 3) {
			char impu[256];
			canon_impu(argv[2], impu, sizeof(impu));
			if (mm_atcf_policy_allow(impu) == SWITCH_STATUS_SUCCESS)
				stream->write_function(stream, "+OK allowed\n");
			else
				stream->write_function(stream, "-ERR allow failed (redis down?)\n");
		} else if (!strcasecmp(argv[1], "list")) {
			mm_atcf_policy_list(stream);
		} else {
			stream->write_function(stream, "-ERR usage: atcf policy deny <impu> | allow <impu> | list\n");
		}
	} else {
		stream->write_function(stream, "-ERR usage: atcf status|anchors|reload|policy\n");
	}
	switch_safe_free(mydata);
	return SWITCH_STATUS_SUCCESS;
}

SWITCH_MODULE_LOAD_FUNCTION(mod_atcf_load)
{
	switch_application_interface_t *app_interface;
	switch_api_interface_t *api_interface;
	char err[256];

	*module_interface = switch_loadable_module_create_module_interface(pool, modname);

	mm_atcf_config_init(pool);
	if (mm_atcf_config_load(err, sizeof(err)) != SWITCH_STATUS_SUCCESS) {
		switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_ERROR, "atcf: config load failed: %s\n", err);
		return SWITCH_STATUS_GENERR;
	}

	{
		mm_atcf_settings_t st;
		mm_atcf_config_get(&st);
		mm_atcf_redis_init(pool, st.redis_host, st.redis_port);
		if (zstr(st.handover_acl))
			switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_WARNING,
			    "atcf: handover-acl not set -- ALL STN-SR handovers will be rejected (use \"any\" to opt out)\n");
		else if (!strcasecmp(st.handover_acl, "any"))
			switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_WARNING,
			    "atcf: handover-acl=any -- any source can trigger STN-SR call handover\n");
	}

	mm_atcf_anchor_init(pool);
	switch_event_bind("mod_atcf", SWITCH_EVENT_CHANNEL_HANGUP_COMPLETE, NULL, mm_atcf_anchor_on_hangup, NULL);
	switch_event_bind("mod_atcf", SWITCH_EVENT_CHANNEL_HOLD,   NULL, mm_atcf_anchor_on_hold, NULL);
	switch_event_bind("mod_atcf", SWITCH_EVENT_CHANNEL_UNHOLD, NULL, mm_atcf_anchor_on_hold, NULL);
	switch_event_bind("mod_atcf", SWITCH_EVENT_CHANNEL_PROGRESS,       NULL, mm_atcf_anchor_on_progress, NULL);
	switch_event_bind("mod_atcf", SWITCH_EVENT_CHANNEL_PROGRESS_MEDIA, NULL, mm_atcf_anchor_on_progress, NULL);

	SWITCH_ADD_APP(app_interface, "atcf_inbound", "ATCF inbound access-leg pipeline",
	               "Anchor the access leg and recognize SRVCC handover requests",
	               atcf_inbound_function, "", SAF_NONE);
	SWITCH_ADD_API(api_interface, "atcf", "ATCF/ATGW API", atcf_api_function,
	               "status|anchors|reload|policy deny <impu>|allow <impu>|list");

	switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_NOTICE, "atcf: module loaded\n");
	return SWITCH_STATUS_SUCCESS;
}

SWITCH_MODULE_SHUTDOWN_FUNCTION(mod_atcf_shutdown)
{
	switch_event_unbind_callback(mm_atcf_anchor_on_hangup);
	switch_event_unbind_callback(mm_atcf_anchor_on_hold);
	switch_event_unbind_callback(mm_atcf_anchor_on_progress);
	mm_atcf_anchor_shutdown();
	mm_atcf_redis_shutdown();
	return SWITCH_STATUS_SUCCESS;
}
