#!/usr/bin/env python3
"""bobo-hal network codemod: move BoBo's own firmware pages and services (src/) from the ESP32 network APIs onto
bobo-hal (<bobo/net.h>, <bobo/net_wifi.h>, <bobo/net_http.h>, <bobo/net_download.h>, <bobo/net_https.h>,
<bobo/net_ws.h>).

The mechanical part of the migration is this script, not hand edits, so it can
be re-run after other branches merge (drop the output commit, merge, run again). Companion of
scripts/bobo_hal_codemod.py and scripts/bobo_storage_codemod.py; the three touch different identifiers.

  python -I scripts/bobo_net_codemod.py <checkout> [--dry-run] [--report FILE]

Properties (as bobo_storage_codemod.py)
- Only the patterns below are rewritten; comments, string/char literals and #include targets are never touched
  (matching runs on a same-length masked copy). Line endings and the number of lines of every file are preserved
  (an include line is replaced by one include line), so __LINE__ in asserts and logs does not move.
- Idempotent: a second run over its own output changes nothing.
- Every replacement names the same function / type / value through bobo-hal: on ESP32 each bobo::net name is an
  always-inline forwarder to (or an alias of) the call it replaces - NetworkStartup, Arduino's WiFi object,
  freeink-sdk SecureNet, HttpDownloader, mcp::http*, voice::WsClient - so the generated code is the same
  (tools/symdiff.py on the whole ELF).
- Arduino String / IPAddress stay at the call sites; library internals under lib/ are not touched.

What is rewritten (src/ only)
  service  NetworkStartup::WifiLease -> bobo::net::Lease, NetworkStartup::initWifi -> bobo::net::request, the
           picker's NetworkStartup::{beginSelection,endSelection,disconnectStation,connect,setMode} ->
           bobo::net::wifi::..., every other NetworkStartup name in SERVICE -> bobo::net::<same name>;
           #include "NetworkStartup.h" -> <bobo/net.h> (<bobo/net_wifi.h> when the file uses bobo::net::wifi).
  Wi-Fi    WiFi.status() == / != WL_CONNECTED -> (!)bobo::net::wifi::connected(); WiFi.<member>( ->
           bobo::net::wifi::<name>( (WIFI_MEMBERS); the WL_* / WIFI_MODE_* / WIFI_AUTH_OPEN / WIFI_SCAN_* /
           ARDUINO_EVENT_WIFI_STA_* constants and wifi_mode_t / wl_status_t / arduino_event_* types they use ->
           bobo::net::wifi::k* / Mode / Status / Event / EventInfo; esp_wifi_scan_stop() -> scanStop();
           #include <WiFi.h> -> <bobo/net_wifi.h> once no native Wi-Fi name is left. Files that also drive the
           ESP-IDF Wi-Fi / netif / event APIs directly (esp_wifi_*, esp_netif_*, WIFI_EVENT) keep the Arduino calls
           too: they are ESP32 modules as a whole (report), only their NetworkStartup names move.
  HTTP     freeink::SecureHttpClient / SecureClient / fetchResumable / fetchOrigin / Fetch{Options,Sink,Result}
           -> bobo::net::HttpClient / TlsClient / fetch / fetchOrigin / ...; HttpDownloader -> bobo::net::Downloader;
           mcp::httpStream / httpStreamBody / httpRequest / HttpHeader / HttpResponse / DataFn / HeaderFn / BodyFn /
           closeIdle / trimIdle -> bobo::net::https::stream / streamBody / request / Header / Response / ...;
           #include <SecureHttpClient.h> / <ResumableFetch.h> / <SecureClient.h> -> <bobo/net_http.h>,
           "network/HttpDownloader.h" -> <bobo/net_download.h>, "mcp/McpHttp.h" -> <bobo/net_https.h> (one bobo-hal
           header per original header, so a converted file sees the declarations it saw before), once their names
           are gone.
  WS       voice::WsClient (and WsClient in files that include "WsClient.h") -> bobo::net::WsClient;
           #include "WsClient.h" -> <bobo/net_ws.h>.
  servers  not in this step: the LAN-transfer sources keep <WebServer.h> / <WebSocketsServer.h> / <DNSServer.h>
           and the ESP32 class names. PlatformIO's library finder (chain mode) links a library where the first
           header including it is built; an include moved behind bobo-hal makes WebServer / DNSServer
           dependencies of bobo-hal and moves their code in the 4.7" link (PlatformIO's library
           finder). <bobo/net_server.h> gives the names for the SiFli port.
Not rewritten (listed in the report): the implementations behind the bobo::net names (EXCLUDE_FILES), esp_ota_*
(bobo::ota adoption changes behaviour), lib/ (library internals), every other
ESP-IDF network call.
"""
import argparse
import os
import re

