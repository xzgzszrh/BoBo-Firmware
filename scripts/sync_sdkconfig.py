"""Keep the generated sdkconfig.<env> in step with sdkconfig.defaults (ESP32-S31).

ESP-IDF writes sdkconfig.<env> from sdkconfig.defaults once and from then on
keeps its own values, so a default changed later never reaches an existing
build tree: CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL stayed at 2048 in local S31
builds long after the defaults moved it to 16, and every small allocation kept
fragmenting the internal RAM. Before each build this sets every option the
defaults name to the value they give it; options the defaults leave alone are
kept, and an up-to-date file is not touched (a rewrite makes IDF reconfigure).
(Choice groups are not resolved here: change those in menuconfig.)

The "Deprecated options" block at the end lists old names of current options.
IDF reads it after them, so a stale old name there (CONFIG_ESP32_WIFI_IRAM_OPT=y)
would undo the new value: a rewritten file leaves the block out, and IDF writes
it again from the resolved values.
"""

import re
from pathlib import Path

Import("env")

DEPRECATED_START = "# Deprecated options for backward compatibility"
DEPRECATED_END = "# End of deprecated options"
OPTION = re.compile(r"^(CONFIG_[A-Za-z0-9_]+)=(.*)$")
UNSET = re.compile(r"^# (CONFIG_[A-Za-z0-9_]+) is not set$")


def parse(line):
    m = OPTION.match(line)
    if m:
        return m.group(1), m.group(2)
    m = UNSET.match(line)
    if m:
        return m.group(1), "n"
    return None, None


def render(key, value):
    return f"# {key} is not set" if value == "n" else f"{key}={value}"


project = Path(env.subst("$PROJECT_DIR"))
pioenv = env.subst("$PIOENV")
defaults = project / "sdkconfig.defaults"
generated = project / f"sdkconfig.{pioenv}"
if defaults.exists() and generated.exists():
    wanted = {}
    for line in defaults.read_text(encoding="utf-8").splitlines():
        key, value = parse(line.strip())
        if key:
            wanted[key] = value
    out, tail, seen, changes = [], [], set(), []
    deprecated = False
    for line in generated.read_text(encoding="utf-8").splitlines():
        if line == DEPRECATED_START:
            deprecated = True
        key, _ = parse(line)
        if deprecated:
            deprecated = line != DEPRECATED_END
            # The defaults may still use an old name: it counts where it is,
            # and stays (with the wanted value) if the block is left out.
            if key in wanted:
                seen.add(key)
                want = render(key, wanted[key])
                if line != want:
                    changes.append(f"{line} -> {want}")
                tail.append(want)
            continue
        if key in wanted:
            seen.add(key)
            want = render(key, wanted[key])
            if line != want:
                changes.append(f"{line} -> {want}")
                line = want
        out.append(line)
    for key in sorted(wanted.keys() - seen):
        # New in the defaults: the next configure places it (or drops it when
        # its dependencies are off).
        tail.append(render(key, wanted[key]))
        changes.append(f"added {render(key, wanted[key])}")
    if changes:
        generated.write_text("\n".join(out + tail) + "\n", encoding="utf-8")
        for change in changes:
            print(f"sdkconfig.{pioenv}: {change}")
