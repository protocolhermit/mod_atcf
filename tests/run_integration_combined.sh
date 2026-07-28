#!/bin/bash
# Combined ATCF + mod_mmtel sandbox: proves the real X-ATCF-Anchor header, stamped by the real
# mod_atcf binary, is honored by a real mod_mmtel binary -- not a mock of either side.
# Usage: run_integration_combined.sh [scenario ...]   (default: e2e_defer)
set -u
FS_CLI=/usr/local/freeswitch/bin/fs_cli
DIR="$(cd "$(dirname "$0")" && pwd)"
MM_DIR="$(cd "${MM_TESTS_DIR:-$DIR/../../mod_mmtel/tests}" && pwd)"
ATCF_LOG=/tmp/atcf_fs/log/freeswitch.log
MM_LOG=/tmp/mm_fs/log/freeswitch.log
VENV="${MM_VENV_DIR:-$MM_DIR/../../mod_diameter/tests/peer/venv}"
PASS=0; FAIL=0; PEER_PID=""; REDIS_PID=""

atcf_cli() { $FS_CLI -H 127.0.0.1 -P 8022 -p ClueCon -x "$1" 2>/dev/null; }
mm_cli()   { $FS_CLI -H 127.0.0.1 -P 8021 -p ClueCon -x "$1" 2>/dev/null; }

start_mm_redis() { redis-cli -p 6390 shutdown nosave 2>/dev/null; sleep 0.5
                    redis-server --port 6390 --save '' --appendonly no >/tmp/mm_fs/redis.log 2>&1 &
                    REDIS_PID=$!; sleep 1; }
stop_mm_redis()  { [ -n "$REDIS_PID" ] && kill "$REDIS_PID" 2>/dev/null; wait "$REDIS_PID" 2>/dev/null; REDIS_PID=""; }
start_mm_peer()  { pkill -f mmtel_peer.py 2>/dev/null; sleep 1
                    "$VENV/bin/python" "$MM_DIR/peer/mmtel_peer.py" normal >/tmp/mm_fs/peer.log 2>&1 &
                    PEER_PID=$!; sleep 2; }
stop_mm_peer()   { [ -n "$PEER_PID" ] && { kill "$PEER_PID" 2>/dev/null; sleep 2; kill -9 "$PEER_PID" 2>/dev/null; }
                    wait "$PEER_PID" 2>/dev/null; PEER_PID=""; }
start_mm_fs()    { mm_cli "fsctl shutdown now" >/dev/null 2>&1; rm -rf /tmp/mm_fs/log; local i
                    "$MM_DIR/fs_sandbox/start_fs.sh" >/dev/null 2>&1 &
                    for i in $(seq 1 30); do mm_cli "status" | grep -q UP && break; sleep 1; done
                    sleep 2; }
stop_mm_fs()     { mm_cli "fsctl shutdown now" >/dev/null 2>&1; sleep 2; }

start_atcf_fs() { atcf_cli "fsctl shutdown now" >/dev/null 2>&1; rm -rf /tmp/atcf_fs/log; local i
                   "$DIR/fs_sandbox/start_fs.sh" "$DIR/fs_sandbox_combined/conf" >/dev/null 2>&1 &
                   for i in $(seq 1 30); do atcf_cli "status" | grep -q UP && break; sleep 1; done
                   sleep 2; }
stop_atcf_fs()  { atcf_cli "fsctl shutdown now" >/dev/null 2>&1; sleep 2; }

start_all() { start_mm_redis; start_mm_peer; start_mm_fs; start_atcf_fs; }
stop_all()  { stop_atcf_fs; stop_mm_fs; stop_mm_peer; stop_mm_redis; }

