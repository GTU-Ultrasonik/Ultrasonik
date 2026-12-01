"""Gateway tests against mock modules: R5.2, R5.3, R5.4, R5.5, R5.6, R5.7, R5.9 (b)."""
from __future__ import annotations

import asyncio
import json
import random
import socket
import statistics
import time
from pathlib import Path

import aiohttp
import pytest
from conftest import LONG, Harness, run

from gateway.config import GatewayConfig
from gateway.core import Gateway
from gateway.session_log import read_log
from gateway.trace import EVENTS, trace
from ultrasonik_contract import files, jsonmsg


def malformed_datagrams(n: int, seed: int = 52) -> list[bytes]:
    rng = random.Random(seed)
    good = jsonmsg.encode(jsonmsg.make("status", "m3", 1, 1, state="run", fault="none", mode="hold", rpm=1,
                                       bottom_power_pm=1, top_power_pm=0))
    out = []
    kinds = [
        lambda: bytes(rng.getrandbits(8) for _ in range(rng.randint(1, 300))),  # random bytes
        lambda: good[: rng.randint(1, len(good) - 1)],                          # truncated
        lambda: b"[1,2,3]",
        lambda: b'{"type":"status"}',                                           # common fields missing
        lambda: json.dumps({"type": "status", "src": "m3", "session": 1, "t": 1, "state": "dancing",
                            "fault": "none", "mode": "hold", "rpm": 1, "bottom_power_pm": 1,
                            "top_power_pm": 0}).encode(),                       # bad enum
        lambda: json.dumps({"type": "nope", "src": "m3", "session": 1, "t": 1}).encode(),
        lambda: json.dumps({"type": "height", "src": "m2", "session": -4, "t": 1}).encode(),
        lambda: b"{" * 5000,                                                    # oversize / deep
        lambda: b'{"type":"ack","src":"m3","session":1,"t":NaN}',
        lambda: "{\"type\":\"ç\"}".encode("utf-16"),
    ]
    for i in range(n):
        out.append(kinds[i % len(kinds)]())
    return out


# ---------------------------------------------------------------- R5.2
def test_R5_2_ten_thousand_malformed_datagrams_dropped_and_counted(record):
    sent = []
    gw = Gateway(GatewayConfig.load(), lambda d, a: sent.append(d), clock=lambda: 0.0)
    bad = malformed_datagrams(10_000)
    for d in bad:
        gw.on_datagram(d, ("127.0.0.1", 9))
    gw.on_datagram(jsonmsg.encode(jsonmsg.make("model_height", "m4", 3, 5, h_mm=400.0, valid=True)))
    passed = gw.dropped == 10_000 and ("model_height", "m4") in gw.latest
    record("R5.2", "10 000 malformed: all dropped and counted; still running", f"dropped {gw.dropped}", passed,
           f"reasons: {dict(sorted(gw.drop_reasons.items()))}")
    assert passed


def test_R5_2_malformed_over_real_udp_keeps_gateway_running(tmp_path, record):
    async def main():
        h = await Harness(tmp_path).start()
        try:
            async with aiohttp.ClientSession() as s:
                b = await h.browser(s)
                sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                start = h.core.received
                for i, d in enumerate(malformed_datagrams(10_000, seed=7)):
                    sock.sendto(d[:60000], ("127.0.0.1", h.cfg.gateway_port))
                    if i % 10 == 9:
                        # flow control: wait until the gateway has taken what was sent, so no
                        # datagram is lost in the OS buffer (that would test the OS, not the gateway)
                        t_wait = time.monotonic()
                        while h.core.received - start < i + 1 - 5 and time.monotonic() - t_wait < 2:
                            await asyncio.sleep(0.001)
                sock.close()
                await asyncio.sleep(0.5)
                n_data = len(b.of("data"))
                await asyncio.sleep(0.5)
                alive = len(b.of("data")) > n_data
                await b.close()
            return h.core.dropped, alive, h.core.received - start
        finally:
            await h.stop()
    dropped, alive, received = run(main())
    passed = dropped == 10_000 and alive
    record("R5.2", "UDP: 10 000 malformed dropped, live data continues",
           f"dropped {dropped} of {received} received, live {alive}", passed)
    assert passed


