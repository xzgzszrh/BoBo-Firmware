#!/bin/sh
# Portable-header guard: GfxRenderer.h / HalDisplay.h and the GfxRenderer
# sources that need no board API compile with only bobo-hal + a stand-in non-ESP backend (bobo_backend/ here:
# a panel-driver struct, a controller enum, a storage File). Nothing Arduino/ESP-IDF/FreeRTOS is on the path.
#   sh test/portable_headers/run.sh
set -eu
cd "$(dirname "$0")/../.."
here=test/portable_headers
inc="-I $here -I lib/bobo-hal/include -I lib/bobo-hal/host"
for d in lib/*/; do inc="$inc -I $d"; [ -d "$d/src" ] && inc="$inc -I $d/src"; [ -d "$d/include" ] && inc="$inc -I $d/include"; done
inc="$inc -I freeink-sdk/libs/display/FreeInkDisplay/include -I freeink-sdk/libs/font/FreeInkFont/include -I freeink-sdk/libs/ui/FreeInkUI/include"
# MemoryManager.h (the cache-sink registry GfxRenderer/TtfEpdFont call) is a portable header; its .cpp is ESP's.
inc="$inc -I freeink-sdk/libs/hardware/MemoryManager/include -I src"
for f in $here/check.cpp lib/GfxRenderer/Bitmap.cpp lib/GfxRenderer/BitmapHelpers.cpp lib/GfxRenderer/FontCacheManager.cpp \
         lib/GfxRenderer/GfxRendererBitmap.cpp lib/GfxRenderer/GfxRendererFonts.cpp lib/GfxRenderer/GfxRendererPrimitives.cpp \
         lib/GfxRenderer/GfxRendererText.cpp \
         lib/GfxRenderer/SdCardFontManager.cpp lib/GfxRenderer/GfxRenderer.cpp \
         lib/EpdFont/EpdFont.cpp lib/EpdFont/EpdFontFamily.cpp lib/EpdFont/FontDecompressor.cpp lib/EpdFont/TtfEpdFont.cpp \
         lib/EpdFont/SdCardFont.cpp lib/EpdFont/SdCardFontAdvance.cpp lib/EpdFont/SdCardFontKern.cpp \
         lib/EpdFont/SdCardFontPrewarm.cpp lib/EpdFont/SdCardFontRegistry.cpp \
         lib/InflateReader/InflateReader.cpp lib/miniz/src/InflateStream.cpp lib/Memory/BuildScratch.cpp \
         lib/hal/HalMemory.cpp lib/MiniBidi/BidiUtils.cpp; do
  ${CXX:-g++} -std=c++20 -fsyntax-only -Wall -Wno-unused-function $inc "$f"
  echo "ok $f"
done