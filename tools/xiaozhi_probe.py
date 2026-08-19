#!/usr/bin/env python
"""Probe the official XiaoZhi (api.tenclass.net) activation + WebSocket
protocol from a PC, without any ESP32 firmware.

Answers the open question in docs/XIAOZHI_PORT_PLAN.md #4 item 3: does the
server tolerate a WebSocket connection that completes the `hello` handshake
and then sends nothing else (no `listen.start`, no audio frames)? The
official firmware never does this -- it always auto-starts listening right
after hello -- so the answer isn't in any client source code, only in
observed server behavior.

Endpoint, headers, and message shapes are taken directly from the official
78/xiaozhi-esp32 source (main/ota.cc, main/boards/common/board.cc,
main/protocols/websocket_protocol.cc), not guessed.

Usage:
    python tools/xiaozhi_probe.py                  # first run: registers a
                                                     # new test device, prints
                                                     # a binding code
    python tools/xiaozhi_probe.py                  # re-run after binding at
                                                     # https://xiaozhi.me/console/agents
                                                     # to continue to the
                                                     # WebSocket idle test
    python tools/xiaozhi_probe.py --idle-seconds 300

State (device id / client id / activation status) persists in
tools/.xiaozhi_probe_state.json between runs -- same identity is reused so
the second run resumes the same (by-then-bound) device rather than
registering a new one each time.
"""
import argparse
import asyncio
import json
import platform
import sys
import time
import uuid
from pathlib import Path

import requests
import websockets

STATE_PATH = Path(__file__).parent / ".xiaozhi_probe_state.json"
DEFAULT_OTA_URL = "https://api.tenclass.net/xiaozhi/ota/"
APP_VERSION = "0.0.1-probe"


def load_state() -> dict:
    if STATE_PATH.exists():
        return json.loads(STATE_PATH.read_text(encoding="utf-8"))
    return {}


def save_state(state: dict) -> None:
    STATE_PATH.write_text(json.dumps(state, indent=2), encoding="utf-8")


def fake_mac_from_client_id(client_id: str) -> str:
    # Real firmware sends the STA MAC. We don't have real hardware here, so
    # derive a stable-looking locally-administered MAC from the client id
    # instead of a random one each run -- the server keys activation state
    # off (Device-Id, Client-Id) together, so consistency matters more than
    # realism.
    h = client_id.replace("-", "")[:10]
    return "02:" + ":".join(h[i:i + 2] for i in range(0, 10, 2))


def build_system_info_json(client_id: str, device_id: str) -> dict:
    # Shape matches Board::GetSystemInfoJson() in main/boards/common/board.cc.
    # Values are plausible placeholders (this is a PC probe, not real
    # hardware) -- the server appears to key activation off the headers
    # (Device-Id/Client-Id), not this body, but send a well-formed body
    # anyway since CheckVersion() POSTs it.
    return {
        "version": 2,
        "language": "zh-CN",
        "flash_size": 16777216,
        "minimum_free_heap_size": 8000000,
        "mac_address": device_id,
        "uuid": client_id,
        "chip_model_name": "esp32s3",
        "chip_info": {"model": 9, "cores": 2, "revision": 0, "features": 0},
        "application": {
            "name": "esp32-lcd154-xiaozhi-probe",
            "version": APP_VERSION,
            "compile_time": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
            "idf_version": "pc-probe",
            "elf_sha256": "0" * 64,
        },
        "partition_table": [],
        "ota": {"label": "factory"},
        "board": {"type": "touch_lcd_154", "note": "probed from PC, not real firmware"},
    }


def ota_headers(device_id: str, client_id: str) -> dict:
    return {
        "Activation-Version": "1",
        "Device-Id": device_id,
        "Client-Id": client_id,
        "User-Agent": f"esp32-lcd154-xiaozhi-probe/{APP_VERSION} ({platform.system()})",
        "Accept-Language": "zh-CN",
        "Content-Type": "application/json",
    }


def post_ota_check(ota_url: str, device_id: str, client_id: str) -> dict:
    resp = requests.post(
        ota_url,
        headers=ota_headers(device_id, client_id),
        data=json.dumps(build_system_info_json(client_id, device_id)),
        timeout=15,
    )
    print(f"[ota] POST {ota_url} -> HTTP {resp.status_code}")
    resp.raise_for_status()
    return resp.json()


def post_ota_activate(ota_url: str, device_id: str, client_id: str) -> requests.Response:
    url = ota_url if ota_url.endswith("/") else ota_url + "/"
    url += "activate"
    # GetActivationPayload() returns "{}" when the device has no efuse
    # serial number, which is every non-factory-provisioned board -- ours
    # included.
    resp = requests.post(url, headers=ota_headers(device_id, client_id), data="{}", timeout=15)
    print(f"[activate] POST {url} -> HTTP {resp.status_code}")
    return resp