# ----------------------------------------------------------------------------------------------- scope
EXTS = ('.cpp', '.h', '.hpp')
TOP = ('src',)
EXCLUDE_DIRS = {
    'src/camera': 'deferred: UVC camera / USB host',
}
EXCLUDE_FILES = {
    'src/NetworkStartup.h': 'the ESP32 implementation behind bobo::net (leases, linger, retries, the radio task)',
    'src/NetworkStartup.cpp': 'the ESP32 implementation behind bobo::net (leases, linger, retries, the radio task)',
    'src/network/WifiDiag.h': 'ESP32 Wi-Fi driver tuning used by NetworkStartup (esp_wifi_*)',
    'src/network/WifiDiag.cpp': 'ESP32 Wi-Fi driver tuning used by NetworkStartup (esp_wifi_*)',
    'src/network/Cellular.h': 'deferred: 4G module (part of the ESP32 network service)',
    'src/network/Cellular.cpp': 'deferred: 4G module (part of the ESP32 network service)',
    'src/mcp/McpHttp.h': 'the ESP32 implementation behind bobo::net::https (esp_http_client)',
    'src/mcp/McpHttp.cpp': 'the ESP32 implementation behind bobo::net::https (esp_http_client)',
    'src/network/HttpDownloader.h': 'the implementation behind bobo::net::Downloader',
    'src/network/HttpDownloader.cpp': 'the implementation behind bobo::net::Downloader',
    'src/ai/WsClient.h': 'the ESP32 implementation behind bobo::net::WsClient (esp_transport_ssl)',
    'src/ai/WsClient.cpp': 'the ESP32 implementation behind bobo::net::WsClient (esp_transport_ssl)',
    'src/network/TlsMemory.h': 'ESP32 TLS allocation policy (mbedTLS / wolfSSL hooks)',
    'src/network/TlsMemory.cpp': 'ESP32 TLS allocation policy (mbedTLS / wolfSSL hooks)',
    'src/media/RadioWire.h': 'the pinned media wire (esp-tls + mbedTLS, address pinning): reimplemented per chip',
    'src/media/RadioWire.cpp': 'the pinned media wire (esp-tls + mbedTLS, address pinning): reimplemented per chip',
}

NB = r'(?<![\w.>:])'  # not part of a longer name or a member / qualified access

SERVICE = ('ConnectResult', 'Transfer', 'JobSlot', 'Exclusive', 'online', 'radioOn', 'busy', 'radioGeneration',
           'userConnecting', 'autoReconnectPaused', 'backgroundAllowed', 'keepJoinedWanted', 'noteUserRequest', 'due',
           'backgroundHeapOk', 'tryJob', 'endJob', 'keepWindow', 'exclusive', 'readerBusyFor', 'readerDone',
           'readerBusy', 'tick', 'shutdown', 'halt', 'radioOffNow', 'logStatus', 'prepare')
PICKER = ('beginSelection', 'endSelection', 'disconnectStation', 'connect', 'setMode')
SERVICE_RULES = [
    (re.compile(NB + r'NetworkStartup\s*::\s*WifiLease\b'), 'bobo::net::Lease'),
    (re.compile(NB + r'NetworkStartup\s*::\s*initWifi\b'), 'bobo::net::request'),
    (re.compile(NB + r'NetworkStartup\s*::\s*(' + '|'.join(PICKER) + r')\b'), r'bobo::net::wifi::\1'),
    (re.compile(NB + r'NetworkStartup\s*::\s*(' + '|'.join(SERVICE) + r')\b'), r'bobo::net::\1'),
]

