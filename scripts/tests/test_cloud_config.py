import os
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPT = Path(__file__).resolve().parents[1] / 'gen_cloud_config.py'
API = runpy.run_path(str(SCRIPT))


class CloudConfigTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.input = self.root / 'synthetic.env'
        self.header = self.root / 'out/BoboCloudConfig.h'

    def cli(self, *args):
        return subprocess.run([sys.executable, str(SCRIPT), *args, '--output', str(self.header)], capture_output=True)

    def test_blank_or_absent_disables(self):
        self.assertEqual(self.cli().returncode, 0)
        offline = self.header.read_bytes()
        self.assertIn(b'#define BOBO_CLOUD_URL ""', offline)
        for data in (b'', b'\xef\xbb\xbf# ignored\r\nBOBO_CLOUD_URL=\r\n'):
            self.input.write_bytes(data)
            self.assertEqual(self.cli('--env-file', str(self.input)).returncode, 0)
            self.assertEqual(self.header.read_bytes(), offline)

    def test_invalid_fails_closed_and_does_not_echo(self):
        self.assertNotEqual(self.cli('--env-file', str(self.input)).returncode, 0)
        for data in ('SESSION_SECRET=never-echo-this', 'BOBO_CLOUD_URL=x\nBOBO_CLOUD_URL=x',
                     'BOBO_CLOUD_URL=https://owner:never-echo-this@reader.invalid', 'BOBO_CLOUD_URL=http://reader.invalid',
                     'BOBO_CLOUD_URL=https://reader.invalid?never-echo-this', 'BOBO_CLOUD_URL=https://reader.invalid:65536',
                     'BOBO_CLOUD_URL=https://reader.invalid:0', 'BOBO_CLOUD_URL=https://reader.invalid/x',
                     'BOBO_CLOUD_URL=https://reader.invalid/#never-echo-this'):
            self.input.write_text(data, encoding='utf-8')
            result = self.cli('--env-file', str(self.input))
            self.assertNotEqual(result.returncode, 0)
            self.assertNotIn(b'never-echo-this', result.stdout + result.stderr)
            self.assertFalse(self.header.exists())

    def test_scopes_and_canonicalization(self):
        render = API['render']
        default = render('https://reader.example.invalid')
        self.assertEqual(default, render('https://READER.example.invalid:443/'))
        other = render('https://reader.example.invalid:8443')
        self.assertIn(b'BOBO_CLOUD_PORT 8443', other)
        namespace = lambda data: next(row for row in data.splitlines() if b'KV_NAMESPACE' in row)
        self.assertNotEqual(namespace(default), namespace(other))
        self.assertRegex(namespace(other), rb'"c[0-9a-f]{14}"$')
        self.assertIn(b'BOBO_CLOUD_MEDIA_RESOLVE 0', other)

    def test_pio_hook_reads_only_selected_file_and_refreshes(self):
        class SConsEnv(dict):
            def subst(self, key): return self[key]
            def Prepend(self, **kwargs): self.update(kwargs)
            def Append(self, **kwargs): self.update(kwargs)
        env = SConsEnv({'$PROJECT_DIR': str(self.root), '$BUILD_DIR': str(self.root / 'build')})
        def hook(): runpy.run_path(str(SCRIPT), init_globals={'env': env, 'Import': lambda _: None})
        with patch.dict(os.environ, {'BOBO_CLOUD_URL': 'https://ambient.invalid'}, clear=True):
            hook()
            h = Path(env['CPPPATH'][0]) / 'BoboCloudConfig.h'
            self.assertIn('BOBO_REQUIRE_CLOUD_CONFIG', env['CPPDEFINES'])
            self.assertIn(b'BOBO_CLOUD_URL ""', h.read_bytes())
            (self.root / '.env').write_text('BOBO_CLOUD_URL=https://local.invalid')
            hook()
            self.assertIn(b'https://local.invalid', h.read_bytes())
            with patch.dict(os.environ, {'BOBO_DEVICE_ENV_FILE': self.input.name}):
                with self.assertRaises(ValueError): hook()
                self.input.write_text('BOBO_CLOUD_URL="https://ci.invalid:8443/"')
                hook()
                self.assertIn(b'https://ci.invalid:8443"', h.read_bytes())
                stamp = h.stat().st_mtime_ns
                hook()
                self.assertEqual(stamp, h.stat().st_mtime_ns)
            (self.root / '.env').unlink()
            hook()
            self.assertIn(b'BOBO_CLOUD_URL ""', h.read_bytes())


if __name__ == '__main__':
    unittest.main()
