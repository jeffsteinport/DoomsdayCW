#!/usr/bin/env python3
"""Web-page sending enable, lockout, and look-around band changes.

Uses the dummy radio and no keying port. Nothing is transmitted.
"""
from __future__ import annotations

import json
import os
import signal
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
STATION = os.environ.get("DCW_STATION", os.path.join(ROOT, "build", "dcw-station"))


def free_port() -> int:
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


class Station:
    def __init__(self, extra=None):
        self.tmp = tempfile.TemporaryDirectory()
        self.port = free_port()
        cmd = [
            STATION,
            "--demo",
            "--no-llm",
            "--rig-model",
            "dummy",
            "--db",
            os.path.join(self.tmp.name, "log.sqlite"),
            "--config",
            os.path.join(self.tmp.name, "config"),
            "--port",
            str(self.port),
            "--bind",
            "127.0.0.1",
        ]
        if extra:
            cmd.extend(extra)
        self.proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.base = f"http://127.0.0.1:{self.port}"
        deadline = time.time() + 8
        last = None
        while time.time() < deadline:
            try:
                self.get("/api/status")
                return
            except Exception as e:
                last = e
                if self.proc.poll() is not None:
                    out = self.proc.stdout.read() if self.proc.stdout else ""
                    raise RuntimeError(f"station exited early: {out}") from e
                time.sleep(0.1)
        raise RuntimeError(f"station did not start: {last}")

    def close(self):
        if self.proc.poll() is None:
            self.proc.send_signal(signal.SIGINT)
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=3)
        self.tmp.cleanup()

    def get(self, path):
        with urllib.request.urlopen(self.base + path, timeout=5) as r:
            body = r.read().decode()
            return r.status, json.loads(body) if body.startswith("{") or body.startswith("[") else body

    def get_allow_error(self, path):
        try:
            return self.get(path)
        except urllib.error.HTTPError as e:
            body = e.read().decode()
            try:
                parsed = json.loads(body)
            except json.JSONDecodeError:
                parsed = body
            return e.code, parsed


fails = 0
passes = 0


def check(cond, msg):
    global fails, passes
    if cond:
        passes += 1
    else:
        fails += 1
        print("FAIL:", msg)


def wait_rig(st, timeout=6):
    deadline = time.time() + timeout
    last = None
    while time.time() < deadline:
        _, rig = st.get("/api/rig")
        last = rig
        if rig.get("connected"):
            return rig
        time.sleep(0.1)
    raise RuntimeError(f"dummy radio did not connect: {last}")


def test_tx_enable_and_lockout():
    st = Station()
    try:
        _, status = st.get("/api/send/status")
        check(status["tx_enabled"] is False, "sending starts off")
        check(status["lockout"] is False, "lockout starts off")

        code, refused = st.get_allow_error("/api/send?text=hello")
        check(code == 403, f"send refused while off, got {code}")
        check("sending is off" in refused.get("result", "").lower() or "sending is off" in refused.get("result", ""),
              f"send refusal names sending off: {refused}")

        code, no_confirm = st.get_allow_error("/api/tx?on=1")
        check(code == 400, "enable without confirm is refused")
        _, still = st.get("/api/send/status")
        check(still["tx_enabled"] is False, "sending stays off without confirm")

        _, enabled = st.get("/api/tx?on=1&confirm=1")
        check(enabled["ok"] is True and enabled["tx_enabled"] is True, "confirmed enable turns sending on")
        check(enabled["keyer_ready"] is False, "no keyer is opened without a keying port")

        code, nokeyer = st.get_allow_error("/api/send?text=hello")
        check(code == 409, f"send with no keyer is refused, got {code} {nokeyer}")
        check("no keyer" in nokeyer.get("result", "").lower() or "keyer" in nokeyer.get("result", "").lower(),
              f"no-keyer refusal: {nokeyer}")

        _, locked = st.get("/api/lockout?on=1")
        check(locked["lockout"] is True, "lockout can be turned on")
        check(locked["tx_enabled"] is True, "turning lockout on does not turn sending off by itself")
        code, blocked = st.get_allow_error("/api/send?text=hello")
        check(code == 403, "lockout blocks send even when sending is enabled")
        check("lockout" in blocked.get("result", "").lower(), f"lockout refusal: {blocked}")

        _, unlocked = st.get("/api/lockout?on=0")
        check(unlocked["lockout"] is False, "lockout can be turned off")
        check(unlocked["tx_enabled"] is True, "turning lockout off leaves sending as it was")

        _, disabled = st.get("/api/tx?on=0")
        check(disabled["tx_enabled"] is False, "sending can be turned off from the page")
        code, off_again = st.get_allow_error("/api/send?text=hello")
        check(code == 403, "send refused after sending is turned off")

        _, lock_on_again = st.get("/api/lockout?on=1")
        check(lock_on_again["tx_enabled"] is False, "turning lockout on does not enable sending")
        _, lock_off_again = st.get("/api/lockout?on=0")
        check(lock_off_again["tx_enabled"] is False, "turning lockout off does not enable sending")
        check(lock_off_again["lockout"] is False, "lockout is off")
    finally:
        st.close()


def test_enable_tx_flag_still_works():
    st = Station(["--enable-tx"])
    try:
        _, status = st.get("/api/send/status")
        check(status["tx_enabled"] is True, "--enable-tx still turns sending on at start")
        _, disabled = st.get("/api/tx?on=0")
        check(disabled["tx_enabled"] is False, "web page can turn off sending that started with --enable-tx")
    finally:
        st.close()


def test_band_change_stops_lookaround():
    st = Station()
    try:
        wait_rig(st)
        st.get("/api/rig/set?freq=7030000&mode=CW")
        time.sleep(0.2)
        _, started = st.get("/api/survey/start?from=7000000&to=7010000&step=2000")
        check(started.get("ok") is True, f"look-around started: {started}")
        time.sleep(0.4)
        _, during = st.get("/api/survey")
        check(during.get("running") is True, "look-around is running before the band change")
        st.get("/api/rig/listen?freq=14060000")
        deadline = time.time() + 6
        freq = None
        running = True
        while time.time() < deadline:
            _, rig = st.get("/api/rig")
            _, survey = st.get("/api/survey")
            freq = rig.get("freq_hz")
            running = survey.get("running")
            if not running and freq and abs(freq - 14060000) < 10:
                break
            time.sleep(0.2)
        check(running is False, "choosing a frequency stops look-around")
        check(freq is not None and abs(freq - 14060000) < 10,
              f"radio stayed on 20 m after look-around, got {freq}")
        time.sleep(1.0)
        _, rig = st.get("/api/rig")
        check(abs(rig.get("freq_hz", 0) - 14060000) < 10,
              f"radio did not snap back to 40 m, got {rig.get('freq_hz')}")
    finally:
        st.close()


def main():
    if not os.path.exists(STATION):
        print("dcw-station not built:", STATION)
        return 1
    test_tx_enable_and_lockout()
    test_enable_tx_flag_still_works()
    test_band_change_stops_lookaround()
    print(f"{passes} passed, {fails} failed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
