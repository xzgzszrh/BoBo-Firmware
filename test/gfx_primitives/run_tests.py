#!/usr/bin/env python3
"""Host-only regression for the renderer's round shapes and 1 bpp / 2 bpp blits; no firmware build.

Copies lib/GfxRenderer/{GfxRenderer.h, GfxRendererInternal.h, GfxRendererPrimitives.cpp} and
lib/Memory/Memory.h byte for byte next to the doubles in stubs/, extracts the screen-size
accessors verbatim from GfxRenderer.cpp and runs PrimitivesTest.cpp for both densities.
Uses an existing C++20 compiler (native g++/clang++, or WSL Ubuntu from Windows); temporary
files stay under this directory and are removed.
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent


def method(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end] + "\n"


def toolchain():
    for name in (os.environ.get("CXX"), "g++", "clang++"):
        if name and shutil.which(shlex.split(name)[0]):
            return shlex.split(name), [], str
    if os.name == "nt" and shutil.which("wsl"):
        prefix = ["wsl", "-d", "Ubuntu", "--exec"]

        def to_wsl(path):
            return subprocess.check_output(prefix + ["wslpath", "-u", str(path)], text=True).strip()

        return ["g++"], prefix, to_wsl
    raise SystemExit("C++20 compiler unavailable; use native g++/clang++ or the existing WSL Ubuntu")


def main():
    cxx, prefix, target = toolchain()
    with tempfile.TemporaryDirectory(prefix=".gfx-primitives-", dir=HERE) as directory:
        tmp = Path(directory)
        gfx = tmp / "gfx"
        gfx.mkdir()
        (tmp / "Memory").mkdir()
        for name in ("GfxRenderer.h", "GfxRendererInternal.h", "GfxRendererPrimitives.cpp", "InkCanvas.h"):
            shutil.copyfile(ROOT / "lib/GfxRenderer" / name, gfx / name)
        shutil.copyfile(ROOT / "lib/Memory/Memory.h", tmp / "Memory/Memory.h")
        for stub in (HERE / "stubs/gfx").iterdir():
            shutil.copyfile(stub, gfx / stub.name)
        renderer = (ROOT / "lib/GfxRenderer/GfxRenderer.cpp").read_text(encoding="utf-8")
        (gfx / "ScreenSize.inc").write_text(
            "".join(method(renderer, signature) for signature in (
                "int GfxRenderer::getScreenWidth() const", "int GfxRenderer::getScreenHeight() const")),
            encoding="utf-8")
        for large in (0, 1):
            binary = tmp / f"primitives-{large}"
            # fillRectImpl's orientation switch has no default (maybe-uninitialized on host GCC), and
            # the counting operator new pairs malloc/free with the library's nothrow new[].
            subprocess.run(prefix + cxx + [
                "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                "-Wno-maybe-uninitialized", "-Wno-mismatched-new-delete",
                "-fno-exceptions", "-fno-rtti", f"-DFREEINK_DEVICE_METALIO_EINK4PLUS={large}",
                "-I", target(gfx), "-I", target(HERE / "stubs"), "-I", target(ROOT / "src"),
                "-I", target(ROOT / "lib/bobo-hal/include"), "-I", target(ROOT / "lib/bobo-hal/host"),
                target(HERE / "PrimitivesTest.cpp"), "-o", target(binary)], check=True, cwd=ROOT)
            # Shapes and blits do not depend on the density; the orb assets do.
            subprocess.run(prefix + [target(binary)] + (["orb"] if large else []), check=True, cwd=ROOT)
    print("All renderer primitive regressions passed", flush=True)


if __name__ == "__main__":
    main()