# ---------------------------------------------------------------- R5.3
def test_R5_3_browser_delay_two_browsers(tmp_path, record):
    duration = 600.0 if LONG else 30.0

    async def main():
        h = await Harness(tmp_path).start()
        try:
            async with aiohttp.ClientSession() as s:
                b1, b2 = await h.browser(s), await h.browser(s)
                await asyncio.sleep(duration)
                await b1.close()
                await b2.close()
            return b1, b2
        finally:
            await h.stop()
    b1, b2 = run(main())
    delays, firsts, lasts = [], [], []
    for b in (b1, b2):
        d = [t - it["rx"] for t, o in b.msgs if o.get("ws") == "data" for it in o["items"]]
        delays += d
        q = len(d) // 5
        firsts.append(statistics.median(d[:q]))
        lasts.append(statistics.median(d[-q:]))
    delays.sort()
    p95 = delays[int(0.95 * (len(delays) - 1))]
    growth = max(l - f for f, l in zip(firsts, lasts))
    passed = p95 < 100 and growth < 20
    record("R5.3", "p95 delay < 100 ms; no growing delay", f"p95 {p95:.1f} ms, growth {growth:+.1f} ms", passed,
           f"{duration:.0f} s, 2 browsers, {len(delays)} samples; delay = gateway receive -> browser receive"
           + ("" if LONG else "; quick run (set M5_LONG=1 for 10 min)"))
    assert passed


# ---------------------------------------------------------------- R5.4
def test_R5_4_commands_reach_owner_and_are_confirmed(tmp_path, record):
    cases = [("reset", {}, ["m3"]), ("start", {}, ["m3"]), ("set", {"param": "kp", "value": 1.4}, ["m3"]),
             ("set", {"param": "freq_hz", "value": 0.3}, ["m4"]), ("set", {"param": "threshold", "value": 180}, ["m2"]),
             ("recalibrate", {}, ["m2"]), ("mode", {"mode": "sine"}, ["m3", "m4"]), ("stop", {}, ["m3"])]

    async def main():
        h = await Harness(tmp_path).start()
        try:
            async with aiohttp.ClientSession() as s:
                b = await h.browser(s)
                await b.send(ws="control", action="take")
                await asyncio.sleep(0.3)
                results = []
                for i, (cmd, kw, owners) in enumerate(cases):
                    before = {m: len(h.mocks.commands_seen[m]) for m in ("m2", "m3", "m4")}
                    await b.send(ws="cmd", client_req=i, cmd=cmd, **kw)
                    got = await b.wait_for(lambda o: o.get("ws") == "cmd_state" and o.get("client_req") == i
                                           and o["state"] != "pending")
                    reached = sorted(m for m in ("m2", "m3", "m4") if len(h.mocks.commands_seen[m]) > before[m])
                    results.append((cmd, got[1]["state"] if got else None, reached == sorted(owners)))
                await asyncio.sleep(0.2)
                markers = b.events("marker")
                await b.close()
            return results, markers
        finally:
            await h.stop()
    results, markers = run(main())
    ok = all(state == "confirmed" and right for _, state, right in results)
    passed = ok and len(markers) == len(cases)
    record("R5.4", "every command to its owner, ack + marker", f"{sum(1 for r in results if r[1] == 'confirmed')}/"
           f"{len(cases)} confirmed, {len(markers)} markers", passed, "; ".join(f"{c}:{s}" for c, s, _ in results))
    assert passed


