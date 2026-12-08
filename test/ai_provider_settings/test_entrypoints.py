"""Source-level contract checks alongside provider_test.cpp's executable policy tests.
The account endpoint, OTP and voice session are intentionally NOT exercised online.
"""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[2]


def source(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def method(text, name):
    # Function bodies end with a brace in column zero (project clang-format).
    return text.split(name + "(", 1)[1].split("\n}", 1)[0]


class EntryPoints(unittest.TestCase):
    def test_only_explicit_refresh_starts_query(self):
        page = source("src/activities/ai/AiSettingsActivity.cpp")
        self.assertEqual(len(re.findall(r"(?<!::)\brefresh\(\)\s*;", page)), 1)
        self.assertRegex(page, r"case Action::Refresh:\s*refresh\(\);")
        self.assertEqual(page.count("bobocloud::aiAccount("), 1)
        # The query runs on its own task (FreeRTOS spelling before the bobo-hal migration, bobo::os after it).
        self.assertRegex(method(page, "AiSettingsActivity::refresh"),
                         r"xTaskCreatePinnedToCore\(Query::run|bobo::os::spawn\(\{[^}]*\},\s*Query::run")
        self.assertNotIn("NetworkStartup::", page)
        self.assertNotIn("WiFi.", page)
        self.assertNotIn("bobo::net::", page)  # the same service through bobo-hal (scripts/bobo_net_codemod.py)
        self.assertNotIn("refresh()", method(page, "AiSettingsActivity::onEnter"))
        self.assertNotIn("refresh()", method(page, "AiSettingsActivity::openVoicePicker"))

    def test_browsing_and_enabling_are_not_sign_in_or_configuration(self):
        guide = source("src/activities/onboarding/OnboardingActivity.cpp")
        enable = method(guide, "OnboardingActivity::setRoute")
        for k in ("openAccount", "openWifi", "refresh", "aiService", "aiVoiceName"):
            self.assertNotIn(k, enable)
        self.assertNotIn("setRoute(", method(guide, "OnboardingActivity::move"))
        page = source("src/activities/ai/AiSettingsActivity.cpp")
        choose = page.split("case Action::Enable:", 1)[1].split("case Action::", 1)[0]
        self.assertIn("chooseProvider", choose)
        for k in ("startActivity", "signIn", "refresh", "chooseService"):
            self.assertNotIn(k, choose)
        self.assertNotIn("chooseProvider", method(page, "AiSettingsActivity::rebuildRows"))
        self.assertNotIn("saveToFile", method(page, "AiSettingsActivity::rebuildRows"))

    def test_catalog_and_balance_do_not_escape_the_requesting_page(self):
        page = source("src/activities/ai/AiSettingsActivity.cpp")
        self.assertNotRegex(page, r"\bstatic\s+(?:char\s+balance|.*AiAccount|.*vector<)")
        self.assertNotIn("setServiceOptions", page)
        self.assertIn("query_->scope.accepts(scope_)", method(page, "AiSettingsActivity::openVoicePicker"))
        picker = source("src/activities/ai/AiVoiceSelectActivity.cpp")
        for op in ("activateIndex", "buildScreen", "loop"):
            self.assertIn("current()", method(picker, "AiVoiceSelectActivity::" + op))
        self.assertNotIn("aiAccount(", picker)
        self.assertNotIn("aiVoiceRoute", picker)

    def test_unconfigured_cloud_voice_refuses_before_preparation(self):
        start = method(source("src/ai/VoiceAssistant.cpp"), "VoiceAssistant::start")
        policy, rest = start.split("if (refusal) {", 1)
        self.assertRegex(policy, r"if \(route == Route::Cloud && !bobocloud::origin::configured\)\s*"
                                 r"\{\s*refusal = tr\(STR_\w+\);")
        refused = rest.split("\n  }", 1)[0]
        self.assertIn("state_.phase = Phase::Error;", refused)
        self.assertTrue(refused.rstrip().endswith("return false;"))
        end_of_refusal = start.index(refused) + len(refused)
        for operation in ("playbackFocus::acquire(", "capsule::cancelUpload(", "prepareOnCaller(", "taskStack_.start("):
            self.assertLess(end_of_refusal, start.index(operation), operation)

    def test_three_languages_cover_provider_rows(self):
        keys = re.findall(r"\btr\((STR_\w+)\)", source("src/activities/ai/AiSettingsActivity.cpp"))
        for lang in ("english", "chinese", "chinese_traditional"):
            yaml = source(f"lib/I18n/translations/{lang}.yaml")
            for key in set(keys):
                self.assertEqual(len(re.findall(rf'^{key}:\s*".+"\s*$', yaml, re.M)), 1, (lang, key))


if __name__ == "__main__":
    unittest.main()
