#include <cassert>
#include <cstring>
#include <iostream>

#include "src/setup/SerialLineBuffer.h"
int main() {
  SerialLineBuffer input;
  for (char c : std::string("BOBO:{\"id\":1,")) assert(!input.feed(c));
  for (char c : std::string("\"cmd\":\"hello\"}")) assert(!input.feed(c));
  assert(!input.feed('\r'));
  assert(input.feed('\n'));
  assert(!strcmp(input.line(), "BOBO:{\"id\":1,\"cmd\":\"hello\"}"));
  input.clear();
  for (int i = 0; i < 2000; ++i) assert(!input.feed('x'));
  assert(!input.feed('\n'));
  for (char c : std::string("CMD:GO_HOME")) assert(!input.feed(c));
  assert(input.feed('\n'));
  assert(!strcmp(input.line(), "CMD:GO_HOME"));
  std::cout << "Fragmented setup lines and overflow recovery passed\n";
}
