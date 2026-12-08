#!/usr/bin/env python3
"""Bundle a light app's modules into the single main.lua the runtime loads (API7.md §1).

    python app-sdk/tools/luabundle.py APP_DIR [--check]

APP_DIR/src/bundle.json: {"modules": [["name", "file.lua"], ...], "main": "ui.lua"}.
Each module file is a chunk that returns a value (no require, no globals); it is
wrapped as `local name = (function() ... end)()` in the listed order, then the
main file follows verbatim and must end with `return {start=, event=, stop=}`.
The output is byte-for-byte what the WebAssembly bundler produces (luasim.mjs bundleFiles, used by the cloud
and `bobo bundle`): same header, module labels = file names, LF line endings.
--check: exit 1 when main.lua is not up to date.
"""
import json
import sys
from pathlib import Path

MAX = 64 * 1024
HEADER = "-- main.lua: bundled from the app's Lua files (edit those, not this one).\n"


def bundle(app):
    spec = json.loads((app / "src/bundle.json").read_text(encoding="utf-8"))
    parts = [HEADER]
    for name, file in spec["modules"]:
        body = (app / "src" / file).read_text(encoding="utf-8").rstrip()
        parts.append(f"\n-- ==== {Path(file).name} ====\nlocal {name} = (function()\n{body}\nend)()\n")
    parts.append(f"\n-- ==== {spec['main']} ====\n" + (app / "src" / spec["main"]).read_text(encoding="utf-8"))
    return "".join(parts).encode("utf-8")


def main():
    app = Path(sys.argv[1]).resolve()
    data = bundle(app)
    if len(data) > MAX:
        sys.exit(f"main.lua would be {len(data)} bytes; light apps have at most 65536")
    out = app / "main.lua"
    if "--check" in sys.argv:
        ok = out.exists() and out.read_bytes().replace(b"\r\n", b"\n") == data
        print("main.lua is up to date" if ok else "main.lua is out of date: run luabundle.py")
        sys.exit(0 if ok else 1)
    out.write_bytes(data)
    print(f"-> {out} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
