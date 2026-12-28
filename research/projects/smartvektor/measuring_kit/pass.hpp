// One sound played through a card and recorded. Nobody wears headphones on the unit then; what is
// here protects the unit, and whoever forgot. Before anything loud:
//
//   1. two seconds in which nothing plays: something that sounds at the input already ends it;
//   2. one soft and short sweep (-40 dB, 30 ms). When it does not come back, nothing else is
//      played. When it comes back twice, however softly, Windows or the driver plays the input
//      again, and the cable makes a loop of that. A copy sooner than 0.4 ms is not told from the
//      sound itself;
//
// Everything rises out of silence, by 50 dB in `rise_seconds` of sound that can be heard. A sound
// that begins with silence, or with a soft part, rises only when it has become loud.
//
// While it plays, any of these ends it at once: a key; Windows' volume or mute, when somebody
// changes it; an input louder than what is played can make it; a chirp that comes back louder than
// the first of its kind, as when somebody turns the unit up, or a first one that is louder than the
// soft sweep promised; lost sound. No sample leaves that is beyond full scale or no number.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <expected>
#include <functional>
#include <limits>
#include <span>
#include <vector>
#include <vtr/wav/file.hpp>

#include "card.hpp"
#include "fourier.hpp"

namespace kit {
enum class ending {
  itself,
  pressed,     // a key
  muted,       // it was before the beginning, and nothing was played
  too_high,    // Windows' volume is above what was allowed, and nothing was played
  sounding,    // something was at the input before anything was played
  not_heard,   // the soft sweep did not come back
  second_copy, // it came back twice
  howl,        // the input is louder than what is played can make it
  volume,      // Windows' volume or mute was changed while it played
  gap,         // sound was lost
};
struct passage { // one sound that went through
  vtr::wav::sound recorded;
  opened how;
  ending why = ending::itself;
  double value = 0; // of `second_copy` how late it was, ms; of `sounding` how loud, dB
};
struct manner {
  double rise_seconds = 2.5;
  double announced_db = -300; // the peak of a tone that rises before the sound; none far below
  double after = 1.5;         // seconds to record after the end
  // How much louder than the soft sweep promised it may come, dB; beyond is a howl, or somebody
  // turns the unit up.
  double more_at_most = 10;
  // From here to there in the sound, seconds, `learn_at_most` holds in its place: a sweep through
  // all pitches says how much the unit adds to its loudest one. After it the limit is 6 dB above
  // that, but never below the other.
  double learn_from = 0, learn_to = 0, learn_at_most = 26;
  std::vector<double> marks = {}; // when the chirps begin that are all alike, seconds
  double copy_at_most = 0.03;     // of the soft sweep that comes back a second time
  double volume_at_most = std::numeric_limits<double>::infinity(); // Windows' own, dB
};

namespace detail {
inline constexpr double tone_hz = 440, announced_seconds = 3; // with its end
inline constexpr double probe_from = 1000, probe_to = 7000, probe_peak = 0.01, probe_seconds = 0.03;
inline constexpr double listen_seconds = 2;

inline double probe(double t) {
  if (t < 0 || t >= probe_seconds)
    return 0;
  const double turns = probe_from * t + (probe_to - probe_from) * t * t / (2 * probe_seconds);
  return probe_peak * (0.5 - 0.5 * std::cos(2 * pi * t / probe_seconds)) * std::sin(2 * pi * turns);
}
// How much of the soft sweep began to come back at each moment, against what was played: a copy is
// a hump 0.4 ms to both sides of its moment.
inline signal copies_in(std::span<const double> x, double rate) {
  const auto length = static_cast<std::size_t>(probe_seconds * rate);
  const std::size_t n = power_of_two(x.size() + length);
  signal sent(length);
  for (std::size_t i = 0; i < length; ++i)
    sent[i] = probe(static_cast<double>(i) / rate);
  auto p = transformed(sent, n);
  const auto y = transformed(x, n);
  double most = 0, whole = 0;
  for (const auto& each : p)
    most = std::max(most, std::norm(each));
  for (std::size_t i = 0; i < n; ++i) {
    const double hz = pitch_of(i, n, rate);
    const double part = (hz - probe_from) / (probe_to - probe_from);
    const double w = part <= 0 || part >= 1 ? 0 : 0.5 - 0.5 * std::cos(2 * pi * part);
    whole += w / static_cast<double>(n);
    p[i] = w * y[i] * std::conj(p[i]) / (std::norm(p[i]) + 1e-3 * most);
  }
  transform(p, true);
  signal out(x.size());
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = std::abs(p[i]) / whole;
  return out;
}
// Rises by 50 dB, and only while there is sound that can be heard, within 26 dB of the loudest.
class rising {
public:
  rising(double seconds, double loudest, double rate)
      : block_(static_cast<std::size_t>(rate / 100)), step_(50 / (seconds * 100)),
        heard_(0.05 * loudest) {}
  // `x` is left and right in turn, and follows on what came before.
  void through(std::span<float> x) {
    for (std::size_t i = 0; i + 1 < x.size(); i += 2) {
      if (at_ >= 0)
        return;
      if (count_ == block_) {
        from_ = at_;
        at_ += top_ > heard_ ? step_ : 0;
        count_ = 0, top_ = 0;
      }
      top_ = std::max({top_, std::fabs(double(x[i])), std::fabs(double(x[i + 1]))});
      ++count_;
      const double part = static_cast<double>(count_) / static_cast<double>(block_);
      const auto gain = static_cast<float>(from_db(std::min(0., from_ + (at_ - from_) * part)));
      x[i] *= gain, x[i + 1] *= gain;
    }
  }

private:
  std::size_t block_, count_ = 0;
  double step_, heard_, top_ = 0, from_ = -50, at_ = -50;
};

// How loud the last tenth of a second was, again and again, dB; a card's own offset is no sound.
class meter {
public:
  meter(double rate, unsigned channels)
      : channels_(channels), most_(static_cast<std::size_t>(rate / 10) * channels),
        sums_(2 * channels) {}
  // Calls `each` with the level of every tenth of a second that has become full.
  void look(std::span<const float> x, auto&& each) {
    for (const float value : x) {
      const std::size_t c = count_ % channels_;
      sums_[2 * c] += value, sums_[2 * c + 1] += double(value) * value;
      if (++count_ < most_)
        continue;
      const double many = static_cast<double>(most_ / channels_);
      double top = 0;
      for (std::size_t k = 0; k < channels_; ++k)
        top = std::max(top, sums_[2 * k + 1] / many - std::pow(sums_[2 * k] / many, 2));
      std::ranges::fill(sums_, 0);
      count_ = 0;
      each(10 * std::log10(top + 1e-20));
    }
  }

private:
  std::size_t channels_, most_, count_ = 0;
  signal sums_;
};
} // namespace detail

// The whole of one sound. The card is closed afterwards, whatever happened.
class passing {
public:
  passing(sound_card& card, const std::vector<float>& sound, const manner& how,
          const std::function<bool()>& stop)
      : card_(card), how_(how), stop_(stop), sound_(sound) {}
  passing(const passing&) = delete;
  ~passing() { card_.close(); }

