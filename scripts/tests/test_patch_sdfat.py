"""Exercise the SdFat patch transaction with real Git and isolated files."""

import difflib
import hashlib
import importlib.util
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


SCRIPT = Path(__file__).resolve().parents[1] / "patch_sdfat.py"


class PatchSdFatTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Missing Git is a test failure, not a skipped verification.
        subprocess.run(["git", "--version"], check=True, capture_output=True)
        cls.fixture_root = SCRIPT.parents[1] / ".pio" / "isolation" / "test-fixtures"
        cls.fixture_root.mkdir(parents=True, exist_ok=True)

    def setUp(self):
        spec = importlib.util.spec_from_file_location("patch_sdfat_under_test", SCRIPT)
        self.module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.module)
        self.temp = tempfile.TemporaryDirectory(prefix="sdfat-", dir=self.fixture_root)
        self.addCleanup(self.temp.cleanup)
        self.project = Path(self.temp.name)
        self.dependency = self.project / ".pio" / "libdeps" / "fixture" / "SdFat"
        self.dependency.mkdir(parents=True)
        (self.dependency / "library.properties").write_bytes(b"name=SdFat\nversion=2.3.1\n")
        self.patch_dir = self.project / "scripts" / "sdfat_patches"
        self.patch_dir.mkdir(parents=True)
        self.originals = {}
        self.patched = {}
        rows = []
        for index, relative in enumerate(("src/common/FsCache.cpp", "src/SdFatConfig.h"), 1):
            before = ("context\nbefore_%d\ntail\n" % index).encode("ascii")
            after = ("context\nafter_%d\ntail\n" % index).encode("ascii")
            name = "%04d-fixture.patch" % index
            patch = "".join(difflib.unified_diff(
                before.decode().splitlines(keepends=True),
                after.decode().splitlines(keepends=True),
                fromfile="a/" + relative, tofile="b/" + relative,
            )).encode("ascii")
            target = self.dependency / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(before)
            (self.patch_dir / name).write_bytes(patch)
            self.originals[relative] = before
            self.patched[relative] = after
            rows.append((name, relative, hashlib.sha256(before).hexdigest(),
                         hashlib.sha256(after).hexdigest()))
        # Only fixture hashes/paths vary; the actual apply_patches and Git run unchanged.
        self.module.PATCHES = tuple(rows)

    def snapshot(self):
        return {relative: ((self.dependency / relative).read_bytes(),
                           (self.dependency / relative).stat().st_mtime_ns)
                for relative in self.originals}

    def crlf_patches(self):
        for name, _, _, _ in self.module.PATCHES:
            path = self.patch_dir / name
            path.write_bytes(path.read_bytes().replace(b"\n", b"\r\n"))

    def apply(self):
        self.module.apply_patches(self.project, self.dependency)

    def assert_patched(self):
        for relative, expected in self.patched.items():
            self.assertEqual((self.dependency / relative).read_bytes(), expected)

    def check_upstream(self, crlf=False):
        if crlf:
            self.crlf_patches()
        self.apply()
        self.assert_patched()
        before = self.snapshot()
        self.apply()
        self.assertEqual(self.snapshot(), before)

    def check_already_patched(self, crlf=False):
        if crlf:
            self.crlf_patches()
        for relative, data in self.patched.items():
            path = self.dependency / relative
            path.write_bytes(data)
            os.utime(path, ns=(1600000000000000000, 1600000000000000000))
        before = self.snapshot()
        self.apply()
        self.assertEqual(self.snapshot(), before)

    def test_lf_upstream_application(self):
        self.check_upstream()

    def test_crlf_upstream_application(self):
        self.check_upstream(crlf=True)

    def test_lf_already_patched_is_not_rewritten(self):
        self.check_already_patched()

    def test_crlf_already_patched_is_not_rewritten(self):
        self.check_already_patched(crlf=True)

    def test_unrecognized_first_source_rejected(self):
        (self.dependency / self.module.PATCHES[0][1]).write_bytes(b"unreviewed\n")
        before = self.snapshot()
        with self.assertRaisesRegex(RuntimeError, "Unrecognized SdFat source"):
            self.apply()
        self.assertEqual(self.snapshot(), before)

    def test_unrecognized_second_source_does_not_apply_first(self):
        (self.dependency / self.module.PATCHES[1][1]).write_bytes(b"unreviewed\n")
        before = self.snapshot()
        with self.assertRaisesRegex(RuntimeError, "Unrecognized SdFat source"):
            self.apply()
        self.assertEqual(self.snapshot(), before)

    def test_second_patch_failure_does_not_apply_first(self):
        patch = self.patch_dir / self.module.PATCHES[1][0]
        patch.write_bytes(patch.read_bytes().replace(b"-before_2", b"-wrong_2"))
        before = self.snapshot()
        with self.assertRaisesRegex(RuntimeError, "SdFat patch does not apply: 0002"):
            self.apply()
        self.assertEqual(self.snapshot(), before)

    def test_wrong_version_rejected(self):
        (self.dependency / "library.properties").write_bytes(b"version=9.9.9\n")
        before = self.snapshot()
        with self.assertRaisesRegex(RuntimeError, "require version 2.3.1"):
            self.apply()
        self.assertEqual(self.snapshot(), before)

    def test_dependency_outside_project_rejected(self):
        outside = self.project / "outside"
        outside.mkdir()
        with self.assertRaisesRegex(RuntimeError, "must be inside"):
            self.module.apply_patches(self.project, outside)
        self.assertEqual(list(outside.iterdir()), [])


if __name__ == "__main__":
    unittest.main(verbosity=2)
