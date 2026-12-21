#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
#
# SPDX-License-Identifier: MIT
#
# Adapted from cardputer-adv feat/gemini-agent@4cbdf7c tools/gemini/provision_key.py:
# the same line format, plus --all (the key and both backups in one go) and
# --verify (GCHK: the device compares SHA-256 digests, the key never comes back).
"""Store Gemini API keys (or a model name) on the ESP32-S3-Touch-LCD-1.54 over USB.

On the board open Gemini and tap "设置" (the settings page). The board only
listens while that page is open. Then run, for example:

    python tools/gemini/provision_key.py COM10 --all --verify

Keys come from GEMINI_API_KEY / GEMINI_API_KEY_BACKUP / GEMINI_API_KEY_BACKUP2,
or from ~/.cardputer/gemini_api_key, gemini_api_key_backup and
gemini_api_key_backup2, or from a hidden prompt (--ask). A key is never
printed, never logged and never accepted on the command line, where it would
end up in the shell history. The board keeps it in its own NVS namespace
"ecp_gemini"; nothing else on the board is changed.

The port has to be named: there is no automatic choice, so a key cannot end
up on the wrong device.
"""
import argparse
import getpass
import hashlib
import os
import pathlib
import re
import sys
import time

KEY_DIR = pathlib.Path.home() / ".cardputer"
VARIABLES = ("GEMINI_API_KEY", "GEMINI_API_KEY_BACKUP", "GEMINI_API_KEY_BACKUP2")
FILENAMES = ("gemini_api_key", "gemini_api_key_backup", "gemini_api_key_backup2")
COMMANDS = ("GKEY", "GKEY2", "GKEY3")
NAMES = ("main key", "backup 1", "backup 2")
KEY_PATTERN = r"[A-Za-z0-9._-]{20,128}"
MODEL_PATTERN = r"[A-Za-z0-9._-]{3,63}"
TIMEOUT_S = 15
# Sent before any key: an all-zero digest matches no key, so the answer only
# shows that the settings page is listening. Without it a key line sent while
# the page is closed would wait in the board's USB buffer and be stored later.
PROBE = "GCHK:1:" + "0" * 64
PROBE_TIMEOUT_S = 3
NO_ANSWER = "No answer. Open Gemini on the board, tap 设置, then try again."


def load_key(slot, ask):
    """The key for slot 0..2, or "" if there is none. Never printed."""
    if ask:
        return getpass.getpass(f"Gemini API key for the {NAMES[slot]} (hidden): ").strip()
    key = os.environ.get(VARIABLES[slot], "").strip()
    stored = KEY_DIR / FILENAMES[slot]
    if not key and stored.is_file():
        key = stored.read_text(encoding="utf-8").strip()
    return key


class Device:
    def __init__(self, port_name):
        import serial  # pyserial; PlatformIO's Python environment has it

        self._port = serial.Serial()
        self._port.port = port_name
        self._port.baudrate = 115200
        self._port.timeout = 0.2
        self._port.write_timeout = 5
        # Native USB Serial/JTAG needs host-ready DTR on Windows. Keep RTS
        # deasserted: never pulse the reset line while the settings page is open.
        self._port.dtr = True
        self._port.rts = False

    def __enter__(self):
        self._port.open()
        self._port.reset_input_buffer()
        return self

    def __exit__(self, *exc):
        self._port.close()

    def listening(self):
        """True when the settings page answers the probe; no key is sent."""
        return self.exchange(PROBE, ("MATCH", "MISMATCH", "EMPTY", "INVALID"), PROBE_TIMEOUT_S) is not None

    def exchange(self, line, answers, timeout=None):
        """Sends one line and waits for GEMINI:<one of answers>."""
        # The first newline ends whatever was on the line before.
        payload = b"\n" + line.encode("ascii") + b"\n"
        # A full 64-byte USB packet can stay pending without a short packet:
        # keep the writes short and give the board time to take each one.
        for offset in range(0, len(payload), 32):
            self._port.write(payload[offset:offset + 32])
            self._port.flush()
            time.sleep(0.02)
        del payload
        pattern = re.compile(rb"GEMINI:(" + b"|".join(a.encode() for a in answers) + rb")")
        received = b""
        deadline = time.monotonic() + (TIMEOUT_S if timeout is None else timeout)
        while time.monotonic() < deadline:
            received = (received + self._port.read(256))[-4096:]
            match = pattern.search(received)
            if match:
                return match.group(1).decode()
        return None


