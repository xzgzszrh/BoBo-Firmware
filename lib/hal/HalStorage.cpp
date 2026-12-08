#include "HalStorage.h"

#include <FS.h>  // need to be included before SdFat.h for compatibility with FS.h's File class
#include <Logging.h>
#include <SDCardManager.h>
#include <bobo/mem.h>
#if FREEINK_CAP_USB_MSC
#include <UsbMassStorage.h>
#endif

#include <atomic>
#include <cassert>
#include <bobo/os.h>

#define SDCard SDCardManager::getInstance()

namespace {
#if FREEINK_CAP_USB_MSC
freeink::UsbMassStorage usbMassStorage;
#endif
// HalStorage::changeCount(): counted file changes since boot.
std::atomic<uint32_t> s_changes{0};
std::atomic<HalStorage::ChangeFilter> s_changeFilter{nullptr};
// Tasks inside StorageLock's constructor (taking or waiting for the lock).
std::atomic<int> s_lockWaiters{0};

bool counted(const char* path) {
  const HalStorage::ChangeFilter filter = s_changeFilter.load(std::memory_order_relaxed);
  return path == nullptr || filter == nullptr || filter(path);
}
void bumpChange() { s_changes.fetch_add(1, std::memory_order_relaxed); }
}  // namespace

uint32_t HalStorage::changeCount() { return s_changes.load(std::memory_order_relaxed); }
void HalStorage::setChangeFilter(const ChangeFilter filter) { s_changeFilter.store(filter, std::memory_order_relaxed); }

HalStorage HalStorage::instance;

HalStorage::HalStorage() {
  // Recursive so the same task can re-enter StorageLock without self-deadlock.
  // openFileForRead/Write take the lock and then assign to a HalFile&
  // out-param; if that out-param already held an Impl, its destructor takes
  // the lock again to close the prior FsFile under serialization (see
  // HalFile::Impl::~Impl below). Priority inheritance still applies to
  // recursive mutexes.
  storageMutex = bobo::os::rmutex_create();
  assert(storageMutex != nullptr);
}

// begin() and ready() are only called from setup, no need to acquire mutex for them

bool HalStorage::begin() { return SDCard.begin(); }

bool HalStorage::ready() const { return SDCard.ready(); }

// For the rest of the methods, we acquire the mutex to ensure thread safety

class HalStorage::StorageLock {
 public:
  StorageLock() {
    s_lockWaiters.fetch_add(1, std::memory_order_relaxed);
    bobo::os::rmutex_lock(HalStorage::getInstance().storageMutex);
    s_lockWaiters.fetch_sub(1, std::memory_order_relaxed);
  }
  ~StorageLock() {
    const bobo::os::RecursiveMutexHandle mutex = HalStorage::getInstance().storageMutex;
    bobo::os::rmutex_unlock(mutex);
    // FreeRTOS mutexes are not FIFO-fair: a task looping over the card (a download,
    // an unzip, EPD_STRESS) re-takes the lock before an equal-priority waiter on its
    // core runs, so a UI read waited out the whole loop (measured: an 18.7 s page
    // turn, a 118 s loop stall). Once the lock is free and someone waits, let them in.
    if (s_lockWaiters.load(std::memory_order_relaxed) > 0 && bobo::os::rmutex_holder(mutex) == nullptr) bobo::os::yield();
  }
};

void HalStorage::prepareForDeepSleep() {
  StorageLock lock;
  SDCard.shutdown();
}

// USB Drive hands the host the card as a raw block device: the SDMMC driver's, or SdFat's
// SPI card, which is one only with USE_BLOCK_DEVICE_INTERFACE (SDCardManager's build hook
// sets it with FREEINK_CAP_USB_MSC). On SPI, SDCardManager::detachFilesystemForRawAccess()
// drops the volume and keeps the card session; begin() remounts it.
#if FREEINK_CAP_USB_MSC && !FREEINK_SD_SDMMC && !USE_BLOCK_DEVICE_INTERFACE && !HAS_SDIO_CLASS
#error "USB Drive needs a raw SD block device: SDMMC, or SdFat with USE_BLOCK_DEVICE_INTERFACE=1"
#endif

bool HalStorage::beginUsbDrive() {
#if FREEINK_CAP_USB_MSC
  StorageLock lock;
  auto* const blockDevice = SDCard.detachFilesystemForRawAccess();
  if (!blockDevice) {
    LOG_ERR("USB", "USB Drive requires a mounted SD filesystem");
    return false;
  }

  if (!usbMassStorage.begin(blockDevice)) {
    LOG_ERR("USB", "USB Drive MSC initialization failed");
    if (!SDCard.begin()) {
      LOG_ERR("USB", "Unable to remount SD card after USB Drive startup failure");
    }
    return false;
  }
  return true;
#else
  return false;
#endif
}

