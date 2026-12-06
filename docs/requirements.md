# Requirements

Each requirement has an identifier, acceptance criteria and a verification
method. The method is one of:

- **UT**: Ztest unit test on `native_sim` (`tests/unit`)
- **IT**: Ztest integration test on `native_sim` with fake CAN controllers (`tests/integration`)
- **E2E**: host pytest against the running `native_sim` firmware over UDP (`tests/e2e`)
- **PY**: pytest of a host tool (`tools/tests`)
- **B**: build check
- **I**: inspection or review
- **HW**: hardware test (**not yet performed**, see [limitations](limitations.md))

The test identifiers are listed in [test_plan.md](test_plan.md). The final
status of every requirement is in the [traceability matrix](traceability.md).

## CAN communication

| ID | Requirement | Acceptance criteria | Method |
|---|---|---|---|
| REQ-CAN-01 | Receive classic CAN frames on two logical channels (`gw-can0`, `gw-can1`) through the Zephyr CAN API. | Frames delivered by the driver RX callback reach the router with ID, flags, length and data unchanged. | IT, E2E, HW |
| REQ-CAN-02 | Transmit through `can_send()`. The wait for a free TX mailbox is bounded by `CONFIG_GW_CAN_TX_TIMEOUT_MS`. | The frame is sent on the destination channel. A timeout is counted and does not block other channels. | IT, HW |
| REQ-CAN-03 | Validate frames: ID range for 11/29-bit identifiers, length 0–8 and known flags. Reject CAN FD frames. | Invalid frames are counted (`frame_invalid`), raise event fault `INVALID_FRAME` and are not forwarded. | UT, IT, E2E |
| REQ-CAN-04 | Support both standard and extended identifiers and keep them distinct. | An 11-bit rule never matches a 29-bit frame with the same numeric ID, and the reverse also holds. | UT, E2E |
| REQ-CAN-05 | Use one bounded RX queue and one bounded TX queue per channel. The ISR path never blocks. | On overflow the frame is dropped and the drop is counted, the fault is recorded and processing continues. | IT (ST-02, ST-03) |
| REQ-CAN-06 | Keep per-channel counters: rx, tx_ok, tx_err, tx_timeout, txq_drop. | Each counter increments exactly once per corresponding event. | IT |
| REQ-CAN-07 | Report controller error states. While a channel is bus-off its transmissions are discarded, and they resume after recovery. | Bus-off sets `CAN_BUS_OFF` and the system becomes DEGRADED. Recovery clears the fault and forwarding resumes. Recovery is also detected by polling. | IT (FT-05..07), HW |

## Routing

| ID | Requirement | Acceptance criteria | Method |
|---|---|---|---|
| REQ-RT-01 | CAN-to-CAN forwarding between logical channels. | A frame matching a rule is sent on every CAN destination of that rule. | IT, E2E |
| REQ-RT-02 | CAN-to-Ethernet forwarding to the diagnostic stream subscriber. | The subscriber receives a `STREAM_FRAME` with the source interface, ID, flags and data. | IT, E2E |
| REQ-RT-03 | Ethernet-to-CAN transmission (`CAN_SEND`) only if a rule with `src: eth` matches the frame and lists the requested destination. | Otherwise the gateway sends `NACK ROUTE_DENIED` (or `INVALID_FRAME`) and sends nothing on CAN. | IT, E2E |
| REQ-RT-04 | Rule matching on source interface, ID/mask, 11/29-bit, frame type (data/RTR/any) and length window. | Each criterion is shown to include and exclude frames. | UT |
| REQ-RT-05 | Forward and drop rules. A frame that matches no rule is dropped. | Counters `route_forwarded`, `route_dropped_by_rule` and `route_unmatched` increment. | UT, IT, E2E |
| REQ-RT-06 | No duplicate forwarding and never back to the source interface. | First-match semantics and a destination bitmask give exactly one copy per destination. | UT, IT (IT-RT-06), E2E |
| REQ-RT-07 | Forwarding-loop prevention. | Rules that bridge overlapping IDs in both directions between the same interfaces are rejected. So are rules whose destination is their own source. | UT, PY |
| REQ-RT-08 | Runtime diagnostics for routing decisions. | Per-rule hit counters are readable with `GET_ROUTE_STATS`. | IT |
| REQ-RT-09 | Routing logic separate from drivers. | `src/core` has no driver or socket dependency, and the unit tests build without CAN or networking. | I, B |

## Configuration

