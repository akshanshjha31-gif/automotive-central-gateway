# Routing design

## Rule structure

`struct gw_route_rule` (`include/gw/gw_route.h`):

| Field | Meaning |
|---|---|
| `src_if` | `can0`, `can1` or `eth`: the interface the frame arrived on |
| `ext` | 0 = 11-bit identifiers, 1 = 29-bit identifiers |
| `id`, `mask` | a frame matches if `(frame.id & mask) == id`. Bits of `id` outside `mask` are not allowed (ambiguous). |
| `frame_type` | `data`, `rtr` or `any` |
| `min_len`, `max_len` | allowed payload length window (0–8) |
| `action` | `forward` or `drop` |
| `dst_mask` | bit set of destination interfaces (`forward` only) |

The table is an array of rules. **The first rule that matches wins.** A
frame that matches no rule is dropped and counted as `route_unmatched`.
This makes the default policy deny-all.

## From YAML to firmware

```mermaid
flowchart LR
    Y[config/routes.yaml] --> V["configuration_validator.py<br/>(schema + semantic checks)"]
    V -->|invalid| X[build fails with message]
    V -->|valid| G["generated/gw_routes_default.c<br/>const table in flash"]
    G --> B[firmware]
    B --> C["gw_route_table_validate()<br/>at start-up"]
    C -->|invalid| S[SAFE state]
    C -->|valid| R[routing active]
```

* There is no YAML parser on the target. The table is generated C and
  `const`.
* The generated file records the SHA-256 of the source YAML, so it can be
  traced back to its source.
* The Python and C validators apply the same rules. The production table
  is checked by both in the test suites (`test_generated_default_table_is_valid`).
* To build with another policy, pass `west build ... -- -DGW_ROUTES_YAML=path/to/routes.yaml`.

### YAML schema

```yaml
version: 1
routes:
  - name: engine_status     # [A-Za-z_][A-Za-z0-9_]{0,47}, unique
    src: can0               # can0 | can1 | eth
    id: 0x100
    mask: 0x7FF             # default: all bits (exact match)
    ext: false              # default false
    frame_type: data        # data | rtr | any   (default data)
    action: forward         # forward | drop     (default forward)
    dst: [can1, eth]        # forward: >= 1 entry, not src; drop: empty
    len: 8                  # n or [min, max]    (default [0, 8])
```

Unknown keys are errors, so a misspelled `destination:` is rejected rather
than silently ignored.

## Validation rules

| Check | Error (C) | Why |
|---|---|---|
| 1 ≤ rules ≤ `CONFIG_GW_MAX_ROUTES` | `CFG_EMPTY`, `CFG_TOO_MANY` | bounded lookup time |
| valid `src_if`, `action`, `frame_type` | `CFG_SRC_IF`, `CFG_ACTION`, `CFG_FRAME_TYPE` | |
| `id`, `mask` within the 11/29-bit range | `CFG_ID_RANGE` | |
| `id & ~mask == 0` | `CFG_ID_NOT_IN_MASK` | ambiguous rule |
| `min_len ≤ max_len ≤ 8` | `CFG_LEN_RANGE` | |
| forward: `dst_mask ≠ 0`, only valid interfaces | `CFG_DST_EMPTY`, `CFG_DST_INVALID` | |
| forward: `src_if ∉ dst_mask` | `CFG_DST_IS_SRC` | a frame never goes back to its source |
| drop: `dst_mask == 0` | `CFG_DROP_HAS_DST` | contradictory |
| no rule fully covered by an earlier rule | `CFG_SHADOWED` | unreachable rules are configuration mistakes |
| no two forward rules A→B and B→A with overlapping IDs, type and length | `CFG_LOOP` | loop risk |

**Shadowing.** Rule *a* covers rule *b* when they have the same `src_if` and
`ext`, *a* cares about a subset of *b*'s ID bits and agrees with *b* on
those bits, *a*'s type is `any` or equal to *b*'s, and *a*'s length window
contains *b*'s.

**ID overlap.** Two masked patterns overlap if and only if
`((a.id ^ b.id) & a.mask & b.mask) == 0`.

## Loop and duplicate prevention

| Mechanism | Prevents |
|---|---|
| `src_if ∉ dst_mask` (validated) | echoing a frame back onto its source bus |
| first-match lookup | one frame triggering several rules |
| destination bitmask | two copies to the same destination |
| bidirectional-overlap check (validated) | A→B and B→A bridging of the same IDs. With a single gateway a classic CAN controller does not receive its own frames, so no loop forms on the bench. But such a policy creates a loop as soon as a second bridge, a loopback-mode controller or an echoing node exists, and it means the same ID has producers on both buses. It is rejected. |
| Ethernet has no automatic forwarding to Ethernet | `eth → eth` is impossible because `src_if ∉ dst_mask` |

## Forwarding behaviour

For each frame taken from the RX queue, the routing thread does the
following (`gw_router_process`):

1. Validate the frame. If it is invalid: `frame_invalid` + `INVALID_FRAME`.
2. Look up the first matching rule. If there is none: `route_unmatched`.
3. Increment the hit counter of that rule.
4. If the rule is `drop`: `route_dropped_by_rule`.
5. If the rule is `forward`: `route_forwarded` (once per frame), then for
   each destination:
   * CAN: `gw_can_tx_enqueue()`. This is non-blocking. If the queue is full
     or the channel is down or bus-off, the frame is dropped and counted.
   * Ethernet: `gw_diag_stream_enqueue()`. If there is no subscriber, the
     frame is counted as `eth_no_subscriber`. If the queue is full, it is
     counted as `eth_stream_drop`.

Ethernet-to-CAN requests (`CAN_SEND`) are checked synchronously in the
diagnostic thread (`gw_router_eth_to_can`). The frame must be valid, and
the first matching rule must have `src: eth`, `action: forward` and the
requested CAN channel in `dst`. Only that one channel receives the frame.

Worst-case work per frame is one validation, at most
`CONFIG_GW_MAX_ROUTES` (64) rule comparisons and at most three
non-blocking enqueues. The routing thread itself performs no logging.

## Default policy (`config/routes.yaml`)

| # | name | src | IDs | type / len | action → dst |
|---|---|---|---|---|---|
| 0 | engine_status | can0 | 0x100 | data / 8 | can1, eth |
| 1 | vehicle_speed | can0 | 0x101 | data / 2–8 | can1, eth |
| 2 | block_powertrain_diag | can0 | 0x7E0–0x7EF | any | drop |
| 3 | ext_status_group | can0 | 0x18FEF100–0x18FEF1FF (29-bit) | data | eth |
| 4 | door_status | can1 | 0x200 | data / 1–8 | eth |
| 5 | body_to_powertrain_request | can1 | 0x210 | data / 1–4 | can0 |
| 6 | tester_to_body | eth | 0x300–0x30F | data | can1 |

The identifiers are illustrative. They do not come from any real vehicle
or OEM matrix.
