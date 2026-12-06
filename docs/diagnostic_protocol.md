# Gateway diagnostic protocol, version 1

This is a small **application-specific** protocol for reading gateway state
and exchanging CAN frames over UDP. It is **not** UDS (ISO 14229), DoIP
(ISO 13400) or any AUTOSAR protocol, and it claims no compliance with
them. The default port, 47000, was chosen so that it does not collide with
the DoIP port 13400.

* Transport: UDP over IPv4. One request datagram produces at most one
  response datagram.
* Byte order: **big-endian** for every multi-byte field.
* Maximum datagram size: 512 bytes (8-byte header + up to 504 bytes of
  payload).
* Reference implementations: `src/core/gw_diag_proto.c` and
  `src/diagnostics/gw_diag_handler.c` (firmware), `tools/diagnostic_client.py`
  (host).

## Header (8 bytes)

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 2 | magic | `0x4757` ("GW") |
| 2 | 1 | version | `0x01` |
| 3 | 1 | type | see below. Response = request type \| `0x80` |
| 4 | 2 | seq | chosen by the client and echoed in the response |
| 6 | 2 | len | payload length. Must equal datagram length − 8 |

## Message types

| Type | Name | Request payload | Response payload |
|---|---|---|---|
| `0x01` | PING | – | `u32 uptime_ms, u8 fw_major, u8 fw_minor, u8 fw_patch, u8 protocol_version` |
| `0x02` | GET_STATUS | – | 32 bytes, see [Status](#status-payload-32-bytes) |
| `0x03` | GET_STATS | – | `u8 n, u8 0, u16 0, u32 counter[n]` in `enum gw_stat` order |
| `0x04` | GET_FAULTS | – | `u8 n, u8 0, u16 0, u32 count[n]` indexed by fault code (index 0 unused) |
| `0x05` | RESET_STATS | – | – (clears counters and fault occurrence counters. Active faults are kept.) |
| `0x06` | GET_ROUTE_STATS | `u8 start` | `u8 total, u8 start, u8 n, u8 0, u32 hits[n]` (n ≤ 64; request again with `start + n` to page) |
| `0x10` | SUBSCRIBE | – | `u32 lease_ms`. Registers the sender address for `STREAM_FRAME`s. |
| `0x11` | UNSUBSCRIBE | – | – (has effect only if sent from the subscribed address) |
| `0x20` | CAN_SEND | frame body | – (accepted for transmission) |
| `0x40` | STREAM_FRAME | (gateway → subscriber only) | `u32 timestamp_ms`, frame body |
| `0x70` | SIM_INJECT_CAN | frame body, `iface` = `can0`/`can1` | – (only in native_sim builds with `CONFIG_GW_DIAG_SIM_INJECT`. Elsewhere `UNKNOWN_TYPE`.) |
| `0x7F` | NACK | – | `u8 request_type, u8 error_code` |

### Frame body

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | iface: 0 = can0, 1 = can1, 2 = eth. For CAN_SEND it is the destination. For STREAM_FRAME it is the source. |
| 1 | 1 | flags: bit 0 = 29-bit ID, bit 1 = RTR. Other bits are invalid. |
| 2 | 1 | len, 0–8 |
| 3 | 1 | reserved, must be 0 |
| 4 | 4 | CAN identifier |
| 8 | len | data |

The body must be exactly `8 + len` bytes.

### Status payload (32 bytes)

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | system state: 0 INIT, 1 RUNNING, 2 DEGRADED, 3 SAFE |
| 1 | 1 | can0 state: 0 DOWN, 1 ERROR_ACTIVE, 2 ERROR_WARNING, 3 ERROR_PASSIVE, 4 BUS_OFF, 5 STOPPED |
| 2 | 1 | can1 state (same encoding) |
| 3 | 1 | Ethernet: 0 NOT_PRESENT, 1 NOT_READY, 2 DOWN, 3 UP |
| 4 | 4 | active-fault bitmask (bit n = fault code n) |
| 8 | 4 | total fault occurrences |
| 12 | 2 | last fault code |
| 14 | 2 | reserved |
| 16 | 4 | last fault detail (code-specific, e.g. `channel << 16 \| errno`) |
| 20 | 4 | last fault uptime (ms) |
| 24 | 4 | current uptime (ms) |
| 28 | 1 | stream subscribed (0/1) |
| 29 | 1 | number of installed routes |
| 30 | 2 | reserved |

Fault codes are listed in `include/gw/gw_fault.h` and in
[architecture.md](architecture.md#fault-handling-and-recovery).

## Error handling

| Condition | Gateway reaction | NACK code |
|---|---|---|
| datagram < 8 bytes, or wrong magic | **no response** (could be unrelated traffic). Counted as `diag_invalid`. | – |
| version ≠ 1 | NACK | `0x01` BAD_VERSION |
| `len` ≠ actual payload, or datagram > 512 bytes | NACK | `0x02` BAD_LENGTH |
| unknown or non-request type | NACK | `0x03` UNKNOWN_TYPE |
| payload on a request that takes none; bad frame body | NACK | `0x04` BAD_PAYLOAD |
| CAN_SEND not permitted by the routing table | NACK | `0x05` ROUTE_DENIED |
| SUBSCRIBE while another client holds an unexpired lease | NACK | `0x06` BUSY |
| destination TX queue full | NACK | `0x07` QUEUE_FULL |
| SAFE state, or destination channel down or bus-off | NACK | `0x08` NOT_READY |
| invalid CAN frame in CAN_SEND (ID range, flags) | NACK | `0x09` INVALID_FRAME |

All malformed packets increment `diag_invalid` and raise event fault
`INVALID_DIAG_PACKET`. Every NACK increments `diag_nack`.

## Timeouts

| Timeout | Default | Where |
|---|---|---|
| Client response timeout per attempt | 0.5 s | `GatewayClient(timeout=…)` |
| Client retries | 2 (read-only requests). 0 for CAN_SEND and SIM_INJECT_CAN, so a frame is never transmitted twice. | `GatewayClient(retries=…)` |
| Stream subscription lease | 10 s (`CONFIG_GW_DIAG_SUB_LEASE_MS`) | firmware. Clients renew at lease/2 (see `diagnostic_client.py monitor`). |
| Lease check period | 1 s (`CONFIG_GW_HEALTH_PERIOD_MS`) | firmware. An expired lease is removed ≤ 1 period late. |
| Socket retry backoff | 1 s doubling to 30 s | firmware |

The firmware never waits for a client, so the processing of each request is
bounded.

## Examples (hex)

Valid requests and responses:

```
PING request, seq 1
47 57 01 01 00 01 00 00

PING response: uptime 1550 ms, firmware 0.1.0, protocol 1
47 57 01 81 00 01 00 08  00 00 06 0e 00 01 00 01

SUBSCRIBE, seq 2
47 57 01 10 00 02 00 00

CAN_SEND seq 7: can1, std ID 0x301, 2 bytes 01 02
47 57 01 20 00 07 00 0a  01 00 02 00 00 00 03 01 01 02
Accepted:
47 57 01 a0 00 07 00 00

STREAM_FRAME: t=1650 ms, from can0, ID 0x100, 8 bytes
47 57 01 40 00 00 00 14  00 00 06 72  00 00 08 00 00 00 01 00  00 01 02 03 04 05 06 07
```

Invalid requests:

```
Version 2                     47 57 02 01 00 03 00 00       -> NACK payload 01 01 (BAD_VERSION)
len says 4, payload empty     47 57 01 01 00 04 00 04       -> NACK payload 01 02 (BAD_LENGTH)
CAN_SEND denied (ID 0x301 to can0):                         -> 47 57 01 7f 00 08 00 02 20 05
Wrong magic                   12 34 01 01 00 05 00 00       -> no response
```

## Security note

The protocol has **no authentication or encryption**. Anyone on the network
segment can read status and, within the routing policy, send CAN frames
through `CAN_SEND`. It is meant for an isolated bench network only (see
[limitations](limitations.md)).
