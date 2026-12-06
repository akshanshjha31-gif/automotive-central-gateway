# Automotive Central Gateway ECU (Zephyr RTOS)

A central-gateway firmware for the STM32 Nucleo-F767ZI, written in C on
Zephyr RTOS. It receives frames from two CAN buses, validates them, applies
a build-time-validated routing policy and forwards permitted frames to the
other CAN bus and/or to an Ethernet diagnostic tester. It also exposes
status, statistics and fault information over a small UDP diagnostic
protocol.

> **Project status:** implemented and verified in simulation
> (`native_sim`) with 154 automated tests. The firmware **builds** for
> Nucleo-F767ZI but has **not yet been run on hardware**. See
> [limitations](docs/limitations.md) and the
> [verification report](docs/verification_report.md).

## Features

* **CAN**: two channels through the Zephyr CAN API, 11- and 29-bit IDs,
  frame validation (CAN FD rejected), bounded queues, per-channel counters,
  and error-state and bus-off handling.
* **Routing**: first-match rules on source interface, ID/mask, std/ext,
  data/RTR and length window. Rules either forward (to any set of
  destinations) or drop. The policy is deny-by-default.
* **Safe configuration**: the policy is written in YAML and validated at
  build time (shadowed rules, loops, contradictions, ranges), then
  compiled into a `const` C table. The firmware re-validates the table at
  start-up and enters **SAFE** state if it is invalid.
* **Ethernet**: CAN→Ethernet streaming to one subscriber with a lease,
  and Ethernet→CAN transmission only where the policy allows it.
* **Diagnostics**: status, statistics, fault counters and per-rule hit
  counts, with defined NACK codes.
* **Fault management**: 15 structured fault codes, event vs. condition
  semantics, and bounded recovery (socket retry with backoff, interface
  loss, bus-off, lease expiry).
* **Tooling**: Python diagnostic client and CLI, configuration
  validator/generator, a one-command test runner, and GitHub Actions CI.

## Technology

C17 · Zephyr RTOS v4.4.2 · Zephyr SDK 1.0.1 · STM32F767 (bxCAN, RMII
Ethernet) · DeviceTree / Kconfig · Ztest + Twister · Python 3 (pytest,
PyYAML) · GitHub Actions

## Architecture

```mermaid
flowchart LR
    BUS0[(CAN bus 0)] --> C0[CAN1 RX ISR]
    BUS1[(CAN bus 1)] --> C1[CAN2 RX ISR]
    C0 & C1 -->|K_NO_WAIT| RQ[[RX queue]]
    RQ --> R["gw_router thread<br/>validate → lookup → deliver"]
    T[(const routing table<br/>from routes.yaml)] --> R
    R --> TQ0[[TX queue 0]] --> TX0[gw_can_tx0] --> BUS0
    R --> TQ1[[TX queue 1]] --> TX1[gw_can_tx1] --> BUS1
    R --> SQ[[stream queue]] --> ST[gw_stream] -->|UDP| PC[Diagnostic tester]
    PC -->|UDP requests| D[gw_diag] -->|CAN_SEND, policy-checked| TQ0 & TQ1
    H[health work item] -.-> R & D
```

The routing, validation, statistics, fault and protocol code
(`src/core`) has no driver or socket dependency, so it is tested in
isolation. Thread priorities, stack sizes, queue ownership and the
recovery strategy for each fault are documented in
[docs/architecture.md](docs/architecture.md).

## Repository layout

```
├── west.yml                 west manifest (pins Zephyr v4.4.2)
├── CMakeLists.txt, Kconfig, Kconfig.gateway, prj.conf
├── boards/                  nucleo_f767zi + native_sim overlays/configs
├── cmake/gateway.cmake      shared sources + routing-table generation
├── config/                  routes.yaml (production), examples, invalid examples
├── include/gw/              public module headers
├── src/
│   ├── core/                frame, route, stats, fault, diag protocol (hardware-free)
│   ├── can/                 Zephyr CAN API layer
│   ├── routing/             RX queue + routing thread
│   ├── diagnostics/         request handler, UDP transport
│   ├── health/              state, recovery, lease supervision
│   └── app/, main.c         start-up sequence
├── tests/
│   ├── unit/core            Ztest unit tests
│   ├── integration/         Ztest with fake CAN controllers / NSOS sockets
│   └── e2e/                 pytest against the running native_sim firmware
├── tools/                   configuration_validator.py, diagnostic_client.py, test_automation.py
├── docs/                    requirements, architecture, protocol, tests, limitations …
└── .github/workflows/ci.yml
```

## Quick start

Full instructions are in [docs/build_and_flash.md](docs/build_and_flash.md).
This assumes Zephyr SDK 1.0.1 is installed:

