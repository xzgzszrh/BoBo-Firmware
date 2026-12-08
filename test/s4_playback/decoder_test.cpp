#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

#include "audio/LocalDecoder.h"
using namespace bobo::audio::playback;
struct Memory : Reader {
  std::vector<uint8_t> bytes;
  bool readAt(uint64_t p, void* dst, size_t n) override {
    if (p > bytes.size() || n > bytes.size() - p) return false;
    memcpy(dst, bytes.data() + p, n);
    return true;
  }
};
int main(int argc, char** argv) {
  assert(argc == 2);
  // Synthetic 731 Hz tone, generated with ffmpeg -f lavfi -i
  // sine=frequency=731:sample_rate=22050:duration=3.2 -map_metadata -1 -c:a libmp3lame -q:a 8 tone.mp3
  std::ifstream f(argv[1], std::ios::binary);
  Memory mp;
  mp.bytes.assign(std::istreambuf_iterator<char>(f), {});
  LocalDecoder all;
  assert(formatOf("a.MP3") == Format::Mp3 && formatOf("a.mp3?") == Format::Unsupported);
  assert(all.open(mp, mp.bytes.size(), Format::Mp3, 0) == Result::Ok && all.rate() == 22050);
  int16_t out[257];
  size_t n = 0;
  std::vector<int16_t> full;
  do {
    assert(all.read(out, 257, n) == Result::Ok);
    full.insert(full.end(), out, out + n);
  } while (n);
  assert(full.size() > 22050 * 3 && *std::max_element(full.begin(), full.end()) > 1000);
  auto a = all.anchorAt(2200);
  assert(a.byte && a.frame);
  LocalDecoder restart;
  assert(restart.open(mp, mp.bytes.size(), Format::Mp3, 2200, a) == Result::Ok);
  size_t j = 22050 * 2200 / 1000;
  do {
    assert(restart.read(out, 257, n) == Result::Ok);
    assert(j + n <= full.size() && std::equal(out, out + n, full.begin() + j));
    j += n;
  } while (n);
  assert(j == full.size());  // VBR resume reproduces the same PCM, not just a similar byte offset
  Memory wav;
  const uint8_t wave[] = {'R', 'I', 'F', 'F', 44, 0, 0,    0,    'W',  'A',  'V',  'E',  'f',  'm',  't',  ' ', 16, 0,
                          0,   0,   1,   0,   2,  0, 0x80, 0x3e, 0,    0,    0,    0xfa, 0,    0,    4,    0,   16, 0,
                          'd', 'a', 't', 'a', 8,  0, 0,    0,    0x00, 0x80, 0x00, 0x40, 0xff, 0x7f, 0x01, 0x00};
  wav.bytes.assign(wave, wave + sizeof(wave));
  LocalDecoder w;
  assert(w.open(wav, wav.bytes.size(), Format::Wave, 0) == Result::Ok && w.rate() == 16000);
  assert(w.read(out, 257, n) == Result::Ok && n == 2 && out[0] == -8192 && out[1] == 16384);
  assert(w.read(out, 257, n) == Result::Ok && !n);
  for (size_t cut = 0; cut < sizeof(wave); ++cut) {
    LocalDecoder bad;
    assert(bad.open(wav, cut, Format::Wave, 0) != Result::Ok);
  }
  wav.bytes[24] = 0;
  wav.bytes[25] = 0;
  LocalDecoder zeroRate;
  assert(zeroRate.open(wav, wav.bytes.size(), Format::Wave, 0) != Result::Ok);
  printf("PASS decoded PCM WAV + %zu real VBR MP3 samples; byte-exact checkpoint resume; truncation rejected\n",
         full.size());
}
