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
- `reverse-stn-sr` — optional; an inbound INVITE matching this R-URI is a CS->PS reverse SRVCC
  handover (unset = reverse SRVCC disabled).
- `e-stn-sr` — optional; an inbound INVITE matching this R-URI is an emergency (EATF) handover,
  active only when `eatf` is also `true`.
- `eatf` — `true` deploys this instance as an EATF, enabling `e-stn-sr` dispatch (default: unset
  = `false`).

## Dialplan

Route every INVITE arriving on the access-facing sofia profile to the `atcf_inbound`
application, unconditionally — it internally decides normal-call-anchor vs. handover-swap by
comparing the Request-URI against `local-stn-sr`.

## API

- `atcf status` — module state, parsed config, handover counter.
- `atcf anchors` — currently anchored calls (impu, access leg uuid, network leg uuid).
- `atcf reload` — re-parse `atcf.conf`; a broken config is rejected and the running config is
  kept.

## Known limitations (v1)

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
bash tests/run_integration.sh load config anchor handover handover_unknown handover_race disabled multi_slot multi_hold handover_multi retrieve_multi multi_cap reverse alerting vsrvcc emergency emergency_disabled
bash tests/run_valgrind.sh
```
