// ZIP central directory reader for the comic engine (see zip.h).
//
// Layout used here (all little endian, PKWARE APPNOTE 4.3):
//   end of central directory  "PK\5\6", u16 disk @4, u16 cd disk @6, u16 entries @10,
//                             u32 cd size @12, u32 cd offset @16, u16 comment length @20
//   central directory header  "PK\1\2", u16 flags @8, u16 method @10, u32 compressed @20,
//                             u16 name length @28, u16 extra @30, u16 comment @32,
//                             u32 local header offset @42, name @46
//   local file header         "PK\3\4", u16 name length @26, u16 extra @28, data @30 + both
// The sizes come from the central directory, so entries written with a data
// descriptor (flag bit 3, zero sizes in the local header) work too.
#include "zip.h"

#include <stdlib.h>
#include <string.h>

#include "bobo_app.h"

#define EOCD_SIZE 22u
#define EOCD_SEARCH (EOCD_SIZE + 65535u)  // the record plus the longest comment
#define CD_HEADER 46u
#define LOCAL_HEADER 30u
#define MAX_DIRECTORY (2u * 1024u * 1024u)

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static uint32_t le32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// Reads exactly `len` bytes at `offset` of the open file.
static bool read_at(int fd, uint32_t offset, void *buf, uint32_t len) {
  if (!bobo_sd_seek(fd, offset)) return false;
  uint8_t *p = buf;
  while (len > 0) {
    const int n = bobo_sd_read(fd, p, len > 65536u ? 65536u : len);
    if (n <= 0) return false;
    p += n;
    len -= (uint32_t)n;
  }
  return true;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; }

static bool is_digit(int c) { return c >= '0' && c <= '9'; }

static bool ends_with_ci(const char *s, size_t len, const char *suffix) {
  const size_t n = strlen(suffix);
  if (len < n) return false;
  for (size_t i = 0; i < n; ++i)
    if (lower((unsigned char)s[len - n + i]) != suffix[i]) return false;
  return true;
}

// A page: a .jpg / .jpeg / .png / .bmp file, not a folder, not a hidden file
// and not macOS metadata (__MACOSX/, ._name).
static bool is_image(const char *name, size_t len) {
  if (len == 0 || name[len - 1] == '/') return false;
  size_t base = len;
  while (base > 0 && name[base - 1] != '/') --base;
  if (name[base] == '.') return false;
  if (len >= 9 && memcmp(name, "__MACOSX/", 9) == 0) return false;
  return ends_with_ci(name, len, ".jpg") || ends_with_ci(name, len, ".jpeg") || ends_with_ci(name, len, ".png") ||
         ends_with_ci(name, len, ".bmp");
}

// Natural order: "p2.jpg" before "p10.jpg". Runs of digits compare by value,
// everything else byte by byte, ASCII letters ignoring case.
static int natural_cmp(const char *a, const char *b) {
  while (*a && *b) {
    if (is_digit((unsigned char)*a) && is_digit((unsigned char)*b)) {
      while (*a == '0') ++a;
      while (*b == '0') ++b;
      const char *sa = a, *sb = b;
      while (is_digit((unsigned char)*a)) ++a;
      while (is_digit((unsigned char)*b)) ++b;
      const int la = (int)(a - sa), lb = (int)(b - sb);
      if (la != lb) return la - lb;
      const int c = memcmp(sa, sb, (size_t)la);
      if (c) return c;
      continue;
    }
    const int ca = lower((unsigned char)*a), cb = lower((unsigned char)*b);
    if (ca != cb) return ca - cb;
    ++a;
    ++b;
  }
  return (unsigned char)*a - (unsigned char)*b;
}

static int compare_pages(const void *x, const void *y) {
  return natural_cmp(((const zip_page_t *)x)->name, ((const zip_page_t *)y)->name);
}

// Finds the end of central directory record in the last 64 KB of the file.
static int find_directory(zip_book_t *book, uint32_t *cd_offset, uint32_t *cd_size, uint32_t *entries) {
  const uint32_t tail = book->file_size < EOCD_SEARCH ? book->file_size : EOCD_SEARCH;
  if (tail < EOCD_SIZE) return ZIP_ERR_FORMAT;
  uint8_t *buf = malloc(tail);
  if (!buf) return ZIP_ERR_NOMEM;
  int rc = ZIP_ERR_FORMAT;
  if (!read_at(book->fd, book->file_size - tail, buf, tail)) {
    rc = ZIP_ERR_IO;
  } else {
    for (uint32_t i = tail - EOCD_SIZE + 1; i-- > 0;) {
      const uint8_t *p = buf + i;
      if (p[0] != 'P' || p[1] != 'K' || p[2] != 5 || p[3] != 6) continue;
      if (i + EOCD_SIZE + le16(p + 20) > tail) continue;  // the signature bytes inside a comment
      *entries = le16(p + 10);
      *cd_size = le32(p + 12);
      *cd_offset = le32(p + 16);
      if (*entries == 0xFFFFu || *cd_size == 0xFFFFFFFFu || *cd_offset == 0xFFFFFFFFu)
        rc = ZIP_ERR_ZIP64;
      else if (le16(p + 4) != 0 || le16(p + 6) != 0)
        rc = ZIP_ERR_FORMAT;  // split archives
      else
        rc = ZIP_OK;
      break;
    }
  }
  free(buf);
  return rc;
}

