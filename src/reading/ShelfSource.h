#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "activities/Activity.h"
#include "components/themes/BaseTheme.h"
#include "util/PsramString.h"

// A reading app is a shelf source plus its own chrome: 微信读书 (WeReadShelfSource)
// and BoBo阅读 (LocalShelfSource) share the cover grid (ShelfGridView) and the
// reader; a new source is a new ShelfSource.
namespace reading {

enum ShelfItemFlag : uint8_t {
  kShelfDownloaded = 1 << 0,     // a 微信读书 book stored whole on the card
  kShelfCaching = 1 << 1,        // caching whole while it is read
  kShelfCloudProgress = 1 << 2,  // progressPerMille is the cloud's (further than this device's)
  kShelfFolder = 1 << 3,         // a folder, not a book
  kShelfEngineFile = 1 << 5,     // Engine-only format: no native cover/metadata decoder.
  kShelfPlainText = 1 << 4,      // a .txt book
  kShelfNew = 1 << 6,            // BoBo阅读: arrived after the library was first indexed, never opened (新)
};

struct ShelfItem {
  std::string id;       // source key: a 微信读书 bookId, a local book's path
  psram::String title;  // a whole shelf of titles: PSRAM, not internal RAM
  psram::String author;
  std::string coverBmpPath;  // empty: the source draws a placeholder
  std::string path;          // what the reader opens; may be filled by prepare()
  uint32_t progressPerMille = 0;
  uint32_t lastReadAt = 0;
  uint32_t sourceIndex = 0;  // source-private position hint (shelf.bin record, index ordinal)
  uint8_t flags = 0;
};

enum ShelfCapability : uint32_t {
  kShelfCanRefresh = 1 << 0,
  kShelfCanRemove = 1 << 1,
  kShelfCanSelect = 1 << 2,
  kShelfCanDetails = 1 << 3,
};

// A state tag at a cover's top-right corner: inked or outlined.
struct ShelfTag {
  char label[32] = {};
  bool solid = false;
};

class ShelfSource {
 public:
  virtual ~ShelfSource() = default;

  virtual size_t count() const = 0;
  // Null outside what prepare() last resolved, for sources that only keep the
  // visible page in RAM.
  virtual const ShelfItem* item(size_t index) const = 0;
  // Reloads the list; true when it changed.
  virtual bool refresh() = 0;
  // Resolves what the visible items [first, last) need to be drawn (cover
  // file, progress, state). True when one of them looks different now.
  virtual bool prepare(size_t first, size_t last) { return false; }
  // A tap: read the item. Returns a screen for the host to open on top (a
  // book page), or nullptr when the source navigated itself (the reader).
  virtual std::unique_ptr<Activity> open(size_t index, GfxRenderer& renderer, MappedInputManager& input) = 0;
  // A long press, when the source has a screen for it.
  virtual std::unique_ptr<Activity> details(size_t index, GfxRenderer& renderer, MappedInputManager& input) {
    return nullptr;
  }
  virtual bool remove(size_t index) { return false; }
  virtual uint32_t capabilities() const { return 0; }

  // Presentation hooks of the shared grid.
  virtual bool tag(const ShelfItem& item, ShelfTag& out) const { return false; }
  // A short progress label drawn on the cover ("读到 35%"); false for none.
  virtual bool progressLabel(const ShelfItem& item, char* out, size_t size) const;
  // Cover art for an item without a cover file.
  virtual void drawPlaceholder(const GfxRenderer& renderer, const ShelfItem& item, const Rect& bounds) const;
};

}  // namespace reading
