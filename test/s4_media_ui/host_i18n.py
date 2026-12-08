"""Link firmware UI tests against real, freshly generated translations, not a tr() stub."""
from pathlib import Path
import shutil
import subprocess
import sys


def sources(temp):
    root = Path(__file__).resolve().parents[2]
    lib = root / 'lib/I18n'
    # Keep quoted includes next to their generated headers, even if PlatformIO's
    # working copy contains tables from a different language set/build.
    for name in ('I18n.h', 'I18n.cpp'):
        shutil.copyfile(lib / name, temp / name)
    subprocess.run([sys.executable, root / 'scripts/gen_i18n.py', lib / 'translations', temp,
                    '--strip-unused'], check=True, cwd=root)
    return [temp / 'I18n.cpp', temp / 'I18nStrings.cpp']
