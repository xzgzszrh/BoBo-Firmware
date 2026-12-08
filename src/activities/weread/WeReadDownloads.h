#pragma once

#include <WeReadStore.h>

#include <cstdint>
#include <vector>

// Whole-book downloads started from the shelf's 选择 mode: queued, then
// fetched one book at a time on a process-lifetime runner, so they go on while
// the shelf is left. They pause while a book is open (the reader's streamer and
// a second TLS session do not fit side by side) and stop with the 微信读书 app.
// A finished book is the same files the reader's background caching writes.
namespace WeReadDownloads {

// NeedsPurchase: stopped because WeRead refused chapters to this account (paid, members).
enum class State : uint8_t { None, Queued, Downloading, Failed, NeedsPurchase };
struct Status {
  State state = State::None;
  uint8_t percent = 0;  // Downloading: chapters fetched
};

// Queues the books not already complete or queued.
void enqueue(const std::vector<WeReadStore::ShelfRecord>& books);
Status status(const char* bookId);
// Bumped on every change the shelf shows (queue, progress, a book done).
uint32_t revision();
// Drives the queue; called from the main loop.
void tick();
void cancelAll();

// Deletes a book's downloaded text and layout: it then streams again when
// read. Shelf entry, cover, progress and notes stay.
bool deleteDownloaded(const char* bookId);

}  // namespace WeReadDownloads
