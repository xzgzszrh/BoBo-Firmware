#!/usr/bin/env python3
"""Offline host tests. No downloads, sockets or device access.

Run: python3 test/mcp_log_privacy/run_tests.py [--sanitize]
Build output defaults to ignored build/mcp-log-privacy/. This compiles the real
McpHttp.cpp with fake IDF I/O and all application log levels enabled. The source
contract separately guards the HTTP/catalog/service/voice log sites; it is not
a substitute for running the full catalog or third-party TLS stack. The matrix
also compiles the real policy with supported and unsafe Kconfig variants.
run_idf_tests.py separately exercises unmodified IDF log/filter/cache sources.
"""

import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent

# App and remote MCP tools moved to BoBo Cloud: the catalog lists device tools only.
CATALOG_LOGS = [
    'LOG_INF("MCP", "%u device tools", static_cast<unsigned>(list_->tools.size()))',
    'LOG_INF("MCP", "tool completed (ok=%d, bytes=%u)", ok, static_cast<unsigned>(out.size()))',
]
HTTP_LOGS = [
    'LOG_ERR("MCP", "unsupported HTTP method")',
    'LOG_ERR("MCP", "HTTP failed: HTTPS required")',
    'LOG_ERR("MCP", "HTTP failed: wifi disconnected")',
    'LOG_ERR("MCP", "not enough internal RAM for HTTPS (free %u, block %u)", static_cast<unsigned>(internalFree), static_cast<unsigned>(internalBlock))',
    'LOG_ERR("MCP", "HTTP failed: buffer allocation")',
    'LOG_ERR("MCP", "HTTP failed: log privacy unavailable")',
    'LOG_ERR("MCP", "HTTP failed: client initialization")',
    'LOG_ERR("MCP", "HTTP %s failed (stage=%s, status=%d, open_error=%d)", post ? "POST" : "GET", failure, status, static_cast<int>(err))',
]

SERVICE_LOGS = [
    'LOG_ERR("MCP", "cannot start the MCP service task")',
    'LOG_INF("MCP", "service started")',
    'LOG_ERR("MCP", "call queue full")',
    'LOG_ERR("MCP", "tool call timed out")',
    'LOG_ERR("MCP", "out of memory for the catalog")',
    'LOG_INF("MCP", "catalog built in %u ms", static_cast<unsigned>(millis() - start))',
]
VOICE_LOGS = [
    'LOG_INF("VOICE", "tool completed (ok=%d, bytes=%u)", ok, static_cast<unsigned>(out.size()))',
]

BASE_CONFIG = dict(ESP_PLATFORM=1, ESP_IDF_VERSION_MAJOR=5, ESP_IDF_VERSION_MINOR=5,
                   ESP_IDF_VERSION_PATCH=5, CONFIG_IDF_TARGET_ESP32S3=1,
                   CONFIG_LOG_VERSION=1, CONFIG_LOG_DYNAMIC_LEVEL_CONTROL=1,
                   CONFIG_LOG_TAG_LEVEL_IMPL_CACHE_AND_LINKED_LIST=1,
                   CONFIG_LOG_TAG_LEVEL_CACHE_BINARY_MIN_HEAP=1, CONFIG_LOG_TAG_LEVEL_IMPL_CACHE_SIZE=31,
                   CONFIG_ESP_TLS_USING_MBEDTLS=1, CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=1)
# None removes a macro entirely: Kconfig normally leaves disabled bools undefined.
VARIANTS = [
    ("s3", {}, True),
    ("s31", dict(ESP_IDF_VERSION_MAJOR=6, ESP_IDF_VERSION_MINOR=1, ESP_IDF_VERSION_PATCH=0,
                  CONFIG_IDF_TARGET_ESP32S3=None, CONFIG_IDF_TARGET_ESP32S31=1), True),
    ("linked-list", dict(CONFIG_LOG_TAG_LEVEL_IMPL_CACHE_AND_LINKED_LIST=None,
                         CONFIG_LOG_TAG_LEVEL_IMPL_LINKED_LIST=1), True),
    ("no-dynamic", dict(CONFIG_LOG_DYNAMIC_LEVEL_CONTROL=None), False),
    ("dynamic-zero", dict(CONFIG_LOG_DYNAMIC_LEVEL_CONTROL=0), False),
    ("tag-none", dict(CONFIG_LOG_TAG_LEVEL_IMPL_CACHE_AND_LINKED_LIST=None,
                      CONFIG_LOG_TAG_LEVEL_IMPL_NONE=1), False),
    ("no-tag-impl", dict(CONFIG_LOG_TAG_LEVEL_IMPL_CACHE_AND_LINKED_LIST=None), False),
    ("cache-array", dict(CONFIG_LOG_TAG_LEVEL_CACHE_BINARY_MIN_HEAP=None,
                         CONFIG_LOG_TAG_LEVEL_CACHE_ARRAY=1), False),
    ("cache-size", dict(CONFIG_LOG_TAG_LEVEL_IMPL_CACHE_SIZE=63), False),
    ("log-v2", dict(CONFIG_LOG_VERSION=2), False),
    ("mbedtls-debug", dict(CONFIG_MBEDTLS_DEBUG=1), False),
    ("lwip-debug", dict(CONFIG_LWIP_DEBUG=1), False),
    ("custom-tls", dict(CONFIG_ESP_TLS_CUSTOM_STACK=1), False),
    ("insecure-tls", dict(CONFIG_ESP_TLS_INSECURE=1), False),
    ("no-mbedtls", dict(CONFIG_ESP_TLS_USING_MBEDTLS=None), False),
    ("no-bundle", dict(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=None), False),
    ("unknown-idf", dict(ESP_IDF_VERSION_PATCH=6), False),
    ("non-esp", dict(ESP_PLATFORM=None), False),
    ("unknown-target", dict(CONFIG_IDF_TARGET_ESP32S3=None), False),
]

