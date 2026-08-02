#!/bin/bash
# One anchored call + one SRVCC handover under valgrind; fail if a loss record blames mod_atcf code.
set -u
DIR="$(cd "$(dirname "$0")" && pwd)"
VLOG=/tmp/atcf_fs/valgrind.log
FS_CLI=/usr/local/freeswitch/bin/fs_cli
fscli() { $FS_CLI -H 127.0.0.1 -P 8022 -p ClueCon -x "$1" 2>/dev/null; }

mkdir -p /tmp/atcf_fs/log /tmp/atcf_fs/db /tmp/atcf_fs/run

REDIS_PORT=6391
CONF="$DIR/fs_sandbox/conf/freeswitch.xml"
cp "$CONF" "$CONF.bak"
redis-cli -p $REDIS_PORT shutdown nosave 2>/dev/null; sleep 0.5
redis-server --port $REDIS_PORT --save '' --appendonly no >/tmp/atcf_fs/redis.log 2>&1 &
REDIS_PID=$!
sleep 1
sed -i '/<param name="eatf"/a\        <param name="redis-host" value="127.0.0.1"/>\n        <param name="redis-port" value="'"$REDIS_PORT"'"/>' "$CONF"

valgrind --leak-check=full --log-file="$VLOG" \
  /usr/local/freeswitch/bin/freeswitch -nf -nonat \
  -conf "$DIR/fs_sandbox/conf" -log /tmp/atcf_fs/log -db /tmp/atcf_fs/db -run /tmp/atcf_fs/run &
FS=$!
echo "Waiting for FreeSWITCH under valgrind (up to 120s)..."
for i in $(seq 1 60); do fscli "status" | grep -q UP && break; sleep 2; done
if ! fscli "status" | grep -q UP; then
	echo "FAIL: FreeSWITCH did not start under valgrind"
	kill $FS 2>/dev/null
	mv "$CONF.bak" "$CONF" 2>/dev/null
	redis-cli -p $REDIS_PORT shutdown nosave 2>/dev/null
	exit 1
fi
sleep 4

# 1. Plain anchored call
printf 'SEQUENTIAL\n+911140445001;+911140445007;3000\n' > /tmp/atcf_fs/uac.csv
sipp 127.0.0.1:5180 -sf "$DIR/sipp/uac_call.xml" -inf /tmp/atcf_fs/uac.csv \
	-m 1 -l 1 -timeout 60s -p 5161 >/dev/null 2>&1
sleep 3

# 2. SRVCC handover (anchor then swap)
printf 'SEQUENTIAL\n+911140445020;+911140445007;8000\n' > /tmp/atcf_fs/uac_srvcc.csv
sipp 127.0.0.1:5180 -sf "$DIR/sipp/uac_call.xml" -inf /tmp/atcf_fs/uac_srvcc.csv \
	-m 1 -l 1 -timeout 60s -p 5162 >/dev/null 2>&1 &
SRVCC_UAC=$!
for i in $(seq 1 20); do fscli "atcf anchors" | grep -q "911140445020" && break; sleep 0.5; done
printf 'SEQUENTIAL\n+911140445020;;\n' > /tmp/atcf_fs/uac_stnsr.csv
sipp 127.0.0.1:5180 -sf "$DIR/sipp/uac_stnsr.xml" -inf /tmp/atcf_fs/uac_stnsr.csv \
	-m 1 -l 1 -timeout 60s -p 5163 >/dev/null 2>&1
fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1
kill "$SRVCC_UAC" 2>/dev/null; wait "$SRVCC_UAC" 2>/dev/null
sleep 3

# 2b. Multi-session handover + retrieve
printf 'SEQUENTIAL\n+911140445030;+911140445007;9000\n' > /tmp/atcf_fs/uac_multi1.csv
sipp 127.0.0.1:5180 -sf "$DIR/sipp/uac_call.xml" -inf /tmp/atcf_fs/uac_multi1.csv \
	-m 1 -l 1 -timeout 60s -p 5165 >/dev/null 2>&1 &
