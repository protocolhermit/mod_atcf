#!/bin/bash
# Integration suite for mod_atcf. Usage: run_integration.sh [scenario ...]
set -u
FS_CLI=/usr/local/freeswitch/bin/fs_cli
LOG=/tmp/atcf_fs/log/freeswitch.log
DIR="$(cd "$(dirname "$0")" && pwd)"
PASS=0; FAIL=0

fscli() { $FS_CLI -H 127.0.0.1 -P 8022 -p ClueCon -x "$1" 2>/dev/null; }
start_fs() { fscli "fsctl shutdown now" >/dev/null 2>&1; rm -rf /tmp/atcf_fs/log; local i
             "$DIR/fs_sandbox/start_fs.sh" "${1:-}"
             for i in $(seq 1 30); do fscli "status" | grep -q UP && break; sleep 1; done
             sleep 2; }
stop_fs()  { fscli "fsctl shutdown now" >/dev/null 2>&1; sleep 2; }

REDIS_PORT=6391
start_redis() { redis-cli -p $REDIS_PORT shutdown nosave 2>/dev/null; sleep 0.5; redis-server --port $REDIS_PORT --save '' --appendonly no >/tmp/atcf_fs/redis.log 2>&1 & REDIS_PID=$!; sleep 1; }
stop_redis()  { redis-cli -p $REDIS_PORT shutdown nosave 2>/dev/null; sleep 0.5; }

run_uac() { # caller callee pause_ms [scenario] [localport] [dport]
	local scen="${4:-uac_call.xml}"
	local lp="${5:-5161}"
	local dport="${6:-5180}"
	local csv="/tmp/atcf_fs/uac_${lp}.csv"
	printf 'SEQUENTIAL\n%s;%s;%s\n' "$1" "$2" "$3" > "$csv"
	sipp 127.0.0.1:$dport -sf "$DIR/sipp/$scen" -inf "$csv" \
		-m 1 -l 1 -timeout 60s -timeout_error -p "$lp" -d "$3" >/dev/null 2>&1
}
expect_rc()  { if [ "$1" -eq 0 ]; then PASS=$((PASS+1)); echo "PASS: $2"; else FAIL=$((FAIL+1)); echo "FAIL: $2 (sipp rc=$1)"; fi; }
expect_log() { if grep -qE -- "$1" "$LOG"; then PASS=$((PASS+1)); echo "PASS: $2"; else FAIL=$((FAIL+1)); echo "FAIL: $2 (missing: $1)"; fi; }
expect_api() { local out; out=$(fscli "$1"); if echo "$out" | grep -qE -- "$2"; then PASS=$((PASS+1)); echo "PASS: $3";
               else FAIL=$((FAIL+1)); echo "FAIL: $3 (cmd: $1, got: $(echo "$out"|head -3))"; fi; }

scenario_load() {
	start_fs
	expect_api "atcf status" "mod_atcf: up" "module loads and answers status"
	stop_fs
}

scenario_config() {
	local F="$DIR/fs_sandbox/conf/freeswitch.xml"
	start_fs
	expect_api "atcf status" "config: source=xml local-stn-sr=sip:\+99ATCFSR@atcf.test network-gateway=net-gw enabled=true reverse-stn-sr=sip:\+99ATCFRSR@atcf.test e-stn-sr=sip:\+99ATCFESR@atcf.test eatf=true" \
	           "settings parsed from xml, including reverse/e-stn-sr/eatf"
	expect_api "atcf reload" "\+OK reloaded" "reload with good config"
	cp "$F" "$F.bak"
	sed -i 's/local-stn-sr" value="[^"]*"/local-stn-sr" value=""/' "$F"
	fscli "reloadxml" >/dev/null   # re-parse the on-disk XML into FreeSWITCH's cached tree first;
	                               # switch_xml_open_cfg reads that cache, not the file, on its own
	expect_api "atcf reload" "-ERR local-stn-sr is required" "reload rejects missing local-stn-sr"
	expect_api "atcf status" "local-stn-sr=sip:\+99ATCFSR" "old config kept after rejected reload"
	mv "$F.bak" "$F"
	fscli "reloadxml" >/dev/null   # restore the cache to the good on-disk config before stop_fs
	stop_fs
}

