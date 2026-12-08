#pragma once

// Private transaction implementation; public firmware interface is EpisodeDownload.h.
#include <bobo/storage.h>

#include "EpisodeDownload.h"

namespace media::podcast::cache {
using bobo::svc::Result;
using Digest = std::array<uint8_t, 32>;
constexpr uint32_t kFileLimit = 32u << 20, kTotalLimit = 128u << 20;
constexpr size_t kChunk = 8192;
struct Job {
  const std::string& account;
  uint32_t generation;
  const std::atomic<bool>& cancelled;
  uint32_t started;
  Result check(bool identity = false) const;
};
// One admitted filesystem scope, acquired without waiting. Destruct all HalFiles before release.
class CardUse {
 public:
  CardUse();
  ~CardUse();
  CardUse(const CardUse&) = delete;
  Result result;
};

struct Receipt {
  Digest binding{}, hash{};
  uint32_t bytes = 0, slot = 0;
};
struct Index {
  int key = -1;          // matching NVS key, else first unused key
  unsigned reserved = 0; // physical slots pinned by all accounts, including absent cards
  uint32_t committedBytes = 0; // trusted total across cards/accounts (no refund from deleting a card file)
  bool found = false;
  Receipt receipt{};
};
Result lookup(const Job& job, const std::string& id, Index& index);
// Verify a committed slot, never a temp. Pass scratch of at least kChunk bytes.
Result verify(const Job& job, const Index& index, uint8_t* scratch, bobo::storage::File* opened, VerifiedEpisode& out);

class Candidate {
 public:
  Candidate() = default;
  Candidate(const Candidate&) = delete;
  ~Candidate();
  Result begin(const Job& job, const Index& index, uint32_t bytes);
  Result append(const uint8_t* p, size_t n);
  Result publish(const Job& job, const Index& index, const Digest& digest, uint8_t* scratch);
 private:
  bobo::storage::File file_;
  char temp_[64]{}, final_[64]{};
  uint32_t size_ = 0, written_ = 0, slot_ = 0;
  bool created_ = false;
};
}  // namespace media::podcast::cache
