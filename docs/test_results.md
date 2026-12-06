# Test results

These are the results that were actually observed. Nothing here is
estimated or copied from a plan.

## Run record

| Item | Value |
|---|---|
| Date | 2026-12-06 |
| Source | fresh `git clone` of commit `f40741a` into an empty west workspace (`west init -l`, `west update`) |
| Host | Ubuntu 24.04 x86-64 (container), Python 3.13.18, GCC 13.3.0, CMake 3.28.3 |
| Zephyr / SDK | v4.4.2 / 1.0.1 (`zephyr/gnu` toolchain variant) |
| Command | `python3 tools/test_automation.py` (all levels) |
| Hardware | **none**. All tests ran on `native_sim/native/64` or on the host. |

## Summary

| Level | Result | Cases | Duration |
|---|---|---|---|
| config | PASS | 2 valid files accepted, 6/6 invalid examples rejected | 0.4 s |
| tools (pytest) | PASS | 41 / 41 | 0.5 s |
| ztest (Twister, 4 configurations) | PASS | 89 / 89 | 34.3 s |
| e2e (pytest over UDP) | PASS | 24 / 24 | 20.7 s (incl. build) |
| build `nucleo_f767zi` | PASS | 0 warnings | 25.1 s |

Twister: `4 of 4 executed test configurations passed … with no warnings`,
`89 of 89 executed test cases passed`.

| Twister configuration | Cases passed |
|---|---|
| `gateway.unit.core` | 53 / 53 |
| `gateway.integration.can_routing` (suites can_routing, faults, diag_handler) | 34 / 34 |
| `gateway.integration.safe_state` | 1 / 1 |
| `gateway.integration.eth_link` | 1 / 1 |

All 24 end-to-end tests passed. That is E2E-01 to E2E-15 in
[test_plan.md](test_plan.md); E2E-08 has 10 parametrised cases.

## Firmware footprint (`nucleo_f767zi`, default configuration)

As reported by the linker for this build:

| Region | Used | Size | % |
|---|---|---|---|
| FLASH | 91 092 B | 2 MB | 4.34 % |
| RAM | 43 392 B | 384 KB | 11.04 % |
| DTCM | 12 544 B | 128 KB | 9.57 % |

## Additional checks performed

| Check | Result |
|---|---|
| Invalid routing YAML passed via `-DGW_ROUTES_YAML=config/examples/invalid/loop.yaml` | build **fails** with the loop message (as intended) |
| `clang-format --dry-run --Werror` (19.1.7, Zephyr `.clang-format`) on all C sources | clean |
| `ruff check` / `ruff format --check` on tools and tests | clean |
| Mutation check: length-window comparison removed from `gw_route_lookup()` | unit suite **failed** (`test_lookup_length_filter`), so the tests detect the defect. The source was restored afterwards. |
| Manual run of the native_sim firmware with `diagnostic_client.py ping/status` and a stream subscription | responses correct; injected 0x100 received as a stream frame |
| Static stack usage (`CONFIG_STACK_USAGE`, Cortex-M7 `-Os`) | largest application frames: `gw_can_init` 176 B, `gw_diag_handle` 88 B, `tx_thread` 80 B. Zephyr API frames are not included. |
| Bind-failure recovery (firmware log from E2E-15) | `diag socket setup failed (-98)` at t=0 → DEGRADED at 0.21 s → listening at 1.01 s → RUNNING at 1.05 s |

## Observations during development

These were found by tests and fixed or documented:

1. **Fake CAN resets custom fakes before every test.** The
   `zephyr,fake-can` driver registers a ztest rule that resets all fakes.
   The harness now re-installs its delegates in the per-test setup.
2. **Effective queue capacity is length + 1.** When a consumer is already
   blocked in `k_msgq_get()`, Zephyr hands the first message directly to
   it. The overflow tests now expect LEN+1 accepted frames, and this is
   documented in [architecture.md](architecture.md#queue-overflow-behaviour).
3. **Ethernet state in GET_STATUS was stale** by up to one health period
   after start-up. It is now computed live.
4. **CAN2 missing from the Zephyr v4.4.2 STM32F767 devicetree.** The node
   was added in the board overlay (unverified on hardware).

## Not executed

The hardware tests TP-HW-01 to TP-HW-07 have not been executed because no
board is available. GitHub Actions has not been run (no remote repository
yet).
