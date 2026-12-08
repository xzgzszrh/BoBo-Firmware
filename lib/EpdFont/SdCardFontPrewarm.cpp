// SdCardFont prewarm: extracts a page's (or screen's) unique codepoints and
// builds the resident mini glyph/bitmap arenas from SD, reusing them across
// pages when the request is a subset of what is already loaded.
#include <bobo/os.h>
#include <bobo/storage.h>
#include <bobo/sys.h>
#include <bobo/log.h>
#include <cstdint>
#include <Memory.h>
#include <Utf8.h>

#include <algorithm>
#include <climits>
#include <cstring>
#include <memory>
#include <new>

#include "SdCardFont.h"
#include "SdCardFontInternal.h"

using sdCardFontDetail::collectUniqueCodepoints;
using sdCardFontDetail::ensureArrayCapacity;
using sdCardFontDetail::MINI_RETAIN_MIN_FREE_HEAP;
using sdCardFontDetail::psramDeleteArray;

namespace {
constexpr uint8_t MINI_UNDERUSE_RUNS_BEFORE_FREE = 3;
// Working headroom left outside the mini bitmap arena's single contiguous block.
constexpr uint32_t PREWARM_MAX_ALLOC_RESERVE = 4 * 1024;
}  // namespace

// --- Prewarm ---

namespace {
const char* singleTextGetter(const void* ctx, uint32_t) { return static_cast<const char*>(ctx); }
}  // namespace

int SdCardFont::prewarm(const char* utf8Text, uint8_t styleMask, bool metadataOnly, bool loadKernLig, bool accumulate) {
  return prewarm(&singleTextGetter, utf8Text, 1, styleMask, metadataOnly, loadKernLig, accumulate);
}

