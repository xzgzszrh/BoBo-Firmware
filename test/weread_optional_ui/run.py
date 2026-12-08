"""Run the public-book visibility regression against the production export reader (no device)."""
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
root = here.parents[1]
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'visibility'
    subprocess.run([os.getenv('CXX', 'g++'), '-std=c++20', '-I', here / 'stubs',
                    '-I', root / 'lib/hal', '-I', root / 'src', here / 'test_book_visibility.cpp',
                    root / 'src/reading/WeReadBookPath.cpp', root / 'src/reading/WeReadLegacyExport.cpp',
                    '-o', exe], check=True)
    subprocess.run([exe], check=True)
print('Public and private book visibility: PASS')
