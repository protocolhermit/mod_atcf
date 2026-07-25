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
expect_log() { if grep -qE "$1" "$LOG"; then PASS=$((PASS+1)); echo "PASS: $2"; else FAIL=$((FAIL+1)); echo "FAIL: $2 (missing: $1)"; fi; }
expect_api() { local out; out=$(fscli "$1"); if echo "$out" | grep -qE "$2"; then PASS=$((PASS+1)); echo "PASS: $3";
               else FAIL=$((FAIL+1)); echo "FAIL: $3 (cmd: $1, got: $(echo "$out"|head -3))"; fi; }

scenario_load() {
	start_fs
	expect_api "atcf status" "mod_atcf: up" "module loads and answers status"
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
