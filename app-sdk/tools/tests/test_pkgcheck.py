"""pkgcheck.py reaches the same verdicts as the store's upload check for API 8 manifests and Lua keys.

Usage: python app-sdk/tools/tests/test_pkgcheck.py
The cases are ported from bobo-cloud test/app-check-api8.test.ts (manifest.ts classifyPermissions,
lua.ts lua_claim_key / lua_bind_key / lua_api): keep both in step when either changes.
"""
import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import pkgcheck  # noqa: E402

MAIN = 'return {start=function() end}'
HOST = pkgcheck.elfcheck.load_host_symbols()


def inspect(manifest, source=MAIN):
    m = {'id': 'test-reader', 'name': '读书', 'version': '1.0.0', 'api': 8, **manifest}
    files = {'app.json': json.dumps(m, ensure_ascii=False).encode('utf-8')}
    if m.get('runtime') == 'lua':
        files['main.lua'] = source.encode('utf-8')
    return pkgcheck.inspect(files, 1000, HOST)


def errors(report):
    return [i['code'] for i in report['issues'] if i['level'] == 'error']


def warnings(report, code):
    return [i for i in report['issues'] if i['code'] == code]


class Api8Permissions(unittest.TestCase):
    def test_exact_names_grant_and_disclosure_text_does_not(self):
        text = ['网络：本机', ' reader.engine ', 'reader.engine\n', 'a' * 33, 'A', '𠀀' * 80]
        for runtime in ('ui', 'lua'):
            manifest = {'runtime': runtime, 'api': 8, 'permissions': ['reader', *text, {'name': 'reading.stats'}]}
            parsed = pkgcheck.classify_permissions(manifest['permissions'], 8, runtime == 'lua')
            self.assertEqual(parsed['permissions'], ['reader.open', 'reading.stats'])
            self.assertEqual(parsed['text'], text)
            self.assertEqual(pkgcheck.api8_manifest_issues(manifest, 8), [])
            report = inspect(manifest)
            self.assertTrue(report['ok'], report['issues'])
            if runtime == 'lua':
                self.assertEqual(report['lua']['permissions'], ['reader.open', 'reading.stats'])
            for unknown in ('gps', 'constructor', 'a' * 32, 'x2.-_'):
                bad = inspect({'runtime': runtime, 'permissions': [{'name': unknown}]})
                self.assertEqual(errors(bad), ['permission_unknown'], unknown)
                self.assertEqual(bad['issues'][0]['file'], 'app.json')
            aliases = pkgcheck.classify_permissions(['reader', {'name': 'reader.open'}], 8, runtime == 'lua')
            self.assertEqual(aliases['permissions'], ['reader.open'])
            for permissions in (None, 'buttons', [None], [{}], [{'name': 2}], ['buttons'] * 9, ['𠀀' * 81],
                                ['buttons\0：说明']):
                self.assertEqual(errors(inspect({'runtime': runtime, 'permissions': permissions})), ['permission_unknown'],
                                 repr(permissions))

    def test_sdk_sample_shape(self):
        # API8.md: a reading app lists names and a disclosure line. The old names-only check rejected the line.
        report = inspect({'runtime': 'lua', 'permissions': ['reading.stats', 'home.books',
                                                            '网络：连接 api.example.com 下载书架与章节']})
        self.assertEqual(errors(report), [])
        self.assertEqual(report['lua']['permissions'], ['reading.stats', 'home.books'])

    def test_legacy_native_text_and_api7_lua_contract(self):
        for api in (1, 6, 7):
            old = inspect({'api': api, 'permissions': ['network', 'buttons', '存储：只读']})
            self.assertTrue(old['ok'], old['issues'])
            self.assertEqual(pkgcheck.classify_permissions(['network', 'buttons', '存储：只读'], api, False)['text'],
                             ['network', 'buttons', '存储：只读'])
        light = {'runtime': 'lua', 'api': 7}
        ok = inspect({**light, 'permissions': [{'name': 'reader'}, 'buttons']})
        self.assertEqual(errors(ok), [])
        self.assertEqual(ok['lua']['permissions'], ['reader.open', 'buttons'])
        for p in ('network', 'home.books', '存储：只读'):
            self.assertEqual(errors(inspect({**light, 'permissions': [p]})), ['lua_permission_unknown'], p)
        # The kept legacy helper agrees.
        self.assertEqual(pkgcheck.lua_permissions(['reader', ' buttons ']), (['reader.open', 'buttons'], [], False, []))
        self.assertEqual(pkgcheck.lua_permissions(['网络：x'], 8), ([], [], False, []))


