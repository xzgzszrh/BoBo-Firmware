// test/bobo_net_host http: the TCP transport as a script. Each connect() takes the next Peer: the bytes it
// answers (whatever the request), optionally only the first `stallAfter` of them and then silence while the
// socket stays open (a stalled server), the chain it would present over TLS (root + host name), or a refusal.
#pragma once
#include <Client.h>

#include <algorithm>
#include <climits>
#include <deque>
#include <string>
#include <vector>

struct Peer {
  std::string reply;
  size_t stallAfter = SIZE_MAX;   // deliver this many bytes, then nothing (connection stays open)
  bool refuse = false;            // TCP connect fails
  std::string root = "ISRG Root X1";  // the trust anchor its chain ends in
  std::string certHost;           // the name in its certificate; empty = the host asked for
};

struct FakeNet {
  static std::deque<Peer>& peers() {
    static std::deque<Peer> p;
    return p;
  }
  static std::vector<std::string>& requests() {  // bytes the client wrote, one entry per connection
    static std::vector<std::string> r;
    return r;
  }
  static std::vector<std::string>& hosts() {
    static std::vector<std::string> h;
    return h;
  }
  static Peer& last() {
    static Peer p;
    return p;
  }
};

class WiFiClient : public Client {
 public:
  int connect(IPAddress, uint16_t) override { return 0; }
  int connect(const char* host, uint16_t) override {
    if (FakeNet::peers().empty()) return 0;
    Peer p = FakeNet::peers().front();
    FakeNet::peers().pop_front();
    FakeNet::hosts().push_back(host);
    FakeNet::last() = p;
    if (p.refuse) return 0;
    reply_ = p.reply;
    limit_ = std::min(p.stallAfter, reply_.size());
    pos_ = 0;
    open_ = true;
    FakeNet::requests().emplace_back();
    return 1;
  }
  size_t write(uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t* buf, size_t size) override {
    if (!open_) return 0;
    FakeNet::requests().back().append(reinterpret_cast<const char*>(buf), size);
    return size;
  }
  int available() override { return open_ ? static_cast<int>(limit_ - pos_) : 0; }
  int read() override { return available() > 0 ? static_cast<uint8_t>(reply_[pos_++]) : -1; }
  int read(uint8_t* buf, size_t size) override {
    const size_t n = std::min(size, static_cast<size_t>(available()));
    memcpy(buf, reply_.data() + pos_, n);
    pos_ += n;
    return n ? static_cast<int>(n) : -1;
  }
  int peek() override { return available() > 0 ? static_cast<uint8_t>(reply_[pos_]) : -1; }
  void flush() override {}
  void stop() override { open_ = false; }
  // A stalled peer keeps the socket open; a finished one closes after its last byte.
  uint8_t connected() override { return open_ && (pos_ < reply_.size()); }
  operator bool() override { return connected(); }
  void setConnectionTimeout(unsigned long) {}

 private:
  std::string reply_;
  size_t limit_ = 0;
  size_t pos_ = 0;
  bool open_ = false;
};
