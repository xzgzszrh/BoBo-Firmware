/* minimp3 (CC0, see LICENSE and UPSTREAM.txt), compiled once for the app:
 * MPEG-1/2 layer III only, no SIMD, the frame scratch in static memory (one
 * small BoBo patch in minimp3.h, marked MINIMP3_STATIC_SCRATCH). */
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#define MINIMP3_STATIC_SCRATCH
#include "minimp3.h"
