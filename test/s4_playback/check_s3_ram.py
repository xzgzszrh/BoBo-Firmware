"""Offline gate: python check_s3_ram.py <linked metalio_eink4 firmware.map>.

Counts internal static DRAM only (not peak heap, PSRAM, or flash). The reference
is the archived m1-5d982f0 dev image; do not substitute Plus or release maps.
"""
import argparse
from pathlib import Path
import re

M1 = {b".dram0.data": 37884, b".dram0.bss": 94904}
BUDGET = 512


def read_sections(path):
    found = {}
    target = False
    row = re.compile(rb"^(\.dram0\.(?:data|bss))\s+0x[\da-fA-F]+\s+(0x[\da-fA-F]+)\s*$")
    with path.open("rb") as stream:
        for line in stream:
            if line.startswith(b"OUTPUT("):
                target = line.replace(b"\\", b"/").rstrip().endswith(b"/metalio_eink4/firmware.elf elf32-xtensa-le)")
            elif match := row.match(line):  # column zero: final output section, never an input contribution
                key = match[1]
                if key in found:
                    raise ValueError(f"duplicate output section {key.decode()}")
                found[key] = int(match[2], 16)
    if not target or found.keys() != M1.keys():
        raise ValueError("expected a linked metalio_eink4 dev map with .dram0.data and .dram0.bss")
    return found


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("map", type=Path)
    args = parser.parse_args()
    try:
        sections = read_sections(args.map)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    total = sum(sections.values())
    delta = total - sum(M1.values())
    print(f"S3: data={sections[b'.dram0.data']} bss={sections[b'.dram0.bss']} static={total}; "
          f"delta vs m1={delta:+d} B (limit +{BUDGET} B)")
    raise SystemExit(0 if delta <= BUDGET else 1)
