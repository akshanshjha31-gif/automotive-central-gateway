# Architecture

## Overview

The gateway connects two classic CAN buses and an Ethernet diagnostic
tester:

| Interface | Role in the default policy | Nucleo-F767ZI | native_sim |
|---|---|---|---|
| `can0` (`gw-can0`) | powertrain bus | CAN1, PD0/PD1 | `zephyr,can-loopback` |
| `can1` (`gw-can1`) | body bus | CAN2, PB12/PB6 | `zephyr,can-loopback` |
| `eth` | diagnostic tester (UDP) | on-board RMII PHY (LAN8742A) | host sockets (NSOS) |

```mermaid
flowchart LR
    subgraph HW["Drivers (Zephyr)"]
        C0[CAN controller 0]
        C1[CAN controller 1]
        NET[Network stack / sockets]
    end
    subgraph RT["Runtime modules"]
        CAN["gw_can<br/>RX callbacks, TX threads"]
        RTR["gw_router<br/>routing thread"]
        DH["gw_diag_handler<br/>requests, subscription"]
        UDP["gw_diag_udp<br/>server + stream threads"]
        HLT["gw_health<br/>periodic work"]
        APP["gw_app<br/>start-up sequence"]
    end
    subgraph CORE["Core library: no drivers, no threads"]
        FR[gw_frame<br/>validation]
        RO[gw_route<br/>validate + lookup]
        ST[gw_stats]
        FA[gw_fault]
        DP[gw_diag_proto<br/>encode/decode]
    end
    GEN[(gw_routes_default<br/>generated from routes.yaml)]
    C0 & C1 -->|RX ISR| CAN
    CAN -->|rx queue| RTR
    RTR -->|tx queue x2| CAN --> C0 & C1
    RTR -->|stream queue| DH --> UDP --> NET
    NET --> UDP -->|request| DH -->|CAN_SEND| RTR
    RTR --> RO & FR
    DH --> DP
    GEN --> RTR
    HLT --> CAN & DH & FA
    CAN & RTR & DH & UDP --> ST & FA
```

## Modules

| Module | Files | Responsibility | Depends on |
|---|---|---|---|
| Core: frame | `src/core/gw_frame.c` | Frame validation | none |
| Core: route | `src/core/gw_route.c` | Table validation (incl. shadowing/loops), first-match lookup | none |
| Core: stats | `src/core/gw_stats.c` | Atomic counters, peak gauges, per-rule hits | kernel atomics |
| Core: fault | `src/core/gw_fault.c` | Fault codes, counters, active mask, last record | atomics, spinlock |
| Core: diag proto | `src/core/gw_diag_proto.c` | Wire encoding/decoding | none |
| CAN interface | `src/can/gw_can.c` | Zephyr CAN API: filters, RX callback, state callback, TX queues and threads | CAN driver API |
| Routing engine | `src/routing/gw_router.c` | Central RX queue, routing thread, Ethernet-to-CAN policy check | core, gw_can, diag stream |
| Diagnostic handler | `src/diagnostics/gw_diag_handler.c` | Request dispatch, status/stats, subscription and lease, stream queue | core, router, health |
| Diagnostic UDP | `src/diagnostics/gw_diag_udp.c` | Sockets, retry with backoff, stream sender | Zephyr sockets |
| Health | `src/health/gw_health.c` | System state, Ethernet state, recovery of condition faults, lease check | all of the above |
| Application | `src/app/gw_app.c`, `src/main.c` | Start-up order, SAFE entry | all |
| Configuration | `config/*.yaml`, `tools/configuration_validator.py` | Policy → validated → generated C | build system |

The core library is compiled into the unit tests without any CAN driver or
network stack. This is how REQ-RT-09 (routing separate from hardware) is
checked.

## Execution contexts

Lower numbers are higher priority. Negative numbers are cooperative.