int SdCardFont::prewarm(TextGetter getter, const void* ctx, uint32_t textCount, uint8_t styleMask, bool metadataOnly,
                        bool loadKernLig, bool accumulate) {
  if (!loaded_ || getter == nullptr) return -1;
  styleMask = resolveStyleMask(styleMask);
  if (styleMask == 0) return 0;

  unsigned long startMs = bobo::os::now_ms();

  // Cap the unique-codepoint budget by what the heap can actually hold as a
  // full mini arena (glyph structs + bitmaps, working headroom left over).
  // Multi-string batches only: a several-hundred-chapter CJK table of
  // contents would otherwise extract up to MAX_PAGE_GLYPHS and fail the whole
  // arena allocation — better to load the first screens' worth and let
  // scrolling union-in the rest page by page. Per-string requests are small
  // and already bounded by the union gate in prewarmStyle (running the check
  // there would also log per draw call); metadata-only prewarms load no
  // bitmaps. Bytes/glyph prefers the measured average from the resident mini:
  // Hangul ink boxes run well under the advanceY-squared em estimate, which
  // otherwise roughly halves the usable budget.
  uint32_t cpBudget = MAX_PAGE_GLYPHS;
  if (!metadataOnly && textCount > 1) {
    uint8_t refStyle = MAX_STYLES;
    for (uint8_t si = 0; si < MAX_STYLES && refStyle == MAX_STYLES; si++) {
      if ((styleMask & (1 << si)) && styles_[si].present) refStyle = si;
    }
    if (refStyle < MAX_STYLES) {
      const auto& s = styles_[refStyle];
      const uint32_t bpp = s.header.is2Bit ? 2 : 1;
      uint32_t bitmapPerGlyph = (static_cast<uint32_t>(s.header.advanceY) * s.header.advanceY * bpp) / 8 + 4;
      if (s.miniGlyphCount > 0 && s.miniBitmapUsed > 0) {
        bitmapPerGlyph = s.miniBitmapUsed / s.miniGlyphCount;
      }
      const uint32_t perGlyph = bitmapPerGlyph + sizeof(EpdGlyph);
      constexpr uint32_t PREWARM_HEAP_HEADROOM = 16 * 1024;
      const uint32_t freeHeap = bobo::sys::free_heap();
      const uint32_t budgetBytes = freeHeap > PREWARM_HEAP_HEADROOM ? freeHeap - PREWARM_HEAP_HEADROOM : 0;
      const uint32_t budgetGlyphs = budgetBytes / (perGlyph > 0 ? perGlyph : 1);
      if (budgetGlyphs < cpBudget) {
        cpBudget = budgetGlyphs;
      }
    }
  }
  if (cpBudget == 0) return -1;

  // Step 1: Extract unique codepoints from the UTF-8 texts (shared across all styles).
  // Dedup uses O(n^2) linear scan — worst case is MAX_PAGE_GLYPHS (512) unique codepoints
  // = ~131K comparisons, but in practice pages contain far fewer unique codepoints so the
  // actual cost is much lower. This is dwarfed by SD I/O that follows. Alternatives (hash
  // set, bitmap) exceed the 256-byte stack limit or add template bloat.
  // Heap-allocated: MAX_PAGE_GLYPHS * 4 = 2048 bytes, too large for stack (limit < 256 bytes)
  std::unique_ptr<uint32_t[]> codepoints(new (std::nothrow) uint32_t[MAX_PAGE_GLYPHS]);
  if (!codepoints) {
    LOG_ERR("SDCF", "Failed to allocate codepoint buffer (%u bytes)", MAX_PAGE_GLYPHS * 4);
    return -1;
  }
  uint32_t cpCount = 0;

  for (uint32_t ti = 0; ti < textCount && cpCount < cpBudget; ti++) {
    const char* text = getter(ctx, ti);
    if (text == nullptr) continue;
    if (collectUniqueCodepoints(text, codepoints.get(), cpCount, cpBudget)) break;  // budget reached
  }

  const auto hasCodepoint = [&codepoints, &cpCount](const uint32_t cp) {
    return std::find(codepoints.get(), codepoints.get() + cpCount, cp) != codepoints.get() + cpCount;
  };

  // Always include the replacement character
  if (!hasCodepoint(REPLACEMENT_GLYPH) && cpCount < MAX_PAGE_GLYPHS) {
    codepoints[cpCount++] = REPLACEMENT_GLYPH;
  }

  // Add ligature output codepoints from all styles being prewarmed.
  // Skip during metadata-only prewarm (layout measurement) to avoid loading
  // kern/lig data for all styles upfront (~22KB per style). Kern/lig is
  // loaded per-style in prewarmStyle() during the full render prewarm instead.
  if (!metadataOnly && loadKernLig) {
    for (uint8_t si = 0; si < MAX_STYLES; si++) {
      if (!(styleMask & (1 << si)) || !styles_[si].present) continue;
      auto& s = styles_[si];

      loadStyleKernLigatureData(s);
      if (s.ligaturePairs && s.header.ligaturePairCount > 0) {
        for (uint8_t li = 0; li < s.header.ligaturePairCount && cpCount < MAX_PAGE_GLYPHS; li++) {
          uint32_t leftCp = s.ligaturePairs[li].pair >> 16;
          uint32_t rightCp = s.ligaturePairs[li].pair & 0xFFFF;
          uint32_t outCp = s.ligaturePairs[li].ligatureCp;

          if (!hasCodepoint(leftCp) || !hasCodepoint(rightCp)) continue;
          if (!hasCodepoint(outCp)) {
            codepoints[cpCount++] = outCp;
          }
        }
      }
    }
  }

  // Sort codepoints for ordered interval building
  std::sort(codepoints.get(), codepoints.get() + cpCount);

  // Prewarm each requested style
  int totalMissed = 0;
  for (uint8_t si = 0; si < MAX_STYLES; si++) {
    if (!(styleMask & (1 << si)) || !styles_[si].present) continue;
    int missedForStyle = prewarmStyle(si, codepoints.get(), cpCount, metadataOnly, loadKernLig, accumulate);
    if (missedForStyle == PREWARM_ARENA_TOO_LARGE) {
      // The arena is one contiguous block, so a fragmented heap can fail it with
      // ample free bytes. Retry with the estimated largest prefix, backing off
      // if variable-size glyphs made that estimate too large.
      const uint32_t perGlyph = styles_[si].measuredBytesPerGlyph > 0 ? styles_[si].measuredBytesPerGlyph : 1;
      const uint32_t maxAlloc = bobo::sys::max_alloc_heap();
      const uint32_t arenaBytes = maxAlloc > PREWARM_MAX_ALLOC_RESERVE ? maxAlloc - PREWARM_MAX_ALLOC_RESERVE : 0;
      uint32_t fit = arenaBytes / perGlyph;
      if (fit > cpCount) fit = cpCount;
      while (fit > 0) {
        LOG_DBG("SDCF", "Arena retry: %u -> %u glyphs (%uB/glyph, maxAlloc=%u)", cpCount, fit, perGlyph, maxAlloc);
        missedForStyle = prewarmStyle(si, codepoints.get(), fit, metadataOnly, loadKernLig, accumulate);
        if (missedForStyle != PREWARM_ARENA_TOO_LARGE) break;
        fit /= 2;
      }
      if (missedForStyle == PREWARM_ARENA_TOO_LARGE) {
        missedForStyle = static_cast<int>(cpCount);  // nothing resident
      } else {
        missedForStyle += static_cast<int>(cpCount - fit);  // the dropped suffix is absent too
      }
    }
    totalMissed += missedForStyle;
  }

  stats_.prewarmTotalMs = bobo::os::now_ms() - startMs;
  return totalMissed;
}

