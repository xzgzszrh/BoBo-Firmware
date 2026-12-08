#!/usr/bin/env python3
"""Build/run the actual C utilities without hardware or downloads.

  python tools/test_util.py                  # auto-find native GCC/Clang or WSL Ubuntu GCC
  python tools/test_util.py --print-compiler # reusable command/path information for other tests
  python tools/test_util.py --cross          # also audit S3/S31 objects with installed toolchains
  python tools/test_util.py --no-sanitize    # explicit opt-out, never silently falls back

Only this app's dist/util/ is written. No package installs, PATH changes, or SDK
changes. Tests live outside src/. SHA1 uses hashlib as an independent oracle;
JSON uses Python's strict parser plus Unicode-scalar validation; QR matrices are
independently decoded and every Reed-Solomon block is verified in Python.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import random
import re
import shutil
import struct
import subprocess
import sys
from dataclasses import dataclass

APP = Path(__file__).resolve().parents[1]
SDK = APP.parents[1]
OUT = APP / "dist" / "util"
SOURCES = [APP / "src" / x for x in (
    "util.c", "json.c", "third_party/jsmn/jsmn.c", "third_party/qrcodegen/qrcodegen.c")]
LIBC = set("malloc calloc realloc free memcpy memmove memset memcmp strlen strcmp strncmp strchr "
           "strrchr strstr strcpy strncpy strcat snprintf vsnprintf atoi strtol strtoul strtod abs qsort".split())


def capture(cmd, *, env=None, timeout=90):
    p = subprocess.run([str(x) for x in cmd], cwd=APP, env=env, capture_output=True,
                       text=True, encoding="utf-8", errors="replace", timeout=timeout)
    if p.returncode:
        raise RuntimeError(f"Command failed ({p.returncode}): {cmd}\n{p.stdout}\n{p.stderr}")
    return p.stdout


@dataclass
class Compiler:
    executable: str
    version: str
    distro: str | None = None

    @property
    def prefix(self):
        return ["wsl.exe", "-d", self.distro, "--exec"] if self.distro else []

    def path(self, p):
        p = str(p)
        if self.distro and re.match(r"^[A-Za-z]:[\\/]", p):
            return "/mnt/" + p[0].lower() + "/" + p[3:].replace("\\", "/")
        return p

    def run(self, args, timeout=90):
        tmp = OUT / "tmp"
        tmp.mkdir(parents=True, exist_ok=True)
        args = [self.path(x) if isinstance(x, Path) else str(x) for x in args]
        env = os.environ.copy()
        env.update(TMP=str(tmp), TEMP=str(tmp), TMPDIR=str(tmp),
                   ASAN_OPTIONS="detect_leaks=1:halt_on_error=1", UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")
        if self.distro:
            cmd = self.prefix + ["env", f"TMPDIR={self.path(tmp)}",
                                 "ASAN_OPTIONS=detect_leaks=1:halt_on_error=1",
                                 "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1"] + args
        else:
            cmd = args
        return capture(cmd, env=env, timeout=timeout)

    def compile(self, args):
        return self.run([self.executable, *args])

    def info(self):
        return {"command": self.prefix + [self.executable], "version": self.version,
                "run_prefix": self.prefix, "app_path": self.path(APP), "output_path": self.path(OUT)}


def find_compiler(explicit=None):
    """Public helper for other host-only tests. Returns Compiler, never installs."""
    candidates = [explicit] if explicit else [os.environ.get("CC"), shutil.which("gcc"), shutil.which("clang")]
    if os.name == "nt" and not explicit:
        candidates += [r"C:\msys64\ucrt64\bin\gcc.exe", r"C:\msys64\mingw64\bin\gcc.exe",
                       r"C:\Program Files\LLVM\bin\clang.exe"]
    for cc in candidates:
        if not cc:
            continue
        try:
            version = capture([cc, "--version"]).splitlines()[0]
            target = capture([cc, "-dumpmachine"]).strip().lower()
            if not any(x in target for x in ("riscv", "xtensa", "none-eabi")):
                return Compiler(str(cc), version)
        except (RuntimeError, OSError, subprocess.TimeoutExpired):
            pass
    if not explicit and os.name == "nt" and shutil.which("wsl.exe"):
        try:
            prefix = ["wsl.exe", "-d", "Ubuntu", "--exec"]
            version = capture(prefix + ["/usr/bin/gcc", "--version"], timeout=20).splitlines()[0]
            return Compiler("/usr/bin/gcc", version, "Ubuntu")
        except (RuntimeError, OSError, subprocess.TimeoutExpired):
            pass
    raise RuntimeError("No native GNU11 C compiler found. Supply --cc /path/to/gcc; nothing was installed.")


def git_blob(data):
    return hashlib.sha1(b"blob " + str(len(data)).encode() + b"\0" + data).hexdigest()


def verify_vendor():
    """Undo only documented patches and compare exact upstream Git blob hashes."""
    base = APP / "src" / "third_party"
    jsmn = (base / "jsmn/jsmn.h").read_text(encoding="utf-8")
    jsmn = jsmn.replace(
        "/* BoBo: consistent token ABI and linear-time container traversal in all TUs.\n"
        " * Definitions are emitted only by jsmn.c (JSMN_IMPLEMENTATION). See UPSTREAM.txt. */\n"
        "#ifndef JSMN_PARENT_LINKS\n#define JSMN_PARENT_LINKS\n#endif\n\n", "")
    jsmn = jsmn.replace("#if defined(JSMN_IMPLEMENTATION) && !defined(JSMN_HEADER)", "#ifndef JSMN_HEADER")
    jsmn = jsmn.replace(
        "      /* BoBo: start at the active parent, not the last leaf. Otherwise deeply\n"
        "       * nested closes repeatedly walk the same parent chain (quadratic time). */\n"
        "      if (parser->toknext < 1 || parser->toksuper < 0) {\n"
        "        return JSMN_ERROR_INVAL;\n      }\n      token = &tokens[parser->toksuper];",
        "      if (parser->toknext < 1) {\n        return JSMN_ERROR_INVAL;\n      }\n"
        "      token = &tokens[parser->toknext - 1];")
    assert git_blob(jsmn.encode()) == "b95368a2061ed52e817f8dbd885d3a1f477efccc", "jsmn source provenance mismatch"
    assert git_blob((base / "jsmn/LICENSE").read_bytes()) == "c84fb2e973dd885ea5fd426aedf6e5a1849feeaa"
    qr = (base / "qrcodegen/qrcodegen.c").read_text(encoding="utf-8")
    qr = qr.replace(
        "/* BoBo host does not export assert handlers. Preserve upstream preconditions;\n"
        " * callers must validate arguments and check the encoding result. See UPSTREAM.txt. */\n"
        "#ifndef NDEBUG\n#define NDEBUG\n#endif\n", "")
    qr = qr.replace(
        "\t// BoBo: labs is not a host export. This value is bounded by 313290, not LONG_MIN.\n"
        "\tlong balance = dark * 20L - total * 10L;\n\tif (balance < 0)\n\t\tbalance = -balance;\n"
        "\tint k = (int)((balance + total - 1) / total) - 1;",
        "\tint k = (int)((labs(dark * 20L - total * 10L) + total - 1) / total) - 1;")
    assert git_blob(qr.encode()) == "861704426a9ed38723b7089de8579c6f332ab600", "QR source provenance mismatch"
    assert git_blob((base / "qrcodegen/qrcodegen.h").read_bytes()) == "6bbc15762a8af18c792a344632e2e538974df1a0"
    print("Vendored sources: exact upstream blobs after reversing documented patches PASS")


def scalar_strings(value):
    if isinstance(value, str):
        return all(not 0xD800 <= ord(c) <= 0xDFFF for c in value)
    if isinstance(value, list):
        return all(scalar_strings(x) for x in value)
    if isinstance(value, dict):
        return all(scalar_strings(k) and scalar_strings(v) for k, v in value.items())
    return True


def valid_json(data):
    try:
        def reject_constant(_):
            raise ValueError("non-JSON constant")
        s = data.decode("utf-8")
        value = json.loads(s, parse_constant=reject_constant)
        return len(data) <= 262144 and "\0" not in s and scalar_strings(value)
    except (ValueError, UnicodeError, RecursionError):
        return False


def make_corpora():
    rng = random.Random(0x4D494A49)
    alphabet = "abcXYZ09\"\\/\b\f\t\n\r 中文客厅灯\U0001F600\U00020000\0\x1f"
    def value(depth=0):
        which = rng.randrange(7 if depth < 4 else 5)
        if which == 0: return None
        if which == 1: return bool(rng.randrange(2))
        if which == 2: return rng.randrange(-2**40, 2**40)
        if which == 3: return rng.randrange(-100000, 100000) / 37
        if which == 4: return "".join(rng.choice(alphabet) for _ in range(rng.randrange(32)))
        if which == 5: return [value(depth + 1) for _ in range(rng.randrange(8))]
        return {str(i) + rng.choice(alphabet): value(depth + 1) for i in range(rng.randrange(8))}
    records = []
    for _ in range(1500):
        data = json.dumps(value(), ensure_ascii=bool(rng.randrange(2)), separators=(",", ":")).encode("utf-8")
        records.append(data)
        if data:
            records.append(data[:rng.randrange(len(data))])
            i = rng.randrange(len(data))
            records.append(data[:i] + bytes([rng.choice(b'{}[],:"\\0129ntf+-.ex \t\n\r\xff')]) + data[i + 1:])
            records.append(data[:i] + data[i + 1:])
    # Raw C strings cannot represent embedded NUL; those are invalid transport
    # fixtures, while the legal JSON escape \\u0000 is tested extensively.
    records += [b'"' + bytes([c]) + b'"' for c in range(1, 256)]
    records += [b'"\\uD800\\uDC00"', b'"\\uDBFF\\uDFFF"', b'"\\uD800"', b'"\\uDC00"']
    corpus = OUT / "json-corpus.bin"
    with corpus.open("wb") as f:
        for record in records:
            f.write(struct.pack("<BI", valid_json(record), len(record)))
            f.write(record)
    hashes = [b"", b"abc", bytes(range(256))]
    for n in list(range(140)) + [255, 256, 511, 512, 1023, 1024, 65535, 262144, 1000000]:
        hashes.append(rng.randbytes(n))
    sha = OUT / "sha1-corpus.bin"
    with sha.open("wb") as f:
        for data in hashes:
            f.write(struct.pack("<I", len(data))); f.write(data)
    return corpus, sha, [hashlib.sha1(x).hexdigest() for x in hashes]


def decode_qr(lines, version, ecc, blocks, ecc_len):
    """Independent, error-free Model 2 decoder + RS verification for test output."""
    n = version * 4 + 17
    assert len(lines) == n and all(len(x) == n and set(x) <= {"0", "1"} for x in lines)
    grid = [[c == "1" for c in row] for row in lines]
    fmt_coords = [(8, i) for i in range(6)] + [(8, 7), (8, 8), (7, 8)] + [(14 - i, 8) for i in range(9, 15)]
    fmt = sum(int(grid[y][x]) << i for i, (x, y) in enumerate(fmt_coords)) ^ 0x5412
    remainder = fmt
    for bit in range(14, 9, -1):
        if remainder & (1 << bit): remainder ^= 0x537 << (bit - 10)
    assert remainder == 0, "format BCH check"
    assert (fmt >> 13) == [1, 0, 3, 2][ecc]
    mask = (fmt >> 10) & 7
    reserved = [[False] * n for _ in range(n)]
    def box(x, y, width, height):
        for yy in range(y, y + height):
            for xx in range(x, x + width): reserved[yy][xx] = True
    box(6, 0, 1, n); box(0, 6, n, 1)
    box(0, 0, 9, 9); box(n - 8, 0, 8, 9); box(0, n - 8, 9, 8)
    if version >= 2:
        count = version // 7 + 2
        step = 26 if version == 32 else (version * 4 + count * 2 + 1) // (count * 2 - 2) * 2
        pos = [6] + list(reversed([n - 7 - step * i for i in range(count - 1)]))
        for i, x in enumerate(pos):
            for j, y in enumerate(pos):
                if (i, j) not in [(0, 0), (0, count - 1), (count - 1, 0)]: box(x - 2, y - 2, 5, 5)
    if version >= 7:
        box(n - 11, 0, 3, 6); box(0, n - 11, 6, 3)
    def masked(x, y):
        return [(x + y) % 2 == 0, y % 2 == 0, x % 3 == 0, (x + y) % 3 == 0,
                (x // 3 + y // 2) % 2 == 0, (x * y % 2 + x * y % 3) == 0,
                (x * y % 2 + x * y % 3) % 2 == 0, ((x + y) % 2 + x * y % 3) % 2 == 0][mask]
    bits = []
    right, upward = n - 1, True
    while right > 0:
        if right == 6: right -= 1
        rows = range(n - 1, -1, -1) if upward else range(n)
        for y in rows:
            for x in (right, right - 1):
                if not reserved[y][x]: bits.append(int(grid[y][x] ^ masked(x, y)))
        upward = not upward; right -= 2
    words = [sum(bits[j + k] << (7 - k) for k in range(8)) for j in range(0, len(bits) - 7, 8)]
    short_len = len(words) // blocks - ecc_len
    shorts = blocks - len(words) % blocks
    data_blocks = [[0] * (short_len + int(i >= shorts)) for i in range(blocks)]
    cursor = 0
    for col in range(short_len + 1):
        for block in data_blocks:
            if col < len(block): block[col] = words[cursor]; cursor += 1
    parity = [[0] * ecc_len for _ in range(blocks)]
    for col in range(ecc_len):
        for block in parity: block[col] = words[cursor]; cursor += 1
    assert cursor == len(words)
    def gf_mul(a, b):
        result = 0
        while b:
            if b & 1: result ^= a
            b >>= 1; a <<= 1
            if a & 256: a ^= 0x11D
        return result
    generator, root = [1], 1
    for _ in range(ecc_len):
        product = [0] * (len(generator) + 1)
        for i, coefficient in enumerate(generator):
            product[i] ^= coefficient; product[i + 1] ^= gf_mul(coefficient, root)
        generator = product; root = gf_mul(root, 2)
    for data, expected in zip(data_blocks, parity):
        work = data + [0] * ecc_len
        for i in range(len(data)):
            factor = work[i]
            for j, coefficient in enumerate(generator): work[i + j] ^= gf_mul(factor, coefficient)
        assert work[-ecc_len:] == expected, "Reed-Solomon parity mismatch"
    payload = bytes(x for block in data_blocks for x in block)
    pos = 0
    def read(num):
        nonlocal pos
        result = 0
        for _ in range(num):
            assert pos < len(payload) * 8
            result = result * 2 + ((payload[pos // 8] >> (7 - pos % 8)) & 1); pos += 1
        return result
    result = bytearray()
    alphabet = b"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:"
    category = 0 if version < 10 else 1 if version < 27 else 2
    while True:
        mode = read(4)
        if not mode: break
        assert mode in (1, 2, 4)
        length = read({1: [10, 12, 14], 2: [9, 11, 13], 4: [8, 16, 16]}[mode][category])
        if mode == 4:
            result.extend(read(8) for _ in range(length))
        elif mode == 2:
            for _ in range(length // 2):
                v = read(11); result.extend((alphabet[v // 45], alphabet[v % 45]))
            if length % 2: result.append(alphabet[read(6)])
        else:
            for _ in range(length // 3): result.extend(f"{read(10):03d}".encode())
            left = length % 3
            if left: result.extend(f"{read(4 if left == 1 else 7):0{left}d}".encode())
    return bytes(result)


def build_and_test(cc, sanitize):
    out = OUT / ("sanitized" if sanitize else "plain")
    out.mkdir(parents=True, exist_ok=True)
    flags = ["-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fno-common",
             "-I", SDK / "include", "-I", APP / "src"]
    if sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-fno-sanitize-recover=all"]
    objects = []
    for i, source in enumerate([*SOURCES, APP / "tests/util_test.c"]):
        obj = out / f"{i}-{source.stem}.o"
        extra = ["-Dmalloc=mj_test_malloc", "-Drealloc=mj_test_realloc", "-Dfree=mj_test_free"] if source.name == "json.c" else []
        cc.compile([*flags, *extra, "-c", source, "-o", obj])
        objects.append(obj)
    exe = out / ("util_test.exe" if os.name == "nt" and not cc.distro else "util_test")
    cc.compile([*flags, *objects, "-o", exe])
    corpus, sha, expected = make_corpora()
    print(cc.run([exe, corpus], timeout=120).strip())
    actual = cc.run([exe, "--sha1", sha], timeout=120).splitlines()
    assert actual == expected, "SHA1 differential mismatch"
    print(f"SHA1 hashlib differential: {len(expected)} binary/padding/misaligned vectors PASS")
    oauth = ("https://account.xiaomi.com/oauth2/authorize?client_id=2882303761520251711"
             "&redirect_uri=http%3A%2F%2Fhomeassistant.local%3A8123&response_type=code"
             "&device_id=ha.test&state=0000000000000000000000000000000000000000&skip_confirm=false")
    cases = [(1, 0, 0, 1, 7, "HELLO WORLD"), (1, 2, 1, 1, 10, "01234567"),
             (1, 6, 0, 1, 7, "hi中文"), (16, -1, 1, 10, 28, oauth), (40, 7, 3, 81, 30, "z" * 1000)]
    for version, mask, ecc, blocks, ecc_len, text in cases:
        matrix = cc.run([exe, "--qr", str(version), str(mask), str(ecc), text]).splitlines()
        (out / f"qr-v{version}-mask{mask}.txt").write_text("\n".join(matrix) + "\n", encoding="ascii")
        assert decode_qr(matrix, version, ecc, blocks, ecc_len) == text.encode("utf-8")
    print("QR independent round-trip + BCH/RS parity: 5 matrices (v1/v16/v40) PASS")
    return exe


def audit_objects(compile_cmd, run_cmd, nm, out, target_flags=()):
    out.mkdir(parents=True, exist_ok=True)
    # Match the SDK's optimized code generation. Only disable Ubuntu's default
    # hardening instrumentation in this object-only audit, not sanitizer tests.
    flags = ["-std=gnu11", "-Os", "-Wall", "-Wextra", "-Werror", "-fPIC", "-fno-common",
             "-fno-stack-protector", "-U_FORTIFY_SOURCE", "-D_FORTIFY_SOURCE=0",
             "-ffunction-sections", "-fdata-sections", "-fstack-usage",
             "-Wstack-usage=1023", "-I", SDK / "include", "-I", APP / "src", *target_flags]
    objects = []
    for i, source in enumerate(SOURCES):
        obj = out / f"{i}-{source.stem}.o"
        compile_cmd([*flags, "-c", source, "-o", obj]); objects.append(obj)
    bundle = out / "utilities.o"
    compile_cmd([*target_flags, "-nostdlib", "-r", *objects, "-o", bundle, "-lgcc"])
    symbols = run_cmd([nm, "-u", bundle])
    (out / "undefined-symbols.txt").write_text(symbols, encoding="utf-8")
    names = {line.split()[-1] for line in symbols.splitlines() if line.split()}
    assert names <= LIBC | {"_GLOBAL_OFFSET_TABLE_"}, f"Unexported symbols: {names - LIBC}"
    stacks = []
    for path in out.glob("*.su"):
        for line in path.read_text(encoding="utf-8").splitlines():
            parts = line.split("\t")
            if len(parts) >= 3:
                assert int(parts[1]) < 1024, f"Large stack frame: {line}"
                assert parts[2] in ("static", "dynamic,bounded"), f"Unbounded stack: {line}"
                stacks.append((int(parts[1]), parts[0]))
    assert stacks, "No compiler stack-usage output"
    high = max(stacks)
    print(f"{out.name}: libc-only unresolved symbols PASS; max stack frame {high[0]} bytes ({high[1]})")


def cross_audit():
    if os.name != "nt":
        raise RuntimeError("Run --cross with Windows Python to use installed Windows cross-compilers")
    root = next(p for p in APP.parents if (p / "dev-tools").is_dir()) / "dev-tools"
    targets = {
        "s3": (root / "platformio/packages/toolchain-xtensa-esp-elf/bin", "xtensa-esp32s3-elf-", ["-mlongcalls"]),
        "s31": (root / "pio31/packages/toolchain-riscv32-esp/bin", "riscv32-esp-elf-", ["-march=rv32imafc_zicsr_zifencei", "-mabi=ilp32f"]),
    }
    env = os.environ.copy()
    tmp = OUT / "tmp"; tmp.mkdir(exist_ok=True)
    env.update(TMP=str(tmp), TEMP=str(tmp))
    for name, (folder, prefix, flags) in targets.items():
        gcc, nm = folder / (prefix + "gcc.exe"), folder / (prefix + "nm.exe")
        assert gcc.is_file() and nm.is_file(), f"Missing toolchain: {gcc}"
        def run(args): return capture(args, env=env)
        def compile_cmd(args): return run([gcc, *args])
        audit_objects(compile_cmd, run, nm, OUT / name, flags)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", help="Existing native GNU11 compiler executable (no shell command)")
    parser.add_argument("--print-compiler", action="store_true")
    parser.add_argument("--no-sanitize", action="store_true")
    parser.add_argument("--cross", action="store_true")
    args = parser.parse_args()
    cc = find_compiler(args.cc)
    if args.print_compiler:
        print(json.dumps(cc.info(), ensure_ascii=False, indent=2)); return
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "compiler.json").write_text(json.dumps(cc.info(), indent=2) + "\n", encoding="utf-8")
    print("Compiler:", cc.version, flush=True)
    verify_vendor()
    build_and_test(cc, not args.no_sanitize)
    nm = shutil.which("nm") if not cc.distro else "/usr/bin/nm"
    if not nm: raise RuntimeError("Native nm is required for the symbol audit")
    audit_objects(cc.compile, cc.run, nm, OUT / "native")
    if args.cross: cross_audit()
    print("All requested utility tests PASS", flush=True)


if __name__ == "__main__":
    main()