scenario_anchor() {
	start_fs
	run_uac "+911140445001" "+911140445007" 3000
	expect_log "MM_ATCF_ANCHOR register impu=sip:\+911140445001@atcf.test" "call anchored with real media"
	expect_log "ATCF_FWD_HDR X-ATCF-Anchor=true" "forwarded leg carries the mutual-exclusion header"
	stop_fs
}

run_stnsr() { # served_impu [localport] [scenario] [timeout]
	local lp="${2:-5162}"
	local scen="${3:-uac_stnsr.xml}"
	local to="${4:-60s}"
	local csv="/tmp/atcf_fs/uac_${lp}.csv"
	printf 'SEQUENTIAL\n%s;;\n' "$1" > "$csv"
	sipp 127.0.0.1:5180 -sf "$DIR/sipp/$scen" -inf "$csv" \
		-m 1 -l 1 -timeout "$to" -p "$lp" >/dev/null 2>&1
}

scenario_handover() {
	start_fs
	( run_uac "+911140445020" "+911140445007" 8000 ) &
	local uac_bg=$!
	local i anchored=0
	for i in $(seq 1 20); do
		fscli "atcf anchors" | grep -q "911140445020" && { anchored=1; break; }
		sleep 0.5
	done
	if [ "$anchored" -eq 1 ]; then PASS=$((PASS+1)); echo "PASS: anchored call registered before handover";
	else FAIL=$((FAIL+1)); echo "FAIL: anchor never registered (race)"; fi
	run_stnsr "+911140445020"
	expect_log "MM_ATCF_HANDOVER swap impu=sip:\+911140445020@atcf.test" "handover leg swap executed"
	expect_api "atcf status" "handovers: 1" "handover counter increments"
	expect_api "atcf anchors" "anchors: 1" "anchor entry survives the swap intact"
	# Design §6: a repeat handover INVITE for an IMPU already handed over must be a
	# no-op, not a second swap (which would tear down the CS leg the first one just
	# installed). Short timeout: we only need the log line, not a SIP-level response.
	run_stnsr "+911140445020" 5162 "uac_stnsr.xml" 3s
	expect_log "MM_ATCF_HANDOVER noop reason=already-handed-over impu=sip:\+911140445020@atcf.test" \
	           "repeat handover for already-handed-over impu is idempotent"
	expect_api "atcf status" "handovers: 1" "handover counter does not double-count the no-op"
	expect_log "MM_ATCF_HANDOVER swap impu=sip:\+911140445020@atcf\.test.*dir=ps2cs" \
	           "forward handover swap log line carries dir=ps2cs"
	fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1; sleep 1
	kill "$uac_bg" 2>/dev/null; wait "$uac_bg" 2>/dev/null
	stop_fs
}

scenario_handover_unknown() {
	start_fs
	run_stnsr "+911140449999" 5162 "uac_stnsr_unknown.xml"
	expect_log "MM_ATCF_HANDOVER reject reason=no-anchor impu=sip:\+911140449999@atcf.test" \
	           "handover to unanchored IMPU rejected"
	stop_fs
}

scenario_handover_race() {
	start_fs
	( run_uac "+911140445021" "+911140445007" 2000 ) &
	local uac_bg=$!
	local i anchored=0
	for i in $(seq 1 20); do
		fscli "atcf anchors" | grep -q "911140445021" && { anchored=1; break; }
		sleep 0.5
	done
	if [ "$anchored" -eq 1 ]; then PASS=$((PASS+1)); echo "PASS: anchored call registered before race";
	else FAIL=$((FAIL+1)); echo "FAIL: anchor never registered (race setup)"; fi
	wait "$uac_bg" 2>/dev/null
	# Same sandbox-loopback limitation mod_mmtel's own HANDOFF.md documents: a UAC BYE
	# does not propagate across this on-box bridge, so the anchored call stays up after
	# sipp exits. Force a genuine hangup (as mod_mmtel's own tests do) so
	# CHANNEL_HANGUP_COMPLETE actually fires and evicts the anchor entry.
	fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1
	sleep 1                      # let CHANNEL_HANGUP_COMPLETE evict the anchor entry
	run_stnsr "+911140445021"
	expect_log "MM_ATCF_HANDOVER reject reason=no-anchor impu=sip:\+911140445021@atcf.test" \
	           "handover after call already ended rejected, no zombie swap"
	stop_fs
}

