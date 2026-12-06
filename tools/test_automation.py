#!/usr/bin/env python3
# Copyright (c) 2026 Akshansh Jha
# SPDX-License-Identifier: Apache-2.0
"""Run the project's automated test levels and print a pass/fail summary.

Levels (all by default):
  config   validate shipped YAML configurations, check invalid examples fail
  tools    pytest for host tools (validator, client)
  ztest    Twister: Ztest unit + integration suites on native_sim/native/64
  e2e      build native_sim firmware, run it, pytest over real UDP sockets
  build    compile the firmware for nucleo_f767zi (no hardware needed)

Must be run inside a west workspace with ZEPHYR_BASE resolvable by west.
Results (JUnit XML + logs) are written to --out (default: build/test-results).

Exit status is non-zero if any selected level fails.
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SIM_BOARD = "native_sim/native/64"
HW_BOARD = "nucleo_f767zi"
LEVELS = ["config", "tools", "ztest", "e2e", "build"]


def run(cmd: list[str], log: Path, cwd: Path = ROOT) -> bool:
    print(f"$ {' '.join(cmd)}", flush=True)
    with open(log, "w") as fh:
        proc = subprocess.run(cmd, cwd=cwd, stdout=fh, stderr=subprocess.STDOUT)
    if proc.returncode != 0:
        print(f"  FAILED (rc={proc.returncode}); last lines of {log}:")
        for line in log.read_text(errors="replace").splitlines()[-15:]:
            print(f"    {line}")
    return proc.returncode == 0


def level_config(out: Path) -> bool:
    tool = str(ROOT / "tools" / "configuration_validator.py")
    ok = run(
        [sys.executable, tool, "validate", "config/routes.yaml", "config/routes.example.yaml"],
        out / "config_valid.log",
    )
    invalid = sorted(str(p.relative_to(ROOT)) for p in (ROOT / "config/examples/invalid").glob("*.yaml"))
    for path in invalid:
        rc = subprocess.run(
            [sys.executable, tool, "validate", path], cwd=ROOT, capture_output=True, text=True
        )
        verdict = "rejected" if rc.returncode == 1 else f"NOT rejected (rc={rc.returncode})"
        print(f"  {path}: {verdict}")
        ok &= rc.returncode == 1
    return ok


def level_tools(out: Path) -> bool:
    return run(
        [sys.executable, "-m", "pytest", "-q", "tools/tests", f"--junitxml={out / 'tools.xml'}"],
        out / "tools.log",
    )


def level_ztest(out: Path) -> bool:
    twister_out = out / "twister"
    if twister_out.exists():
        shutil.rmtree(twister_out)
    return run(
        [
            "west",
            "twister",
            "-T",
            str(ROOT / "tests"),
            "-p",
            SIM_BOARD,
            "-O",
            str(twister_out),
            "--inline-logs",
        ],
        out / "ztest.log",
    )


def level_e2e(out: Path, build: bool) -> bool:
    build_dir = ROOT / "build" / "e2e"
    if build and not run(
        [
            "west",
            "build",
            "-p",
            "auto",
            "-b",
            SIM_BOARD,
            "-d",
            str(build_dir),
            str(ROOT),
            "--",
            f"-DEXTRA_CONF_FILE={ROOT / 'tests/e2e/e2e.conf'}",
        ],
        out / "e2e_build.log",
    ):
        return False
    return run(
        [
            sys.executable,
            "-m",
            "pytest",
            "-v",
            "tests/e2e",
            f"--gateway-exe={build_dir / 'zephyr' / 'zephyr.exe'}",
            f"--gateway-log={out / 'e2e_firmware.log'}",
            f"--junitxml={out / 'e2e.xml'}",
        ],
        out / "e2e.log",
    )


def level_build(out: Path) -> bool:
    return run(
        ["west", "build", "-p", "auto", "-b", HW_BOARD, "-d", str(ROOT / "build" / HW_BOARD), str(ROOT)],
        out / "build_hw.log",
    )


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("levels", nargs="*", default=[], help=f"subset of {LEVELS} (default: all)")
    ap.add_argument("--no-build", action="store_true", help="e2e: reuse the existing native_sim build")
    ap.add_argument("--out", type=Path, default=ROOT / "build" / "test-results")
    args = ap.parse_args()
    levels = args.levels or LEVELS
    unknown = [lv for lv in levels if lv not in LEVELS]
    if unknown:
        ap.error(f"unknown level(s) {unknown}; choose from {LEVELS}")
    args.out.mkdir(parents=True, exist_ok=True)

    results: dict[str, tuple[bool, float]] = {}
    for lvl in levels:
        print(f"\n=== {lvl} ===", flush=True)
        t0 = time.monotonic()
        if lvl == "e2e":
            ok = level_e2e(args.out, not args.no_build)
        else:
            ok = globals()[f"level_{lvl}"](args.out)
        results[lvl] = (ok, time.monotonic() - t0)

    print("\n=== summary ===")
    for lvl, (ok, dt) in results.items():
        print(f"  {'PASS' if ok else 'FAIL'}  {lvl:<7} {dt:6.1f} s")
    print(f"  logs: {args.out}")
    return 0 if all(ok for ok, _ in results.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
