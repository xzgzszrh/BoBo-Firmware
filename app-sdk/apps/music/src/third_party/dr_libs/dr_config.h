/* Build options for dr_flac in the app; include before dr_flac.h. */
#pragma once

#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_SIMD
#define DR_FLAC_NO_WCHAR
#define DRFLAC_ASSERT(expression) ((void)0)