# WiFi.<Arduino member> -> bobo::net::wifi::<name> (lib/bobo-hal/esp32/bobo_backend/net_wifi.h forwards back).
# onEvent goes through the events() object, not a forwarder: the handler's std::function temporary must stay in the
# caller's statement (a forwarder destroys it before the returned id is stored: S3 WifiSelectionActivity::onEnter
# +8 B).
WIFI_MEMBERS = {
    'status': 'status', 'SSID': 'ssid', 'RSSI': 'rssi', 'psk': 'psk', 'BSSID': 'bssid', 'channel': 'channel',
    'localIP': 'localIP', 'gatewayIP': 'gatewayIP', 'macAddress': 'macAddress', 'hostByName': 'hostByName',
    'disconnect': 'disconnect', 'setAutoReconnect': 'setAutoReconnect', 'getAutoReconnect': 'autoReconnect',
    'setSleep': 'setSleep', 'getSleep': 'sleepEnabled', 'begin': 'begin', 'scanNetworks': 'scan',
    'scanComplete': 'scanComplete', 'scanDelete': 'scanDelete', 'encryptionType': 'encryptionType',
    'softAP': 'startAp', 'softAPdisconnect': 'stopAp', 'softAPIP': 'apIP', 'softAPgetStationNum': 'apClients',
    'onEvent': 'events().onEvent', 'removeEvent': 'removeEvent', 'disconnectReasonName': 'disconnectReasonName',
    'getMode': 'mode', 'mode': 'mode',
}
WIFI_NAMES = {
    'WL_IDLE_STATUS': 'kIdle', 'WL_NO_SSID_AVAIL': 'kNoSsid', 'WL_SCAN_COMPLETED': 'kScanCompleted',
    'WL_CONNECTED': 'kConnected', 'WL_CONNECT_FAILED': 'kConnectFailed', 'WL_CONNECTION_LOST': 'kConnectionLost',
    'WL_DISCONNECTED': 'kDisconnected', 'WL_STOPPED': 'kStopped', 'WL_NO_SHIELD': 'kNoShield',
    'WIFI_MODE_NULL': 'kOff', 'WIFI_OFF': 'kOff', 'WIFI_MODE_STA': 'kSta', 'WIFI_STA': 'kSta', 'WIFI_MODE_AP': 'kAp',
    'WIFI_AP': 'kAp', 'WIFI_MODE_APSTA': 'kApSta', 'WIFI_AP_STA': 'kApSta', 'WIFI_AUTH_OPEN': 'kAuthOpen',
    'WIFI_SCAN_RUNNING': 'kScanRunning', 'WIFI_SCAN_FAILED': 'kScanFailed',
    'ARDUINO_EVENT_WIFI_STA_START': 'kEventStaStart', 'ARDUINO_EVENT_WIFI_STA_CONNECTED': 'kEventStaConnected',
    'ARDUINO_EVENT_WIFI_STA_DISCONNECTED': 'kEventStaDisconnected', 'ARDUINO_EVENT_WIFI_STA_GOT_IP': 'kEventStaGotIp',
    'wifi_mode_t': 'Mode', 'wl_status_t': 'Status', 'wifi_auth_mode_t': 'Auth', 'arduino_event_id_t': 'Event',
    'arduino_event_info_t': 'EventInfo',
}
WIFI_RULES = [
    (re.compile(NB + r'WiFi\s*\.\s*status\s*\(\s*\)\s*==\s*WL_CONNECTED\b'), 'bobo::net::wifi::connected()'),
    (re.compile(NB + r'WiFi\s*\.\s*status\s*\(\s*\)\s*!=\s*WL_CONNECTED\b'), '!bobo::net::wifi::connected()'),
    (re.compile(NB + r'WiFi\s*\.\s*(' + '|'.join(WIFI_MEMBERS) + r')\b(?=\s*\()'),
     lambda m: 'bobo::net::wifi::' + WIFI_MEMBERS[m.group(1)]),
    (re.compile(NB + r'(' + '|'.join(WIFI_NAMES) + r')\b'), lambda m: 'bobo::net::wifi::' + WIFI_NAMES[m.group(1)]),
    (re.compile(NB + r'esp_wifi_scan_stop\b(?=\s*\()'), 'bobo::net::wifi::scanStop'),
]
# A file that drives ESP-IDF Wi-Fi / netif / events itself is an ESP32 module as a whole: its Arduino Wi-Fi calls
# stay (only its NetworkStartup names move).
ESP_WIFI_NATIVE = re.compile(NB + r'(?:esp_wifi_(?!scan_stop\b)\w+|esp_netif_\w+|WIFI_EVENT\w*|IP_EVENT\w*|'
                             r'esp_event_\w+|wifi_ap_record_t|wifi_config_t)\b')

