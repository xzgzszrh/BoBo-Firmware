#pragma once
#include <cstdint>
#include <string>
namespace bobocloud {
struct Status {
  bool registered = false, bound = false;
  std::string ownerId, ownerName, ownerUsername, ownerAvatarUrl;
};
Status status();
uint32_t ownerEpoch();
const char* hardwareId();
}  // namespace bobocloud
