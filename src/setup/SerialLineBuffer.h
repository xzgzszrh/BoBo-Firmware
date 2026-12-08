#pragma once
#include <cstddef>
#include <cstring>
class SerialLineBuffer {
 public:
  bool feed(char c) {
    if (c == '\r') return false;
    if (c == '\n') {
      if (discarding_) {
        clear();
        return false;
      }
      data_[used_] = 0;
      return used_ > 0;
    }
    if (discarding_) return false;
    if (used_ + 1 >= sizeof(data_)) {
      discarding_ = true;
      return false;
    }
    data_[used_++] = c;
    return false;
  }
  const char* line() const { return data_; }
  // Part of a line has arrived (the rest is still on its way).
  bool pending() const { return used_ > 0 && !discarding_; }
  void clear() {
    memset(data_, 0, sizeof(data_));
    used_ = 0;
    discarding_ = false;
  }

 private:
  char data_[1024] = {};
  size_t used_ = 0;
  bool discarding_ = false;
};
