"""Offline source guards for reading-time consent; not hardware/UI execution tests."""

import json
from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[2]
KEY = "wereadReadingTimeSync"


def read(relative):
    return (ROOT / relative).read_text(encoding="utf-8")


def between(text, start, end):
    return text.split(start, 1)[1].split(end, 1)[0]


class ReadingTimeConsentSourceTests(unittest.TestCase):
    def test_default_is_atomic_off_and_position_default_is_unchanged(self):
        header = read("src/CrossPointSettings.h")
        self.assertRegex(header, r"std::atomic<bool>\s+wereadReadingTimeSync\{false\}")
        self.assertIn("uint8_t wereadAutoSync = 1;", header)

    def test_load_and_save_fail_closed(self):
        source = read("src/CrossPointSettings.cpp")
        save = between(source, "void CrossPointSettings::toJson", "bool CrossPointSettings::fromJson")
        load = between(source, "bool CrossPointSettings::fromJson", "CrossPointSettings::StatusBarSpec")
        self.assertRegex(save, r'doc\["wereadReadingTimeSync"\]\s*=\s*'
                              r'WeReadReadingTimePolicy::transportAvailable\(\)\s*&&\s*'
                              r'wereadReadingTimeSync\.load\(\)')
        self.assertIn('const auto readingTimeSync = doc["wereadReadingTimeSync"];', load)
        self.assertIn("readingTimeSync.is<bool>() && readingTimeSync.as<bool>()", load)
        self.assertIn("wereadReadingTimeSync.store(WeReadReadingTimePolicy::transportAvailable() && "
                      "requestedReadingTimeSync);", load)
        sanitation = between(load, "const auto readingTimeSync", "uint8_t rawMode")
        self.assertIn("requestedReadingTimeSync && !WeReadReadingTimePolicy::transportAvailable()", sanitation)
        self.assertIn("needsResave = true;", sanitation)

    def test_not_in_generic_registry_or_raw_member_pointer_ui(self):
        self.assertNotIn(KEY, read("src/SettingsList.h"))
        source = read("src/activities/settings/SettingsActivity.cpp")
        self.assertNotIn("&CrossPointSettings::" + KEY, source)
        row = between(source, "case SettingPage::WeRead:", "default:")
        self.assertIn("STR_CFG_TIME_SYNC", row)
        self.assertRegex(row, r'wereadReadingTimeSync\.load\(\).*?nullptr')

    def test_interception_precedes_generic_writes(self):
        source = read("src/activities/settings/SettingsActivity.cpp")
        toggle = between(source, "void SettingsActivity::toggleCurrentSetting()", "void SettingsActivity::syncQuick")
        self.assertLess(toggle.index("setting.nameId == StrId::STR_CFG_TIME_SYNC"),
                        toggle.index("setting.type == SettingType::TOGGLE"))
        self.assertRegex(toggle, r'if \(setting\.nameId == StrId::STR_CFG_TIME_SYNC\)\s*\{\s*'
                                r'toggleReadingTimeSync\(\);\s*return;')

    def test_cancel_oom_and_unavailable_never_enable(self):
        source = read("src/activities/settings/SettingsActivity.cpp")
        flow = between(source, "void SettingsActivity::toggleReadingTimeSync()", "void SettingsActivity::openValueDialog")
        self.assertLess(flow.index("wereadReadingTimeSync.exchange(false)"), flow.index("makeUniqueNoThrow"))
        allocation = between(flow, "if (!dialog)", "startActivityForResult")
        self.assertIn("return;", allocation)
        self.assertNotIn("store(true)", allocation)
        cancellation = between(flow, "if (result.isCancelled)", "if (!WeReadReadingTimePolicy")
        self.assertIn("return;", cancellation)
        self.assertNotIn("store(true)", cancellation)
        unavailable = between(flow, "if (!WeReadReadingTimePolicy::transportAvailable())",
                              "SETTINGS.wereadReadingTimeSync.store(true)")
        self.assertIn("wereadReadingTimeSync.store(false)", unavailable)
        self.assertIn("STR_CFG_TIME_UNAVAILABLE", unavailable)
        self.assertIn("return;", unavailable)
        self.assertNotIn("saveToFile", unavailable)

    def test_risk_dialog_defaults_to_cancel_and_only_accepts_explicit_choice(self):
        dialog = read("src/activities/weread/WeReadReadingTimeConsentActivity.cpp")
        self.assertIn("cancelled.isCancelled = true;", dialog)
        self.assertIn("{tr(STR_CANCEL), tr(STR_CFG_TIME_RISK_ACCEPT)}", dialog)
        self.assertRegex(dialog, r'showMessage\([^;]*options, 2, 0,')
        self.assertIn("result.isCancelled = index != 1;", dialog)
        loop = between(dialog, "void WeReadReadingTimeConsentActivity::loop()", "void WeReadReadingTimeConsentActivity::render")
        self.assertIn("result.isCancelled = true;", loop)
        self.assertNotIn("SETTINGS", dialog)

    def test_web_rejects_key_presence_before_any_setting_mutation(self):
        source = read("src/network/CrossPointWebServerSettings.cpp")
        post = between(source, "void CrossPointWebServer::handlePostSettings()", "// ---- Wi-Fi Credentials API ----")
        preflight = post.split("getSettingsList", 1)[0]
        self.assertIn("for (JsonPairConst entry : doc.as<JsonObjectConst>())", preflight)
        self.assertIn('strcmp(entry.key().c_str(), "wereadReadingTimeSync") == 0', preflight)
        self.assertIn('server->send(403, "text/plain", tr(STR_CFG_TIME_REMOTE_DISABLED));', preflight)
        self.assertIn("return;", preflight)
        self.assertNotIn("SETTINGS.", preflight)
        self.assertLess(post.index("STR_CFG_TIME_REMOTE_DISABLED"), post.index("SETTINGS.*"))

    def test_transport_is_unavailable_and_strings_are_complete(self):
        policy = read("src/activities/weread/WeReadReadingTimePolicy.h")
        self.assertRegex(policy, r'constexpr bool transportAvailable\(\)\s*\{\s*return false;\s*\}')
        keys = ("STR_CFG_TIME_SYNC", "STR_CFG_TIME_RISK_TITLE", "STR_CFG_TIME_RISK_BODY",
                "STR_CFG_TIME_RISK_ACCEPT", "STR_CFG_TIME_UNAVAILABLE_HINT", "STR_CFG_TIME_UNAVAILABLE",
                "STR_CFG_TIME_REMOTE_DISABLED", "STR_CFG_TIME_EXPLAIN")
        translations = {}
        for language in ("chinese", "english"):
            text = read(f"lib/I18n/translations/{language}.yaml")
            translations[language] = {}
            for key in keys:
                matches = re.findall(rf"^{key}:\s*(.+)$", text, re.MULTILINE)
                self.assertEqual(len(matches), 1, f"{language}: missing or duplicate {key}")
                translations[language][key] = json.loads(matches[0])
        self.assertIn("封禁", translations["chinese"]["STR_CFG_TIME_RISK_BODY"])
        self.assertIn("不保证", translations["chinese"]["STR_CFG_TIME_RISK_BODY"])
        self.assertEqual("我已了解风险，仍要开启", translations["chinese"]["STR_CFG_TIME_RISK_ACCEPT"])
        self.assertIn("ban", translations["english"]["STR_CFG_TIME_RISK_BODY"])
        self.assertIn("not guaranteed", translations["english"]["STR_CFG_TIME_RISK_BODY"])
        self.assertIn("保持关闭", translations["chinese"]["STR_CFG_TIME_UNAVAILABLE"])
        self.assertIn("remains off", translations["english"]["STR_CFG_TIME_UNAVAILABLE"])


if __name__ == "__main__":
    unittest.main()
