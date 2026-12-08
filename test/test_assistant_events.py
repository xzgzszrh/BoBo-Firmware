"""Run from either the repository root or its test directory; only the host C++17 compiler is required."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class AssistantEventsTest(unittest.TestCase):
    def test_turns(self):
        self.compile_and_run([])

    @unittest.skipUnless(os.environ.get('BOBO_PET_SRC'), 'optional S8 checkout not selected')
    def test_s8_face_and_signature(self):
        src = Path(os.environ['BOBO_PET_SRC']).resolve()
        self.compile_and_run(['-DS7_TEST_PET', '-I' + str(src), str(src / 'pet/PetFace.cpp')])

    def compile_and_run(self, extra):
        with tempfile.TemporaryDirectory() as work:
            binary = Path(work) / 'events'
            subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++17', '-Wall', '-Wextra', '-Werror',
                            '-Isrc', 'test/assistant_events_test.cpp', 'src/ai/AssistantEvents.cpp',
                            *extra, '-o', str(binary)], cwd=ROOT, check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == '__main__':
    unittest.main()