scenario_disabled() {
	local F="$DIR/fs_sandbox/conf/freeswitch.xml"
	cp "$F" "$F.bak"
	sed -i 's/enabled" value="true"/enabled" value="false"/' "$F"
	start_fs
	run_uac "+911140445022" "+911140445007" 2000
	# Not expect_rc: sipp's own exit code is unreliable in this sandbox (a benign
	# "Failed to delete FD from epoll" teardown error flips it to 1 even on calls
	# that complete correctly, as seen in scenario_anchor/scenario_handover's own
	# sipp runs). Check FreeSWITCH's own log for the generic origination-succeeded
	# line instead -- a real signal, independent of sipp's flaky exit status.
	expect_log "Originate Resulted in Success" "disabled ATCF completes a plain pass-through call"
	if grep -q "MM_ATCF_ANCHOR register impu=sip:+911140445022" "$LOG"; then
		FAIL=$((FAIL+1)); echo "FAIL: disabled ATCF must not anchor";
	else
		PASS=$((PASS+1)); echo "PASS: disabled ATCF does not anchor";
	fi
	stop_fs
	mv "$F.bak" "$F"
}

scenario_multi_slot() {
	start_fs
	run_uac "+911140445020" "+911140445007" 9000 uac_call.xml 5165 &
	local c1=$!
	sleep 1
	run_uac "+911140445020" "+911140445009" 9000 uac_call.xml 5166 &
	local c2=$!
	local i two=0
	for i in $(seq 1 20); do
		[ "$(fscli "atcf anchors" | grep -c 'slot[01] ')" -ge 2 ] && { two=1; break; }
		sleep 0.5
	done
	if [ "$two" -eq 1 ]; then PASS=$((PASS+1)); echo "PASS: two anchored slots for one impu";
	else FAIL=$((FAIL+1)); echo "FAIL: two slots never registered"; fi
	expect_api "atcf anchors" "anchors: 2" "anchor count reflects two occupied slots"
	fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1; sleep 1
	kill "$c1" "$c2" 2>/dev/null; wait "$c1" "$c2" 2>/dev/null
	stop_fs
}

scenario_handover_multi() {
	start_fs
	run_uac "+911140445020" "+911140445007" 9000 uac_call.xml 5165 &
	local c1=$!
	sleep 1
	run_uac "+911140445020" "+911140445009" 9000 uac_call.xml 5166 &
	local c2=$!
	local i two=0
	for i in $(seq 1 20); do
		[ "$(fscli "atcf anchors" | grep -c 'slot[01] ')" -ge 2 ] && { two=1; break; }
		sleep 0.5
	done
	if [ "$two" -eq 1 ]; then PASS=$((PASS+1)); echo "PASS: two anchored slots before handover";
	else FAIL=$((FAIL+1)); echo "FAIL: two slots never registered"; fi
	run_stnsr "+911140445020"
	expect_log "MM_ATCF_HANDOVER swap impu=sip:\+911140445020@atcf\.test.*sessions=2" \
	           "two-session handover swaps the active call"
	expect_log "MM_ATCF_HANDOVER held-anchor impu=sip:\+911140445020@atcf\.test.*parked=1" \
	           "held call re-anchored, network leg parked"
	expect_api "atcf anchors" "anchors: 2" "both slots survive the swap, sharing the new CS leg"
	fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1; sleep 1
	kill "$c1" "$c2" 2>/dev/null; wait "$c1" "$c2" 2>/dev/null
	stop_fs
}

