// contour_wav for somebody who chose a file on a web page and can be asked nothing: `open`
// looks at the file, `measure_loudest` finds how far it is turned down, and `save` writes the
// result. They use app.hpp's `render`, so the result is that of the command with
//
//   bass = B, treble = T, movement = M, gain_db = turned_db(), output = bits()
//
// `save` takes the ordinary boost (ordinary.hpp) in place of Contour, too, as the player has it;
// the command has no such thing.
//
// The level: a boost adds, and what then passes full scale would be cut off in a file of whole
// numbers. So the sound is turned down by the fewest tenths of a decibel that make it fit with each
// boost, at the loudest settings of the bass knob and the movement. That is one level for all
// settings of these two, and what the player plays at. It is found for each place of the treble
// by itself (level.js has the places, and what is between them), so that nobody has a quieter song
// for a treble that is not turned up. Should a setting need more, it gets more. Nothing is limited.
// A peak between two samples is not looked for: it costs thirty times as much, and a file that has
// one is still whole.
//
// `File` is how the bytes are had: `read(at, into)` fills all of `into` from the place `at` on
// and says whether it could. No allocation; the memory is in the object, some 200 KB of it.
#pragma once
#include "../app.hpp"
#include "live.hpp"
#include <vtr/audio_process/cascade.hpp>
#include <vtr/charconv/floating.hpp>
#include <vtr/charconv/integer.hpp>

namespace wav_app {
// A sentence for the visitor.
class sentence {
public:
  sentence& operator<<(std::string_view part) noexcept {
    size_ += part.copy(text_.data() + size_, text_.size() - size_);
    return *this;
  }
  void clear() noexcept { size_ = 0; }
  [[nodiscard]] std::string_view text() const noexcept { return {text_.data(), size_}; }

private:
  std::array<char, 480> text_{};
  std::size_t size_ = 0;
};

template <class File>
class visitor {
public:
  // More channels than any loudspeakers have; the command has no such limit.
  static constexpr unsigned most_channels = 32;
  // What a sink that takes no more is to the visitor.
  static constexpr std::string_view no_room =
      "The browser has no room for the result. Close other pages, or cut the file in two in an "
      "audio program.";

  constexpr explicit visitor(File file) noexcept : file_(file) {}

  // Looks at the header of a file of `size` bytes. False when nothing can be made of it, and
  // `said` then tells the visitor why and what to do.
  bool open(std::uint64_t size) noexcept {
    said_.clear();
    reader_ = {};
    size_ = end_ = size;
    if (size == 0)
      return say("This file is empty. Choose another one.");
    if (!looks_like_wav())
      return false;
    piece all{*this, 0};
    auto why = vtr::wav::error::truncated;
    const auto found = inspect(all, &why);
    if (!found)
      return found.error() == error::malformed_wav ? damaged(why) : failed(found.error());
    const auto like = found->info();
    const std::uint64_t sound = found->data_bytes();
    if (found->open_ended())
      return say("This file does not say how long its sound is: the program that wrote it did "
                 "not finish it. Open it in an audio program, save it as WAV, and choose that.");
    if (all.at + sound > size) {
      const std::uint64_t second = std::uint64_t{like.sample_rate} * like.frame_bytes();
      said_ << "This file is cut short: of ";
      time(sound / second);
      said_ << " of sound that it should have, ";
      time((size - all.at) / second);
      return say(" are there. Copy or download it again.");
    }
    if (sound == 0)
      return say("There is no sound in this file. Choose another one.");
    if (like.sample_rate < 10000 || like.sample_rate > 192000) {
      said_ << "This sound has " << vtr::charconv::digits(like.sample_rate)
            << " samples a second. Contour takes 10,000 to 192,000: save it with 44,100 in an "
               "audio program, and choose that.";
      return false;
    }
    if (like.channels > most_channels) {
      said_ << "This sound has " << vtr::charconv::digits(like.channels)
            << " channels. This page takes up to 32: save it as stereo in an audio program, and "
               "choose that.";
      return false;
    }
    // What follows the sound: names and such, which are not copied. Bytes after the end that the
    // file itself names are left alone; the command refuses them.
    const std::uint64_t whole = all.at + sound + found->trailing_bytes();
    if (whole > size + 1)
      return say("This file is cut short: its sound is there, but not what comes after it. Copy "
                 "or download it again.");
    std::array<std::byte, 80> header{};
    if (!vtr::wav::write_header(result_of(like), sound / like.frame_bytes(), header))
      return say("This sound is too long: a WAV file ends at 4 GB, and the result would not fit. "
                 "Cut the file in two in an audio program.");
    end_ = whole;
    reader_ = *found;
    data_at_ = all.at;
    turned_ = 0;
    return true;
  }

