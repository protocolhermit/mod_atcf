# mod_atcf

FreeSWITCH module implementing the ATCF (Access Transfer Control Function) and ATGW (Access
Transfer Gateway) from TS 23.216 / 23.237 — anchors a served UE's access leg in the serving
network and switches it from PS to CS at SRVCC handover, without the home SCC AS being involved.

Design: `docs/superpowers/specs/2026-07-25-mod-atcf-design.md`.
Sibling module: `mod_mmtel` (home-network SCC AS) — this module is self-contained and does not
interoperate with it live (see design spec §1, §8).

## Config (`atcf.conf`)

```xml
<configuration name="atcf.conf" description="ATCF/ATGW">
  <settings>
    <param name="local-stn-sr" value="sip:+99ATCFSR@atcf.test"/>
    <param name="network-gateway" value="net-gw"/>
    <param name="enabled" value="true"/>
    <param name="reverse-stn-sr" value="sip:+99ATCFRSR@atcf.test"/>
    <param name="e-stn-sr" value="sip:+99ATCFESR@atcf.test"/>
    <param name="eatf" value="true"/>
  </settings>
</configuration>
```

- `local-stn-sr` — the STN-SR this ATCF instance owns; an inbound INVITE whose Request-URI
  matches this is treated as an SRVCC handover request, not a new call.
- `network-gateway` — the sofia gateway name for the fixed network-facing leg (never
  re-negotiated across a handover).
- `enabled` — `false` disables anchoring entirely; calls pass straight through to
  `network-gateway` with no anchor and no handover recognition.
- `handover-acl` — optional FreeSWITCH ACL list name (from `acl.conf`). When set, STN-SR / reverse /
  E-STN-SR INVITEs are rejected unless their source IP is in the list. **Required in production**: unset = every handover is rejected (fail-closed); `any` is the explicit opt-out.
  with `any`, any host that can reach the access profile can trigger a handover of a victim's call
  by spoofing its PAI (a startup warning is logged). Handovers also require a real PAI header.
- `reverse-stn-sr` — optional; an inbound INVITE matching this R-URI is a CS->PS reverse SRVCC
  handover (unset = reverse SRVCC disabled).
- `e-stn-sr` — optional; an inbound INVITE matching this R-URI is an emergency (EATF) handover,
  active only when `eatf` is also `true`.
- `eatf` — `true` deploys this instance as an EATF, enabling `e-stn-sr` dispatch (default: unset
  = `false`).
- `redis-host` / `redis-port` — optional; presence of `redis-host` enables the per-subscriber
  SRVCC-eligibility policy (below). Absent = feature fully inert, no Redis connection ever
  opened, `mod_atcf` behaves exactly as when unset.

## SRVCC-eligibility policy

`mod_atcf` anchors every call unconditionally (opt-out default) unless a subscriber is
explicitly denylisted via `atcf policy deny <impu>`. A denylisted subscriber's call passes
straight through to `network-gateway` with no anchor and no `X-ATCF-Anchor` header — the
same code path `enabled=false` uses. Fail-open: `redis-host` not configured, a Redis miss,
or Redis being unreachable all resolve to "anchor" (today's behavior), never to a stuck
subscriber. Design: `docs/superpowers/specs/2026-08-02-mod-atcf-srvcc-eligibility-policy-design.md`.

Redis keys: `atcf:srvccdeny:<impu>` (own namespace, distinct from `mod_mmtel`'s `mmtel:*` —
safe if both modules share one Redis instance). No TTL — a deny persists until explicitly
allowed.

A denylisted subscriber who was never anchored also can't be handed over: an STN-SR INVITE
for them hits the existing "no active anchored call" 404 path, with no new code needed for it.

## Dialplan

Route every INVITE arriving on the access-facing sofia profile to the `atcf_inbound`
application, unconditionally — it internally decides normal-call-anchor vs. handover-swap by
comparing the Request-URI against `local-stn-sr`.

## API

- `atcf status` — module state, parsed config, handover counter.
- `atcf anchors` — currently anchored calls (impu, access leg uuid, network leg uuid).
- `atcf reload` — re-parse `atcf.conf`; a broken config is rejected and the running config is
  kept.
- `atcf policy deny <impu>` — denylist a subscriber (no more anchoring for them).
- `atcf policy allow <impu>` — remove a subscriber from the denylist.
- `atcf policy list` — show every currently denylisted subscriber.

## Known limitations (v1)

- Per-subscriber SRVCC-eligibility policy is implemented (2026-08-02): a Redis deny-list,
  opt-out default, fail-open on redis-down/unconfigured. No live Sh/Diameter interface —
  provisioning is via the `atcf policy` admin API only. `redis-host`/`redis-port` are read
  once at module load; changing them requires a restart, not just `atcf reload`. See
  `docs/superpowers/specs/2026-08-02-mod-atcf-srvcc-eligibility-policy-design.md`.
- Reverse / emergency (EATF) / video (vSRVCC) / alerting-phase access transfer are implemented
  (2026-08-02): `mod_atcf` now owns its own `e-stn-sr`/`eatf` gate, independent of `mod_mmtel`'s
  existing SCC-AS-side EATF mode. vSRVCC is observability-only (this project's own test sandbox
  loads no video codec module, so the `vsrvcc` counter's real-traffic correctness should be
  verified in a deployment with video codecs configured). See
  `docs/superpowers/specs/2026-08-01-mod-atcf-srvcc-variants-design.md`.
- Multi-session (active + held) anchoring is implemented (2026-07-29): one STN-SR transfers
  both an active and a held call, and the subscriber can swap between them post-handover on
  the shared CS leg. Still capped at two concurrent slots per IMPU — see
  `docs/superpowers/specs/2026-07-29-mod-atcf-multisession-design.md`.
- No I1 interface to a home SCC AS — `local-stn-sr` is a static config value.
- No charging continuity — no Diameter interface at all.
- Interops with `mod_mmtel`'s `mm_anchor.c` for SRVCC mutual exclusion only (a per-call
  `X-ATCF-Anchor` header on the forwarded leg, honored on `mod_mmtel`'s already-trusted `isc`
  interface — see `docs/superpowers/specs/2026-07-28-mod-atcf-mmtel-i1-integration-design.md`).
  ECT/TIR/TIP/PRBT/ringback anchoring on the `mod_mmtel` side is independent of ATCF and
  unaffected. STN-SR values remain static config on both sides — no dynamic negotiation.
- vSRVCC observability (`vsrvcc` counter in `atcf status`, a `CF_VIDEO` check at handover time)
  is implemented but untestable in this minimal sandbox: `tests/fs_sandbox/conf/freeswitch.xml`
  loads no video codec module, so a video m-line is always rejected/zeroed in the answer SDP
  (confirmed empirically: offered `m=video 6004 RTP/AVP 96` comes back `m=video 0 RTP/AVP 19`,
  no `Video-Codec` field anywhere) and `CF_VIDEO` never gets set on the channel here regardless
  of production code correctness.

## Test

```
make && make install
bash tests/run_integration.sh load config anchor handover handover_unknown handover_race disabled multi_slot multi_hold handover_multi retrieve_multi multi_cap reverse alerting vsrvcc emergency emergency_disabled redis_status policy_admin policy_deny policy_allow policy_redis_down policy_handover_denied acl_reject acl_accept unsafe_dest anonymous
bash tests/run_valgrind.sh
```