HTTP_RULES = [
    (re.compile(NB + r'freeink\s*::\s*SecureHttpClient\b'), 'bobo::net::HttpClient'),
    (re.compile(NB + r'freeink\s*::\s*SecureClient\b'), 'bobo::net::TlsClient'),
    (re.compile(NB + r'freeink\s*::\s*fetchResumable\b'), 'bobo::net::fetch'),
    (re.compile(NB + r'freeink\s*::\s*(fetchOrigin|FetchOptions|FetchSink|FetchResult)\b'), r'bobo::net::\1'),
    (re.compile(NB + r'HttpDownloader\b'), 'bobo::net::Downloader'),
    (re.compile(NB + r'mcp\s*::\s*httpStreamBody\b'), 'bobo::net::https::streamBody'),
    (re.compile(NB + r'mcp\s*::\s*httpStream\b'), 'bobo::net::https::stream'),
    (re.compile(NB + r'mcp\s*::\s*httpRequest\b'), 'bobo::net::https::request'),
    (re.compile(NB + r'mcp\s*::\s*HttpHeader\b'), 'bobo::net::https::Header'),
    (re.compile(NB + r'mcp\s*::\s*HttpResponse\b'), 'bobo::net::https::Response'),
    (re.compile(NB + r'mcp\s*::\s*(DataFn|HeaderFn|BodyFn|closeIdle|trimIdle)\b'), r'bobo::net::https::\1'),
]
WS_RULES = [(re.compile(NB + r'(?:voice\s*::\s*)?WsClient\b'), 'bobo::net::WsClient')]

INCLUDE_ANY = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^>"]+)[>"]', re.M)


def inc_re(names):
    return re.compile(r'^([ \t]*#[ \t]*include[ \t]*)[<"](?:' + '|'.join(names) + r')[>"]', re.M)


# key: (include pattern, target header, still-native pattern that keeps the native include)
INCLUDES = [
    ('wifi', inc_re([r'WiFi\.h']), 'bobo/net_wifi.h',
     re.compile(NB + r'(?:WiFi\b|WL_\w+|WIFI_(?:MODE_\w+|OFF|STA|AP|AP_STA|AUTH_\w+|SCAN_\w+|PS_\w+|IF_\w+|PROTOCOL_\w+)'
                r'\b|ARDUINO_EVENT_\w+|wifi_\w+_t|wl_status_t|arduino_event_\w+)')),
    ('http', inc_re([r'SecureHttpClient\.h', r'ResumableFetch\.h', r'SecureClient\.h']), 'bobo/net_http.h',
     re.compile(NB + r'freeink\s*::\s*(?:SecureHttpClient|SecureClient|fetchResumable|fetchOrigin|Fetch\w+)\b')),
    ('downloader', inc_re([r'(?:network/)?HttpDownloader\.h']), 'bobo/net_download.h',
     re.compile(NB + r'HttpDownloader\b')),
    ('https', inc_re([r'mcp/McpHttp\.h']), 'bobo/net_https.h',
     re.compile(NB + r'mcp\s*::\s*(?:http\w+|Http\w+|DataFn|HeaderFn|BodyFn|closeIdle|trimIdle)\b')),
    ('ws', inc_re([r'(?:ai/)?WsClient\.h']), 'bobo/net_ws.h', re.compile(NB + r'(?:voice\s*::\s*)?WsClient\b')),
    ('service', inc_re([r'(?:\.\./)*NetworkStartup\.h']), 'bobo/net.h', re.compile(NB + r'NetworkStartup\b')),
]
REMAIN = re.compile(NB + r'(?:NetworkStartup\b|WiFi\.\w+|WL_\w+|WIFI_(?:MODE_\w+|OFF|STA|AP|AP_STA|AUTH_\w+|SCAN_\w+|'
                    r'PS_\w+|IF_\w+|PROTOCOL_\w+|EVENT\w*)\b|ARDUINO_EVENT_\w+|esp_wifi_\w+|esp_netif_\w+|esp_sntp_\w+|'
                    r'esp_http_client_\w+|esp_transport_\w+|esp_tls_\w+|mbedtls_\w+|wolfSSL_\w+|esp_ota_\w+|'
                    r'esp_partition_\w+|freeink\s*::\s*Secure\w+|HTTPClient\b|WiFiClient(?:Secure)?\b|'
                    r'WebSocketsClient\b|HTTPUpload\b|HTTPMethod\b|HTTP_(?:GET|POST|PUT|DELETE|OPTIONS|ANY)\b|'
                    r'WStype_\w+|DNSReplyCode\b|IPAddress\b)')


