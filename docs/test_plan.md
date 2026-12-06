# Test plan

## Test levels and environment

| Level | Location | Environment | Hardware needed |
|---|---|---|---|
| Unit (UT) | `tests/unit/core` | Ztest, `native_sim/native/64`, core library only | no |
| Integration (IT) | `tests/integration/{gateway,safe_state,eth_link}` | Ztest, `native_sim/native/64`, real runtime modules, `zephyr,fake-can` controllers, NSOS sockets for `eth_link` | no |
| Host tools (PY) | `tools/tests` | pytest | no |
| End-to-end (E2E) | `tests/e2e` | pytest + native_sim firmware process, real UDP sockets on 127.0.0.1 | no |
| Hardware (HW) | this document, TP-HW-* | Nucleo-F767ZI + transceivers + USB-CAN | **yes, not yet executed** |

**Prerequisites** for UT/IT/PY/E2E: the workspace and SDK from
[build_and_flash.md](build_and_flash.md). One command runs everything:
`python3 tools/test_automation.py`.

**Pass criterion:** every assertion in the test passes. A test that only
compiles is never counted as passed. Expected results are encoded as
assertions in each test, and the key expectations are summarised below.

Fake CAN controllers let the integration tests drive the **real**
driver-callback paths (RX, state change, TX completion) and inject errors
that cannot be produced on demand on hardware. They do **not** exercise the
bxCAN driver, the transceivers or bus timing. Those are covered only by the
HW tests.

## Unit tests (Ztest, `gateway.unit.core`)

| ID | Test (suite.test) | Expected result |
|---|---|---|
| UT-FR-01..09 | `gw_frame.*` (9 tests) | ID boundaries 0x7FF / 0x1FFFFFFF accepted and +1 rejected; length > 8, unknown flags and bad source rejected; RTR valid |
| UT-RT-01 | `gw_route.test_valid_table`, `test_generated_default_table_is_valid` | valid tables (including the production one) return `GW_OK` |
| UT-RT-02 | `gw_route.test_null_and_empty`, `test_too_many_rules` | `CFG_NULL`, `CFG_EMPTY`, `CFG_TOO_MANY` at `CONFIG_GW_MAX_ROUTES + 1` |
| UT-RT-03 | `gw_route.test_rule_field_errors`, `test_drop_with_destination_is_contradictory`, `test_len_and_type_errors`, `test_ext_ranges` | each malformed field is reported with the right code and rule index |
| UT-RT-04 | `gw_route.test_shadowed_rule_detected`, `test_specific_before_general_is_not_shadowed`, `test_partial_len_overlap_not_shadowed` | unreachable rules are rejected; legitimate specific-before-general orderings pass |
| UT-RT-05 | `gw_route.test_bidirectional_overlap_is_loop`, `test_bidirectional_disjoint_ids_ok`, `test_eth_can_loop_detected` | `CFG_LOOP` for overlapping A↔B rules; disjoint IDs pass |
| UT-RT-06 | `gw_route.test_lookup_*` (8 tests) | matching by exact ID, mask range, source, std/ext, frame type and length; first match wins |
| UT-DP-01..10 | `gw_diag_proto.*` (10 tests) | byte-exact big-endian header; drop vs NACK classification; frame body round trip; strict body length; oversized datagram |
| UT-SF-01..12 | `gw_stats_fault.*` (12 tests) | counters wrap modulo 2^32; peak gauges are monotonic; three threads lose no increments; event vs condition fault semantics; reset keeps active faults |

## Integration tests (Ztest)

### `gateway.integration.can_routing`, suite `can_routing`

| ID | Test | Expected result |
|---|---|---|
| IT-RT-01 | `test_can0_to_can1_forwarded_once` | 0x100/8 on can0 → exactly one identical frame on can1; `can1_tx_ok=1`; `eth_no_subscriber=1` |
| IT-RT-02 | `test_can1_to_can0_length_window` | lengths 4 forwarded; 5 and 0 unmatched |
| IT-RT-03 | `test_unknown_id_not_forwarded` | unknown ID and known ID on the wrong bus are not forwarded; `route_unmatched=2` |
| IT-RT-04 | `test_drop_rule` | 0x7E0 data and 0x7EF RTR dropped by rule |
| IT-RT-05 | `test_can_to_eth_stream` | 29-bit frame reaches the stream queue exactly once; nothing on CAN |
| IT-RT-06 | `test_fan_out_no_duplicates` | one copy to can1, one to the stream, none to can0; `route_forwarded=1` |
| IT-CAN-01 | `test_invalid_frames_rejected` | CAN FD and DLC 9 rejected; `frame_invalid=2`; fault detail = `FRAME_LEN` |
| IT-CAN-02 | `test_rtr_not_matching_data_rule` | RTR does not match a data-only rule |
| IT-RT-07 | `test_eth_to_can_policy` | permitted (0x305 → can1) sent; wrong destination, ID outside range, invalid ID, non-CAN destination and non-Ethernet source refused |
| ST-01 | `test_sustained_traffic_no_loss` | 2000 frames in bursts of 16: zero drops; 2000 transmitted |

