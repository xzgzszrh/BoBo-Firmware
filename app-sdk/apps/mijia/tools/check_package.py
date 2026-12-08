"""Check both built packages against the API-2 symbol and manifest contracts."""
import importlib.util
import json
import re
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True

APP = Path(__file__).resolve().parents[1]
SDK = APP.parents[1]
LIBC = set('malloc calloc realloc free memcpy memmove memset memcmp strlen strcmp strncmp strchr strrchr strstr strcpy strncpy strcat snprintf vsnprintf atoi strtol strtoul strtod abs qsort'.split())


def render(value, args):
    if isinstance(value, str):
        match = re.fullmatch(r'\{\{args\.([a-z_]+)\}\}', value)
        return args[match[1]] if match else value
    if isinstance(value, dict):
        return {k: render(v, args) for k, v in value.items()}
    if isinstance(value, list):
        return [render(v, args) for v in value]
    return value


def main():
    manifest = json.loads((APP / 'app.json').read_text(encoding='utf-8'))
    assert manifest['id'] == 'mijia' and manifest['api'] == 2
    assert manifest['version'] == '0.2.0'
    # The old build number is not evidence of new host abilities. API 2 is the loader gate.
    assert manifest['elf'] == 'app.elf' and manifest['mcp'] == 'mcp.json'
    mcp = json.loads((APP / 'mcp.json').read_text(encoding='utf-8'))
    assert mcp['prefix'] == 'mijia' and mcp['requires'] == ['access_token', 'sync_ready']
    assert {t['name'] for t in mcp['tools']} == {'get_props', 'set_props', 'action'}
    for tool in mcp['tools']:
        request = tool['request']
        assert request['method'] == 'POST' and request['url'].startswith('https://')
        assert request['headers']['Authorization'] == 'Bearer{{state.access_token}}'
        assert request['headers']['X-Client-BizId'] == 'haapi'
        assert request['headers']['X-Client-AppId'] == '2882303761520251711'
        assert not any(k.lower() == 'host' for k in request['headers'])
        assert tool['response']['select'] == ['code', 'result']
        assert '{{state.devices}}' in tool['description']
        assert len(tool['description'].encode('utf-8')) <= 600
        assert len(json.dumps(tool['parameters'], ensure_ascii=False).encode('utf-8')) <= 3000
        values = {'did': 'fixture-device', 'siid': 2, 'piid': 1, 'aiid': 3, 'value': False, 'in': [1, True]}
        body = render(request['body'], values)
        encoded = json.dumps(body)
        assert '{{args.' not in encoded
        if tool['name'] == 'set_props':
            prop = body['params'][0]
            assert prop['value'] is False and prop['siid'] == 2 and prop['piid'] == 1
            assert prop['did'] == 'fixture-device'
            for value in (True, 42, 0.5, 'fixture'):
                values['value'] = value
                assert render(request['body'], values)['params'][0]['value'] == value
        elif tool['name'] == 'action':
            # Non-empty values probe interpolation only; the published schema is zero-input.
            assert body['params']['in'] == [1, True]
            assert tool['parameters']['properties']['in']['maxItems'] == 0
            values['in'] = []
            assert render(request['body'], values)['params']['in'] == []
    header = (SDK / 'include' / 'bobo_app.h').read_text(encoding='utf-8')
    allowed = LIBC | set(re.findall(r'\b(bobo_\w+)\s*\(', header))
    spec = importlib.util.spec_from_file_location('sdk_build', SDK / 'build.py')
    build = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(build)
    for target in ('s3', 's31'):
        package = APP / 'dist' / target / 'mijia'
        elf = package / 'app.elf'
        size = elf.stat().st_size
        assert 0 < size <= 512 * 1024, (target, size)
        text = subprocess.check_output([build.tool(target, 'readelf'), '-Ws', str(elf)], text=True)
        imports = set()
        for line in text.splitlines():
            fields = line.split()
            if len(fields) >= 8 and fields[6] == 'UND':
                imports.add(fields[7])
        assert {'bobo_capabilities', 'bobo_random_bytes', 'bobo_auth_inbox_open',
                'bobo_auth_inbox_poll', 'bobo_auth_inbox_close'} <= imports, (target, 'missing API2 imports')
        unknown = imports - allowed
        assert not unknown, (target, 'unknown host symbols', sorted(unknown))
        header_bytes = elf.read_bytes()[:52]
        assert header_bytes[:6] == b'\x7fELF\x01\x01', (target, 'expected ELF32 little-endian')
        assert int.from_bytes(header_bytes[18:20], 'little') == {'s3': 94, 's31': 243}[target]
        icon = (package / 'icon.bin').read_bytes()
        icon_size = build.TARGETS[target]['icon']
        assert icon[:8] == b'BOBOICN1'
        assert int.from_bytes(icon[8:10], 'little') == icon_size
        assert int.from_bytes(icon[10:12], 'little') == icon_size
        assert len(icon) == 12 + ((icon_size + 7) // 8) * icon_size
        assert {f.name for f in package.iterdir()} == {'app.elf', 'app.json', 'mcp.json', 'icon.bin'}
        assert json.loads((package / 'app.json').read_text(encoding='utf-8')) == manifest
        assert json.loads((package / 'mcp.json').read_text(encoding='utf-8')) == mcp
        print(f'{target}: {size} bytes, {len(imports)} allowed imports, manifest/icon OK')
    print('MCP typed JSON templates and API-2 package contracts: PASS')


if __name__ == '__main__':
    main()
