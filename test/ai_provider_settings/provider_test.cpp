// Host test of the same local preference operations the settings pages call.
// From the firmware tree: c++ -std=c++17 -Isrc -Ilib/Utf8 test/ai_provider_settings/provider_test.cpp lib/Utf8/Utf8.cpp -o provider_test
#include <cassert>
#include <cstring>
#include <string>

#include "ai/AiProviderSettings.h"

namespace s = voice::settings;
struct Preferences {
  uint8_t aiVoiceRoute = 0, aiServiceCaps = 7, aiBargeIn = 1, aiWebSearch = 0;
  char aiService[24]{}, aiServiceName[32]{}, aiVoice[32]{}, aiVoiceName[32]{};
};
int main() {
  Preferences p;
  for (const char* bad : {"", "3", "-1", "2x", "10", " "}) assert(s::parseProvider(bad) == -1);
  assert(s::parseProvider("0") == 0 && s::parseProvider("1") == 1 && s::parseProvider("2") == 2);
  assert(!s::chooseProvider(p.aiVoiceRoute, 256) && !s::chooseProvider(p.aiVoiceRoute, -1));
  assert(s::validServiceSlug("A09_b-X") && !s::validServiceSlug("") && !s::validServiceSlug("a/b"));
  s::loadServiceSlug(p.aiService, std::string(24, 'a'));
  assert(!s::validServiceSlug(s::serviceSlug(p.aiService)));  // not truncated or defaulted
  s::loadServiceSlug(p.aiService, std::string_view("ok\0bad", 6));
  assert(!s::validServiceSlug(s::serviceSlug(p.aiService)));
  s::loadServiceSlug(p.aiService, std::string(23, 'a'));
  assert(std::strlen(p.aiService) == 23 && s::validServiceSlug(p.aiService));
  s::loadServiceSlug(p.aiService, "");
  assert(std::string(s::serviceSlug(p.aiService)) == "stepfun");  // old service-less JSON
  assert(s::chooseVoice(p, "stepfun", "voice-id", "Voice name"));
  for (uint8_t route : {1, 2, 0, 2, 1}) {
    assert(s::chooseProvider(p.aiVoiceRoute, route));
    assert(p.aiVoiceRoute == route && std::string(p.aiVoice) == "voice-id");
    assert(!p.aiService[0] && p.aiServiceCaps == 7 && !p.aiWebSearch && p.aiBargeIn == 1);
  }
  assert(!s::chooseProvider(p.aiVoiceRoute, 255) && !s::chooseProvider(p.aiVoiceRoute, 1));
  // Edit BoBo while Xiaozhi is enabled. Same canonical service retains voice.
  assert(s::chooseService(p, "stepfun", "Updated name", 3) && p.aiVoiceRoute == 1);
  assert(std::string(p.aiVoiceName) == "Voice name");
  for (const std::string& invalid : {std::string(), std::string("bad?id"), std::string(24, 'x'), std::string("ab\0cd", 5)}) {
    assert(!s::chooseService(p, invalid, "bad", 0));
    assert(std::string(p.aiService) == "stepfun" && std::string(p.aiVoice) == "voice-id" && p.aiServiceCaps == 3);
  }
  assert(s::chooseService(p, "moss-live", "MOSS", 1));
  assert(p.aiVoiceRoute == 1 && !p.aiVoice[0] && !p.aiVoiceName[0] && !p.aiWebSearch);
  assert(!s::chooseVoice(p, "stepfun", "old-catalog", "old"));
  assert(!s::chooseVoice(p, "moss-live", std::string(32, 'v'), "long"));
  assert(s::chooseVoice(p, "moss-live", std::string(31, 'v'), "selected"));
  assert(s::chooseVoice(p, "moss-live", "", "default") && !p.aiVoice[0] && !p.aiVoiceName[0]);
  assert(std::string(s::serviceSlug(p.aiService)) == "moss-live" && p.aiVoiceRoute == 1);
  s::AccountScope ownerA{"ownerA", 7}, guest{"", 7};
  assert(ownerA.accepts(ownerA));
  assert(!ownerA.accepts({"ownerB", 7}) && !ownerA.accepts(guest) && !guest.accepts(guest));
  assert(!ownerA.accepts({"ownerA", 8}));  // A -> B -> A while an earlier query was in flight
}