### suite `faults`

| ID | Test | Expected result |
|---|---|---|
| FT-01 | `test_tx_completion_error` | `-EIO` in the TX callback → `can1_tx_err=1`, fault detail `1<<16 \| EIO` |
| FT-02 | `test_tx_timeout` | `can_send` `-EAGAIN` → `can1_tx_timeout=1`, `CAN_TX_TIMEOUT` |
| FT-03 | `test_tx_send_rejected` | `can_send` `-ENETDOWN` → `can1_tx_err=1` |
| FT-04 | `test_tx_recovers_after_error` | the next frame after an error is sent normally |
| ST-02 | `test_rx_queue_overflow` | burst of LEN+36 with routing starved → LEN+1 accepted, 35 dropped and counted, peak = LEN; later frames forwarded |
| ST-03 | `test_tx_queue_overflow` | burst of LEN+10 → LEN+1 accepted, 9 dropped and counted, peak = LEN |
| FT-05 | `test_bus_off_and_recovery` | bus-off → `CAN_BUS_OFF` active, DEGRADED, frames for can1 discarded, can0 still works; recovery → fault cleared, RUNNING, forwarding resumes |
| FT-06 | `test_bus_off_recovery_detected_by_polling` | recovery without a callback is detected by `can_get_state()` polling |
| FT-07 | `test_error_passive_degraded_but_forwarding` | error-passive → DEGRADED, forwarding continues; cleared after recovery |
| FT-08 | `test_invalid_table_refused` | `CFG_LOOP` table refused at runtime: nothing forwarded, CAN_SEND `-EPERM` |

### suite `diag_handler`

| ID | Test | Expected result |
|---|---|---|
| IT-DG-01 | `test_ping` | version 0.1, protocol 1, counters `diag_rx`/`diag_tx` incremented |
| IT-DG-02 | `test_status_reflects_bus_off` | every status field correct before and after can1 bus-off |
| IT-DG-03 | `test_stats_and_reset`, `test_faults_list`, `test_route_stats_paging` | counters match events; reset clears them; route statistics paging is correct |
| IT-DG-04 | `test_malformed_requests` | short/bad-magic packets silently dropped; unknown type, payload on PING, response type and STREAM type get NACKs; all counted |
| IT-DG-05 | `test_repeated_requests` | 1000 status requests, 1000 responses, sequence numbers echoed |
| IT-DG-06 | `test_subscription_exclusive_and_lease`, `test_lease_not_expired_early` | second subscriber gets BUSY; a foreign unsubscribe is ignored; lease expires only after its period; a new subscriber is then accepted |
| IT-DG-07 | `test_can_send_allowed`, `test_can_send_denied`, `test_can_send_queue_full`, `test_can_send_to_bus_off_channel` | ACK and frame sent; ROUTE_DENIED ×2, INVALID_FRAME ×2, BAD_PAYLOAD; QUEUE_FULL after LEN+1; NOT_READY when bus-off |
| IT-DG-08 | `test_sim_inject_not_built` | SIM_INJECT_CAN is `UNKNOWN_TYPE` when not configured |

### `gateway.integration.safe_state` and `gateway.integration.eth_link`

| ID | Test | Expected result |
|---|---|---|
| IT-SAFE-01 | `safe_state.test_invalid_config_enters_safe_state` | `gw_app_init(shadowed table)` → `-EINVAL`, SAFE, `can_start` never called, `CFG_INVALID` active with detail, GET_STATUS answers SAFE, CAN_SEND NOT_READY, SAFE latched |
| IT-ETH-01 | `eth_link.test_interface_down_and_up` | `net_if_down` → Ethernet DOWN, `ETH_LINK_DOWN`, DEGRADED; `net_if_up` → UP, cleared, RUNNING |

## Host tool tests (pytest, `tools/tests`)