  std::expected<passage, mishap> run(const chosen& which) {
    const auto open = card_.open(which);
    if (!open)
      return std::unexpected(open.error());
    out_.how = *open;
    out_.recorded.rate = open->record_rate;
    out_.recorded.channels = open->record_channels;
    if (open->set.muted || open->set.volume_db > how_.volume_at_most) {
      out_.why = open->set.muted ? ending::muted : ending::too_high;
      return std::move(out_);
    }
    prepare();
    if (const auto started = card_.start(); !started)
      return std::unexpected(started.error());
    took_at_ = came_at_ = looked_ = card_.seconds();
    (void)card_.skipped(); // the beginning is one
    while (!over_) {
      if (const auto done = once(); !done) {
        card_.hush();
        return std::unexpected(done.error());
      }
      if (!over_)
        card_.wait();
    }
    if (out_.why != ending::itself)
      card_.hush();
    return std::move(out_);
  }

private:
  enum class stage { listening, asking, sounding, ended };
  using done = std::expected<void, mishap>;

  void prepare() {
    const double fs = out_.how.play_rate;
    ready_ = for_rate(sound_, rate, fs);
    double loudest = 0;
    for (float& x : ready_) {
      x = std::isfinite(x) ? std::clamp(x, -1.F, 1.F) : 0;
      loudest = std::max(loudest, std::fabs(double(x)));
    }
    if (how_.announced_db > -100) {
      const auto much = static_cast<std::size_t>(detail::announced_seconds * fs);
      std::vector<float> first(2 * much);
      for (std::size_t i = 0; i < much; ++i) {
        const double t = static_cast<double>(i) / fs;
        const double end = std::clamp((detail::announced_seconds - 0.2 - t) / 0.1, 0., 1.);
        first[2 * i] = first[2 * i + 1] = static_cast<float>(
            from_db(how_.announced_db) * end * std::sin(2 * pi * detail::tone_hz * t));
      }
      loudest = from_db(how_.announced_db);
      ready_.insert(ready_.begin(), first.begin(), first.end());
    }
    rise_ = detail::rising(how_.rise_seconds, loudest, fs);
    given_ = detail::meter(fs, 2);
    came_ = detail::meter(out_.recorded.rate, out_.recorded.channels);
  }

