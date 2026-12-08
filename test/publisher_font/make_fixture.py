"""Writes test/publisher_font/fixtures/: PubSans.ttf, a TrueType subset of DejaVu Sans (printable ASCII, no hinting;
license: freeink-sdk/libs/book/FreeInkBook/test/fixtures/fonts/DEJAVU-LICENSE), and obfuscated.epub, a small EPUB 3
that embeds it the way InDesign / Sigil books do: the regular face IDPF-obfuscated, a bold copy Adobe-obfuscated, a
CFF ('OTTO') heading face, META-INF/encryption.xml naming all three. The obfuscation here is independent of the
firmware's (hashlib's SHA-1), so the host test checks the firmware's de-obfuscation against it.

    python -I test/publisher_font/make_fixture.py        (needs fontTools)
"""
import hashlib
import io
import zipfile
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SOURCE = ROOT / 'freeink-sdk/libs/book/FreeInkBook/test/fixtures/fonts/DejaVuSans.ttf'
OUT = HERE / 'fixtures'
UID = 'urn:uuid:0e6a3d3a-1a3b-4b4c-8d5e-6f7a8b9c0d1e'


def subset_font():
    font = TTFont(str(SOURCE))
    options = subset.Options()
    options.hinting = False
    options.layout_features = []
    options.notdef_outline = True
    subsetter = subset.Subsetter(options)
    subsetter.populate(unicodes=range(0x20, 0x7F))
    subsetter.subset(font)
    out = io.BytesIO()
    font.save(out)
    return out.getvalue()


def obfuscate(data, key, count):
    return bytes(b ^ key[i % len(key)] for i, b in enumerate(data[:count])) + data[count:]


def main():
    font = subset_font()
    assert font[:4] == b'\x00\x01\x00\x00'
    idpf = hashlib.sha1(UID.encode()).digest()
    adobe = bytes.fromhex(UID[len('urn:uuid:'):].replace('-', ''))
    cff = b'OTTO' + bytes(range(256)) * 8  # a CFF-flavoured head: never loaded, only sniffed

    container = '''<?xml version="1.0"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
<rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles>
</container>'''
    encryption = '''<?xml version="1.0" encoding="UTF-8"?>
<encryption xmlns="urn:oasis:names:tc:opendocument:xmlns:container" xmlns:enc="http://www.w3.org/2001/04/xmlenc#">
  <!-- <enc:EncryptionMethod Algorithm="http://www.w3.org/2001/04/xmlenc#aes128-cbc"/> -->
  <enc:EncryptedData>
    <enc:EncryptionMethod Algorithm="http://www.idpf.org/2008/embedding"/>
    <enc:CipherData><enc:CipherReference URI="OEBPS/Fonts/PubSans.ttf"/></enc:CipherData>
  </enc:EncryptedData>
  <enc:EncryptedData>
    <enc:EncryptionMethod Algorithm="http://ns.adobe.com/pdf/enc#RC"/>
    <enc:CipherData><enc:CipherReference URI="OEBPS/Fonts/PubSans%20Bold.ttf"/></enc:CipherData>
  </enc:EncryptedData>
  <enc:EncryptedData>
    <enc:EncryptionMethod Algorithm="http://www.idpf.org/2008/embedding"/>
    <enc:CipherData><enc:CipherReference URI="OEBPS/Fonts/Title.otf"/></enc:CipherData>
  </enc:EncryptedData>
</encryption>'''
    opf = f'''<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="pub-id">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
<dc:title>Publisher Font</dc:title><dc:language>en</dc:language>
<dc:identifier id="isbn">9780000000000</dc:identifier>
<dc:identifier id="pub-id">
   {UID}
</dc:identifier>
</metadata>
<manifest>
<item id="cover" href="Text/cover.xhtml" media-type="application/xhtml+xml"/>
<item id="ch1" href="Text/ch1.xhtml" media-type="application/xhtml+xml"/>
<item id="css" href="Styles/book.css" media-type="text/css"/>
<item id="f1" href="Fonts/PubSans.ttf" media-type="font/ttf"/>
<item id="f2" href="Fonts/PubSans%20Bold.ttf" media-type="font/ttf"/>
<item id="f3" href="Fonts/Title.otf" media-type="font/otf"/>
</manifest>
<spine><itemref idref="cover"/><itemref idref="ch1"/></spine>
</package>'''
    css = '''@charset "utf-8";
/* the publisher's faces; a ";" or "}" inside a comment or a string must not end anything */
@font-face { font-family: "Pub Sans"; src: local("Pub Sans; Regular"), url(../Fonts/PubSans.woff2) format("woff2"),
  url(../Fonts/PubSans.ttf) format("truetype"); }
@font-face { font-family: 'Pub Sans'; font-weight: bold; src: url("../Fonts/PubSans%20Bold.ttf"); }
@font-face { font-family: "Title Face"; src: url(../Fonts/Title.otf) format("opentype"); }
@media amzn-kf8 { body { font-family: "Title Face" } }
body { font-family: "DK-SONGTI", "Pub Sans", serif; margin: 0 }
h1 { font-family: "Title Face" }
p.note { font-family: serif }
'''
    head = '<?xml version="1.0" encoding="utf-8"?><html xmlns="http://www.w3.org/1999/xhtml"><head><title>t</title>' \
           '<link rel="stylesheet" href="../Styles/book.css"/></head>'
    cover = head + '<body><div class="cover"><p>Cover</p></div></body></html>'
    paragraphs = ''.join(f'<p>Paragraph {i} of the body text, set in Pub Sans.</p>\n' for i in range(12))
    chapter = (head + '<body class="main"><h1>Chapter One</h1>\n' + paragraphs +
               '<p class="note">A note in the device serif.</p></body></html>')

    OUT.mkdir(exist_ok=True)
    (OUT / 'PubSans.ttf').write_bytes(font)
    with zipfile.ZipFile(OUT / 'obfuscated.epub', 'w') as z:
        def put(name, data, method=zipfile.ZIP_DEFLATED):
            info = zipfile.ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0))  # same bytes on every run
            info.compress_type = method
            z.writestr(info, data)
        put('mimetype', 'application/epub+zip', zipfile.ZIP_STORED)
        put('META-INF/container.xml', container)
        put('META-INF/encryption.xml', encryption)
        put('OEBPS/content.opf', opf)
        put('OEBPS/Styles/book.css', css)
        put('OEBPS/Text/cover.xhtml', cover)
        put('OEBPS/Text/ch1.xhtml', chapter)
        # Obfuscated before compression, as OCF requires.
        put('OEBPS/Fonts/PubSans.ttf', obfuscate(font, idpf, 1040))
        put('OEBPS/Fonts/PubSans Bold.ttf', obfuscate(font, adobe, 1024))
        put('OEBPS/Fonts/Title.otf', obfuscate(cff, idpf, 1040))
    print('PubSans.ttf %d bytes, obfuscated.epub %d bytes' % (len(font), (OUT / 'obfuscated.epub').stat().st_size))


main()
