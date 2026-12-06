# SPDX-License-Identifier: Apache-2.0
"""Fixtures: run the native_sim gateway executable as a host process."""

import os
import subprocess
import sys
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from diagnostic_client import GatewayClient  # noqa: E402

DEFAULT_EXE = ROOT / "build" / "e2e" / "zephyr" / "zephyr.exe"


def pytest_addoption(parser):
    parser.addoption("--gateway-exe", default=os.environ.get("GW_SIM_EXE", str(DEFAULT_EXE)),
                     help="native_sim zephyr.exe built with tests/e2e/e2e.conf")
    parser.addoption("--gateway-log", default=None, help="file to store the firmware log")


@pytest.fixture(scope="session")
def gateway(request, tmp_path_factory):
    exe = Path(request.config.getoption("--gateway-exe"))
    if not exe.exists():
        pytest.fail(f"{exe} not found; build it with: python3 tools/test_automation.py --build")
    log_path = Path(request.config.getoption("--gateway-log") or
                    tmp_path_factory.mktemp("gw") / "gateway.log")
    log = open(log_path, "w")
    proc = subprocess.Popen([str(exe)], stdout=log, stderr=subprocess.STDOUT)
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        if "listening on UDP port" in log_path.read_text(errors="replace"):
            break
        if proc.poll() is not None:
            pytest.fail(f"gateway exited early (rc={proc.returncode}), see {log_path}")
        time.sleep(0.1)
    else:
        proc.kill()
        pytest.fail(f"gateway did not start, see {log_path}")
    yield proc
    proc.terminate()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
    log.close()
    print(f"\nfirmware log: {log_path}")


@pytest.fixture
def gw(gateway):
    with GatewayClient(timeout=0.5, retries=2) as client:
        client.reset_stats()
        yield client
        try:
            client.unsubscribe()
        except Exception:
            pass
