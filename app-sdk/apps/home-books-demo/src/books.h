#pragma once

typedef struct {
  const char *key;     // the app's own book id: reading-time key, home entry key, ref prefix
  const char *title;
  const char *author;
  const char *text;    // UTF-8, paragraphs separated by a blank line
} book_t;

#define BOOK_COUNT 3

extern const book_t kBooks[BOOK_COUNT];
