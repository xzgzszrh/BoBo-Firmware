"""Offline support protocol, privacy-boundary and native whitelist-ring tests."""
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("decoder", ROOT / "scripts/decode_support_diag.py")
decoder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(decoder)


def frames(doc):
    body = json.dumps(doc, separators=(",", ":")).encode()
    result = [f"BOBO_DIAG_BEGIN:1:{len(body)}"]
    result += [f"BOBO_DIAG_DATA:{i}:{body[i:i+32].hex()}" for i in range(0, len(body), 32)]
    return result + [f"BOBO_DIAG_END:{len(body)}"]


class SupportTests(unittest.TestCase):
    def setUp(self):
        self.doc = dict(schemaVersion=1, device={}, memory={}, storage={}, network={}, auth={}, logs="safe", crash="no-panic-reset")

    def test_framing_excludes_arbitrary_legacy_logs(self):
        secrets = ["Authorization: Bearer SENTINEL", 'Cookie: wr_skey=SENTINEL',
                   '{"API_KEY":"SENTINEL"}', 'https://host/?%74%6f%6b%65%6e=SENTINEL',
                   'sEt-CoOkIe: wr_rt=SENTINEL', r'{"token":"SENTINEL"}']
        capture = []
        for frame in frames(self.doc):
            capture.extend(secrets)
            capture.append(frame)
        self.assertEqual(decoder.decode(capture), self.doc)
        self.assertNotIn("SENTINEL", json.dumps(decoder.decode(capture)))

    def test_incomplete_duplicate_out_of_order_and_large_streams_rejected(self):
        data = frames(self.doc)
        for invalid in [data[:-1], data[:2] + data[1:], data[:1] + data[2:],
                        ["BOBO_DIAG_BEGIN:1:262144"], data[:-1] + ["BOBO_DIAG_END:0"]]:
            with self.assertRaises(ValueError):
                decoder.decode(invalid)

    def test_credential_payload_is_not_a_usb_snapshot(self):
        self.doc["credentials"] = {"wereadToken": "SENTINEL"}
        with self.assertRaises(ValueError):
            decoder.decode(frames(self.doc))

    def test_source_security_boundaries(self):
        diag = (ROOT / "src/diagnostics/Diagnostics.cpp").read_text(encoding="utf-8")
        for forbidden in ("getLastLogs(", "getPanicInfo(", "loadSession(", "getApiKey(", "copyCachedSessionCookie(",
                          "Storage.open", "Storage.write", "WiFi.SSID", "WiFi.localIP", "hardwareId(",
                          # the same calls through bobo-hal (scripts/bobo_storage_codemod.py, bobo_net_codemod.py)
                          "bobo::storage::open", "bobo::storage::write", "bobo::net::wifi::ssid",
                          "bobo::net::wifi::localIP"):
            self.assertNotIn(forbidden, diag)
        # supportRequest() alone: the WeRead relay calls after it may check in.
        transport = (ROOT / "src/network/BoBoCloud.cpp").read_text(encoding="utf-8").split("int supportRequest(")[1].split("int wereadSkill(")[0]
        for forbidden in ("setInsecure", "httprequest::", "checkinLocked", "LOG_INF", "LOG_DBG"):
            self.assertNotIn(forbidden, transport)
        self.assertIn("setCACert(support::TRUST_ROOTS)", transport)
        self.assertIn("setFollowRedirects(0)", transport)
        self.assertIn('base.compare(0, 8, "https://")', transport)
        main = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
        exclusive = main.index("if (activityManager.requiresExclusiveStorageLoop()) {")
        end = main.index("\n  }", exclusive)
        exclusive_body = main[exclusive:end]
        self.assertLess(exclusive_body.index("support::stopUsb();"), exclusive_body.index("return;"))
        pump = main.index("support::pumpUsb();")
        self.assertLess(end, pump)
        self.assertLess(pump, main.index("if (receivedLine) {"))

        # While the support UI is active only an exact diagnostic verb may dispatch.
        # Check containment, not just order: a handler below the guard is not protected.
        dispatch = main.split("if (receivedLine) {", 1)[1].split("serialInput.clear();", 1)[0]
        diag, guarded = dispatch.split("} else if (!support::uiActive()) {", 1)
        self.assertRegex(diag, r'if \(strcmp\(line, "BOBO_DIAG"\) == 0 \|\| strcmp\(line, "CMD:BOBO_DIAG"\) == 0\) '
                               r'\{\s*support::requestUsbSnapshot\(\);\s*$')
        guard_body, after_guard = guarded.split("\n    }", 1)
        self.assertFalse(after_guard.strip())
        for token in ('strncmp(line, "BOBO:", 5) == 0', 'strncmp(line, "CMD:", 4) == 0',
                      'devproto::handle(', 'WebSetupService::handle(', 'serialcommands::handle('):
            self.assertIn(token, guard_body)
            self.assertEqual(main.count(token), guard_body.count(token))
        upload = (ROOT / "src/diagnostics/SupportUpload.cpp").read_text(encoding="utf-8")
        self.assertLess(upload.index("if (!work.upload)"), upload.index("copyCachedSessionCookie("))
        self.assertIn("if (work.consent.wereadToken)", upload)
        self.assertNotIn("skillApiKey = work", upload)  # the Skill key lives in BoBo Cloud only
        self.assertIn("wipe(body.data.get(), body.size)", upload)
        self.assertIn("work.consent.reset()", upload)

    def test_native_ring_policy_wipe_and_bounds(self):
        compiler = shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("native C++ compiler unavailable; run under WSL or a native test toolchain")
        with tempfile.TemporaryDirectory() as temporary:
            temp = Path(temporary)
            (temp / "check.cpp").write_text(r'''
#include "src/diagnostics/SupportPolicy.h"
#include <bobo/time.h>
#include <cassert>
#include <cstring>
#include <initializer_list>
unsigned long bobo::time::millis() { return 42; }
int main() {
  support::Consent c;
  assert(!c.diagnostics && !c.wereadToken);
  c = {true,true}; c.reset();
  assert(!c.diagnostics && !c.wereadToken);
  char secret[] = "SENTINEL"; support::wipe(secret, sizeof(secret));
  for (char value : secret) assert(value == 0);
  assert(support::validTicketId("ticket-abc_123"));
  for (const char* id : {"", "../other", "//evil", "id?token=x", "id%2fother", "id\nCookie:x"})
    assert(!support::validTicketId(id));
  const char* chinese = "中文";
  assert(support::reviewPrefixBytes(chinese, strlen(chinese), 4) == 3);
  assert(support::reviewPrefixBytes(chinese, strlen(chinese), 80) == strlen(chinese));
  char description[513];
  memset(description, 'W', 512); description[512] = 0;
  size_t offset = 0, chunks = 0;
  while (offset < 512) {
    const size_t n = support::reviewPrefixBytes(description + offset, 512 - offset, 80);
    assert(n > 0 && n <= 80); offset += n; ++chunks;
  }
  assert(offset == 512 && chunks <= 7);
  assert(support::reviewPrefixBytes("a\xf0\x9f\x8c\x8d", 5, 4) == 1);
  char logs[2048];
  assert(support::copyEventLog(logs, sizeof(logs)) > 0);
  assert(strstr(logs, "truncated=false"));
  for (int i = 0; i < 40; ++i) support::record(support::Event::SessionInvalid);
  support::recordSkillResult(401, -2010);
  const auto size = support::copyEventLog(logs, sizeof(logs));
  assert(size > 0 && size < sizeof(logs));
  assert(strstr(logs, "truncated=true") && strstr(logs, "rawLogs=excluded"));
  assert(strstr(logs, "skill.observed=1 http=401 error=-2010"));
  assert(strstr(logs, "activeNetworkProbe=not-run"));
  support::recordSkillResult(1000000, 1000000);
  support::copyEventLog(logs, sizeof(logs));
  assert(strstr(logs, "skill.observed=1 http=-1 error=-1"));
  char tiny[4]; assert(support::copyEventLog(tiny, sizeof(tiny)) == 0 && tiny[0] == 0);
}
''', encoding="utf-8")
            executable = temp / "check"
            subprocess.run([compiler, "-std=c++20", "-pthread", "-Wall", "-Wextra", "-Werror",
                            "-I" + str(temp), "-I" + str(ROOT), "-I" + str(ROOT / "lib/SupportDiagnostics"), "-I" + str(ROOT / "lib/bobo-hal/include"), "-I" + str(ROOT / "lib/bobo-hal/host"),
                            str(temp / "check.cpp"), str(ROOT / "lib/SupportDiagnostics/SupportEvents.cpp"),
                            "-o", str(executable)], check=True)
            subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    unittest.main(verbosity=2)
