// Contour while the song plays, with a switch between the song as it is and with Contour
// (`live`), and what it does to each pitch, for the page's chart (`curve`).
//
// The two are matched at the middle: 1000 Hz is as loud with Contour as without, so what the
// switch changes is the bass and the treble. The enhancer keeps the middle at full strength; at
// less, its sound is mixed with the original, which it reaches a little out of step, and the
// middle of the mixture is up to a quarter of a decibel lower. `curve::level` is what is missing.
//
// The room: where Contour's sound would pass full scale, both are turned down by the same, which
// does not depend on the switch. How far is known once the whole song was heard
// (`visitor::measure`, then `room_for`). Until then, and always for what that has not seen,
// `live` listens a hundredth of a second ahead and is down before a peak would be cut off. It
// comes up again only when `make_room` says so, and slowly, so the level does not pump.
//
// No allocation, no lock, nothing thrown.
#pragma once
#include "knobs.hpp"
#include <algorithm>
#include <array>
#include <expected>
#include <limits>
#include <optional>
#include <span>
#include <vtr/audio/chain.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/filter_design/response.hpp>

namespace wav_app {
constexpr bool numbers(const knobs& how) noexcept {
  return how.strength == how.strength && how.enhancer.bass_db == how.enhancer.bass_db &&
         how.enhancer.treble_db == how.enhancer.treble_db;
}

// How much louder Contour makes each pitch.
class curve {
public:
  // `nullopt` for a rate that Contour does not take, or a knob that is no number.
  static std::optional<curve> of(double rate, const knobs& how) noexcept {
    const auto filters = vtr::contour::filters_for(rate, how.enhancer);
    const auto held =
        vtr::audio_dynamics::prepare(rate, vtr::audio::config_of(vtr::contour::held_bass()));
    if (!filters || !held || !numbers(how))
      return std::nullopt;
    curve made(rate, how, *filters, held->coefficients());
    made.level_ = 1 / made.height(vtr::contour::middle_hz, 0);
    return made;
  }
  // In decibels, while `hold` turns the bass down by `held_db`, 0 or less.
  [[nodiscard]] double db(double hz, double held_db) const noexcept {
    return 8.6858896380650365530 * vtr::fmath::log(level_ * height(hz, held_db)); // 20 / ln 10
  }
  // The factor that makes the middle as loud as it was.
  [[nodiscard]] double level() const noexcept { return level_; }
  // How far both sounds are to be turned down, in decibels, once the highest samples of the whole
  // song are known, as it is and with Contour (`visitor::file_peak`, `peak`): 0, or in tenths as
  // few as make both fit.
  [[nodiscard]] double room_for(double file_peak, double peak) const noexcept {
    const double most = std::max(file_peak, peak * level_);
    if (most <= 1)
      return 0;
    // The last term is far above what rounding to a float can add.
    const double tenths = 86.858896380650365530 * vtr::fmath::log(most) + 1e-3;
    return -static_cast<double>(static_cast<long long>(tenths) + 1) / 10;
  }

private:
  using section = vtr::signal_filter::section_coefficients;
  struct wave { // a complex number
    double re, im;
    friend wave operator*(wave a, wave b) noexcept {
      return {a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re};
    }
  };

  curve(double rate, const knobs& how, const std::array<section, 4>& filters,
        const section& held) noexcept
      : rate_(rate), strength_(std::clamp(how.strength, 0.0, 1.0)), filters_(filters), held_(held) {
  }