int SdCardFont::prewarmStyle(uint8_t styleIdx, const uint32_t* codepoints, uint32_t cpCount, bool metadataOnly,
                             bool loadKernLig, bool accumulate) {
  auto& s = styles_[styleIdx];

  // Idle-prewarm hit: mini data persists across PrewarmScopes (resetStyleMiniData
  // keeps it), so when the previous scope -- typically the idle prewarm of this
  // exact page -- already loaded every requested codepoint the font covers, this
  // page needs zero SD reads. A mini built metadata-only cannot serve a full
  // request (no bitmaps). Any uncovered codepoint falls through to the rebuild.
  if (s.miniGlyphCount > 0 && !(s.miniMetadataOnly && !metadataOnly)) {
    bool covered = true;
    int missedInMini = 0;
    for (uint32_t i = 0; i < cpCount && covered; i++) {
      const uint32_t cp = codepoints[i];
      bool inMini = false;
      for (uint32_t iv = 0; iv < s.miniIntervalCount; iv++) {
        if (cp < s.miniIntervals[iv].first) break;  // intervals sorted ascending
        if (cp <= s.miniIntervals[iv].last) {
          inMini = true;
          break;
        }
      }
      if (inMini) continue;
      if (findGlobalGlyphIndex(s, cp) < 0) {
        missedInMini++;  // not in font coverage: the rebuild couldn't load it either
      } else {
        covered = false;
      }
    }
    if (covered) {
      // A kern-wanting request (reader path) can subset-hit a mini that a
      // kern-free UI prewarm built: top up the kern matrix and ligatures without
      // re-reading any glyphs. The matrix covers every resident glyph so later
      // subset hits can skip it; a request-only matrix leaves them to rebuild.
      if (!metadataOnly && loadKernLig && !s.miniKernBuilt) {
        auto resident = makeUniqueNoThrow<uint32_t[]>(s.miniGlyphCount);
        uint32_t residentCount = 0;
        if (resident) {
          for (uint32_t iv = 0; iv < s.miniIntervalCount; iv++) {
            for (uint32_t cp = s.miniIntervals[iv].first;
                 cp <= s.miniIntervals[iv].last && residentCount < s.miniGlyphCount; cp++) {
              resident[residentCount++] = cp;
            }
          }
        } else {
          LOG_ERR("SDCF", "OOM: resident kern codepoints (%u) for style %u", s.miniGlyphCount, styleIdx);
        }
        const uint32_t* kernCps = resident ? resident.get() : codepoints;
        const uint32_t kernCount = resident ? residentCount : cpCount;
        if (loadStyleKernLigatureData(s)) {
          s.miniKernBuilt = buildMiniKernMatrix(s, kernCps, kernCount) && resident != nullptr;
          applyKernLigaturePointers(s, s.miniData);
        }
      }
      return missedInMini;
    }
  }

  // Trim oversized buffers only on a cache miss. Trimming when a scope closes
  // would discard a freshly prefetched page before its actual draw. Count each
  // rebuild once, retaining the arena until several pages use less than 3/4.
  if (s.miniHysteresisPending && s.miniBitmapCapacity > 0 && s.miniBitmapUsed > 0) {
    s.miniHysteresisPending = false;
    if (s.miniBitmapUsed < s.miniBitmapCapacity - s.miniBitmapCapacity / 4) {
      if (++s.miniUnderuseRuns >= MINI_UNDERUSE_RUNS_BEFORE_FREE) {
        LOG_DBG("SDCF", "mini release (underuse): used=%u cap=%u", s.miniBitmapUsed, s.miniBitmapCapacity);
        freeStyleMiniData(s);
      }
    } else {
      s.miniUnderuseRuns = 0;
    }
  }

  // Incremental callers merge the resident mini's codepoints so the rebuild below
  // accumulates instead of replacing. Screens draw several distinct fallback
  // strings per refresh (file browser rows, chapter lists, the reader status
  // bar after the page scope); replacing meant every string evicted every
  // other string's glyphs, so each measure/draw re-hit the SD forever. With
  // the union, residency converges after one pass and redraws are RAM-only.
  // Over MAX_PAGE_GLYPHS the union is abandoned (request-only rebuild), which
  // bounds mini RAM to the same worst case as a single dense page.
  std::unique_ptr<uint32_t[]> unionCps;
  if (accumulate && s.miniGlyphCount > 0 && s.miniIntervalCount > 0 && bobo::sys::free_heap() < MINI_RETAIN_MIN_FREE_HEAP) {
    // Heap-tight (e.g. a chapter list stacked over an open book). Size-aware:
    // a small union (a UI screen's worth of titles, a few KB) is exactly what
    // stops per-string eviction from re-reading the SD on every repaint, so
    // allow it as long as the estimated arena leaves headroom. Only when the
    // union would crowd the remaining heap (page-scale arenas) drop the
    // retained data and rebuild request-only below: bounded like the
    // pre-merge behavior, and the freed arena gives the small alloc room.
    const uint32_t unionMaxCount = s.miniGlyphCount + cpCount;  // pre-dedup upper bound
    const uint32_t avgBitmapBytes =
        (s.miniBitmapUsed > 0 && s.miniGlyphCount > 0) ? s.miniBitmapUsed / s.miniGlyphCount : 64;
    const uint32_t estArenaBytes = unionMaxCount * (static_cast<uint32_t>(sizeof(EpdGlyph)) + avgBitmapBytes);
    constexpr uint32_t UNION_PRESSURE_HEADROOM = 12 * 1024;
    if (estArenaBytes + UNION_PRESSURE_HEADROOM > bobo::sys::free_heap()) {
      freeStyleMiniData(s);
    }
  }
  if (accumulate && s.miniGlyphCount > 0 && s.miniIntervalCount > 0) {
    const uint32_t unionMax = s.miniGlyphCount + cpCount;
    unionCps.reset(new (std::nothrow) uint32_t[unionMax]);
    if (unionCps) {
      // Two-way sorted merge: resident stream walks the mini intervals
      // (ascending), request stream is the caller's sorted codepoint array.
      uint32_t n = 0;
      uint32_t ivIdx = 0;
      uint32_t ivCp = s.miniIntervals[0].first;
      bool ivActive = true;
      uint32_t ri = 0;
      while ((ivActive || ri < cpCount) && n < unionMax) {
        uint32_t next;
        if (ivActive && (ri >= cpCount || ivCp <= codepoints[ri])) {
          next = ivCp;
          if (ri < cpCount && codepoints[ri] == ivCp) ri++;
          if (ivCp < s.miniIntervals[ivIdx].last) {
            ivCp++;
          } else if (++ivIdx < s.miniIntervalCount) {
            ivCp = s.miniIntervals[ivIdx].first;
          } else {
            ivActive = false;
          }
        } else {
          next = codepoints[ri++];
        }
        unionCps[n++] = next;
      }
      if (!ivActive && ri >= cpCount && n <= MAX_PAGE_GLYPHS) {
        // A full mini must stay full: a metadata-only request may not drop
        // bitmaps other strings are still rendering from.
        metadataOnly = metadataOnly && s.miniMetadataOnly;
        codepoints = unionCps.get();
        cpCount = n;
      } else {
        unionCps.reset();
      }
    }
  }

  // Map codepoints to global glyph indices for this style
  struct CpGlyphMapping {
    uint32_t codepoint;
    int32_t globalIndex;
  };
  auto mappings = makeUniqueNoThrow<CpGlyphMapping[]>(cpCount);
  if (!mappings) {
    LOG_ERR("SDCF", "Failed to allocate mapping array for style %u", styleIdx);
    return static_cast<int>(cpCount);
  }

  uint32_t validCount = 0;
  for (uint32_t i = 0; i < cpCount; i++) {
    int32_t idx = findGlobalGlyphIndex(s, codepoints[i]);
    if (idx >= 0) {
      mappings[validCount].codepoint = codepoints[i];
      mappings[validCount].globalIndex = idx;
      validCount++;
    }
  }
  int missed = static_cast<int>(cpCount - validCount);

  if (validCount == 0) {
    freeStyleMiniData(s);
    s.epdFont.data = &s.stubData;
    return missed;
  }

  // Build mini intervals from sorted codepoints. Reset counts and fall back to the
  // stub until the rebuild completes, but KEEP the existing buffers (keep-if-fits
  // reuse) — the free-and-realloc-per-page pattern here was a primary fragmenter.
  s.miniIntervalCount = 0;
  s.miniGlyphCount = 0;
  s.miniKernLeftEntryCount = 0;
  s.miniKernRightEntryCount = 0;
  s.miniKernLeftClassCount = 0;
  s.miniKernRightClassCount = 0;
  memset(&s.miniData, 0, sizeof(s.miniData));
  s.epdFont.data = &s.stubData;

  if (!ensureArrayCapacity(s.miniIntervals, s.miniIntervalCapacity, validCount)) {
    LOG_ERR("SDCF", "Failed to allocate mini intervals for style %u", styleIdx);
    return static_cast<int>(cpCount);
  }

  s.miniIntervalCount = 0;
  uint32_t rangeStart = 0;
  for (uint32_t i = 1; i <= validCount; i++) {
    if (i == validCount || mappings[i].codepoint != mappings[i - 1].codepoint + 1) {
      s.miniIntervals[s.miniIntervalCount].first = mappings[rangeStart].codepoint;
      s.miniIntervals[s.miniIntervalCount].last = mappings[i - 1].codepoint;
      s.miniIntervals[s.miniIntervalCount].offset = rangeStart;
      s.miniIntervalCount++;
      rangeStart = i;
    }
  }

  // Mini glyph array (reused across pages when it fits)
  if (!ensureArrayCapacity(s.miniGlyphs, s.miniGlyphCapacity, validCount)) {
    LOG_ERR("SDCF", "Failed to allocate mini glyphs for style %u", styleIdx);
    freeStyleMiniData(s);
    return static_cast<int>(cpCount);
  }
  s.miniGlyphCount = validCount;

  // Build sorted read order for sequential I/O
  auto readOrder = makeUniqueNoThrow<uint32_t[]>(validCount);
  if (!readOrder) {
    LOG_ERR("SDCF", "Failed to allocate read order for style %u", styleIdx);
    freeStyleMiniData(s);
    return static_cast<int>(cpCount);
  }
  for (uint32_t i = 0; i < validCount; i++) readOrder[i] = i;
  std::sort(readOrder.get(), readOrder.get() + validCount,
            [&](uint32_t a, uint32_t b) { return mappings[a].globalIndex < mappings[b].globalIndex; });

  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("SDCF", filePath_, file)) {
    LOG_ERR("SDCF", "Failed to reopen .cpfont for prewarm (style %u)", styleIdx);
    freeStyleMiniData(s);
    return static_cast<int>(cpCount);
  }

  unsigned long sdStart = bobo::os::now_ms();
  uint32_t seekCount = 0;

  // Read glyph metadata. lastReadIndex tracks sequential reads to skip redundant
  // seeks; INT32_MIN guarantees the first iteration always seeks to the correct
  // offset (otherwise when gIdx == 0, the "gIdx != lastReadIndex + 1" check would
  // be false and we'd read from the file's current position — the header — which
  // decodes to a garbage EpdGlyph with a massive advanceX, inflating any word
  // containing that codepoint beyond page width).
  int32_t lastReadIndex = INT32_MIN;
  for (uint32_t i = 0; i < validCount; i++) {
    uint32_t mapIdx = readOrder[i];
    int32_t gIdx = mappings[mapIdx].globalIndex;

    uint32_t fileOff = s.glyphsFileOffset + static_cast<uint32_t>(gIdx) * sizeof(EpdGlyph);
    if (gIdx != lastReadIndex + 1) {
      if (!file.seekSet(fileOff)) {
        LOG_ERR("SDCF", "Prewarm: failed to seek to glyph %d (style %u)", gIdx, styleIdx);
        file.close();
        freeStyleMiniData(s);
        return static_cast<int>(cpCount);
      }
      seekCount++;
    }
    if (file.read(reinterpret_cast<uint8_t*>(&s.miniGlyphs[mapIdx]), sizeof(EpdGlyph)) != sizeof(EpdGlyph)) {
      LOG_ERR("SDCF", "Prewarm: short glyph read (style %u, glyph %d)", styleIdx, gIdx);
      freeStyleMiniData(s);
      return static_cast<int>(cpCount);
    }
    // upstream c1d99e56 (#4091): a corrupt entry draws as nothing rather than reading its wrong bytes as pixels.
    if (!glyphEntryValid(s, s.miniGlyphs[mapIdx], mappings[mapIdx].codepoint)) s.miniGlyphs[mapIdx] = EpdGlyph{};
    lastReadIndex = gIdx;
  }

  // Mapping is no longer needed once glyph metadata has been read.
  mappings.reset();
  uint32_t totalBitmapSize = 0;

  if (!metadataOnly) {
    // Compute total bitmap size
    for (uint32_t i = 0; i < validCount; i++) {
      totalBitmapSize += s.miniGlyphs[i].dataLength;
    }

    // Rounded up: the retry multiplies this back out to size a glyph set, and a
    // floored figure can yield an arena that still does not fit.
    if (validCount > 0) s.measuredBytesPerGlyph = (totalBitmapSize + validCount - 1) / validCount;

    // Release temporary allocations before replacing the large bitmap so their
    // holes can coalesce with the old arena. Recreate only the small read order.
    if (totalBitmapSize > s.miniBitmapCapacity) {
      readOrder.reset();
      psramDeleteArray(s.miniBitmap);
      s.miniBitmap = nullptr;
      s.miniBitmapCapacity = 0;
      if (bobo::sys::max_alloc_heap() < totalBitmapSize) {
        // Growing metadata can split the old bitmap's free region. Reserve the
        // bitmap before rebuilding that metadata; the reserved capacity makes
        // this a single extra pass, with no recursive growth on the next pass.
        freeStyleMiniData(s);
        file = bobo::storage::File{};
        bool bitmapReady = ensureArrayCapacity(s.miniBitmap, s.miniBitmapCapacity, totalBitmapSize);
        if (!bitmapReady && hasAdvanceTable()) {
          // Layout advances are rebuildable; release them before falling back to fewer glyphs.
          const uint32_t largestBefore = bobo::sys::max_alloc_heap();
          clearPersistentCache();
          LOG_DBG("SDCF", "Retrying bitmap after advance-cache release: maxAlloc=%u -> %u", largestBefore,
                  bobo::sys::max_alloc_heap());
          bitmapReady = ensureArrayCapacity(s.miniBitmap, s.miniBitmapCapacity, totalBitmapSize);
        }
        if (!bitmapReady) {
          LOG_ERR("SDCF", "Failed to reserve mini bitmap (%u bytes) for style %u", totalBitmapSize, styleIdx);
          return PREWARM_ARENA_TOO_LARGE;
        }
        LOG_DBG("SDCF", "Reserved bitmap before metadata rebuild (%u bytes)", totalBitmapSize);
        stats_.sdReadTimeMs += bobo::os::now_ms() - sdStart;
        stats_.seekCount += seekCount;
        return prewarmStyle(styleIdx, codepoints, cpCount, metadataOnly, loadKernLig, accumulate);
      }
    }
    if (!ensureArrayCapacity(s.miniBitmap, s.miniBitmapCapacity, totalBitmapSize)) {
      LOG_ERR("SDCF", "Failed to allocate mini bitmap (%u bytes) for style %u", totalBitmapSize, styleIdx);
      freeStyleMiniData(s);
      return PREWARM_ARENA_TOO_LARGE;
    }
    s.miniBitmapUsed = totalBitmapSize;  // underuse-hysteresis signal for the next cache miss

    if (!readOrder) {
      readOrder = makeUniqueNoThrow<uint32_t[]>(validCount);
      if (!readOrder) {
        LOG_ERR("SDCF", "Failed to allocate bitmap read order for style %u", styleIdx);
        freeStyleMiniData(s);
        return static_cast<int>(cpCount);
      }
      for (uint32_t i = 0; i < validCount; i++) readOrder[i] = i;
    }

    // Read bitmap data sorted by file offset
    std::sort(readOrder.get(), readOrder.get() + validCount,
              [&](uint32_t a, uint32_t b) { return s.miniGlyphs[a].dataOffset < s.miniGlyphs[b].dataOffset; });

    uint32_t miniBitmapOffset = 0;
    uint32_t lastBitmapEnd = UINT32_MAX;
    for (uint32_t i = 0; i < validCount; i++) {
      uint32_t mapIdx = readOrder[i];
      EpdGlyph& glyph = s.miniGlyphs[mapIdx];

      if (glyph.dataLength == 0) {
        glyph.dataOffset = miniBitmapOffset;
        continue;
      }

      uint32_t fileOff = s.bitmapFileOffset + glyph.dataOffset;
      if (fileOff != lastBitmapEnd) {
        if (!file.seekSet(fileOff)) {
          LOG_ERR("SDCF", "Prewarm: failed to seek to bitmap (style %u)", styleIdx);
          file.close();
          freeStyleMiniData(s);
          return static_cast<int>(cpCount);
        }
        seekCount++;
      }
      if (file.read(s.miniBitmap + miniBitmapOffset, glyph.dataLength) != static_cast<int>(glyph.dataLength)) {
        LOG_ERR("SDCF", "Prewarm: short bitmap read (style %u)", styleIdx);
        freeStyleMiniData(s);
        return static_cast<int>(cpCount);
      }
      lastBitmapEnd = fileOff + glyph.dataLength;

      glyph.dataOffset = miniBitmapOffset;
      miniBitmapOffset += glyph.dataLength;
    }
  }

  uint32_t sdTime = bobo::os::now_ms() - sdStart;
  readOrder.reset();

  // Full render prewarm: load the persistent kern classes + ligatures (one-time
  // per style, small — the big matrix is NOT loaded here) and then build the
  // per-page mini kern matrix restricted to class pairs reachable from this
  // page's codepoints. Skip during metadata-only prewarm — layout only needs
  // advanceX and the mini kern would be thrown away before rendering.
  bool tablesOk = false;
  bool kernOk = false;
  if (!metadataOnly && loadKernLig) {
    tablesOk = loadStyleKernLigatureData(s);
    if (tablesOk) kernOk = buildMiniKernMatrix(s, codepoints, cpCount);
  }

  // Populate miniData and swap
  s.miniMetadataOnly = metadataOnly;
  s.miniKernBuilt = kernOk;
  s.miniHysteresisPending = !metadataOnly;  // one hysteresis evaluation per rebuild
  memset(&s.miniData, 0, sizeof(s.miniData));
  s.miniData.bitmap = s.miniBitmap;
  s.miniData.glyph = s.miniGlyphs;
  s.miniData.intervals = s.miniIntervals;
  s.miniData.intervalCount = s.miniIntervalCount;
  s.miniData.advanceY = s.header.advanceY;
  s.miniData.ascender = s.header.ascender;
  s.miniData.descender = s.header.descender;
  s.miniData.is2Bit = s.header.is2Bit;
  if (tablesOk) {
    // A failed kern build leaves the mini kern empty, so the page keeps its ligatures and kerns as none.
    applyKernLigaturePointers(s, s.miniData);
  }
  s.miniData.glyphMissHandler = &SdCardFont::onGlyphMiss;
  s.miniData.glyphMissCtx = &overflowCtx_[styleIdx];
  s.miniData.coverageHandler = &SdCardFont::onCoverageQuery;

  s.epdFont.data = &s.miniData;

  // Accumulate stats
  stats_.sdReadTimeMs += sdTime;
  stats_.seekCount += seekCount;
  stats_.uniqueGlyphs += validCount;
  stats_.bitmapBytes += totalBitmapSize;

  return missed;
}
