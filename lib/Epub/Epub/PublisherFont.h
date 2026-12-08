#pragma once

// 使用出版方字体 (the reader's "use the publisher's fonts", like Apple Books): which embedded font the book's
// body text is set in, and its TrueType files taken out of the archive (de-obfuscated) into the book cache,
// where SdCardFontSystem streams them as the reader face. Epub::publisherFont() drives it; the pieces here are
// plain functions and streaming scanners so the host tests can drive them directly.
//
//  - CSS: @font-face rules (family, url, weight, style) and the rules that set font-family on simple selectors
//    (tag, .class, tag.class - the same ones CssParser keeps), streamed; @media blocks are skipped as CssParser
//    skips them.
//  - The body family: the family most paragraphs of a sample chapter get through the cascade (p.class / .class
//    > p > body / html), taking the first embedded family of each font-family list (names the book does not
//    embed are fonts this device does not have; a generic family ends the list).
//  - OCF font obfuscation (META-INF/encryption.xml): IDPF (http://www.idpf.org/2008/embedding: the first 1040
//    bytes XORed with the SHA-1 of the package's unique identifier, whitespace removed) and Adobe
//    (http://ns.adobe.com/pdf/enc#RC: the first 1024 bytes XORed with the 16 bytes of the book's UUID). Any
//    other algorithm is real encryption: those fonts are not used.
//  - Only TrueType (glyf) fonts load: the firmware's FreeType has no CFF driver ('OTTO'), and collections
//    ('ttcf') and WOFF are not opened either. A book whose body font is one of those reports Unsupported.

#include <bobo/text.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pubfont {

// --- OCF font obfuscation -------------------------------------------------------------------------------------
enum class Obfuscation : uint8_t { None = 0, Idpf = 1, Adobe = 2, Other = 3 };
constexpr size_t kIdpfHeadBytes = 1040;
constexpr size_t kAdobeHeadBytes = 1024;

struct ObfuscationKey {
  Obfuscation method = Obfuscation::None;
  uint8_t bytes[20] = {};
  uint8_t length = 0;  // 20 (IDPF) or 16 (Adobe); 0 = no key
};

// SHA-1 (FIPS 180-4). Only for the IDPF key, which the spec defines with it.
void sha1(const uint8_t* data, size_t length, uint8_t out[20]);
// IDPF: SHA-1 of the unique identifier with U+0020, U+0009, U+000D and U+000A removed.
ObfuscationKey idpfKey(std::string_view uniqueIdentifier);
// Adobe: the 16 bytes of the UUID in `identifier` ("urn:uuid:..." or bare, dashes optional); no key without one.
ObfuscationKey adobeKey(std::string_view identifier);
// Undo (or apply: XOR is its own inverse) the obfuscation of `length` bytes found at file offset `offset`.
void deobfuscate(const ObfuscationKey& key, uint8_t* data, size_t length, size_t offset);
size_t obfuscatedBytes(Obfuscation method);

// META-INF/encryption.xml: every EncryptedData's algorithm and CipherReference (an archive path, decoded).
struct EncryptedItem {
  std::string path;
  Obfuscation method = Obfuscation::Other;
};
std::vector<EncryptedItem> parseEncryption(std::string_view xml);

// The head of the OPF: the text of the identifier the package's unique-identifier names, and the first
// identifier holding a UUID (the unique one when it does). False when the package names none.
bool parseIdentifiers(std::string_view opf, std::string& uniqueId, std::string& uuidId);

// --- font files -----------------------------------------------------------------------------------------------
enum class Kind : uint8_t { Unknown = 0, TrueType = 1, Cff = 2, Collection = 3, Woff = 4 };
Kind sniff(const uint8_t* head, size_t length);
const char* kindName(Kind kind);

// --- CSS ------------------------------------------------------------------------------------------------------
struct Face {
  std::string family;  // as written (quotes removed)
  std::string path;    // archive path of the first usable url(), "" when the rule has none (local() only, data:)
  uint16_t weight = 400;
  bool italic = false;
};
struct FamilyRule {
  std::string selector;               // one simple selector, lower case: "p", ".zw", "p.zw"
  std::vector<std::string> families;  // the font-family list, in order, quotes removed
};

