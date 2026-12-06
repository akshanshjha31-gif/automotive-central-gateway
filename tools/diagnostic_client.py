#!/usr/bin/env python3
# Copyright (c) 2026 Akshansh Jha
# SPDX-License-Identifier: Apache-2.0
"""Host-side client for the gateway diagnostic protocol (UDP).

Library use:
    from diagnostic_client import GatewayClient
    with GatewayClient("192.168.10.50") as gw:
        print(gw.status())

Command line:
    diagnostic_client.py --host 192.168.10.50 status
    diagnostic_client.py stats | faults | routes | ping | reset
    diagnostic_client.py send --iface can1 --id 0x301 --data 0102
    diagnostic_client.py monitor --duration 10

The protocol is application specific (see docs/diagnostic_protocol.md);
it is not UDS or DoIP.
"""

from __future__ import annotations

import argparse
import collections
import json
import socket
import struct
import sys
import time
from dataclasses import dataclass

MAGIC = 0x4757
VERSION = 0x01
HDR = struct.Struct(">HBBHH")
RESP_BIT = 0x80
MAX_PACKET = 512
DEFAULT_PORT = 47000

PING, GET_STATUS, GET_STATS, GET_FAULTS, RESET_STATS, GET_ROUTE_STATS = 0x01, 0x02, 0x03, 0x04, 0x05, 0x06
SUBSCRIBE, UNSUBSCRIBE, CAN_SEND = 0x10, 0x11, 0x20
STREAM_FRAME, SIM_INJECT_CAN, NACK = 0x40, 0x70, 0x7F

IFACES = {"can0": 0, "can1": 1, "eth": 2}
IFACE_NAMES = {v: k for k, v in IFACES.items()}
FLAG_EXT, FLAG_RTR = 0x01, 0x02

ERRORS = {
    0x01: "BAD_VERSION",
    0x02: "BAD_LENGTH",
    0x03: "UNKNOWN_TYPE",
    0x04: "BAD_PAYLOAD",
    0x05: "ROUTE_DENIED",
    0x06: "BUSY",
    0x07: "QUEUE_FULL",
    0x08: "NOT_READY",
    0x09: "INVALID_FRAME",
}
SYS_STATES = ["INIT", "RUNNING", "DEGRADED", "SAFE"]
CH_STATES = ["DOWN", "ERROR_ACTIVE", "ERROR_WARNING", "ERROR_PASSIVE", "BUS_OFF", "STOPPED"]
ETH_STATES = ["NOT_PRESENT", "NOT_READY", "DOWN", "UP"]

# Must match enum gw_stat in include/gw/gw_stats.h (checked by a test)
STAT_NAMES = [
    "can0_rx",
    "can0_tx_ok",
    "can0_tx_err",
    "can0_tx_timeout",
    "can0_txq_drop",
    "can1_rx",
    "can1_tx_ok",
    "can1_tx_err",
    "can1_tx_timeout",
    "can1_txq_drop",
    "rxq_drop",
    "frame_invalid",
    "route_forwarded",
    "route_dropped_by_rule",
    "route_unmatched",
    "eth_stream_tx",
    "eth_stream_drop",
    "eth_no_subscriber",
    "diag_rx",
    "diag_tx",
    "diag_invalid",
    "diag_nack",
    "eth_can_send_ok",
    "eth_can_send_denied",
    "rxq_peak",
    "can0_txq_peak",
    "can1_txq_peak",
    "streamq_peak",
]
# Must match enum gw_fault in include/gw/gw_fault.h (checked by a test)
FAULT_NAMES = [
    "NONE",
    "CFG_INVALID",
    "CAN_INIT",
    "CAN_BUS_OFF",
    "CAN_ERROR_PASSIVE",
    "CAN_TX_ERROR",
    "CAN_TX_TIMEOUT",
    "RX_QUEUE_OVERFLOW",
    "TX_QUEUE_OVERFLOW",
    "STREAM_QUEUE_OVERFLOW",
    "INVALID_FRAME",
    "INVALID_DIAG_PACKET",
    "ETH_INIT",
    "ETH_LINK_DOWN",
    "DIAG_LEASE_TIMEOUT",
    "INTERNAL",
]


