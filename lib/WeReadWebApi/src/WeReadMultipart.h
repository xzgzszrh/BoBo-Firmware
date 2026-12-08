#pragma once
#include <bobo/storage.h>
#include <bobo/text.h>

#include <cstdint>
#include <string>
namespace WeReadMultipart {
bool normalizeText(const std::string& path);
bool writePlainChapter(bobo::storage::File& source, uint32_t offset, uint32_t bytes, const std::string& destination);
std::string partPath(const std::string& chapterPath, unsigned part);
// Parts remain encrypted throughout. The raw concatenation preserves native offsets;
// the render copy contains one XML root with the ordered contents of every body.
bool assemble(const std::string& chapterPath, unsigned parts);
}  // namespace WeReadMultipart
