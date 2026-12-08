#include "fixture.h"
#include "media/CatalogCard.h"

#include <iostream>

using namespace media::catalog;
namespace {
int from = 0, to = 1;
std::string cursor(int n) { return std::string(32, 'a') + ':' + std::to_string(n); }
int fetch(std::string_view since, JsonDocument& reply) {
  assert(from ? since == cursor(from) : since.empty());
  reply["next"] = cursor(to);
  reply["more"] = false;
  auto change = reply["changes"].to<JsonArray>().add<JsonObject>();
  change["op"] = "put";
  change["id"] = "show.test";
  change["value"]["kind"] = "show";
  change["value"]["title"] = std::to_string(to);
  return 200;
}
}
int main() {
  inWorker = true;
  JsonDocument out;
  assert(!loadLocal(out));
  refreshInWindow(fetch);
  from = 1; to = 2;
  refreshInWindow(fetch);
  assert(loadLocal(out) && out["cursor"] == cursor(2));
  const auto stable = files;
  // Corrupt raw production-format headers and payload independently. Everything else, including
  // Card::inspect/load/write and the rename/read-back, is production code over an in-memory HAL.
  for (int fault = 0; fault < 4; ++fault) {
    files = stable;
    auto& raw = files.at(sdpaths::kPublicMediaSlots[1]);
    if (fault == 0) raw.resize(7);
    if (fault == 1) raw[8] ^= 1;
    if (fault == 2) raw.back() ^= 1;
    if (fault == 3) raw.pop_back();
    assert(loadLocal(out) && out["cursor"] == cursor(1));
    from = 1; to = 3;
    failRename = true;
    refreshInWindow(fetch);
    assert(loadLocal(out) && out["cursor"] == cursor(1));
    failRename = false;
    refreshInWindow(fetch);
    assert(loadLocal(out) && out["cursor"] == cursor(3));
  }
  stopCardUse();
  assert(!loadLocal(out));
  std::cout << "catalog card: truncated header, invalid header, payload corruption, failed repair and retry passed\n";
}