def test_R5_4_ignored_command_unconfirmed_after_500ms(tmp_path, record):
    async def main():
        h = await Harness(tmp_path, silent=("m4",)).start()
        try:
            async with aiohttp.ClientSession() as s:
                b = await h.browser(s)
                await b.send(ws="control", action="take")
                await asyncio.sleep(0.2)
                times = []
                for i in range(10):
                    await b.send(ws="cmd", client_req=i, cmd="set", param="freq_hz", value=0.2 + 0.01 * i)
                    p = await b.wait_for(lambda o: o.get("ws") == "cmd_state" and o.get("client_req") == i
                                         and o["state"] == "pending")
                    u = await b.wait_for(lambda o: o.get("ws") == "cmd_state" and o.get("client_req") == i
                                         and o["state"] == "unconfirmed", timeout=2)
                    times.append(u[0] - p[0] if p and u else None)
                await b.close()
            return times
        finally:
            await h.stop()
    times = run(main())
    passed = all(t is not None and 450 <= t <= 550 for t in times)
    record("R5.4", "unconfirmed after 500 ± 50 ms", f"{min(times):.0f}–{max(times):.0f} ms" if all(times) else times,
           passed, "10 commands to a silent mock M4")
    assert passed


# ---------------------------------------------------------------- R5.5
def test_R5_5_one_controller_and_offline_module(tmp_path, record):
    async def main():
        h = await Harness(tmp_path).start()
        try:
            async with aiohttp.ClientSession() as s:
                a, b = await h.browser(s), await h.browser(s)
                await a.send(ws="control", action="take")
                await asyncio.sleep(0.05)
                await b.send(ws="control", action="take")
                await asyncio.sleep(0.2)
                held = h.core.controller == a.hello["client"]
                b_refused = any(o.get("reason") == "control_held" for o in b.of("error"))
                await b.send(ws="cmd", client_req=1, cmd="start")
                await asyncio.sleep(0.2)
                b_cmd_refused = any(o.get("reason") == "not_controller" for o in b.of("error"))
                await a.close()  # controller leaves: control is free again
                await asyncio.sleep(0.2)
                await b.send(ws="control", action="take")
                await asyncio.sleep(0.2)
                handover = h.core.controller == b.hello["client"]
                # stop mock M4 and time until a health event shows it offline
                h.mocks.only.discard("m4")
                t_stop = h.server.clock()
                got = await b.wait_for(lambda o: o.get("ws") == "event" and o["msg"]["type"] == "health"
                                       and o["msg"]["modules"]["m4"]["online"] is False, timeout=6)
                await b.close()
            return held and b_refused and b_cmd_refused and handover, (got[0] - t_stop) if got else None
        finally:
            await h.stop()
    control_ok, offline_ms = run(main())
    passed = control_ok and offline_ms is not None and offline_ms <= 4000
    record("R5.5", "one controller; offline shown within 4 s", f"control ok {control_ok}, offline after "
           f"{offline_ms:.0f} ms" if offline_ms else "not shown", passed)
    assert passed