bool HalStorage::disconnectUsbDriveHost() {
#if FREEINK_CAP_USB_MSC
  StorageLock lock;
  return usbMassStorage.disconnectHost();
#else
  return false;
#endif
}

bool HalStorage::usbDriveHostSuspended() const {
#if FREEINK_CAP_USB_MSC
  StorageLock lock;
  return usbMassStorage.hostSuspended();
#else
  return false;
#endif
}

void HalStorage::endUsbDrive() {
#if FREEINK_CAP_USB_MSC
  StorageLock lock;
  usbMassStorage.end();
  bumpChange();  // the host may have changed anything
#endif
}

UsbDriveState HalStorage::usbDriveState() const {
#if FREEINK_CAP_USB_MSC
  StorageLock lock;
  switch (usbMassStorage.state()) {
    case freeink::UsbMassStorageState::WaitingForHost:
      return UsbDriveState::WaitingForHost;
    case freeink::UsbMassStorageState::Connected:
    case freeink::UsbMassStorageState::Accessed:
      return UsbDriveState::Connected;
    case freeink::UsbMassStorageState::Ejected:
      return UsbDriveState::Ejected;
    case freeink::UsbMassStorageState::Disconnected:
      return UsbDriveState::Disconnected;
    case freeink::UsbMassStorageState::IoError:
      return UsbDriveState::IoError;
    case freeink::UsbMassStorageState::Idle:
      break;
  }
#endif
  return UsbDriveState::Unsupported;
}

#define HAL_STORAGE_WRAPPED_CALL(method, ...) \
  HalStorage::StorageLock lock;               \
  return SDCard.method(__VA_ARGS__);

// A mutating call, counted (changeCount()) once it has completed and still under the
// lock, so a reader that took the count first can never cache the state before it.
#define HAL_STORAGE_CHANGE_CALL(counts, method, ...) \
  HalStorage::StorageLock lock;                      \
  const auto result = SDCard.method(__VA_ARGS__);    \
  if (counts) bumpChange();                          \
  return result;

std::vector<String> HalStorage::listFiles(const char* path, int maxFiles) {
  HAL_STORAGE_WRAPPED_CALL(listFiles, path, maxFiles);
}

String HalStorage::readFile(const char* path) { HAL_STORAGE_WRAPPED_CALL(readFile, path); }

bool HalStorage::readFileToStream(const char* path, Print& out, size_t chunkSize) {
  HAL_STORAGE_WRAPPED_CALL(readFileToStream, path, out, chunkSize);
}

size_t HalStorage::readFileToBuffer(const char* path, char* buffer, size_t bufferSize, size_t maxBytes) {
  HAL_STORAGE_WRAPPED_CALL(readFileToBuffer, path, buffer, bufferSize, maxBytes);
}

// Composed of already-locked HalStorage/HalFile operations; needs no
// StorageLock of its own.
bool HalStorage::readFileToString(const char* moduleName, const std::string& path, size_t cap, std::string& out) {
  out.clear();
  HalFile file;
  if (!openFileForRead(moduleName, path, file)) return false;
  if (file.isDirectory()) return false;
  const size_t size = file.fileSize();
  if (size == 0 || size > cap) return false;
  // string growth is a bare allocation under -fno-exceptions; probe first so
  // a large file on a fragmented heap fails soft instead of abort()ing.
  if (bobo::mem::largest_free_block(bobo::mem::Byte) < size + 512) {
    LOG_ERR(moduleName, "readFileToString OOM: %u bytes for %s", static_cast<unsigned>(size), path.c_str());
    return false;
  }
  out.resize(size);
  return file.read(out.data(), size) == static_cast<int>(size);
}

bool HalStorage::writeFile(const char* path, const String& content) {
  HAL_STORAGE_CHANGE_CALL(counted(path), writeFile, path, content);
}

bool HalStorage::ensureDirectoryExists(const char* path) { HAL_STORAGE_WRAPPED_CALL(ensureDirectoryExists, path); }

uint64_t HalStorage::freeBytes() {
  StorageLock lock;
  const uint64_t total = SDCard.sdTotalBytes();
  const uint64_t used = SDCard.sdUsedBytes();
  return total > used && used != 0 ? total - used : 0;
}

