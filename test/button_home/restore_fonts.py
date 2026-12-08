"""Restore the pre-TTF bitmap UI faces the host renderer draws with.

The firmware now renders UI text from the embedded TrueType face through
TtfEpdFont, but test/button_home/HostRenderer.cpp still takes bitmap faces from
lib/EpdFont/builtinFonts (the same arrangement test/today_ui uses). Those
headers were deleted when the TTF face landed, so copy them back from the last
commit that had them. They are local build inputs: .gitignore keeps them out of
the tree.
"""

import pathlib
import subprocess

ROOT = pathlib.Path(__file__).resolve().parents[2]
SOURCE = "3efb600a^"  # WIP checkpoint r5; its parent still carries the bitmap faces

for name in ("bobo_ui_8", "bobo_ui_10", "bobo_ui_12"):
    rel = f"lib/EpdFont/builtinFonts/{name}.h"
    target = ROOT / rel
    if target.exists():
        print(f"have {rel}")
        continue
    data = subprocess.check_output(["git", "-C", str(ROOT), "show", f"{SOURCE}:{rel}"])
    target.write_bytes(data)
    print(f"restored {rel} ({len(data)} bytes)")