scenario_multi_hold() {
	start_fs
	run_uac "+911140445020" "+911140445007" 9000 uac_call.xml 5165 &
	local c1=$!
	sleep 1
	run_uac "+911140445020" "+911140445009" 9000 uac_call.xml 5166 &
	local c2=$!
	local i two=0
	for i in $(seq 1 20); do
		[ "$(fscli "atcf anchors" | grep -c 'slot[01] ')" -ge 2 ] && { two=1; break; }
		sleep 0.5
	done
	if [ "$two" -eq 1 ]; then PASS=$((PASS+1)); echo "PASS: two anchored slots before hold";
	else FAIL=$((FAIL+1)); echo "FAIL: two slots never registered"; fi
	# Hold via the network (isc-facing) leg, not the sipp-facing access leg: uuid_hold on the
	# access leg triggers a re-INVITE sipp rejects, tearing the call down (same gotcha
	# mod_mmtel's own multi-session test documents — project memory mmtel-srvcc-test-harness).
	local net0
	net0=$(fscli "atcf anchors" | sed -n 's/.*slot0 access=[^ ]* network=\([0-9a-f-]\{36\}\).*/\1/p' | head -1)
	fscli "uuid_hold $net0" >/dev/null 2>&1; sleep 1
	expect_log "MM_ATCF_ANCHOR hold impu=sip:\+911140445020@atcf\.test slot0 held=1" "hold event flips slot0 to held"
	expect_api "atcf anchors" "held=1" "held slot shown in anchors"
	fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1; sleep 1
	kill "$c1" "$c2" 2>/dev/null; wait "$c1" "$c2" 2>/dev/null
	stop_fs
}

scenario_retrieve_multi() {
	start_fs
	run_uac "+911140445020" "+911140445007" 9000 uac_call.xml 5165 &
	local c1=$!
	sleep 1
	run_uac "+911140445020" "+911140445009" 9000 uac_call.xml 5166 &
	local c2=$!
	local i two=0
	for i in $(seq 1 20); do
		[ "$(fscli "atcf anchors" | grep -c 'slot[01] ')" -ge 2 ] && { two=1; break; }
		sleep 0.5
	done
	if [ "$two" -eq 1 ]; then PASS=$((PASS+1)); echo "PASS: two anchored slots before retrieve test";
	else FAIL=$((FAIL+1)); echo "FAIL: two slots never registered"; fi
	local net0
	net0=$(fscli "atcf anchors" | sed -n 's/.*slot0 access=[^ ]* network=\([0-9a-f-]\{36\}\).*/\1/p' | head -1)
	fscli "uuid_hold $net0" >/dev/null 2>&1; sleep 1
	# Run stnsr in the background so we can send retrieve during its pause()
	run_stnsr "+911140445020" &
	local stnsr_bg=$!
	# Wait for handover to complete and extract CS leg UUID while stnsr is still pausing
	local csleg
	for i in $(seq 1 20); do
		csleg=$(grep "MM_ATCF_HANDOVER swap.*sessions=2" "$LOG" 2>/dev/null | sed -n 's/.*new_access=\([0-9a-f-]\{36\}\).*/\1/p' | tail -1)
		[ -n "$csleg" ] && break
		sleep 0.5
	done
	if [ -z "$csleg" ]; then
		FAIL=$((FAIL+1)); echo "FAIL: could not extract CS leg UUID from handover log"
		kill "$stnsr_bg" 2>/dev/null; wait "$stnsr_bg" 2>/dev/null
		fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1; sleep 1
		kill "$c1" "$c2" 2>/dev/null; wait "$c1" "$c2" 2>/dev/null
		stop_fs
		return
	fi
	expect_log "MM_ATCF_HANDOVER swap impu=sip:\+911140445020@atcf\.test.*sessions=2" \
	           "two-session handover completes before retrieve"
	# There is no "uuid_unhold" API in this FreeSWITCH build (confirmed: it errors with
	# "Command not found") and raw ESL sendevent injection does not reach switch_event_bind
	# callbacks in this sandbox (confirmed via a control test against the already-working
	# CHANNEL_HANGUP_COMPLETE handler -- the event is accepted at the protocol level but never
	# dispatched). uuid_hold is a real toggle: calling it once on the shared CS leg fires a
	# genuine CHANNEL_UNHOLD (not HOLD) here, because the leg inherits a held-like state from
	# the handover's own bridge/park operations -- verified empirically to be deterministic.
	fscli "uuid_hold $csleg" >/dev/null 2>&1
	sleep 1
	wait "$stnsr_bg" 2>/dev/null
	expect_log "MM_ATCF_RETRIEVE impu=sip:\+911140445020@atcf\.test" \
	           "post-handover retrieve re-bridges the parked network leg"
	fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1; sleep 1
	kill "$c1" "$c2" 2>/dev/null; wait "$c1" "$c2" 2>/dev/null
	stop_fs
}