async def probe_websocket(ws_url: str, token: str, device_id: str, client_id: str, idle_seconds: int) -> None:
    headers = {
        "Device-Id": device_id,
        "Client-Id": client_id,
        "Protocol-Version": "1",
    }
    if token:
        headers["Authorization"] = token if " " in token else f"Bearer {token}"

    print(f"[ws] connecting to {ws_url}")
    connect_t0 = time.monotonic()
    async with websockets.connect(ws_url, additional_headers=headers, open_timeout=15) as ws:
        hello = {
            "type": "hello",
            "version": 1,
            "features": {"mcp": True},
            "transport": "websocket",
            "audio_params": {
                "format": "opus",
                "sample_rate": 16000,
                "channels": 1,
                "frame_duration": 60,
            },
        }
        await ws.send(json.dumps(hello))
        print("[ws] sent client hello, waiting for server hello (10s timeout)...")

        try:
            reply = await asyncio.wait_for(ws.recv(), timeout=10)
        except asyncio.TimeoutError:
            print("[ws] RESULT: no server hello within 10s -- handshake itself failed, "
                  "not the idle-after-hello question we're testing.")
            return

        try:
            reply_json = json.loads(reply)
        except json.JSONDecodeError:
            print(f"[ws] RESULT: non-JSON reply to hello: {reply!r}")
            return

        if reply_json.get("type") != "hello":
            print(f"[ws] RESULT: unexpected first message (not hello): {reply_json}")
            return

        handshake_ms = (time.monotonic() - connect_t0) * 1000
        print(f"[ws] server hello received in {handshake_ms:.0f}ms: {reply_json}")
        print(f"[ws] NOW HOLDING CONNECTION IDLE for {idle_seconds}s -- "
              "deliberately not sending listen.start or any audio frame.")
        print("[ws] this is the actual test: does the server disconnect us for staying silent?")

        start = time.monotonic()
        last_report = start
        try:
            while True:
                remaining = idle_seconds - (time.monotonic() - start)
                if remaining <= 0:
                    break
                try:
                    msg = await asyncio.wait_for(ws.recv(), timeout=min(10, remaining))
                    print(f"[ws] +{time.monotonic()-start:.0f}s unsolicited message from server: {msg!r}")
                except asyncio.TimeoutError:
                    pass
                now = time.monotonic()
                if now - last_report >= 30:
                    last_report = now
                    print(f"[ws] +{now-start:.0f}s still connected, no disconnect yet")
        except websockets.exceptions.ConnectionClosed as e:
            elapsed = time.monotonic() - start
            print(f"[ws] RESULT: server closed the connection after {elapsed:.1f}s idle. "
                  f"code={e.code} reason={e.reason!r}")
            return

        print(f"[ws] RESULT: connection survived the full {idle_seconds}s idle window "
              "with hello done and no audio sent. Server tolerates a silent post-handshake session.")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ota-url", default=DEFAULT_OTA_URL)
    parser.add_argument("--idle-seconds", type=int, default=180,
                         help="how long to hold the WebSocket idle after hello (default 180s)")
    args = parser.parse_args()

    state = load_state()
    if "client_id" not in state:
        state["client_id"] = str(uuid.uuid4())
        state["device_id"] = fake_mac_from_client_id(state["client_id"])
        save_state(state)
        print(f"[state] new probe identity: client_id={state['client_id']} device_id={state['device_id']}")
    else:
        print(f"[state] reusing probe identity from {STATE_PATH}: "
              f"client_id={state['client_id']} device_id={state['device_id']}")

    device_id, client_id = state["device_id"], state["client_id"]

    try:
        body = post_ota_check(args.ota_url, device_id, client_id)
    except requests.RequestException as e:
        print(f"[ota] request failed: {e}")
        return 1

    print(json.dumps(body, indent=2, ensure_ascii=False))

    activation = body.get("activation")
    if activation:
        # An `activation` block means this device/client id pair is not yet
        # bound to an account. The response also carries a `websocket`
        # block even in this state (observed: url=wss://api.tenclass.net/xiaozhi/v1/,
        # token="test-token") -- that looks like a generic/anonymous test
        # channel, not this device's real authenticated session, so don't
        # treat its mere presence as "activated". Only proceed past binding
        # once a follow-up OTA check comes back with no `activation` block.
        code = activation.get("code")
        message = activation.get("message")
        print()
        print("=" * 70)
        print("DEVICE NOT YET BOUND. Open https://xiaozhi.me/console/agents,")
        print(f"add a device, and enter this binding code: {code}")
        if message:
            print(f"(server message: {message})")
        print("Then re-run this script (same command) to continue.")
        print("=" * 70)
        state["activation_code"] = code
        save_state(state)
        return 0

    ws_conf = body.get("websocket")
    if not ws_conf:
        print("[ota] response has neither 'activation' nor 'websocket' -- unexpected shape, "
              "see raw JSON above.")
        return 1

    ws_url = ws_conf.get("url")
    token = ws_conf.get("token", "")
    if not ws_url:
        print("[ota] 'websocket' object has no 'url' field -- unexpected shape, see raw JSON above.")
        return 1

    print(f"[ota] device is activated. websocket url={ws_url} token={'<set>' if token else '<empty>'}")
    asyncio.run(probe_websocket(ws_url, token, device_id, client_id, args.idle_seconds))
    return 0


if __name__ == "__main__":
    sys.exit(main())