class HalFile::Impl {
 public:
  Impl(FsFile&& fsFile) : file(std::move(fsFile)) {}
  // SdFat is not thread-safe; FsFile::close() touches SD/SPI and must run
  // under StorageLock or it races SdSpiCard::m_spiActive across tasks and
  // trips FreeRTOS's xTaskPriorityDisinherit assert. The FsFile member
  // destructor (DESTRUCTOR_CLOSES_FILE=1) will close() again after the lock
  // releases, but close() on an already-closed FsFile is a no-op. See SdFat
  // issue #518 and the HAL note in CLAUDE.md.
  ~Impl() {
    HalStorage::StorageLock lock;
    const bool wasOpen = file.isOpen();
    file.close();
    if (counts && wasOpen) bumpChange();  // the close wrote the size
  }
  FsFile file;
  bool counts = false;  // opened for writing a file changeCount() counts
};

HalFile::HalFile() = default;
HalFile::HalFile(std::unique_ptr<Impl> impl) : impl(std::move(impl)) {}
HalFile::~HalFile() = default;
HalFile::HalFile(HalFile&&) = default;
HalFile& HalFile::operator=(HalFile&&) = default;

HalFile HalStorage::open(const char* path, const oflag_t oflag) {
  StorageLock lock;  // ensure thread safety for the duration of this function
  HalFile file(std::make_unique<HalFile::Impl>(SDCard.open(path, oflag)));
  if (oflag & (O_WRONLY | O_RDWR)) {  // may create or truncate; its writes count too
    file.impl->counts = counted(path);
    if (file.impl->counts) bumpChange();
  }
  return file;
}

bool HalStorage::mkdir(const char* path, const bool pFlag) { HAL_STORAGE_WRAPPED_CALL(mkdir, path, pFlag); }

bool HalStorage::exists(const char* path) { HAL_STORAGE_WRAPPED_CALL(exists, path); }

bool HalStorage::remove(const char* path) { HAL_STORAGE_CHANGE_CALL(counted(path), remove, path); }
bool HalStorage::rename(const char* oldPath, const char* newPath) {
  HAL_STORAGE_CHANGE_CALL(counted(oldPath) || counted(newPath), rename, oldPath, newPath);
}

bool HalStorage::replaceFile(const char* tmpPath, const char* path) {
  HAL_STORAGE_CHANGE_CALL(counted(tmpPath) || counted(path), replaceFile, tmpPath, path);
}

bool HalStorage::rmdir(const char* path) { HAL_STORAGE_CHANGE_CALL(counted(path), rmdir, path); }

bool HalStorage::openFileForRead(const char* moduleName, const char* path, HalFile& file) {
  StorageLock lock;  // ensure thread safety for the duration of this function
  FsFile fsFile;
  bool ok = SDCard.openFileForRead(moduleName, path, fsFile);
  file = HalFile(std::make_unique<HalFile::Impl>(std::move(fsFile)));
  return ok;
}

bool HalStorage::openFileForRead(const char* moduleName, const std::string& path, HalFile& file) {
  return openFileForRead(moduleName, path.c_str(), file);
}

bool HalStorage::openFileForRead(const char* moduleName, const String& path, HalFile& file) {
  return openFileForRead(moduleName, path.c_str(), file);
}

bool HalStorage::openFileForWrite(const char* moduleName, const char* path, HalFile& file) {
  StorageLock lock;  // ensure thread safety for the duration of this function
  FsFile fsFile;
  bool ok = SDCard.openFileForWrite(moduleName, path, fsFile);
  file = HalFile(std::make_unique<HalFile::Impl>(std::move(fsFile)));
  file.impl->counts = counted(path);  // created or truncated; its writes count too
  if (ok && file.impl->counts) bumpChange();
  return ok;
}

bool HalStorage::openFileForWrite(const char* moduleName, const std::string& path, HalFile& file) {
  return openFileForWrite(moduleName, path.c_str(), file);
}

bool HalStorage::openFileForWrite(const char* moduleName, const String& path, HalFile& file) {
  return openFileForWrite(moduleName, path.c_str(), file);
}

// A removed folder takes its files with it, and the filter is only asked about the folder: always counted.
bool HalStorage::removeDir(const char* path) { HAL_STORAGE_CHANGE_CALL(true, removeDir, path); }

uint32_t HalStorage::cardSectors() {
#if USE_BLOCK_DEVICE_INTERFACE || HAS_SDIO_CLASS
  StorageLock lock;
  FsBlockDeviceInterface* dev = SDCard.rawBlockDevice();
  return dev ? static_cast<uint32_t>(dev->sectorCount()) : 0;
#else
  return 0;
#endif
}