  void end(ending why, double value = 0) {
    if (!over_)
      out_.why = why, out_.value = value;
    over_ = true;
  }

  // One look at everything, some hundred times a second.
  done once() {
    if (stop_ && stop_()) {
      end(ending::pressed);
      return {};
    }
    const double now = card_.seconds();
    if (stage_ == stage::sounding && now - looked_ > 0.4)
      end(ending::gap); // the output ran dry, and would go on in the middle
    looked_ = now;
    const auto set = card_.volume();
    if (!set)
      return std::unexpected(set.error());
    if (set->muted || std::fabs(set->volume_db - out_.how.set.volume_db) > 0.05)
      end(ending::volume, set->volume_db - out_.how.set.volume_db);
    if (over_)
      return {};
    const std::size_t before = out_.recorded.samples.size();
    if (const auto got = card_.record(out_.recorded.samples); !got)
      return got;
    const auto fresh = std::span(out_.recorded.samples).subspan(before);
    recorded_ += fresh.size() / out_.recorded.channels;
    if (!fresh.empty())
      came_at_ = now;
    if (card_.skipped() && stage_ == stage::sounding)
      end(ending::gap);
    hear(fresh);
    if (over_)
      return {};
    if (const auto fed = feed(now); !fed)
      return fed;
    // A device that says nothing, neither sound nor failure, must not hold the evening up.
    if (now - std::min(took_at_, came_at_) > 5)
      return std::unexpected(mishap::silent_card);
    if (stage_ == stage::ended && now - ended_ >= how_.after &&
        seconds_recorded() - began_sounding_ >=
            static_cast<double>(ready_.size() / 2) / out_.how.play_rate + how_.after)
      end(ending::itself);
    return {};
  }

  [[nodiscard]] double seconds_recorded() const {
    return static_cast<double>(recorded_) / out_.recorded.rate;
  }

  void hear(std::span<const float> fresh) {
    came_.look(fresh, [&](double level) {
      if (stage_ == stage::listening || stage_ == stage::asking) {
        // The first half second may have the click of a device that wakes up.
        if (++tenths_ > 5 && level > -40)
          end(ending::sounding, level);
        return;
      }
      // Against the loudest that was played in the last two seconds, and never against what came
      // before: a slow howl would carry that along. And no tone or music that fits into the input
      // stays above -3 dB: it is cut off there.
      const double more = level - std::max(*std::ranges::max_element(lately_), -50.) - input_db_;
      const double at = seconds_recorded() - began_sounding_ - before_it();
      const bool learns = at > how_.learn_from && at < how_.learn_to;
      if (learns)
        adds_ = std::max(adds_, more);
      const double at_most = learns ? how_.learn_at_most : std::max(how_.more_at_most, adds_ + 6);
      const bool too_loud = level > -30 && more > at_most;
      loud_for_ = too_loud || level > -2.8 ? loud_for_ + 1 : 0;
      if (loud_for_ >= 2)
        end(ending::howl, level);
    });
    if (stage_ == stage::listening && seconds_recorded() >= detail::listen_seconds) {
      stage_ = stage::asking;
      asked_at_ = seconds_recorded();
    } else if (stage_ == stage::asking) {
      answer();
    } else if (stage_ == stage::sounding || stage_ == stage::ended) {
      compare_marks();
    }
  }
  // The seconds of the tone that comes before the sound.
  [[nodiscard]] double before_it() const {
    return how_.announced_db > -100 ? detail::announced_seconds : 0;
  }

