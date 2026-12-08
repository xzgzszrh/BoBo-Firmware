"""Offline reader-open routing test. Run with python3 -B test/book_open_feedback/run.py (native host or WSL)."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def read(name):
    return (ROOT / name).read_text(encoding="utf-8")


def function(source, name):
    # These out-of-line definitions close with an unindented brace.
    return re.search(r"^(?:bool|void) " + re.escape(name) + r"\(.*?^\}", source, re.M | re.S)[0]


class BookOpening(unittest.TestCase):
    def test_live_routing(self):
        manager = read("src/activities/ActivityManager.cpp")
        library = read("src/reading/LibraryEvents.cpp")
        routes = [function(manager, "ActivityManager::" + method) for method in
                  ("showBookOpening", "goToReader", "launchGrantedReader")]
        routes.append("namespace reading {\n" + function(library, "openLocalBook") + "\n}")
        with tempfile.TemporaryDirectory() as tmpdir:
            tmp = Path(tmpdir)
            (tmp / "routes.inc").write_text("\n".join(routes), encoding="utf-8")
            exe = tmp / ("routes.exe" if os.name == "nt" else "routes")
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-I", str(tmp), "-I", str(ROOT / "lib/Utf8"),
                            str(ROOT / "lib/Utf8/Utf8.cpp"), str(HERE / "routes.cpp"),
                            "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_restore_keeps_panel_and_comic_does_not_repeat_prompt(self):
        main = read("src/main.cpp")
        calls = re.findall(r"activityManager\.goToReader\(([^;]+)\);", main)
        self.assertTrue(calls)
        self.assertTrue(all("ReaderEntry::KeepFrame" in args for args in calls))
        self.assertIn("resume == BootResume::SplashlessWake && !needsWakeRefresh", main)
        self.assertIn("retained ? ActivityManager::ReaderEntry::KeepFrame : ActivityManager::ReaderEntry::Open", main)
        restart = function(main.replace("static void silentRestartTo(", "void silentRestartTo("), "silentRestartTo")
        self.assertRegex(restart, r"target != SILENT_REBOOT_TARGET_READER && target != SILENT_REBOOT_TARGET_GRANTED_READER\)\s+GUI\.drawPopup")
        self.assertNotIn("GUI.drawPopup", function(read("src/activities/reader/ComicReaderActivity.cpp"),
                                                    "ComicReaderActivity::renderBook"))

    def test_wait_text_in_every_language(self):
        for lang in (ROOT / "lib/I18n/translations").glob("*.yaml"):
            with self.subTest(lang=lang.stem):
                text = lang.read_text(encoding="utf-8")
                self.assertRegex(text, r'(?m)^STR_OPENING_BOOK: "[^"\n]+"\r?$')
                # Exactly one %s: the title, shortened alone so the closing quote always shows.
                self.assertRegex(text, r'(?m)^STR_OPENING_BOOK_FMT: "[^"%\n]*%s[^"%\n]*"\r?$')


if __name__ == "__main__":
    unittest.main(verbosity=2)