scenario_multi_cap() {
	start_fs
	run_uac "+911140445020" "+911140445007" 9000 uac_call.xml 5165 &
	local c1=$!
	sleep 1
	run_uac "+911140445020" "+911140445009" 9000 uac_call.xml 5166 &
	local c2=$!
	local i two=0
	for i in $(seq 1 20); do
		[ "$(fscli "atcf anchors" | grep -c 'slot[01] ')" -ge 2 ] && { two=1; break; }
		sleep 0.5
	done
	if [ "$two" -eq 1 ]; then PASS=$((PASS+1)); echo "PASS: two anchored slots before third call";
	else FAIL=$((FAIL+1)); echo "FAIL: two slots never registered"; fi
	run_uac "+911140445020" "+911140445011" 3000 uac_call.xml 5167
	expect_log "MM_ATCF_ANCHOR cap impu=sip:\+911140445020@atcf\.test dropping-oldest" \
	           "third concurrent session logs the two-slot cap"
	expect_api "atcf anchors" "anchors: 2" "still exactly two occupied slots after cap"
	fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1; sleep 1
	kill "$c1" "$c2" 2>/dev/null; wait "$c1" "$c2" 2>/dev/null
	stop_fs
}

scenario_reverse() {
	start_fs
	( run_uac "+911140445040" "+911140445007" 8000 ) &
	local uac_bg=$!
	local i anchored=0
	for i in $(seq 1 20); do
		fscli "atcf anchors" | grep -q "911140445040" && { anchored=1; break; }
		sleep 0.5
	done
	if [ "$anchored" -eq 1 ]; then PASS=$((PASS+1)); echo "PASS: anchored call registered before reverse handover";
	else FAIL=$((FAIL+1)); echo "FAIL: anchor never registered (race)"; fi
	run_stnsr "+911140445040" 5162 "uac_reverse_stnsr.xml"
	expect_log "MM_ATCF_HANDOVER swap impu=sip:\+911140445040@atcf\.test.*dir=cs2ps" \
	           "reverse handover swap log line carries dir=cs2ps"
	expect_api "atcf status" "reverse_handovers: 1" "reverse handover counter increments"
	expect_api "atcf anchors" "anchors: 1" "anchor entry survives the reverse swap intact"
	fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1; sleep 1
	kill "$uac_bg" 2>/dev/null; wait "$uac_bg" 2>/dev/null
	stop_fs
}

scenario_alerting() {
	start_fs
	run_uac "+911140445041" "+911140445050" 8000 uac_call.xml 5165 &
	local c1=$!
	local i prov=0
	for i in $(seq 1 20); do
		grep -qE "MM_ATCF_ANCHOR register impu=sip:\+911140445041@atcf\.test.*provisional=1" "$LOG" && { prov=1; break; }
		sleep 0.5
	done
	if [ "$prov" -eq 1 ]; then PASS=$((PASS+1)); echo "PASS: provisional slot registered while ringing";
	else FAIL=$((FAIL+1)); echo "FAIL: no provisional registration seen before answer"; fi
	run_stnsr "+911140445041"
	expect_log "MM_ATCF_HANDOVER swap impu=sip:\+911140445041@atcf\.test" \
	           "alerting-phase handover swap executed before answer"
	fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1; sleep 1
	kill "$c1" 2>/dev/null; wait "$c1" 2>/dev/null
	stop_fs
}