# Preserve strings while removing comments; balance calls rather than matching
# up to the first ')' (casts/size() are arguments of these log calls).
LEX = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|//[^\n]*|/\*.*?\*/', re.S)


def without_comments(text):
    return LEX.sub(lambda m: " " if m[0].startswith(("//", "/*")) else m[0], text)


def normalized(text):
    tokens = re.findall(r'"(?:\\.|[^"\\])*"|\S', text)
    return "".join(tokens)


def log_calls(text):
    result = []
    for match in re.finditer(r'\bLOG_(?:ERR|INF|DBG)\s*\(', text):
        depth = 1
        i = match.end()
        while depth:
            if i >= len(text):
                raise RuntimeError("unterminated log call")
            if text[i] == '"':
                string = re.match(r'"(?:\\.|[^"\\])*"', text[i:])
                if not string:
                    raise RuntimeError("unterminated string")
                i += string.end()
                continue
            if text[i] == "(":
                depth += 1
            elif text[i] == ")":
                depth -= 1
            i += 1
        result.append(normalized(text[match.start():i]))
    return result


def source_contract():
    sites = 0
    for filename, allowed in (("mcp/McpCatalog.cpp", CATALOG_LOGS), ("mcp/McpHttp.cpp", HTTP_LOGS),
                              ("mcp/McpService.cpp", SERVICE_LOGS), ("ai/VoiceTools.cpp", VOICE_LOGS),
                              ("mcp/HttpLogPrivacy.cpp", [])):
        text = without_comments((ROOT / "src" / filename).read_text(encoding="utf-8"))
        actual = log_calls(text)
        expected = [normalized(call) for call in allowed]
        # Strict allowlist: deleting diagnostics or adding another dynamic log is
        # a failure, including new error paths that bypass the original logger.
        if actual != expected:
            raise RuntimeError(f"{filename}: logging allowlist changed; review privacy and diagnostics")
        sites += len(actual)
        if re.search(r'\b(?:Serial|logSerial|logPrintf|printf|fprintf|puts)\b|\bESP_LOG\w*\s*\(', text):
            raise RuntimeError(f"{filename}: unreviewed logging sink")
        if re.search(r'#\s*(?:define|undef)\s+LOG_', text):
            raise RuntimeError(f"{filename}: logging must not be disabled or redirected")
    # The scoped policy assumes nobody resets tag/global levels during requests.
    # A new firmware-side setter requires an explicit concurrency/privacy review.
    for directory in (ROOT / "src", ROOT / "lib"):
        for file in directory.rglob("*"):
            if file.suffix not in (".cpp", ".c", ".h") or file.name == "HttpLogPrivacy.cpp":
                continue
            text = without_comments(file.read_text(encoding="utf-8", errors="replace"))
            if re.search(r'\besp_log_(?:level_set|set_level_master|set_default_level)\s*\(', text):
                raise RuntimeError(f"{file.relative_to(ROOT)}: new log-level mutation needs review")
    print(f"MCP log source contract: all {sites} log sites are metadata-only; no conflicting firmware setters",
          flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-only", action="store_true")
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--cxx", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build/mcp-log-privacy")
    args = parser.parse_args()
    source_contract()
    if args.source_only:
        return
    build = args.build_dir.resolve()
    build.mkdir(parents=True, exist_ok=True)
    flags = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"] if args.sanitize else ["-O2", "-DNDEBUG"]
    for name, overrides, supported in VARIANTS:
        config = dict(BASE_CONFIG, **overrides)
        defines = [f"-D{key}={value}" for key, value in config.items() if value is not None]
        executable = build / ("http-log-privacy-" + name + ("-asan" if args.sanitize else ""))
        command = shlex.split(args.cxx) + [
            "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wformat=2", "-pedantic",
            "-fno-exceptions", "-fno-rtti", '-DCROSSPOINT_VERSION="host-test"',
            f"-DPRIVACY_EXPECT_SUPPORTED={int(supported)}",
            "-I", str(HERE / "stubs"), "-I", str(ROOT / "src"),
            str(ROOT / "src/mcp/McpHttp.cpp"), str(ROOT / "src/mcp/HttpLogPrivacy.cpp"),
            str(HERE / "http_log_privacy_test.cpp"), "-o", str(executable),
        ] + defines + flags
        print(f"Configuration {name}: expect {'supported' if supported else 'fail closed'}", flush=True)
        subprocess.run(command, cwd=ROOT, check=True)
        subprocess.run([str(executable)], cwd=ROOT, check=True)
    print(f"PASS: {len(VARIANTS)} build configurations; no network or device I/O", flush=True)


if __name__ == "__main__":
    main()
