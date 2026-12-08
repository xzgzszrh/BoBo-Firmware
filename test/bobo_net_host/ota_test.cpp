// test/bobo_net_host ota: bobo::ota's host model (lib/bobo-hal/host/bobo_hal_host.cpp) - the A/B rules both
// device backends implement (ESP-IDF app rollback; SiFli patched bootloader):
// one update flow for the cloud and the card, trial boot, automatic rollback, confirmRunning().
#include <bobo/ota.h>

#include <cassert>
#include <cstdio>
#include <string>

namespace ota = bobo::ota;
using ota::Slot;

namespace {

// The cloud OTA and the card update are the same calls: an image streamed in chunks.
ota::Error install(const std::string& image, size_t chunk = 4096, bool sizeKnown = true) {
  ota::Update u;
  ota::Error e = u.begin(sizeKnown ? image.size() : 0);
  if (e != ota::kOk) return e;
  assert(u.target() != ota::status().running);
  for (size_t off = 0; off < image.size(); off += chunk) {
    const size_t n = image.size() - off < chunk ? image.size() - off : chunk;
    if ((e = u.write(image.data() + off, n)) != ota::kOk) {
      u.abort();
      return e;
    }
  }
  return u.finish();
}

void healthyUpdate() {
  ota::host::factory();
  ota::Status s = ota::status();
  assert(s.running == Slot::A && s.state[0] == ota::kValid && !s.rolledBack);
  const std::string image(100000, 'v');
  assert(install(image) == ota::kOk);
  s = ota::status();
  assert(s.next == Slot::B && s.state[1] == ota::kNew && ota::host::slotBytes(Slot::B) == image.size());
  ota::reboot();
  s = ota::status();
  assert(s.running == Slot::B && s.state[1] == ota::kPending);  // on trial
  {
    ota::Update u;  // no second update while the new image is unconfirmed (ESP-IDF refuses too)
    assert(u.begin(10) == ota::kNotConfirmed);
  }
  assert(ota::confirmRunning() == ota::kOk && ota::status().state[1] == ota::kValid);
  assert(ota::confirmRunning() == ota::kOk);  // already valid: nothing written
  ota::reboot();
  s = ota::status();
  assert(s.running == Slot::B && !s.rolledBack);
  // The next update goes to A (two equal slots), size unknown up front.
  assert(install(std::string(70000, 'w'), 1000, false) == ota::kOk && ota::status().next == Slot::A);
  std::puts("PASS ota/healthy");
}

void crashRollsBack() {
  ota::host::factory();
  assert(install(std::string(5000, 'x')) == ota::kOk);
  ota::reboot();       // B boots on trial ...
  ota::host::reset();  // ... and crashes / the watchdog fires / power is cut before confirmRunning()
  ota::Status s = ota::status();
  assert(s.running == Slot::A && s.state[1] == ota::kInvalid && s.state[0] == ota::kValid && s.rolledBack);
  ota::host::reset();  // stays on A
  assert(ota::status().running == Slot::A);
  // The old image can update again at once; a finished update clears the rollback note.
  assert(install(std::string(6000, 'y')) == ota::kOk && !ota::status().rolledBack);
  std::puts("PASS ota/rollback");
}

void failures() {
  ota::host::factory();
  // A corrupt download (the cloud's SHA-256 is checked above this interface; the image check here): the slot stays
  // unbootable and the running image keeps booting.
  ota::host::failNextVerify();
  assert(install(std::string(3000, 'c')) == ota::kVerify);
  ota::Status s = ota::status();
  assert(s.next == Slot::A && s.state[1] == ota::kInvalid);
  ota::reboot();
  assert(ota::status().running == Slot::A);
  // Fewer bytes than announced: verify fails.
  {
    ota::Update u;
    assert(u.begin(1000) == ota::kOk && u.write("abc", 3) == ota::kOk && u.finish() == ota::kVerify);
  }
  // Too big for a slot; write/finish without begin; a second update while one is open; abort.
  ota::host::setCapacity(4096);
  {
    ota::Update u;
    assert(u.begin(4097) == ota::kTooBig);
    assert(u.write("x", 1) == ota::kSequence && u.finish() == ota::kSequence);
    assert(u.begin(0) == ota::kOk);
    ota::Update second;
    assert(second.begin(10) == ota::kBusy);
    assert(u.write(std::string(4097, 'z').data(), 4097) == ota::kTooBig);
    u.abort();
  }
  assert(ota::status().state[1] == ota::kInvalid && ota::status().next == Slot::A);
  // An Update that goes out of scope mid-way is abandoned like abort().
  {
    ota::Update u;
    assert(u.begin(10) == ota::kOk);
  }
  {
    ota::Update u;
    assert(u.begin(10) == ota::kOk);
    u.abort();
  }
  // rollback() needs a valid image in the other slot.
  assert(ota::rollback() == ota::kNoTarget);
  std::puts("PASS ota/failures");
}

void userRollback() {
  ota::host::factory();
  assert(install(std::string(2000, 'n')) == ota::kOk);
  ota::reboot();
  assert(ota::confirmRunning() == ota::kOk);  // B valid, A valid
  assert(ota::rollback() == ota::kOk && ota::status().next == Slot::A);
  ota::reboot();
  assert(ota::status().running == Slot::A && ota::status().state[1] == ota::kValid);
  assert(std::string(ota::errorName(ota::kNotConfirmed)) == "ESP_ERR_OTA_ROLLBACK_INVALID_STATE");
  std::puts("PASS ota/user-rollback");
}

}  // namespace

int main() {
  healthyUpdate();
  crashRollsBack();
  failures();
  userRollback();
  return 0;
}