scenario_vsrvcc() {
	start_fs
	( run_uac "+911140445042" "+911140445007" 8000 uac_call_video.xml ) &
	local uac_bg=$!
	local i anchored=0
	for i in $(seq 1 20); do
		fscli "atcf anchors" | grep -q "911140445042" && { anchored=1; break; }
		sleep 0.5
	done
	if [ "$anchored" -eq 1 ]; then PASS=$((PASS+1)); echo "PASS: anchored video call registered before handover";
	else FAIL=$((FAIL+1)); echo "FAIL: anchor never registered (race)"; fi
	run_stnsr "+911140445042"
	expect_log "MM_ATCF_HANDOVER swap impu=sip:\+911140445042@atcf\.test" "vSRVCC handover swap executed"
	fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1; sleep 1
	kill "$uac_bg" 2>/dev/null; wait "$uac_bg" 2>/dev/null
	stop_fs
}

scenario_emergency() {
	start_fs
	( run_uac "+911140445043" "+911140445007" 8000 ) &
	local uac_bg=$!
	local i anchored=0
	for i in $(seq 1 20); do
		fscli "atcf anchors" | grep -q "911140445043" && { anchored=1; break; }
		sleep 0.5
	done
	if [ "$anchored" -eq 1 ]; then PASS=$((PASS+1)); echo "PASS: anchored call registered before emergency handover";
	else FAIL=$((FAIL+1)); echo "FAIL: anchor never registered (race)"; fi
	run_stnsr "+911140445043" 5162 "uac_estnsr.xml"
	expect_log "MM_ATCF_HANDOVER swap impu=sip:\+911140445043@atcf\.test.*dir=ps2cs eatf=1" \
	           "emergency handover swap log line carries eatf=1"
	expect_api "atcf status" "emerg_handovers: 1" "emergency handover counter increments"
	fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1; sleep 1
	kill "$uac_bg" 2>/dev/null; wait "$uac_bg" 2>/dev/null
	stop_fs
}

scenario_emergency_disabled() {
	local F="$DIR/fs_sandbox/conf/freeswitch.xml"
	cp "$F" "$F.bak"
	sed -i 's/eatf" value="true"/eatf" value="false"/' "$F"
	start_fs
	( run_uac "+911140445044" "+911140445007" 8000 ) &
	local uac_bg=$!
	local i anchored=0
	for i in $(seq 1 20); do
		fscli "atcf anchors" | grep -q "911140445044" && { anchored=1; break; }
		sleep 0.5
	done
	if [ "$anchored" -eq 1 ]; then PASS=$((PASS+1)); echo "PASS: anchored call registered before disabled-eatf attempt";
	else FAIL=$((FAIL+1)); echo "FAIL: anchor never registered (race)"; fi
	run_stnsr "+911140445044" 5162 "uac_estnsr.xml"
	if grep -q "MM_ATCF_HANDOVER swap impu=sip:\+911140445044@atcf\.test" "$LOG"; then
		FAIL=$((FAIL+1)); echo "FAIL: e-stn-sr triggered a handover with eatf=false";
	else
		PASS=$((PASS+1)); echo "PASS: e-stn-sr falls through to normal routing when eatf=false";
	fi
	fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1; sleep 1
	kill "$uac_bg" 2>/dev/null; wait "$uac_bg" 2>/dev/null
	stop_fs
	mv "$F.bak" "$F"
}

scenario_redis_status() {
	start_fs
	expect_api "atcf status" "redis=off" "redis reported off with no redis-host configured"
	stop_fs
	local F="$DIR/fs_sandbox/conf/freeswitch.xml"
	cp "$F" "$F.bak"
	sed -i '/<param name="eatf"/a\        <param name="redis-host" value="127.0.0.1"/>\n        <param name="redis-port" value="'"$REDIS_PORT"'"/>' "$F"
	start_fs
	expect_api "atcf status" "redis=on" "redis reported on once redis-host is configured"
	stop_fs
	mv "$F.bak" "$F"
}

