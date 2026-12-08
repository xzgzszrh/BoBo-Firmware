// bobo-hal host backend: handles of <bobo/audio.h> on the PC - In / Out point at the test's loopback link, a Pipe
// at its control block (an in-memory byte ring).
#pragma once

namespace bobo::audio {

namespace host {
struct Link;
}  // namespace host

struct In {
  host::Link* handle = nullptr;
};
struct Out {
  host::Link* handle = nullptr;
};
struct PipeControl;
using Pipe = PipeControl*;

}  // namespace bobo::audio
