# Requirements traceability matrix

Status values:

- **Verified (sim)**: passing automated tests on native_sim or the host
- **Verified (build)**: shown by a successful build
- **Inspected**: checked by review of the code
- **Partial**: verified in simulation; the hardware part is still open
- **Open**: not yet verified

Test results are in [test_results.md](test_results.md).

| Requirement | Implementation | Tests | Status |
|---|---|---|---|
| REQ-CAN-01 RX on two channels | `gw_can.c` `rx_callback`, `gw_can_rx_frame` | IT-RT-01, IT-RT-02, IT-RT-05, E2E-03, E2E-04 | Partial (TP-HW-02 open) |
| REQ-CAN-02 bounded TX | `gw_can.c` `tx_thread`, `CONFIG_GW_CAN_TX_TIMEOUT_MS` | IT-RT-01, FT-02, ST-01 | Partial (TP-HW-02 open) |
| REQ-CAN-03 frame validation | `gw_frame.c`, `gw_can_from_zephyr` | UT-FR-01..09, IT-CAN-01, E2E-06 | Verified (sim) |
| REQ-CAN-04 std/ext identifiers | `gw_frame.c`, `gw_route.c` | UT-FR-02/04, UT-RT-06 (`test_lookup_std_vs_ext_not_confused`), E2E-04 | Verified (sim) |
| REQ-CAN-05 bounded queues, non-blocking ISR | `gw_router_submit`, `gw_can_tx_enqueue` | ST-02, ST-03, IT-DG-07 | Verified (sim) |
| REQ-CAN-06 per-channel counters | `gw_stats.c`, `gw_can.c` | IT-RT-01, FT-01..04, ST-01 | Verified (sim) |
| REQ-CAN-07 error states, bus-off handling | `state_callback`, `gw_can_channel_state`, `gw_health_poll` | FT-05, FT-06, FT-07, IT-DG-02 | Partial (TP-HW-04 open) |
| REQ-RT-01 CAN→CAN | `gw_router_process` | IT-RT-01, IT-RT-02, E2E-03 | Partial (TP-HW-02 open) |
| REQ-RT-02 CAN→Ethernet | `deliver`, `gw_diag_stream_enqueue`, `gw_diag_udp.c` | IT-RT-05, IT-RT-06, E2E-03, E2E-04, E2E-10 | Partial (TP-HW-03 open) |
| REQ-RT-03 Ethernet→CAN with policy | `gw_router_eth_to_can`, `handle_frame_request` | IT-RT-07, IT-DG-07, IT-SAFE-01, E2E-07 | Verified (sim) |
| REQ-RT-04 matching criteria | `gw_route_lookup` | UT-RT-06 | Verified (sim) |
| REQ-RT-05 forward/drop/no match | `gw_router_process` | IT-RT-03, IT-RT-04, E2E-05 | Verified (sim) |
| REQ-RT-06 no duplicates, never to source | validator + first match + bitmask | UT-RT-03, UT-RT-06, IT-RT-06, E2E-03 | Verified (sim) |
| REQ-RT-07 loop prevention | `gw_route_table_validate`, `configuration_validator.py` | UT-RT-05, PY-CFG-01/02 | Verified (sim) |
| REQ-RT-08 routing diagnostics | `gw_stats_route_hit`, GET_ROUTE_STATS | IT-RT-01, IT-RT-04, IT-DG-03 | Verified (sim) |
| REQ-RT-09 routing separate from drivers | `src/core` (no driver/socket includes) | unit build has no CAN/network | Inspected + Verified (build) |
| REQ-CFG-01 YAML → generated C at build time | `configuration_validator.py`, `cmake/gateway.cmake` | PY-CFG-01..03; invalid YAML build fails | Verified (sim + build) |
| REQ-CFG-02 start-up re-validation, SAFE | `gw_router_init`, `gw_app_init` | IT-SAFE-01, FT-08, UT-RT-01 | Verified (sim) |
| REQ-CFG-03 valid/invalid examples | `config/`, `config/examples/invalid/` | PY-CFG-01, level `config` | Verified (sim) |
| REQ-CFG-04 HW config separate from policy; Kconfig parameters | `boards/`, `Kconfig.gateway`, `config/` | builds for both targets | Inspected + Verified (build) |
| REQ-ETH-01 static IPv4 on target | `boards/nucleo_f767zi.conf` | `.config` contains `ETH_STM32_HAL`, address | Verified (build); TP-HW-03 open |
| REQ-DIAG-01 UDP server | `gw_diag_udp.c` | E2E-01..15 | Partial (sim uses host sockets; TP-HW-03 open) |
| REQ-DIAG-02 packet structure | `gw_diag_proto.c` | UT-DP-01..10, PY-CLI-02, E2E-14 | Verified (sim) |
| REQ-DIAG-03 packet validation | `gw_diag_parse`, `gw_diag_handle` | UT-DP-03..06, IT-DG-04, E2E-08 | Verified (sim) |
| REQ-DIAG-04 status/stats/faults/routes | `gw_diag_handler.c` | IT-DG-01..03, E2E-01, E2E-02 | Verified (sim) |
| REQ-DIAG-05 timeouts | lease (`gw_diag_lease_check`), client timeout/retries | IT-DG-06, E2E-12, E2E-13 | Verified (sim) |
| REQ-ETH-05 network failure handling | `diag_thread_fn` backoff, `gw_health_poll` | IT-ETH-01, E2E-15 | Partial (cable pull TP-HW-05 open) |
| REQ-FLT-01 structured faults | `gw_fault.c` | UT-SF-08..11 | Verified (sim) |
| REQ-FLT-02 bounded recovery per category | see architecture recovery table | FT-04..07, ST-02, IT-ETH-01, E2E-12, E2E-15 | Verified (sim); HW recovery open |
| REQ-FLT-03 predictable unrecoverable state | SAFE latch | IT-SAFE-01 | Verified (sim) |
| REQ-HLT-01 system/channel/Ethernet state | `gw_health.c`, GET_STATUS | IT-DG-02, IT-SAFE-01, IT-ETH-01, E2E-02 | Verified (sim) |
| REQ-HLT-02 thread/ISR-safe counters | atomics | UT-SF-12 (`test_concurrent_increments_not_lost`), inspection | Verified (sim) + Inspected |
| REQ-HLT-03 overflow policy | wrap modulo 2^32 | UT-SF-02 | Verified (sim) |
| REQ-HLT-04 queue utilisation | peak gauges | ST-02, ST-03 | Verified (sim) |
| REQ-NF-01 non-blocking ISR, bounded work | `gw_can.c` callbacks, `gw_router_process` | inspection (`K_NO_WAIT` only in ISR paths; lookup ≤ 64 rules) | Inspected |
| REQ-NF-02 no dynamic allocation | – | `grep` for `malloc`/`k_malloc`/`k_heap` under `src/`: none | Inspected |
| REQ-NF-03 reproducible warning-free target build | `west.yml`, CI | level `build`: 0 warnings | Verified (build) |
| REQ-NF-04 stack sizes verified | `stack-analysis.conf` | TP-HW-06 | **Open** |
| REQ-NF-05 latency/throughput measured | – | TP-HW-07 | **Open** |

## Coverage summary

| Status | Count |
|---|---|
| Verified (sim and/or build), Inspected | 29 |
| Partial (sim verified, hardware part open) | 8 |
| Open | 2 |
