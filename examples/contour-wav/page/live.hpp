// Contour while the song plays, with a switch between the song as it is, with Contour, and with an
// ordinary boost as strong (`live`), and what Contour does to each pitch, for the page's pictures
// (`curve`).
//
// They are matched at the middle: 1000 Hz is as loud in all three, so what the switch changes is
// the bass and the treble.
//
// The room: where a boosted sound would pass full scale, all are turned down by the same, which
// does not depend on the switch between Contour and the song. The ordinary boost has a part in it
// from when it is first chosen. How far is known once the whole song was heard at the loudest
// settings of the bass knob and the movement (`visitor::measure_loudest`, then `room_for`), and
// then neither the switch nor these two knobs change the level; the treble has a level of its own
// for each place of its knob, the same for all three. Until then, and always for what that has not
// seen, `live` listens a hundredth of a second ahead and is down before a peak would be cut off. It
// comes up again only to what `make_room` says, and slowly, so the level does not pump.
//
// That is the steady level. At the loud one `audio::headroom` makes room as the song needs it: all
// begin 3 dB down, and sink by 1 dB a second when a peak has no room. It hears all three as one
// sound, the boost too from then on, so they sink together and the switch still compares them at
// one level. A peak that comes before there is room for it is turned down a hundredth of a second
// ahead, in what is heard alone: a boost that nobody hears does not press the song.
//
// No allocation, no lock, nothing thrown.
#pragma once
#include "knobs.hpp"
#include "ordinary.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <span>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/headroom.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/filter_design/response.hpp>

namespace wav_app {
// How far all sounds of a song are to be turned down, in decibels, once the highest sample of the
// loudest of them is known (`visitor::file_peak`, `peak`): 0, or in tenths as few as make it fit.
inline double room_for(double highest) noexcept {
  if (highest <= 1)
    return 0;
  // 20 / ln 10 in tenths. The last term is far above what rounding to a float can add.
  const double tenths = 86.858896380650365530 * vtr::fmath::log(highest) + 1e-3;
  return -static_cast<double>(static_cast<long long>(tenths) + 1) / 10;
}

// How much louder Contour makes each pitch: with the knob where it was set, or, after `move`, where
// it is while it moves by itself.
class curve {
public:
  // `nullopt` for a rate that Contour does not take, or a knob that is no number.
  static std::optional<curve> of(double rate, const knobs& how) noexcept {
    const auto filters = vtr::contour::prepare(rate, {how.bass, how.treble});
    if (!filters)
      return std::nullopt;
    return curve(rate, how, *filters);
  }
  // To the place that `live::place` told. One that is shallower than the setting is the setting,
  // and so is one that is no number.
  void move(double place) noexcept {
    moved_.reset();
    if (place > how_.bass)
      if (const auto made = vtr::contour::moved_to(place, how_.bass, rate_))
        moved_ = *made;
  }
  // In decibels.
  [[nodiscard]] double db(double hz) const noexcept {
    return still_db(hz) + (moved_ ? vtr::filter_design::response_db(*moved_, rate_, hz) : 0);
  }
  // The pitch in the bass that is raised the most, or `nullopt` when none is. To a hundredth of a
  // semitone.
  [[nodiscard]] std::optional<double> top_hz() const noexcept { return top(10, 300); }
  // The same for the treble, up to 20 kHz or what the rate has.
  [[nodiscard]] std::optional<double> treble_top_hz() const noexcept {
    return top(2000, std::min(20000.0, 0.49 * rate_));
  }
  // An ordinary boost as strong as the setting is at 60 Hz, with the same treble. It never moves.
  [[nodiscard]] ordinary plain() const noexcept {
    return ordinary::of(rate_, still_db(bass_hz), how_.treble);
  }

private:
  using sections = std::array<vtr::signal_filter::section_coefficients, 3>;
  curve(double rate, const knobs& how, const sections& filters) noexcept
      : rate_(rate), how_(how), filters_(filters) {}
  [[nodiscard]] double still_db(double hz) const noexcept {
    return vtr::filter_design::response_db(filters_, rate_, hz);
  }
  // The highest place between the two, if it is raised at all and neither end is higher.
  [[nodiscard]] std::optional<double> top(double low, double high) const noexcept {
    constexpr double step = 1.06;
    double best = low, most = db(low);
    for (double hz = low; hz < high;) {
      hz = std::min(hz * step, high);
      if (const double here = db(hz); here > most) {
        most = here;
        best = hz;
      }
    }
    if (best == low || best == high || most < 0.05)
      return std::nullopt;
    double under = best / step, over = std::min(best * step, high);
    while (over > under * 1.0005) {
      const double part = (over - under) / 3;
      if (db(under + part) < db(over - part))
        under += part;
      else
        over -= part;
    }
    return (under + over) / 2;
  }

