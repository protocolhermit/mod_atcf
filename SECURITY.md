# Security policy

## Reporting a vulnerability

Please do not open a public issue for security problems. Use GitHub's private
**Security advisories** ("Report a vulnerability") on this repository and include the FreeSWITCH version, a minimal
INVITE or configuration that reproduces the problem and the impact you expect.

## Scope and deployment advice

mod_atcf anchors subscriber calls and moves them between access legs when it receives an INVITE to an STN-SR.
A forged handover request can hijack a call, so:

- **set `handover-acl`** to an `acl.conf` list holding only your SRVCC MSC servers. Unset rejects every handover
  (fail-closed); `any` lets any host that can reach the access profile trigger a handover by spoofing the PAI
  (`docs/CONFIGURATION.md`);
- apply a FreeSWITCH ACL (`apply-inbound-acl`, `default="deny"`) to every inbound Sofia profile and firewall the
  SIP ports;
- only send `X-ATCF-Anchor` towards `mod_mmtel` over its trusted `isc` interface, and strip it from untrusted
  ingress;
- keep Redis on a private interface or require authentication. The SRVCC-eligibility policy is fail-open, so an
  unreachable Redis disables the deny-list rather than blocking calls;
- restrict ESL / `fs_cli` access: `atcf policy` changes which subscribers are anchored.

## Supported versions

Fixes are made on the default branch.
