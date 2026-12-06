# SPDX-License-Identifier: Apache-2.0
"""End-to-end tests: Python client <-> UDP (host sockets via NSOS) <->
native_sim gateway firmware (real diagnostic server, router, CAN layer on
emulated CAN controllers). CAN reception is emulated with SIM_INJECT_CAN.
"""

import socket
import struct
import time

import pytest

from diagnostic_client import (
    CAN_SEND,
    GET_STATUS,
    NACK,
    PING,
    GatewayClient,
    NackError,
    ResponseTimeout,
    decode,
    encode,
)

PAYLOAD8 = bytes(range(0x10, 0x18))


def raw_exchange(gw: GatewayClient, datagram: bytes, timeout: float = 0.3):
    gw.send_raw(datagram)
    data = gw.recv_raw(timeout)
    return None if data is None else decode(data)


# E2E-01
def test_ping_reports_version(gw):
    r = gw.ping()
    assert r["firmware"] == "0.1.0"
    assert r["protocol"] == 1


# E2E-02
def test_status_running(gw):
    s = gw.status()
    assert s["system_state"] == "RUNNING"
    assert s["can0"] == "ERROR_ACTIVE" and s["can1"] == "ERROR_ACTIVE"
    assert s["ethernet"] == "UP"
    assert s["active_faults"] == []
    assert s["route_count"] == 7


# E2E-03: CAN -> CAN and CAN -> Ethernet in one pass
def test_can_rx_forwarded_to_can_and_stream(gw):
    gw.subscribe()
    gw.sim_inject("can0", 0x100, PAYLOAD8)
    f = gw.next_stream_frame(1.0)
    assert f is not None, "no stream frame"
    assert (f.iface, f.id, f.ext, f.data) == ("can0", 0x100, False, PAYLOAD8)
    assert gw.next_stream_frame(0.3) is None, "duplicate stream frame"
    st = gw.stats()
    assert st["can0_rx"] == 1
    assert st["can1_tx_ok"] == 1
    assert st["route_forwarded"] == 1
    assert st["eth_stream_tx"] == 1


# E2E-04
def test_extended_id_stream(gw):
    gw.subscribe()
    gw.sim_inject("can0", 0x18FEF1AB, b"\x01\x02\x03", ext=True)
    f = gw.next_stream_frame(1.0)
    assert f is not None and f.ext and f.id == 0x18FEF1AB


# E2E-05
def test_unknown_and_blocked_ids_not_forwarded(gw):
    gw.subscribe()
    gw.sim_inject("can0", 0x555, PAYLOAD8)  # no rule
    gw.sim_inject("can0", 0x7E3, PAYLOAD8)  # drop rule
    gw.sim_inject("can1", 0x100, PAYLOAD8)  # wrong source bus
    assert gw.next_stream_frame(0.5) is None
    st = gw.stats()
    assert st["route_unmatched"] == 2
    assert st["route_dropped_by_rule"] == 1
    assert st["can0_tx_ok"] == st["can1_tx_ok"] == 0


# E2E-06
def test_invalid_can_frame_counted(gw):
    gw.sim_inject("can0", 0x900, b"\x00")  # 0x900 > 11-bit
    gw.sim_inject("can0", 0x100, PAYLOAD8, flags=0x04)  # unsupported flag -> treated as CAN FD
    time.sleep(0.1)
    assert gw.stats()["frame_invalid"] == 2
    assert gw.faults()["INVALID_FRAME"] == 2


# E2E-07
def test_eth_to_can_policy(gw):
    gw.can_send("can1", 0x305, b"\xaa\xbb")
    with pytest.raises(NackError) as e:
        gw.can_send("can0", 0x305, b"\xaa")
    assert e.value.code == 0x05  # ROUTE_DENIED
    with pytest.raises(NackError) as e:
        gw.can_send("can1", 0x400, b"\xaa")
    assert e.value.code == 0x05
    time.sleep(0.1)
    st = gw.stats()
    assert st["can1_tx_ok"] == 1 and st["can0_tx_ok"] == 0
    assert st["eth_can_send_ok"] == 1 and st["eth_can_send_denied"] == 2


