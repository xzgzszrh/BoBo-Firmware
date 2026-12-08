#pragma once

#include "RadioStream.h"

namespace media::radio::detail {
using View = std::string_view;
Result endpoint(const PlaybackMedia& grant, View& host, View& path);
// CRLF-terminated HTTP header block including final empty line. Unknown length = UINT64_MAX.
Result response(View headers, Codec expected, uint64_t& remaining);
// Seven bytes of lookahead. Zero = not a supported frame header. No allocation based on wire sizes.
size_t frameLength(Codec codec, const uint8_t* h);
}  // namespace media::radio::detail
