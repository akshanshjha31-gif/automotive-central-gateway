# Hardware setup (Nucleo-F767ZI)

> **Status: not yet built or tested.** Everything below comes from the
> devicetree used by the build and from the Zephyr board definition. No
> board has been wired, flashed or measured. Check every pin against the
> Nucleo-144 user manual (UM1974) before applying power.

## What runs where

| Item | Hardware bench | native_sim / CI |
|---|---|---|
| CAN controllers | STM32 bxCAN CAN1 + CAN2 | `zephyr,can-loopback` (app) or `zephyr,fake-can` (tests) |
| CAN bus | 2 transceivers + 2 terminated buses | none (frames injected with `SIM_INJECT_CAN`) |
| Ethernet | on-board LAN8742A RMII PHY, RJ45 | host UDP sockets (NSOS), `127.0.0.1` |
| Console | ST-LINK VCP (USART3) | stdout |

## Bill of materials

| Qty | Part | Purpose |
|---|---|---|
| 1 | NUCLEO-F767ZI | gateway ECU |
| 2 | 3.3 V CAN transceiver module, e.g. SN65HVD230 / TCAN1042 (3.3 V I/O) | physical layer for CAN1, CAN2 |
| 2+ | 120 Ω resistor | bus termination (two per bus, one at each end, unless the modules provide them) |
| 1–2 | USB-CAN adapter (e.g. CANable/candleLight, PCAN-USB) | traffic source/sink on each bus |
| 1 | Ethernet cable + host PC | diagnostic tester |

Avoid 5 V-only transceivers such as the TJA1050 unless their RXD output is
level-shifted to 3.3 V.

## CAN wiring

| Gateway channel | STM32 peripheral | RX pin | TX pin | Transceiver |
|---|---|---|---|---|
| `can0` (powertrain) | CAN1 | PD0 | PD1 | RXD ← R, TXD → D |
| `can1` (body) | CAN2 | PB12 | PB6 | RXD ← R, TXD → D |

* Connect transceiver VCC to 3V3 and GND to GND. Tie the standby/RS pin
  low (high-speed mode) if the module exposes it.
* Bitrate: 500 kbit/s on both buses (`bus-speed` in `boards/nucleo_f767zi.overlay`).
* **PB13 must not be used for CAN2 TX.** It is the Ethernet RMII TXD1 pin
  on this board.
* **CAN2 node:** Zephyr v4.4.2 does not describe CAN2 for STM32F765/767
  (only for STM32F745). The overlay adds it using the F745 values
  (`0x40006800`, IRQ 63–66, APB1 bit 26) and sets
  `master-can-reg = <0x40006400>` because CAN2 shares the CAN1 filter banks.
  This must be confirmed on hardware (test TP-HW-02).

## Network configuration

| Setting | Value | Where |
|---|---|---|
| Gateway IPv4 | 192.168.10.50/24 | `boards/nucleo_f767zi.conf` |
| Default gateway | 192.168.10.1 | same |
| Diagnostic port | UDP 47000 | `CONFIG_GW_DIAG_UDP_PORT` |

Set up the host PC with a static address in the same subnet, for example:

```bash
sudo ip addr add 192.168.10.1/24 dev enp3s0
python3 tools/diagnostic_client.py --host 192.168.10.50 status
```

## Bench procedure (to be executed)

The detailed steps are in [test_plan.md](test_plan.md), tests TP-HW-01 to
TP-HW-06:

1. Flash and confirm the boot log shows `2 of 2 CAN channels started` and
   the diagnostic server listening.
2. Send `0x100` (8 bytes) from the USB-CAN adapter on bus 0 and check that
   it appears on bus 1 and in `diagnostic_client.py monitor`.
3. Short CANH/CANL on bus 1 (or disconnect the termination) to provoke
   errors and bus-off. Confirm DEGRADED and `CAN_BUS_OFF`, then confirm
   recovery after the fault is removed.
4. Unplug the Ethernet cable. Confirm that CAN forwarding continues and
   `ETH_LINK_DOWN` is reported after reconnecting.
5. Run a bus load (e.g. `cangen -g 1`) and record drops, peaks and the
   stack high-water marks (`stack-analysis.conf`).
