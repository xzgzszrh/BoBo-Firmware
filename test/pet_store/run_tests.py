"""Compile the production pet store + calendar/stats core, exercise an isolated temporary SD directory."""
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
root = here.parent.parent
with tempfile.TemporaryDirectory(prefix="pet-store-") as tmp:
    exe = Path(tmp) / "pet-store-tests"
    # The store is built only with the pet home on (src/pet/PetHome.h; 2.6 ships it off).
    flags = ["-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-pedantic", "-fno-exceptions", "-fno-rtti",
             "-DBOBO_PET_HOME=1"]
    if os.environ.get("SANITIZE"):
        flags += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    subprocess.run([os.environ.get("CXX", "g++"), *flags, "-I", here / "stubs", "-I", root / "src",
                    "-I", root / "lib/hal", "-I", root / "lib/bobo-hal/include", "-I", root / "lib/bobo-hal/host",
                    root / "src/pet/PetStore.cpp", root / "src/reading/ReadingStatsCore.cpp",
                    here / "PetStoreTest.cpp", "-o", exe], check=True)
    # Independent OS processes simulate restart, preserving only card files.
    for phase in ("write", "restart", "faults", "fence", "compact", "compactrestart", "evolve", "evolverestart"):
        subprocess.run([exe, phase], cwd=tmp, check=True)
