#pragma once
// The contents entries of one spine item and the page each starts on, so the reader's chapter title,
// contents highlight, 上一章 / 下一章 and the long-press skip go by contents entry, not by file: one
// file can hold several chapters (technical books: 68-101 files with more than one entry), and one
// chapter can run over several files (Calibre splits).
//
// Header-only (the SiFli port compiles a fixed source list). Pages come from the section's anchor map
// (the running build's and the one on the card), matched by a hash of the anchor, so a single-file
// book with thousands of entries keeps 8 bytes per entry, not their strings.
#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "Epub.h"
#include "Section.h"

class ChapterToc {
 public:
  struct Entry {
    int16_t tocIndex;
    int16_t page;         // where the entry starts; -1: not laid out yet, or no such anchor
    uint32_t anchorHash;  // 0: no anchor, the item's first page
  };

  static uint32_t hashAnchor(const std::string& anchor) {
    uint32_t h = 2166136261u;  // FNV-1a
    for (const char c : anchor) {
      h ^= static_cast<uint8_t>(c);
      h *= 16777619u;
    }
    return h ? h : 1;
  }

  // Reads the item's entries when the spine changes, and looks the unplaced ones up again when the
  // layout has grown since (page count or build state changed). Cheap when nothing changed.
  void update(const Epub& epub, const Section& section, const int spineIndex) {
    if (spineIndex != spine_) readEntries(epub, spineIndex);
    place(section);
  }
  void clear() {
    spine_ = -1;
    section_ = nullptr;
    entries_.clear();
    entryBefore_ = -1;
  }

  int spine() const { return spine_; }
  const std::vector<Entry>& entries() const { return entries_; }
  // The entry an earlier item ended in: this item's text before its own first entry belongs to it.
  int entryBefore() const { return entryBefore_; }

  // The contents entry `page` belongs to: the last of the item's own entries starting at or before
  // it, else entryBefore(). -1: none.
  int entryForPage(const int page) const {
    int found = -1;
    for (const auto& e : entries_) {
      if (e.page >= 0 && e.page <= page) found = e.tocIndex;
    }
    return found >= 0 ? found : entryBefore_;
  }
  // The first of the item's own entries that starts after `page`: placed after it, or not placed
  // while the layout is still going (its anchor lies past what is laid out). -1: none.
  int entryAfter(const int page) const {
    for (const auto& e : entries_) {
      if (e.page > page || (e.page < 0 && layoutGoing_)) return e.tocIndex;
    }
    return -1;
  }
  // The page entry `tocIndex` starts on in this item, -1: unknown or not one of its entries.
  int pageOf(const int tocIndex) const {
    for (const auto& e : entries_) {
      if (e.tocIndex == tocIndex) return e.page;
    }
    return -1;
  }
  // An item's own first contents entry, -1 without one (the book record of such an item carries an
  // earlier item's entry instead).
  static int ownFirstEntry(const Epub& epub, const int spine) {
    const int t = epub.getTocIndexForSpineIndex(spine);
    return t >= 0 && epub.getTocItem(t).spineIndex == spine ? t : -1;
  }

 private:
  int spine_ = -1;
  const Section* section_ = nullptr;
  uint16_t seenPages_ = 0;
  bool seenBuilding_ = false;
  bool seenPartial_ = false;
  bool layoutGoing_ = false;
  int entryBefore_ = -1;
  std::vector<Entry> entries_;

  void readEntries(const Epub& epub, const int spineIndex) {
    clear();
    spine_ = spineIndex;
    const int count = epub.getTocItemsCount();
    const auto ownFirst = [&epub](const int spine) { return ownFirstEntry(epub, spine); };
    const int first = ownFirst(spineIndex);
    if (first >= 0) {
      for (int i = first; i < count; ++i) {
        const auto item = epub.getTocItem(i);
        if (item.spineIndex != spineIndex) break;
        const bool top = item.anchor.empty();
        entries_.push_back({static_cast<int16_t>(i), static_cast<int16_t>(top ? 0 : -1), top ? 0 : hashAnchor(item.anchor)});
      }
    }
    // The entry before this item's first one in contents order; without entries of its own, the one
    // before the next item that has some.
    int next = first;
    for (int s = spineIndex + 1; next < 0 && s < epub.getSpineItemsCount(); ++s) next = ownFirst(s);
    if (next < 0) next = count;
    const int before = next - 1;
    if (before >= 0) {
      const int beforeSpine = epub.getTocItem(before).spineIndex;
      if (beforeSpine >= 0 && beforeSpine < spineIndex) entryBefore_ = before;
    }
  }

  void place(const Section& section) {
    const bool building = section.isBuilding();
    const bool partial = section.isPartial();
    if (&section == section_ && section.pageCount == seenPages_ && building == seenBuilding_ &&
        partial == seenPartial_) {
      return;
    }
    if (&section != section_) {
      for (auto& e : entries_) e.page = e.anchorHash ? -1 : 0;  // another layout: placed again
    }
    section_ = &section;
    seenPages_ = section.pageCount;
    seenBuilding_ = building;
    seenPartial_ = partial;
    layoutGoing_ = building || partial;
    std::vector<std::pair<uint32_t, size_t>> wanted;  // (hash, entry) of the unplaced, sorted
    for (size_t i = 0; i < entries_.size(); ++i) {
      if (entries_[i].page < 0) wanted.emplace_back(entries_[i].anchorHash, i);
    }
    if (wanted.empty()) return;
    std::sort(wanted.begin(), wanted.end());
    section.forEachAnchor([&](const std::string& anchor, const uint16_t page) {
      const uint32_t h = hashAnchor(anchor);
      auto it = std::lower_bound(wanted.begin(), wanted.end(), std::make_pair(h, size_t{0}));
      for (; it != wanted.end() && it->first == h; ++it) {
        auto& e = entries_[it->second];
        if (e.page < 0) e.page = static_cast<int16_t>(page);
      }
    });
  }
};
