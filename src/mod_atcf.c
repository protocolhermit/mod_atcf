#include <switch.h>
#include <string.h>
#include "mm_atcf_config.h"
#include "mm_atcf_anchor.h"
#include "mm_atcf_util.h"
#include "mm_atcf_redis.h"
#include "mm_atcf_policy.h"

SWITCH_MODULE_LOAD_FUNCTION(mod_atcf_load);
SWITCH_MODULE_SHUTDOWN_FUNCTION(mod_atcf_shutdown);
SWITCH_MODULE_DEFINITION(mod_atcf, mod_atcf_load, mod_atcf_shutdown, NULL);

/* A raw "sip_P-Asserted-Identity" channel var carries the header verbatim, e.g.
 * "<sip:+911140445001@atcf.test>" — strip the enclosing "<...>" and any ";param"
 * suffix so downstream code (the impu correlation key, the origination dialstring's
 * {origination_caller_id_number=...} argument) gets a plain address, not a string
 * containing "<", ">", ":" in a shape that can corrupt dialstring parsing. Mirrors
 * mod_mmtel's mm_profile_canonicalize_impu (src/mm_profile.c), scoped down: no
 * lowercasing needed here since mm_atcf_stn_sr_match and hash-table lookups don't
 * require it. */
static void clean_identity(const char *raw, char *out, size_t len)
{
	char buf[256];
	char *p;
	switch_snprintf(buf, sizeof(buf), "%s", zstr(raw) ? "anonymous" : raw);
	if ((p = strchr(buf, '<'))) memmove(buf, p + 1, strlen(p + 1) + 1);
	if ((p = strchr(buf, '>'))) *p = '\0';
	if ((p = strchr(buf, ';'))) *p = '\0';
	switch_snprintf(out, len, "%s", buf);
}

static void pass_through(switch_core_session_t *session, const char *dest_num)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	mm_atcf_settings_t st;
	switch_call_cause_t cause;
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
		switch_channel_hangup(channel, SWITCH_CAUSE_NO_ROUTE_DESTINATION);
	}
}

SWITCH_STANDARD_APP(atcf_inbound_function)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	mm_atcf_settings_t st;
	const char *pai_raw, *dest_num;
	char pai[256], impu[256];

	mm_atcf_config_get(&st);

	pai_raw = switch_channel_get_variable(channel, "sip_P-Asserted-Identity");
	if (zstr(pai_raw)) pai_raw = switch_channel_get_variable(channel, "caller_id_number");
	clean_identity(pai_raw, pai, sizeof(pai));
	/* destination_number, not sip_req_uri: the latter is the FULL incoming Request-URI
	 * (user@host:port of THIS access leg), and appending a host:port to the gateway's
	 * dial-string destination makes FreeSWITCH target that embedded host:port instead
	 * of the gateway's own configured proxy -- looping the network leg straight back
	 * into this same access profile instead of reaching the network-gateway target. */
	dest_num = switch_channel_get_variable(channel, "destination_number");

	if (!st.enabled) {   /* pass-through: bridge to the network gateway, no anchor */
		pass_through(session, dest_num);
		return;
	}

	/* served IMPU: build "sip:user@domain" from the already-cleaned PAI — a stable
	 * correlation key. No number-analysis here; that stays mod_mmtel's job. */
	if (strchr(pai, '@'))
		switch_snprintf(impu, sizeof(impu), "%s%s", strncasecmp(pai, "sip:", 4) ? "sip:" : "", pai);
	else
		switch_snprintf(impu, sizeof(impu), "sip:%s@atcf.test", pai);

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
		if (matched) {
			if (mm_atcf_anchor_handover(session, impu, &xfer) != SWITCH_STATUS_SUCCESS)
				switch_channel_hangup(channel, SWITCH_CAUSE_NO_ROUTE_DESTINATION);
			return;
		}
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
		switch_call_cause_t cause;
		switch_core_session_t *peer = NULL;
		char dialstr[320];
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
			switch_channel_hangup(channel, SWITCH_CAUSE_NO_ROUTE_DESTINATION);
		}
	}
}

SWITCH_STANDARD_API(atcf_api_function)
{
	char *mydata, *argv[8] = { 0 };
	int argc;

	mydata = strdup(zstr(cmd) ? "status" : cmd);
	argc = switch_separate_string(mydata, ' ', argv, (sizeof(argv) / sizeof(argv[0])));

	if (!strcasecmp(argv[0], "status")) {
		mm_atcf_settings_t st;
		mm_atcf_config_get(&st);
		stream->write_function(stream,
		    "mod_atcf: up\nconfig: source=%s local-stn-sr=%s network-gateway=%s enabled=%s reverse-stn-sr=%s e-stn-sr=%s eatf=%s redis=%s\n",
		    mm_atcf_config_source(), st.local_stn_sr, st.network_gateway, st.enabled ? "true" : "false",
		    st.reverse_stn_sr, st.e_stn_sr, st.eatf ? "true" : "false",
		    mm_atcf_redis_configured() ? "on" : "off");
		stream->write_function(stream, "handovers: %u\nreverse_handovers: %u\nemerg_handovers: %u\nvsrvcc: %u\n",
		    mm_atcf_anchor_handover_count(), mm_atcf_anchor_reverse_count(), mm_atcf_anchor_emerg_count(),
		    mm_atcf_anchor_vsrvcc_count());
	} else if (!strcasecmp(argv[0], "anchors")) {
		mm_atcf_anchor_status(stream);
	} else if (!strcasecmp(argv[0], "reload")) {
		char err[256];
		if (mm_atcf_config_load(err, sizeof(err)) == SWITCH_STATUS_SUCCESS)
			stream->write_function(stream, "+OK reloaded\n");
		else
			stream->write_function(stream, "-ERR %s\n", err);
	} else if (!strcasecmp(argv[0], "policy") && argc >= 2) {
		if (!strcasecmp(argv[1], "deny") && argc >= 3) {
			if (mm_atcf_policy_deny(argv[2]) == SWITCH_STATUS_SUCCESS)
				stream->write_function(stream, "+OK denied\n");
			else
				stream->write_function(stream, "-ERR deny failed (redis down?)\n");
		} else if (!strcasecmp(argv[1], "allow") && argc >= 3) {
			if (mm_atcf_policy_allow(argv[2]) == SWITCH_STATUS_SUCCESS)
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
	               "status|anchors|reload");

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
