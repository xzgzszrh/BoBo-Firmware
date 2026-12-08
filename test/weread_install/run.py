"""Offline Linux/WSL host tests. ARDUINOJSON_SRC=/path/to/installed/ArduinoJson/src python3 test/weread_install/run.py"""
import re
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

here = Path(__file__).resolve().parent
root = here.parents[1]
json_inc = Path(os.getenv('ARDUINOJSON_SRC') or next(iter(root.glob('.pio/libdeps/*/ArduinoJson/src')), '.'))
lite_only = sys.argv[1:] == ['--lite-only']
if not lite_only and not (json_inc / 'ArduinoJson.h').is_file():
    sys.exit('Set ARDUINOJSON_SRC to an existing ArduinoJson 7 src directory. Nothing was downloaded.')

with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    env = dict(os.environ, TMPDIR=tmp)
    def run(*cmd):
        subprocess.run(cmd, cwd=work, check=True, env=env)
    def header(name, text):
        out = work / name
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text('#pragma once\n' + text + '\n')
    cmd = [os.getenv('CXX', 'g++'), '-std=gnu++2a', '-O1', '-g0', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections']
    # No SD, dependencies, package or service implementations may be needed by Lite.
    run(*cmd, '-I', root/'src', '-DBOBO_LITE=1', here/'lite.cpp', root/'src/apps/WeReadInstall.cpp',
        root/'src/apps/WeReadInstallData.cpp', '-o', work/'lite')
    run(work/'lite')
    print('WeRead Lite: PASS', flush=True)
    if lite_only:
        sys.exit(0)
    header('Arduino.h', '''#include <string>
#include <cstring>
#include <cstdlib>
class String : public std::string {
 public:
  using std::string::string;
  using std::string::append;
  String(std::string s) : std::string(std::move(s)) {}
  String& append(const char* s) { std::string::append(s); return *this; }
  bool isEmpty() const { return empty(); }
  int indexOf(const char* p) const { return int(find(p)); }
  int indexOf(char c, size_t start=0) const { return int(find(c,start)); }
  String substring(size_t b, size_t e) const { return substr(b,e-b); }
};''')
    header('bobo/storage.h', '#include <Card.h>')
    header('bobo/time.h', 'namespace bobo::time { inline void delay(int) {} }')
    header('bobo/log.h', '#include <Logging.h>')
    header('util/PsramJson.h', '#include <ArduinoJson.h>\ninline ArduinoJson::Allocator* psramJson() { return ArduinoJson::detail::DefaultAllocator::instance(); }')
    header('StreamingJsonParser.h', 'struct JsonCallbacks; struct StreamingJsonParser { bool hasError() const { return false; } };')
    for name in ['CrossPointSettings', 'activities/reader/WeReadStreamer', 'activities/weread/WeReadBackground',
                 'activities/weread/WeReadDownloads', 'activities/weread/WeReadJobRunner', 'activities/weread/WeReadReadingSync']:
        header(name + '.h', '#include <Services.h>')
    run(sys.executable, root/'scripts/embed_weread_package.py', work)
    with zipfile.ZipFile(work/'book.epub', 'w') as z:
        z.writestr('mimetype', 'application/epub+zip')
        z.writestr('META-INF/container.xml', '<container/>')
        z.writestr('OEBPS/content.opf', '<package/>')
    # The old writer streamed its OPF (ZIP bit 3 + data descriptor); zipfile normally
    # seeks back to fill in the size, so explicitly exercise the streaming variant too.
    for bookid in ('wr9', 'other'):
        with zipfile.ZipFile(work/(bookid + '.epub'), 'w') as z:
            z.writestr('mimetype', 'application/epub+zip')
            z.writestr('META-INF/container.xml', '<container/>')
            z._seekable = False
            z.writestr('OEBPS/content.opf', '<?xml version="1.0" encoding="UTF-8"?>'
                       '<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="book-id">'
                       '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="book-id">'
                       + bookid + '</dc:identifier><dc:title>Example</dc:title></metadata></package>')
    header('camera/Camera.h', 'namespace camera { inline bool present() { return true; } }')
    header('mcp/McpService.h', 'namespace mcp { inline void invalidateCatalog() {} }')
    strings = sorted(set(re.findall(r'StrId::(STR_\w+)', (root/'src/apps/AppRegistry.cpp').read_text())))
    header('I18n.h', 'enum class StrId {' + ','.join(strings) + '};' + '''
enum class Language { ZH_TW }; struct Locale { bool isChinese() const {return false;}
Language getLanguage() const {return Language::ZH_TW;} const char* get(StrId) const {return "";} }; inline Locale I18N;
#define tr(name) #name
''')
    base = cmd[:]

    for inc in [work, here, here.parent/'weread_private/stubs', json_inc, root/'src', root/'lib/hal', root/'lib/Serialization',
                root/'lib/SupportDiagnostics', root/'lib/Utf8', root/'lib/WeReadWebApi/src']:
        cmd += ['-I', str(inc)]
    # Also compile the lifecycle against the real production bobo::storage wrappers and
    # real move-only HalFile declarations, not the permissive filesystem double.
    header('signature/bobo/os.h', 'namespace bobo::os { using RecursiveMutexHandle = void*; }')
    header('signature/common/FsApiConstants.h', '#include <fcntl.h>\nusing oflag_t = int;')
    hal = root/'lib/bobo-hal'
    prod = [root/'src/apps/WeReadInstall.cpp', root/'src/apps/WeReadInstallData.cpp', root/'lib/Serialization/PersistableStore.cpp',
            root/'src/reading/WeReadLegacyExport.cpp']
    run(*base, '-I', work/'signature', '-I', hal/'include', '-I', hal/'esp32', '-I', root/'lib/hal',
        '-include', work/'Arduino.h', *cmd[len(base):], '-fsyntax-only', *prod)
    print('Firmware storage signatures: PASS', flush=True)
    wr = root/'lib/WeReadWebApi/src'
    run(*cmd, here/'test.cpp', root/'src/apps/WeReadInstall.cpp', root/'src/apps/WeReadInstallData.cpp',
        root/'src/RecentBooksStore.cpp', root/'src/RecentBooksCore.cpp', root/'src/apps/AppPermissions.cpp',
        root/'src/apps/ReaderEngines.cpp', root/'src/apps/AppEngines.cpp', root/'src/CrossPointState.cpp', root/'lib/Serialization/PersistableStore.cpp',
        root/'src/util/StringUtils.cpp', root/'lib/Utf8/Utf8.cpp', wr/'WeReadStore.cpp', wr/'WeReadStoreSession.cpp',
        wr/'WeReadStoreZip.cpp', root/'src/apps/AppRegistry.cpp', root/'src/reading/WeReadLegacyExport.cpp', '-o', work/'tests')
    run(work/'tests', root/'app-sdk/apps/weread-skill')
    print('WeRead install: full + Lite host tests passed')
