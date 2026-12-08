#!/usr/bin/env python3
"""Host-only regression for system-wide text anti-aliasing (GfxRenderer::beginUiInk, components/SystemTextAa.h).

Copies lib/GfxRenderer/{GfxRenderer.h, GfxRendererInternal.h, GfxRendererPrimitives.cpp, GlyphBitmap.h, InkCanvas.h}
and lib/Memory/Memory.h byte for byte next to the doubles in stubs/ (and test/gfx_primitives/stubs), extracts the
renderer methods the canvas rules live in verbatim from GfxRenderer.cpp / GfxRendererText.cpp and runs
SystemTextAaTest.cpp. Uses an existing C++20 compiler (native g++/clang++, or WSL Ubuntu from Windows); temporary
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
PRIMITIVE_STUBS = HERE.parent / "gfx_primitives" / "stubs"

# Verbatim from lib/GfxRenderer/GfxRenderer.cpp (structs get their closing ';').
RENDERER = (
    "int GfxRenderer::getScreenWidth() const",
    "int GfxRenderer::getScreenHeight() const",
    "struct AlignedMemRect {",
    "static AlignedMemRect screenRectToAlignedMemRect(",
    "void GfxRenderer::clearScreen(const uint8_t color) const",
    "HalDisplay::RefreshMode GfxRenderer::applyPromotedRefresh(",
    "void GfxRenderer::displayBuffer(HalDisplay::RefreshMode refreshMode) const",
    "void GfxRenderer::displayBufferAsync(HalDisplay::RefreshMode refreshMode) const",
    "size_t GfxRenderer::readFramebufferRegion(",
    "void GfxRenderer::writeFramebufferRegion(",
    "bool GfxRenderer::logicalRowBlank(",
    "struct RegionSpan {",
    "bool logicalRectToRegionSpan(",
    "bool GfxRenderer::copyRegionToBuffer(",
    "bool GfxRenderer::copyBufferToRegion(",
    "void GfxRenderer::setRenderMode(RenderMode mode)",
    "void GfxRenderer::beginUiInk(",
    "void GfxRenderer::endUiInk(",
    "void GfxRenderer::flattenUiInk(",
    "void GfxRenderer::displayUiInk4(",
)
TEXT = ("void GfxRenderer::drawGlyphBitmap(",)


def method(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end] + (";" if signature.startswith("struct ") else "") + "\n"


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
    with tempfile.TemporaryDirectory(prefix=".system-text-aa-", dir=HERE) as directory:
        tmp = Path(directory)
        gfx = tmp / "gfx"
        gfx.mkdir()
        (tmp / "Memory").mkdir()
        for name in ("GfxRenderer.h", "GfxRendererInternal.h", "GfxRendererPrimitives.cpp", "GlyphBitmap.h",
                     "InkCanvas.h"):
            shutil.copyfile(ROOT / "lib/GfxRenderer" / name, gfx / name)
        shutil.copyfile(ROOT / "lib/Memory/Memory.h", tmp / "Memory/Memory.h")
        for stub in (PRIMITIVE_STUBS / "gfx").iterdir():
            shutil.copyfile(stub, gfx / stub.name)
        renderer = (ROOT / "lib/GfxRenderer/GfxRenderer.cpp").read_text(encoding="utf-8")
        (gfx / "RendererCore.inc").write_text("".join(method(renderer, s) for s in RENDERER), encoding="utf-8")
        text = (ROOT / "lib/GfxRenderer/GfxRendererText.cpp").read_text(encoding="utf-8")
        (gfx / "GlyphDraw.inc").write_text("".join(method(text, s) for s in TEXT), encoding="utf-8")
        binary = tmp / "system-text-aa"
        # fillRectImpl's orientation switch has no default (maybe-uninitialized on host GCC); displayBuffer's timer
        # feeds only LOG_DBG, which is empty here (unused-variable).
        subprocess.run(prefix + cxx + [
            "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-Wno-maybe-uninitialized",
            "-Wno-unused-variable", "-Wno-mismatched-new-delete", "-fno-exceptions", "-fno-rtti",
            "-I", target(gfx), "-I", target(HERE / "stubs"), "-I", target(PRIMITIVE_STUBS), "-I", target(ROOT / "src"),
            "-I", target(ROOT / "lib/bobo-hal/include"), "-I", target(ROOT / "lib/bobo-hal/host"),
            target(HERE / "SystemTextAaTest.cpp"), "-o", target(binary)], check=True, cwd=ROOT)
        subprocess.run(prefix + [target(binary)], check=True, cwd=ROOT)
    print("All system text AA regressions passed", flush=True)


if __name__ == "__main__":
    main()
