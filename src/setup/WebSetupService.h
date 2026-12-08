#pragma once
#include <cstddef>
class GfxRenderer;
class MappedInputManager;
class Print;
namespace WebSetupService {
void handle(const char* json, Print& output, GfxRenderer& renderer, MappedInputManager& input);
void loop();
bool busy();
void cancel();
bool copyQr(char* output, size_t size);
bool verifying();
}  // namespace WebSetupService