  // The louder channel of `x` from here to there, seconds, dB.
  static double level_between(std::span<const float> x, std::size_t many, double fs, double from,
                              double to) {
    double most = 0;
    for (std::size_t c = 0; c < many; ++c) {
      double sum = 0, power = 0, count = 0;
      const auto end = std::min(static_cast<std::size_t>(to * fs), x.size() / many);
      for (auto i = static_cast<std::size_t>(from * fs); i < end; ++i) {
        const double value = x[i * many + c];
        sum += value, power += value * value, ++count;
      }
      if (count > 0)
        most = std::max(most, power / count - std::pow(sum / count, 2));
    }
    return 10 * std::log10(most + 1e-20);
  }

  // Each chirp that has come back against the first: 6 dB are more than a unit does by itself to
  // one that is always as loud, and less than a hand at its volume that does harm. The first is
  // compared with what the soft sweep promised, for a hand between the two.
  void compare_marks() {
    const double around = 0.05;
    while (marked_ < how_.marks.size()) {
      const double from = before_it() + how_.marks[marked_] - around;
      const double to = from + mark_seconds + 2 * around, came = began_sounding_ + late_;
      if (came + to > seconds_recorded())
        return;
      const double level = level_between(out_.recorded.samples, out_.recorded.channels,
                                         out_.recorded.rate, came + from, came + to);
      const double promised = level_between(ready_, 2, out_.how.play_rate, from, to) + input_db_;
      if (++marked_ == 1)
        first_mark_db_ = level;
      if (level > std::max(first_mark_db_, -60.) + 6 ||
          (marked_ == 1 && level > std::max(promised, -60.) + how_.more_at_most))
        end(ending::howl, level);
    }
  }

  // Has the soft sweep come back, and once? It is asked until 0.8 s after it came.
  void answer() {
    const double now = seconds_recorded(), fs = out_.recorded.rate;
    if (now - looked_at_ < 0.25)
      return;
    looked_at_ = now;
    const auto copies = [&](unsigned c, double from, double to) {
      const std::size_t many = out_.recorded.channels;
      signal x;
      for (auto i = static_cast<std::size_t>(from * fs); i < static_cast<std::size_t>(to * fs); ++i)
        x.push_back(out_.recorded.samples[i * many + c]);
      return detail::copies_in(x, fs);
    };
    bool came = false;
    for (unsigned c = 0; c < std::min(out_.recorded.channels, 2U); ++c) {
      // What nothing alone gives.
      const auto quiet = copies(c, detail::listen_seconds - 1, detail::listen_seconds);
      const double enough = std::max(1e-4, 2 * *std::ranges::max_element(quiet));
      const auto all = copies(c, asked_at_, now);
      const double most = *std::ranges::max_element(all);
      if (most <= enough)
        continue;
      came = true;
      const auto near = static_cast<std::ptrdiff_t>(0.0004 * fs);
      const auto rises =
          std::ranges::find_if(all, [&](double x) { return x > std::max(enough, 0.1 * most); });
      const auto top = std::max_element(rises, std::min(rises + 2 * near, all.end()));
      if (static_cast<double>(all.end() - top) < 0.8 * fs)
        return; // not all of it is there yet
      if (db(*top) > input_db_)
        input_db_ = db(*top), late_ = static_cast<double>(top - all.begin()) / fs;
      for (auto it = top + near; it < all.end(); ++it) {
        // Within a millisecond a filter may still ring.
        const bool soon = static_cast<double>(it - top) < 0.001 * fs;
        if (*it <= std::max(enough, (soon ? 3 : 1) * how_.copy_at_most * *top))
          continue;
        const auto late = std::max_element(it, std::min(it + near, all.end()));
        end(ending::second_copy, 1000 * static_cast<double>(late - top) / fs);
        return;
      }
    }
    if (!came && now - asked_at_ < 2.5)
      return;
    if (!came)
      end(ending::not_heard);
    go_on(now);
  }
  void go_on(double now) {
    stage_ = stage::sounding;
    began_sounding_ = now;
  }

