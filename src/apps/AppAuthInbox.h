#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace apps {

// App-task owned. shutdown() may also run after that task has completely stopped.
// Construction is inert; open() allocates the bounded workspace on demand.
class AuthInbox final {
 public:
  AuthInbox();
  ~AuthInbox();
  AuthInbox(const AuthInbox&) = delete;
  AuthInbox& operator=(const AuthInbox&) = delete;

  int open(const char* expectedState, char* redirectUri, size_t cap);
  int poll(int handle, char* code, size_t cap);
  void close(int handle);
  void shutdown();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl;
  uint32_t nextHandle = 1;
};

}  // namespace apps
