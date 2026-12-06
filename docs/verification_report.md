# Final verification report

**Date:** 2026-12-06. **Baseline:** commit `f40741a` plus the documentation
commit that adds this report.

## Scope

The project was started from an empty repository, and **no hardware was
available**. Verification therefore covers:

* host and `native_sim` execution of the real firmware modules,
* compilation for the original target, Nucleo-F767ZI,
* code inspection.

It does **not** include execution on the STM32.

## Implemented features

| Feature | Implemented | Verified by |
|---|---|---|
| CAN RX/TX on 2 channels via Zephyr CAN API, std + ext IDs, validation, counters | yes | integration tests (fake CAN), E2E |
| Bounded RX/TX/stream queues with drop accounting and peak gauges | yes | overflow tests |
| Configurable routing (src, ID/mask, std/ext, type, length; forward/drop) | yes | unit, integration, E2E |
| CAN→CAN, CAN→Ethernet stream, Ethernet→CAN (policy-checked) | yes | integration, E2E |
| Loop/duplicate prevention, shadowed-rule detection | yes | unit, pytest |
| YAML policy → build-time validation → generated C table; start-up re-validation | yes | pytest, build failure check, SAFE test |
| UDP diagnostic protocol (10 request types, NACK codes, lease) | yes | unit, integration, E2E |
| Python client (library + CLI) and test runner | yes | pytest, E2E |
| Fault codes, active/event semantics, recovery (bus-off, TX errors, socket retry, interface loss, lease) | yes | integration, E2E |
| Health: INIT/RUNNING/DEGRADED/SAFE, channel and Ethernet states | yes | integration, E2E |
| TCP diagnostics | **no** (UDP only, see limitations) | – |
| CI workflow (lint, config, tools, Twister, E2E, target build) | yes, **not yet run on GitHub** | the same commands were run locally |

## Tests executed

All of these passed on the fresh clone ([test_results.md](test_results.md)):

* 89 Ztest cases in 4 Twister configurations
* 41 host-tool pytest cases
* 24 end-to-end cases over real UDP sockets
* configuration validation, with 6 of 6 invalid examples rejected
* warning-free `nucleo_f767zi` build
* clang-format and ruff checks

## Requirements status

From [traceability.md](traceability.md), out of 39 requirements:

* 29 are verified in simulation or by build or inspection.
* 8 are verified in simulation, with their hardware part still open.
* 2 are open: on-target stack verification (REQ-NF-04) and latency
  measurement (REQ-NF-05).

## Remaining work, in priority order

1. **Bring up the hardware** (TP-HW-01, TP-HW-02): flash the board and
   confirm CAN1 and especially the CAN2 overlay node with real
   transceivers.
2. Ethernet on the target (TP-HW-03, TP-HW-05): static IP, diagnostic
   client, cable unplug.
3. Bus-off on real hardware (TP-HW-04).
4. Stack high-water marks under load with `stack-analysis.conf`
   (TP-HW-06). Adjust the Kconfig stack sizes if any thread exceeds 75 %.
5. Latency measurement (TP-HW-07).
6. Push to GitHub and confirm that the CI workflow passes there.

Until items 1–4 are done, the project should be described as
**"implemented and verified in simulation; target build only"**.
