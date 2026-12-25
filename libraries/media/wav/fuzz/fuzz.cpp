// The header reader, fed in two pieces, and the sound read block by block from the same
// bytes; what was read is written again and read again.
#include <cmath>
#include <vtr/wav/bytes.hpp>
#include <vtr/wav/wav.hpp>

namespace wav = vtr::wav;

namespace {
void must(bool held) {
  if (!held)
    __builtin_trap();
}

void read_header(std::span<const std::byte> bytes) {
  const auto size = bytes.size();
  wav::reader r;
  const auto split = size ? std::to_integer<std::size_t>(bytes[0]) % size : 0;
  auto a = r.feed(bytes.first(split));
  std::size_t used = a ? *a : 0;
  if (a && !r.ready()) {
    auto b = r.feed(bytes.subspan(split));
    if (b)
      used = split + *b;
  }
  (void)r.finish();
  if (!r.ready())
    return;
  must(wav::validate(r.info()).has_value());
  if (r.open_ended())
    return;
  must(r.data_bytes() % r.info().frame_bytes() == 0);
  std::array<std::byte, 80> out{};
  (void)wav::write_header(r.info(), r.data_bytes() / r.info().frame_bytes(), out);
  if (r.data_bytes() <= size - used) {
    used += r.data_bytes();
    must(r.resume_after_data().has_value());
    (void)r.feed(bytes.subspan(used));
    (void)r.finish();
  }
}

void read_sound(std::span<const std::byte> bytes) {
  auto from = wav::input<wav::bytes_source>::open(wav::bytes_source(bytes));
  const auto whole = wav::from_bytes(bytes);
  must(from || !whole);
  if (!from)
    return;
  // Blocks of a size that the input chooses hold the same samples as the whole.
  std::vector<float> room(from->channels() * (1 + std::to_integer<std::size_t>(bytes.back())));
  std::vector<float> sound;
  const auto end = from->each_block(room, [&](std::span<const float> block) {
    must(!block.empty() && block.size() % from->channels() == 0);
    for (const float sample : block)
      must(std::isfinite(sample));
    sound.insert(sound.end(), block.begin(), block.end());
  });
  must(from->frames_read() * from->channels() == sound.size());
  must(sound.size() <= bytes.size());
  must(end.has_value() == whole.has_value());
  if (!whole)
    return;
  must(whole->samples == sound);
  const auto again = wav::to_bytes(*whole);
  must(again.has_value());
  const auto same = wav::from_bytes(*again);
  must(same && same->samples == sound && same->form() == whole->form());
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const auto bytes = std::as_bytes(std::span(data, size));
  read_header(bytes);
  read_sound(bytes);
  return 0;
}