  double rate_;
  knobs how_;
  sections filters_;
  std::optional<vtr::signal_filter::section_coefficients> moved_; // one more, while it is away
};

// What is heard: the song as it is, with Contour, or with the ordinary boost.
enum class voice : unsigned char { original, contour, boost };
// How they get room: always as much as the loudest settings need, or as the song needs it.
enum class level : unsigned char { steady, loud };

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
    const ordinary plain = curve::of(rate, how)->plain(); // `ready` has taken them
    const auto boost =
        vtr::audio::chain_for(source{{rate, channels}}, plain.treble(), plain.peak());
    const auto room = vtr::audio::chain_for(source{{rate, voices * channels}}, none);
    VTR_ASSERT(boost && room);
    return live(rate, channels, *made, memory, *boost, plain.level(), *room);
  }

  // Heard without a click, within a tenth of a second if `process` may do all it wants. While a
  // knob goes on turning, the sound follows about as often as that. False when a knob is no
  // number, and nothing changes.
  //
  // The deep end of the filters needs most of a second of sound to settle. New ones get it from
  // the memory, faster than it is played, and are then faded to.
  bool set(const knobs& how) noexcept {
    const auto shape = curve::of(rate_, how);
    if (!shape)
      return false;
    if (changing_)
      waiting_ = how;
    else
      begin(how);
    const ordinary plain = shape->plain();
    const bool taken = boost_.set<0>(plain.treble()) && boost_.set<1>(plain.peak());
    VTR_ASSERT(taken); // as the first ones were
    boost_level_.aim(plain.level(), glide_);
    return true;
  }
  // The first is Contour. It goes on in secret, so the switch is heard at once; and so does the
  // boost, from when it is first chosen.
  void hear(voice which) noexcept {
    boosts_ = boosts_ || which == voice::boost;
    with_.aim(which == voice::contour ? 1 : 0, glide_);
    with_boost_.aim(which == voice::boost ? 1 : 0, glide_);
  }

  // The other level is there within half a second. The loud one begins anew when it is chosen, and
  // after two seconds of a pause. A jump to another place of the song keeps it, so that a place
  // that is played again is as loud as before.
  void choose(level which) noexcept {
    if (loud_ == (which == level::loud))
      return;
    loud_ = !loud_;
    boosts_ = true;
    turns_ = static_cast<std::size_t>(rate_ * 0.5) / block + 1;
    begin_loud();
  }

  // All are turned down by so many decibels, 0 or less (`room_for`). The level goes there at 6 dB
  // a second, and at once in silence. Said together with `set`, it is right for the new knobs: what
  // the old ones still need until the new ones are heard is forgotten then.
  void make_room(double db) noexcept {
    wanted_ = std::min(1.0, vtr::audio::decibels(db).factor());
    told_ = wanted_;
    begin_loud();
  }
  // How far all are turned down, or will be in a moment, at the steady level. 0 or less.
  [[nodiscard]] double room_db() const noexcept { return vtr::audio::decibels::of(wanted_).value; }

  // Where Contour's bass knob is just now, which moves by itself unless `movement` is 0
  // (`contour::movement_filter::place`); for `curve::move`.
  [[nodiscard]] double place() const noexcept { return heard_.running<knobs>().place(); }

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
    std::array<float, block * most_channels> third; // NOLINT: written before it is read
    const auto boosted = std::span(third).first(made.size());
    if (boosts_) {
      std::ranges::copy(made, boosted.begin());
      boost_.process(boosted);
      settles_ -= settles_ > 0 ? 1 : 0;
    }
    heard_.process(made);
    std::array<float, block * most_channels> other; // NOLINT: written before it is read
    const auto next = std::span(other).first(made.size());
    const std::size_t more = changing_ ? catch_up(next, std::max(most, std::size_t{2})) : 0;
    const bool fades = changing_ && to_hear_ > played_; // `next` is the newest block
    const bool sinks = loud_ || turns_ > 0;
    std::array<float, block * voices * most_channels> each; // NOLINT: written before it is read
    const std::array<glide, 2> parts{with_, with_boost_};   // of the switch, for `sink`
    double peak = 0;
    for (std::size_t i = 0; i < block; ++i) {
      const double part = with_.next(), changed = fades ? change_.next() : 0;
      const double boost_part = with_boost_.next(), boost_level = boost_level_.next();
      for (std::size_t c = 0; c < channels_; ++c) {
        float& kept = now.sound[i * channels_ + c];
        const double was = static_cast<double>(kept);
        double is = static_cast<double>(made[i * channels_ + c]);
        if (fades)
          is += changed * (static_cast<double>(next[i * channels_ + c]) - is);
        // The boost asks for room once it has settled, or as soon as it is heard.
        const bool counts = boosts_ && (settles_ == 0 || boost_part > 0);
        const double boost =
            counts ? static_cast<double>(boosted[i * channels_ + c]) * boost_level : was;
        peak = std::max({peak, vtr::fmath::fabs(was), vtr::fmath::fabs(is)});
        double heard = was + part * (is - was);
        if (sinks) {
          float* const at = &each[(i * channels_ + c) * voices];
          at[0] = kept;
          at[1] = static_cast<float>(is);
          at[2] = static_cast<float>(boost);
        }
        if (counts) { // the parts are never more than 1 together: both glide in the same steps
          peak = std::max(peak, vtr::fmath::fabs(boost));
          heard += boost_part * (boost - was);
        }
        kept = static_cast<float>(heard);
      }
    }
    now.silent = peak < 1e-5; // 100 dB below full scale
    now.fits = fits(peak);
    wanted_ = std::min(wanted_, now.fits);
    if (sinks)
      now.fits = fits(sink(std::span(each).first(voices * made.size()), parts, now.sound));
    at_ = (at_ + 1) % (ahead_ + 1);
    ++played_;
    if (fades && !change_.moving()) {
      heard_ = coming_;
      changing_ = false;
      if (waiting_)
        begin(*waiting_);
      else if (told_)
        wanted_ = *told_;
      waiting_.reset();
    }
    give(channels);
    return 1 + more;
  }

