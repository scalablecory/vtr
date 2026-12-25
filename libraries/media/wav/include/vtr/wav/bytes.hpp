// A whole WAV file in memory, to a sound and back (decision 0247 item 6): for a test, a
// download, or a file that is part of the program.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vector>
#include <vtr/audio_sample/sound.hpp>
#include <vtr/wav/input.hpp>
#include <vtr/wav/output.hpp>

namespace vtr::wav {
using audio_sample::sound;

namespace detail {
// All that is left of `from`. `hint` is how many samples to make room for at once, which
// the caller knows from what is there and not from the header.
template <source Source>
std::expected<sound, problem> read_all(input<Source>& from, std::size_t hint) {
  sound made;
  made.rate = from.rate();
  made.channels = from.channels();
  const std::size_t step = std::max<std::size_t>(16384 / made.channels, 1) * made.channels;
  made.samples.reserve(hint);
  for (std::size_t have = 0;;) {
    if (made.samples.capacity() < have + step)
      made.samples.reserve(std::max(have + step, 2 * have));
    made.samples.resize(have + step);
    const auto block = from.read(std::span(made.samples).subspan(have));
    have += block ? block->size() : 0;
    made.samples.resize(have);
    if (!block)
      return std::unexpected(block.error());
    if (block->empty())
      break;
  }
  made.replaced = from.replaced();
  return made;
}
// The samples that a file promises, but no more than its bytes can hold.
template <source Source>
std::size_t samples_in(const input<Source>& from, std::uint64_t bytes) noexcept {
  const auto width = audio_sample::bytes_per_sample(from.info().encoding);
  const auto most = bytes / width;
  const auto promised = from.frames_promised();
  return static_cast<std::size_t>(promised ? std::min(most, *promised * from.channels()) : most);
}
// Errors: `partial_frame`, `form`, `size_overflow`.
inline std::expected<void, problem> can_save(const sound& what, save_options how) noexcept {
  const auto made = describe_form(what.form(), how);
  if (!made)
    return std::unexpected(made.error());
  if (what.samples.size() % what.channels != 0)
    return std::unexpected(file_error::partial_frame);
  std::array<std::byte, 80> header;
  if (const auto fits = write_header(*made, what.frames(), header); !fits)
    return std::unexpected(fits.error());
  return {};
}

// A vector of bytes, as a `sink`.
struct vector_sink {
  std::vector<std::byte> bytes;
  std::expected<void, file_error> write(std::span<const std::byte> more) {
    bytes.insert(bytes.end(), more.begin(), more.end());
    return {};
  }
  std::expected<void, file_error> rewrite(std::span<const std::byte> start) {
    std::copy(start.begin(), start.end(), bytes.begin());
    return {};
  }
};
} // namespace detail

// The sound of a WAV file that is in memory. Errors: `reader`'s, and `truncated` for one
// whose sound ends too early. Throws only `std::bad_alloc`; the memory that it takes grows
// with `file` and not with what the header claims.
[[nodiscard]] inline std::expected<sound, problem> from_bytes(std::span<const std::byte> file) {
  auto from = input<bytes_source>::open(bytes_source(file));
  if (!from)
    return std::unexpected(from.error());
  return detail::read_all(*from, detail::samples_in(*from, file.size()));
}

// The bytes of a WAV file with this sound. Errors: `form`, `partial_frame`, and
// `size_overflow` over 4 GiB. Throws only `std::bad_alloc`.
[[nodiscard]] inline std::expected<std::vector<std::byte>, problem>
to_bytes(const sound& what, save_options how = {}) {
  if (const auto good = detail::can_save(what, how); !good)
    return std::unexpected(good.error());
  auto file = output<detail::vector_sink>::open({}, what.form(), how);
  if (!file)
    return std::unexpected(file.error());
  if (const auto put = file->write(what.samples); !put)
    return std::unexpected(put.error());
  if (const auto done = file->finish(); !done)
    return std::unexpected(done.error());
  return std::move(file->to().bytes);
}
} // namespace vtr::wav