  done feed(double now) {
    const double fs = out_.how.play_rate;
    // A quarter of a second at a time: more than any wait, at every rate.
    const auto most = static_cast<std::size_t>(fs / 4);
    some_.assign(2 * most, 0);
    std::size_t much = most;
    if (stage_ == stage::asking) {
      const auto length = static_cast<std::size_t>(detail::probe_seconds * fs);
      for (std::size_t i = probed_; i < length && i - probed_ < most; ++i)
        some_[2 * (i - probed_)] = some_[2 * (i - probed_) + 1] =
            static_cast<float>(detail::probe(static_cast<double>(i) / fs));
    } else if (stage_ == stage::sounding) {
      much = std::min(most, ready_.size() / 2 - played_);
      std::copy_n(ready_.begin() + static_cast<std::ptrdiff_t>(2 * played_), 2 * much,
                  some_.begin());
    }
    auto part = std::span(some_).first(2 * much);
    auto risen = rise_;
    if (stage_ == stage::sounding)
      risen.through(part);
    const auto taken = card_.play(part);
    if (!taken)
      return std::unexpected(taken.error());
    if (*taken > 0)
      took_at_ = now;
    part = part.first(2 * *taken);
    given_.look(part, [&](double level) { lately_[next_++ % lately_.size()] = level; });
    if (stage_ == stage::asking)
      probed_ += *taken;
    if (stage_ != stage::sounding)
      return {};
    // The rise goes on from what was really taken.
    if (*taken == much) {
      rise_ = risen;
    } else {
      some_.assign(ready_.begin() + static_cast<std::ptrdiff_t>(2 * played_),
                   ready_.begin() + static_cast<std::ptrdiff_t>(2 * (played_ + *taken)));
      rise_.through(some_);
    }
    played_ += *taken;
    if (played_ == ready_.size() / 2)
      stage_ = stage::ended, ended_ = now;
    return {};
  }

  sound_card& card_;
  manner how_;
  const std::function<bool()>& stop_;
  const std::vector<float>& sound_;
  passage out_;
  std::vector<float> ready_, some_; // at the card's rate; and what it is given next
  detail::rising rise_{1, 1, 48000};
  detail::meter given_{48000, 2}, came_{48000, 2};
  std::vector<double> lately_ = std::vector(20, -200.); // tenths of a second that were played, dB
  std::size_t next_ = 0, played_ = 0, probed_ = 0, recorded_ = 0;
  int tenths_ = 0, loud_for_ = 0;
  stage stage_ = stage::listening;
  bool over_ = false;
  // Seconds of the card's clock, and then of the recording.
  double took_at_ = 0, came_at_ = 0, looked_ = 0, ended_ = 0;
  double asked_at_ = 0, looked_at_ = 0, began_sounding_ = 0;
  double input_db_ = -200; // how much louder than played the soft sweep was recorded
  double late_ = 0;        // how many seconds after it was given to the card
  double adds_ = 0;        // dB beyond that, at the pitch that the unit makes loudest
  std::size_t marked_ = 0; // chirps that were compared
  double first_mark_db_ = 0;
};

// Plays `sound` (left and right in turn, at 48 kHz) and records meanwhile. `stop` is asked again
// and again.
inline std::expected<passage, mishap> pass(sound_card& card, const chosen& which,
                                           const std::vector<float>& sound, const manner& how,
                                           const std::function<bool()>& stop) {
  return passing(card, sound, how, stop).run(which);
}
} // namespace kit