private:
  static constexpr double just_below_one = 1 - 1e-6;
  static double fits(double peak) noexcept {
    return std::min(1.0, just_below_one / std::max(peak, 1e-9));
  }
  static constexpr unsigned voices = 3; // that sink as one
  // Changes no bit.
  static constexpr vtr::audio::headroom none{.begins = vtr::audio::decibels(0),
                                             .a_second = vtr::audio::decibels(0)};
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

  // The form of the song, for `chain_for`, which makes chains with room for 8 channels.
  struct source {
    vtr::audio::form like;
    [[nodiscard]] vtr::audio::form form() const noexcept { return like; }
  };
  using plain_filters = vtr::audio::chain<8, vtr::contour::enhancer, vtr::audio::filter<>>;
  using setting = vtr::audio::chain<8, knobs>; // Contour with its knobs in one place
  using sinking = vtr::audio::chain<8, vtr::audio::headroom>;
  static std::optional<setting> ready(double rate, unsigned channels, const knobs& how) noexcept {
    const auto made = vtr::audio::chain_for(source{{rate, channels}}, how);
    if (!made)
      return std::nullopt;
    return *made;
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
      coming_.process(out);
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

  live(double rate, unsigned channels, const setting& made, std::span<float> memory,
       const plain_filters& boost, double boost_level, const sinking& room) noexcept
      : heard_(made), coming_(made), memory_(memory.first(memory_for(rate, channels))), rate_(rate),
        channels_(channels), glide_(static_cast<unsigned>(rate * 0.02)),
        ahead_(std::clamp(static_cast<std::size_t>(rate * 0.01) / block + 1, std::size_t{2},
                          pieces_.size() - 1)),
        rise_(vtr::audio::decibels(6 * block / rate).factor()),
        quick_(vtr::audio::decibels(40 * block / rate).factor()), boost_(boost),
        boost_level_(boost_level), settles_(blocks_kept(rate)), room_(room) {}

  // The oldest block, turned from where the last one ended to where the next may begin.
  void give(std::span<const sound> channels) noexcept {
    const piece& old = pieces_[at_];
    const double to = loud_ ? 1 : wanted_, rise = loud_ || turns_ > 0 ? quick_ : rise_;
    turns_ -= turns_ > 0 ? 1 : 0;
    double next = to;
    if (!old.silent)
      next = to < turn_ ? std::max(to, turn_ / rise) : std::min({to, turn_ * rise, old.fits});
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

  // Never softer than the steady level, where that is known and less than 3 dB down.
  void begin_loud() noexcept {
    const vtr::audio::headroom usual;
    const double needs = told_ ? -vtr::audio::decibels::of(*told_).value : usual.begins.value;
    const vtr::audio::headroom loud{
        .begins = vtr::audio::decibels(std::clamp(needs, 0.0, usual.begins.value))};
    const bool taken = room_.set(loud_ ? loud : none).has_value();
    VTR_ASSERT(taken);
  }
  // Takes the voices of a block, side by side in `each`, down as one, and mixes what is heard of
  // them into `heard`. Returns its highest sample.
  double sink(std::span<float> each, std::array<glide, 2> parts, std::span<float> heard) noexcept {
    room_.process(each);
    double peak = 0;
    for (std::size_t i = 0; i < block; ++i) {
      const double contour = parts[0].next(), boost = parts[1].next();
      for (std::size_t c = 0; c < channels_; ++c) {
        const float* const at = &each[(i * channels_ + c) * voices];
        const auto was = static_cast<double>(at[0]);
        const double sample = was + contour * (static_cast<double>(at[1]) - was) +
                              boost * (static_cast<double>(at[2]) - was);
        peak = std::max(peak, vtr::fmath::fabs(sample));
        heard[i * channels_ + c] = static_cast<float>(sample);
      }
    }
    return peak;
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
  glide with_{1}, change_{0};  // how much of Contour is heard, and of it how much of `coming_`
  double rise_, quick_;        // the most that the turn grows by in a block: steady, and loud
  double turn_ = 1;            // of the last sample given
  double wanted_ = 1;          // where it goes
  std::optional<double> told_; // by `make_room`
  plain_filters boost_;        // the ordinary boost; it runs once `boosts_`
  bool boosts_ = false;        // it was chosen; from then on it runs, and has its part in the room
  glide with_boost_{0};        // how much of it is heard
  glide boost_level_;          // `ordinary::level`
  std::size_t settles_;        // for so many blocks more, from when it first runs
  bool loud_ = false;          // `level`
  std::size_t turns_ = 0;      // for so many blocks more the level is on its way to the other one
  sinking room_;               // of the loud one, for all three as one sound
};
} // namespace wav_app
