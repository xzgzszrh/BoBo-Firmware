#include <Bitmap.h>
#include <ComicBook.h>
#include <ComicPageDecoder.h>

#include <cassert>
#include <fstream>
#include <vector>

std::string contents(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), {}};
}

int main() {
  // The streamed directory in stored.cbz is > 1 MiB. A first-page scan must
  // never allocate it, the image, or a record per entry. Narrow portrait box
  // centre-crops a wide page; a non-byte-aligned width exercises BMP padding.
  for (const char* path : {"stored.cbz", "deflated.cbz", "folder"}) {
    std::fprintf(stderr, "Rendering %s\n", path);
    comic::ComicBook book(path);
    HalMemory::largest = 0;
    assert(book.load(true) && book.pageCount() == 1 && book.pageName(0).starts_with("2."));
    comic::PageBytes page;
    bool deflated = std::string(path) == "deflated.cbz";
    assert(book.readPage(0, page, 2u << 20, true) && !!page.data == deflated);
    assert(comic::writeCoverThumb(book, "output.bmp", 13, 21));
    assert(HalMemory::largest <= 65557);
    const auto result = contents("output.bmp");
    BmpHeader h{};
    memcpy(&h, result.data(), sizeof(h));
    assert(h.fileHeader.bfType == 0x4d42 && h.infoHeader.biWidth == 13 && h.infoHeader.biHeight == -21);
    assert(h.infoHeader.biBitCount == 1 && h.fileHeader.bfSize == result.size() && result.size() == sizeof(h) + 21 * 4);
    // Top and bottom quarters of the source are black and white respectively.
    assert((unsigned char)result[sizeof(h)+4] == 0 && (unsigned char)result[sizeof(h)+19*4] == 255);
    std::atomic<bool> cancel{true};
    assert(!comic::writeCoverThumb(book, "output.bmp", 13, 21, &cancel));
    assert(!comic::writeCoverThumb(book, "output.bmp", 513, 20));
    Storage.failPublish = true;
    assert(!comic::writeCoverThumb(book, "output.bmp", 14, 17));
    Storage.failPublish = false;
    assert(contents("output.bmp") == result && !Storage.exists("output.bmp.tmp"));
  }
  comic::ComicBook large("too-large.cbz"), bad("broken.cbz");
  assert(large.load(true) && !comic::writeCoverThumb(large, "rejected.bmp", 13, 21));
  assert(!bad.load(true));
  assert(!comic::writeImageThumb("junk", "rejected.bmp", 13, 21) && !Storage.exists("rejected.bmp"));
  // 2.6 cover levels: half the cover is a dark-grey frame. 2.5/S6 stretched its tone to black (solid);
  // now it keeps a dither texture, still mostly dark.
  {
    assert(comic::writeImageThumb("margin.png", "margin.bmp", 32, 48));
    const auto bmp = contents("margin.bmp");
    BmpHeader h{};
    memcpy(&h, bmp.data(), sizeof(h));
    assert(h.infoHeader.biWidth == 32 && h.infoHeader.biHeight == -48);
    int white = 0;
    for (int y = 0; y < 48; ++y)
      for (int x = 0; x < 16; ++x) white += (bmp[sizeof(h) + y * 4 + x / 8] >> (7 - x % 8)) & 1;
    std::fprintf(stderr, "dark frame: %d of %d pixels white\n", white, 16 * 48);
    assert(white > 0 && white < 16 * 48 / 2);
  }
  puts("PASS: CBZ stored/deflated + folder, real JPEG/PNG pixels, natural order, allocation cap, reject/cancel/publish failure");
}
