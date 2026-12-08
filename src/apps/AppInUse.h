#pragma once

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

namespace apps {
// Installed screens keep a reference while covered by a child as well. The Lua
// worker keeps its own until stop() has finished saving, even after leaving Home.
class AppInUse {
 public:
  explicit AppInUse(const std::string& id) : id_(id) {
    std::lock_guard<std::mutex> lock(mutex_);
    open_.push_back(this);
  }
  ~AppInUse() {
    std::lock_guard<std::mutex> lock(mutex_);
    open_.erase(std::find(open_.begin(), open_.end(), this));
  }
  AppInUse(const AppInUse&) = delete;
  AppInUse& operator=(const AppInUse&) = delete;

  static bool active(const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return contains(id);
  }
  // Recheck under the same lock used by launch. Never hold it across downloads.
  template <class Fn>
  static bool whileIdle(const std::string& id, Fn commit) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (contains(id)) return false;
    commit();
    return true;
  }

 private:
  static bool contains(const std::string& id) {
    return std::any_of(open_.begin(), open_.end(), [&](const AppInUse* use) { return use->id_ == id; });
  }
  std::string id_;
  inline static std::mutex mutex_;
  inline static std::vector<const AppInUse*> open_;
};
}  // namespace apps
