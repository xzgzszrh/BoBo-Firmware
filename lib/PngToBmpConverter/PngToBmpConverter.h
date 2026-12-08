#pragma once

#include <bobo/storage.h>

class Print;

class PngToBmpConverter {
  static bool pngFileToBmpStreamInternal(bobo::storage::File& pngFile, Print& bmpOut, int targetWidth, int targetHeight,
                                         bool oneBit, bool crop = true, bool originalThresholds = false);

 public:
  static bool pngFileToBmpStream(bobo::storage::File& pngFile, Print& bmpOut, bool crop = true, bool originalThresholds = false);
  static bool pngFileToBmpStreamWithSize(bobo::storage::File& pngFile, Print& bmpOut, int targetMaxWidth, int targetMaxHeight);
  static bool pngFileTo1BitBmpStreamWithSize(bobo::storage::File& pngFile, Print& bmpOut, int targetMaxWidth, int targetMaxHeight);
};
