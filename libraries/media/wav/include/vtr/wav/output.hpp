// A WAV file written block by block, to wherever the program puts its bytes: the lengths in
// the header, the last pad byte and dither are done here (decision 0247 item 6). file.hpp
// has the same for files.
//
// Nothing allocates or throws. No sample is refused: what is no number becomes silence, and
// what is too loud for a format without floats is cut, and both are counted.
#pragma once
#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/audio_sample/dither.hpp>
#include <vtr/audio_sample/layout.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/wav/problem.hpp>
#include <vtr/wav/wav.hpp>

namespace vtr::wav {
inline constexpr auto pcm8 = format::pcm_u8;
inline constexpr auto pcm16 = format::pcm_s16;
inline constexpr auto pcm24 = format::pcm_s24;
inline constexpr auto pcm32 = format::pcm_s32;
inline constexpr auto float32 = format::float32;
inline constexpr auto float64 = format::float64;

// How the samples are stored. 32-bit floats lose nothing and cannot be too loud; 16 bits
// are for players that know nothing else. 8 and 16 bits get dither.
struct save_options {
  audio_sample::format format = float32;
};

// What a file got.
struct saved {
  std::uint64_t frames = 0;
  std::uint64_t clipped = 0;  // samples that were too loud, and are at full scale now
  std::uint64_t replaced = 0; // samples that were no numbers, and are silence now
  bool cut_off = false;       // the sound came from a file that ended too early
};

// Where the bytes of a file go: `write` takes them one after the other, and `rewrite` puts
// some over the first ones that were written.
template <class T>
concept sink = std::movable<T> && requires(T& to, std::span<const std::byte> bytes) {
  { to.write(bytes) } -> std::same_as<std::expected<void, file_error>>;
  { to.rewrite(bytes) } -> std::same_as<std::expected<void, file_error>>;
};

// What a file would say of itself. Error: `form`.
[[nodiscard]] inline std::expected<description, problem> describe_form(audio_sample::form like,
                                                                       save_options how) noexcept {
  if (!(like.rate >= 1 && like.rate <= 0xffffffffu) || like.channels > 0xffff)
    return std::unexpected(file_error::form);
  const description made{.encoding = how.format,
                         .channels = static_cast<std::uint16_t>(like.channels),
                         .sample_rate = static_cast<std::uint32_t>(like.rate)};
  if (made.sample_rate != like.rate || !validate(made))
    return std::unexpected(file_error::form);
  return made;
}

// A file that is being written. It owns the sink.
template <sink Sink>
class output {
public:
  // Writes a header whose lengths are `unknown_size` until `finish`: if the program ends
  // before, a reader that knows this (`reader` does) finds the sound to its last sample.
  // Errors: `form` for a rate that is no whole number or more than a file can say, or for
  // the channels; the sink's.
  static std::expected<output, problem> open(Sink to, audio_sample::form like,
                                             save_options how = {}) {
    const auto made = describe_form(like, how);
    if (!made)
      return std::unexpected(made.error());
    output file(std::move(to), *made);
    std::array<std::byte, 80> header;
    const auto size = write_header(*made, 0, header);
    if (!size)
      return std::unexpected(size.error());
    store_le32(header.data() + 4, unknown_size);
    store_le32(header.data() + *size - 4, unknown_size);
    if (const auto done = file.to_.write(std::span(header).first(*size)); !done)
      return std::unexpected(done.error());
    return file;
  }

  // Appends whole frames, the channels side by side: anything else is a mistake of the
  // program, and panics. Errors: `size_overflow`, with nothing of the block written, when
  // the file would pass 4 GiB: `finish` then keeps what came before. The sink's, after
  // which the file cannot be finished.
  [[nodiscard]] std::expected<void, problem> write(std::span<const float> block) {
    VTR_ASSERT(block.size() % form_.channels == 0);
    if (failed_)
      return std::unexpected(why_);
    std::array<std::byte, 80> header;
    const auto frames = done_.frames + block.size() / form_.channels;
    if (const auto fits = write_header(form_, frames, header); !fits)
      return std::unexpected(fits.error());
    std::array<std::byte, 1536> bytes; // whole samples of every width
    const auto most = bytes.size() / audio_sample::bytes_per_sample(form_.encoding);
    while (!block.empty()) {
      const auto some = block.first(std::min(most, block.size()));
      block = block.subspan(some.size());
      const auto made = encode(form_.encoding, some, bytes, noise_);
      done_.clipped += made->clipped;
      done_.replaced += made->replaced;
      if (const auto put = to_.write(std::span(bytes).first(made->bytes)); !put)
        return fail(put.error());
    }
    done_.frames = frames;
    return {};
  }

  // Writes the pad byte and the true lengths, and says what the file got. Call it once, at
  // the end. Errors: the sink's.
  [[nodiscard]] std::expected<saved, problem> finish() {
    if (failed_)
      return std::unexpected(why_);
    std::array<std::byte, 80> header{};
    if (done_.frames * form_.frame_bytes() % 2 != 0)
      if (const auto put = to_.write(std::span(header).first(1)); !put)
        return fail(put.error());
    const auto size = write_header(form_, done_.frames, header);
    if (const auto put = to_.rewrite(std::span(header).first(*size)); !put)
      return fail(put.error());
    return done_;
  }

  [[nodiscard]] Sink& to() noexcept { return to_; }

private:
  output(Sink to, description form) : to_(std::move(to)), form_(form) {}
  std::unexpected<problem> fail(problem why) noexcept {
    failed_ = true;
    why_ = why;
    return std::unexpected(why);
  }

  Sink to_;
  description form_;
  audio_sample::dither noise_;
  saved done_{};
  problem why_ = file_error::cannot_write; // when `failed_`
  bool failed_ = false;                    // the sink has lost something: nothing goes on
};
} // namespace vtr::wav