  static wave through(const section& one, wave back) noexcept { // `back` is one sample ago
    const wave two = back * back;
    const wave over{one.b0 + one.b1 * back.re + one.b2 * two.re,
                    one.b1 * back.im + one.b2 * two.im};
    const wave under{1 + one.a1 * back.re + one.a2 * two.re, one.a1 * back.im + one.a2 * two.im};
    const double power = under.re * under.re + under.im * under.im;
    return over * wave{under.re / power, -under.im / power};
  }
  [[nodiscard]] double height(double hz, double held_db) const noexcept {
    const double turn = 2 * vtr::fmath::pi * hz / rate_;
    const wave back{vtr::fmath::cos(turn), -vtr::fmath::sin(turn)};
    wave all{1, 0};
    for (const section& one : filters_)
      all = all * through(one, back);
    const double less = vtr::audio::decibels(held_db).factor() - 1;
    const wave band = through(held_, back);
    all = all * wave{1 + less * band.re, less * band.im};
    const wave mixed{1 + strength_ * (all.re - 1), strength_ * all.im};
    return vtr::fmath::sqrt(mixed.re * mixed.re + mixed.im * mixed.im);
  }

  double rate_, strength_, level_ = 1;
  std::array<section, 4> filters_;
  section held_; // the band that `hold` turns down
};

class live {
public:
  static constexpr std::size_t block = 128; // frames of a call: what a browser asks for
  static constexpr unsigned most_channels = 2;
  using sound = std::span<float>; // of one channel, `block` frames

  // How many samples of memory the player needs, for what it has heard lately.
  static constexpr std::size_t memory_for(double rate, unsigned channels) noexcept {
    return blocks_kept(rate) * block * channels;
  }

  // For a sound of 10,000 to 192,000 samples a second in one or two channels; `nullopt` for
  // another one. The first `memory_for` samples of `memory` are this player's alone while it lives.
  static std::optional<live> of(double rate, unsigned channels, const knobs& how,
                                std::span<float> memory) noexcept {
    if (channels > most_channels)
      return std::nullopt;
    const auto made = ready(rate, channels, how);
    if (!made)
      return std::nullopt;
    VTR_ASSERT(memory.size() >= memory_for(rate, channels));
    live player(rate, channels, *made, memory);
    std::array<float, block> silence{}; // while the strength glides to where it is
    for (double left = rate * 0.02 * channels; left >= 0; left -= block)
      player.heard_.contour.process(silence);
    return player;
  }

  // Heard without a click, within a tenth of a second if `process` may do all it wants. While a
  // knob goes on turning, the sound follows about as often as that. False when a knob is no
  // number, and nothing changes.
  //
  // The deep end of the filters needs most of a second of sound to settle. New ones get it from
  // the memory, faster than it is played, and are then faded to.
  bool set(const knobs& how) noexcept {
    if (!numbers(how))
      return false;
    if (changing_)
      waiting_ = how;
    else
      begin(how);
    return true;
  }
  // The song with Contour, or as it is. Contour goes on in secret, so the switch is heard at once.
  void with_contour(bool on) noexcept { with_.aim(on ? 1 : 0, glide_); }

  // Both are turned down by so many decibels, 0 or less (`curve::room_for`). The level goes there
  // at 6 dB a second, and at once in silence.
  void make_room(double db) noexcept { wanted_ = std::min(1.0, vtr::audio::decibels(db).factor()); }
  // How far both are turned down, or will be in a moment. 0 or less.
  [[nodiscard]] double room_db() const noexcept { return vtr::audio::decibels::of(wanted_).value; }

  // How far `hold` turns the bass down now, 0 or less.
  [[nodiscard]] double held_db() const noexcept {
    return heard_.contour.turned<vtr::contour::enhancer>().value;
  }

  // How many blocks later the sound comes out than it goes in.
  [[nodiscard]] std::size_t delay() const noexcept { return ahead_; }

