"""A2 host tests: the reading-habit projection and the consent book (src/agent/AgentCore.cpp), and the
secretary's local replies (src/agent/SecretaryCore.cpp). Run from either the repository root or its test directory;
only a host C++17 compiler is required.

test_glue (3.97 static DRAM) compiles the firmware glue itself (src/agent/AgentContext.cpp,
src/agent/Secretary.cpp) unchanged against test/agent_glue/stubs and the real ArduinoJson: the consent
book and the secretary state live on the heap only while an account is signed in. ArduinoJson is the
project's installed dependency (.pio/libdeps/*/ArduinoJson/src) or ARDUINOJSON_SRC; nothing is downloaded."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


def arduino_json():
    env = os.environ.get('ARDUINOJSON_SRC')
    if env and (Path(env) / 'ArduinoJson.h').is_file():
        return Path(env)
    found = next(iter(ROOT.glob('.pio/libdeps/*/ArduinoJson/src/ArduinoJson.h')), None)
    return found.parent if found else None


class AgentCoreTest(unittest.TestCase):
    def build_and_run(self, test, *sources, std='-std=c++17', includes=()):
        with tempfile.TemporaryDirectory() as work:
            binary = Path(work) / 'test'
            subprocess.run([os.environ.get('CXX', 'g++'), std, '-Wall', '-Wextra', '-Werror', *includes,
                            '-Isrc', test, 'src/agent/AgentCore.cpp', 'src/reading/ReadingStatsCore.cpp', *sources,
                            '-o', str(binary)], cwd=ROOT, check=True)
            subprocess.run([str(binary)], check=True)

    def test_core(self):
        self.build_and_run('test/agent_core_test.cpp')

    def test_secretary(self):
        self.build_and_run('test/secretary_core_test.cpp', 'src/agent/SecretaryCore.cpp')

    def test_glue(self):
        json = arduino_json()
        if json is None:
            self.skipTest('ArduinoJson not installed (.pio/libdeps) and ARDUINOJSON_SRC not set')
        # Memory.h (makeUniqueNoThrow) needs C++20, as the firmware build uses.
        self.build_and_run('test/agent_glue/agent_glue_test.cpp', 'src/agent/AgentContext.cpp',
                           'src/agent/Secretary.cpp', 'src/agent/SecretaryCore.cpp',
                           'lib/bobo-hal/host/bobo_hal_host.cpp', std='-std=c++20',
                           includes=('-Itest/agent_glue/stubs', '-Ilib/Memory', f'-I{json}',
                                     '-Ilib/bobo-hal/include', '-Ilib/bobo-hal/host', '-pthread'))


if __name__ == '__main__':
    unittest.main()
