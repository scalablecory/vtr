// WAV files, by name (decision 0247 item 6). For programs with an operating system.
//
//   auto talk = load("talk.wav");              // a sound in memory
//   auto song = load("song.wav", {.rate = 48000});  // for a sound card that has this rate
//   save("better.wav", *talk);                 // 32-bit floats
//   auto concert = open("concert.wav");        // longer than the memory: block by block
//   save("clean.wav", *concert, {.format = pcm16}, change);
//   auto take = create("take.wav", stereo(96000));  // a recording, as long as it lasts
//
// A file is written beside its place, under its name with ".part" at the end, and takes the
// place when it is whole: if the program or the disk stops before, the old file is as it was.
// Title, artist and what else a file says of itself are not kept, so saving over a song
// loses them.
//
// Every result is a value, and must be looked at; a `problem` says in words what is wrong.
// Only `std::bad_alloc` is thrown, and what the program's own function throws. Not for the
// audio thread: a disk takes as long as it likes.
#pragma once
#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream> // costs nothing beside <filesystem>
#include <functional>
#include <span>
#include <system_error>
#include <utility>
#include <vector>
#include <vtr/audio_sample/name.hpp>
#include <vtr/wav/bytes.hpp>
#include <vtr/wav/detail/at_rate.hpp>
#include <vtr/wav/input.hpp>
#include <vtr/wav/output.hpp>

namespace vtr::wav {
namespace detail {
// A file that is read, as a `source`.
class file_source {
public:
  static std::expected<file_source, file_error> open(const std::filesystem::path& path) {
    file_source made;
    if (made.file_.open(path, std::ios::in | std::ios::binary) != nullptr)
      return made;
    std::error_code ignored;
    return std::unexpected(std::filesystem::exists(path, ignored) ? file_error::cannot_read
                                                                  : file_error::not_found);
  }
  std::expected<std::size_t, file_error> read(std::span<std::byte> room) {
    try {
      const auto got = file_.sgetn(reinterpret_cast<char*>(room.data()),
                                   static_cast<std::streamsize>(room.size()));
      return static_cast<std::size_t>(got);
    } catch (const std::ios::failure&) { // a directory, or a disk that fails
      return std::unexpected(file_error::cannot_read);
    }
  }

private:
  std::filebuf file_;
};

// A file that is written beside its place, as a `sink`. Unless `take_place` is called, the
// destructor removes it, or leaves it there for `keep`.
class file_sink {
public:
  static std::expected<file_sink, file_error> open(const std::filesystem::path& path, bool keep) {
    file_sink made;
    made.place_ = path;
    made.part_ = part_of(path);
    made.keep_ = keep;
    if (made.file_.open(made.part_, std::ios::out | std::ios::trunc | std::ios::binary) == nullptr)
      return std::unexpected(file_error::cannot_write);
    made.there_ = true;
    return made;
  }
  file_sink(file_sink&& other) noexcept
      : file_(std::move(other.file_)), place_(std::move(other.place_)),
        part_(std::move(other.part_)), keep_(other.keep_),
        there_(std::exchange(other.there_, false)) {}
  file_sink& operator=(file_sink&& other) noexcept {
    if (this != &other) {
      leave();
      file_ = std::move(other.file_);
      place_ = std::move(other.place_);
      part_ = std::move(other.part_);
      keep_ = other.keep_;
      there_ = std::exchange(other.there_, false);
    }
    return *this;
  }
  ~file_sink() { leave(); }

  static std::filesystem::path part_of(const std::filesystem::path& path) {
    auto part = path;
    part += ".part";
    return part;
  }
  std::expected<void, file_error> write(std::span<const std::byte> bytes) {
    const auto size = static_cast<std::streamsize>(bytes.size());
    if (file_.sputn(reinterpret_cast<const char*>(bytes.data()), size) != size)
      return std::unexpected(file_error::cannot_write);
    return {};
  }
  std::expected<void, file_error> rewrite(std::span<const std::byte> bytes) {
    if (file_.pubseekpos(0, std::ios::out) != std::streampos(0))
      return std::unexpected(file_error::cannot_write);
    return write(bytes);
  }
  // The file is whole: closes it and gives it its name.
  std::expected<void, file_error> take_place() {
    if (file_.close() == nullptr) // a disk that failed is often noticed only here
      return std::unexpected(file_error::cannot_write);
    std::error_code failed;
    std::filesystem::rename(part_, place_, failed);
    if (failed)
      return std::unexpected(file_error::cannot_write);
    there_ = false;
    return {};
  }

private:
  file_sink() = default;
  void leave() noexcept {
    if (!std::exchange(there_, false))
      return;
    file_.close();
    std::error_code ignored;
    if (!keep_)
      std::filesystem::remove(part_, ignored);
  }

