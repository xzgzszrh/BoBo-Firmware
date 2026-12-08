"""Host integration test: python3 test/comic_cover/run.py <PlatformIO libdeps/<env>>.
Uses already-installed JPEGDEC/PNGdec; no network, board, or firmware build.
"""
import os
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib
from pathlib import Path

here = Path(__file__).resolve().parent
lib = here.parents[1] / 'lib'
deps = Path(sys.argv[1]).resolve()
jpeg, png = (deps / n / 'src' for n in ('JPEGDEC', 'PNGdec'))


def chunk(kind, data):
    return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))


def fixtures():
    w, h = 64, 64
    raw = b''.join(b'\0' + bytes([255 if y >= 32 else 0]) * w for y in range(h))
    image = (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 0, 0, 0, 0)) +
             chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))
    jpg = (here / 'split.jpg').read_bytes()
    Path('folder').mkdir()
    Path('folder/10.png').write_bytes(b'invalid')
    Path('folder/2.jpg').write_bytes(jpg)
    Path('junk').write_bytes(b'not an image')
    for method, name in ((zipfile.ZIP_STORED, 'stored.cbz'), (zipfile.ZIP_DEFLATED, 'deflated.cbz')):
        with zipfile.ZipFile(name, 'w', compression=method) as archive:
            archive.writestr('__MACOSX/00.jpg', b'invalid')
            archive.writestr('10.png', b'invalid')
            archive.writestr('2.png', image)
            if method == zipfile.ZIP_STORED:
                for i in range(256):
                    entry = zipfile.ZipInfo(str(i) + '.txt')
                    entry.comment = b'.' * 4096
                    archive.writestr(entry, b'x')
    with zipfile.ZipFile('too-large.cbz', 'w', compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr('2.png', image + bytes(4 << 20))  # past the 4 MiB first-page limit (2.5.0, restored)
    Path('broken.cbz').write_bytes(Path('deflated.cbz').read_bytes()[:-20])
    # 2.6 cover levels: a cover whose left half is a dark-grey frame (50) and right half light (200).
    mw, mh = 64, 96
    raw = b''.join(b'\0' + bytes([50] * (mw // 2) + [200] * (mw // 2)) for y in range(mh))
    Path('margin.png').write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', mw, mh, 8, 0, 0, 0, 0)) +
                                   chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))


with tempfile.TemporaryDirectory() as tmp:
    os.chdir(tmp)
    fixtures()
    print("Compiling production thumbnail path", flush=True)
    inc = [here / 'stubs', lib / 'Memory', lib / 'Comic', lib / 'GfxRenderer', lib / 'miniz/src', jpeg, png,
           lib / 'bobo-hal/include', lib / 'bobo-hal/host']
    flags = ['-D__LINUX__', '-DPNG_MAX_BUFFERED_PIXELS=16416', *['-I' + str(path) for path in inc]]
    subprocess.run(['gcc', '-w', *flags, '-c', lib / 'miniz/src/miniz_impl.c', *png.glob('*.c')], check=True)
    subprocess.run(['g++', '-std=c++20', '-w', *flags, here / 'check.cpp', here / 'bobo_hal_bridge.cpp', *list((lib / 'Comic').glob('*.cpp')),
                    lib / 'GfxRenderer/BitmapHelpers.cpp', lib / 'Memory/BuildScratch.cpp',
                    lib / 'miniz/src/InflateStream.cpp', jpeg / 'JPEGDEC.cpp', png / 'PNGdec.cpp',
                    *Path('.').glob('*.o'), '-o', 'check'], check=True)
    subprocess.run(['./check'], check=True, timeout=30)