| Context | Prio | Stack | Input | Output | Blocks on | On failure |
|---|---|---|---|---|---|---|
| CAN RX callback (ISR) | – | ISR | controller | RX queue (`K_NO_WAIT`) | never | drop, `rxq_drop`, `RX_QUEUE_OVERFLOW` |
| CAN state callback (ISR) | – | ISR | controller | channel state (atomic), faults | never | – |
| CAN TX-done callback (ISR) | – | ISR | controller | counters | never | `txN_err`, `CAN_TX_ERROR` |
| `gw_can_tx0`, `gw_can_tx1` | 4 | 1024 | TX queue of the channel | `can_send()` | queue (idle); TX mailbox ≤ `CONFIG_GW_CAN_TX_TIMEOUT_MS` (10 ms) | timeout → `CAN_TX_TIMEOUT`; bus-off → discard + count |
| `gw_router` | 5 | 1536 | RX queue | TX queues, stream queue (`K_NO_WAIT`) | RX queue (idle only) | invalid → count; full destination → count |
| `gw_stream` | 7 | 1536 | stream queue | UDP `sendto` | queue (idle) | send error → `eth_stream_drop` |
| `gw_diag` | 8 | 2048 | UDP socket | UDP socket | `recvfrom` (idle) | socket error → close, reopen with backoff 1–30 s |
| system work queue (health) | −1 (default) | Zephyr default | timer, every `CONFIG_GW_HEALTH_PERIOD_MS` | state, faults | short mutex (lease) | – |
| `main` | default | 2048 | – | starts everything, returns | – | invalid table → SAFE |

### Priority rationale

* **CAN TX (4) above routing (5)**: frames that are already routed are sent
  first, so the TX queues drain before new work is accepted. TX threads
  spend almost all their time blocked on their queue or inside
  `can_send()`, waiting for a hardware mailbox for at most 10 ms.
* **Routing (5) above all Ethernet work (7, 8)**: CAN-to-CAN forwarding
  must not be delayed by diagnostic traffic. Diagnostics are best-effort.
* **Stream (7) above diagnostic server (8)**: forwarded data is
  time-sensitive, but status requests are not.
* **Health on the system work queue**: each run is a few atomic reads plus
  one short mutex section, so it does not need its own thread.

### Stack sizes and how they are verified

| Thread | Size | Evidence so far | Still required |
|---|---|---|---|
| gw_can_tx0/1 | 1024 | `-fstack-usage` (Cortex-M7, `-Os`): app frame 80 B; calls `can_send()` | thread analyzer on target |
| gw_router | 1536 | router frames ≤ 24 B; calls k_msgq, logging-free path | thread analyzer on target |
| gw_diag | 2048 | handler 88 B + diag thread 56 B; calls the socket API | thread analyzer on target |
| gw_stream | 1536 | 64 B; calls the socket API | thread analyzer on target |

Static analysis only covers application frames. Most of the stack is used
inside Zephyr APIs (CAN driver, sockets, logging), so the sizes are
**provisional**. To verify them, build with `stack-analysis.conf`, run the
stress procedure TP-HW-06 and require each high-water mark to stay below
75 % (REQ-NF-04). The thread analyzer is not available on `native_sim`, so
this has not been done yet.

## Data flow and message ownership

* Every queue holds **copies** of `struct gw_frame` (16 bytes). No pointer
  is shared between contexts, and nothing is allocated dynamically. The
  RX callback converts the driver frame into a local copy, and
  `k_msgq_put` copies it again into the queue. After that, the router owns
  its own copy, and each destination queue receives its own copy.
* The routing table is `const` and lives in flash. It is installed once
  before the routing thread starts, and after that it is only read, so
  lookups need no lock.
* Counters and fault state are atomics. The last-fault record is protected
  by a spinlock because it is written from ISRs.
* The subscription (peer address and lease) is protected by one `k_mutex`,
  which has priority inheritance. Holders never block while holding it.
  The router only reads a lock-free `atomic_t` flag to decide whether to
  enqueue.

### Queue overflow behaviour

