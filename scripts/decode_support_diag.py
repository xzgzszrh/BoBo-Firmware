#!/usr/bin/env python3
"""Decode only framed BOBO_DIAG data from stdin; never copy legacy serial logs.

Usage: python scripts/decode_support_diag.py < serial-capture.txt > snapshot.json
No serial device is opened and no network request is made.
"""
import json
import re
import sys

MAX_BYTES = 4096


def decode(lines):
    expected = None
    payload = bytearray()
    for line in lines:
        line = line.rstrip("\r\n")
        begin = re.fullmatch(r"BOBO_DIAG_BEGIN:1:([0-9]+)", line)
        if begin:
            expected = int(begin[1])
            if not 0 < expected < MAX_BYTES:
                raise ValueError("snapshot size out of bounds")
            payload.clear()
            continue
        data = re.fullmatch(r"BOBO_DIAG_DATA:([0-9]+):([0-9a-f]{2,64})", line)
        if data and expected is not None:
            if int(data[1]) != len(payload) or len(data[2]) % 2:
                raise ValueError("missing, duplicate or malformed data frame")
            payload.extend(bytes.fromhex(data[2]))
            if len(payload) > expected:
                raise ValueError("snapshot overflow")
            continue
        end = re.fullmatch(r"BOBO_DIAG_END:([0-9]+)", line)
        if end and expected is not None:
            if len(payload) != expected or int(end[1]) != expected:
                raise ValueError("incomplete snapshot")
            doc = json.loads(payload)
            if not isinstance(doc, dict) or doc.get("schemaVersion") != 1:
                raise ValueError("unsupported snapshot")
            allowed = {"schemaVersion", "device", "memory", "storage", "network", "auth", "logs", "crash"}
            if set(doc) != allowed:
                raise ValueError("unexpected snapshot fields")
            return doc
        if line.startswith("BOBO_DIAG_DATA:") or line.startswith("BOBO_DIAG_END:"):
            raise ValueError("malformed frame")
        # Legacy logs are untrusted and deliberately never included in output.
    raise ValueError("no complete diagnostic snapshot")


if __name__ == "__main__":
    try:
        json.dump(decode(sys.stdin), sys.stdout, ensure_ascii=False, indent=2)
        sys.stdout.write("\n")
    except (ValueError, UnicodeError) as error:
        print(f"Diagnostic export rejected: {error}", file=sys.stderr)
        sys.exit(1)
