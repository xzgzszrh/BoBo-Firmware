#pragma once

class Activity;  // forward declaration

// RAII guard for the recursive rendering mutex. Nested UI helpers share the
// main task's input batch lock; the render task remains mutually exclusive.
class RenderLock {
  bool isLocked = false;

 public:
  enum class Mode { Blocking, Try };
  explicit RenderLock(Mode mode = Mode::Blocking);
  explicit RenderLock(Activity&);  // Activity argument retained for compatibility.
  RenderLock(const RenderLock&) = delete;
  RenderLock& operator=(const RenderLock&) = delete;
  ~RenderLock();
  bool ownsLock() const { return isLocked; }
  void unlock();
  static bool peek();
};
