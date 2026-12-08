#pragma once

// R-22 (SiFli, 11-25): the bitmap bytes of a TtfEpdFont glyph cache in fixed-size slabs instead of one contiguous
// arena.
//
// The arena used to be one PsramVector<uint8_t>: every growth step needed ONE free block of the whole new size (and,
// while copying, the old one too). On a long-running SiFli board the PSRAM heap is in pieces - v1934 while reading:
// 1.6 MB free, no piece over 466 KB - so a cache designed for 1 MB stopped at 568-710 KB and restarted every dozen
// pages (TODO R-22: 0.1-0.2 s more on that page). Here a cache grows by one kSlabBytes block at a time, never copies
// what it holds, and can fill its whole ceiling out of small pieces.
//
// A bitmap never straddles two slabs: when the rest of the current slab is too short the cursor moves to the next one
// (on average half a glyph per slab stays unused: ~600 B of 8 KiB for 24 pt CJK). A bitmap bigger than a slab (very
// large sizes) gets a block of its own, freed by the next reset(). A glyph's handle (EpdGlyph::dataOffset):
//   slab index * kSlabBytes + offset      for slab bytes (< 2^31, the ceiling is far below)
//   kOversize | index                     for an own-block bitmap
// reset() (a cache flush) keeps the slabs - the next page refills them, as the old arena kept its capacity - and
// release() (heap-critical teardown) frees everything. The caller's ceiling check (held() + growthFor()) keeps the
// slabs within it; an oversize bitmap placed right after a flush can add its own block on top until the next flush. Allocation is FontAlloc's (fiFontMalloc: PSRAM when present);
// failures return false and change nothing, so the caller's evict / recycle / advance-only fallbacks still apply.

#include <FontAlloc.h>

#include <cstddef>
#include <cstdint>

class GlyphSlabArena {
 public:
  static constexpr size_t kSlabBytes = 8 * 1024;
  static constexpr uint32_t kOversize = 0x80000000u;

  GlyphSlabArena() = default;
  GlyphSlabArena(const GlyphSlabArena&) = delete;
  GlyphSlabArena& operator=(const GlyphSlabArena&) = delete;
  ~GlyphSlabArena() { release(); }

  // `bytes` (> 0) can be placed without a new block.
  bool fits(const size_t bytes) const {
    if (bytes == 0) return true;
    if (bytes > kSlabBytes) return pendingBig_ != nullptr && pendingBigBytes_ >= bytes;
    return off_ + bytes <= kSlabBytes ? cur_ < nSlabs_ : cur_ + 1 < nSlabs_;
  }
  // Bytes the block that reserve(bytes) would allocate: 0 when it fits, else one slab or the bitmap's own block.
  size_t growthFor(const size_t bytes) const { return fits(bytes) ? 0 : (bytes > kSlabBytes ? bytes : kSlabBytes); }

  // Room for one bitmap of `bytes`: a new slab, or the oversize bitmap's own block. false (nothing changed) when the
  // allocator said no.
  bool reserve(const size_t bytes) {
    if (fits(bytes)) return true;
    if (bytes > kSlabBytes) {
      if (!growTable(big_, capBig_, nBig_ + 1)) return false;
      void* p = fiFontMalloc(bytes);
      if (p == nullptr) return false;
      freePending();
      pendingBig_ = static_cast<uint8_t*>(p);
      pendingBigBytes_ = bytes;
      return true;
    }
    if (!growTable(slabs_, capSlabs_, nSlabs_ + 1)) return false;
    void* p = fiFontMalloc(kSlabBytes);
    if (p == nullptr) return false;
    slabs_[nSlabs_++] = static_cast<uint8_t*>(p);
    return true;
  }

  // Takes `bytes` (> 0) after a successful reserve(): where to write them, and their handle. nullptr when reserve()
  // did not make room (nothing changed then).
  uint8_t* place(const size_t bytes, uint32_t& handle) {
    if (bytes == 0) return nullptr;
    if (bytes > kSlabBytes) {
      if (pendingBig_ == nullptr || pendingBigBytes_ < bytes || nBig_ >= capBig_) return nullptr;
      uint8_t* p = pendingBig_;
      big_[nBig_] = p;
      handle = kOversize | nBig_;
      ++nBig_;
      bigBytes_ += pendingBigBytes_;
      pendingBig_ = nullptr;
      pendingBigBytes_ = 0;
      return p;
    }
    uint32_t slab = cur_;
    size_t off = off_;
    if (off + bytes > kSlabBytes) {
      ++slab;
      off = 0;
    }
    if (slab >= nSlabs_) return nullptr;
    cur_ = slab;
    off_ = off + bytes;
    used_ += bytes;
    handle = static_cast<uint32_t>(slab * kSlabBytes + off);
    return slabs_[slab] + off;
  }

  const uint8_t* at(const uint32_t handle) const {
    if (handle & kOversize) {
      const uint32_t i = handle & ~kOversize;
      return i < nBig_ ? big_[i] : nullptr;
    }
    const uint32_t slab = static_cast<uint32_t>(handle / kSlabBytes);
    return slab < nSlabs_ ? slabs_[slab] + handle % kSlabBytes : nullptr;
  }

  // A cache flush: every placed bitmap dropped, the slabs kept for the next page, own blocks freed.
  void reset() {
    for (uint32_t i = 0; i < nBig_; ++i) fiFontFree(big_[i]);
    nBig_ = 0;
    bigBytes_ = 0;
    freePending();
    cur_ = 0;
    off_ = 0;
    used_ = 0;
  }
  // Heap-critical teardown: everything freed.
  void release() {
    reset();
    for (uint32_t i = 0; i < nSlabs_; ++i) fiFontFree(slabs_[i]);
    fiFontFree(slabs_);
    fiFontFree(big_);
    slabs_ = nullptr;
    big_ = nullptr;
    nSlabs_ = capSlabs_ = capBig_ = 0;
  }

  size_t used() const { return used_ + bigBytes_; }                       // bitmap bytes placed since reset()
  size_t held() const { return nSlabs_ * kSlabBytes + bigBytes_ + pendingBigBytes_; }  // bytes in blocks
  uint32_t slabCount() const { return nSlabs_; }

 private:
  static bool growTable(uint8_t**& table, uint32_t& cap, const uint32_t need) {
    if (need <= cap) return true;
    uint32_t n = cap ? cap * 2 : 16;
    while (n < need) n *= 2;
    void* p = fiFontRealloc(table, n * sizeof(uint8_t*));
    if (p == nullptr) return false;
    table = static_cast<uint8_t**>(p);
    cap = n;
    return true;
  }
  void freePending() {
    fiFontFree(pendingBig_);
    pendingBig_ = nullptr;
    pendingBigBytes_ = 0;
  }

  uint8_t** slabs_ = nullptr;
  uint32_t nSlabs_ = 0;
  uint32_t capSlabs_ = 0;
  uint32_t cur_ = 0;  // slab the cursor is in
  size_t off_ = 0;    // cursor inside it
  size_t used_ = 0;
  uint8_t** big_ = nullptr;  // own blocks of oversize bitmaps (until reset)
  uint32_t nBig_ = 0;
  uint32_t capBig_ = 0;
  size_t bigBytes_ = 0;
  uint8_t* pendingBig_ = nullptr;  // reserved, not yet placed
  size_t pendingBigBytes_ = 0;
};
