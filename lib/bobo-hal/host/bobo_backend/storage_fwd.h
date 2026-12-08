// bobo-hal host backend: bobo::storage::File is the test's HalFile (its stub, or lib/hal's real header).
#pragma once

class HalFile;

namespace bobo::storage {
using File = ::HalFile;
}  // namespace bobo::storage