class GatewayError(Exception):
    """Base class for client errors."""


class NackError(GatewayError):
    def __init__(self, req_type: int, code: int):
        self.req_type = req_type
        self.code = code
        super().__init__(f"NACK for request 0x{req_type:02x}: {ERRORS.get(code, hex(code))}")


class ResponseTimeout(GatewayError):
    pass


class ProtocolError(GatewayError):
    pass


@dataclass
class StreamFrame:
    timestamp_ms: int
    iface: str
    id: int
    ext: bool
    rtr: bool
    data: bytes


def encode(
    msg_type: int,
    seq: int,
    payload: bytes = b"",
    *,
    version: int = VERSION,
    magic: int = MAGIC,
    declared_len: int | None = None,
) -> bytes:
    """Build a datagram. Overrides allow constructing invalid packets for tests."""
    length = len(payload) if declared_len is None else declared_len
    return HDR.pack(magic, version, msg_type, seq & 0xFFFF, length) + payload


def decode(datagram: bytes) -> tuple[int, int, bytes]:
    """Validate a received datagram, return (type, seq, payload)."""
    if len(datagram) < HDR.size:
        raise ProtocolError(f"short datagram ({len(datagram)} bytes)")
    magic, version, msg_type, seq, length = HDR.unpack_from(datagram)
    if magic != MAGIC or version != VERSION:
        raise ProtocolError(f"bad magic/version {magic:#06x}/{version}")
    if length != len(datagram) - HDR.size:
        raise ProtocolError(f"length field {length} != payload {len(datagram) - HDR.size}")
    return msg_type, seq, datagram[HDR.size :]


def frame_body(
    iface: int, can_id: int, data: bytes, ext: bool = False, rtr: bool = False, flags: int | None = None
) -> bytes:
    if flags is None:
        flags = (FLAG_EXT if ext else 0) | (FLAG_RTR if rtr else 0)
    return struct.pack(">BBBBI", iface, flags, len(data), 0, can_id) + bytes(data)


def parse_stream(payload: bytes) -> StreamFrame:
    if len(payload) < 12:
        raise ProtocolError("stream payload too short")
    ts, iface, flags, length, _rsvd, can_id = struct.unpack_from(">IBBBBI", payload)
    data = payload[12:]
    if len(data) != length:
        raise ProtocolError("stream data length mismatch")
    return StreamFrame(
        ts, IFACE_NAMES.get(iface, str(iface)), can_id, bool(flags & FLAG_EXT), bool(flags & FLAG_RTR), data
    )


