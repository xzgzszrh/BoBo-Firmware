#include "ReaderNavigation.h"

#include <bobo/storage.h>
#include <SdPaths.h>

namespace bobo::svc {
namespace {
constexpr char path[] = BOBO_SD_DATA_DIR "/reader-return.v1";
constexpr char tmp[] = BOBO_SD_DATA_DIR "/reader-return.tmp";

class SdTickets final : public ReaderTicketCard {
 public:
  Result save(const ReaderTicket& ticket) override {
    bobo::storage::File file;
    if (!bobo::storage::openFileForWrite("READER", tmp, file)) return Result::Io;
    const bool wrote = file.write(&ticket, sizeof(ticket)) == sizeof(ticket);
    if (!file.close() || !wrote || !bobo::storage::replaceFile(tmp, path)) {
      bobo::storage::remove(tmp);
      return Result::Io;
    }
    return Result::Ok;
  }
  Result take(ReaderTicket& ticket) override {
    ticket = {};
    if (!bobo::storage::ready()) return Result::Io;
    if (!bobo::storage::exists(path)) return Result::NotFound;
    bobo::storage::File file;
    ReaderTicket local;
    if (!bobo::storage::openFileForRead("READER", path, file)) return Result::Io;
    const bool ok = file.fileSize64() == sizeof(local) && file.read(&local, sizeof(local)) == sizeof(local);
    if (!file.close() || !bobo::storage::remove(path) || !ok) return Result::Io;
    ticket = local;
    return Result::Ok;
  }
};
ReaderTicketCard& ticketCard() {
  static SdTickets card;
  return card;
}
}  // namespace

ReaderNavigation::ReaderNavigation() : ReaderNavigation(ticketCard()) {}

ReaderNavigation& systemReader() {
  static ReaderNavigation navigation;
  return navigation;
}
}  // namespace bobo::svc
