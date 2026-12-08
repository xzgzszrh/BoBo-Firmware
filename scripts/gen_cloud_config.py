"""Generate a device-only C header; never source a dotenv file as shell code."""
import argparse
import hashlib
import re
from pathlib import Path
from tempfile import NamedTemporaryFile

# Compatibility fingerprint, NOT a default address or a secret. Only the b215 origin
# may reuse its unscoped NVS token or the pre-existing media resolver trust policy.
B215_ORIGIN_SHA256 = 'ce843aaf57eb245438bc2b60346d271eee58fba832d9130c8a6d1d1adf6e7a45'
LABEL = r'[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?'
ORIGIN = re.compile(rf'https://({LABEL}(?:\.{LABEL})*)(?::([0-9]{{1,5}}))?/?', re.ASCII)


def read_origin(path):
    if path is None:
        return ''
    if not path.is_file():
        raise ValueError('specified device env file does not exist or is not a regular file')
    with path.open('rb') as stream:
        data = stream.read(16385)
    if len(data) > 16384:
        raise ValueError('device env file is too large')
    origin = None
    for index, raw in enumerate(data.decode('utf-8-sig').splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith('#'):
            continue
        key, sep, value = line.partition('=')
        if not sep or key.strip() != 'BOBO_CLOUD_URL' or origin is not None:
            raise ValueError(f'line {index}: expected only one BOBO_CLOUD_URL setting in the device env file')
        origin = value.strip()
        if len(origin) >= 2 and origin[0] in ('"', "'") and origin[-1] == origin[0]:
            origin = origin[1:-1]
    return origin or ''


def render(value):
    origin, host, port, namespace, legacy = '', '', 443, 'bobo-off', False
    if value:
        match = ORIGIN.fullmatch(value)
        if not match or len(match[1]) > 253:
            raise ValueError('expected a bare HTTPS origin, without credentials, path, query or fragment')
        host = match[1].lower()
        port = int(match[2] or '443')
        if not 1 <= port <= 65535:
            raise ValueError('port must be between 1 and 65535')
        origin = 'https://' + host + (f':{port}' if port != 443 else '')
        digest = hashlib.sha256(origin.encode('ascii')).hexdigest()
        legacy = digest == B215_ORIGIN_SHA256
        namespace = 'bobo' if legacy else 'c' + digest[:14]  # NVS namespace: at most 15 bytes.
    return (f'// Generated; contains only public device configuration. Do not commit.\n#pragma once\n'
            f'#define BOBO_CLOUD_URL "{origin}"\n#define BOBO_CLOUD_HOST "{host}"\n'
            f'#define BOBO_CLOUD_PORT {port}\n#define BOBO_CLOUD_KV_NAMESPACE "{namespace}"\n'
            f'#define BOBO_CLOUD_MEDIA_RESOLVE {int(legacy)}\n').encode('ascii')


def generate(env_file, output):
    body = render(read_origin(env_file))
    if output.is_file() and output.read_bytes() == body:
        return
    output.parent.mkdir(parents=True, exist_ok=True)
    with NamedTemporaryFile(dir=output.parent, delete=False) as stream:
        temp = Path(stream.name)
        try:
            stream.write(body)
            stream.close()
            temp.replace(output)
        finally:
            temp.unlink(missing_ok=True)


if 'Import' in globals():
    import os
    Import('env')  # provided by PlatformIO
    root = Path(env.subst('$PROJECT_DIR'))
    override = os.environ.get('BOBO_DEVICE_ENV_FILE')
    local = root / '.env'
    if override is not None and not override.strip():
        raise ValueError('BOBO_DEVICE_ENV_FILE was specified but is empty')
    source = root / override if override is not None else (local if local.exists() else None)
    folder = Path(env.subst('$BUILD_DIR')) / 'bobo-cloud-config'
    generate(source, folder / 'BoboCloudConfig.h')
    env.Prepend(CPPPATH=[str(folder)])
    env.Append(CPPDEFINES=['BOBO_REQUIRE_CLOUD_CONFIG'])
elif __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--env-file', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    try:
        generate(args.env_file, args.output)
    except (ValueError, OSError) as exc:
        parser.exit(2, f'device cloud configuration: {exc}\n')