| ID | Requirement | Acceptance criteria | Method |
|---|---|---|---|
| REQ-CFG-01 | Routing policy is written in YAML, validated at build time and compiled to a `const` C table. No YAML parsing at runtime. | An invalid YAML file fails the build with a message naming the rule. | PY, B |
| REQ-CFG-02 | The compiled table is re-validated at start-up. An invalid table puts the gateway in SAFE state. | In SAFE state CAN is not started, nothing is forwarded, the `CFG_INVALID` fault is active and diagnostics still answer. | IT (safe_state, FT-08) |
| REQ-CFG-03 | Valid and invalid example configurations are provided. | The valid examples pass and every invalid example is rejected. | PY, `test_automation.py config` |
| REQ-CFG-04 | Hardware configuration (DeviceTree, board `.conf`) is separate from routing policy. Queue sizes, timeouts, port, lease, priorities and log level come from Kconfig. | See `Kconfig.gateway`, `boards/` and `config/`. | I, B |

## Ethernet and diagnostics

| ID | Requirement | Acceptance criteria | Method |
|---|---|---|---|
| REQ-ETH-01 | Static IPv4 configuration on the target through Kconfig. | The `nucleo_f767zi` build contains the Ethernet driver and the configured address. | B, HW |
| REQ-DIAG-01 | UDP diagnostic server: one response per valid request. | The responses to `PING`, `GET_STATUS` and the other requests are received by the host client. | E2E |
| REQ-DIAG-02 | Structured packets: magic, version, type, sequence and length, all big-endian. | Encoding is byte-exact and the sequence number is echoed. | UT, E2E |
| REQ-DIAG-03 | Validate incoming packets. | Packets that are too short or have the wrong magic are dropped silently. A bad version, bad length, unknown type or bad payload gets a `NACK`. All are counted. | UT, IT, E2E |
| REQ-DIAG-04 | Report gateway status, statistics, faults and route statistics. | Every field is checked against the firmware state. | IT, E2E |
| REQ-DIAG-05 | Defined timeouts: client response timeout with retries, and the stream subscription lease. | The client times out instead of hanging. The lease expires and a new subscriber is then accepted. | E2E, IT |
| REQ-ETH-05 | Network initialisation failure and interface loss are handled without affecting CAN. | Bind failure: `ETH_INIT` fault, retry with backoff, then recovery. Interface down: `ETH_LINK_DOWN`, DEGRADED state, then recovery. | IT (eth_link), E2E |

## Fault management and health

| ID | Requirement | Acceptance criteria | Method |
|---|---|---|---|
| REQ-FLT-01 | Structured fault codes with per-code counters, an active-fault mask and the last-fault record (code, detail, time). | Event faults are counted on every occurrence. Condition faults are counted on activation only. | UT |
| REQ-FLT-02 | Defined, bounded recovery for each fault category ([architecture.md](architecture.md#fault-handling-and-recovery)). | Recovery is shown for TX errors, bus-off, queue overload, socket failure, interface loss and lease expiry. | IT, E2E |
| REQ-FLT-03 | Predictable state when recovery is impossible. | An invalid configuration leads to SAFE, which is latched until reset. | IT |
| REQ-HLT-01 | Expose the system state (INIT/RUNNING/DEGRADED/SAFE), CAN channel states and the Ethernet state. | `GET_STATUS` matches the injected conditions. | IT, E2E |
| REQ-HLT-02 | Counters are safe to update from ISRs and threads concurrently. | Three threads incrementing the same counter lose no updates. | UT, I |
| REQ-HLT-03 | Defined counter overflow policy: 32-bit, wrapping modulo 2^32. | The wrap is tested. | UT |
| REQ-HLT-04 | Queue utilisation indicators. | The peak gauges for the RX, TX and stream queues reach their capacity under overload. | IT |

## Non-functional

| ID | Requirement | Acceptance criteria | Method |
|---|---|---|---|
| REQ-NF-01 | Driver callbacks never block, and per-frame routing work is bounded. | Only `K_NO_WAIT` puts and atomics run in ISR context. The lookup is O(n) with n ≤ `CONFIG_GW_MAX_ROUTES`. | I |
| REQ-NF-02 | No dynamic memory allocation in gateway code. | There are no `k_malloc`, `malloc` or heap calls under `src/`. | I |
| REQ-NF-03 | Reproducible build for `nucleo_f767zi` with the Zephyr and SDK versions pinned. | Clean build with no warnings. | B |
| REQ-NF-04 | Thread stack sizes verified with the thread analyzer under stress. | Each high-water mark is below 75 % of its stack size. | HW (**open**) |
| REQ-NF-05 | Forwarding latency and throughput measured on hardware. | Measured values are documented. | HW (**open**) |