def check(device, slot, key):
    digest = hashlib.sha256(key.encode("ascii")).hexdigest()
    return device.exchange(f"GCHK:{slot + 1}:{digest}", ("MATCH", "MISMATCH", "EMPTY", "INVALID"))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("port", help="serial port of the board, e.g. COM10 or /dev/ttyACM0")
    parser.add_argument("--backup", action="store_true", help="store backup 1 instead of the main key")
    parser.add_argument("--backup2", action="store_true", help="store backup 2 instead of the main key")
    parser.add_argument("--all", action="store_true", help="store the main key and every backup found")
    parser.add_argument("--model", help="store this model name instead of a key")
    parser.add_argument("--verify", action="store_true",
                        help="afterwards (or with nothing to store: only) check that the board holds the same keys")
    parser.add_argument("--ask", action="store_true", help="prompt for the key instead of reading the local files")
    args = parser.parse_args()
    if sum((bool(args.model), args.backup, args.backup2, args.all)) > 1:
        parser.error("--model, --backup, --backup2 and --all cannot be used together")
    if args.ask and args.all:
        parser.error("--ask works with one key at a time")

    if args.model and not re.fullmatch(MODEL_PATTERN, args.model):
        sys.exit("That does not look like a model name; nothing was sent.")

    # Slots to store; with --verify alone nothing is stored and every local key is checked.
    if args.model:
        store = []
    elif args.all:
        store = [0, 1, 2]
    elif args.backup or args.backup2:
        store = [2 if args.backup2 else 1]
    elif args.verify:
        store = []
    else:
        store = [0]
    wanted = store if (store or args.model) else [0, 1, 2]

    keys = {}
    for slot in wanted:
        key = load_key(slot, args.ask)
        if not key:
            if slot in store and not args.all:
                sys.exit(f"No {NAMES[slot]} found locally; nothing was sent.")
            continue
        if not re.fullmatch(KEY_PATTERN, key):
            sys.exit(f"The {NAMES[slot]} does not look like an API key; nothing was sent.")
        keys[slot] = key
    if not args.model and not keys:
        sys.exit("No key found: create ~/.cardputer/gemini_api_key (or set GEMINI_API_KEY).")

    failed = False
    with Device(args.port) as device:
        if (args.model or store) and not device.listening():
            sys.exit(NO_ANSWER + " Nothing was sent.")
        if args.model:
            answer = device.exchange(f"GMODEL:{len(args.model)}:{args.model}", ("SAVED", "INVALID", "FAILED"))
            if answer is None:
                sys.exit(NO_ANSWER)
            print(f"model: {answer.lower()}")
            failed = answer != "SAVED"
        else:
            for slot in [slot for slot in store if slot in keys]:
                key = keys[slot]
                answer = device.exchange(f"{COMMANDS[slot]}:{len(key)}:{key}", ("SAVED", "INVALID", "FAILED"))
                if answer is None:
                    sys.exit(NO_ANSWER)
                print(f"{NAMES[slot]}: {answer.lower()}")
                failed |= answer != "SAVED"
        if args.verify:
            for slot, key in keys.items():
                answer = check(device, slot, key)
                if answer is None:
                    sys.exit(NO_ANSWER)
                print(f"{NAMES[slot]} on the board: {answer.lower()}")
                failed |= answer != "MATCH"
    keys.clear()
    if failed:
        sys.exit(1)


if __name__ == "__main__":
    main()