```bash
mkdir gw-ws && cd gw-ws
git clone <repo-url> automotive-central-gateway
pip install west && west init -l automotive-central-gateway && west update --narrow -o=--depth=1
pip install -r zephyr/scripts/requirements-base.txt -r zephyr/scripts/requirements-build-test.txt \
            -r zephyr/scripts/requirements-run-test.txt -r automotive-central-gateway/tools/requirements.txt

# Hardware target (compiles; not yet run on a board)
west build -p -b nucleo_f767zi automotive-central-gateway -d build/f767
west flash -d build/f767

# Simulation: runs on the host, diagnostics on UDP 127.0.0.1:47000
west build -p -b native_sim/native/64 automotive-central-gateway -d build/sim
./build/sim/zephyr/zephyr.exe &
python3 automotive-central-gateway/tools/diagnostic_client.py status
```

## Configuration example

```yaml
version: 1
routes:
  - name: engine_status            # can0 0x100, 8 bytes -> body bus + tester
    src: can0
    id: 0x100
    len: 8
    dst: [can1, eth]
  - name: block_powertrain_diag    # 0x7E0..0x7EF never leaves can0
    src: can0
    id: 0x7E0
    mask: 0x7F0
    frame_type: any
    action: drop
  - name: tester_to_body           # tester may send 0x300..0x30F to can1 only
    src: eth
    id: 0x300
    mask: 0x7F0
    dst: [can1]
```

```bash
python3 tools/configuration_validator.py validate config/routes.yaml config/examples/invalid/*.yaml
```

The full policy and its semantics are in
[docs/routing_design.md](docs/routing_design.md).

## Diagnostic tool

```bash
python3 tools/diagnostic_client.py --host 192.168.10.50 status
python3 tools/diagnostic_client.py stats
python3 tools/diagnostic_client.py routes           # per-rule hit counters
python3 tools/diagnostic_client.py faults
python3 tools/diagnostic_client.py send --iface can1 --id 0x301 --data 0102
python3 tools/diagnostic_client.py monitor --duration 30
```

Example output from the native_sim firmware:

```
system_state       RUNNING
can0               ERROR_ACTIVE
can1               ERROR_ACTIVE
ethernet           UP
active_faults      []
fault_total        0
last_fault         {'code': 'NONE', 'detail': 0, 'uptime_ms': 0}
uptime_ms          1600
stream_subscribed  False
route_count        7
```

The wire format is specified in
[docs/diagnostic_protocol.md](docs/diagnostic_protocol.md). It is an
application-specific protocol, **not** UDS or DoIP.

## Testing

```bash
cd automotive-central-gateway
python3 tools/test_automation.py        # config, tools, ztest, e2e, build
```

| Level | Cases | Result (2026-12-06, fresh clone) |
|---|---|---|
| Configuration validation | 2 valid + 6 invalid files | PASS |
| Host tool tests (pytest) | 41 | PASS |
| Ztest unit + integration (Twister, native_sim) | 89 | PASS |
| End-to-end over UDP (native_sim firmware) | 24 | PASS |
| Nucleo-F767ZI build | 0 warnings | PASS |
| Hardware tests TP-HW-01…07 | – | **not executed** |

Details: [test plan](docs/test_plan.md) · [test results](docs/test_results.md)
· [traceability matrix](docs/traceability.md).

## Documentation

| Document | Content |
|---|---|
| [requirements.md](docs/requirements.md) | 39 requirements with acceptance criteria and verification method |
| [architecture.md](docs/architecture.md) | modules, threads, priorities, stacks, message ownership, fault recovery |
| [routing_design.md](docs/routing_design.md) | rule model, validation, loop prevention, YAML schema |
| [diagnostic_protocol.md](docs/diagnostic_protocol.md) | packet formats, message types, errors, timeouts, examples |
| [build_and_flash.md](docs/build_and_flash.md) | pinned versions, setup, build, flash, test commands |
| [hardware_setup.md](docs/hardware_setup.md) | wiring, transceivers, network, bench procedure |
| [test_plan.md](docs/test_plan.md) / [test_results.md](docs/test_results.md) | test IDs, expected and observed results |
| [traceability.md](docs/traceability.md) | requirement → implementation → test → status |
| [limitations.md](docs/limitations.md) | what is not done, not verified, or out of scope |
| [verification_report.md](docs/verification_report.md) | final verification summary and remaining work |

## Known limitations (summary)

* Not yet run on hardware. The CAN2 devicetree node is added by this
  project and is unverified.
* Classic CAN only, two channels, software filtering, at most 64 rules.
* UDP diagnostics only, IPv4 static, **no authentication**. Use only on
  an isolated bench network.
* No functional-safety, cybersecurity or automotive-standard compliance
  is claimed.

See [docs/limitations.md](docs/limitations.md).

## Future improvements

* Hardware bring-up and the TP-HW test campaign, including stack and
  latency measurements.
* Hardware acceptance filters generated from the routing table, to reduce
  RX load.
* SocketCAN-backed simulation (`zephyr,native-linux-can` + `vcan`) for
  testing with `candump` and `cansend`.
* Message timeout supervision per ID, and ID or signal translation.
* Authenticated diagnostics. Runtime policy update with integrity check.

## License

Apache-2.0. See [LICENSE](LICENSE).
