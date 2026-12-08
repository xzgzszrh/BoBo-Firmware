"""
PlatformIO post: script for the ESP32-S31 (arduino + espidf) envs: link the ESP-IDF component archives
in a fixed order, so that the same source always gives the same firmware layout.

Why: pioarduino's builder/frameworks/espidf.py puts the IDF component archives on the link line in the
order of find_lib_deps(): first the ELF target's direct dependencies in the order CMake's file API lists
them, then the other component archives the link needs, in target-name order. CMake keeps a target's
direct dependencies in a std::set ordered by the ADDRESS of each target object (cmTargetDependSet /
cmTargetDepend::operator<, Source/cmTargetDepend.h), so every CMake configure lists that first block
differently: 5 builds of the 4.7" firmware gave 5 orders. Every archive is inside one
-Wl,--start-group ... --end-group (PlatformIO's BuildProgram), so the order never decides whether the
link succeeds - but it decides in which order archive members are pulled in, i.e. where every function
lands. With an unchanged source the 4.7" cold boot moved between -1.8% and +3.4% from one build to the
next.

What:
1. The archives of the ELF's direct CMake dependencies (read from the same file-API reply pioarduino
   used) are sorted by their path below $BUILD_DIR, in the LIBS slots they already occupy. Every other
   LIBS entry - the target-name-ordered block after them, pre-built IDF libraries, -l flags, toolchain
   libraries - keeps its slot. (A first version sorted ALL component archives; that moved the stable
   block too and cost 8 B of .dram0.bss alignment padding.)
2. libtfpsacrypto.a is the one archive pioarduino assembles from its own objects plus those of its
   dependencies (build_tfpsacrypto(), merged in find_lib_deps() order), so its MEMBER order changed with
   every configure too, and with it the placement of the mbedTLS / PSA code. Its object list is sorted by
   path (PIN_MEMBERS). And the archive is rebuilt by SCons at every build (AlwaysBuild): the CMake configure
   that pioarduino runs before SCons builds the same libtfpsacrypto.a with ninja (its own objects, *.c.obj,
   in CMake's order) at the same path, and SCons only replaced that file when its own inputs had changed -
   so which of the two archives got linked depended on the mirror's build history (two builds of the same
   source linked different ones). Re-archiving 113 objects costs ~1 s.
The set of archives and objects is the same, only their order is pinned. This runs after the framework
script has filled LIBS; SCons expands $_LIBFLAGS / $SOURCES only when the commands run. The build log
lines "pin_idf_link_order:" show the fingerprints of the order CMake gave and of the pinned one. If the
file-API reply cannot be read, nothing is reordered (a warning says so).

The S3 env (prebuilt Arduino core, fixed library list) does not need it and does not run it.
"""

import hashlib
import json
import os

Import("env")  # noqa: F821  (SCons)

# Archives whose object list pioarduino assembles from several CMake targets (see above).
PIN_MEMBERS = ("libtfpsacrypto.a",)


def fingerprint(names):
    return hashlib.sha256("\n".join(names).encode()).hexdigest()[:12]


def _file_of(entry):
    """The single file node behind a LIBS entry (a NodeList from env.Library), else None."""
    if isinstance(entry, str):
        return None
    if isinstance(entry, (list, tuple)) or entry.__class__.__name__ == "NodeList":
        if len(entry) != 1:
            return None
        entry = entry[0]
    return entry if hasattr(entry, "get_abspath") else None


def _elf_dependency_archives(build_dir):
    """Build-relative paths ('esp-idf/x/libx.a') of the ELF target's direct static-library dependencies,
    from the CMake file-API reply (the input of pioarduino's find_lib_deps()); None if unreadable."""
    reply = os.path.join(build_dir, ".cmake", "api", "v1", "reply")
    try:
        index = next(f for f in os.listdir(reply) if f.startswith("codemodel-v2"))
        with open(os.path.join(reply, index), encoding="utf-8") as fp:
            conf = json.load(fp)["configurations"][0]
        targets = {}
        for t in conf["targets"]:
            with open(os.path.join(reply, t["jsonFile"]), encoding="utf-8") as fp:
                tj = json.load(fp)
            targets[tj["id"]] = tj
        elf = next(t for t in targets.values() if t.get("type") == "EXECUTABLE")
        out = set()
        for dep in elf.get("dependencies", []):
            t = targets.get(dep["id"])
            if t and t.get("type") == "STATIC_LIBRARY":
                name = t.get("nameOnDisk", "lib%s.a" % t["name"])
                out.add((t["paths"]["build"].replace("\\", "/") + "/" + name).lstrip("./"))
        return out
    except (OSError, StopIteration, KeyError, ValueError) as e:
        print("pin_idf_link_order: WARNING cannot read the CMake file-API reply (%s); order left as is" % e)
        return None


def _pin_members(env, node, build_dir):
    """Sorts the object list of an archive node (node.sources and the executor's batches, which
    $SOURCES expands from) by path below $BUILD_DIR and makes SCons rebuild it at every build.
    Returns the fingerprints before/after, or None if SCons looks different."""
    try:
        batches = node.get_executor().batches
    except AttributeError:
        return None

    def key(n):
        return os.path.relpath(os.path.abspath(n.get_abspath()), build_dir).replace("\\", "/")

    before = [key(n) for b in batches for n in b.sources]
    for b in batches:
        b.sources.sort(key=key)
    node.sources.sort(key=key)
    after = [key(n) for b in batches for n in b.sources]
    env.AlwaysBuild(node)
    return before, after


def _pin(env):
    build_dir = os.path.abspath(env.subst("$BUILD_DIR"))
    deps = _elf_dependency_archives(build_dir)
    if deps is None:
        return
    libs = list(env.get("LIBS", []))
    slots, keyed = [], []
    for i, entry in enumerate(libs):
        node = _file_of(entry)
        if node is None:
            continue
        path = os.path.abspath(node.get_abspath())
        if not os.path.normcase(path).startswith(os.path.normcase(build_dir) + os.sep):
            continue
        rel = os.path.relpath(path, build_dir).replace("\\", "/")
        if os.path.basename(rel) in PIN_MEMBERS:
            r = _pin_members(env, node, build_dir)
            if r is None:
                print("pin_idf_link_order: WARNING could not pin the member order of %s" % rel)
            else:
                print("pin_idf_link_order: %s: %d objects in path order, rebuilt by SCons (configure order %s -> pinned %s)"
                      % (rel, len(r[1]), fingerprint(r[0]), fingerprint(r[1])))
        if rel in deps:
            slots.append(i)
            keyed.append((rel, entry))
    before = [rel for rel, _ in keyed]
    keyed.sort(key=lambda kv: kv[0])
    for slot, (_, entry) in zip(slots, keyed):
        libs[slot] = entry
    env.Replace(LIBS=libs)
    print(
        "pin_idf_link_order: %d archives of the ELF's direct CMake dependencies linked in path order "
        "(CMake order %s -> pinned %s)" % (len(slots), fingerprint(before), fingerprint([k for k, _ in keyed]))
    )


_pin(env)  # noqa: F821
