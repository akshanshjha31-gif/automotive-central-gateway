# SPDX-License-Identifier: Apache-2.0
"""Tests for tools/configuration_validator.py (REQ-CFG-01, REQ-CFG-03)."""

import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import configuration_validator as cv  # noqa: E402

TOOL = ROOT / "tools" / "configuration_validator.py"
VALID = [ROOT / "config" / "routes.yaml", ROOT / "config" / "routes.example.yaml"]
INVALID = sorted((ROOT / "config" / "examples" / "invalid").glob("*.yaml"))


def write(tmp_path, text):
    p = tmp_path / "r.yaml"
    p.write_text(text)
    return p


@pytest.mark.parametrize("path", VALID, ids=lambda p: p.name)
def test_shipped_configs_are_valid(path):
    assert cv.load(path)


@pytest.mark.parametrize("path", INVALID, ids=lambda p: p.name)
def test_invalid_examples_are_rejected(path):
    with pytest.raises(cv.ConfigError):
        cv.load(path)


def test_invalid_examples_exist():
    assert len(INVALID) >= 6


@pytest.mark.parametrize(
    "routes, fragment",
    [
        (
            "- {name: a, src: can0, id: 0x100, dst: [can1]}\n- {name: a, src: can0, id: 0x101, dst: [can1]}",
            "duplicate name",
        ),
        ("- {name: a, src: can9, id: 0x100, dst: [can1]}", "src must be"),
        ("- {name: a, src: can0, id: 0x100, dst: [can7]}", "unknown destination"),
        ("- {name: a, src: can0, id: 0x100, dst: [can1, can1]}", "listed twice"),
        ("- {name: a, src: can0, id: 0x100}", "at least one destination"),
        ("- {name: a, src: can0, id: 0x101, mask: 0x700, dst: [can1]}", "outside mask"),
        ("- {name: a, src: can0, id: true, dst: [can1]}", "must be an integer"),
        ("- {name: a, src: can0, id: -1, dst: [can1]}", "non-negative"),
        ("- {name: a, src: can0, id: 0x1, len: [5, 4], dst: [can1]}", "len range"),
        ("- {name: a, src: can0, id: 0x1, len: 9, dst: [can1]}", "len range"),
        ("- {name: a, src: can0, id: 0x1, frame_type: fd, dst: [can1]}", "frame_type"),
        ("- {name: a, src: can0, id: 0x1, action: allow, dst: [can1]}", "action must be"),
        ("- {name: 1bad, src: can0, id: 0x1, dst: [can1]}", "name must match"),
        ("- {src: can0, id: 0x1, dst: [can1]}", "missing required key 'name'"),
        ("- {name: a, src: can0, id: 0x18FEF100, dst: [eth]}", "11-bit"),
        (
            "- {name: a, src: eth, id: 0x300, dst: [can1]}\n- {name: b, src: can1, id: 0x300, dst: [eth]}",
            "opposite directions",
        ),
    ],
)
def test_rule_errors(tmp_path, routes, fragment):
    text = "version: 1\nroutes:\n" + "\n".join("  " + ln for ln in routes.splitlines())
    with pytest.raises(cv.ConfigError, match=fragment):
        cv.load(write(tmp_path, text))


def test_top_level_errors(tmp_path):
    for text, frag in [
        ("version: 2\nroutes: [{name: a, src: can0, id: 1, dst: [can1]}]", "version must be 1"),
        ("version: 1\nroutes: []", "non-empty"),
        ("version: 1\nroutes: [{name: a, src: can0, id: 1, dst: [can1]}]\nextra: 1", "unknown top-level"),
        ("[1, 2]", "mapping"),
        ("version: 1\nroutes: [", "YAML syntax"),
    ]:
        with pytest.raises(cv.ConfigError, match=frag):
            cv.load(write(tmp_path, text))


def test_max_routes_limit(tmp_path):
    rules = "\n".join(f"  - {{name: r{i}, src: can0, id: {i}, dst: [can1]}}" for i in range(5))
    p = write(tmp_path, "version: 1\nroutes:\n" + rules)
    assert len(cv.load(p, max_routes=5)) == 5
    with pytest.raises(cv.ConfigError, match="exceed"):
        cv.load(p, max_routes=4)


def test_defaults_applied(tmp_path):
    (r,) = cv.load(write(tmp_path, "version: 1\nroutes: [{name: a, src: can0, id: 0x10, dst: [eth]}]"))
    assert r.mask == 0x7FF and not r.ext and r.min_len == 0 and r.max_len == 8
    assert r.frame_type == cv.FRAME_TYPES["data"] and r.action == cv.ACTIONS["forward"]
    assert r.dst_mask == 0b100


def test_generate_c(tmp_path):
    out = tmp_path / "gen.c"
    rc = subprocess.run(
        [sys.executable, str(TOOL), "generate", str(VALID[0]), "-o", str(out), "--symbol", "my_tbl"],
        capture_output=True,
        text=True,
    )
    assert rc.returncode == 0, rc.stderr
    c = out.read_text()
    assert "const struct gw_route_table my_tbl" in c
    assert ".id = 0x18fef100U" in c
    assert "GW_IF_BIT(GW_IF_CAN1) | GW_IF_BIT(GW_IF_ETH)" in c
    assert "DO NOT EDIT" in c and "sha256" in c


def test_generate_fails_on_invalid(tmp_path):
    rc = subprocess.run(
        [sys.executable, str(TOOL), "generate", str(INVALID[0]), "-o", str(tmp_path / "x.c")],
        capture_output=True,
        text=True,
    )
    assert rc.returncode == 1
    assert not (tmp_path / "x.c").exists()


def test_cli_validate_exit_codes():
    ok = subprocess.run([sys.executable, str(TOOL), "validate", *map(str, VALID)])
    bad = subprocess.run([sys.executable, str(TOOL), "validate", str(INVALID[0])], capture_output=True)
    missing = subprocess.run(
        [sys.executable, str(TOOL), "validate", "/nonexistent.yaml"], capture_output=True
    )
    assert (ok.returncode, bad.returncode, missing.returncode) == (0, 1, 2)