# ---------------------------------------------------------------- R5.6
def test_R5_6_log_replay_log_again_and_no_commands(tmp_path, record):
    rec_s = 60.0 if LONG else 8.0

    async def record_session():
        h = await Harness(tmp_path / "a").start()
        try:
            async with aiohttp.ClientSession() as s:
                b = await h.browser(s)
                await b.send(ws="control", action="take")
                for i, (c, kw) in enumerate([("reset", {}), ("start", {}), ("set", {"param": "kp", "value": 1.3})]):
                    await asyncio.sleep(rec_s / 4)
                    await b.send(ws="cmd", client_req=i, cmd=c, **kw)
                await asyncio.sleep(rec_s / 4)
                await b.close()
        finally:
            await h.stop()
        return h.server.session_log.path

    async def replay(path: Path):
        h = Harness(tmp_path / "b", replay=path)
        await h.start(run_mocks=False)
        try:
            async with aiohttp.ClientSession() as s:
                b = await h.browser(s)
                await b.send(ws="control", action="take")
                await asyncio.sleep(0.1)
                for i in range(5):  # commands during replay: none may be sent
                    await b.send(ws="cmd", client_req=i, cmd="start")
                await asyncio.wait_for(h.server.replay_done.wait(), timeout=rec_s * 3)
                await asyncio.sleep(0.2)
                refused = sum(1 for o in b.of("cmd_state") if o.get("reason") == "replay_mode")
                await b.close()
            received = 0
            for sock in h.mocks.socks.values():
                while True:
                    try:
                        sock.recvfrom(4096)
                        received += 1
                    except OSError:
                        break
        finally:
            await h.stop()
        return h.server.session_log.path, refused, received, h.core.udp_sent

    first = run(record_session())
    second, refused, received, udp_sent = run(replay(first))

    def ins(p):
        _, recs = read_log(p)
        return [r for r in recs if r["dir"] == "in"]
    a, b = ins(first), ins(second)
    same = [(r["msg"]["type"], r["msg"]["src"], r["msg"]["session"], r["msg"]["t"]) for r in a] == \
           [(r["msg"]["type"], r["msg"]["src"], r["msg"]["session"], r["msg"]["t"]) for r in b]
    a0, b0 = a[0]["rx"], b[0]["rx"]
    err = statistics.median(abs((rb["rx"] - b0) - (ra["rx"] - a0)) for ra, rb in zip(a, b))
    valid = files.validate_log(first) == [] and files.validate_log(second) == []
    passed = same and err < 10 and refused == 5 and received == 0 and udp_sent == 0 and valid
    record("R5.6", "same messages and order; median timing error < 10 ms; no command sent in replay",
           f"{len(a)} msgs same={same}, median err {err:.2f} ms, sent {received}", passed,
           f"{rec_s:.0f} s session; both logs pass the contract validator: {valid}")
    assert passed


# ---------------------------------------------------------------- R5.7
def test_R5_7_gateway_restart_is_harmless(tmp_path, record):
    async def main():
        from gateway.server import GatewayServer
        h = await Harness(tmp_path).start()
        errors_before = h._mock_task.done()
        async with aiohttp.ClientSession() as s:
            b = await h.browser(s)
            log1 = h.server.session_log.path
            port_http, port_udp = h.cfg.http_port, h.cfg.gateway_port
            await h.server.stop()  # gateway killed during a run
            await asyncio.sleep(0.5)
            t_restart = time.monotonic()
            h.cfg.http_port, h.cfg.gateway_port = port_http, port_udp
            await asyncio.sleep(0.01)  # names differ: a new second, or the _1 suffix
            h.server = GatewayServer(h.cfg)
            await h.server.start()
            # the browser reconnects as the dashboard does (retry every 0.5 s)
            live_after = None
            while time.monotonic() - t_restart < 5:
                try:
                    b2 = await h.browser(s)
                    got = await b2.wait_for(lambda o: o.get("ws") == "data", timeout=3)
                    if got:
                        live_after = time.monotonic() - t_restart
                    await b2.close()
                    break
                except aiohttp.ClientError:
                    await asyncio.sleep(0.5)
            await b.close()
        mock_alive = not h._mock_task.done()
        log2 = h.server.session_log.path
        await h.stop()
        return errors_before, mock_alive, log1 != log2 and log2.exists(), live_after
    errors_before, mock_alive, new_log, live_after = run(main())
    passed = not errors_before and mock_alive and new_log and live_after is not None and live_after < 3
    record("R5.7", "modules see no error; new session file; browsers live within 3 s",
           f"mocks running {mock_alive}, new log {new_log}, live after {live_after:.2f} s" if live_after else "no",
           passed)
    assert passed


