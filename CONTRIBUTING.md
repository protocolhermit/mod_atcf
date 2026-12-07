# Contributing

Thanks for helping improve mod_atcf.

## Getting set up

```bash
make test-unit                    # unit tests; need only a C compiler (what CI runs)
make && sudo make install         # needs FreeSWITCH headers and hiredis (see docs/INSTALLATION.md)
bash tests/run_integration.sh load anchor handover ...   # sipp sandbox; see docs/TESTING.md
bash tests/run_valgrind.sh        # leak gate
```

The integration sandbox loads the *installed* module, so always `make install` before running it.

## Guidelines

- Keep pure helpers (`src/mm_atcf_util.c`, `src/mm_atcf_slots.h`) free of FreeSWITCH calls so they stay
  unit-testable under `tests/unit/`.
- Treat SIP headers (PAI, Request-URI, `X-ATCF-Anchor`), Redis replies and configuration values as untrusted
  input. Handover checks must stay fail-closed.
- Add a test with each change, including a negative test for anything that parses input or gates a handover.
- Update `README.md`, `docs/` and `CHANGELOG.md` when behavior changes.
- One logical change per commit, with a conventional prefix (`feat:`, `fix:`, `docs:`, `test:`, `refactor:`, `build:`).
- New files carry the SPDX/GPL header used in `src/`. Contributions are accepted under GPL-3.0-or-later.

## Reporting bugs

Open an issue with the FreeSWITCH version, your `atcf.conf` (secrets removed), the scenario and the relevant
log lines. For vulnerabilities see [SECURITY.md](SECURITY.md).