MULTI1=$!
sleep 1
printf 'SEQUENTIAL\n+911140445030;+911140445009;9000\n' > /tmp/atcf_fs/uac_multi2.csv
sipp 127.0.0.1:5180 -sf "$DIR/sipp/uac_call.xml" -inf /tmp/atcf_fs/uac_multi2.csv \
	-m 1 -l 1 -timeout 60s -p 5166 >/dev/null 2>&1 &
MULTI2=$!
for i in $(seq 1 20); do fscli "atcf anchors" | grep -c 'slot[01] ' | grep -q '^2$' && break; sleep 0.5; done
NET0=$(fscli "atcf anchors" | sed -n 's/.*slot0 access=[^ ]* network=\([0-9a-f-]\{36\}\).*/\1/p' | head -1)
fscli "uuid_hold $NET0" >/dev/null 2>&1
sleep 1
# Run stnsr in the background and extract the CS leg UUID from the handover log while it's
# still in its pause() -- the CS leg dies shortly after that sipp process exits, so the
# retrieve trigger below must land before then (same timing tests/run_integration.sh's
# scenario_retrieve_multi requires, see its comment for why a synchronous sipp call here
# would race the leg's teardown and never actually fire the retrieve).
printf 'SEQUENTIAL\n+911140445030;;\n' > /tmp/atcf_fs/uac_stnsr_multi.csv
sipp 127.0.0.1:5180 -sf "$DIR/sipp/uac_stnsr.xml" -inf /tmp/atcf_fs/uac_stnsr_multi.csv \
	-m 1 -l 1 -timeout 60s -p 5167 >/dev/null 2>&1 &
STNSR_MULTI=$!
CSLEG=""
for i in $(seq 1 20); do
	CSLEG=$(grep "MM_ATCF_HANDOVER swap.*sessions=2" /tmp/atcf_fs/log/freeswitch.log 2>/dev/null | sed -n 's/.*new_access=\([0-9a-f-]\{36\}\).*/\1/p' | tail -1)
	[ -n "$CSLEG" ] && break
	sleep 0.5
done
if [ -n "$CSLEG" ]; then
	fscli "uuid_hold $CSLEG" >/dev/null 2>&1
	# Valgrind instrumentation slows FreeSWITCH's own event dispatch considerably -- the
	# plain (non-instrumented) integration test only needs 1s here, this needs much more.
	sleep 5
fi
# Confirm the retrieve branch actually ran -- without this, a broken trigger would still
# report "no leaks" while silently never exercising mm_atcf_anchor_on_hold's retrieve path.
if ! grep -q "MM_ATCF_RETRIEVE" /tmp/atcf_fs/log/freeswitch.log 2>/dev/null; then
	echo "FAIL: post-handover retrieve never fired during the valgrind exercise"
	kill "$STNSR_MULTI" "$MULTI1" "$MULTI2" 2>/dev/null
	fscli "unload mod_atcf"; sleep 2
	fscli "fsctl shutdown now"
	wait $FS
	mv "$CONF.bak" "$CONF" 2>/dev/null
	redis-cli -p $REDIS_PORT shutdown nosave 2>/dev/null
	exit 1
fi
wait "$STNSR_MULTI" 2>/dev/null
fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1
kill "$MULTI1" "$MULTI2" 2>/dev/null; wait "$MULTI1" "$MULTI2" 2>/dev/null
sleep 3

# 2c. Reverse SRVCC
printf 'SEQUENTIAL\n+911140445040;+911140445007;8000\n' > /tmp/atcf_fs/uac_reverse.csv
sipp 127.0.0.1:5180 -sf "$DIR/sipp/uac_call.xml" -inf /tmp/atcf_fs/uac_reverse.csv \
	-m 1 -l 1 -timeout 60s -p 5168 >/dev/null 2>&1 &
