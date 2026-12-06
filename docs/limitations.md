# Limitations and deviations

This is a portfolio and bench project. It is **not** a production
automotive ECU and makes no claim of compliance with ISO 26262, ISO 21434,
AUTOSAR, UDS (ISO 14229), DoIP (ISO 13400) or any OEM specification.

## Not verified on hardware

| Item | Status |
|---|---|
| Flashing and running on Nucleo-F767ZI | **not done**. The firmware compiles and links only. |
| bxCAN driver behaviour (CAN1, CAN2), real bus timing, transceivers | **not tested**. The integration tests use `zephyr,fake-can`. |
| CAN2 devicetree node | added in the board overlay because Zephyr v4.4.2 lacks it for STM32F767. Its values are copied from `stm32f745.dtsi` and are **unverified**. |
| On-board Ethernet (LAN8742A, `eth_stm32_hal`), static IP | **not tested**. On native_sim the UDP path uses host sockets (NSOS), not the Zephyr IP stack or an Ethernet driver. |
| Physical cable unplug | not tested. `eth_link` simulates loss with `net_if_down()`. |
| Bus-off recovery by the real controller | not tested. It depends on automatic recovery in the driver (Zephyr default). The gateway only observes and reports it. |
| Thread stack sizes (REQ-NF-04) | **provisional**. The thread analyzer is not available on native_sim, and the on-target procedure TP-HW-06 is defined but not executed. |
| Latency and throughput (REQ-NF-05) | **not measured**. No timing numbers are claimed. |

## Functional limits by design

* **Classic CAN only.** CAN FD frames are rejected (bxCAN has no FD).
* **Two CAN channels.** The STM32F767 has a third controller (CAN3) that
  is not used.
* **Software filtering.** The controllers accept all frames, and every
  frame costs one routing lookup. Under very high bus load the RX queue
  can overflow. This is detected and counted, not prevented.
* **Linear first-match lookup**, at most 64 rules. This is adequate for
  the size of the bench policy, not for thousands of IDs.
* **No ID or payload translation**, no signal-level gatewaying, no
  timing or period supervision of individual messages, no E2E protection
  (CRC or alive counters).
* **Routing policy is fixed at build time.** There is no runtime update
  and no persistent storage.
* **One stream subscriber at a time**, one CAN frame per UDP datagram (no
  batching).
* **UDP only.** TCP diagnostics are not implemented, because the
  request/response protocol fits in single datagrams and UDP keeps the
  stack small. The blueprint lists TCP as optional.
* **IPv4 only**, static address, no DHCP.
* **Counters wrap** at 2^32. Consumers must compute deltas.
* **Interface mapping is fixed**: `can0`, `can1`, `eth`. Adding a channel
  needs code changes (`GW_CAN_CHANNEL_COUNT`, statistic layout, protocol).

## Security

* The diagnostic protocol has **no authentication, authorisation or
  encryption**. Anyone on the network can read status, reset counters and
  send CAN frames within the `src: eth` routing rules. Use it only on an
  isolated bench network.
* There is no rate limiting of diagnostic requests. Floods are bounded
  only by the single-threaded server.
* There is no secure boot and no firmware signing.

## Test environment caveats

* `native_sim` runs the Zephyr kernel as a Linux process. Thread
  scheduling semantics are preserved, but timing, interrupt latency and
  memory layout differ from the Cortex-M7.
* `SIM_INJECT_CAN` exists only in POSIX builds
  (`depends on ARCH_POSIX`). It cannot be enabled for the hardware target.
* GitHub Actions has not been run from this repository yet. The workflow
  repeats the commands that were executed locally (see
  [test_results.md](test_results.md)).

## Safety

There is no functional-safety analysis (HARA, FMEA, safety goals). SAFE
state here only means "no forwarding with an invalid policy". It is not a
safety-rated mechanism.