  // How often `measure_loudest` goes through the whole file.
  static constexpr unsigned rounds = 3;
  // Finds `turned_db` for all settings of this file with that treble. False as for `open`.
  bool measure_loudest(double treble = 0) noexcept {
    double least = 0;
    for (unsigned round = 0; round < rounds; ++round) {
      if (!measure_round(round, treble))
        return false;
      least = std::min(least, turned_);
    }
    turned_ = least;
    return true;
  }
  // One of these rounds, less than `rounds`, alone: `turned_db` is then what it needs. The least of
  // all is what `measure_loudest` finds, so threads can share the work.
  bool measure_round(unsigned round, double treble) noexcept {
    VTR_ASSERT(round < rounds);
    // As it hits, the loudest is not the bass knob's end but the last place that still has the
    // whole movement before it: there the blow is as deep, and what comes after it closes up
    // further.
    static constexpr struct {
      voice with;
      double bass, movement;
    } loudest[rounds]{{voice::contour, vtr::contour::orange.bass, -1},
                      {voice::contour, 1, 1},
                      {voice::boost, 1, 0}};
    const auto& [with, bass, movement] = loudest[round];
    const auto peak = highest_with({.bass = bass, .treble = treble, .movement = movement}, with);
    if (!peak)
      return false;
    turned_ = room_for(*peak);
    return true;
  }
  // What `measure_loudest` found as `turned_db`, 0 or less, for a visitor that opened the same
  // file again.
  void set_turned(double db) noexcept { turned_ = db; }

  // Writes the result to `sink` (io.hpp), with Contour or the boost, never `voice::original`, and
  // turned by `turned_db`, which is further down from here on if these knobs need it. Goes through
  // the file twice. False as for `open`; what was written is then of no use.
  template <class Sink>
  bool save(const knobs& how, Sink& sink, voice with = voice::contour) noexcept {
    const auto peak = highest_with(how, with);
    if (!peak)
      return false;
    turned_ = std::min(turned_, room_for(*peak));
    settings cfg = asked(how);
    cfg.gain_db = turned_;
    piece source{*this, data_at_};
    return go(source, sink, cfg, how, with, no_observer{});
  }

  [[nodiscard]] std::string_view said() const noexcept { return said_.text(); }
  // Of the file, once `open` said yes.
  [[nodiscard]] vtr::wav::description form() const noexcept { return reader_.info(); }
  [[nodiscard]] double seconds() const noexcept {
    return static_cast<double>(reader_.data_bytes() / form().frame_bytes()) / form().sample_rate;
  }
  // A sample of the result: 16 bits, or 24 where the file has more than 16.
  [[nodiscard]] unsigned bits() const noexcept {
    return static_cast<unsigned>(vtr::audio_sample::bytes_per_sample(result_of(form()).encoding)) *
           8;
  }
  // How far everything is turned, 0 or less.
  [[nodiscard]] double turned_db() const noexcept { return turned_; }

private:
  static constexpr std::size_t block = 256; // app.hpp's

  // The highest sample of the file itself or with these knobs, whichever is higher, before it is
  // turned. A file of whole numbers has none above 1 and is not looked through for it. `nullopt`
  // when the file cannot be read.
  std::optional<double> highest_with(const knobs& how, voice with) noexcept {
    said_.clear();
    double peak = 0;
    file_peak_ = 0;
    settings cfg = asked(how);
    cfg.output = vtr::audio_sample::format::pcm_u8; // nobody reads it: the shortest there is
    cfg.clipping = vtr::audio_sample::clipping::hard;
    nowhere none;
    piece source{*this, data_at_, true};
    if (!go(source, none, cfg, how, with, [&peak](std::span<const float> made) noexcept {
          peak = std::max(peak, highest(made));
          return std::expected<void, failure>{};
        }))
      return std::nullopt;
    return std::max(peak, file_peak_);
  }

  // A way through the file from `at` on, as io.hpp reads one.
  struct piece {
    visitor& of;
    std::uint64_t at;
    bool heard = false; // the sound that goes by counts for `file_peak`
    std::expected<std::size_t, int> read(std::span<std::byte> into) noexcept {
      const auto left = std::min<std::uint64_t>(of.end_ - at, into.size());
      into = into.first(static_cast<std::size_t>(left));
      if (into.empty())
        return 0;
      // The file may lack the byte that makes its last chunk even: `open` allows for one.
      const bool pad = at + into.size() > of.size_;
      if (pad)
        into.back() = {};
      const auto real = pad ? into.first(into.size() - 1) : into;
      if (!real.empty() && !of.file_.read(at, real))
        return std::unexpected(1);
      if (heard && !of.whole_numbers() && at < of.data_at_ + of.reader_.data_bytes())
        of.hear_file(real);
      at += into.size();
      return into.size();
    }
  };
  struct nowhere {
    std::expected<std::size_t, int> write(std::span<const std::byte> bytes) noexcept {
      return bytes.size();
    }
  };

  static vtr::wav::description result_of(vtr::wav::description like) noexcept {
    using vtr::audio_sample::format;
    like.encoding = like.encoding == format::pcm_u8 || like.encoding == format::pcm_s16
                        ? format::pcm_s16
                        : format::pcm_s24;
    return like;
  }
  [[nodiscard]] settings asked(const knobs& how) const noexcept {
    settings cfg;
    cfg.knobs = {.bass = how.bass, .treble = how.treble};
    cfg.output = result_of(form()).encoding;
    return cfg;
  }

