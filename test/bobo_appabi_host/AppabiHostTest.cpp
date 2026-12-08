// bobo::appabi host backend (lib/bobo-hal/host/bobo_backend/appabi.h): the ELF header checks every backend makes
// before a loader trusts an image, the step form ElfAppActivity uses and the one-call form, on synthetic images.
//   sh test/bobo_appabi_host/run.sh
#include <bobo/appabi.h>

#include <cstdio>
#include <cstring>
#include <vector>

namespace {
int failures = 0, checks = 0;
#define CHECK(c)                                                    \
  do {                                                              \
    ++checks;                                                       \
    if (!(c)) {                                                     \
      ++failures;                                                   \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);      \
    }                                                               \
  } while (0)

void put16(std::vector<uint8_t>& b, size_t o, uint16_t v) {
  b[o] = static_cast<uint8_t>(v);
  b[o + 1] = static_cast<uint8_t>(v >> 8);
}
void put32(std::vector<uint8_t>& b, size_t o, uint32_t v) {
  for (int i = 0; i < 4; ++i) b[o + i] = static_cast<uint8_t>(v >> (8 * i));
}

// A minimal ET_DYN image: ELF header + 2 section headers (null + one PROGBITS of 16 bytes).
std::vector<uint8_t> image(uint16_t machine = 243, uint32_t flags = 0x2) {
  std::vector<uint8_t> b(52 + 16 + 2 * 40, 0);
  std::memcpy(b.data(), "\x7f" "ELF", 4);
  b[4] = 1;  // ELFCLASS32
  b[5] = 1;  // ELFDATA2LSB
  b[6] = 1;
  put16(b, 16, 3);  // ET_DYN
  put16(b, 18, machine);
  put32(b, 20, 1);
  put32(b, 32, 52 + 16);  // shoff
  put32(b, 36, flags);
  put16(b, 40, 52);
  put16(b, 46, 40);  // shentsize
  put16(b, 48, 2);   // shnum
  put16(b, 50, 0);   // shstrndx
  const size_t s1 = 52 + 16 + 40;
  put32(b, s1 + 4, 1);   // PROGBITS
  put32(b, s1 + 16, 52);  // offset
  put32(b, s1 + 20, 16);  // size
  return b;
}

int entryCalls = 0;
int fakeMain(int argc, char**) {
  ++entryCalls;
  return 40 + argc;
}

bobo::appabi::Verdict verdict(const std::vector<uint8_t>& b, char* why = nullptr) {
  char local[160];
  return bobo::appabi::check(b.data(), b.size(), why ? why : local, 160);
}
}  // namespace

int main() {
  using bobo::appabi::Verdict;
  char why[160];
  // --- check() ----------------------------------------------------------------------------------------------
  CHECK(verdict(image()) == Verdict::Ok);
  CHECK(verdict(image(94)) == Verdict::OtherDevice);       // an ESP32-S3 app on a RISC-V device
  CHECK(verdict(image(243, 0x0)) == Verdict::OtherDevice);  // soft-float
  {
    auto b = image();
    b[4] = 2;  // ELFCLASS64
    CHECK(verdict(b) == Verdict::OtherDevice);
  }
  {
    auto b = image();
    put16(b, 16, 2);  // ET_EXEC
    CHECK(verdict(b, why) == Verdict::Damaged && std::strstr(why, "shared object"));
  }
  {
    auto b = image();
    b.resize(52 + 16 + 40);  // section headers cut off
    CHECK(verdict(b, why) == Verdict::Damaged && std::strstr(why, "section headers"));
  }
  {
    auto b = image();
    put32(b, 52 + 16 + 40 + 20, 4096);  // section 1 larger than the file
    CHECK(verdict(b, why) == Verdict::Damaged && std::strstr(why, "section 1"));
  }
  {
    std::vector<uint8_t> b(10, 0);
    CHECK(verdict(b) == Verdict::Damaged);
  }
  // --- step form (ElfAppActivity: check, init, relocate, entry, regions, deinit) ------------------------------
  {
    auto b = image();
    bobo::appabi::Module m{};
    CHECK(bobo::appabi::init(&m) == 0);
    CHECK(bobo::appabi::relocate(&m, b.data()) != 0);  // no loader registered an entry: fails like a missing symbol
    bobo::appabi::deinit(&m);
    CHECK(bobo::appabi::host::liveModules() == 0);
    bobo::appabi::host::setNextEntry(&fakeMain);
    CHECK(bobo::appabi::init(&m) == 0 && bobo::appabi::relocate(&m, b.data()) == 0);
    CHECK(bobo::appabi::host::liveModules() == 1);
    char* argv[] = {nullptr};
    CHECK(bobo::appabi::entry(m)(2, argv) == 42 && entryCalls == 1);
    int regions = 0;
    bobo::appabi::regions(m, b.data(), [&regions](uint32_t, uint32_t, uint32_t) { ++regions; });
    CHECK(regions == 0);  // the host keeps no blocks
    bobo::appabi::deinit(&m);
    CHECK(bobo::appabi::host::liveModules() == 0 && bobo::appabi::entry(m) == nullptr);
  }
  // --- one-call form ------------------------------------------------------------------------------------------
  {
    const char* path = "appabi_host_test.elf";
    auto b = image();
    FILE* f = std::fopen(path, "wb");
    CHECK(f && std::fwrite(b.data(), 1, b.size(), f) == b.size());
    if (f) std::fclose(f);
    char err[120];
    CHECK(bobo::appabi::load("/nonexistent/app.elf", err, sizeof(err)) == nullptr && std::strstr(err, "cannot open"));
    CHECK(bobo::appabi::load(path, err, sizeof(err)) == nullptr && std::strstr(err, "relocation"));
    bobo::appabi::host::setNextEntry(&fakeMain);
    bobo::appabi::Module* m = bobo::appabi::load(path, err, sizeof(err));
    CHECK(m != nullptr);
    CHECK(bobo::appabi::symbol(m, "app_main") == reinterpret_cast<void*>(&fakeMain));
    CHECK(bobo::appabi::symbol(m, "other") == nullptr);
    bobo::appabi::unload(m);
    CHECK(bobo::appabi::host::liveModules() == 0);
    // an app for another chip is refused before any loader runs
    b = image(40, 0x05000400);
    f = std::fopen(path, "wb");
    if (f) {
      std::fwrite(b.data(), 1, b.size(), f);
      std::fclose(f);
    }
    bobo::appabi::host::setNextEntry(&fakeMain);
    CHECK(bobo::appabi::load(path, err, sizeof(err)) == nullptr && std::strstr(err, "e_machine 40"));
    bobo::appabi::host::setNextEntry(nullptr);
    std::remove(path);
  }
  // --- arch ids -------------------------------------------------------------------------------------------------
  static_assert(bobo::appabi::hostArch() == bobo::appabi::Arch::RiscV, "host stands in for the 4.7\"");
  CHECK(std::strcmp(bobo::appabi::archId(), "host") == 0);
  std::printf("bobo::appabi host: %d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