  std::filebuf file_;
  std::filesystem::path place_, part_;
  bool keep_ = false;
  bool there_ = false; // the part is there and is this object's
};

// Samples in a block of a file with so many channels.
inline std::size_t block_samples(unsigned channels) noexcept {
  return std::max<std::size_t>(8192 / channels, 1) * channels;
}
} // namespace detail

// A file that is read block by block. Its functions are `input`'s (input.hpp).
class input_file : public input<detail::file_source> {
public:
  // For `open` only.
  input_file(input<detail::file_source> file, std::filesystem::path path)
      : input(std::move(file)), path_(std::move(path)) {}
  // Calls `use` with each block of the sound, some thousand samples of whole frames, and says
  // how it ended: `truncated` for a file that ends too early, after all that is there.
  template <std::invocable<std::span<float>> Use>
  [[nodiscard]] std::expected<void, problem> each_block(Use&& use) {
    std::vector<float> room(detail::block_samples(channels()));
    return input::each_block(room, std::forward<Use>(use));
  }
  [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
  std::filesystem::path path_;
};

// Opens a file and reads its header. Errors: `not_found`, `cannot_read`, and `reader`'s.
[[nodiscard]] inline std::expected<input_file, problem> open(const std::filesystem::path& path) {
  auto from = detail::file_source::open(path);
  if (!from)
    return std::unexpected(from.error());
  auto made = input<detail::file_source>::open(std::move(*from));
  if (!made)
    return std::unexpected(made.error());
  return input_file(std::move(*made), path);
}

// The whole sound of a file. Errors: `open`'s, and `truncated` for a file that ends too
// early: `open` and `each_block` give what is there. The memory that it takes grows with the
// file and not with what its header claims.
[[nodiscard]] inline std::expected<sound, problem> load(const std::filesystem::path& path) {
  auto file = open(path);
  if (!file)
    return std::unexpected(file.error());
  std::error_code unknown; // for a pipe
  const auto size = std::filesystem::file_size(path, unknown);
  return detail::read_all(*file, unknown ? 0 : detail::samples_in(*file, size));
}
// How a sound is loaded: `load("song.wav", {.rate = 48000})` is the sound at the rate of a sound
// card, whatever the file has. The filter is that of signal-resample; two rates that are the
// same change nothing. Errors: also `rate`, for two that are more than 256 times apart.
struct load_options {
  double rate; // samples a second, from 1 to 4000000
};
[[nodiscard]] inline std::expected<sound, problem> load(const std::filesystem::path& path,
                                                        load_options how) {
  auto made = load(path);
  if (!made)
    return made;
  return detail::at_rate(std::move(*made), how.rate);
}

// A recording that is being written. It lies beside its place until `finish`, and stays
// there if the program ends before; "take.wav.part" can then be read to its last block.
class output_file {
public:
  // For `create` only.
  explicit output_file(output<detail::file_sink> file) : file_(std::move(file)) {}
  // Appends whole frames, the channels side by side; anything else panics. Errors:
  // `cannot_write`, after which the recording cannot be finished, and `size_overflow` over
  // 4 GiB, with nothing of this block written: `finish` then keeps the rest.
  [[nodiscard]] std::expected<void, problem> write(std::span<const float> block) {
    return file_.write(block);
  }
  // Writes the lengths and gives the file its name. Call it once. Error: `cannot_write`.
  [[nodiscard]] std::expected<saved, problem> finish() {
    auto done = file_.finish();
    if (!done)
      return done;
    if (const auto put = file_.to().take_place(); !put)
      return std::unexpected(put.error());
    return done;
  }

private:
  output<detail::file_sink> file_;
};

// Begins a recording. `like` is `mono(48000)`, `stereo(96000)` or the like. Errors: `form`,
// `cannot_write`.
template <unsigned Room>
[[nodiscard]] std::expected<output_file, problem> create(const std::filesystem::path& path,
                                                         layout<Room> like, save_options how = {}) {
  const audio_sample::form form{like.rate, like.channels};
  if (const auto good = describe_form(form, how); !good)
    return std::unexpected(good.error());
  auto sink = detail::file_sink::open(path, true);
  if (!sink)
    return std::unexpected(sink.error());
  auto made = output<detail::file_sink>::open(std::move(*sink), form, how);
  if (!made)
    return std::unexpected(made.error());
  return output_file(std::move(*made));
}

// Whether a file that is saved to `path` takes the place of `from`: the two are one file, by
// whatever name, or `from` is the ".part" beside `path`, which is written first. For a program
// that saves what it has loaded; `save` from an `input_file` asks by itself.
[[nodiscard]] inline bool replaces(const std::filesystem::path& path,
                                   const std::filesystem::path& from) {
  std::error_code not_there;
  return std::filesystem::equivalent(path, from, not_there) ||
         std::filesystem::equivalent(detail::file_sink::part_of(path), from, not_there);
}

// Writes a sound. Errors: `form` for a rate that is no whole number, or for the channels,
// `partial_frame`, `size_overflow` over 4 GiB, `cannot_write`; the file that was there is
// then as it was. A sound does not know its file: see `replaces`.
[[nodiscard]] inline std::expected<saved, problem> save(const std::filesystem::path& path,
                                                        const sound& what, save_options how = {}) {
  if (const auto good = detail::can_save(what, how); !good)
    return std::unexpected(good.error());
  auto sink = detail::file_sink::open(path, false);
  if (!sink)
    return std::unexpected(sink.error());
  auto made = output<detail::file_sink>::open(std::move(*sink), what.form(), how);
  if (!made)
    return std::unexpected(made.error());
  output_file file(std::move(*made));
  if (const auto put = file.write(what.samples); !put)
    return std::unexpected(put.error());
  return file.finish();
}

// Writes what is left of `from`, each block as `change` has changed it. If `from` ends too
// early, the file is completed with what was there, and `cut_off` says so. Errors:
// `same_file` when `path` is the file that is read, those of the other `save`, and `from`'s.
// What `change` throws goes through. Whenever there is no result, the file that was there is
// as it was.
template <std::invocable<std::span<float>> Change>
[[nodiscard]] std::expected<saved, problem>
save(const std::filesystem::path& path, input_file& from, save_options how, Change&& change) {
  if (replaces(path, from.path()))
    return std::unexpected(file_error::same_file);
  if (const auto good = describe_form(from.form(), how); !good)
    return std::unexpected(good.error());
  auto sink = detail::file_sink::open(path, false);
  if (!sink)
    return std::unexpected(sink.error());
  auto made = output<detail::file_sink>::open(std::move(*sink), from.form(), how);
  if (!made)
    return std::unexpected(made.error());
  output_file file(std::move(*made));
  const auto before = from.replaced();
  std::expected<void, problem> put;
  std::vector<float> room(detail::block_samples(from.channels()));
  bool cut_off = false;
  for (;;) {
    const auto block = from.read(room);
    if (!block && block.error() != problem(error::truncated))
      return std::unexpected(block.error());
    cut_off = !block;
    if (cut_off || block->empty())
      break;
    std::invoke(change, *block);
    if (put = file.write(*block); !put)
      return std::unexpected(put.error());
  }
  auto done = file.finish();
  if (done) {
    done->cut_off = cut_off;
    done->replaced += from.replaced() - before;
  }
  return done;
}
// The same sound in another format.
[[nodiscard]] inline std::expected<saved, problem> save(const std::filesystem::path& path,
                                                        input_file& from, save_options how = {}) {
  return save(path, from, how, [](std::span<float>) {});
}
} // namespace vtr::wav