scenario_policy_admin() {
	local F="$DIR/fs_sandbox/conf/freeswitch.xml"
	cp "$F" "$F.bak"
	sed -i '/<param name="eatf"/a\        <param name="redis-host" value="127.0.0.1"/>\n        <param name="redis-port" value="'"$REDIS_PORT"'"/>' "$F"
	start_redis
	start_fs
	expect_api "atcf policy deny sip:+911140445060@atcf.test" "\+OK denied" "deny adds a subscriber to the denylist"
	expect_api "atcf policy list" "policy impu=sip:\+911140445060@atcf\.test denied" "list shows the denied subscriber"
	expect_api "atcf policy allow sip:+911140445060@atcf.test" "\+OK allowed" "allow removes a subscriber from the denylist"
	expect_api "atcf policy list" "policy: 0 denied" "list is empty after allow"
	stop_fs
	stop_redis
	mv "$F.bak" "$F"
}

scenario_policy_deny() {
	local F="$DIR/fs_sandbox/conf/freeswitch.xml"
	cp "$F" "$F.bak"
	sed -i '/<param name="eatf"/a\        <param name="redis-host" value="127.0.0.1"/>\n        <param name="redis-port" value="'"$REDIS_PORT"'"/>' "$F"
	start_redis
	start_fs
	fscli "atcf policy deny sip:+911140445061@atcf.test" >/dev/null
	run_uac "+911140445061" "+911140445007" 2000
	expect_log "MM_ATCF_POLICY deny impu=sip:\+911140445061@atcf\.test reason=denylist" \
	           "denied subscriber's call hits the policy gate"
	if grep -q "MM_ATCF_ANCHOR register impu=sip:+911140445061@atcf.test" "$LOG"; then
		FAIL=$((FAIL+1)); echo "FAIL: denied subscriber must not be anchored";
	else
		PASS=$((PASS+1)); echo "PASS: denied subscriber is not anchored";
	fi
	expect_log "Originate Resulted in Success" "denied subscriber still completes a plain pass-through call"
	stop_fs
	stop_redis
	mv "$F.bak" "$F"
}

scenario_policy_allow() {
	local F="$DIR/fs_sandbox/conf/freeswitch.xml"
	cp "$F" "$F.bak"
	sed -i '/<param name="eatf"/a\        <param name="redis-host" value="127.0.0.1"/>\n        <param name="redis-port" value="'"$REDIS_PORT"'"/>' "$F"
	start_redis
	start_fs
	fscli "atcf policy deny sip:+911140445062@atcf.test" >/dev/null
	fscli "atcf policy allow sip:+911140445062@atcf.test" >/dev/null
	run_uac "+911140445062" "+911140445007" 2000
	expect_log "MM_ATCF_ANCHOR register impu=sip:\+911140445062@atcf\.test" \
	           "allowed subscriber anchors normally again"
	stop_fs
	stop_redis
	mv "$F.bak" "$F"
}

scenario_policy_redis_down() {
	local F="$DIR/fs_sandbox/conf/freeswitch.xml"
	cp "$F" "$F.bak"
	sed -i '/<param name="eatf"/a\        <param name="redis-host" value="127.0.0.1"/>\n        <param name="redis-port" value="'"$REDIS_PORT"'"/>' "$F"
	stop_redis   # ensure nothing is listening on REDIS_PORT -- redis-host is configured but unreachable
	start_fs
	run_uac "+911140445063" "+911140445007" 2000
	expect_log "MM_ATCF_ANCHOR register impu=sip:\+911140445063@atcf\.test" \
	           "redis unreachable: fail-open still anchors the call"
	expect_api "atcf policy deny sip:+911140445063@atcf.test" "-ERR deny failed" \
	           "admin deny call reports an error (not a silent no-op) when redis is unreachable"
	stop_fs
	mv "$F.bak" "$F"
}

