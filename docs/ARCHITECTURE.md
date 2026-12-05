# Architecture

`mod_atcf` is a FreeSWITCH module implementing the ATCF (Access Transfer Control Function) and
ATGW (Access Transfer Gateway) of 3GPP TS 23.216 / 23.237. It anchors the access leg of a call
in the serving network and switches only that leg from PS to CS at SRVCC handover, so the home
SCC AS is not involved and the network-side leg is never re-negotiated.

## Roles in one process

ATCF (control plane) and ATGW (media plane) run in the same FreeSWITCH process, so no H.248/Iq
control channel is needed. FreeSWITCH's B2BUA bridge is the ATGW.

```
UE / P-CSCF --> [access profile] --> mod_atcf --> [network-gateway] --> S-CSCF --> callee
                    access leg (swappable)          network leg (fixed)
```

- **Access leg**: PS before handover, CS after. Replaced at handover.
- **Network leg**: created with `proxy_media=false` (a real media anchor) and stamped with
  `X-ATCF-Anchor: true`. Never re-INVITEd for the lifetime of the call.
- Codec differences between PS (AMR-WB/EVS) and CS (AMR-NB) legs are handled by FreeSWITCH's
  normal codec negotiation.

## Call flows

**Normal call.** An INVITE on the access profile reaches `atcf_inbound`. If the Request-URI is
not an STN-SR, the module originates the network leg through `network-gateway`, bridges the two
legs and registers an anchor slot keyed by the served IMPU (taken from the P-Asserted-Identity).
Anonymous identities are not anchored.

**SRVCC handover (PS→CS).** The MSC sends an INVITE to `local-stn-sr`. The source must be
allowed by `handover-acl` and carry a PAI. The module finds the anchored call, bridges the
existing network leg onto the new CS leg, and hangs up the old access leg. Nothing is signalled
toward the network.

**Variants.**

| Variant | Trigger | Notes |
|---|---|---|
| Multi-session | One STN-SR | Active and held calls are both transferred (two slots per IMPU); after handover the subscriber can swap between them on the shared CS leg. |
| Reverse (CS→PS) | `reverse-stn-sr` | Disabled when unset. |
| Emergency (EATF) | `e-stn-sr` and `eatf=true` | Independent of `mod_mmtel`'s EATF mode. |
| Alerting phase | Handover while ringing | A provisional pre-answer anchor slot is used. |
| vSRVCC | Video m-line at handover | Observability only: the `vsrvcc` counter in `atcf status`. |

## Failure handling

- Unknown or unanchored STN-SR: rejected with 404, no side effects.
- Handover racing a hangup: a session-liveness check rejects it (480), so no zombie swap.
- Invalid `atcf.conf` at load or reload: rejected; the previous config keeps running.
- Redis down or unconfigured: fail-open, the call is anchored.
- Handover from an address outside `handover-acl`: rejected.

## Source layout

| File | Purpose |
|---|---|
| `src/mod_atcf.c` | Module entry, `atcf_inbound` application, `atcf` API |
| `src/mm_atcf_anchor.[ch]` | Anchor table, leg bridging and swap |
| `src/mm_atcf_slots.h` | Two-slot (active + held) bookkeeping |
| `src/mm_atcf_config.[ch]` | `atcf.conf` parsing and validation |
| `src/mm_atcf_policy.[ch]` | SRVCC-eligibility policy |
| `src/mm_atcf_redis.[ch]` | hiredis wrapper |
| `src/mm_atcf_util.[ch]` | Pure helpers (STN-SR matching, identity handling) |

## Limitations

- No live I1 interface to a home SCC AS; STN-SR is static configuration.
- No Diameter interface, so no charging continuity (charging stays an SCC AS concern).
- Eligibility provisioning is through the `atcf policy` API only (no Sh).
- At most two concurrent sessions (active + held) per IMPU.
- vSRVCC detection depends on the deployment loading a video codec module.
- ATCF insertion at registration (S-CSCF iFC) is assumed, not implemented: every INVITE routed
  to `atcf_inbound` is anchored.
