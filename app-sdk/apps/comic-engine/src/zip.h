// Minimal ZIP / CBZ reader for the comic engine: the central directory, the
// image entries sorted by name, and the bytes of one STORED entry. Reads the
// book with the read-only bobo_sd_* calls (API 4). No ZIP64, no encryption,
// no inflate: a deflated page reports ZIP_ERR_DEFLATE so the app can explain it.
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum {
  ZIP_OK = 0,
  ZIP_ERR_OPEN = -1,       // bobo_sd_open failed (missing file, bad path)
  ZIP_ERR_IO = -2,         // a read or seek failed
  ZIP_ERR_FORMAT = -3,     // not a ZIP file, or a broken directory
  ZIP_ERR_ZIP64 = -4,      // a ZIP64 archive (over 4 GB or 65535 entries)
  ZIP_ERR_NOMEM = -5,      // malloc failed
  ZIP_ERR_EMPTY = -6,      // no JPEG / PNG / BMP entries
  ZIP_ERR_DEFLATE = -7,    // the page is compressed (method 8): not supported here
  ZIP_ERR_ENCRYPTED = -8,  // the page is encrypted
  ZIP_ERR_TOO_BIG = -9,    // the page is larger than ZIP_MAX_PAGE_BYTES
};

#define ZIP_MAX_PAGES 2000
#define ZIP_MAX_PAGE_BYTES (4u * 1024u * 1024u)

typedef struct {
  const char *name;  // path inside the archive, UTF-8, points into the name pool
  uint32_t offset;   // offset of the entry's local header in the file
  uint32_t size;     // compressed size (the image size when stored)
  uint16_t method;   // 0 stored, 8 deflate, ...
  uint16_t flags;    // general purpose flags (bit 0: encrypted)
} zip_page_t;

typedef struct {
  int fd;            // bobo_sd_open handle, 0 when closed
  uint32_t file_size;
  zip_page_t *pages; // count entries, sorted by name (natural order)
  int count;
  int skipped;       // entries that are not images (folders, text, ...)
  char *names;       // pool of NUL-terminated entry names
} zip_book_t;

// Opens `path` and lists its image entries. ZIP_OK or ZIP_ERR_*; on an error
// the book is left closed.
int zip_open(zip_book_t *book, const char *path);
// Reads page `index` into *buf (grown with realloc as needed, *cap its size).
// Returns the image's byte count, or ZIP_ERR_*.
int zip_read_page(zip_book_t *book, int index, uint8_t **buf, uint32_t *cap);
void zip_close(zip_book_t *book);
