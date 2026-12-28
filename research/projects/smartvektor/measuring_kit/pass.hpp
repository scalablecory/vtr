// One sound played through a card and recorded meanwhile, so that nobody is hurt by it. Before
// anything loud:
//
//   1. two seconds in which nothing plays: something that sounds at the input already ends it;
//   2. one soft and short tone (-40 dB). When it does not come back, nothing else is played. When
//      it comes back twice, Windows or the driver plays the input again, and a cable makes a loop
//      of that;
//   3. everything rises out of silence, by 50 dB in `rise_seconds` of sound that can be heard. A
//      sound that begins with silence, or with a soft part, rises only when it has become loud.
//
// While it plays, any of these ends it at once: a key; Windows' volume or mute, when somebody
// changes it; an input far louder than what is played; lost sound. No sample leaves that is beyond
// full scale or no number.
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
  not_heard,   // the soft tone did not come back
  second_copy, // it came back twice
  howl,        // the input is far louder than what is played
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
  bool again = false;         // from the beginning until it is stopped
  double most_seconds = 600;  // then it ends all the same
  double after = 1.5;         // seconds to record after the end
  bool deaf = false;          // go on when the soft tone does not come back
  double more_at_most = 20;   // dB that the bass may come louder than 1 kHz; beyond is a howl
  double volume_at_most = std::numeric_limits<double>::infinity(); // Windows' own, dB
};

namespace detail {
inline constexpr double tone_hz = 440, announced_seconds = 3; // with its end
inline constexpr double probe_hz = 1000, probe_peak = 0.01, probe_seconds = 0.03;
inline constexpr double listen_seconds = 2;

template <std::size_t Many>
std::array<double, Many> quiet() {
  std::array<double, Many> out{};
  out.fill(-200);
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

// How strong the soft tone is in a recording, each 5 ms, in the channel where it is strongest.
inline signal probe_strength(const std::vector<float>& all, unsigned channels, double rate,
                             double from, double to) {
  const auto window = static_cast<std::size_t>(0.02 * rate), hop = window / 4;
  signal out, one(window);
  const std::size_t frames = all.size() / channels;
  for (auto at = static_cast<std::size_t>(from * rate);
       at + window <= std::min(frames, static_cast<std::size_t>(to * rate)); at += hop) {
    double most = 0;
    for (unsigned c = 0; c < std::min(channels, 2U); ++c) {
      for (std::size_t i = 0; i < window; ++i)
        one[i] = all[(at + i) * channels + c];
      most = std::max(most, std::abs(tone_in(one, 0, probe_hz, rate)));
    }
    out.push_back(most);
  }
  return out;
}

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
    began_ = took_at_ = came_at_ = looked_ = card_.seconds();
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
    if (how_.again && now - began_ > how_.most_seconds)
      end(ending::itself);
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
      // How much louder it comes than the loudest that was played in the last two seconds. What the
      // unit cannot add does not come from here. While somebody turns the unit's volume, it is
      // more than a hand does within three tenths of a second. And no tone or music that fits into
      // the input stays above -3 dB: it is cut off there.
      const double more = level - std::max(*std::ranges::max_element(lately_), -50.);
      const double before =
          how_.again ? *std::ranges::max_element(mores_.begin(), mores_.end() - 3) : input_db_;
      std::ranges::rotate(mores_, mores_.begin() + 1);
      mores_.back() = more;
      const bool too_loud = level > -30 && more > before + how_.more_at_most;
      loud_for_ = too_loud || level > -2.8 ? loud_for_ + 1 : 0;
      if (loud_for_ >= 2)
        end(ending::howl, level);
    });
    if (stage_ == stage::listening && seconds_recorded() >= detail::listen_seconds) {
      stage_ = stage::asking;
      asked_at_ = seconds_recorded();
    } else if (stage_ == stage::asking) {
      answer();
    } else if (how_.again) { // the last seconds say how loud it is, and nobody needs hours of it
      const auto most = static_cast<std::size_t>(20 * out_.recorded.rate) * out_.recorded.channels;
      auto& all = out_.recorded.samples;
      if (all.size() > most)
        all.erase(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(most / 2));
    }
  }

  // Has the soft tone come back, and once? It is asked until 0.8 s after it came.
  void answer() {
    const double now = seconds_recorded();
    if (now - looked_at_ < 0.1)
      return;
    looked_at_ = now;
    const auto strength = [&](double from, double to) {
      return detail::probe_strength(out_.recorded.samples, out_.recorded.channels,
                                    out_.recorded.rate, from, to);
    };
    const auto quiet = strength(detail::listen_seconds - 1, detail::listen_seconds);
    const double enough =
        std::max(1e-6, 4 * *std::ranges::max_element(quiet)); // and what nothing alone gives
    const auto all = strength(asked_at_, now);
    const auto first = std::ranges::find_if(all, [&](double x) { return x > enough; });
    if (first == all.end()) {
      if (now - asked_at_ < 2.5)
        return;
      if (!how_.deaf)
        end(ending::not_heard);
      go_on(now);
      return;
    }
    constexpr double hop = 0.005;
    if (static_cast<double>(all.end() - first) * hop < 0.8)
      return;
    const auto top = std::max_element(first, first + 12);
    input_db_ = db(*top / detail::probe_peak);
    // Of the tone itself nothing is left 25 ms after its middle.
    for (auto it = top + 6; it != all.end(); ++it)
      if (*it > std::max(enough, 0.03 * *top)) {
        const auto late = std::max_element(it, std::min(it + 12, all.end()));
        end(ending::second_copy, static_cast<double>(late - top) * hop * 1000);
        return;
      }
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
      for (std::size_t i = probed_; i < length && i - probed_ < most; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(length);
        some_[2 * (i - probed_)] = some_[2 * (i - probed_) + 1] =
            static_cast<float>(detail::probe_peak * (0.5 - 0.5 * std::cos(2 * pi * t)) *
                               std::sin(2 * pi * detail::probe_hz * static_cast<double>(i) / fs));
      }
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
    if (played_ == ready_.size() / 2) {
      if (how_.again)
        played_ = 0;
      else
        stage_ = stage::ended, ended_ = now;
    }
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
  std::array<double, 20> lately_ = detail::quiet<20>(); // tenths of a second that were played, dB
  std::size_t next_ = 0, played_ = 0, probed_ = 0, recorded_ = 0;
  std::array<double, 30> mores_ =
      detail::quiet<30>(); // how much louder each tenth came than played, dB
  int tenths_ = 0, loud_for_ = 0;
  stage stage_ = stage::listening;
  bool over_ = false;
  // Seconds of the card's clock, and then of the recording.
  double began_ = 0, took_at_ = 0, came_at_ = 0, looked_ = 0, ended_ = 0;
  double asked_at_ = 0, looked_at_ = 0, began_sounding_ = 0;
  double input_db_ = 0; // how much louder than played it is recorded, at 1 kHz
};

// Plays `sound` (left and right in turn, at 48 kHz) and records meanwhile. `stop` is asked again
// and again.
inline std::expected<passage, mishap> pass(sound_card& card, const chosen& which,
                                           const std::vector<float>& sound, const manner& how,
                                           const std::function<bool()>& stop) {
  return passing(card, sound, how, stop).run(which);
}
} // namespace kit