// Walks the central directory and keeps the image entries (at most `max`).
static int parse_directory(zip_book_t *book, const uint8_t *cd, uint32_t cd_size, uint32_t entries, uint32_t max) {
  uint32_t pos = 0, pool = 0;
  for (uint32_t i = 0; i < entries; ++i) {
    if (cd_size - pos < CD_HEADER) return ZIP_ERR_FORMAT;
    const uint8_t *h = cd + pos;
    if (le32(h) != 0x02014b50u) return ZIP_ERR_FORMAT;
    const uint32_t name_len = le16(h + 28);
    const uint32_t skip = CD_HEADER + name_len + le16(h + 30) + le16(h + 32);
    if (cd_size - pos < skip) return ZIP_ERR_FORMAT;
    const char *name = (const char *)h + CD_HEADER;
    if (is_image(name, name_len) && (uint32_t)book->count < max) {
      // name_len + 1 <= skip, so the pool (cd_size + 1 bytes) never overflows.
      zip_page_t *page = &book->pages[book->count++];
      memcpy(book->names + pool, name, name_len);
      book->names[pool + name_len] = '\0';
      page->name = book->names + pool;
      pool += name_len + 1;
      page->flags = le16(h + 8);
      page->method = le16(h + 10);
      page->size = le32(h + 20);
      page->offset = le32(h + 42);
    } else {
      book->skipped++;
    }
    pos += skip;
  }
  return ZIP_OK;
}

int zip_open(zip_book_t *book, const char *path) {
  memset(book, 0, sizeof(*book));
  const int fd = bobo_sd_open(path);
  if (fd <= 0) return ZIP_ERR_OPEN;
  book->fd = fd;
  const int32_t size = bobo_sd_size(fd);
  if (size < 0) {
    zip_close(book);
    return ZIP_ERR_IO;
  }
  book->file_size = (uint32_t)size;

  uint32_t cd_offset = 0, cd_size = 0, entries = 0;
  int rc = find_directory(book, &cd_offset, &cd_size, &entries);
  if (rc == ZIP_OK && (cd_offset > book->file_size || cd_size > book->file_size - cd_offset || cd_size > MAX_DIRECTORY))
    rc = ZIP_ERR_FORMAT;
  uint8_t *cd = NULL;
  if (rc == ZIP_OK) {
    const uint32_t max = entries < ZIP_MAX_PAGES ? entries : ZIP_MAX_PAGES;
    cd = malloc(cd_size ? cd_size : 1);
    book->names = malloc(cd_size + 1);
    book->pages = malloc((max ? max : 1) * sizeof(zip_page_t));
    if (!cd || !book->names || !book->pages)
      rc = ZIP_ERR_NOMEM;
    else if (!read_at(fd, cd_offset, cd, cd_size))
      rc = ZIP_ERR_IO;
    else
      rc = parse_directory(book, cd, cd_size, entries, max);
  }
  free(cd);
  if (rc == ZIP_OK && book->count == 0) rc = ZIP_ERR_EMPTY;
  if (rc != ZIP_OK) {
    zip_close(book);
    return rc;
  }
  qsort(book->pages, (size_t)book->count, sizeof(zip_page_t), compare_pages);
  return ZIP_OK;
}

int zip_read_page(zip_book_t *book, int index, uint8_t **buf, uint32_t *cap) {
  if (book->fd <= 0 || index < 0 || index >= book->count) return ZIP_ERR_FORMAT;
  const zip_page_t *page = &book->pages[index];
  if (page->flags & 1u) return ZIP_ERR_ENCRYPTED;
  if (page->method != 0) return ZIP_ERR_DEFLATE;
  if (page->size == 0) return ZIP_ERR_FORMAT;
  if (page->size > ZIP_MAX_PAGE_BYTES) return ZIP_ERR_TOO_BIG;
  uint8_t local[LOCAL_HEADER];
  if (!read_at(book->fd, page->offset, local, LOCAL_HEADER)) return ZIP_ERR_IO;
  if (le32(local) != 0x04034b50u) return ZIP_ERR_FORMAT;
  const uint32_t data = page->offset + LOCAL_HEADER + le16(local + 26) + le16(local + 28);
  if (data < page->offset || data > book->file_size || page->size > book->file_size - data) return ZIP_ERR_FORMAT;
  if (*cap < page->size) {
    uint8_t *grown = realloc(*buf, page->size);
    if (!grown) return ZIP_ERR_NOMEM;
    *buf = grown;
    *cap = page->size;
  }
  if (!read_at(book->fd, data, *buf, page->size)) return ZIP_ERR_IO;
  return (int)page->size;
}

void zip_close(zip_book_t *book) {
  if (book->fd > 0) bobo_sd_close(book->fd);
  free(book->pages);
  free(book->names);
  memset(book, 0, sizeof(*book));
}
