#pragma once

namespace localmdns {
// All in-tree responder users share this exclusive, identity-checked lease.
// A failed acquisition never ends a responder owned by another activity.
bool acquireBobo(const void* owner);
int acquireAuth(const void* owner);
int checkAuth(const void* owner);
void release(const void* owner);
}  // namespace localmdns