run_uac() { # caller callee pause_ms scenario_file
	local csv="/tmp/atcf_fs/uac_e2e.csv"
	printf 'SEQUENTIAL\n%s;%s;%s\n' "$1" "$2" "$3" > "$csv"
	sipp 127.0.0.1:5180 -sf "$DIR/sipp/$4" -inf "$csv" \
		-m 1 -l 1 -timeout 60s -timeout_error -p 5161 -d "$3" >/dev/null 2>&1
}
run_stnsr() { # served_impu
	local csv="/tmp/atcf_fs/uac_e2e_stnsr.csv"
	printf 'SEQUENTIAL\n%s;;\n' "$1" > "$csv"
	sipp 127.0.0.1:5180 -sf "$DIR/sipp/uac_stnsr.xml" -inf "$csv" \
		-m 1 -l 1 -timeout 60s -p 5162 >/dev/null 2>&1
}
expect_log() { local f="$1" l="$2" msg="$3"
	if grep -qE -- "$l" "$f"; then PASS=$((PASS+1)); echo "PASS: $msg"
	else FAIL=$((FAIL+1)); echo "FAIL: $msg (missing: $l in $f)"; fi
}

scenario_e2e_defer() {
	start_all
	run_uac "+911140445099" "+911140445007" 3000 uac_e2e_call.xml
	expect_log "$ATCF_LOG" "MM_ATCF_ANCHOR register impu=sip:\+911140445099@ims.test" \
	           "the real ATCF anchored the access leg"
	expect_log "$MM_LOG" "MM_ATCF_DEFER impu=sip:\+911140445099@ims.test reason=srvcc-owned-by-atcf" \
	           "the real mod_mmtel deferred SRVCC anchor to the real ATCF"
	if grep -q "MM_ANCHOR mode=full impu=sip:+911140445099@ims.test" "$MM_LOG"; then
		FAIL=$((FAIL+1)); echo "FAIL: mod_mmtel double-anchored a real ATCF-anchored call"
	else
		PASS=$((PASS+1)); echo "PASS: mod_mmtel did not double-anchor"
	fi
	stop_all
}

scenario_e2e_handover() {
	start_all
	( run_uac "+911140445098" "+911140445007" 8000 uac_call.xml ) &
	local uac_bg=$!
	local i anchored=0
	for i in $(seq 1 20); do
		atcf_cli "atcf anchors" | grep -q "911140445098" && { anchored=1; break; }
		sleep 0.5
	done
	if [ "$anchored" -eq 1 ]; then PASS=$((PASS+1)); echo "PASS: ATCF anchored before handover"
	else FAIL=$((FAIL+1)); echo "FAIL: ATCF anchor never registered (race)"; fi
	# net-gw forwards every anchored call's initial INVITE to mod_mmtel (Task 1 is
	# unconditional), so MM_LOG legitimately contains this identity already from call
	# setup. What must NOT happen is new mod_mmtel traffic for the handover itself, so
	# baseline the log here and only inspect what run_stnsr appends.
	local mm_baseline
	mm_baseline=$(wc -l < "$MM_LOG" 2>/dev/null || echo 0)
	run_stnsr "+911140445098"
	expect_log "$ATCF_LOG" "MM_ATCF_HANDOVER swap impu=sip:\+911140445098@atcf.test" \
	           "ATCF handled the handover entirely locally"
	if tail -n "+$((mm_baseline + 1))" "$MM_LOG" | grep -q "911140445098"; then
		FAIL=$((FAIL+1)); echo "FAIL: mod_mmtel saw traffic for an ATCF-local handover"
	else
		PASS=$((PASS+1)); echo "PASS: mod_mmtel never saw the handover"
	fi
	atcf_cli "hupall NORMAL_CLEARING" >/dev/null 2>&1; sleep 1
	kill "$uac_bg" 2>/dev/null; wait "$uac_bg" 2>/dev/null
	stop_all
}

SCENARIOS="${*:-e2e_defer}"
for s in $SCENARIOS; do
	fn="scenario_$s"
	if declare -f "$fn" >/dev/null; then "$fn"; else echo "SKIP: unknown scenario $s"; fi
done
echo "----"
echo "PASS=$PASS FAIL=$FAIL"
[ "$FAIL" -eq 0 ]
