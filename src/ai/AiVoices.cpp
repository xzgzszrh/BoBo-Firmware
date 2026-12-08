#include "AiVoices.h"

#include "AiProviderSettings.h"
#include "CrossPointSettings.h"

namespace voice {
const char* selectedService() { return settings::serviceSlug(SETTINGS.aiService); }
bool selectedServiceHas(const uint8_t cap) { return (SETTINGS.aiServiceCaps & cap) != 0; }
}  // namespace voice
