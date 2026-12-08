#include "WeReadBookPath.h"

#include <bobo/storage.h>

#include "WeReadLegacyExport.h"

namespace reading {
bool ownedLegacyWeReadBook(std::string_view path) {
  constexpr std::string_view root = "/WeRead/";
  if (path.size() <= root.size() + 6 || !pathEqualsFold(path.substr(0, root.size()), root)) return false;
  const auto leaf = path.substr(root.size());
  if (leaf.size() > 80 + 1 + 40 + 5 || leaf.find_first_of("/\\:*?\"<>|") != leaf.npos ||
      leaf.find('-') == leaf.npos || !pathEqualsFold(leaf.substr(leaf.size() - 5), ".epub")) return false;

  const std::string file(path);
  std::string id;
  // A personal EPUB may replace an export at exactly the same path. Never hide or
  // delete that file on the strength of stale metadata. The header probe is bounded.
  if (bobo::storage::exists(file.c_str()))
    return wereadExport::generatedLegacyId(file, id) && wereadExport::legacyPath(file, id);

  // A missing file has no header; the exact path record can still identify a stale recent.
  const auto hash = std::hash<std::string>{}(file);
  const auto map = std::string(BOBO_SD_WEREAD_DIR "/paths/") + std::to_string(hash) + ".map";
  std::string bytes;
  if (!bobo::storage::readFileToString("WRPATH", map, 768, bytes)) return false;
  const std::string_view record(bytes);
  const size_t split = record.find('\n');
  return split < 64 && record.substr(split + 1) == path && wereadExport::legacyPath(file, bytes.substr(0, split));
}
}  // namespace reading
