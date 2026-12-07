# mod_atcf

FreeSWITCH module implementing the ATCF (Access Transfer Control Function) and ATGW (Access
Transfer Gateway) from 3GPP TS 23.216 / 23.237. It anchors a served UE's access leg in the
serving network and switches it from PS to CS at SRVCC handover, without the home SCC AS being
involved and without re-negotiating the network-side leg.

Sibling modules: [`mod_mmtel`](https://github.com/protocolhermit/mod_mmtel) (home-network SCC AS)
and [`mod_diameter`](https://github.com/protocolhermit/mod_diameter) (Diameter for FreeSWITCH).

## Features

- Anchors calls with real media (`proxy_media=false`), ATCF and ATGW in one process.
- SRVCC handover PS→CS on a configured STN-SR, including multi-session (active + held),
  alerting-phase, reverse (CS→PS) and emergency (EATF) variants; vSRVCC observability counter.
- Fail-closed handover ACL and PAI requirement against spoofed handovers.
- Optional per-subscriber SRVCC-eligibility deny-list in Redis (fail-open).
- `X-ATCF-Anchor` signalling so `mod_mmtel` does not anchor the same call a second time.
- Admin API: `atcf status | anchors | reload | policy`.

## Quick start

```bash
sudo apt-get install -y build-essential libtool pkg-config libhiredis-dev
make && sudo make install
```

Load `mod_atcf` in `modules.conf.xml`, then add `atcf.conf`:

```xml
<configuration name="atcf.conf" description="ATCF/ATGW">
  <settings>
    <param name="local-stn-sr" value="sip:+99ATCFSR@atcf.test"/>
    <param name="network-gateway" value="net-gw"/>
    <param name="handover-acl" value="srvcc_msc"/>
  </settings>
</configuration>
```

and route access-side INVITEs to `<action application="atcf_inbound"/>`. Check with
`fs_cli -x "atcf status"`.

## Documentation

- [Installation](docs/INSTALLATION.md)
- [Configuration, API and policy](docs/CONFIGURATION.md)
- [Architecture and call flows](docs/ARCHITECTURE.md)
- [Testing](docs/TESTING.md) (unit tests: `make test-unit`, no FreeSWITCH needed)

## Project

[Changelog](CHANGELOG.md) · [Contributing](CONTRIBUTING.md) · [Security policy](SECURITY.md)

Licensed under GPL-3.0-or-later, see [LICENSE](LICENSE). Copyright (C) 2026 Protocol Hermit.