| ID | Tests | Expected result |
|---|---|---|
| PY-CFG-01 | `test_shipped_configs_are_valid`, `test_invalid_examples_are_rejected`, `test_invalid_examples_exist` | shipped configurations pass; all six invalid examples fail |
| PY-CFG-02 | `test_rule_errors` (16 cases), `test_top_level_errors`, `test_max_routes_limit`, `test_defaults_applied` | each schema or semantic error is reported with a message |
| PY-CFG-03 | `test_generate_c`, `test_generate_fails_on_invalid`, `test_cli_validate_exit_codes` | generated C content; no output on error; exit codes 0/1/2 |
| PY-CLI-01 | `test_stat_names_match_firmware`, `test_fault_names_match_firmware`, `test_error_codes_match_firmware` | client tables parsed against the C headers stay in sync |
| PY-CLI-02 | `test_encode_decode_roundtrip`, `test_decode_rejects`, `test_frame_body_layout`, `test_parse_stream` | wire format identical to the firmware |

## End-to-end tests (pytest, `tests/e2e`)

Built with `tests/e2e/e2e.conf` (lease 2 s, health period 200 ms).

| ID | Test | Expected result |
|---|---|---|
| E2E-01 | `test_ping_reports_version` | firmware 0.1.0, protocol 1 |
| E2E-02 | `test_status_running` | RUNNING, both channels error-active, Ethernet UP, 7 routes |
| E2E-03 | `test_can_rx_forwarded_to_can_and_stream` | injected 0x100 → one stream frame with identical data, `can1_tx_ok=1` |
| E2E-04 | `test_extended_id_stream` | 29-bit frame streamed with the EXT flag |
| E2E-05 | `test_unknown_and_blocked_ids_not_forwarded` | nothing streamed or sent; unmatched=2, dropped=1 |
| E2E-06 | `test_invalid_can_frame_counted` | 11-bit ID 0x900 and an FD-flagged frame rejected; `INVALID_FRAME`=2 |
| E2E-07 | `test_eth_to_can_policy` | allowed send → can1; two ROUTE_DENIED |
| E2E-08 | `test_malformed_datagrams` (10 cases) | silent for bad magic, short or empty; correct NACK code otherwise; gateway stays responsive |
| E2E-09 | `test_repeated_requests` | 500 consecutive status requests answered |
| E2E-10 | `test_burst_streamed_without_loss` | 200 frames streamed in order, zero drops |
| E2E-11 | `test_second_subscriber_rejected` | BUSY |
| E2E-12 | `test_subscription_lease_expires` | lease 2000 ms; expired after ~2.6 s; `DIAG_LEASE_TIMEOUT`; frames afterwards counted `eth_no_subscriber` |
| E2E-13 | `test_response_timeout_reported_by_client` | client raises `ResponseTimeout` within 1 s, no hang |
| E2E-14 | `test_seq_echo` | raw socket: sequence 0xBEEF echoed |
| E2E-15 | `test_e2e_eth_recovery.py::test_bind_failure_retry_and_recovery` | port occupied → `diag socket setup failed`, CAN started anyway; after the port is released → listening, `ETH_INIT` counted once and inactive, RUNNING |

## Hardware tests (to be executed on Nucleo-F767ZI)

| ID | Prerequisites | Procedure | Expected result |
|---|---|---|---|
| TP-HW-01 | board, USB | `west flash`; open the console | boot log: 7 rules, `2 of 2 CAN channels started`, server listening |
| TP-HW-02 | transceivers, USB-CAN on both buses at 500 kbit/s | `cansend can0 100#1122334455667788` on bus 0 | identical frame on bus 1 (`candump`); `can1_tx_ok` +1. Confirms the CAN2 overlay node. |
| TP-HW-03 | as TP-HW-02 + Ethernet | `diagnostic_client.py --host 192.168.10.50 monitor` while sending 0x100 | stream frames received |
| TP-HW-04 | as TP-HW-02 | short CANH–CANL on bus 1 while traffic is routed to it; remove the short | `CAN_BUS_OFF` active, DEGRADED; after removal: cleared, RUNNING, forwarding resumes |
| TP-HW-05 | Ethernet | unplug and replug the cable during CAN traffic | `ETH_LINK_DOWN` set and cleared; CAN forwarding uninterrupted |
| TP-HW-06 | `stack-analysis.conf` build | 60 s of `cangen can0 -g 1 -I 100 -L 8` plus 10 status requests per second | record drops, queue peaks and thread analyzer output; all stacks < 75 % used (REQ-NF-04) |
| TP-HW-07 | logic analyser or second adapter with timestamps | measure the time from a frame on bus 0 to the same frame on bus 1 | latency distribution recorded (REQ-NF-05) |
