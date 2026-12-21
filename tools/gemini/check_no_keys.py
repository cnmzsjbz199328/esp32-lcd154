#!/usr/bin/env python3
"""Checks that no Gemini API key ended up in a firmware image, the repository or a log.

Loads the local keys the same way provision_key.py does (environment, then
~/.cardputer/gemini_api_key, _backup, _backup2) and searches the given files
and folders for each of them: as ASCII, as UTF-16, and base64-encoded at any
alignment. Only the result is printed: which slot (never the key) was found
in which file.

    python tools/gemini/check_no_keys.py .pio/build/touch_lcd_154/firmware.bin \\
        .pio/build/touch_lcd_154/firmware.elf . path/to/serial.log

Exit status 0: no key found; 1: a key was found; 2: no key to search for.
"""
import argparse
import base64
import os
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from provision_key import NAMES, load_key  # noqa: E402

SKIP_DIRS = {".git", "__pycache__", "node_modules"}
MAX_FILE = 64 * 1024 * 1024


def forms(key):
    raw = key.encode("ascii")
    found = [raw, key.encode("utf-16-le")]
    # base64 of the key at each of the three alignments, without the edges
    # that depend on neighbouring bytes
    for shift in range(3):
        encoded = base64.b64encode(b"\0" * shift + raw)
        start = (shift * 4 + 2) // 3 + 1
        found.append(encoded[start:-4])
    return [form for form in found if len(form) >= 16]


def files(paths):
    for path in paths:
        path = pathlib.Path(path)
        if path.is_file():
            yield path
        elif path.is_dir():
            for root, dirs, names in os.walk(path):
                dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
                for name in names:
                    yield pathlib.Path(root) / name


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("paths", nargs="+", help="files or folders to search")
    args = parser.parse_args()

    needles = []
    for slot in range(3):
        key = load_key(slot, ask=False)
        if key:
            needles += [(NAMES[slot], form) for form in forms(key)]
        del key
    if not needles:
        print("no local key to search for")
        return 2

    scanned = 0
    hits = []
    for path in files(args.paths):
        try:
            if path.stat().st_size > MAX_FILE:
                continue
            data = path.read_bytes()
        except OSError:
            continue
        scanned += 1
        for name, form in needles:
            if form in data:
                hits.append((name, path))
                break
    needles.clear()
    for name, path in hits:
        print(f"FOUND {name} in {path}")
    print(f"{'FAIL' if hits else 'PASS'}: {scanned} files searched, {len(hits)} with a key")
    return 1 if hits else 0


if __name__ == "__main__":
    sys.exit(main())