REVERSE_UAC=$!
for i in $(seq 1 20); do fscli "atcf anchors" | grep -q "911140445040" && break; sleep 0.5; done
printf 'SEQUENTIAL\n+911140445040;;\n' > /tmp/atcf_fs/uac_reverse_stnsr.csv
sipp 127.0.0.1:5180 -sf "$DIR/sipp/uac_reverse_stnsr.xml" -inf /tmp/atcf_fs/uac_reverse_stnsr.csv \
	-m 1 -l 1 -timeout 60s -p 5169 >/dev/null 2>&1
fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1
kill "$REVERSE_UAC" 2>/dev/null; wait "$REVERSE_UAC" 2>/dev/null
sleep 3

# 2d. Alerting-phase (handover before answer)
printf 'SEQUENTIAL\n+911140445041;+911140445050;8000\n' > /tmp/atcf_fs/uac_alerting.csv
sipp 127.0.0.1:5180 -sf "$DIR/sipp/uac_call.xml" -inf /tmp/atcf_fs/uac_alerting.csv \
	-m 1 -l 1 -timeout 60s -p 5170 >/dev/null 2>&1 &
ALERTING_UAC=$!
for i in $(seq 1 20); do
	grep -q "MM_ATCF_ANCHOR register impu=sip:+911140445041@atcf.test.*provisional=1" /tmp/atcf_fs/log/freeswitch.log 2>/dev/null && break
	sleep 0.5
done
printf 'SEQUENTIAL\n+911140445041;;\n' > /tmp/atcf_fs/uac_alerting_stnsr.csv
sipp 127.0.0.1:5180 -sf "$DIR/sipp/uac_stnsr.xml" -inf /tmp/atcf_fs/uac_alerting_stnsr.csv \
	-m 1 -l 1 -timeout 60s -p 5171 >/dev/null 2>&1
fscli "hupall NORMAL_CLEARING" >/dev/null 2>&1
kill "$ALERTING_UAC" 2>/dev/null; wait "$ALERTING_UAC" 2>/dev/null
sleep 3

# 3. Rejected handover (unknown IMPU) — exercises the 404 path
printf 'SEQUENTIAL\n+911140449999;;\n' > /tmp/atcf_fs/uac_stnsr2.csv
sipp 127.0.0.1:5180 -sf "$DIR/sipp/uac_stnsr.xml" -inf /tmp/atcf_fs/uac_stnsr2.csv \
	-m 1 -l 1 -timeout 60s -p 5164 >/dev/null 2>&1
sleep 2

# 4. SRVCC-eligibility policy: deny/allow cycle + one denied call under the leak gate.
# Own connection lifecycle (mm_atcf_redis.c's pool) needs its own check, matching every
# prior Redis-adding sub-project's gate extension in mod_mmtel.
fscli "atcf policy deny sip:+911140445070@atcf.test" >/dev/null
printf 'SEQUENTIAL\n+911140445070;+911140445007;2000\n' > /tmp/atcf_fs/uac_policy.csv
sipp 127.0.0.1:5180 -sf "$DIR/sipp/uac_call.xml" -inf /tmp/atcf_fs/uac_policy.csv \
	-m 1 -l 1 -timeout 60s -p 5172 >/dev/null 2>&1
fscli "atcf policy allow sip:+911140445070@atcf.test" >/dev/null
sleep 2

fscli "unload mod_atcf"; sleep 2
fscli "fsctl shutdown now"
wait $FS

mv "$CONF.bak" "$CONF" 2>/dev/null
redis-cli -p $REDIS_PORT shutdown nosave 2>/dev/null

OFFENDING=$(awk '
/are (definitely|indirectly) lost/ { inrec = 1; rec = $0; next }
inrec && /(at|by) 0x/ { rec = rec "\n" $0; next }
inrec { if (rec ~ /mm_atcf|mod_atcf/) print rec "\n"; inrec = 0; rec = "" }
END { if (inrec && rec ~ /mm_atcf|mod_atcf/) print rec }
' "$VLOG")
if [ -n "$OFFENDING" ]; then
	echo "FAIL: leaks traced to mod_atcf frames — see $VLOG"
	echo "$OFFENDING"
	exit 1
fi
echo "PASS: no mod_atcf leaks"