# ------------------------------------------------------------------------------------------- lexing
def mask(text):
    """Same-length copy of `text` with comments and the contents of string/char literals blanked
    (scripts/bobo_hal_codemod.py mask(), unchanged)."""
    out = list(text)
    n = len(text)

    def blank(a, b):
        for k in range(a, b):
            if out[k] != '\n':
                out[k] = ' '

    i = 0
    while i < n:
        c = text[i]
        if c == '/' and text.startswith('//', i):
            j = text.find('\n', i)
            j = n if j < 0 else j
            blank(i, j)
            i = j
        elif c == '/' and text.startswith('/*', i):
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            blank(i, j)
            i = j
        elif c == '"':
            if i > 0 and text[i - 1] == 'R':
                m = re.match(r'"([^()\\\s]{0,16})\(', text[i:])
                if m:
                    end = text.find(')' + m.group(1) + '"', i + m.end())
                    end = n if end < 0 else end + len(m.group(1)) + 2
                    blank(i + 1, end - 1)
                    i = end
                    continue
            j = i + 1
            while j < n and text[j] != '"' and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            blank(i + 1, min(j, n))
            i = min(j + 1, n)
        elif c == "'":
            if i > 0 and text[i - 1].isalnum() and i + 1 < n and text[i + 1].isalnum():
                s = i - 1
                while s >= 0 and (text[s].isalnum() or text[s] in "_'."):
                    s -= 1
                if text[s + 1].isdigit():  # digit separator: 12'288
                    i += 1
                    continue
            j = i + 1
            while j < n and text[j] != "'" and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            blank(i + 1, min(j, n))
            i = min(j + 1, n)
        else:
            i += 1
    return ''.join(out)


def code_of(text):
    """mask() plus the targets of #include lines (so <WiFi.h> is not an identifier)."""
    code = list(mask(text))
    for m in INCLUDE_ANY.finditer(text):
        for k in range(m.start(1), m.end(1)):
            code[k] = ' '
    return ''.join(code)


def splice(text, edits):
    out, pos = [], 0
    for a, b, r in sorted(edits):
        out.append(text[pos:a])
        out.append(r)
        pos = b
    out.append(text[pos:])
    return ''.join(out)


def apply_rules(text, rules, counter):
    code = code_of(text)
    edits = []
    for pat, rep in rules:
        for m in pat.finditer(code):
            if any(a < m.end() and m.start() < b for a, b, _ in edits):
                continue
            edits.append((m.start(), m.end(), rep(m) if callable(rep) else m.expand(rep)))
    counter[0] += len(edits)
    return splice(text, edits)


def includes_of(text):
    return set(INCLUDE_ANY.findall(text))


