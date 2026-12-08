#pragma once

#include <cstdint>

// The system reading font this firmware ships for: BoBo 宋体 (BoBo Serif SC, a renamed
// TrueType conversion of Source Han Serif SC, SIL OFL 1.1, hosted on the BoBo cloud; the
// OFL Reserved Font Name "Source" is not used). The cloud catalog has two editions:
//   标准版 BoBoSerifSC       the SYSTEM font, required: GBK, all 20,902 URO ideographs
//                            (simplified and Big5 traditional), symbols, Greek, Cyrillic,
//                            kana, fullwidth forms. About 9.7 MB per style.
//   完整版 BoBoSerifSC-Full  optional: the whole face, 44,779 characters (rare characters,
//                            classics). About 21 MB per style. A superset of 标准版, so
//                            it satisfies the requirement too (sysfont::check()).
//
// The cloud manifest (fonts.json v2) is the LIVE SOURCE: its `system` entry is the
// standard edition and the entry named kFullFamily the full one. The device remembers the
// last entries it saw (NVS) and those win over this pin (sysfont::loadSpec / loadFullSpec),
// so a change on the cloud needs no firmware. The pin only lets a device that never
// reached the cloud check a font copied from a PC from its first boot.
namespace sysfont::pin {

inline constexpr const char* kFamily = "BoBoSerifSC";
inline constexpr const char* kDisplayName = "BoBo 宋体";
inline constexpr const char* kFullFamily = "BoBoSerifSC-Full";
inline constexpr const char* kFullDisplayName = "BoBo 宋体 完整版";

struct File {
  const char* name;
  uint32_t size;
  const char* sha256;  // 64 hex digits
};

// ===== UPDATE HERE ONLY =====================================================================
// Copied from the cloud's v2 manifest (fonts.json): name, size and sha256 of each file of
// the `system` entry (标准版), and of the BoBoSerifSC-Full entry (完整版).
// Only Regular is required (the setup's forced download, and the gate when it goes missing
// later); Bold is optional (sysfont::requiredFile) and downloads in the background after
// the Regular (fonts/FontDownloadTask). Until then reading draws bold from Regular.
inline constexpr File kFiles[] = {
    {"BoBoSerifSC-Regular.ttf", 9746008, "bfb45266578527190605a87218945632e7c43f0a05d0a024d3f5ada03006e7c1"},
    {"BoBoSerifSC-Bold.ttf", 9815096, "ec8198c90f85d4ee0d478f5091890b96b81ce94a23835f3a2d413477c53d430c"},
};
// 完整版 (catalog name BoBoSerifSC-Full, not the system entry, min firmware 2.5.0): the same
// bytes as the full cut published under BoBoSerifSC before the split, renamed because
// catalog file names are unique and start with the catalog name. The edition is matched
// on the catalog name (kFullFamily), never on file names.
inline constexpr File kFullFiles[] = {
    {"BoBoSerifSC-Full-Regular.ttf", 21162808, "1f384291e02f99aeaca16621e8d7d6357a74869d07d5f7e537484309e07a3de6"},
    {"BoBoSerifSC-Full-Bold.ttf", 21178148, "9e469d90893fcd1f24d457061b37552ce1e1753d289dd91e18a2728714d589e1"},
};
// ============================================================================================

}  // namespace sysfont::pin
