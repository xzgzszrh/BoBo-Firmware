#pragma once

#include "PodcastLibrary.h"

namespace media::podcast {
struct Request {
  std::string id;
  unsigned offset = 0;
  uint32_t generation = 0;
  bool refresh = false, edit = false;
  uint32_t absolute = 0;
};
enum class Status { Ok, NoCatalog, NotFound, Guest, StateError, Full, Changed, Busy };
struct Reply {
  Page page;
  Status status = Status::Busy;
  uint32_t generation = 0;
};
class Session;
Session* openSession();
// One UI owner, one request at a time; poll before submitting another request.
bool submit(Session& session, Request request);
bool poll(Session& session, Reply& out);
// Fence private card I/O for activity replacement / USB / sleep. A pending public
// load has its own system SD fence and never holds a pointer to the Activity.
void closeSession(Session* session);
}  // namespace media::podcast
