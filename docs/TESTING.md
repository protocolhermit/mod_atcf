# Testing

## Unit tests

```bash
make test-unit
```

Builds and runs `tests/unit/test_atcf_util` and `tests/unit/test_atcf_slots` (no FreeSWITCH
needed at runtime).

## Integration tests

The suite starts a private FreeSWITCH sandbox (`tests/fs_sandbox`, SIP ports 5180/5190, ESL
8022, Redis 6391) and drives it with `sipp`. Requirements: an installed FreeSWITCH at
`/usr/local/freeswitch`, `sipp`, `redis-server`, `redis-cli`.

```bash
make && sudo make install
bash tests/run_integration.sh load config anchor handover handover_unknown handover_race \
  disabled multi_slot multi_hold handover_multi retrieve_multi multi_cap reverse alerting \
  vsrvcc emergency emergency_disabled redis_status policy_admin policy_deny policy_allow \
  policy_redis_down policy_handover_denied acl_reject acl_accept unsafe_dest anonymous
```

With no arguments only the `load` scenario runs; list scenarios explicitly. Each prints `PASS:` / `FAIL:` lines and the script exits non-zero on any failure.

### Combined mod_atcf + mod_mmtel

`tests/run_integration_combined.sh e2e_defer e2e_handover` runs both modules together and
checks that `mod_mmtel` defers its SRVCC anchoring to an existing ATCF anchor. It needs a
built `mod_mmtel` checkout next to this one.

## Memory check

```bash
bash tests/run_valgrind.sh
```

Runs one anchored call and one handover under valgrind and fails if a leak record points into
`mod_atcf` code.

## Notes

`vsrvcc` counting cannot be exercised in the stock sandbox, which loads no video codec module.