class GatewayClient:
    """Request/response client. Not thread-safe; one socket per instance."""

    def __init__(
        self, host: str = "127.0.0.1", port: int = DEFAULT_PORT, timeout: float = 0.5, retries: int = 2
    ):
        self.addr = (host, port)
        self.timeout = timeout
        self.retries = retries
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("0.0.0.0", 0))
        self._seq = 0
        self.stream: collections.deque[StreamFrame] = collections.deque()

    def close(self) -> None:
        self.sock.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    # -- transport ---------------------------------------------------------
    def send_raw(self, datagram: bytes) -> None:
        self.sock.sendto(datagram, self.addr)

    def recv_raw(self, timeout: float) -> bytes | None:
        self.sock.settimeout(timeout)
        try:
            data, _ = self.sock.recvfrom(MAX_PACKET + 64)
            return data
        except socket.timeout:
            return None

    def _next_seq(self) -> int:
        self._seq = (self._seq + 1) & 0xFFFF
        return self._seq

    def _await(self, req_type: int, seq: int, timeout: float) -> bytes:
        deadline = time.monotonic() + timeout
        while (left := deadline - time.monotonic()) > 0:
            data = self.recv_raw(left)
            if data is None:
                break
            msg_type, rseq, payload = decode(data)
            if msg_type == STREAM_FRAME:
                self.stream.append(parse_stream(payload))
                continue
            if rseq != seq:
                continue  # late answer to an earlier, retried request
            if msg_type == NACK:
                raise NackError(payload[0], payload[1])
            if msg_type != (req_type | RESP_BIT):
                raise ProtocolError(f"unexpected response type 0x{msg_type:02x}")
            return payload
        raise ResponseTimeout(f"no response to 0x{req_type:02x} (seq {seq})")

    def request(self, req_type: int, payload: bytes = b"", *, retries: int | None = None) -> bytes:
        """Send a request and wait for the matching response.

        Retries are safe for every read-only request. For CAN_SEND and
        SIM_INJECT_CAN pass retries=0 to avoid transmitting a frame twice.
        """
        seq = self._next_seq()
        attempts = 1 + (self.retries if retries is None else retries)
        for _ in range(attempts):
            self.send_raw(encode(req_type, seq, payload))
            try:
                return self._await(req_type, seq, self.timeout)
            except ResponseTimeout:
                continue
        raise ResponseTimeout(f"no response to 0x{req_type:02x} after {attempts} attempt(s)")

    # -- requests ----------------------------------------------------------
    def ping(self) -> dict:
        up, ma, mi, pa, proto = struct.unpack(">IBBBB", self.request(PING))
        return {"uptime_ms": up, "firmware": f"{ma}.{mi}.{pa}", "protocol": proto}

    def status(self) -> dict:
        p = self.request(GET_STATUS)
        (sys_s, c0, c1, eth, active, total, last_code, _r, last_detail, last_up, up, sub, routes, _r2) = (
            struct.unpack(">BBBBIIHHIIIBBH", p)
        )
        return {
            "system_state": SYS_STATES[sys_s] if sys_s < len(SYS_STATES) else sys_s,
            "can0": CH_STATES[c0] if c0 < len(CH_STATES) else c0,
            "can1": CH_STATES[c1] if c1 < len(CH_STATES) else c1,
            "ethernet": ETH_STATES[eth] if eth < len(ETH_STATES) else eth,
            "active_faults": [FAULT_NAMES[i] for i in range(len(FAULT_NAMES)) if active & (1 << i)],
            "fault_total": total,
            "last_fault": {
                "code": FAULT_NAMES[last_code] if last_code < len(FAULT_NAMES) else last_code,
                "detail": last_detail,
                "uptime_ms": last_up,
            },
            "uptime_ms": up,
            "stream_subscribed": bool(sub),
            "route_count": routes,
        }

    def stats(self) -> dict:
        p = self.request(GET_STATS)
        n = p[0]
        values = struct.unpack_from(f">{n}I", p, 4)
        return {(STAT_NAMES[i] if i < len(STAT_NAMES) else f"stat_{i}"): v for i, v in enumerate(values)}

    def faults(self) -> dict:
        p = self.request(GET_FAULTS)
        n = p[0]
        values = struct.unpack_from(f">{n}I", p, 4)
        return {
            (FAULT_NAMES[i] if i < len(FAULT_NAMES) else f"fault_{i}"): v
            for i, v in enumerate(values)
            if i > 0
        }

    def route_stats(self) -> list[int]:
        hits: list[int] = []
        start = 0
        while True:
            p = self.request(GET_ROUTE_STATS, bytes([start]))
            total, _start, count = p[0], p[1], p[2]
            hits += struct.unpack_from(f">{count}I", p, 4)
            start += count
            if count == 0 or start >= total:
                return hits

    def reset_stats(self) -> None:
        self.request(RESET_STATS)

    def subscribe(self) -> int:
        return struct.unpack(">I", self.request(SUBSCRIBE))[0]

    def unsubscribe(self) -> None:
        self.request(UNSUBSCRIBE)

    def can_send(self, iface: str, can_id: int, data: bytes, ext: bool = False, rtr: bool = False) -> None:
        self.request(CAN_SEND, frame_body(IFACES[iface], can_id, data, ext, rtr), retries=0)

    def sim_inject(
        self,
        iface: str,
        can_id: int,
        data: bytes,
        ext: bool = False,
        rtr: bool = False,
        flags: int | None = None,
    ) -> None:
        """native_sim test builds only: inject as if received on a CAN channel."""
        self.request(SIM_INJECT_CAN, frame_body(IFACES[iface], can_id, data, ext, rtr, flags), retries=0)

    def next_stream_frame(self, timeout: float = 1.0) -> StreamFrame | None:
        if self.stream:
            return self.stream.popleft()
        deadline = time.monotonic() + timeout
        while (left := deadline - time.monotonic()) > 0:
            data = self.recv_raw(left)
            if data is None:
                return None
            msg_type, _seq, payload = decode(data)
            if msg_type == STREAM_FRAME:
                return parse_stream(payload)
        return None


