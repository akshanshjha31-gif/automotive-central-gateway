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
    parser.addoption(
        "--gateway-exe",
        default=os.environ.get("GW_SIM_EXE", str(DEFAULT_EXE)),
        help="native_sim zephyr.exe built with tests/e2e/e2e.conf",
    )
    parser.addoption("--gateway-log", default=None, help="file to store the firmware log")


class GatewayProcess:
    """native_sim gateway running as a host process, log captured to a file."""

    def __init__(self, exe: Path, log_path: Path):
        if not exe.exists():
            pytest.fail(f"{exe} not found; build it with: python3 tools/test_automation.py e2e")
        self.log_path = log_path
        self._log = open(log_path, "w")
        self.proc = subprocess.Popen([str(exe)], stdout=self._log, stderr=subprocess.STDOUT)

    def log(self) -> str:
        return self.log_path.read_text(errors="replace")

    def wait_for_log(self, text: str, timeout: float = 15.0) -> bool:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if text in self.log():
                return True
            if self.proc.poll() is not None:
                pytest.fail(f"gateway exited early (rc={self.proc.returncode}), see {self.log_path}")
            time.sleep(0.05)
        return False

    def stop(self) -> None:
        self.proc.terminate()
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.kill()
        self._log.close()


@pytest.fixture(scope="module")
def launch(request, tmp_path_factory):
    """Factory: start gateway processes, all stopped at module teardown."""
    exe = Path(request.config.getoption("--gateway-exe"))
    log_opt = request.config.getoption("--gateway-log")
    started: list[GatewayProcess] = []

    def _launch() -> GatewayProcess:
        if log_opt:
            base = Path(log_opt)
            log_path = base.with_name(f"{base.stem}_{request.module.__name__}_{len(started)}{base.suffix}")
        else:
            log_path = tmp_path_factory.mktemp("gw") / "gateway.log"
        gp = GatewayProcess(exe, log_path)
        started.append(gp)
        return gp

    yield _launch
    for gp in started:
        gp.stop()
        print(f"\nfirmware log: {gp.log_path}")


@pytest.fixture(scope="module")
def gateway(launch):
    gp = launch()
    if not gp.wait_for_log("listening on UDP port"):
        pytest.fail(f"gateway did not start, see {gp.log_path}")
    return gp


@pytest.fixture
def gw(gateway):
    with GatewayClient(timeout=0.5, retries=2) as client:
        client.reset_stats()
        yield client
        try:
            client.unsubscribe()
        except Exception:
            pass
