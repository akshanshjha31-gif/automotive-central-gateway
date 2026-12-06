# SPDX-License-Identifier: Apache-2.0
"""Offline tests for tools/diagnostic_client.py (no gateway needed)."""

import re
import struct
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import diagnostic_client as dc  # noqa: E402


def c_enum(header: str, enum: str, prefix: str) -> list[str]:
    text = (ROOT / "include" / "gw" / header).read_text()
    body = re.search(r"enum %s \{(.*?)\};" % enum, text, re.S).group(1)
    names = re.findall(r"^\s*(%s\w+)" % prefix, body, re.M)
    return [n[len(prefix) :].lower() for n in names if not n.endswith("_COUNT")]


def test_stat_names_match_firmware():
    assert dc.STAT_NAMES == c_enum("gw_stats.h", "gw_stat", "GW_STAT_")


def test_fault_names_match_firmware():
    assert [n.lower() for n in dc.FAULT_NAMES] == c_enum("gw_fault.h", "gw_fault", "GW_FAULT_")


def test_error_codes_match_firmware():
    text = (ROOT / "include" / "gw" / "gw_diag_proto.h").read_text()
    codes = {int(v, 16): n for n, v in re.findall(r"GW_DIAG_E_(\w+) = (0x[0-9A-F]+)", text)}
    for code, name in dc.ERRORS.items():
        assert codes[code] == name


def test_encode_decode_roundtrip():
    d = dc.encode(dc.PING, 0x1234, b"\x01\x02")
    assert d[:8] == bytes([0x47, 0x57, 0x01, 0x01, 0x12, 0x34, 0x00, 0x02])
    assert dc.decode(d) == (dc.PING, 0x1234, b"\x01\x02")


@pytest.mark.parametrize(
    "bad",
    [
        b"\x47\x57",
        dc.encode(dc.PING, 1, magic=0),
        dc.encode(dc.PING, 1, version=2),
        dc.encode(dc.PING, 1, b"\x00", declared_len=2),
    ],
)
def test_decode_rejects(bad):
    with pytest.raises(dc.ProtocolError):
        dc.decode(bad)


def test_frame_body_layout():
    b = dc.frame_body(1, 0x18FEF1AB, b"\xaa\xbb", ext=True)
    assert b == bytes([1, 0x01, 2, 0, 0x18, 0xFE, 0xF1, 0xAB, 0xAA, 0xBB])


def test_parse_stream():
    p = struct.pack(">I", 1234) + dc.frame_body(0, 0x100, b"\x01\x02\x03")
    f = dc.parse_stream(p)
    assert (f.timestamp_ms, f.iface, f.id, f.ext, f.data) == (1234, "can0", 0x100, False, b"\x01\x02\x03")
    with pytest.raises(dc.ProtocolError):
        dc.parse_stream(p[:-1])
