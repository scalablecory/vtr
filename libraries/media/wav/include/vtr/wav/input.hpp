// The sound of a WAV file as floats, from wherever the program has its bytes: memory, a
// flash chip, a network (decision 0247 item 6). file.hpp has the same for files.
//
//   auto song = input<bytes_source>::open(bytes_source(everything));
//   std::array<float, 512> room;
//   for (;;) {
//     const auto block = song->read(room);   // whole frames; empty at the end
//     if (!block || block->empty()) break;
//   }
//
// Nothing allocates or throws. The bytes are untrusted (fuzzed by `wav_fuzz`): a header
// that cannot be is refused, a sample that is no number is silence and counted, and a sound
// that is shorter than the header says is given as far as it goes, and then the error says
// so.
#pragma once
#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <utility>
#include <vtr/audio_sample/decoder.hpp>
#include <vtr/audio_sample/layout.hpp>
#include <vtr/wav/problem.hpp>
#include <vtr/wav/wav.hpp>

namespace vtr::wav {
using audio_sample::layout, audio_sample::mono, audio_sample::stereo;

// Where the bytes of a file come from, in order: `read` fills the start of a span that is
// not empty, says how many bytes it gave, and gives 0 at the end only.
template <class T>
concept source = std::movable<T> && requires(T& from, std::span<std::byte> room) {
  { from.read(room) } -> std::same_as<std::expected<std::size_t, file_error>>;
};

// A file that is in memory already. The bytes must stay as long as the source is used.
class bytes_source {
public:
  explicit bytes_source(std::span<const std::byte> bytes) noexcept : left_(bytes) {}
  std::expected<std::size_t, file_error> read(std::span<std::byte> room) noexcept {
    const auto count = std::min(room.size(), left_.size());
    std::copy_n(left_.begin(), count, room.begin());
    left_ = left_.subspan(count);
    return count;
  }

private:
  std::span<const std::byte> left_;
};

// A file whose header has been read, and whose sound is read block by block. It owns the
// source.
template <source Source>
class input {
public:
  // Reads the header, and stops at the first sample. Errors: `reader`'s, or the source's.
  static std::expected<input, problem> open(Source from) {
    input made(std::move(from));
    std::array<std::byte, chunk> bytes;
    while (!made.header_.ready()) {
      const auto want = std::min(bytes.size(), made.header_.window());
      const auto got = made.from_.read(std::span(bytes).first(want));
      if (!got)
        return std::unexpected(got.error());
      if (*got == 0)
        return std::unexpected(error::truncated);
      if (const auto used = made.header_.feed(std::span(bytes).first(*got)); !used)
        return std::unexpected(used.error());
    }
    made.samples_ = audio_sample::decoder(made.info().encoding);
    made.left_ = made.header_.data_bytes();
    return made;
  }

  [[nodiscard]] audio_sample::form form() const noexcept { return {rate(), channels()}; }
  [[nodiscard]] double rate() const noexcept { return info().sample_rate; }
  [[nodiscard]] unsigned channels() const noexcept { return info().channels; }
  // All that the header says, the sample format among it.
  [[nodiscard]] description info() const noexcept { return header_.info(); }
  // How many frames the header promises, unless it says that it does not know. It is a
  // claim: do not ask for memory by it.
  [[nodiscard]] std::optional<std::uint64_t> frames_promised() const noexcept {
    if (header_.open_ended())
      return std::nullopt;
    return header_.data_bytes() / info().frame_bytes();
  }

  // Fills the start of `room` with whole frames, the channels side by side, and returns
  // them: as many as fit, fewer at the end, and none after it. A sound that ends too early
  // gives what is there, and then `truncated`. Other errors: `short_block`, with nothing
  // read, and the source's; it cannot be read on after those.
  [[nodiscard]] std::expected<std::span<float>, problem> read(std::span<float> room) {
    room = room.first(room.size() / channels() * channels());
    if (room.empty())
      return std::unexpected(file_error::short_block);
    if (end_ == end::error)
      return std::unexpected(why_);
    const auto width = audio_sample::bytes_per_sample(info().encoding);
    std::size_t have = 0;
    while (have < room.size() && end_ == end::none) {
      std::array<std::byte, chunk> bytes;
      std::uint64_t want = (room.size() - have) * width - samples_.pending();
      want = std::min<std::uint64_t>(want, bytes.size());
      if (!header_.open_ended())
        want = std::min(want, left_);
      if (want == 0) {
        end_ = end::clean;
        break;
      }
      const auto got = from_.read(std::span(bytes).first(static_cast<std::size_t>(want)));
      if (!got) {
        end_ = end::error;
        why_ = got.error();
      } else if (*got == 0) {
        end_ = header_.open_ended() ? end::clean : end::error;
      } else {
        left_ -= header_.open_ended() ? 0 : *got;
        have += samples_.feed(std::span(bytes).first(*got), room.subspan(have))->size();
      }
    }
    have = have / channels() * channels();
    if (have == 0 && end_ == end::error)
      return std::unexpected(why_);
    frames_ += have / channels();
    return room.first(have);
  }

  // Calls `use` with each block of the sound, read into `room`, and says how it ended. The
  // program may write in the block.
  template <std::invocable<std::span<float>> Use>
  [[nodiscard]] std::expected<void, problem> each_block(std::span<float> room, Use&& use) {
    for (;;) {
      const auto block = read(room);
      if (!block)
        return std::unexpected(block.error());
      if (block->empty())
        return {};
      std::invoke(use, *block);
    }
  }

  [[nodiscard]] std::uint64_t frames_read() const noexcept { return frames_; }
  // Samples so far that were no numbers, or beyond `float`.
  [[nodiscard]] std::uint64_t replaced() const noexcept { return samples_.replaced(); }

private:
  static constexpr std::size_t chunk = 1024; // bytes taken from the source at a time
  enum class end : unsigned char { none, clean, error };
  explicit input(Source from) : from_(std::move(from)) {}

  Source from_;
  reader header_;
  audio_sample::decoder samples_{format::pcm_s16}; // of the header's format, once it is read
  std::uint64_t left_ = 0;         // bytes of the sound that the header still promises
  std::uint64_t frames_ = 0;       // given to the program
  problem why_ = error::truncated; // for `end::error`
  end end_ = end::none;
};
} // namespace vtr::wav
