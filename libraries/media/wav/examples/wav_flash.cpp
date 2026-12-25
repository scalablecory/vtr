// A doorbell: its chime lies in the flash memory of a small board, as a WAV file, and goes
// to the loudspeaker in blocks. No files, no operating system and no heap.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <expected>
#include <span>
#include <vtr/wav/input.hpp>

namespace wav = vtr::wav;

// guide: flash
// The flash chip, read by address.
class flash {
public:
  explicit flash(std::span<const unsigned char> all) : left_(all) {}
  // Fills the start of `room` with what comes next, and says how much; 0 at the end.
  std::expected<std::size_t, wav::file_error> read(std::span<std::byte> room) {
    const auto count = std::min(room.size(), left_.size());
    std::ranges::copy(std::as_bytes(left_.first(count)), room.begin());
    left_ = left_.subspan(count);
    return count;
  }

private:
  std::span<const unsigned char> left_;
};
// guide: end

// Eight samples of 8 bits, 8000 a second: the shortest chime there is.
constexpr unsigned char chime[]{'R', 'I', 'F',  'F',  44, 0,   0,   0,   'W', 'A', 'V', 'E',  'f',
                                'm', 't', ' ',  16,   0,  0,   0,   1,   0,   1,   0,   0x40, 0x1f,
                                0,   0,   0x40, 0x1f, 0,  0,   1,   0,   8,   0,   'd', 'a',  't',
                                'a', 8,   0,    0,    0,  128, 192, 255, 192, 128, 64,  0,    64};

int main() {
  // guide: play
  auto bell = wav::input<flash>::open(flash(chime));
  if (!bell) {
    std::printf("%s\n", describe(bell.error()));
    return 1;
  }
  std::array<float, 3> room; // for the loudspeaker; a real one takes some hundred
  const auto end = bell->each_block(room, [](std::span<const float> block) {
    for (const float sample : block)
      std::printf("%6.2f", double(sample));
    std::puts("");
  });
  // guide: end
  return end ? 0 : 1;
}
