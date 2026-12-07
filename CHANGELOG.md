# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [0.1.0] - 2026-12-07

First tagged release.

### Added
- ATCF / ATGW module for FreeSWITCH (3GPP TS 23.216 / 23.237): anchors the access leg with real media and
  switches it PS→CS at SRVCC handover without involving the home SCC AS.
- Multi-session (active + held), alerting-phase, reverse (CS→PS) and emergency (EATF) handover; vSRVCC counter.
- Fail-closed handover ACL, PAI requirement and anonymous-identity rejection.
- Optional per-subscriber SRVCC-eligibility deny-list in Redis (fail-open).
- `X-ATCF-Anchor` interworking with [mod_mmtel](https://github.com/protocolhermit/mod_mmtel) so a call is
  anchored once.
- Admin API `atcf status | anchors | reload | policy`.
- Unit tests (`make test-unit`), a sipp integration suite, a valgrind leak gate and GitHub Actions CI.
- GPL-3.0-or-later `LICENSE`, SPDX headers, contributing and security documents.