| Queue | Capacity (Kconfig) | Producer | Overflow |
|---|---|---|---|
| RX | `GW_RX_QUEUE_LEN` = 64 | CAN ISRs, SIM_INJECT | newest frame dropped, `rxq_drop`, `RX_QUEUE_OVERFLOW` |
| TX ×2 | `GW_CAN_TX_QUEUE_LEN` = 32 | router, CAN_SEND | newest dropped, `canN_txq_drop`, `TX_QUEUE_OVERFLOW`; CAN_SEND gets `QUEUE_FULL` |
| stream | `GW_STREAM_QUEUE_LEN` = 32 | router | newest dropped, `eth_stream_drop`, `STREAM_QUEUE_OVERFLOW` |

If a consumer thread is already blocked waiting on the queue, Zephyr hands
the first message directly to that thread. So the effective burst capacity
is the configured length + 1. The integration tests confirm this.

## Start-up sequence and lifecycle

```mermaid
sequenceDiagram
    participant M as main / gw_app_init
    participant H as health
    participant R as router
    participant C as CAN
    participant D as diag UDP
    M->>H: start periodic work (state INIT)
    M->>R: gw_router_init(table)
    alt table invalid
        R-->>M: error, fault CFG_INVALID
        M->>H: enter SAFE (latched)
        Note over C: CAN not started, nothing forwarded
    else table valid
        M->>C: gw_can_init() (filters, callbacks, start, TX threads)
        M->>R: start routing thread
    end
    M->>D: start server + stream threads (bind, retry with backoff)
    M->>H: init done -> RUNNING or DEGRADED
```

There is no shutdown path: an ECU runs until power-off. Every thread loops
forever, and SAFE is left only by a reset.

## Fault handling and recovery

| Fault | Kind | Detection | Reaction | Recovery |
|---|---|---|---|---|
| CFG_INVALID | condition | C validator at start-up | SAFE: no CAN, no forwarding | none (reset with corrected firmware); the build-time validator prevents it |
| CAN_INIT | condition | device not ready, filter or start failure | channel stays DOWN; others run; DEGRADED | none at runtime (reset) |
| CAN_BUS_OFF | condition | state callback, health polling of `can_get_state()` | DEGRADED; TX for that channel discarded and counted | controller automatic bus-off recovery (Zephyr default, not manual mode); health clears the fault when no channel is bus-off |
| CAN_ERROR_PASSIVE | condition | state callback, polling | DEGRADED, forwarding continues | cleared when the channel is error-active or warning again |
| CAN_TX_ERROR | event | `can_send()` return value or TX-done callback | frame dropped, counted | none needed; next frame is attempted normally |
| CAN_TX_TIMEOUT | event | `can_send()` returns `-EAGAIN` after ≤ 10 ms | frame dropped, counted | as above |
| RX/TX/STREAM_QUEUE_OVERFLOW | event | `k_msgq_put` fails | frame dropped, counted | automatic once the consumer catches up |
| INVALID_FRAME | event | frame validation | frame dropped, counted | – |
| INVALID_DIAG_PACKET | event | protocol parser | dropped or NACK, counted | – |
| ETH_INIT | condition | `socket()`/`bind()`/`recvfrom()` failure | DEGRADED; CAN unaffected | retry with backoff 1, 2, 4 … 30 s; cleared on success |
| ETH_LINK_DOWN | condition | health: `net_if_is_up()` false | DEGRADED | cleared when the interface is up |
| DIAG_LEASE_TIMEOUT | event | health: subscription not renewed | subscription removed, stream queue flushed | client subscribes again |
| INTERNAL | event | response buffer overflow (should not happen) | request not answered | – |

No recovery action resets the MCU, re-initialises a controller in a loop
or changes routing policy at runtime. Recovery is limited to waiting for
the driver, retrying a socket with a capped backoff, and clearing fault
flags.

## Hardware dependencies

* CAN: any Zephyr CAN controller driver that supports classic CAN and
  accept-all filters. Hardware filtering is not used because the bxCAN
  filter banks are shared between CAN1 and CAN2. Policy is applied in
  software instead.
* Ethernet: any Zephyr network interface with IPv4/UDP sockets.
* Board specifics live only in `boards/*.overlay` and `boards/*.conf`.