  // The next block, in place. What comes out is from -1 to 1.
  //
  // Returns how many blocks went through filters: 1, or 2 while one sound fades to another, or
  // more while new filters settle, all of them about as dear. `most` is for a machine that has no
  // time for that many: so many of the memory at once, 2 at least, and a knob is heard later.
  std::size_t process(std::span<const sound> channels,
                      std::size_t most = std::numeric_limits<std::size_t>::max()) noexcept {
    VTR_ASSERT(channels.size() == channels_);
    piece& now = pieces_[at_];
    std::array<float, block * most_channels> memory; // NOLINT: written before it is read
    const auto made = std::span(memory).first(block * channels_);
    for (std::size_t c = 0; c < channels_; ++c)
      for (std::size_t i = 0; i < block; ++i) {
        const float sample = channels[c][i];
        made[i * channels_ + c] = now.sound[i * channels_ + c] =
            vtr::fmath::fabs(static_cast<double>(sample)) <= 1e6 ? sample : 0; // no sound at all
      }
    std::ranges::copy(made, kept(played_).begin());
    heard_.contour.process(made);
    std::array<float, block * most_channels> other; // NOLINT: written before it is read
    const auto next = std::span(other).first(made.size());
    const std::size_t more = changing_ ? catch_up(next, std::max(most, std::size_t{2})) : 0;
    const bool fades = changing_ && to_hear_ > played_; // `next` is the newest block
    double peak = 0;
    for (std::size_t i = 0; i < block; ++i) {
      const double part = with_.next(), changed = fades ? change_.next() : 0;
      for (std::size_t c = 0; c < channels_; ++c) {
        float& kept = now.sound[i * channels_ + c];
        const double was = static_cast<double>(kept);
        double is = static_cast<double>(made[i * channels_ + c]) * heard_.level;
        if (fades)
          is += changed * (static_cast<double>(next[i * channels_ + c]) * coming_.level - is);
        peak = std::max({peak, vtr::fmath::fabs(was), vtr::fmath::fabs(is)});
        kept = static_cast<float>(was + part * (is - was));
      }
    }
    now.silent = peak < 1e-5; // 100 dB below full scale
    now.fits = std::min(1.0, just_below_one / std::max(peak, 1e-9));
    wanted_ = std::min(wanted_, now.fits);
    at_ = (at_ + 1) % (ahead_ + 1);
    ++played_;
    if (fades && !change_.moving()) {
      heard_ = coming_;
      changing_ = false;
      if (waiting_)
        begin(*waiting_);
      waiting_.reset();
    }
    give(channels);
    return 1 + more;
  }

private:
  static constexpr double just_below_one = 1 - 1e-6;
  // What the filters need to settle: then they are within a thousandth of ones that always ran.
  static constexpr double seconds_kept = 0.6;
  // How many blocks of the memory new filters hear while one is played. More would be there
  // sooner; but the audio thread has two thirds of a millisecond for a block at 192 kHz. At a low
  // rate a block lasts longer, so there is time for more, and need.
  static constexpr std::size_t blocks_at_once(double rate) noexcept {
    return std::max(std::size_t{10}, static_cast<std::size_t>(480000 / rate));
  }
  static constexpr std::size_t blocks_kept(double rate) noexcept {
    return static_cast<std::size_t>(rate * seconds_kept) / block + 2;
  }

  // Contour with its knobs in one place, and `curve::level` for them.
  struct setting {
    vtr::audio::chain<8, vtr::contour::enhancer> contour; // as `chain_for` makes it
    double level;
  };
  static std::optional<setting> ready(double rate, unsigned channels, const knobs& how) noexcept {
    const auto shape = curve::of(rate, how);
    struct source {
      vtr::audio::form like;
      vtr::audio::form form() const noexcept { return like; }
    };
    auto made = vtr::audio::chain_for(source{{rate, channels}}, how.enhancer);
    if (!shape || !made)
      return std::nullopt;
    made->set_strength(how.strength); // it glides there in its first 20 ms
    return setting{*made, shape->level()};
  }
  // The place of block `number` in the memory.
  [[nodiscard]] std::span<float> kept(std::size_t number) const noexcept {
    const std::size_t size = block * channels_;
    return memory_.subspan(number % (memory_.size() / size) * size, size);
  }
  // From the oldest block that is still there when the next one has come.
  void begin(const knobs& how) noexcept {
    const std::size_t blocks = memory_.size() / (block * channels_);
    const auto next = ready(rate_, channels_, how);
    VTR_ASSERT(next.has_value()); // the rate was taken, and the knobs are numbers
    coming_ = *next;
    to_hear_ = played_ < blocks ? 0 : played_ + 1 - blocks;
    changing_ = true;
    change_ = glide(0);
    change_.aim(1, glide_);
  }
  // Lets the new filters hear what they have missed, at most so many blocks of it, and says how
  // many. `out` is what they make of the last one.
  std::size_t catch_up(std::span<float> out, std::size_t most) noexcept {
    most = std::min({most, blocks_at_once(rate_), played_ + 1 - to_hear_});
    for (std::size_t n = 0; n < most; ++n, ++to_hear_) {
      std::ranges::copy(kept(to_hear_), out.begin());
      coming_.contour.process(out);
    }
    return most;
  }

