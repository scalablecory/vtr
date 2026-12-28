// Measures a sound device from recordings: the prototype of plan/adhoc/scratch-measuring-kit.md.
//
//   kit signal test.wav [song.wav]              the test signal; a song's first 20 s at its end
//   kit read test.wav cable.wav                 the sound card alone
//   kit read test.wav cable.wav device.wav OUT  the device: OUT.csv and OUT.html
//
// Built and run by run.py beside it. It plays and records nothing.
#include <cstdio>
#include <cstring>
#include <string>
#include <vtr/wav/file.hpp>

#include "page.hpp"
#include "verdict.hpp"

namespace {
int fail(const std::string& what) {
  std::printf("%s\n", what.c_str());
  return 1;
}
std::optional<vtr::wav::sound> load(const char* name) {
  auto file = vtr::wav::load(name);
  if (file)
    return std::move(*file);
  char head[12]{};
  if (std::FILE* f = std::fopen(name, "rb")) {
    const bool enough = std::fread(head, 1, sizeof head, f) == sizeof head;
    std::fclose(f);
    if (enough && std::memcmp(head + 4, "ftyp", 4) == 0) {
      std::printf("%s is an M4A file, which leaves out part of the sound. In Sound Recorder: the "
                  "three dots, Settings, Recording format: WAV. Then record again.\n",
                  name);
      return std::nullopt;
    }
  }
  std::printf("%s: %s\n", name, describe(file.error()));
  return std::nullopt;
}
void print(const char* mark, const std::vector<std::string>& lines) {
  for (const auto& each : lines)
    std::printf("%s%s\n", mark, each.c_str());
}
int make(const char* name, const char* song) {
  const kit::score what;
  kit::signal music;
  if (song) {
    const auto file = vtr::wav::load(song, {.rate = kit::rate});
    if (!file)
      return fail(std::string(song) + ": " + describe(file.error()));
    double most = 0;
    for (std::size_t i = 0;
         i < std::min(file->frames(), std::size_t(kit::music_seconds * kit::rate)); ++i) {
      double sum = 0;
      for (unsigned c = 0; c < file->channels; ++c)
        sum += file->samples[i * file->channels + c] / file->channels;
      music.push_back(sum);
      most = std::max(most, std::fabs(sum));
    }
    for (auto& each : music)
      each *= most > 0 ? kit::from_db(-4) / most : 1;
  }
  vtr::wav::sound out;
  out.rate = kit::rate;
  out.channels = 2;
  out.samples = kit::perform(what, music);
  const auto saved = vtr::wav::save(name, out, {.format = vtr::wav::pcm24});
  if (!saved)
    return fail(std::string(name) + ": " + describe(saved.error()));
  std::printf("%s: %d:%02d. The short form may stop at 0:%02d.\n", name, int(what.seconds) / 60,
              int(what.seconds) % 60, int(what.enough + 0.99));
  for (const auto& p : what.pieces)
    std::printf("  %6.1f s  %4.1f s  kind %d  %g Hz\n", p.start, p.seconds, int(p.what), p.hz);
  return 0;
}
void describe_take(const kit::take& run) {
  std::printf(
      "  %.0f Hz, %.1f s, loudest %.1f dB; begins at %.2f s; clocks %.2f ppm apart; %zu marks, "
      "%.3f frames off at most\n",
      run.file_rate, run.seconds, run.peak_db,
      run.clock.pace > 0 ? run.clock.offset / run.clock.pace : 0, run.clock.drift_ppm,
      run.clock.found.size(),
      run.clock.off.empty()
          ? 0
          : std::max(*std::max_element(run.clock.off.begin(), run.clock.off.end()),
                     -*std::min_element(run.clock.off.begin(), run.clock.off.end())));
}
} // namespace

int main(int count, char** words) {
  if (count >= 3 && std::strcmp(words[1], "signal") == 0)
    return make(words[2], count > 3 ? words[3] : nullptr);
  if (count < 4 || std::strcmp(words[1], "read") != 0)
    return fail("kit signal test.wav [song.wav] | kit read test.wav cable.wav [device.wav out]");
  const kit::score what;
  const auto test = load(words[2]);
  if (!test)
    return 1;
  kit::signal sent;
  for (std::size_t i = 0; i < test->frames(); ++i)
    sent.push_back(test->samples[i * test->channels]);
  sent.resize(static_cast<std::size_t>(what.seconds * kit::rate));
  for (std::size_t i = 0; i < std::size_t(kit::mark_seconds * kit::rate);
       ++i) // left alone; not in `sent`
    sent[std::size_t(what.pieces[0].start * kit::rate) + i] = 0;

  const auto cable_file = load(words[3]);
  if (!cable_file)
    return 1;
  std::printf("Without a device\n");
  const auto cable = kit::receive(what, sent, *cable_file);
  describe_take(cable);
  print("  AGAIN: ", cable.stop);
  print("  Note: ", cable.note);
  if (!cable.stop.empty())
    return 1;
  const auto card = kit::about_card(cable);
  print("  AGAIN: ", card);
  const auto& ear = cable.ears[0];
  std::printf(
      "  noise %.1f dB, 70 Hz at -6 dB %.4f %%, music differs by %.1f dB, left leaks %.0f dB\n",
      ear.noise, ear.stairs.empty() ? 0 : ear.stairs[0][7].distortion, ear.left_over,
      cable.left_leak);
  if (card.empty())
    std::printf("  GOOD: the sound card is fit for this. Now put the device in between.\n");
  if (count < 6)
    return card.empty() ? 0 : 1;

  const auto device_file = load(words[4]);
  if (!device_file)
    return 1;
  std::printf("With the device\n");
  const auto run = kit::receive(what, sent, *device_file);
  describe_take(run);
  print("  AGAIN: ", run.stop);
  print("  Note: ", run.note);
  if (!run.stop.empty())
    return 1;
  const auto left = kit::compare(run.ears[0].filter, cable.ears[0].filter);
  const auto right = kit::compare(run.ears[1].filter, cable.ears[1].filter);
  const auto like = kit::contour_like(left);
  auto lines = kit::about_device(run, cable, left, like);
  double apart = 0;
  for (std::size_t i = 0; i < left.hz.size(); ++i)
    apart = std::max(apart, std::fabs(left.gain[i] + left.at_1k - right.gain[i] - right.at_1k));
  lines.push_back(kit::say("Left and right are within %.1f dB of each other.", apart));
  print("  ", lines);
  return kit::write_page(words[5], run, cable, left, like, lines) ? 0
                                                                  : fail("cannot write the page");
}
