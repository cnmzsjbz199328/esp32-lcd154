#!/usr/bin/env python3
"""Offline test of tools/gemini/provision_key.py.

Runs the script against a fake serial port that answers like the board's
settings page (ProvisionParser + Config::check), with made-up keys in a
temporary home directory. Real keys and real ports are never used.

    python -B tests/gemini/test_provision_key.py
"""
import contextlib
import hashlib
import io
import os
import pathlib
import re
import sys
import tempfile
import types

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "gemini"))

FAKE_KEYS = ("AIzaFAKEmainKEY0000000000000000000000", "AIzaFAKEbackupONE00000000000000000000",
             "AIzaFAKEbackupTWO00000000000000000000")


class FakeBoard:
    """The settings page: GKEY/GKEY2/GKEY3/GMODEL/GCHK lines, as the firmware parses them."""

    def __init__(self):
        self.slots = {1: "", 2: "", 3: ""}
        self.model = "gemini-4-live"
        self.line = b""
        self.out = b""
        self.opened = 0
        self.dtr_rts = []
        self.listening = True  # False: some other page, the lines only pile up
        self.kinds = []  # the command of every line received, never its value

    def feed(self, data):
        for byte in data:
            if byte == 0x0D:
                continue
            if byte != 0x0A:
                self.line += bytes([byte])
                continue
            line, self.line = self.line.decode("ascii", "replace"), b""
            if line:
                self.kinds.append(line.split(":", 1)[0])
            if self.listening:
                self.out += (self.answer(line) or "").encode()

    def answer(self, line):
        match = re.fullmatch(r"GCHK:([1-3]):([0-9a-f]{64})", line)
        if line.startswith("GCHK:"):
            if not match:
                return "GEMINI:INVALID\n"
            stored = self.slots[int(match.group(1))]
            if not stored:
                return "GEMINI:EMPTY\n"
            same = hashlib.sha256(stored.encode()).hexdigest() == match.group(2)
            return "GEMINI:MATCH\n" if same else "GEMINI:MISMATCH\n"
        match = re.fullmatch(r"(GKEY|GKEY2|GKEY3|GMODEL):(\d+):(.*)", line)
        if not match:
            return None
        kind, length, value = match.groups()
        if int(length) != len(value):
            return "GEMINI:INVALID\n"
        if kind == "GMODEL":
            self.model = value
        else:
            self.slots[{"GKEY": 1, "GKEY2": 2, "GKEY3": 3}[kind]] = value
        return "GEMINI:SAVED\n"


BOARD = FakeBoard()


class FakeSerial:
    def __init__(self):
        self.port = None
        self.baudrate = None
        self.timeout = None
        self.write_timeout = None
        self.dtr = None
        self.rts = None

    def open(self):
        BOARD.opened += 1
        BOARD.dtr_rts.append((self.dtr, self.rts))

    def close(self):
        pass

    def reset_input_buffer(self):
        BOARD.out = b""

    def write(self, data):
        assert len(data) <= 32, "writes must stay short"
        BOARD.feed(data)
        return len(data)

    def flush(self):
        pass

    def read(self, size):
        data, BOARD.out = BOARD.out[:size], BOARD.out[size:]
        return data


def run(*arguments):
    import provision_key

    output = io.StringIO()
    code = 0
    old_argv = sys.argv
    sys.argv = ["provision_key.py", *arguments]
    try:
        with contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
            provision_key.main()
    except SystemExit as exit:
        code = exit.code if isinstance(exit.code, int) else 1
        if not isinstance(exit.code, int) and exit.code:
            output.write(str(exit.code))
    finally:
        sys.argv = old_argv
    text = output.getvalue()
    for key in FAKE_KEYS:
        assert key not in text, "a key was printed"
        assert hashlib.sha256(key.encode()).hexdigest() not in text, "a digest was printed"
    return code, text


def main():
    sys.modules["serial"] = types.SimpleNamespace(Serial=FakeSerial)
    checks = 0
    with tempfile.TemporaryDirectory() as home:
        for variable in ("GEMINI_API_KEY", "GEMINI_API_KEY_BACKUP", "GEMINI_API_KEY_BACKUP2"):
            os.environ.pop(variable, None)
        import provision_key

        provision_key.KEY_DIR = pathlib.Path(home) / ".cardputer"
        provision_key.TIMEOUT_S = 1
        provision_key.PROBE_TIMEOUT_S = 0.5

        code, text = run("COM99")
        assert code != 0 and "No main key found locally" in text, text
        checks += 1

        provision_key.KEY_DIR.mkdir()
        (provision_key.KEY_DIR / "gemini_api_key").write_text(FAKE_KEYS[0] + "\n", encoding="utf-8")

        # Settings page not open: only the probe goes out, never a key or a model.
        BOARD.listening = False
        for arguments in (("COM99",), ("COM99", "--model", "gemini-live-1")):
            BOARD.kinds = []
            code, text = run(*arguments)
            assert code != 0 and "Nothing was sent" in text and BOARD.kinds == ["GCHK"], (text, BOARD.kinds)
            assert not BOARD.slots[1] and BOARD.model == "gemini-4-live", BOARD.slots
            checks += 1
        BOARD.listening = True
        BOARD.line = b""

        # Listening: the probe comes first, then the key.
        BOARD.kinds = []
        code, text = run("COM99")
        assert code == 0 and BOARD.kinds == ["GCHK", "GKEY"] and BOARD.slots[1] == FAKE_KEYS[0], (text, BOARD.kinds)
        BOARD.slots[1] = ""
        checks += 1
        code, text = run("COM99", "--verify")
        assert code == 1 and "main key on the board: empty" in text, text
        checks += 1

        code, text = run("COM99")
        assert code == 0 and "main key: saved" in text and BOARD.slots[1] == FAKE_KEYS[0], text
        checks += 1

        code, text = run("COM99", "--backup")
        assert code != 0 and "No backup 1 found locally" in text and not BOARD.slots[2], text
        checks += 1

        (provision_key.KEY_DIR / "gemini_api_key_backup").write_text(FAKE_KEYS[1], encoding="utf-8")
        (provision_key.KEY_DIR / "gemini_api_key_backup2").write_text(FAKE_KEYS[2], encoding="utf-8")
        code, text = run("COM99", "--all", "--verify")
        assert code == 0, text
        assert BOARD.slots == {1: FAKE_KEYS[0], 2: FAKE_KEYS[1], 3: FAKE_KEYS[2]}, BOARD.slots
        assert text.count(": saved") == 3 and text.count("on the board: match") == 3, text
        checks += 1

        BOARD.slots[3] = FAKE_KEYS[0]
        code, text = run("COM99", "--verify")
        assert code == 1 and "backup 2 on the board: mismatch" in text, text
        checks += 1

        code, text = run("COM99", "--model", "gemini-live-1")
        assert code == 0 and BOARD.model == "gemini-live-1" and "model: saved" in text, text
        checks += 1

        code, text = run("COM99", "--model", "bad model!")
        assert code != 0 and BOARD.model == "gemini-live-1", text
        checks += 1

        (provision_key.KEY_DIR / "gemini_api_key").write_text("not a key", encoding="utf-8")
        before = dict(BOARD.slots)
        code, text = run("COM99")
        assert code != 0 and BOARD.slots == before, text
        checks += 1

        code, text = run("COM99", "--all", "--backup")
        assert code != 0, text
        checks += 1

        assert all(pair == (True, False) for pair in BOARD.dtr_rts), BOARD.dtr_rts
        checks += 1
    print(f"OK, {checks} checks")


if __name__ == "__main__":
    main()
