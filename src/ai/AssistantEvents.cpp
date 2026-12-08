#include "AssistantEvents.h"

namespace voice::events {
namespace {
constexpr const char* kNames[]{"neutral", "happy", "laughing", "funny", "sad", "angry", "crying", "loving",
                               "embarrassed", "surprised", "shocked", "thinking", "winking", "cool", "relaxed",
                               "delicious", "kissy", "confident", "sleepy", "silly", "confused"};
static_assert(sizeof(kNames) / sizeof(kNames[0]) == static_cast<unsigned>(Emotion::None));
struct Hint { const char* prefix; Emotion emotion; };
// Parsing tokens matched against the assistant's reply, never drawn on screen.
// They are spelled as UTF-8 byte escapes on purpose: scripts/embed_base_font.py
// checks every non-ASCII string literal in src/ against the embedded base font
// (UI text), and these words must not force glyphs into it. The plain text is in
// the trailing comments; test/assistant_events_test.cpp feeds the real words.
constexpr Hint kHints[]{
    {"\xe6\x81\xad\xe5\x96\x9c", Emotion::Happy},                             // 恭喜
    {"\xe5\xa4\xaa\xe5\xa5\xbd\xe4\xba\x86", Emotion::Happy},                 // 太好了
    {"\xe5\x93\x88\xe5\x93\x88", Emotion::Laughing},                          // 哈哈
    {"\xe5\xa5\xbd\xe8\x80\xb6", Emotion::Happy},                             // 好耶
    {"\xe8\xae\xa9\xe6\x88\x91\xe6\x83\xb3\xe6\x83\xb3", Emotion::Thinking},  // 让我想想
    {"\xe8\xae\x93\xe6\x88\x91\xe6\x83\xb3\xe6\x83\xb3", Emotion::Thinking},  // 讓我想想
    {"\xe6\x8a\xb1\xe6\xad\x89", Emotion::Sad},                               // 抱歉
    {"\xe6\x99\x9a\xe5\xae\x89", Emotion::Sleepy},                            // 晚安
    {"congratulations", Emotion::Happy}, {"i'm sorry", Emotion::Sad}, {"let me think", Emotion::Thinking},
    {"good night", Emotion::Sleepy},
    {"\xf0\x9f\x98\x80", Emotion::Happy},     // U+1F600 grinning face
    {"\xf0\x9f\x98\x82", Emotion::Laughing},  // U+1F602 face with tears of joy
    {"\xf0\x9f\xa4\x94", Emotion::Thinking},  // U+1F914 thinking face
};
bool opensWith(std::string_view text, std::string_view prefix) {
  if (text.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    auto c = text[i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    if (c != prefix[i]) return false;
  }
  if (prefix.front() >= 'a' && prefix.front() <= 'z' && text.size() > prefix.size()) {
    const char next = text[prefix.size()];
    if ((next >= 'a' && next <= 'z') || (next >= 'A' && next <= 'Z')) return false;
  }
  return true;
}
}  // namespace

const char* token(Emotion emotion) {
  const unsigned i = static_cast<unsigned>(emotion);
  return i < static_cast<unsigned>(Emotion::None) ? kNames[i] : "neutral";
}
bool ReplyFence::open(std::string_view id) {
  if (!id.empty() && id == id_) return false;
  current_ = !id.empty() && id.size() < sizeof(id_) && id.find('\0') == std::string_view::npos;
  if (current_) id.copy(id_, id.size());
  id_[current_ ? id.size() : 0] = '\0';
  return true;
}

Emotion fromToken(std::string_view value) {
  if (value.empty() || value.size() > 16) return Emotion::Neutral;
  for (unsigned i = 0; i < static_cast<unsigned>(Emotion::None); ++i) {
    if (value == kNames[i]) return static_cast<Emotion>(i);
  }
  return Emotion::Neutral;
}
Emotion replyHint(std::string_view text) {
  text = text.substr(0, 64);
  const auto start = text.find_first_not_of(" \t\r\n");
  if (start == std::string_view::npos) return Emotion::None;
  text.remove_prefix(start);
  for (const auto& hint : kHints) if (opensWith(text, hint.prefix)) return hint.emotion;
  return Emotion::None;
}
}  // namespace voice::events
