// A sound card as the measuring program needs it, and one sound played and recorded through it.
// windows_card.hpp is the real one; the tests have one of their own.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <expected>
#include <functional>
#include <span>
#include <string>
#include <vector>
#include <vtr/signal_resample/resampler.hpp>
#include <vtr/wav/file.hpp>

#include "score.hpp"

namespace kit {
struct endpoint {
  std::string id, name;
};
struct chosen { // the two that the person has said yes to
  endpoint output, input;
};
enum class mishap {
  no_output,
  no_input,
  refused,     // Windows does not let the program record (its privacy settings)
  in_use,      // another program has the device for itself
  unfit,       // a kind of sample that this cannot read
  gone,        // unplugged, or its format was changed
  silent_card, // it takes or gives nothing any more
};
struct opened {
  double play_rate = 48000, record_rate = 48000;
  unsigned record_channels = 2;
  bool raw_output = false, raw_input = false; // past the driver's effects
  double volume_db = 0;                       // Windows' own, of the output; only read
  bool muted = false;
};

// Nothing of it is called before the person has said yes, but for `defaults`, which opens nothing.
class sound_card {
public:
  virtual ~sound_card() = default;
  // The output and the input that Windows uses now.
  virtual std::expected<chosen, mishap> defaults() = 0;
  // Those two and no others, whatever the default is by now. What was open is closed.
  virtual std::expected<opened, mishap> open(const chosen& which) = 0;
  // From here on the input records and the output takes sound.
  virtual std::expected<void, mishap> start() = 0;
  // Takes as many frames of left and right as there is room for now, and says how many.
  virtual std::expected<std::size_t, mishap> play(std::span<const float> sound) = 0;
  // Appends what was recorded since the last call, all channels in turn.
  virtual std::expected<void, mishap> record(std::vector<float>& to) = 0;
  // Returns when there may be something to do, after some milliseconds.
  virtual void wait() = 0;
  [[nodiscard]] virtual double seconds() const = 0; // a clock that runs on
  virtual void close() noexcept = 0;
};

struct passage { // one sound that went through
  vtr::wav::sound recorded;
  opened how;
  bool stopped = false; // by the person
};
struct manner {
  bool again = false;      // from the beginning until it is stopped
  double fade_seconds = 0; // it begins softly
  double after = 1.5;      // seconds to record after the end
};

inline std::vector<float> in_turn(const stereo& sound) {
  std::vector<float> out(2 * sound[0].size());
  for (std::size_t i = 0; i < sound[0].size(); ++i)
    out[2 * i] = static_cast<float>(sound[0][i]), out[2 * i + 1] = static_cast<float>(sound[1][i]);
  return out;
}
inline std::vector<float> for_rate(const std::vector<float>& sound, double from, double to) {
  if (from == to)
    return sound;
  vtr::signal_resample::resampler<2> converter(from, to, 2);
  std::vector<float> out(converter.length(sound.size() / 2) * 2);
  const auto done = converter.process(sound, out);
  converter.end(std::span(out).subspan(done.given * 2));
  return out;
}

// Plays `sound` (left and right in turn, at 48 kHz) and records meanwhile. `stop` is asked again
// and again. The card is closed afterwards, whatever happened.
inline std::expected<passage, mishap> pass(sound_card& card, const chosen& which,
                                           const std::vector<float>& sound, const manner& how,
                                           const std::function<bool()>& stop) {
  struct closing {
    sound_card& card;
    ~closing() { card.close(); }
  } const at_the_end{card};
  const auto open = card.open(which);
  if (!open)
    return std::unexpected(open.error());
  const auto ready = for_rate(sound, rate, open->play_rate);
  const std::size_t frames = ready.size() / 2;
  passage out{.recorded = {}, .how = *open};
  out.recorded.rate = open->record_rate;
  out.recorded.channels = open->record_channels;
  if (const auto started = card.start(); !started)
    return std::unexpected(started.error());
  // A device that says nothing, neither sound nor failure, must not hold the evening up.
  constexpr double patience = 5;
  std::size_t played = 0, all_played = 0;
  double moved = card.seconds(), ended = -1;
  std::vector<float> some;
  while (true) {
    if (stop && stop()) {
      out.stopped = true;
      return out;
    }
    const double now = card.seconds();
    if (played < frames) {
      const std::size_t much = std::min<std::size_t>(frames - played, 4800);
      some.assign(ready.begin() + static_cast<std::ptrdiff_t>(2 * played),
                  ready.begin() + static_cast<std::ptrdiff_t>(2 * (played + much)));
      for (std::size_t i = 0; i < much && how.fade_seconds > 0; ++i) {
        const double at = static_cast<double>(all_played + i) / open->play_rate / how.fade_seconds;
        if (at >= 1)
          break;
        const auto gain = static_cast<float>(at * at);
        some[2 * i] *= gain, some[2 * i + 1] *= gain;
      }
      const auto taken = card.play(some);
      if (!taken)
        return std::unexpected(taken.error());
      played += *taken, all_played += *taken;
      if (*taken > 0)
        moved = now;
      if (played == frames) {
        if (how.again)
          played = 0;
        else
          ended = now;
      }
    }
    const std::size_t before = out.recorded.samples.size();
    if (const auto got = card.record(out.recorded.samples); !got)
      return std::unexpected(got.error());
    const bool heard = out.recorded.samples.size() > before;
    if (heard && played == frames)
      moved = now;
    // What was given is still on its way, so the end is counted by what came in as well.
    const double recorded =
        static_cast<double>(out.recorded.samples.size() / open->record_channels) /
        open->record_rate;
    if (ended >= 0 && now - ended >= how.after &&
        recorded >= static_cast<double>(frames) / open->play_rate + how.after)
      return out;
    if (now - moved > patience)
      return std::unexpected(mishap::silent_card);
    if (how.again) { // nobody needs hours of it; the last ten seconds say how loud it is
      const auto most = static_cast<std::size_t>(20 * open->record_rate) * open->record_channels;
      if (out.recorded.samples.size() > most)
        out.recorded.samples.erase(out.recorded.samples.begin(),
                                   out.recorded.samples.begin() +
                                       static_cast<std::ptrdiff_t>(most / 2));
    }
    card.wait();
  }
}
} // namespace kit
