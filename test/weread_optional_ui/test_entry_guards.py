"""Wiring guards for the real reader and recents; book visibility itself is run as C++."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]


def body(path, start, end):
    text = (ROOT / path).read_text(encoding="utf-8").split(start, 1)[1]
    return text.split(end, 1)[0]


class EntryGuards(unittest.TestCase):
    def test_direct_reader_checks_before_reboot_or_path_rewrite(self):
        route = body("src/activities/ActivityManager.cpp", "void ActivityManager::goToReader(", "\n}")
        gate = route.index("!reading::bookPathAvailable(path)")
        self.assertLess(gate, route.index("silentRestartToReader()"))
        self.assertLess(gate, route.index("weread::installed() && WeReadStore::findBookIdForPath"))
        factory = body("src/activities/reader/ReaderActivity.cpp", "ReaderActivity::create(", "\n}")
        self.assertLess(factory.index("!reading::bookPathAvailable(path)"), factory.index("comic::isComicPath(path)"))

    def test_disabled_is_not_the_same_as_missing(self):
        missing = body("src/RecentBooksStore.cpp", "bool fileMissing(", "\n}")
        self.assertLess(missing.index("if (!reading::bookPathAvailable(path)) return false;"),
                        missing.index("bobo::storage::open(path.c_str())"))
        self.assertIn("if (!f) return true;", missing)
        for method in ("isMissing", "pruneMissing"):
            self.assertIn("fileMissing", body("src/RecentBooksStore.cpp", "bool RecentBooksStore::" + method + "(", "\n}"))


if __name__ == "__main__":
    unittest.main()
