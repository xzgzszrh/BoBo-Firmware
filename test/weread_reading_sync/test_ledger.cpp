#include <cassert>
#include <iostream>

#include "src/activities/weread/WeReadReadingLedger.h"
using namespace WeReadReadingSync;
int main() {
  ReadingClock clock;
  clock.reset(0);
  assert(clock.tick(0, true, false) == 0);
  assert(clock.tick(1000, true, false) == 1);
  assert(clock.tick(2000, false, false) == 0);
  assert(clock.tick(100000, true, false) == 0);
  assert(clock.tick(101000, true, false) == 1);
  assert(clock.tick(700000, true, false) == 299);
  assert(clock.tick(800000, true, false) == 0);
  clock.tick(800000, true, true);
  assert(clock.tick(801000, true, false) == 1);
  clock.reset(UINT32_MAX - 1000);
  clock.tick(UINT32_MAX - 1000, true, false);
  assert(clock.tick(999, true, false) == 2);
  Ledger record;
  record.seconds = 100;
  record.positionSequence = 4;
  record.flightSeconds = 20;
  record.inFlight = 1;
  record.checksum = checksum(record);
  assert(valid(record));
  record.seconds++;
  assert(!valid(record));
  record.checksum = checksum(record);
  assert(valid(record));
  acknowledge(record, 20, 3);
  assert(record.acknowledgedSeconds == 20 && record.acknowledgedPosition == 3 && pending(record));
  acknowledge(record, 81, 4);
  assert(!pending(record));
  record.checksum = checksum(record);
  assert(valid(record));
  Ledger delayed;
  delayed.seconds = 90;
  delayed.positionSequence = 3;
  delayed.inFlight = 1;
  delayed.flightSeconds = 15;
  delayed.flightPositionSequence = 1;
  delayed.flightAt = 100;
  delayed.flightBaseline = 20;
  assert(uploadable(delayed, false));
  acknowledgePosition(delayed, 2);
  assert(delayed.acknowledgedSeconds == 0 && delayed.flightSeconds == 15 && delayed.inFlight == 1);
  assert(delayed.flightAt == 100 && delayed.flightBaseline == 20 && pendingPosition(delayed));
  acknowledgePosition(delayed, 3);
  assert(!uploadable(delayed, false) && pending(delayed));
  assert(uploadable(delayed, true));
  delayed.checksum = checksum(delayed);
  assert(valid(delayed));
  std::cout << "Reading clock, durable record validation, and acknowledgement passed\n";
}
