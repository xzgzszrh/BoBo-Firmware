// bobo-hal host backend: <bobo/net.h> types for PC unit tests. Two modes, chosen by what the test has:
//   bridge  the test has a <NetworkStartup.h> on its include path - the firmware's real src/NetworkStartup.h
//           (test/bobo_net_host compiles the real NetworkStartup.cpp with -DSIMULATOR) or a test's own stand-in
//           (s4_episode_download, s4_focus, agent_glue ...). Then the types ARE that header's, exactly as on the
//           ESP32 (Lease = NetworkStartup::WifiLease ...), and <bobo_backend/net.h> forwards every function to it.
//           A stand-in only defines what its code under test uses: the classes are declared here too (a stand-in
//           may define them as struct), and ConnectResult with the firmware's underlying type.
//   own     no <NetworkStartup.h>: the classes are declared here and defined weakly in bobo_hal_host.cpp (a link
//           that is always up; leases, transfers and jobs only counted in bobo::net::host); a test that fakes the
//           network defines the members it needs itself.
// BOBO_NET_HOST_OWN forces the own mode (lib/bobo-hal/host/bobo_hal_host_net.cpp, the weak defaults of the own
// mode; a test links that file only when it uses the own mode).
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#if !defined(BOBO_NET_HOST_OWN) && __has_include(<NetworkStartup.h>)
#define BOBO_NET_HOST_BRIDGE 1
#include <NetworkStartup.h>

namespace NetworkStartup {
enum class ConnectResult : uint8_t;
class WifiLease;
class Transfer;
class JobSlot;
class Exclusive;
}  // namespace NetworkStartup

namespace bobo::net {
using ConnectResult = ::NetworkStartup::ConnectResult;
using Lease = ::NetworkStartup::WifiLease;
using Transfer = ::NetworkStartup::Transfer;
using JobSlot = ::NetworkStartup::JobSlot;
using Exclusive = ::NetworkStartup::Exclusive;
}  // namespace bobo::net

#else
#define BOBO_NET_HOST_BRIDGE 0

namespace bobo::net {

enum class ConnectResult : uint8_t { Connected, Connecting, Started, Backoff, Unavailable, Failed };

class Lease {
 public:
  explicit Lease(bool hold = true, bool user = false);
  ~Lease();
  Lease(const Lease&) = delete;
  Lease& operator=(const Lease&) = delete;
  void hold();
  void release();
  bool held() const { return held_; }
  ConnectResult connect();
  bool wait(uint32_t timeoutMs, const std::atomic<bool>* cancelled = nullptr);

 private:
  bool held_ = false;
  bool user_ = false;
};

class Transfer {
 public:
  Transfer();
  ~Transfer();
  Transfer(const Transfer&) = delete;
  Transfer& operator=(const Transfer&) = delete;
};

class JobSlot {
 public:
  explicit JobSlot(uint32_t waitMs, const std::atomic<bool>* cancelled = nullptr);
  ~JobSlot();
  JobSlot(const JobSlot&) = delete;
  JobSlot& operator=(const JobSlot&) = delete;
  bool held() const { return held_; }

 private:
  bool held_ = false;
};

class Exclusive {
 public:
  explicit Exclusive(const std::atomic<bool>* cancelled = nullptr);
  ~Exclusive();
  Exclusive(const Exclusive&) = delete;
  Exclusive& operator=(const Exclusive&) = delete;
};

// What the weak defaults count (tests read and reset them).
namespace host {
extern std::atomic<int> leases;     // leases held now
extern std::atomic<int> transfers;  // transfers running now
extern std::atomic<bool> link;      // online() / connect() / wait(): the link is up (default true)
}  // namespace host

}  // namespace bobo::net

#endif