bool HalStorage::format(const uint32_t expectSectors, Print* progress, uint32_t* sectors) {
  if (sectors) *sectors = 0;
#if USE_BLOCK_DEVICE_INTERFACE || HAS_SDIO_CLASS
  StorageLock lock;
  FsBlockDeviceInterface* dev = SDCard.detachFilesystemForRawAccess();
  if (!dev) dev = SDCard.rawBlockDevice();  // a card that would not mount
  const uint32_t count = dev ? static_cast<uint32_t>(dev->sectorCount()) : 0;
  if (sectors) *sectors = count;
  bool ok = count > 0 && (!expectSectors || count == expectSectors);
  if (ok) {
    uint8_t buffer[512];
    FsFormatter formatter;
    ok = formatter.format(dev, buffer, progress);
  }
  SDCard.begin();  // mounted again: formatted, or as it was
  bumpChange();
  return ok && SDCard.ready();
#else
  (void)expectSectors;
  (void)progress;
  return false;
#endif
}

// HalFile implementation
// Allow doing file operations while ensuring thread safety via HalStorage's mutex.
// Please keep the list below in sync with the HalFile.h header

#define HAL_FILE_WRAPPED_CALL(method, ...) \
  HalStorage::StorageLock lock;            \
  assert(impl != nullptr);                 \
  return impl->file.method(__VA_ARGS__);

#define HAL_FILE_FORWARD_CALL(method, ...) \
  assert(impl != nullptr);                 \
  return impl->file.method(__VA_ARGS__);

// A mutating call on a handle, counted like HAL_STORAGE_CHANGE_CALL.
#define HAL_FILE_CHANGE_CALL(method, ...)             \
  HalStorage::StorageLock lock;                       \
  assert(impl != nullptr);                            \
  const auto result = impl->file.method(__VA_ARGS__); \
  if (impl->counts) bumpChange();                     \
  return result;

void HalFile::flush() { HAL_FILE_WRAPPED_CALL(flush, ); }
size_t HalFile::getName(char* name, size_t len) { HAL_FILE_WRAPPED_CALL(getName, name, len); }
size_t HalFile::size() { HAL_FILE_FORWARD_CALL(size, ); }              // already thread-safe, no need to wrap
size_t HalFile::fileSize() { HAL_FILE_FORWARD_CALL(fileSize, ); }      // already thread-safe, no need to wrap
uint64_t HalFile::fileSize64() { HAL_FILE_FORWARD_CALL(fileSize, ); }  // already thread-safe, no need to wrap
uint32_t HalFile::modificationTime() {
  HalStorage::StorageLock lock;
  uint16_t date = 0;
  uint16_t time = 0;
  if (!impl || !impl->file.getModifyDateTime(&date, &time) || date == 0) return 0;
  return (static_cast<uint32_t>(date) << 16) | time;
}
bool HalFile::seek(size_t pos) { HAL_FILE_WRAPPED_CALL(seekSet, pos); }
bool HalFile::seek64(uint64_t pos) { HAL_FILE_WRAPPED_CALL(seekSet, pos); }
bool HalFile::seekCur(int64_t offset) { HAL_FILE_WRAPPED_CALL(seekCur, offset); }
bool HalFile::seekSet(size_t offset) { HAL_FILE_WRAPPED_CALL(seekSet, offset); }
bool HalFile::truncate(const uint64_t length) { HAL_FILE_CHANGE_CALL(truncate, length); }
int HalFile::available() const { HAL_FILE_WRAPPED_CALL(available, ); }
size_t HalFile::position() const { HAL_FILE_WRAPPED_CALL(position, ); }
int HalFile::read(void* buf, size_t count) { HAL_FILE_WRAPPED_CALL(read, buf, count); }
int HalFile::read() { HAL_FILE_WRAPPED_CALL(read, ); }
size_t HalFile::write(const uint8_t* buf, size_t count) { HAL_FILE_CHANGE_CALL(write, buf, count); }
size_t HalFile::write(const void* buf, size_t count) { HAL_FILE_CHANGE_CALL(write, buf, count); }
size_t HalFile::write(uint8_t b) { HAL_FILE_CHANGE_CALL(write, b); }
bool HalFile::rename(const char* newPath) {
  HalStorage::StorageLock lock;
  assert(impl != nullptr);
  impl->counts = impl->counts || counted(newPath);
  const bool ok = impl->file.rename(newPath);
  if (impl->counts) bumpChange();
  return ok;
}
bool HalFile::isDirectory() const { HAL_FILE_FORWARD_CALL(isDirectory, ); }  // already thread-safe, no need to wrap
void HalFile::rewindDirectory() { HAL_FILE_WRAPPED_CALL(rewindDirectory, ); }
bool HalFile::close() { HAL_FILE_CHANGE_CALL(close, ); }  // a written file's size lands at close
HalFile HalFile::openNextFile() {
  HalStorage::StorageLock lock;
  assert(impl != nullptr);
  return HalFile(std::make_unique<Impl>(impl->file.openNextFile()));
}
bool HalFile::isOpen() const { return impl != nullptr && impl->file.isOpen(); }  // already thread-safe, no need to wrap
HalFile::operator bool() const { return isOpen(); }
