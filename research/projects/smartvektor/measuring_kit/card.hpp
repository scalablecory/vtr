// A sound card as the measuring program needs it. windows_card.hpp is the real one; the tests have
// one of their own. pass.hpp plays through it.
#pragma once
#include <cstddef>
#include <expected>
#include <span>
#include <string>
#include <vector>
#include <vtr/signal_resample/resampler.hpp>

#include "score.hpp"

namespace kit {
// What an endpoint is by its form, as its driver says.
enum class form { line, speakers, headphones, microphone, digital, unknown };
struct endpoint {
  std::string id, name;
  form is = form::unknown;
  bool usual = false; // the one that Windows uses by default
};
struct devices { // those that are plugged in and switched on
  std::vector<endpoint> outputs, inputs;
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
struct loudness { // Windows' own, of the output and of this program in its mixer; only read
  double volume_db = 0;
  bool muted = false;
};
struct opened {
  double play_rate = 48000, record_rate = 48000;
  unsigned record_channels = 2;
  bool raw_output = false, raw_input = false; // past the driver's effects
  loudness set = {};
};

// Nothing of it is called before the person has said yes, but for `look`, which opens nothing.
class sound_card {
public:
  virtual ~sound_card() = default;
  virtual std::expected<devices, mishap> look() = 0;
  // Those two and no others, whatever the default is by now. An input without an id is not opened,
  // nor looked for: `record` then gives nothing. What was open is closed.
  virtual std::expected<opened, mishap> open(const chosen& which) = 0;
  // From here on the input records and the output takes sound.
  virtual std::expected<void, mishap> start() = 0;
  // Takes as many frames of left and right as there is room for now, and says how many.
  virtual std::expected<std::size_t, mishap> play(std::span<const float> sound) = 0;
  // Appends what was recorded since the last call, all channels in turn.
  virtual std::expected<void, mishap> record(std::vector<float>& to) = 0;
  virtual std::expected<loudness, mishap> volume() = 0; // as it is now
  // Whether recorded sound was lost since the last call.
  virtual bool skipped() = 0;
  // Returns when there may be something to do, after some milliseconds.
  virtual void wait() = 0;
  [[nodiscard]] virtual double seconds() const = 0; // a clock that runs on
  // Ends the output now, within some hundredths of a second: also what it has already taken.
  virtual void hush() noexcept = 0;
  virtual void close() noexcept = 0;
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
} // namespace kit