# ---------------------------------------------------------------- R5.9 (b)
def test_R5_9b_trace_finds_five_events_in_order(tmp_path, record):
    async def main():
        h = await Harness(tmp_path).start()
        try:
            async with aiohttp.ClientSession() as s:
                b = await h.browser(s)
                await b.send(ws="control", action="take")
                await b.send(ws="cmd", client_req=1, cmd="reset")
                await asyncio.sleep(0.3)
                await b.send(ws="cmd", client_req=2, cmd="start")
                await asyncio.sleep(4)  # settle at 500 mm
                await b.send(ws="cmd", client_req=3, cmd="set", param="target_mm", value=300)
                await asyncio.sleep(4)
                await b.close()
        finally:
            await h.stop()
        return h.server.session_log.path
    path = run(main())
    _, recs = read_log(path)
    res = trace(list(recs), param="target_mm")
    passed = res is not None and res.complete and res.in_order
    times = {e: round(res.times[e] - res.times["command"], 1) for e in EVENTS if res and res.times[e] is not None}
    record("R5.9", "trace: five events found in the right order", str(times), passed,
           "session with mock modules and a known change target_mm 500 -> 300")
    assert passed


def test_R5_9b_trace_on_synthetic_session_with_known_times():
    T = {"command": 1000.0, "ack": 1040.0, "target_change": 1070.0, "speed_change": 1103.0, "ball_at_target": 1900.0}
    recs = []

    def st(rx, target, rpm):
        recs.append({"rx": rx, "dir": "in", "peer": "m3", "msg": {"type": "status", "src": "m3", "session": 1, "t": 1,
                     "state": "run", "fault": "none", "mode": "hold", "target_mm": target, "rpm": rpm,
                     "bottom_power_pm": 0, "top_power_pm": 0}})

    def hh(rx, h):
        recs.append({"rx": rx, "dir": "in", "peer": "m2", "msg": {"type": "height", "src": "m2", "session": 1, "t": 1,
                     "raw_mm": h, "raw_valid": True, "filt_mm": h, "vel_mm_s": 0, "filt_valid": True,
                     "bridged": False, "frame": 1, "capture_us": 1, "fps": 60}})
    st(900, 500, 3000)
    hh(950, 500)
    recs.append({"rx": T["command"], "dir": "out", "peer": "m3", "msg": {"type": "command", "src": "m5", "session": 9,
                 "t": 1, "request_id": 77, "cmd": "set", "param": "target_mm", "value": 300}})
    hh(1010, 500)
    st(1030, 500, 3000)
    recs.append({"rx": T["ack"], "dir": "in", "peer": "m3", "msg": {"type": "ack", "src": "m3", "session": 1, "t": 1,
                 "request_id": 77, "cmd": "set", "ok": True, "reason": "ok"}})
    st(T["target_change"], 300, 3000)
    st(T["speed_change"], 300, 2600)
    hh(1500, 400)
    hh(T["ball_at_target"], 315)
    res = trace(recs, request_id=77)
    assert res.complete and res.in_order
    assert res.times == T


def test_module_address_learned_from_its_messages():
    """With host "auto" (the default) commands go to the address the module last sent from;
    before any message from it a command is refused, not sent into the void."""
    sent = []
    gw = Gateway(GatewayConfig.load(), lambda d, a: sent.append(a), clock=lambda: 0.0)
    out = []
    cid = gw.connect(out.append)
    gw.on_client(cid, {"ws": "control", "action": "take"})
    gw.on_client(cid, {"ws": "cmd", "client_req": 1, "cmd": "start"})
    assert any(o.get("reason") == "module_address_unknown" for o in out if o.get("ws") == "cmd_state")
    assert sent == []
    status = jsonmsg.make("status", "m3", 5, 1, state="idle", fault="none", mode="hold", rpm=0,
                          bottom_power_pm=0, top_power_pm=0)
    gw.on_datagram(jsonmsg.encode(status), ("192.168.137.23", 50000))
    gw.on_client(cid, {"ws": "cmd", "client_req": 2, "cmd": "start"})
    assert sent == [("192.168.137.23", 5005)]
