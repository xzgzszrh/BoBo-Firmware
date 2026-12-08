#pragma once

#include <bobo/storage.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <Arduino.h>
namespace WeReadXhtmlCodec {

bool writeLiteral(Print& output, const char* text);
bool writeXmlText(Print& output, const char* text);

bool nativeToVisibleOffset(const std::string& path, uint32_t nativeOffset, uint32_t& visibleOffset);

}  // namespace WeReadXhtmlCodec
