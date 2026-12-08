#pragma once

#include <atomic>
#include <string>

#include "services/ServiceTypes.h"

namespace media::radio {
// Firmware-only. Explicit click on a presented radio row, from the podcast SD worker (not render).
// Ok means actual system-route delivery. cancelled is borrowed only until this call returns.
bobo::svc::Result playStation(const std::string& id, uint32_t generation, const std::atomic<bool>& cancelled);
}  // namespace media::radio
