# Configuration

`mod_atcf` reads `atcf.conf` (normally `conf/autoload_configs/atcf.conf.xml`).

```xml
<configuration name="atcf.conf" description="ATCF/ATGW">
  <settings>
    <param name="local-stn-sr"   value="sip:+99ATCFSR@atcf.test"/>
    <param name="network-gateway" value="net-gw"/>
    <param name="enabled"        value="true"/>
    <param name="handover-acl"   value="srvcc_msc"/>
    <param name="reverse-stn-sr" value="sip:+99ATCFRSR@atcf.test"/>
    <param name="e-stn-sr"       value="sip:+99ATCFESR@atcf.test"/>
    <param name="eatf"           value="true"/>
    <param name="redis-host"     value="127.0.0.1"/>
    <param name="redis-port"     value="6379"/>
  </settings>
</configuration>
```

| Parameter | Required | Description |
|---|---|---|
| `local-stn-sr` | yes | STN-SR owned by this ATCF. An inbound INVITE whose Request-URI matches it is an SRVCC handover request, not a new call. A config without it is rejected. |
| `network-gateway` | yes | Name of the sofia gateway for the fixed network-facing leg. This leg is never re-negotiated across a handover. |
| `enabled` | no | `false` disables anchoring: calls pass straight to `network-gateway` with no anchor and no handover recognition. |
| `handover-acl` | production | Name of an ACL list from `acl.conf`. STN-SR / reverse / E-STN-SR INVITEs are rejected unless the source IP is in the list. Unset means every handover is rejected (fail-closed). `any` is the explicit opt-out and logs a startup warning; with it, any host that can reach the access profile can trigger a handover by spoofing the PAI. Handovers always require a real PAI header. |
| `reverse-stn-sr` | no | Request-URI marking a CS→PS reverse SRVCC handover. Unset disables reverse SRVCC. |
| `e-stn-sr` | no | Request-URI marking an emergency (EATF) handover. Active only when `eatf` is `true`. |
| `eatf` | no | `true` deploys this instance as an EATF and enables `e-stn-sr` dispatch. Default `false`. |
| `redis-host`, `redis-port` | no | Presence of `redis-host` enables the per-subscriber SRVCC-eligibility policy. Absent means the feature is inert and no Redis connection is opened. |

## SRVCC-eligibility policy

By default every call is anchored. A subscriber on the deny-list is passed straight through to
`network-gateway` with no anchor and no `X-ATCF-Anchor` header (the same path as
`enabled=false`), and so cannot be handed over: an STN-SR INVITE for them gets the normal
"no active anchored call" 404.

The policy is **fail-open**: no `redis-host`, a Redis miss, or Redis being unreachable all
resolve to "anchor". Keys are `atcf:srvccdeny:<impu>` (no TTL, so a deny persists until
removed); the `atcf:` namespace is distinct from `mod_mmtel`'s `mmtel:*`, so both modules can
share one Redis instance.

## Dialplan

Send every INVITE from the access-facing profile to `atcf_inbound`. The application decides
internally between "anchor a new call" and "handover swap" by comparing the Request-URI with
`local-stn-sr`, `reverse-stn-sr` and `e-stn-sr`.

## Administrative API

| Command | Effect |
|---|---|
| `atcf status` | Module state, parsed config, handover counters. |
| `atcf anchors` | Currently anchored calls (IMPU, access-leg UUID, network-leg UUID). |
| `atcf reload` | Re-parse `atcf.conf`; a broken file is rejected and the running config is kept. |
| `atcf policy deny <impu>` | Add a subscriber to the deny-list (no more anchoring for them). |
| `atcf policy allow <impu>` | Remove a subscriber from the deny-list. |
| `atcf policy list` | List denied subscribers. |

Restrict ESL / `fs_cli` access: `atcf policy` changes which subscribers are anchored.

## Interworking with mod_mmtel

The forwarded network leg carries `X-ATCF-Anchor: true`. `mod_mmtel` reads it on its trusted
`isc` interface and suppresses only its own SRVCC reason to anchor, so a call is anchored once
for SRVCC (TS 23.216 / 23.237 treat ATCF and SCC-AS anchoring as mutually exclusive). Other
`mod_mmtel` anchor reasons (ECT, TIP/TIR, PRBT, ringback) are unaffected.

STN-SR values are static configuration on both sides. `local-stn-sr` here and `stn-sr` in
`mod_mmtel` belong to different deployment topologies and are not meant to match; when
`mod_atcf` fronts SRVCC handover, `mod_mmtel`'s `stn-sr` can simply be left unset.
