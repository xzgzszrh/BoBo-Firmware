"""Run actual BoBoCloud identity, scheduler and poster methods with in-memory doubles and fixture headers only."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = (ROOT / 'src/network/BoBoCloud.cpp').read_text(encoding='utf-8')


def method(name):
    signature = re.search(r'^\w+(?:::\w+)? ' + name + r'\([^;{}]*?\) \{', SOURCE, re.M)
    line_end = SOURCE.index('\n', signature.end())
    end = line_end if SOURCE[line_end - 1] == '}' else SOURCE.index('\n}', line_end) + 2
    return SOURCE[signature.start():end]


def main():
    names = ('loadToken saveToken saveAccount refreshAvatar url accountUrl status accountKey authorization aiGateway '
             'setXiaozhiActivation tick checkin posterDownload').split()
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / 'ArduinoJson.h').write_text('class JsonDocument;\n')
        (tmp / 'WString.h').write_text('class String;\n')
        keys = re.findall(r'^constexpr const char\* NVS_.*?;', SOURCE, re.M)
        (tmp / 'cloud.inc').write_text('\n'.join(keys + [method(n) for n in names]), encoding='utf-8')
        for role, host, url, port, ns, media in (
            ('off', '', '', 443, 'bobo-off', 0),
            ('original', 'original.example.test', 'https://original.example.test', 443, 'bobo', 1),
            ('selfhost', 'other.example.test', 'https://other.example.test:8443', 8443, 'testtenant', 0),
        ):
            (tmp / 'BoboCloudConfig.h').write_text(f'''#pragma once
#define BOBO_CLOUD_URL "{url}"
#define BOBO_CLOUD_HOST "{host}"
#define BOBO_CLOUD_PORT {port}
#define BOBO_CLOUD_KV_NAMESPACE "{ns}"
#define BOBO_CLOUD_MEDIA_RESOLVE {media}
''')
            exe = tmp / 'check'
            subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-Wall', '-Wextra', '-Werror',
                            '-I' + str(tmp), '-Isrc', '-Ilib/hal', '-Ilib/bobo-hal/include', '-Ilib/bobo-hal/host',
                            'test/cloud_origin/host.cpp', '-o', exe], cwd=ROOT, check=True)
            subprocess.run([exe, role], check=True)
            print('cloud_origin:', role, 'passed', flush=True)


if __name__ == '__main__':
    main()
