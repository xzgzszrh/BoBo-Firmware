#pragma once

#include <string>

// Firmware adapters for the on-card lifecycle. None fetches anything from the network.
namespace weread::data {
bool packageValid(const std::string& dir);
bool signedIn();
bool downloaded(const std::string& path, const char* privateId);
bool quiesce();
bool visitReferences(bool (*visit)(const std::string&));
bool forgetBook(const std::string& path);
bool clearAccount();
}  // namespace weread::data