  template <class Sink, class Observer>
  bool go(piece& source, Sink& sink, settings cfg, const knobs& how, voice with,
          Observer observer) noexcept {
    VTR_ASSERT(with != voice::original);
    auto made = prepare(form(), cfg, sections_);
    if (!made)
      return failed(made.error().code);
    if (with == voice::contour) {
      cfg.movement = how.movement;
    } else {
      const auto shape = curve::of(form().sample_rate, how);
      VTR_ASSERT(shape); // `prepare` took them
      const ordinary boost = shape->plain();
      std::ranges::copy(boost.sections(), sections_.begin());
      made = boost.sections().size();
      cfg.gain_db += boost.level_db();
    }
    const workspace work{.states = states_,
                         .scratch = std::span(scratch_).first(form().channels),
                         .samples = samples_,
                         .bytes = bytes_};
    const auto done =
        render(source, sink, reader_, cfg, std::span(sections_).first(*made), work, observer);
    return done ? true : failed(done.error().code);
  }

  [[nodiscard]] bool whole_numbers() const noexcept {
    using vtr::audio_sample::format;
    return form().encoding != format::float32 && form().encoding != format::float64;
  }
  static double highest(std::span<const float> samples) noexcept {
    double peak = 0;
    for (const float sample : samples)
      peak = std::max(peak, vtr::fmath::fabs(static_cast<double>(sample)));
    return peak;
  }
  void hear_file(std::span<const std::byte> bytes) noexcept {
    // What cannot be decoded, `render` finds a moment later and says so.
    if (const auto count = vtr::audio_sample::decode(form().encoding, bytes, heard_))
      file_peak_ = std::max(file_peak_, highest(std::span(heard_).first(*count)));
  }

  bool looks_like_wav() noexcept {
    std::array<std::byte, 12> head{};
    const auto there = std::span(head).first(
        static_cast<std::size_t>(std::min<std::uint64_t>(size_, head.size())));
    if (!file_.read(0, there))
      return failed(error::read);
    using vtr::wav::id;
    if (id(head.data(), "RF64") || id(head.data(), "BW64") || id(head.data(), "RIFX"))
      return say("This is a rare kind of WAV file, which this page does not read. Save it as a "
                 "common WAV in an audio program, and choose that.");
    if (!id(head.data(), "RIFF") || (size_ >= head.size() && !id(head.data() + 8, "WAVE")))
      return say("This is not a WAV file, whatever its name says. Save the music as WAV in an "
                 "audio program, and choose that.");
    return true;
  }
  bool damaged(vtr::wav::error why) noexcept {
    switch (why) {
    case vtr::wav::error::unsupported:
      return say("The sound in this file is compressed, or written in a way that this page does "
                 "not read. Save it as WAV with 16 or 24 bits in an audio program, and choose "
                 "that.");
    case vtr::wav::error::truncated:
      return failed(error::truncated);
    default:
      said_ << "This is a WAV file, but " << describe(why)
            << ". Save it anew in an audio program, or copy it again.";
      return false;
    }
  }
  // Those of `error` that a file can cause here; the others are faults of this program.
  bool failed(error why) noexcept {
    switch (why) {
    case error::read:
      return say("The browser cannot read this file any more: was it moved, changed or "
                 "unplugged? Choose it again.");
    case error::truncated:
      return say("This file is cut short: it ends too early. Copy or download it again.");
    case error::malformed_wav:
      return say("This WAV file is damaged after its sound. Save it anew in an audio program.");
    case error::process:
    case error::conversion:
      return say("This file has samples that are no numbers. Save it anew with 16 or 24 bits in "
                 "an audio program, and choose that.");
    case error::write:
      return say(no_room);
    default:
      return say("Something went wrong that is not your file's fault. Load the page again.");
    }
  }
  bool say(std::string_view text) noexcept { // for `return`: false
    said_ << text;
    return false;
  }
  void time(std::uint64_t seconds) noexcept { // as minutes:seconds
    said_ << vtr::charconv::digits(seconds / 60) << ":" << vtr::charconv::digits(seconds % 60, 2);
  }

  File file_;
  std::uint64_t size_ = 0, end_ = 0; // of the file, and of what it says that it is
  std::uint64_t data_at_ = 0;        // where the sound begins
  vtr::wav::reader reader_{};        // stopped at the sound, from `open` on
  sentence said_{};
  double turned_ = 0, file_peak_ = 0;
  std::array<vtr::signal_filter::section_coefficients, 4> sections_{};
  std::array<vtr::signal_filter::section_state, std::size_t{4} * most_channels> states_{};
  std::array<double, most_channels> scratch_{};
  std::array<float, block * most_channels> samples_{}, heard_{};
  std::array<std::byte, block * most_channels * 8> bytes_{};
};
} // namespace wav_app