  // A block on its way, and the most that it may be turned so that nothing is cut off.
  struct piece {
    std::array<float, block * most_channels> sound{};
    double fits = 1;
    bool silent = true;
  };

  // A number on its way to another in even steps.
  class glide {
  public:
    explicit constexpr glide(double value) noexcept : now_(value), to_(value) {}
    void aim(double value, unsigned frames) noexcept {
      to_ = value;
      step_ = (value - now_) / frames;
      left_ = frames;
    }
    double next() noexcept {
      if (left_ > 0)
        now_ = --left_ == 0 ? to_ : now_ + step_;
      return now_;
    }
    [[nodiscard]] bool moving() const noexcept { return left_ > 0; }

  private:
    double now_, to_, step_ = 0;
    unsigned left_ = 0;
  };

  live(double rate, unsigned channels, const setting& made, std::span<float> memory) noexcept
      : heard_(made), coming_(made), memory_(memory.first(memory_for(rate, channels))), rate_(rate),
        channels_(channels), glide_(static_cast<unsigned>(rate * 0.02)),
        ahead_(std::clamp(static_cast<std::size_t>(rate * 0.01) / block + 1, std::size_t{2},
                          pieces_.size() - 1)),
        rise_(vtr::audio::decibels(6 * block / rate).factor()) {}

  // The oldest block, turned from where the last one ended to where the next may begin.
  void give(std::span<const sound> channels) noexcept {
    const piece& old = pieces_[at_];
    double next = wanted_;
    if (!old.silent)
      next = wanted_ < turn_ ? std::max(wanted_, turn_ / rise_)
                             : std::min({wanted_, turn_ * rise_, old.fits});
    for (std::size_t far = 1; far <= ahead_; ++far) { // in even steps to each one that is louder
      const double fits = pieces_[(at_ + far) % (ahead_ + 1)].fits;
      next = std::min(next, turn_ + (fits - turn_) / static_cast<double>(far));
    }
    const double step = (next - turn_) / block;
    for (std::size_t i = 0; i < block; ++i) {
      const double by = turn_ + step * static_cast<double>(i);
      for (std::size_t c = 0; c < channels_; ++c)
        channels[c][i] = static_cast<float>(by * static_cast<double>(old.sound[i * channels_ + c]));
    }
    turn_ = next;
  }

  setting heard_;
  setting coming_;               // while `changing_`: it catches up, and is then faded to
  std::optional<knobs> waiting_; // the last ones asked for meanwhile
  bool changing_ = false;
  std::span<float> memory_; // the song as it came, a ring of blocks
  std::size_t played_ = 0;  // how many blocks have come
  std::size_t to_hear_ = 0; // the block of them that `coming_` hears next
  double rate_;
  unsigned channels_;
  std::array<piece, 17>
      pieces_{};       // a ring of `ahead_ + 1`: the newest is `ahead_` after the oldest
  std::size_t at_ = 0; // where the next one goes, which is the oldest
  unsigned glide_;     // frames of a change of the switch or the knobs
  std::size_t ahead_;
  glide with_{1}, change_{0}; // how much of Contour is heard, and of it how much of `coming_`
  double rise_;               // the most that the turn grows by in a block
  double turn_ = 1;           // of the last sample given
  double wanted_ = 1;         // where it goes
};
} // namespace wav_app
