#pragma once

#include "PodcastLibrary.h"

namespace media::podcast {
// Worker-only. Empty scope has no private storage; names and raw account IDs are never paths.
std::string currentScope();
ArduinoJson::Allocator* externalJson();
class CardSlots final : public Slots {
 public:
  explicit CardSlots(const std::string& scope);
  Read read(unsigned slot, JsonDocument& doc) override;
  bool replace(unsigned slot, const JsonDocument& doc) override;

 private:
  std::string base_;
};
}  // namespace media::podcast