def _cmd_monitor(gw: GatewayClient, duration: float) -> int:
    lease_s = gw.subscribe() / 1000.0
    renew_at = time.monotonic() + lease_s / 2
    end = time.monotonic() + duration
    count = 0
    try:
        while time.monotonic() < end:
            if time.monotonic() >= renew_at:
                gw.subscribe()
                renew_at = time.monotonic() + lease_s / 2
            f = gw.next_stream_frame(timeout=0.2)
            if f:
                count += 1
                kind = "R" if f.rtr else "D"
                print(
                    f"{f.timestamp_ms:>10} {f.iface:<5} {f.id:>8X}{'x' if f.ext else ' '} "
                    f"{kind} [{len(f.data)}] {f.data.hex(' ')}"
                )
    finally:
        gw.unsubscribe()
    print(f"# {count} frames in {duration:.1f} s", file=sys.stderr)
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Gateway diagnostic client")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=DEFAULT_PORT)
    ap.add_argument("--timeout", type=float, default=0.5, help="per-attempt response timeout (s)")
    ap.add_argument("--json", action="store_true", help="machine-readable output")
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("ping", "status", "stats", "faults", "routes", "reset"):
        sub.add_parser(name)
    s = sub.add_parser("send", help="Ethernet -> CAN transmission (policy-checked)")
    s.add_argument("--iface", choices=["can0", "can1"], required=True)
    s.add_argument("--id", type=lambda x: int(x, 0), required=True)
    s.add_argument("--data", default="", help="hex bytes, e.g. 0102ff")
    s.add_argument("--ext", action="store_true")
    m = sub.add_parser("monitor", help="subscribe to the CAN -> Ethernet stream")
    m.add_argument("--duration", type=float, default=10.0)
    args = ap.parse_args(argv)

    with GatewayClient(args.host, args.port, args.timeout) as gw:
        try:
            if args.cmd == "monitor":
                return _cmd_monitor(gw, args.duration)
            result = {
                "ping": gw.ping,
                "status": gw.status,
                "stats": gw.stats,
                "faults": gw.faults,
                "routes": lambda: dict(enumerate(gw.route_stats())),
                "reset": lambda: gw.reset_stats() or "ok",
                "send": lambda: gw.can_send(args.iface, args.id, bytes.fromhex(args.data), args.ext) or "ok",
            }[args.cmd]()
        except GatewayError as exc:
            print(f"error: {exc}", file=sys.stderr)
            return 1
    if args.json or not isinstance(result, dict):
        print(json.dumps(result, indent=2) if not isinstance(result, str) else result)
    else:
        width = max(len(str(k)) for k in result)
        for k, v in result.items():
            print(f"{str(k):<{width}}  {v}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