scenario_policy_handover_denied() {
	local F="$DIR/fs_sandbox/conf/freeswitch.xml"
	cp "$F" "$F.bak"
	sed -i '/<param name="eatf"/a\        <param name="redis-host" value="127.0.0.1"/>\n        <param name="redis-port" value="'"$REDIS_PORT"'"/>' "$F"
	start_redis
	start_fs
	fscli "atcf policy deny sip:+911140445064@atcf.test" >/dev/null
	( run_uac "+911140445064" "+911140445007" 8000 ) &
	local uac_bg=$!
	sleep 2
	run_stnsr "+911140445064"
	expect_log "MM_ATCF_HANDOVER reject reason=no-anchor impu=sip:\+911140445064@atcf\.test" \
	           "denied subscriber's handover attempt gets the existing no-anchor rejection"
	fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1; sleep 1
	kill "$uac_bg" 2>/dev/null; wait "$uac_bg" 2>/dev/null
	stop_fs
	stop_redis
	mv "$F.bak" "$F"
}

# handover-acl: $1 = ACL list name, $2 = impu digits, $3 = expected log regex, $4 = label
_acl_case() {
	local F="$DIR/fs_sandbox/conf/freeswitch.xml"
	cp "$F" "$F.bak"
	sed -i '/<param name="eatf"/a\        <param name="handover-acl" value="'"$1"'"/>' "$F"
	sed -i '0,/<\/section>/s##<configuration name="acl.conf"><network-lists><list name="trusted" default="deny"><node type="allow" cidr="127.0.0.1/32"/></list></network-lists></configuration>\n  </section>#' "$F"
	start_fs
	( run_uac "$2" "+911140445007" 8000 ) &
	local uac_bg=$!
	local i
	for i in $(seq 1 20); do fscli "atcf anchors" | grep -q "$2" && break; sleep 0.5; done
	run_stnsr "$2" 5162 "uac_stnsr.xml" 5s
	expect_log "$3" "$4"
	fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1; sleep 1
	kill "$uac_bg" 2>/dev/null; wait "$uac_bg" 2>/dev/null
	stop_fs
	mv "$F.bak" "$F"
}

scenario_acl_reject() {
	_acl_case "nope" "+911140445070" \
	  "MM_ATCF_HANDOVER reject reason=untrusted-source impu=sip:\+911140445070@atcf\.test" \
	  "handover from a source outside handover-acl is rejected"
}

scenario_acl_accept() {
	_acl_case "trusted" "+911140445071" \
	  "MM_ATCF_HANDOVER swap impu=sip:\+911140445071@atcf\.test" \
	  "handover from a source inside handover-acl proceeds"
}

scenario_unsafe_dest() {
	start_fs
	run_uac "+911140445072" "1000,sofia/gateway/net-gw/9" 2000
	expect_log "MM_ATCF_REJECT unsafe destination_number" "comma-bearing destination_number rejected before originate"
	if grep -q "MM_ATCF_ANCHOR register impu=sip:+911140445072" "$LOG"; then
		FAIL=$((FAIL+1)); echo "FAIL: unsafe destination must not anchor";
	else
		PASS=$((PASS+1)); echo "PASS: unsafe destination not anchored";
	fi
	stop_fs
}

scenario_anonymous() {
	start_fs
	run_uac "anonymous" "+911140445007" 3000
	expect_log "MM_ATCF_ANCHOR skip reason=anonymous-identity" "anonymous caller is passed through"
	if grep -q "MM_ATCF_ANCHOR register impu=sip:anonymous" "$LOG"; then
		FAIL=$((FAIL+1)); echo "FAIL: anonymous caller must not anchor";
	else
		PASS=$((PASS+1)); echo "PASS: anonymous caller not anchored";
	fi
	run_stnsr "anonymous" 5162 "uac_stnsr.xml" 3s
	expect_log "MM_ATCF_HANDOVER reject reason=anonymous-identity" "anonymous STN-SR handover rejected"
	stop_fs
}

SCENARIOS="${*:-load}"
for s in $SCENARIOS; do
	fn="scenario_$s"
	if declare -f "$fn" >/dev/null; then "$fn"; else echo "SKIP: unknown scenario $s"; fi
done
echo "----"
echo "PASS=$PASS FAIL=$FAIL"
[ "$FAIL" -eq 0 ]