class Api8LuaSource(unittest.TestCase):
    def test_service_use_against_declarations_and_level(self):
        body = ('return {start=function() bobo.book.size(); bobo.reading.page(); bobo.home.clear(); '
                'bobo.buttons.claim{} end}')
        ok = inspect({'runtime': 'lua', 'permissions': ['reader.engine', 'reading.stats', 'home.books', 'buttons']}, body)
        self.assertEqual(errors(ok), [])
        self.assertEqual(ok['lua']['uses'], ['book', 'buttons', 'home', 'reading'])
        self.assertEqual(warnings(ok, 'lua_permission_undeclared'), [])
        missing = inspect({'runtime': 'lua', 'permissions': ['buttons']}, body)
        self.assertEqual(errors(missing), [], 'undeclared access is denied at runtime, not a package error')
        self.assertEqual(len(warnings(missing, 'lua_permission_undeclared')), 3)
        for call in ('bobo.book.size()', 'bobo.reading.page()', 'bobo.home.clear()', 'bobo.buttons.claim{}',
                     'bobo.buttons.available()', 'bobo.buttons.release()'):
            self.assertEqual(errors(inspect({'runtime': 'lua', 'api': 7, 'permissions': ['buttons']},
                                            f'return {{start=function() {call} end}}')), ['lua_api'], call)
        self.assertEqual(errors(inspect({'runtime': 'lua', 'api': 7}, 'return {start=function(bobo) bobo.home.clear() end}')), [])
        self.assertEqual(errors(inspect({'runtime': 'lua', 'api': 7},
                                        '-- bobo.buttons.claim{}\nreturn {start=function() print("bobo.book") end}')), [])

    def test_three_logical_keys_only_for_literal_claims(self):
        def check(code):
            return inspect({'runtime': 'lua', 'permissions': ['buttons']}, f'return {{ start = function()\n{code}\nend }}')

        for key in ('page_back', 'page_forward', 'left', 'right', 'home', 'back', 'power', 'ai', 'UP'):
            report = check(f'local result\nresult = bobo.buttons.claim({{gestures = {{"short", "double"}}; '
                           f'["keys"] = {{\'up\'; \'{key}\',}},}})')
            self.assertEqual(errors(report), ['lua_claim_key'], key)
            self.assertFalse(report['ok'])
            self.assertEqual(report['issues'][0]['file'], 'main.lua')
            self.assertRegex(report['issues'][0]['message'], f'第 3 行.*"{key}"')
        for call in (
            'bobo.buttons.claim{keys={"up", "down", "confirm"}, gestures={"short", "long", "double"}, back_edge="narrow"}',
            'bobo.buttons.claim({keys = {"up"}})',  # a subset is fine; the device decides what is available
            'bobo.buttons.claim{keys={[[\nup]], "\\x75p"}}',
            'bobo.buttons.claim{keys = wanted()}', 'bobo.buttons.claim(opts)', 'bobo.buttons.claim{keys={"left" .. suffix}}',
            'bobo.buttons.claim({keys={"left"}} and opts)', 'bobo.buttons.claim{keys={"left"}, [keyField]=other}',
            'bobo.buttons.claim{keys={"left"}, keys={"up"}}',
            'bobo.buttons.claim{other={"left"}, keys={"up"}}', 'other.bobo.buttons.claim{keys={"left"}}',
            'local bobo = other; bobo.buttons.claim{keys={"left"}}',
            '-- bobo.buttons.claim{keys={"home"}}\nprint([[bobo.buttons.claim{keys={"home"}}]])',
            'bobo.buttons.bind("up", "long", "confirm")', 'bobo.buttons.bind("down", "short", "none")',
            'bobo.buttons.bind("up", gesture, nil)', 'bobo.buttons.unbind("down", "long")',
        ):
            self.assertEqual(errors(check(call)), [], call)
        self.assertEqual(errors(check('local status\nbobo.buttons.claim{keys={"left"}}')), ['lua_claim_key'])
        self.assertEqual(errors(check('bobo.buttons.claim{keys={1, true}}')), ['lua_claim_key'])
        for call in ('bind("confirm", "long", "up")', 'bind("up", "long", "left")', 'unbind("page_back", "short")'):
            self.assertEqual(errors(check(f'bobo.buttons.{call}')), ['lua_bind_key'], call)
        self.assertEqual(errors(inspect({'runtime': 'lua', 'api': 7, 'permissions': ['buttons']},
                                        'return {start=function() bobo.buttons.bind("up", "long", "left") end}')), [],
                         'do not change API 7 binding targets')
        # No manifest key list exists: unknown app.json extensions neither reject nor grant.
        ext = inspect({'runtime': 'lua', 'keys': ['home'], 'buttons': {'keys': ['up']}},
                      'return {start=function() bobo.buttons.claim{keys={"up"}} end}')
        self.assertEqual(errors(ext), [])
        self.assertEqual(ext['lua']['permissions'], [])
        self.assertTrue(warnings(ext, 'lua_permission_undeclared'))

    def test_available_and_release_need_no_grant(self):
        def lint(calls):
            return inspect({'runtime': 'lua'}, f'return {{start=function() {calls} end}}')

        query = 'bobo.buttons.available(); bobo.buttons.release()'
        result = lint(query)
        self.assertEqual(result['lua']['uses'], ['buttons'])
        self.assertEqual(warnings(result, 'lua_permission_undeclared'), [])
        self.assertEqual(len(warnings(lint(f'{query}; bobo.buttons.claim{{keys={{"down"}}}}'), 'lua_permission_undeclared')), 1)


if __name__ == '__main__':
    unittest.main(verbosity=1)
