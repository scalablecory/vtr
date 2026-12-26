// A stranger's file, as the page's module takes it: any bytes under any knobs, and a browser that
// stops reading. A step that fails has a sentence. After `measure_loudest` nothing but the browser
// can make `save` fail, since the level was made to fit, and the result is a WAV file.
#include "memory_file.hpp"
#include <memory>
#include <vtr/audio_sample/convert.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  constexpr std::size_t before = 4;
  if (size < before || size > 65536)
    return 0;
  const wav_app::knobs how{.bass = data[1] / 255.0,
                           .treble = data[2] / 255.0,
                           .movement = static_cast<signed char>(data[0]) / 2 / 64.0};
  // A copy of the exact size, so that ASan sees a read beyond it.
  const std::size_t count = size - before;
  const auto file = std::make_unique<std::byte[]>(count);
  std::copy_n(reinterpret_cast<const std::byte*>(data) + before, count, file.get());
  std::size_t reads = 0;
  const wav_app::memory_file source{
      {file.get(), count}, &reads, data[3] < 128 ? SIZE_MAX : data[3] - 128u};
  const auto page =
      std::make_unique<wav_app::visitor<wav_app::memory_file>>(wav_app::memory_file(source));
  const auto with = data[0] % 2 ? wav_app::voice::contour : wav_app::voice::boost;
  if (!page->open(count) || !page->measure_loudest(how.treble)) {
    VTR_ASSERT(!page->said().empty());
    return 0;
  }
  VTR_ASSERT(page->said().empty() && page->turned_db() <= 0 && page->seconds() > 0);
  wav_app::memory_result result;
  if (!page->save(how, result, with)) {
    VTR_ASSERT(reads > source.fails_at && !page->said().empty());
    return 0;
  }
  // The result can be chosen on the page in its turn, and is as long.
  std::size_t again = 0;
  const auto next = std::make_unique<wav_app::visitor<wav_app::memory_file>>(
      wav_app::memory_file{result.bytes, &again});
  VTR_ASSERT(next->open(result.bytes.size()));
  VTR_ASSERT(next->seconds() == page->seconds() && next->bits() == page->bits() &&
             next->form().channels == page->form().channels);
  return 0;
}
