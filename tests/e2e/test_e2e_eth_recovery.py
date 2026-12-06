# SPDX-License-Identifier: Apache-2.0
"""End-to-end: diagnostic socket cannot be opened at start-up (port in use),
the gateway keeps routing, retries with bounded backoff and recovers once
the port is free. (REQ-ETH-05, REQ-FLT-02)
"""

import socket
import time

from diagnostic_client import DEFAULT_PORT, GatewayClient


def test_bind_failure_retry_and_recovery(launch):
    blocker = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    blocker.bind(("0.0.0.0", DEFAULT_PORT))
    try:
        gp = launch()
        assert gp.wait_for_log("diag socket setup failed", timeout=10), "bind failure not reported"
        assert "2 of 2 CAN channels started" in gp.log(), "CAN must start regardless"
    finally:
        blocker.close()

    # Backoff is 1 s, 2 s, 4 s ...: recovery must happen within a few seconds
    assert gp.wait_for_log("listening on UDP port", timeout=10), "no recovery"
    with GatewayClient(timeout=0.5) as gw:
        s = gw.status()
        assert s["ethernet"] == "UP"
        assert "ETH_INIT" not in s["active_faults"]
        assert gw.faults()["ETH_INIT"] == 1, "transition counted once"
        assert s["system_state"] == "RUNNING"