# ---------------------------------------------------------------------------------------------- pass
def convert(text, rel, notes):
    n = [0]
    code = code_of(text)
    wifi_native = bool(ESP_WIFI_NATIVE.search(code))
    incs = includes_of(text)
    text = apply_rules(text, SERVICE_RULES, n)
    if wifi_native:
        if re.search(NB + r'WiFi\s*\.', code):
            notes.append('drives ESP-IDF Wi-Fi / netif / events directly: an ESP32 module, its WiFi calls stay')
    else:
        text = apply_rules(text, WIFI_RULES, n)
    text = apply_rules(text, HTTP_RULES, n)
    if any(i.endswith('WsClient.h') for i in incs) or re.search(NB + r'voice\s*::\s*WsClient\b', code):
        text = apply_rules(text, WS_RULES, n)
    # includes: each native header line -> the bobo-hal one, in place, once nothing native is named any more.
    # The service header goes last: it becomes <bobo/net_wifi.h> when the file uses bobo::net::wifi and nothing
    # else brought that header in.
    code = code_of(text)
    for key, inc, target, still in INCLUDES:
        while True:
            m = next((m for m in inc.finditer(text) if code[m.start():m.end(1)] == m.group(1)), None)
            if not m:  # absent, or commented out
                break
            if still.search(code):
                notes.append(f'keeps its {key} include: the file still names the native API')
                break
            if key == 'service' and 'bobo::net::wifi::' in code and 'bobo/net_wifi.h' not in includes_of(text):
                target = 'bobo/net_wifi.h'
            text = text[:m.start()] + m.group(1) + f'<{target}>' + text[m.end():]
            code = code_of(text)
            n[0] += 1
    return text, n[0]


# -------------------------------------------------------------------------------------- driver
def walk(root):
    for top in TOP:
        for dp, dns, fns in os.walk(os.path.join(root, top)):
            rel_dir = os.path.relpath(dp, root).replace('\\', '/')
            if any(rel_dir == d or rel_dir.startswith(d + '/') for d in EXCLUDE_DIRS):
                dns[:] = []
                continue
            dns.sort()
            for fn in sorted(fns):
                if fn.endswith(EXTS):
                    rel = rel_dir + '/' + fn
                    if rel not in EXCLUDE_FILES:
                        yield os.path.join(dp, fn), rel


NET_HEADERS = {'bobo/net.h', 'bobo/net_wifi.h', 'bobo/net_http.h', 'bobo/net_download.h', 'bobo/net_https.h',
               'bobo/net_ws.h'}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('root')
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--report')
    opt = ap.parse_args()
    changed, total, remaining, uses_without_include = [], 0, [], []
    for path, rel in walk(opt.root):
        with open(path, 'rb') as f:
            text = f.read().decode('utf-8')
        eol = '\r\n' if '\r\n' in text else '\n'
        text = text.replace('\r\n', '\n')
        notes = []
        new, n = convert(text, rel, notes)
        assert new.count('\n') == text.count('\n'), f'{rel}: line count changed'
        if new != text:
            total += n
            changed.append(f'{rel}: {n} change(s)')
            if not opt.dry_run:
                with open(path, 'wb') as f:
                    f.write(new.replace('\n', eol).encode('utf-8'))
        code = code_of(new)
        left = sorted({re.sub(r'\s+', '', m.group(0)) for m in REMAIN.finditer(code)})
        if left or notes:
            remaining.append((rel, left, sorted(set(notes))))
        if 'bobo::net::' in code and not includes_of(new) & NET_HEADERS:
            uses_without_include.append(f'  {rel}')
    lines = [f'net_codemod: {len(changed)} file(s) changed, {total} change(s)'
             f'{" (dry run)" if opt.dry_run else ""}', ''] + changed
    lines += ['', 'Remaining native network identifiers / notes per file (left alone on purpose or not recognised):']
    for rel, left, notes in remaining:
        lines.append(f'  {rel}: {" ".join(left)}')
        lines += [f'      - {x}' for x in notes]
    lines += ['', 'Files that use bobo::net through another header (no direct bobo/net*.h include):']
    lines += uses_without_include
    lines += ['', 'Excluded directories:'] + [f'  {d}: {r}' for d, r in sorted(EXCLUDE_DIRS.items())]
    lines += ['Excluded files:'] + [f'  {d}: {r}' for d, r in sorted(EXCLUDE_FILES.items())]
    if opt.report:
        with open(opt.report, 'w', encoding='utf-8', newline='\n') as f:
            f.write('\n'.join(lines) + '\n')
    print('\n'.join(lines[:len(changed) + 2]))


if __name__ == '__main__':
    main()