// Streamed stylesheets -> faces + font-family rules. Several sheets accumulate; each url() resolves against the
// sheet it is in. Bounded: kMaxFaces / kMaxRules, and declarations longer than a few KB (inlined data: fonts)
// are dropped.
class CssFonts final : public Print {
 public:
  static constexpr size_t kMaxFaces = 96;
  static constexpr size_t kMaxRules = 512;

  void beginSheet(std::string_view sheetPath);
  void endSheet();
  size_t write(uint8_t c) override;
  size_t write(const uint8_t* data, size_t size) override;
  // The whole sheet at once (tests, inline <style>).
  void addSheet(std::string_view sheetPath, std::string_view css);

  std::vector<Face> faces;
  std::vector<FamilyRule> rules;

  // The faces of `family` (case-insensitive) with a file, by style role: 0 regular, 1 bold, 2 italic,
  // 3 bold-italic; -1 = none. A family with no upright normal face takes its nearest face as regular.
  std::array<int, 4> pickFaces(std::string_view family) const;
  bool embeds(std::string_view family) const;

 private:
  void put(char c);
  void finishBlock();
  void parseFace(std::string_view declarations);
  void parseRule(std::string_view selectors, std::string_view declarations);

  std::string sheetDir_;
  std::string prelude_;  // selector or at-rule text before '{'
  std::string block_;    // declarations of the current block
  int depth_ = 0;        // brace depth
  bool skipping_ = false;   // inside an @media/@supports/... block or an over-long one
  bool comment_ = false;
  bool slash_ = false;
  bool star_ = false;
  char quote_ = 0;
  bool overflow_ = false;
};

// One chapter's markup -> how many paragraphs carry each class list (the <body>'s classes kept apart). <div>s are
// counted too and used when a chapter has no <p>. An inline <style> goes to `css` when given.
class ParagraphSampler final : public Print {
 public:
  static constexpr size_t kMaxKeys = 64;
  static constexpr uint32_t kMaxParagraphs = 4000;

  explicit ParagraphSampler(CssFonts* css = nullptr, std::string chapterPath = {})
      : css_(css), chapterPath_(std::move(chapterPath)) {}
  size_t write(uint8_t c) override;
  size_t write(const uint8_t* data, size_t size) override;

  struct Count {
    std::string classes;  // lower case, single spaces
    uint32_t count = 0;
  };
  std::vector<Count> paragraphs;
  std::vector<Count> divs;
  std::string bodyClasses;
  uint32_t paragraphTotal = 0;

 private:
  void tag(std::string_view text);
  void note(std::vector<Count>& list, std::string_view classes);

  CssFonts* css_;
  std::string chapterPath_;
  std::string tag_;
  std::string styleText_;
  bool inTag_ = false;
  bool inComment_ = false;
  bool inStyle_ = false;
  bool overflow_ = false;
  char quote_ = 0;
};

// The family the sample's paragraphs mostly get (see the top of this file); "" when they mostly get none the book
// embeds (the device's own font). No sample: a plain <p>.
std::string bodyFamily(const CssFonts& css, const ParagraphSampler* sample);

// --- the result kept in the book cache (<cache>/pubfont/fonts.txt) ---------------------------------------------
enum class Status : uint8_t {
  Unknown = 0,         // not looked at yet (or not allowed to do the work)
  Ready = 1,           // files[0] (and maybe 1..3) hold the body font
  NoEmbeddedFont = 2,  // the body text is not set in a font the book embeds
  Unsupported = 3,     // it is, but as CFF / collection / WOFF / encrypted: `kind` says which
  Failed = 4,          // reading the archive or writing the card failed (not cached: retried next open)
};
struct Result {
  Status status = Status::Unknown;
  Kind kind = Kind::Unknown;
  std::string family;
  std::array<std::string, 4> files;  // card paths by style role, "" = none
};
constexpr uint8_t kManifestVersion = 1;
bool readManifest(const std::string& path, uint64_t bookSize, Result& out);
bool writeManifest(const std::string& path, uint64_t bookSize, const Result& result);

}  // namespace pubfont