# E2E-08: malformed datagrams
@pytest.mark.parametrize(
    "name, datagram, expect_err",
    [
        ("bad_magic", encode(PING, 1, magic=0x1234), None),
        ("too_short", b"\x47\x57\x01", None),
        ("empty", b"", None),
        ("bad_version", encode(PING, 2, version=9), 0x01),
        ("len_field_too_big", encode(PING, 3, b"", declared_len=4), 0x02),
        ("len_field_too_small", encode(CAN_SEND, 4, b"\x00" * 9, declared_len=8), 0x02),
        ("oversized", encode(PING, 5, b"\x00" * 600), 0x02),
        ("unknown_type", encode(0x5A, 6), 0x03),
        ("payload_on_ping", encode(PING, 7, b"\x01"), 0x04),
        ("short_can_send", encode(CAN_SEND, 8, b"\x01\x00"), 0x04),
    ],
)
def test_malformed_datagrams(gw, name, datagram, expect_err):
    before = gw.stats()["diag_invalid"]
    resp = raw_exchange(gw, datagram)
    if expect_err is None:
        assert resp is None, f"{name}: gateway must stay silent"
    else:
        msg_type, _seq, payload = resp
        assert msg_type == NACK and payload[1] == expect_err, f"{name}: {resp}"
    assert gw.stats()["diag_invalid"] == before + 1
    assert gw.ping()["protocol"] == 1, "gateway still responsive"


# E2E-09
def test_repeated_requests(gw):
    for _i in range(500):
        gw.status()
    st = gw.stats()
    assert st["diag_rx"] >= 501 and st["diag_invalid"] == 0


# E2E-10
def test_burst_streamed_without_loss(gw):
    gw.subscribe()
    n = 200
    for i in range(n):
        gw.sim_inject("can1", 0x200, struct.pack(">H", i))
    got = []
    while (f := gw.next_stream_frame(0.5)) is not None:
        got.append(struct.unpack(">H", f.data)[0])
    assert got == list(range(n)), "frames lost or reordered"
    st = gw.stats()
    assert st["eth_stream_drop"] == 0 and st["rxq_drop"] == 0


# E2E-11
def test_second_subscriber_rejected(gw):
    gw.subscribe()
    with GatewayClient() as other:
        with pytest.raises(NackError) as e:
            other.subscribe()
        assert e.value.code == 0x06  # BUSY


# E2E-12: lease expiry (build uses CONFIG_GW_DIAG_SUB_LEASE_MS=2000)
def test_subscription_lease_expires(gw):
    lease_ms = gw.subscribe()
    assert lease_ms == 2000
    assert gw.status()["stream_subscribed"]
    time.sleep(lease_ms / 1000 + 0.6)
    s = gw.status()
    assert not s["stream_subscribed"]
    assert gw.faults()["DIAG_LEASE_TIMEOUT"] >= 1
    gw.sim_inject("can0", 0x100, PAYLOAD8)
    assert gw.next_stream_frame(0.3) is None
    assert gw.stats()["eth_no_subscriber"] == 1


# E2E-13
def test_response_timeout_reported_by_client():
    # Nothing listens on this port: the client must time out, not hang
    with GatewayClient(port=47999, timeout=0.1, retries=1) as c:
        t0 = time.monotonic()
        with pytest.raises(ResponseTimeout):
            c.ping()
        assert time.monotonic() - t0 < 1.0


# E2E-14
def test_seq_echo(gw):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(0.5)
    try:
        s.sendto(encode(GET_STATUS, 0xBEEF), ("127.0.0.1", 47000))
        msg_type, seq, _ = decode(s.recvfrom(1024)[0])
        assert msg_type == GET_STATUS | 0x80 and seq == 0xBEEF
    finally:
        s.close()
